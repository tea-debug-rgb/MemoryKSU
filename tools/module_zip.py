#!/usr/bin/env python3
"""Deterministic module zip packer and post-build checks for MemoryKSU.

Usage:
    module_zip.py pack <stage-dir> <out.zip>
    module_zip.py verify <repo-root> <module.zip>

pack    Writes a reproducible KernelSU module zip: entries sorted by name, fixed
        timestamps, deflate compression, text files normalised to LF line endings.
verify  Checks the finished zip against the KernelSU module contract and the AGENTS.md
        rules (bootloader-safety allowlist, no ptrace), and the source tree against
        REPO_LAYOUT.md. Prints one FAIL line per violation; exit status 1 if there was any.

Needs Python 3.8+ and nothing else; build.sh and verify.sh call it.
"""
import hashlib
import io
import re
import struct
import sys
import zipfile
from pathlib import Path
from html.parser import HTMLParser

# Every MemoryKSU module zip contains exactly these files plus OPTIONAL_PREFIXES content.
# Anything else is rejected, so a stray build artifact can never ship.
REQUIRED_ENTRIES = (
    "action.sh",
    "bin/memk-sud",
    "companion/companion.apk",
    "licenses/Lua.txt",
    "licenses/MemoryKSU.txt",
    "customize.sh",
    "hotinstall.sh",
    "module.prop",
    "post-fs-data.sh",
    "service.sh",
    "uninstall.sh",
)
OPTIONAL_PREFIXES = ("webroot/", "samples/", "docs/")
REQUIRED_DOCS = ("Lua-API.md", "Signature-Syntax.md", "Permissions.md", "MCP.md",
                 "Safety.md", "Build.md", "Architecture.md")

# Extensions stored as text: normalised to LF when packing, CR-free when verified.
TEXT_EXTENSIONS = {".css", ".html", ".js", ".json", ".prop", ".sh", ".conf", ".lua", ".txt", ".md"}

REQUIRED_PROPERTIES = ("id", "name", "version", "versionCode", "author", "description")
MODULE_ID = "memoryksu"
# https://kernelsu.org/guide/module.html: the id has to match this expression.
MODULE_ID_RE = re.compile(r"^[a-zA-Z][a-zA-Z0-9._-]+$")
PROPERTY_RE = re.compile(r"^([A-Za-z0-9_]+)=(.*)$")
VERSION_DEFINE_RE = re.compile(r'^#define MEMK_VERSION "([^"]*)"', re.MULTILINE)

# AGENTS.md §1.4: the only writable locations of the whole project.
WRITABLE_PREFIXES = ("/data/adb/memoryksu", "/data/adb/modules", "/data/local/tmp/memoryksu")
# Paths the module may read or execute but never write. Extend only after checking AGENTS.md.
READONLY_PREFIXES = ("/dev/null", "/system/bin/sh", "/proc", "/data/system/packages.list",
                     "/sys/class/net")
ABSOLUTE_PATH_RE = re.compile(r"(?<![\w./-])(/[A-Za-z0-9_.+@%-]+(?:/[A-Za-z0-9_.+@%-]+)*/?)")

# Operations the module must never perform: AGENTS.md §1.1-1.3 (partitions, block devices),
# §1.6 (reboots), §2.2 (ptrace), §2.4 (SELinux policy) and mounts (§1.5).
FORBIDDEN_TOKENS = (
    ("dd", re.compile(r"\bdd\b")),
    ("fastboot", re.compile(r"\bfastboot\b")),
    ("flash_image", re.compile(r"\bflash_image\b")),
    ("reboot", re.compile(r"\breboot\b")),
    ("ptrace", re.compile(r"\bptrace\b")),
    ("chcon", re.compile(r"\bchcon\b")),
    ("mount", re.compile(r"\bmount\b")),
    ("umount", re.compile(r"\bumount\b")),
    ("setenforce", re.compile(r"\bsetenforce\b")),
    ("magiskpolicy", re.compile(r"\bmagiskpolicy\b")),
    ("supolicy", re.compile(r"\bsupolicy\b")),
    ("/dev/block", re.compile(r"/dev/block")),
)
FORBIDDEN_IN_NATIVE = (
    ("ptrace", re.compile(r"\bPTRACE_[A-Z_]+|\bptrace\s*\(")),
    ("/dev/block", re.compile(r"/dev/block")),
    ("reboot()", re.compile(r"\breboot\s*\(")),
    ("mount()", re.compile(r"\bmount\s*\(")),
    ("umount()", re.compile(r"\bumount\s*\(")),
    ("chcon()", re.compile(r"\bchcon\s*\(")),
    ("setenforce", re.compile(r"\bsetenforce\b")),
    ("policy loading", re.compile(r"\b(sepolicy|security_load_policy|selinux_setexeccon)\b")),
)
# Android's init commands `stop` and `start` restart the framework: a line that is only one
# of them is a soft reboot, which the module must never trigger (AGENTS.md §1.6).
BARE_INIT_COMMAND_RE = re.compile(r"^\s*(?:stop|start)\s*$", re.MULTILINE)
# The kernel interfaces every daemon build must contain (AGENTS.md §2.1).
REQUIRED_DAEMON_SYSCALLS = (b"process_vm_readv", b"process_vm_writev")

# Repository entries that are generated and never listed in REPO_LAYOUT.md.
GENERATED_ENTRIES = {"build", "dist", ".git"}
# Directories whose direct children must all appear in REPO_LAYOUT.md.
LISTED_SUBTREES = ("jni", "docs", "tools")
NATIVE_SUFFIXES = {".c", ".cc", ".cpp", ".h", ".hpp"}


def cut_shell_comment(line):
    """Returns the code part of a shell line: an unquoted '#' that starts a word ends it."""
    quote = None
    escaped = False
    for index, char in enumerate(line):
        if escaped:
            escaped = False
        elif char == "\\" and quote != "'":
            escaped = True
        elif quote is not None:
            if char == quote:
                quote = None
        elif char in "'\"":
            quote = char
        elif char == "#" and (index == 0 or line[index - 1].isspace()):
            return line[:index]
    return line


def strip_shell_comments(text):
    """Drops comments so that documentation prose is never mistaken for code."""
    return "\n".join(cut_shell_comment(line) for line in text.split("\n"))


def strip_c_comments(text):
    # Preserve quoted URLs and character literals: treating their '//' as a
    # comment corrupts literal boundaries and misclassifies following arithmetic.
    tokens = r"""//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|`(?:\\.|[^`\\])*`"""
    return re.sub(tokens, lambda match: "" if match.group().startswith(("//", "/*")) else match.group(), text)


def pack(stage, out):
    files = sorted(path for path in stage.rglob("*") if path.is_file())
    out.parent.mkdir(parents=True, exist_ok=True)
    partial = out.with_name(out.name + ".tmp")
    with zipfile.ZipFile(partial, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in files:
            name = path.relative_to(stage).as_posix()
            data = path.read_bytes()
            mode = 0o644
            if path.suffix in TEXT_EXTENSIONS:
                data = data.replace(b"\r\n", b"\n")
            elif name == "bin/memk-sud":
                mode = 0o755
            info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
            info.create_system = 3  # Unix: the file mode lives in external_attr
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, data)
    partial.replace(out)
    print("packed {0} entries -> {1}".format(len(files), out))
    return 0


def check_module_prop(data, repo):
    failures = []
    text = data.decode("utf-8", "replace")
    properties = {}
    for number, line in enumerate(text.split("\n")[:-1], start=1):
        match = PROPERTY_RE.match(line)
        if not match:
            failures.append("module.prop:{0}: expected key=value, got {1!r}".format(number, line))
            continue
        if match.group(1) in properties:
            failures.append("module.prop:{0}: duplicate key {1}".format(number, match.group(1)))
        properties[match.group(1)] = match.group(2)
    for key in REQUIRED_PROPERTIES:
        if not properties.get(key):
            failures.append("module.prop: {0} is missing or empty".format(key))
    module_id = properties.get("id", "")
    if module_id != MODULE_ID or not MODULE_ID_RE.match(module_id):
        failures.append("module.prop: id must be {0!r}, got {1!r}".format(MODULE_ID, module_id))
    if not re.fullmatch(r"[0-9]+", properties.get("versionCode", "")):
        failures.append("module.prop: versionCode must be an integer")

    header = repo / "jni" / "daemon" / "version.h"
    match = VERSION_DEFINE_RE.search(header.read_text(encoding="utf-8")) if header.exists() else None
    source_version = match.group(1) if match else None
    if source_version != properties.get("version"):
        failures.append(
            "module.prop: version {0!r} differs from MEMK_VERSION {1!r} in jni/daemon/version.h".format(
                properties.get("version"), source_version
            )
        )
    return failures


class WebDocument(HTMLParser):
    """Only local static assets; all UI behavior lives in external module sources."""
    def __init__(self):
        super().__init__()
        self.failures = []
        self.script = False

    def handle_starttag(self, tag, attrs):
        self.script = tag == "script"
        for key, value in attrs:
            if key.lower().startswith("on"):
                self.failures.append("inline HTML event handlers are forbidden")
            if key in ("src", "href") and value:
                if value.startswith("/") or ":" in value or ".." in value.split("/"):
                    self.failures.append("WebUI assets must use module-local relative URLs")

    def handle_endtag(self, tag):
        if tag == "script":
            self.script = False

    def handle_data(self, data):
        if self.script and data.strip():
            self.failures.append("inline WebUI scripts are forbidden")


def javascript_strings(text):
    """Lint command literals, not DOM tag names or lifecycle identifiers."""
    pattern = re.compile(r"""(['"`])((?:\\.|(?!\1).)*)\1""", re.DOTALL)
    code = strip_c_comments(text)
    literals = []
    for match in pattern.finditer(code):
        # el() is this WebUI's DOM factory, not a command runner. Its first argument
        # can legitimately be the definition-description tag named 'dd'.
        if re.search(r"\bel\(\s*$", code[max(0, match.start() - 24):match.start()]):
            continue
        literals.append(match.group(2))
    return "\n".join(literals)


def check_text(name, data):
    # Legal notice is text, never executable module code.
    if name in ("licenses/Lua.txt", "licenses/MemoryKSU.txt"):
        return [] if b"\r" not in data and data.endswith(b"\n") else [name + " must be LF text"]
    failures = []
    if b"\r" in data:
        failures.append("{0}: contains CR line endings (KernelSU's BusyBox ash needs LF)".format(name))
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        return failures + ["{0}: is not UTF-8".format(name)]
    if not text.endswith("\n"):
        failures.append("{0}: last line has no newline".format(name))

    # Packaged documentation is read-only prose, not executable module code.
    if name.startswith("docs/") and name.endswith(".md"):
        return failures
    if name.endswith(".html"):
        document = WebDocument()
        document.feed(text)
        return failures + [name + ": " + error for error in document.failures]
    if name.endswith(".css"):
        if re.search(r"@import\b|url\s*\(", strip_c_comments(text), re.IGNORECASE):
            failures.append(name + ": external CSS resources are forbidden")
        return failures
    code = javascript_strings(text) if name.endswith(".js") else text
    if name.endswith(".sh"):
        if not text.startswith("#!/system/bin/sh\n"):
            failures.append("{0}: must start with '#!/system/bin/sh'".format(name))
        code = strip_shell_comments(text)
        if BARE_INIT_COMMAND_RE.search(code):
            failures.append("{0}: a bare stop/start line restarts Android (AGENTS.md §1.6)".format(name))

    for label, pattern in FORBIDDEN_TOKENS:
        if pattern.search(code):
            failures.append("{0}: forbidden operation '{1}' (AGENTS.md §1 and §2)".format(name, label))
    for path in sorted(set(ABSOLUTE_PATH_RE.findall(code))):
        if not path.startswith(WRITABLE_PREFIXES + READONLY_PREFIXES):
            failures.append("{0}: path {1} is outside the AGENTS.md §1.4 allowlist".format(name, path))
    return failures


def check_daemon(data):
    if data[:4] != b"\x7fELF":
        return ["bin/memk-sud: not an ELF file"]
    failures = []
    e_type, e_machine = struct.unpack_from("<HH", data, 16)
    if data[4] != 2:
        failures.append("bin/memk-sud: not a 64-bit ELF")
    if data[5] != 1:
        failures.append("bin/memk-sud: not little-endian")
    if e_type not in (2, 3):
        failures.append("bin/memk-sud: not an executable")
    if e_machine != 183:
        failures.append("bin/memk-sud: not arm64 (e_machine is not EM_AARCH64)")
    if b"/system/bin/linker64" not in data:
        failures.append("bin/memk-sud: not linked against the Android linker")
    if b"libc++_shared.so" in data:
        failures.append("bin/memk-sud: needs libc++_shared.so; build with APP_STL := c++_static")
    if b"ptrace" in data:
        failures.append("bin/memk-sud: references ptrace (AGENTS.md §2.2 forbids it)")
    for name in REQUIRED_DAEMON_SYSCALLS:
        if name not in data:
            failures.append("bin/memk-sud: does not use {0} (AGENTS.md §2.1)".format(name.decode("ascii")))
    return failures


def check_companion(data):
    """Structural checks; build.sh additionally verifies the signature and package identity."""
    try:
        with zipfile.ZipFile(io.BytesIO(data)) as apk:
            names = apk.namelist()
            if len(names) != len(set(names)) or apk.testzip():
                return ["companion APK: duplicate or corrupt entries"]
            for name in names:
                if name.startswith("/") or "\\" in name or ".." in name.split("/"):
                    return ["companion APK: unsafe entry name"]
                if name.startswith("lib/") or (name.endswith(".dex") and name != "classes.dex"):
                    return ["companion APK: exactly one dex and no native libraries are allowed"]
            manifest = apk.read("AndroidManifest.xml")
            dex = apk.read("classes.dex")
            if not manifest.startswith(b"\x03\x00\x08\x00"):
                return ["companion APK: missing compiled Android manifest"]
            if len(dex) < 112 or not dex.startswith(b"dex\n"):
                return ["companion APK: invalid classes.dex"]
    except (zipfile.BadZipFile, KeyError, OSError, RuntimeError) as error:
        return ["companion APK: invalid archive: " + str(error)]
    return []


# These fixed suffixes are joined to an already selected module/sandbox/interface
# root. They are not standalone absolute paths. Keep this list narrow and require
# the '+' join at the call site; full device/partition paths remain forbidden.
NATIVE_JOINED_SUFFIXES = {"/docs", "/phy80211", "/bundle", "/reviews.json"}


def native_absolute_paths(code):
    literals = r"'(?:\\.|[^'\\])*'" + "|" + r'"(?:\\.|[^"\\])*"'
    for literal in re.finditer(literals, code):
        if not literal.group().startswith('"'):
            continue
        value = literal.group()[1:-1]
        if (value in NATIVE_JOINED_SUFFIXES
                and code[:literal.start()].rstrip().endswith("+")):
            continue
        yield from ABSOLUTE_PATH_RE.findall(value)


def check_sources(repo):
    """The native sources must not contain the forbidden operations either."""
    failures = []
    vendor = repo / "jni" / "lua54"
    verified_vendor = set()
    if vendor.exists():
        sums = vendor / "SHA256SUMS"
        if not sums.is_file():
            failures.append("Lua source SHA256SUMS is missing")
        else:
            for line in sums.read_text(encoding="ascii").splitlines():
                digest, name = line.split("  ", 1)
                if Path(name).name != name or Path(name).suffix not in {".c", ".h"}:
                    failures.append("unsafe Lua checksum entry")
                    continue
                source = vendor / name
                if not source.is_file() or hashlib.sha256(source.read_bytes()).hexdigest() != digest:
                    failures.append("vendored Lua differs from pristine source: " + name)
                else:
                    verified_vendor.add(source)
    sources = list((repo / "jni").rglob("*")) + list((repo / "frontend" / "src").rglob("*.java"))
    for path in sorted(sources):
        if path.suffix not in NATIVE_SUFFIXES | {".java"} or not path.is_file() or path in verified_vendor:
            continue
        code = strip_c_comments(path.read_text(encoding="utf-8"))
        name = path.relative_to(repo).as_posix()
        for label, pattern in FORBIDDEN_IN_NATIVE:
            if pattern.search(code):
                failures.append("{0}: forbidden operation '{1}' (AGENTS.md §1 and §2)".format(name, label))
        for absolute in sorted(set(native_absolute_paths(code))):
            # The fixed MCP HTTP route is not a filesystem access.
            if absolute == "/mcp":
                continue
            if not absolute.startswith(WRITABLE_PREFIXES + READONLY_PREFIXES):
                failures.append("{0}: path {1} is outside the AGENTS.md §1.4 allowlist".format(name, absolute))
    return failures


def check_layout(repo):
    """AGENTS.md §6.1: nothing exists that REPO_LAYOUT.md does not list."""
    layout_path = repo / "REPO_LAYOUT.md"
    if not layout_path.exists():
        return ["REPO_LAYOUT.md is missing"]
    layout = layout_path.read_text(encoding="utf-8")

    def listed(name):
        return re.search(r"(?<![\w.+-])" + re.escape(name) + r"(?![\w.+-])", layout) is not None

    failures = []
    for top in sorted(repo.iterdir()):
        if top.name in GENERATED_ENTRIES:
            continue
        if not listed(top.name):
            failures.append("REPO_LAYOUT.md does not list {0}/".format(top.name))
        if top.name in LISTED_SUBTREES and top.is_dir():
            for child in sorted(top.iterdir()):
                if not listed(child.name):
                    failures.append("REPO_LAYOUT.md does not list {0}/{1}".format(top.name, child.name))
    return failures


def verify(repo, module_zip):
    failures = []
    with zipfile.ZipFile(module_zip) as archive:
        broken = archive.testzip()
        if broken:
            failures.append("corrupt zip entry: {0}".format(broken))
        names = archive.namelist()

        for name in sorted(names):
            if (name.lower().endswith(".apk") and name != "companion/companion.apk") or (name not in REQUIRED_ENTRIES and not name.startswith(OPTIONAL_PREFIXES)):
                failures.append("unexpected entry in the module zip: {0}".format(name))
            if name.startswith("/") or "\\" in name or ".." in name.split("/"):
                failures.append("unsafe entry name: {0}".format(name))
            if name.startswith("docs/") and (Path(name).parent.as_posix() != "docs" or Path(name).suffix != ".md"):
                failures.append("documentation entry must be a top-level Markdown file: " + name)
        if any(name.startswith("webroot/") for name in names) and "webroot/index.html" not in names:
            failures.append("WebUI files require webroot/index.html")
        for name in REQUIRED_DOCS:
            if "docs/" + name not in names:
                failures.append("missing entry in the module zip: docs/" + name)
        for name in REQUIRED_ENTRIES:
            if name not in names:
                failures.append("missing entry in the module zip: {0}".format(name))
        if len(names) != len(set(names)):
            failures.append("duplicate entries in the module zip")

        if "module.prop" in names:
            failures.extend(check_module_prop(archive.read("module.prop"), repo))
        for name in names:
            if Path(name).suffix in TEXT_EXTENSIONS:
                failures.extend(check_text(name, archive.read(name)))
        if "bin/memk-sud" in names:
            failures.extend(check_daemon(archive.read("bin/memk-sud")))
        if "companion/companion.apk" in names:
            failures.extend(check_companion(archive.read("companion/companion.apk")))

    failures.extend(check_sources(repo))
    failures.extend(check_layout(repo))

    for failure in failures:
        print("FAIL " + failure)
    if failures:
        print("verify: {0} violation(s) in {1}".format(len(failures), module_zip))
        return 1
    print("PASS {0} ({1} entries): module contract, LF text, arm64 daemon, AGENTS.md §1/§2 scan, "
          "REPO_LAYOUT.md conformance".format(module_zip, len(names)))
    return 0


def main(argv):
    if len(argv) == 4 and argv[1] == "pack":
        return pack(Path(argv[2]), Path(argv[3]))
    if len(argv) == 4 and argv[1] == "verify":
        return verify(Path(argv[2]), Path(argv[3]))
    print(__doc__.strip(), file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
