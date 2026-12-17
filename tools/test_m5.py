#!/usr/bin/env python3
"""Read-only, two-phase M5 observer; the user performs the framework restart.

Examples (no device mutation is performed by either phase):
  python tools/test_m5.py prepare --adb <adb> --serial <serial>
  python tools/test_m5.py verify --adb <adb> --serial <serial>
For the explicit Stop case, use --expect-overlay hidden in BOTH phases and a
separate --checkpoint build/m5-stopped.json. If automatic recovery fails, retain
the checkpoint; after the user explicitly starts the overlay, verify may use
--recovery manual. That result never counts as automatic recovery.

Automatic mode is the operator's declaration that no companion activity launch,
Start control, or other recovery intervention occurred after prepare. A pair of
read-only snapshots cannot independently prove the absence of manual actions.
Unlock user 0 and leave the screen on before each capture. OEM dumpsys format or
permission restrictions fail closed, not as evidence of a hidden/restored window.
No script source, console, history, memory, or unrelated package data is saved.
"""
import argparse
import json
from pathlib import Path
import re
import shlex
import subprocess
import sys
import threading
import time
import uuid
import xml.etree.ElementTree as ET

# Primary documentation consulted for these read-only observations:
# https://developer.android.com/tools/dumpsys
# https://docs.kernel.org/filesystems/proc.html (stat field 22: starttime)
# https://docs.kernel.org/admin-guide/sysctl/kernel.html#random (boot_id)
# https://raw.githubusercontent.com/landley/toybox/master/toys/lsb/pidof.c
# https://raw.githubusercontent.com/landley/toybox/master/toys/other/stat.c
# https://raw.githubusercontent.com/landley/toybox/master/toys/lsb/md5sum.c
# https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/core/java/com/android/internal/util/XmlUtils.java
# AOSP dump fields are diagnostics, NOT a stable public application API:
# https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/services/core/java/com/android/server/wm/WindowState.java
# https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/services/core/java/com/android/server/wm/WindowStateAnimator.java
# https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/services/core/java/com/android/server/am/ActivityManagerShellCommand.java
# https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/services/core/java/com/android/server/am/UserState.java
DAEMON = "/data/adb/modules/memoryksu/bin/memk-sud"
PACKAGE = "com.memoryksu.companion"
PREFERENCE = "/data/user/0/" + PACKAGE + "/shared_prefs/overlay_lifecycle.xml"
SANDBOX = "/data/adb/memoryksu"
BUILD = Path(__file__).resolve().parents[1] / "build"
FRAMEWORK = ("zygote", "zygote64", "system_server")
OUTPUT_LIMIT = 4 * 1024 * 1024
ADB_TIMEOUT = 15
SCHEMA = 1


class ObservationError(Exception):
    pass


def require(condition, message):
    if not condition:
        raise ObservationError(message)


def parse_stat(text, pid):
    # comm can contain spaces AND ')'; field 3 begins after the LAST ')'.
    left = text.find("(")
    right = text.rfind(")")
    require(left > 0 and right > left, "unrecognized /proc stat format")
    require(text[:left].strip() == str(pid), "process changed while reading stat")
    fields = text[right + 1:].split()
    require(len(fields) >= 20 and fields[19].isdigit(), "missing process starttime")
    require(fields[0] not in ("Z", "X", "x"), "observed process is not live")
    require(int(fields[19]) > 0, "process starttime unavailable")
    return {"pid": pid, "starttime": int(fields[19])}


def identity_key(identity):
    return identity["pid"], identity["starttime"]


def script_projection(entries):
    require(isinstance(entries, list) and len(entries) <= 32, "invalid script list")
    result = {}
    for entry in entries:
        require(isinstance(entry, dict), "invalid script record")
        name = entry.get("name")
        require(isinstance(name, str) and re.fullmatch(r"[A-Za-z0-9_.-]{1,64}", name)
                and not name.startswith(".") and ".." not in name,
                "invalid script identifier in daemon response")
        require(name not in result, "duplicate script identifier")
        require(type(entry.get("enabled")) is bool, "missing script enabled flag")
        projected = {"enabled": entry["enabled"]}
        for field in ("capabilitiesRequested", "capabilitiesGranted"):
            require(type(entry.get(field)) is int and 0 <= entry[field] <= 31,
                    "invalid script capability fields")
            projected[field] = entry[field]
        targets = entry.get("targets")
        require(isinstance(targets, list) and len(targets) <= 16,
                "invalid script target list")
        packages = {}
        for target in targets:
            require(isinstance(target, dict), "invalid script target")
            package = target.get("package")
            require(isinstance(package, str) and len(package) <= 255
                    and re.fullmatch(r"[A-Za-z0-9_.]+", package),
                    "invalid script target package")
            require(package not in packages, "duplicate script target package")
            require(all(type(target.get(field)) is int and 0 <= target[field] <= 3
                        for field in ("requested", "granted")),
                    "invalid requested/granted target bits")
            packages[package] = {field: target[field] for field in ("requested", "granted")}
        projected["targets"] = packages
        result[name] = projected
    # Deliberately exclude transient running/error/console state across observations.
    return result


class Observer:
    def __init__(self, adb, serial):
        self.adb = [adb, "-s", serial]

    def root(self, command, label, limit=OUTPUT_LIMIT):
        # Same su stdin transport as test_m3.py. All callers below are read-only.
        # A capped reader bounds host memory even on malformed/noisy adb output;
        # raw command output is never included in errors (it may be personal).
        process = subprocess.Popen(self.adb + ["shell", "-T", "su", "-c", "sh"],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT)
        chunks = []
        overflow = threading.Event()
        read_error = threading.Event()

        def consume():
            total = 0
            try:
                while True:
                    chunk = process.stdout.read(65536)
                    if not chunk:
                        break
                    total += len(chunk)
                    if total > limit:
                        overflow.set()
                        process.kill()
                        break
                    chunks.append(chunk)
            except OSError:
                read_error.set()

        write_error = threading.Event()

        def send():
            try:
                process.stdin.write((command + "\n").encode("utf-8"))
                process.stdin.close()
            except OSError:
                write_error.set()

        reader = threading.Thread(target=consume, daemon=True)
        writer = threading.Thread(target=send, daemon=True)
        reader.start()
        writer.start()
        try:
            try:
                code = process.wait(timeout=ADB_TIMEOUT)
            except subprocess.TimeoutExpired as error:
                raise ObservationError(label + ": adb timed out (no recovery action attempted)") from error
        finally:
            if process.poll() is None:
                process.kill()
            process.wait(timeout=2)
            reader.join(timeout=2)
            writer.join(timeout=2)
            # Do not block on a pipe lock held by a reader if an adb descendant
            # unexpectedly inherited its handle. Daemon threads cannot hold up exit.
            if not reader.is_alive():
                process.stdout.close()
        require(not reader.is_alive() and not writer.is_alive()
                and not read_error.is_set() and not write_error.is_set(),
                label + ": incomplete adb transport/output")
        require(not overflow.is_set(), label + ": output exceeded safety bound")
        require(code == 0, label + ": read command failed; check adb, approved su, and permissions")
        try:
            # adb.exe can emit CRLF even without a PTY; parse diagnostics identically
            # on Windows and POSIX hosts, as subprocess text mode does in other tests.
            return b"".join(chunks).decode("utf-8").replace("\r\n", "\n")
        except UnicodeDecodeError as error:
            raise ObservationError(label + ": invalid UTF-8 output") from error

    def rpc(self, operation):
        require(operation in ("info", "list"), "observer command is not read-only")
        text = self.root(shlex.join([DAEMON, "script", operation]), "live daemon " + operation)
        try:
            reply = json.loads(text)
        except ValueError as error:
            raise ObservationError("no trusted live daemon: CLI returned invalid JSON") from error
        require(isinstance(reply, dict) and reply.get("ok") is True and "data" in reply,
                "no trusted live daemon: root-authenticated CLI request failed")
        return reply["data"]

    def primary_user(self):
        require(self.root("am get-current-user", "primary-user check", 4096).strip() == "0",
                "only foreground primary user 0 is supported; no profile switching is performed")
        require(self.root("am get-started-user-state 0", "primary-user unlock check", 4096).strip()
                == "RUNNING_UNLOCKED", "unlock primary user 0 before observing CE lifecycle state")

    def boot_id(self):
        value = self.root("cat /proc/sys/kernel/random/boot_id", "kernel boot ID", 4096).strip()
        try:
            require(str(uuid.UUID(value)) == value.lower(), "invalid kernel boot ID")
        except ValueError as error:
            raise ObservationError("kernel boot ID unavailable") from error
        return value.lower()

    def process(self, pid):
        require(type(pid) is int and 0 < pid <= 2147483647, "invalid process PID")
        text = self.root("cat /proc/%d/stat; cat /proc/%d/status" % (pid, pid),
                         "process identity", 16384)
        lines = text.splitlines()
        require(bool(lines), "process identity unavailable")
        identity = parse_stat(lines[0], pid)
        uid = re.search(r"^Uid:\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s*$", text, re.MULTILINE)
        require(uid is not None, "process UID unavailable")
        identity["uids"] = [int(value) for value in uid.groups()]
        return identity

    def named_processes(self, name):
        # pidof exit 1 means no match; other failures must not look like absence.
        text = self.root("pidof " + shlex.quote(name) +
                         "; rc=$?; [ \"$rc\" -eq 0 ] || [ \"$rc\" -eq 1 ]",
                         "pidof " + name, 4096).strip()
        require(not text or re.fullmatch(r"\d+(?:\s+\d+)*", text), "invalid pidof response")
        pids = sorted(set(int(value) for value in text.split()))
        require(len(pids) <= 16, "too many matching processes")
        identities = [self.process(pid) for pid in pids]
        if name == PACKAGE:
            require(all(all(10000 <= uid < 100000 for uid in item["uids"])
                        for item in identities), "companion pidof matched a non-user-0 process")
        else:
            expected_uid = 1000 if name == "system_server" else 0
            require(all(item["uids"] == [expected_uid] * 4 for item in identities),
                    "unexpected framework process owner")
        return identities

    def daemon(self):
        # info is a live root-authenticated RPC, unlike a stale pid-file alone.
        info = self.rpc("info")
        require(isinstance(info, dict) and type(info.get("pid")) is int,
                "no trusted live daemon: missing live PID")
        identity = self.process(info["pid"])
        require(identity["uids"] == [0] * 4, "no trusted live daemon: process is not root-owned")
        executable = self.root("readlink /proc/%d/exe" % info["pid"], "daemon executable", 4096).strip()
        require(executable == DAEMON, "no trusted live daemon: executable is not the installed daemon")
        return identity

    def guard(self):
        self.primary_user()
        boot = self.boot_id()
        daemon = self.daemon()
        framework = {name: self.named_processes(name) for name in FRAMEWORK}
        require(framework["system_server"] and (framework["zygote"] or framework["zygote64"]),
                "no initial framework identities: need live system_server and zygote/zygote64")
        return {"boot_id": boot, "daemon": daemon, "framework": framework}

    def lifecycle(self):
        # This is the ONLY app-private file read. Absence means the default false.
        path = shlex.quote(PREFERENCE)
        text = self.root(
            "if [ -L " + path + " ]; then exit 31; fi; "
            "meta=$(LC_ALL=C stat -c '%F' " + path + " 2>&1); rc=$?; "
            "if [ \"$rc\" -eq 0 ]; then "
            "[ -f " + path + " ] || exit 32; cat " + path + "; "
            "else case \"$meta\" in "
            "*'No such file or directory'*) printf 'M5_PREFERENCE_ABSENT';; "
            "*) exit 33;; esac; fi", "overlay lifecycle preference", 8192)
        if text == "M5_PREFERENCE_ABSENT":
            return False
        try:
            root = ET.fromstring(text)
        except ET.ParseError as error:
            raise ObservationError("overlay lifecycle preference is unreadable or malformed") from error
        require(root.tag == "map" and len(root) <= 1, "unexpected overlay lifecycle preference schema")
        if not len(root):
            return False
        flag = root[0]
        require(flag.tag == "boolean" and flag.attrib.get("name") == "enabled"
                and flag.attrib.get("value") in ("true", "false"),
                "unexpected overlay lifecycle preference schema")
        return flag.attrib["value"] == "true"

    def persisted_files(self, scripts):
        # Digest on-device; source/grant contents never cross adb or enter a checkpoint.
        command = """observe_file() {
    label="$1"; path="$2"
    [ ! -L "$path" ] || exit 31
    meta=$(LC_ALL=C stat -c '%u %a %h %s' "$path" 2>&1); rc=$?
    if [ "$rc" -ne 0 ]; then
        case "$meta" in
            *'No such file or directory'*) printf '%s missing\\n' "$label"; return;;
            *) exit 33;;
        esac
    fi
    [ -f "$path" ] || exit 32
    set -- $meta
    [ "$#" -eq 4 ] && [ "$4" -le 1114136 ] || exit 34
    digest=$(sha256sum "$path") || exit 35
    printf '%s %s %.64s\\n' "$label" "$meta" "$digest"
}
"""
        paths = {"grants": SANDBOX + "/state/grants.conf"}
        paths.update({"bundle:" + name: SANDBOX + "/scripts/" + name + "/bundle" for name in scripts})
        for label, path in sorted(paths.items()):
            command += shlex.join(["observe_file", label, path]) + "\n"
        text = self.root(command, "persisted bundle/approval digests", 16384)
        result = {}
        for line in text.splitlines():
            fields = line.split()
            require(fields and fields[0] in paths and fields[0] not in result,
                    "invalid persisted digest output")
            label = fields[0]
            if fields[1:] == ["missing"]:
                require(label == "grants", "installed script bundle is missing")
                result[label] = {"exists": False}
                continue
            require(len(fields) == 6 and all(value.isdigit() for value in fields[1:5])
                    and re.fullmatch(r"[0-9a-f]{64}", fields[5]), "invalid persisted file metadata")
            uid, mode, links, size = map(int, fields[1:5])
            require(uid == 0 and links == 1, "persisted file is not root-owned/single-link")
            if label == "grants":
                require(mode == 600, "approval store does not have root-only mode 0600")
            result[label] = {"exists": True, "uid": uid, "mode": mode, "links": links,
                             "size": size, "sha256": fields[5]}
        require(result.keys() == paths.keys(), "incomplete persisted file evidence")
        return result

    def window(self, companion):
        # Filter ON DEVICE. Never transfer/log a whole dumpsys or other packages'
        # windows. Require a recognizable complete dump even when our title is absent.
        program = r'''
/^WINDOW MANAGER WINDOWS/ { print "M5_WINDOW_HEADER" }
/Permission Denial|Permission denied|Exception|DUMP TIMEOUT|Can't find service/ { print "M5_WINDOW_ERROR" }
/^M5_DUMP_RC=/ { print; own=0 }
/^[ \t]*Window #[0-9]+ Window\{/ {
    own = index($0, "MemoryKSU floating controls") > 0
    if (own) print "M5_WINDOW_BEGIN " $0
    next
}
own && /mOwnerUid=|mHasSurface=|isOnScreen=|isVisible=|Surface: shown=/ { print }
'''
        command = "{ dumpsys -t 8 window windows 2>&1; printf '\\nM5_DUMP_RC=%s\\n' \"$?\"; } | awk " + shlex.quote(program)
        text = self.root(command, "own overlay window observation", 65536)
        require("M5_WINDOW_HEADER\n" in text and "M5_DUMP_RC=0\n" in text
                and "M5_WINDOW_ERROR" not in text,
                "dumpsys window unavailable, denied, timed out, or unsupported; visibility is UNKNOWN")
        blocks = text.split("M5_WINDOW_BEGIN ")[1:]
        visible = 0
        evidence = []
        for block in blocks:
            header = block.splitlines()[0]
            require(re.fullmatch(r"\s*Window #\d+ Window\{[0-9a-fA-F]+ u0 MemoryKSU floating controls\}:\s*", header),
                    "unexpected overlay window identity/user; visibility is UNKNOWN")
            owner = re.search(r"\bmOwnerUid=(\d+)\b.*\bpackage=" + re.escape(PACKAGE) + r"(?:\s|$)", block)
            require(owner is not None and 10000 <= int(owner[1]) < 100000,
                    "overlay window is not attributed to the primary-user companion")
            state = {}
            for field in ("mHasSurface", "isOnScreen", "isVisible"):
                values = re.findall(r"\b" + field + r"=(true|false)\b", block)
                require(len(values) == 1, "unsupported dumpsys visibility fields; visibility is UNKNOWN")
                state[field] = values[0] == "true"
            shown = re.findall(r"Surface: shown=(true|false)\b", block)
            require(len(shown) <= 1 and (shown or not state["mHasSurface"]),
                    "unsupported dumpsys surface fields; visibility is UNKNOWN")
            state["surfaceShown"] = bool(shown and shown[0] == "true")
            state["ownerUid"] = int(owner[1])
            is_visible = all(state[field] for field in ("mHasSurface", "isOnScreen", "isVisible", "surfaceShown"))
            if is_visible:
                require(any(item["uids"][0] == state["ownerUid"] for item in companion),
                        "visible overlay has no live primary-user companion process")
                visible += 1
            evidence.append(state)
        require(len(blocks) <= 1, "multiple own overlay windows; visibility is ambiguous")
        return {"state": "visible" if visible else "hidden", "windows": evidence}

    def snapshot(self):
        before = self.guard()
        enabled = self.lifecycle()
        scripts = script_projection(self.rpc("list"))
        files = self.persisted_files(scripts)
        companion = self.named_processes(PACKAGE)
        window = self.window(companion)
        require(enabled == self.lifecycle(), "overlay intent changed during capture; retry observation")
        require(scripts == script_projection(self.rpc("list"))
                and files == self.persisted_files(scripts),
                "bundles/approvals/enabled state changed during capture; retry observation")
        require(before == self.guard(), "kernel/daemon/framework changed during capture; retry observation")
        return {**before, "lifecycle_enabled": enabled, "scripts": scripts, "files": files,
                "companion": companion, "overlay": window, "captured_at": time.time()}


def checkpoint_path(value):
    path = Path(value).resolve()
    try:
        path.relative_to(BUILD.resolve())
    except ValueError as error:
        raise ObservationError("checkpoint must be inside this repository's host build/ sandbox") from error
    return path


def evidence(label, snapshot):
    def identities(items):
        return ",".join("%s@%s" % identity_key(item) for item in items) or "absent"
    print(label + " boot=" + snapshot["boot_id"] + " daemon=" + identities([snapshot["daemon"]]), flush=True)
    print(label + " " + " ".join(name + "=" + identities(snapshot["framework"][name]) for name in FRAMEWORK), flush=True)
    print(label + " companion=" + identities(snapshot["companion"])
          + " overlay=" + snapshot["overlay"]["state"]
          + " enabled=" + str(snapshot["lifecycle_enabled"]).lower()
          + " scripts=" + str(len(snapshot["scripts"])), flush=True)


def compare(before, after):
    failures = []

    def check(condition, message):
        print(("PASS " if condition else "FAIL ") + message, flush=True)
        if not condition:
            failures.append(message)

    check(before["boot_id"] == after["boot_id"], "same kernel boot ID (a full reboot is not M5 evidence)")
    check(before["daemon"] == after["daemon"], "same live root daemon PID AND starttime; not a replacement")
    old_framework = before["framework"]
    new_framework = after["framework"]
    # Every initially available zygote variant must still exist with wholly new
    # identities. This rejects a system_server-only restart and partial restarts.
    for name in FRAMEWORK:
        old = {identity_key(item) for item in old_framework[name]}
        new = {identity_key(item) for item in new_framework[name]}
        if old:
            check(bool(new) and old.isdisjoint(new), name + " PID/starttime identities actually changed")
    check(before["scripts"] == after["scripts"], "same script list, requested/granted approvals and enabled flags")
    check(before["files"] == after["files"], "same persisted bundle/grants digests and secure file metadata")
    check(before["lifecycle_enabled"] == after["lifecycle_enabled"], "same persisted overlay lifecycle enabled intent")
    return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("phase", choices=("prepare", "verify"))
    parser.add_argument("--adb", required=True)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--checkpoint", default=str(BUILD / "m5-checkpoint.json"))
    parser.add_argument("--expect-overlay", choices=("visible", "hidden"), default="visible",
                        help="expected state in BOTH phases; hidden requires prior explicit Stop")
    parser.add_argument("--recovery", choices=("automatic", "manual"), default="automatic",
                        help="automatic declares no manual activity launch/Start since prepare; manual never proves automatic recovery")
    args = parser.parse_args()
    path = None
    try:
        path = checkpoint_path(args.checkpoint)
        if args.phase == "prepare":
            require(args.recovery == "automatic", "--recovery manual applies only to verify")
            require(not path.exists(), "checkpoint already exists; choose a fresh host build/ path to preserve evidence")
            checkpoint = None
        else:
            require(path.is_file() and path.stat().st_size <= OUTPUT_LIMIT, "checkpoint missing or too large")
            with path.open(encoding="utf-8") as source:
                checkpoint = json.load(source)
            require(isinstance(checkpoint, dict) and checkpoint.get("schema") == SCHEMA,
                    "unsupported checkpoint schema")
            if checkpoint.get("serial") != args.serial:
                # Wireless ADB endpoints can change across a framework restart. The
                # kernel boot UUID comparison below is the same-device requirement.
                print("NOTE ADB transport changed; matching kernel boot ID is still required.", flush=True)
            require(checkpoint.get("expect_overlay") == args.expect_overlay,
                    "--expect-overlay must match prepare; use a separate stopped-case checkpoint")
            require(isinstance(checkpoint.get("baseline"), dict), "checkpoint has no baseline")
        snapshot = Observer(args.adb, args.serial).snapshot()
        evidence(args.phase.upper(), snapshot)
        expected_enabled = args.expect_overlay == "visible"
        if args.phase == "prepare":
            require(snapshot["lifecycle_enabled"] == expected_enabled,
                    "baseline lifecycle intent does not match expected overlay; use the companion's explicit Start/Stop first")
            require(snapshot["overlay"]["state"] == args.expect_overlay, "baseline overlay does not match expectation")
            checkpoint = {"schema": SCHEMA, "serial": args.serial,
                          "expect_overlay": args.expect_overlay, "baseline": snapshot}
            path.parent.mkdir(parents=True, exist_ok=True)
            with path.open("x", encoding="utf-8", newline="\n") as destination:
                json.dump(checkpoint, destination, indent=2, sort_keys=True)
                destination.write("\n")
            print("PASS M5 baseline captured: " + str(path), flush=True)
            print("The user may now perform their chosen framework restart externally. "
                  "For automatic verification, do not launch the companion or press Start afterwards.", flush=True)
        else:
            before = checkpoint["baseline"]
            evidence("BASELINE", before)
            require(before.get("lifecycle_enabled") is expected_enabled
                    and before["overlay"]["state"] == args.expect_overlay,
                    "checkpoint baseline does not satisfy the requested lifecycle case")
            require(before["framework"]["system_server"]
                    and (before["framework"]["zygote"] or before["framework"]["zygote64"]),
                    "checkpoint has no initial framework identities")
            failures = compare(before, snapshot)
            overlay_ok = snapshot["overlay"]["state"] == args.expect_overlay
            print(("PASS " if overlay_ok else "FAIL ") + "overlay " + args.expect_overlay
                  + " (" + args.recovery + " recovery classification)", flush=True)
            if not overlay_ok:
                failures.append("overlay state mismatch; Android/OEM may require visible setup and explicit Start")
            require(not failures, "; ".join(failures))
            if args.recovery == "manual":
                print("PASS M5 MANUAL-classified observation only; automatic recovery NOT proven.", flush=True)
            elif expected_enabled:
                print("PASS M5 automatic recovery evidence; operator declares no manual activity launch/Start.", flush=True)
            else:
                print("PASS M5 explicit stopped intent respected; overlay did not restore.", flush=True)
        return 0
    except (ObservationError, OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        # No raw adb/dumpsys/script data, tracebacks, or checkpoint rewrites on failure.
        detail = str(error) if isinstance(error, ObservationError) else type(error).__name__
        print("FAIL M5: " + detail, file=sys.stderr, flush=True)
        if path is not None:
            print("Checkpoint retained if present: " + str(path), file=sys.stderr, flush=True)
        return 1


if __name__ == "__main__":
    sys.exit(main())
