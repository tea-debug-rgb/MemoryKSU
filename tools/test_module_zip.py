#!/usr/bin/env python3
"""Self-test for tools/module_zip.py: the post-build checks must reject a bad module.

Usage:
    test_module_zip.py

Packs a synthetic module (a stub arm64 ELF stands in for the daemon, so no NDK is needed),
verifies it against a throw-away repository, and requires one rejection per rule that
guards AGENTS.md §1/§2. Exit status 1 when an expectation fails. Runs in about a second;
build.sh calls it after verify.sh.
"""
import hashlib
import io
import zipfile
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

VERSION_DEFINE_RE = re.compile(r'^#define MEMK_VERSION "([^"]*)"', re.MULTILINE)

SCRIPTS = {
    "action.sh": '"$MODDIR/bin/memk-sud" status\n',
    "customize.sh": 'set_perm "$MODPATH/bin/memk-sud" 0 0 0755\n',
    "hotinstall.sh": '"$MODDIR/bin/memk-sud" stop\n"$MODDIR/bin/memk-sud" start --module-dir "$MODDIR"\n',
    "post-fs-data.sh": "mkdir -p /data/adb/memoryksu\n",
    "service.sh": '"$MODDIR/bin/memk-sud" start --module-dir "$MODDIR"\n',
    "uninstall.sh": "rm -rf /data/adb/memoryksu\n",
}


def stub_daemon():
    """Minimal arm64 ELF header plus the interpreter string the verifier looks for."""
    header = bytearray(64)
    header[0:4] = b"\x7fELF"
    header[4] = 2  # ELFCLASS64
    header[5] = 1  # ELFDATA2LSB
    struct.pack_into("<HH", header, 16, 3, 183)  # ET_DYN, EM_AARCH64
    return bytes(header) + b"/system/bin/linker64\0process_vm_readv\0process_vm_writev\0"


def stub_companion(extra=None):
    """Structural fixture only; real builds verify signatures and identity with SDK tools."""
    output = io.BytesIO()
    entries = {"AndroidManifest.xml": b"\x03\x00\x08\x00", "classes.dex": b"dex\n035\x00" + bytes(104)}
    entries.update(extra or {})
    with zipfile.ZipFile(output, "w") as archive:
        for name, data in entries.items():
            archive.writestr(name, data)
    return output.getvalue()


def script(body):
    return ("#!/system/bin/sh\n" + body).encode("utf-8")


def module_files(version):
    files = {name: script(body) for name, body in SCRIPTS.items()}
    prop = "id=memoryksu\nname=MemoryKSU\nversion={0}\nversionCode=1\nauthor=t\ndescription=t\n".format(version)
    files["module.prop"] = prop.encode("utf-8")
    files["bin/memk-sud"] = stub_daemon()
    files["companion/companion.apk"] = stub_companion()
    files["licenses/Lua.txt"] = b"Lua license\n"
    files["licenses/MemoryKSU.txt"] = b"MemoryKSU license\n"
    for name in ("Lua-API.md", "Signature-Syntax.md", "Permissions.md", "MCP.md",
                 "Safety.md", "Build.md", "Architecture.md"):
        files["docs/" + name] = b"# Reference\n\nRead-only documentation, never reboot or write /dev/block.\n"
    return files


def replace(files, name, old, new):
    assert old in files[name], name
    files[name] = files[name].replace(old, new)


def daemon_without_writes(files):
    files["bin/memk-sud"] = files["bin/memk-sud"].replace(b"process_vm_writev\0", b"\0")


def daemon_as_x86(files):
    data = bytearray(files["bin/memk-sud"])
    struct.pack_into("<H", data, 18, 62)  # EM_X86_64
    files["bin/memk-sud"] = bytes(data)


def daemon_version(repo):
    header = (repo / "jni" / "daemon" / "version.h").read_text(encoding="utf-8")
    match = VERSION_DEFINE_RE.search(header)
    return match.group(1) if match else "0.0.0"


def fake_repository(root, version):
    """Just enough repository for verify(): a layout file and the version header."""
    (root / "jni" / "daemon").mkdir(parents=True)
    (root / "jni" / "mem").mkdir(parents=True)
    (root / "REPO_LAYOUT.md").write_text("# REPO_LAYOUT.md\n\njni/ daemon/ version.h mem/ core.cpp lua54/\n", encoding="utf-8")
    (root / "jni" / "daemon" / "version.h").write_text(
        '#pragma once\n#define MEMK_VERSION "{0}"\n'.format(version), encoding="utf-8")
    return root


def verify_module(work, tool, repo, files):
    stage = work / "stage"
    for name, content in files.items():
        target = stage / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(content)
    packed = work / "module.zip"
    subprocess.run([sys.executable, str(tool), "pack", str(stage), str(packed)],
                   check=True, stdout=subprocess.DEVNULL)
    result = subprocess.run([sys.executable, str(tool), "verify", str(repo), str(packed)],
                            capture_output=True, universal_newlines=True)
    return result.returncode, result.stdout


def valid_webui(files):
    files["webroot/index.html"] = b'<!doctype html>\n<html><head><script type="module" src="assets/demo.js"></script></head><body></body></html>\n'
    files["webroot/assets/demo.js"] = b'export function mount() { return el("dd", {}, "Description"); }\n'


def cases(version):
    """(name, mutation, text a rejection must contain; None when the module must pass)"""
    return [
        ("a valid module is accepted", lambda f: None, None),
        ("WebUI markup and lifecycle names are not shell commands", valid_webui, None),
        ("WebUI inline handlers are rejected", lambda f: f.__setitem__("webroot/index.html", b'<button onclick="run()">x</button>\n'), "inline HTML event"),
        ("WebUI remote assets are rejected", lambda f: f.__setitem__("webroot/index.html", b'<script src="https://example.invalid/x.js"></script>\n'), "module-local relative"),
        ("WebUI command literals remain safety-checked", lambda f: f.__setitem__("webroot/assets/demo.js", b'ksu.exec("reboot", "{}", "cb");\n'), "forbidden operation"),
        ("WebUI remote CSS is rejected", lambda f: f.__setitem__("webroot/assets/style.css", b'@import "https://example.invalid/x.css";\n'), "external CSS"),
        ("a stray file cannot ship", lambda f: f.__setitem__("README.md", b"x\n"), "unexpected entry"),
        ("APK outside the fixed companion path cannot ship", lambda f: f.__setitem__("frontend/companion.apk", b"PK"), "unexpected entry"),
        ("companion is required", lambda f: f.pop("companion/companion.apk"), "missing entry"),
        ("Lua reference is required", lambda f: f.pop("docs/Lua-API.md"), "missing entry"),
        ("documentation cannot bundle executable files", lambda f: f.__setitem__("docs/extra.sh", b"echo x\n"), "top-level Markdown"),
        ("documentation cannot contain nested paths", lambda f: f.__setitem__("docs/private/extra.md", b"# x\n"), "top-level Markdown"),
        ("documentation must be UTF-8", lambda f: f.__setitem__("docs/MCP.md", b"\xff\n"), "not UTF-8"),
        ("invalid APK cannot ship", lambda f: f.__setitem__("companion/companion.apk", b"PK"), "invalid archive"),
        ("companion cannot contain secondary dex", lambda f: f.__setitem__("companion/companion.apk", stub_companion({"classes2.dex": b"dex"})), "exactly one dex"),
        ("companion cannot contain native libraries", lambda f: f.__setitem__("companion/companion.apk", stub_companion({"lib/arm64-v8a/libextra.so": b"ELF"})), "no native libraries"),
        ("WebUI cannot bundle an APK", lambda f: f.__setitem__("webroot/assets/extra.APK", b"PK"), "unexpected entry"),
        ("a missing file is reported", lambda f: f.pop("service.sh"), "missing entry"),
        ("reboot in script code", lambda f: f.__setitem__("action.sh", script("reboot\n")),
         "forbidden operation 'reboot'"),
        ("reboot in a comment is fine",
         lambda f: f.__setitem__("action.sh", script("# never calls reboot\n"
                                                     '"$MODDIR/bin/memk-sud" status # and never will\n')),
         None),
        ("a bare stop line restarts Android", lambda f: f.__setitem__("hotinstall.sh", script("stop\n")),
         "restarts Android"),
        ("a path outside the allowlist", lambda f: f.__setitem__("service.sh", script("rm -rf /data/adb/other\n")),
         "outside the AGENTS.md §1.4 allowlist"),
        ("the test location is inside the allowlist",
         lambda f: f.__setitem__("service.sh", script("touch /data/local/tmp/memoryksu/x\n")), None),
        ("versionCode must be an integer",
         lambda f: replace(f, "module.prop", b"versionCode=1", b"versionCode=abc"), "versionCode must be an integer"),
        ("the version must match the daemon",
         lambda f: replace(f, "module.prop", b"version=" + version.encode("utf-8"), b"version=9.9.9"),
         "differs from MEMK_VERSION"),
        ("the daemon must not reference ptrace",
         lambda f: f.__setitem__("bin/memk-sud", f["bin/memk-sud"] + b"ptrace"), "references ptrace"),
        ("the daemon must use process_vm_writev", daemon_without_writes, "does not use process_vm_writev"),
        ("the daemon must be arm64", daemon_as_x86, "not arm64"),
        ("the daemon must be an ELF", lambda f: f.__setitem__("bin/memk-sud", b"#!/system/bin/sh\n"), "not an ELF"),
    ]


def main():
    here = Path(__file__).resolve().parent
    tool = here / "module_zip.py"
    version = daemon_version(here.parent)
    failures = 0
    with tempfile.TemporaryDirectory() as temporary:
        repo = fake_repository(Path(temporary) / "repo", version)
        for index, (name, mutate, expected) in enumerate(cases(version)):
            files = module_files(version)
            mutate(files)
            code, output = verify_module(Path(temporary) / "work{0}".format(index), tool, repo, files)
            if expected is None and code != 0:
                failures += 1
                print("FAIL {0}: expected the module to pass:\n{1}".format(name, output.rstrip()))
            elif expected is not None and (code == 0 or expected not in output):
                failures += 1
                print("FAIL {0}: expected a rejection containing {1!r}:\n{2}".format(name, expected, output.rstrip()))

    # The native sources face the same forbidden operations and path allowlist as the scripts.
    native_cases = [
        ("a native path outside the allowlist", 'const char* kPath = "/dev/other";\n', "outside the AGENTS.md §1.4 allowlist"),
        ("a native ptrace call", 'long probe() { return ptrace(0, 0, 0, 0); }\n', "forbidden operation 'ptrace'"),
        ("a native read-only path is fine", 'const char* kPath = "/proc/%d/status";\n', None),
        ("a native writable path is fine", 'const char* kPath = "/data/adb/memoryksu/state/x";\n', None),
        ("native division is not a path", 'auto a = size/2; auto b = size/10;\n', None),
        ("quoted URLs do not corrupt native arithmetic", 'auto url = "http://" + host;\nauto size = amount/10;\n', None),
        ("a module-root docs suffix is not an absolute path", 'auto p = module + "/docs";\n', None),
        ("a standalone suffix is still an absolute path", 'auto p = "/docs";\n', "outside the AGENTS.md §1.4 allowlist"),
    ]
    total = len(cases(version)) + len(native_cases)
    for name, source, expected in native_cases:
        with tempfile.TemporaryDirectory() as scratch:
            # The work dir must stay outside the repository: the layout check lists everything.
            repo = fake_repository(Path(scratch) / "repo", version)
            native = repo / "jni" / "mem" / "core.cpp"
            native.write_text(source, encoding="utf-8")
            code, output = verify_module(Path(scratch) / "work", tool, repo, module_files(version))
            if expected is None and code != 0:
                failures += 1
                print("FAIL {0}: expected the module to pass:\n{1}".format(name, output.rstrip()))
            elif expected is not None and (code == 0 or expected not in output):
                failures += 1
                print("FAIL {0}: expected a rejection containing {1!r}:\n{2}".format(name, expected, output.rstrip()))

    for mutation in ("pristine", "changed", "missing-checksums"):
        with tempfile.TemporaryDirectory() as scratch:
            repo = fake_repository(Path(scratch) / "repo", version)
            vendor = repo / "jni" / "lua54"
            vendor.mkdir()
            code = b"int library_value;\n"
            (vendor / "lapi.c").write_bytes(code)
            if mutation != "missing-checksums":
                (vendor / "SHA256SUMS").write_bytes((hashlib.sha256(code).hexdigest() + "  lapi.c\n").encode("ascii"))
            if mutation == "changed":
                (vendor / "lapi.c").write_bytes(code + b"int altered;\n")
            status, output = verify_module(Path(scratch) / "work", tool, repo, module_files(version))
            expected = None if mutation == "pristine" else "vendored Lua differs" if mutation == "changed" else "SHA256SUMS is missing"
            if (expected is None and status != 0) or (expected is not None and (status == 0 or expected not in output)):
                failures += 1
                print("FAIL Lua {0}: {1}".format(mutation, output.rstrip()))
            total += 1

    if failures:
        print("test_module_zip: {0} of {1} case(s) failed".format(failures, total))
        return 1
    print("PASS test_module_zip: {0} cases".format(total))
    return 0


if __name__ == "__main__":
    sys.exit(main())
