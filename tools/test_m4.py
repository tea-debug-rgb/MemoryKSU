#!/usr/bin/env python3
"""Focused M4 daemon event checks against an installed daemon (no companion needed).
Run: python tools/test_m4.py --adb <adb> --serial <serial>
Stop the companion first: this test owns a real administrative overlay session.
Only one uniquely named test script is installed, then removed in finally.
--lease-expiry additionally exercises the real 15-second lease timeout.
"""
import argparse
import json
import shlex
import subprocess
import time

DAEMON = "/data/adb/modules/memoryksu/bin/memk-sud"
UNAVAILABLE = "front-end unavailable: no active overlay session"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--adb", required=True)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--lease-expiry", action="store_true")
    args = parser.parse_args()
    adb = [args.adb, "-s", args.serial]
    name = "m4-test-" + format(time.time_ns(), "x")
    token = None
    upload = None
    installed = False
    checks = 0

    def admin(*words, ok=True):
        command = " ".join(shlex.quote(word) for word in [DAEMON, "script", *words])
        result = subprocess.run(adb + ["shell", "su", "-c", shlex.quote(command)],
                                capture_output=True, text=True, timeout=15)
        obj = json.loads(result.stdout)
        if ok is None:
            return obj
        assert obj["ok"] == ok, (command, obj, result.stderr)
        return obj["data"] if ok else obj["error"]

    def passed(label):
        nonlocal checks
        checks += 1
        print("PASS", label, flush=True)

    def open_session():
        nonlocal token
        data = admin("overlay-open")
        assert set(data) == {"token"} and isinstance(data["token"], str) and data["token"], data
        token = data["token"]
        return token

    def poll():
        data = admin("overlay-poll", token)
        assert set(data) == {"events"} and isinstance(data["events"], list), data
        for event in data["events"]:
            assert set(event) == {"script", "kind", "title", "body"}, event
            assert event["script"] == name and event["kind"] in ("toast", "notify"), event
        return data["events"]

    def install(source, *, overlay=True):
        nonlocal upload, installed
        manifest = "name = " + name + "\ncapability = logs\n"
        if overlay:
            manifest += "capability = overlay\n"
        encoded = manifest.encode("ascii")
        bundle = str(len(encoded)).encode("ascii") + b"\n" + encoded + source.encode("utf-8")
        upload = admin("import-begin", str(len(bundle)))["token"]
        for offset in range(0, len(bundle), 16384):
            admin("import-chunk", upload, str(offset), bundle[offset:offset + 16384].hex())
        admin("import-finish", upload)
        upload = None
        installed = True
        admin("enable", name)
        admin("grant", name, "capability", "logs")

    def grant():
        admin("grant", name, "capability", "overlay")

    def finished():
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            state = admin("show", name)
            if not state["running"]:
                return state
            time.sleep(0.02)
        raise AssertionError("test script did not finish: " + name)

    def run(error=None):
        admin("run", name)
        state = finished()
        if error is None:
            assert state["error"] == "", state
        else:
            assert error in state["error"], state
        return state

    try:
        # Reserve our name before any install; never replace an existing user's ID.
        assert all(entry["name"] != name for entry in admin("list"))
        open_session()
        assert admin("overlay-close", token) is None
        token = None
        install('ui.toast("ungranted")')
        run("permission denied")
        grant()
        run(UNAVAILABLE)
        install('ui.notify("title", "ungranted")', overlay=False)
        run("permission denied")
        assert "not requested" in admin("grant", name, "capability", "overlay", ok=False)
        passed("absent session and missing or undeclared grants fail explicitly")

        open_session()
        install('assert(ui.toast("hello")); assert(ui.notify("title", "body"))')
        run("permission denied")
        assert poll() == []
        grant()
        run()
        assert poll() == [
            {"script": name, "kind": "toast", "title": "", "body": "hello"},
            {"script": name, "kind": "notify", "title": "title", "body": "body"},
        ]
        assert poll() == []
        passed("granted events preserve payload and order and drain exactly once")

        install('''
local e = string.char(195,169)
assert(ui.notify(string.rep(e,128), string.rep(e,1024)))
assert(ui.toast(""))
for _, f in ipairs({
 function() ui.toast("x\\0y") end,
 function() ui.notify("x\\0y", "body") end,
 function() ui.notify("title", "x\\0y") end,
 function() ui.toast(string.rep("x",2049)) end,
 function() ui.notify(string.rep("x",257), "body") end,
 function() ui.notify("title", string.rep("x",2049)) end,
 function() ui.toast(string.char(192,175)) end,
 function() ui.toast(string.char(237,160,128)) end,
 function() ui.notify(string.char(244,144,128,128), "body") end,
 function() ui.notify("title", string.char(226,130)) end
}) do
 local ok, reason = pcall(f)
 assert(not ok and (reason:find("NUL",1,true) or reason:find("byte limit",1,true)
                    or reason:find("UTF-8",1,true)), reason)
end
''')
        grant()
        run()
        assert poll() == [
            {"script": name, "kind": "notify", "title": "é" * 128, "body": "é" * 1024},
            {"script": name, "kind": "toast", "title": "", "body": ""},
        ]
        passed("UTF-8 byte boundaries accepted; oversized, NUL and malformed text never queued")

        install('''
for i=1,64 do assert(ui.toast(tostring(i))) end
local ok, reason = pcall(ui.toast,"overflow")
assert(not ok and reason:find("overlay queue full",1,true), reason)
''')
        grant()
        run()
        assert poll() == [{"script": name, "kind": "toast", "title": "", "body": str(i)}
                          for i in range(1, 65)]
        assert poll() == []
        run()
        previous = token
        open_session()
        assert "expired overlay token" in admin("overlay-poll", previous, ok=False)
        assert "expired overlay token" in admin("overlay-close", previous, ok=False)
        assert poll() == []
        passed("bounded queue rejects overflow; replacing a lease discards old events and tokens")

        # All permission mutation paths must discard events permanently, even if
        # the same script ID is re-enabled/regranted before the frontend polls.
        for operation in ("revoke", "approve", "disable", "reset", "replace", "remove"):
            install('assert(ui.toast("stale"))')
            grant()
            run()
            if operation == "revoke":
                admin("revoke", name, "capability", "overlay")
                grant()
            elif operation == "approve":
                revision = admin("show", name)["revision"]
                admin("approve", name, revision, "1")
                grant()
            elif operation == "disable":
                admin("disable", name)
                admin("enable", name)
            elif operation == "reset":
                admin("reset", name)
                admin("enable", name)
                grant()
            else:
                if operation == "remove":
                    admin("remove", name)
                    installed = False
                install('assert(ui.toast("new code"))')
                grant()
            assert poll() == [], operation
        passed("revoke, reduced approval, disable, reset, replacement and removal purge queued output")

        install('''
assert(ui.toast("before revoke"))
log.i("m4", "ready")
while true do
 local ok, reason = pcall(ui.toast,"tick")
 if not ok and reason:find("permission denied",1,true) then error(reason) end
 script.sleep(10)
end
''')
        grant()
        admin("run", name)
        deadline = time.monotonic() + 5
        while True:
            state = admin("show", name)
            if "I [m4] ready" in state["console"]:
                break
            assert state["running"] and time.monotonic() < deadline, state
            time.sleep(0.02)
        admin("revoke", name, "capability", "overlay")
        assert "permission denied" in finished()["error"]
        grant()
        assert poll() == []
        passed("live worker loses overlay on next call without leaking pre-revocation events")

        install('assert(ui.toast("close discards"))')
        grant()
        run()
        assert admin("overlay-close", token) is None
        token = None
        run(UNAVAILABLE)
        open_session()
        assert poll() == []
        passed("closing the frontend clears its queue and makes Lua fail unavailable")

        if args.lease_expiry:
            run()
            # Deliberately do not poll: expiry uses the daemon's real monotonic clock.
            time.sleep(15.1)
            run(UNAVAILABLE)
            assert "expired overlay token" in admin("overlay-poll", token, ok=False)
            open_session()
            assert poll() == []
            passed("expired lease rejects polls/enqueues and clears accepted but undelivered output")
        print("PASS M4:", checks, "checks", flush=True)
    finally:
        if upload is not None:
            admin("import-cancel", upload, ok=None)
        if token is not None:
            # A displaced/expired session must not close a newer frontend lease.
            admin("overlay-close", token, ok=None)
        if installed:
            admin("disable", name)
            admin("remove", name)


if __name__ == "__main__":
    main()
