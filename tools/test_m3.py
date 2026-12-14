#!/usr/bin/env python3
"""Focused M3 device checks. Imports stay in RAM until validated and installed in sandbox.
No external app memory is modified. Requires the installed M3 daemon.
"""
import argparse
import json
import shlex
import subprocess
import time

DAEMON = "/data/adb/modules/memoryksu/bin/memk-sud"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--adb", required=True)
    parser.add_argument("--serial", required=True)
    args = parser.parse_args()
    adb = [args.adb, "-s", args.serial]
    checks = []

    def root(command):
        result = subprocess.run(adb + ["shell", "-T", "su", "-c", "sh"], input=command + "\n", capture_output=True, text=True, timeout=15)
        assert result.returncode == 0, result.stdout + result.stderr
        return result.stdout

    def rpc(*words, ok=True):
        command = " ".join(shlex.quote(s) for s in [DAEMON, "script", *words])
        result = subprocess.run(adb + ["shell", "-T", "su", "-c", "sh"], input=command + "\n", capture_output=True, text=True, timeout=15)
        data = json.loads(result.stdout)
        if ok is not None:
            assert data["ok"] == ok, data
        return data.get("data") if data["ok"] else data["error"]

    def passed(name):
        checks.append(name)
        print("PASS", name, flush=True)

    def bundle(name, source, requested="capability = logs\n"):
        manifest = ("name = " + name + "\n" + requested).encode("ascii")
        return str(len(manifest)).encode("ascii") + b"\n" + manifest + source.encode("utf-8")

    def imported(data):
        token = rpc("import-begin", str(len(data)))["token"]
        try:
            for offset in range(0, len(data), 16384):
                chunk = data[offset:offset + 16384]
                result = rpc("import-chunk", token, str(offset), chunk.hex())
                assert result["received"] == offset + len(chunk)
            return rpc("import-finish", token)
        except BaseException:
            rpc("import-cancel", token, ok=None)
            raise

    def finished(name):
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            state = rpc("show", name)
            if not state["running"]:
                return state
            time.sleep(0.02)
        raise AssertionError("script did not finish: " + name)

    names = ["m3-rpc", "m3-denials", "m3-live"]
    existing = {s["name"] for s in rpc("list")}
    assert not existing.intersection(names), "test IDs already installed; refusing to replace user code"
    try:
        info = rpc("info")
        assert info["version"] == "0.3.0" and info["pid"] > 0 and info["limits"]["maxRunning"] == 4
        passed("Home info reports daemon version, identity and limits")
        rpc("import-begin", "1114137", ok=False)
        token = rpc("import-begin", "4")["token"]
        rpc("import-begin", "4", ok=False)
        rpc("import-chunk", token, "1", "6162", ok=False)
        rpc("import-chunk", token, "0", "zz", ok=False)
        rpc("import-chunk", token, "0", "6162")
        rpc("import-chunk", token, "0", "6162", ok=False)
        rpc("import-finish", token, ok=False)
        rpc("import-chunk", token, "2", "6364", ok=False)
        passed("imports reject oversize/concurrent/wrong-offset/bad-hex/replayed/incomplete transfers")

        targets = "".join("target = com.example.p" + str(i) + "\nread = com.example.p" + str(i) + "\n" for i in range(16))
        source = '-- ' + 'padding'.ljust(20000, 'x') + '\nfor i=1,600 do log.i("ring","same repeated text") end'
        record = imported(bundle("m3-rpc", source, "capability = logs\n" + targets))
        assert not record["enabled"] and record["capabilitiesGranted"] == 0
        assert len(record["targets"]) == 16
        passed("multi-chunk file import installs atomically, disabled and ungranted")
        revision = record["revision"]
        approved = rpc("approve", "m3-rpc", revision, "1", *["com.example.p" + str(i) + "=1" for i in range(16)])
        assert all(t["granted"] == 1 for t in approved["targets"])
        rpc("approve", "m3-rpc", revision, "8", ok=False)
        rpc("approve", "m3-rpc", revision, "1", "com.example.p0=2", ok=False)
        rpc("approve", "m3-rpc", revision, "1", "com.example.p0=1", "com.example.p0=1", ok=False)
        assert all(t["granted"] == 1 for t in rpc("show", "m3-rpc")["targets"])
        passed("atomic approval accepts 16 targets and rejects unrequested/duplicate bits without partial change")
        replacement = imported(bundle("m3-rpc", source, "capability = logs\n" + targets))
        assert replacement["revision"] != revision and replacement["capabilitiesGranted"] == 0
        rpc("approve", "m3-rpc", revision, "1", ok=False)
        rpc("approve", "m3-rpc", replacement["revision"], "1")
        rpc("enable", "m3-rpc")
        rpc("run", "m3-rpc")
        assert not finished("m3-rpc")["error"]
        data = rpc("console", "m3-rpc", "0", "")
        assert data["reset"] and data["lost"] == 344 and len(data["lines"]) == 256, data
        assert data["oldest"] == 345 and data["cursor"] == 600
        assert [x["seq"] for x in data["lines"]] == list(range(345, 601))
        assert len(set(x["text"] for x in data["lines"])) == 1
        unchanged = rpc("console", "m3-rpc", "600", data["runId"])
        assert not unchanged["reset"] and unchanged["lost"] == 0 and unchanged["lines"] == []
        rpc("run", "m3-rpc")
        finished("m3-rpc")
        fresh = rpc("console", "m3-rpc", "600", data["runId"])
        assert fresh["reset"] and fresh["runId"] != data["runId"]
        passed("stale approval rejected; console cursor tracks identical lines, exact loss and new runs")

        record = imported(bundle("m3-live", 'for i=1,5 do log.i("live","tick "..i); script.sleep(300) end'))
        rpc("approve", "m3-live", record["revision"], "1")
        rpc("enable", "m3-live")
        rpc("run", "m3-live")
        first = rpc("console", "m3-live", "0", "")
        assert first["running"]
        time.sleep(0.22)
        second = rpc("console", "m3-live", str(first["cursor"]), first["runId"])
        assert second["cursor"] > first["cursor"] and all(x["seq"] > first["cursor"] for x in second["lines"])
        finished("m3-live")
        passed("Console receives incremental output during a live run")

        imported(bundle("m3-denials", 'for i=1,100 do pcall(log.i,"audit","denied") end'))
        rpc("enable", "m3-denials")
        rpc("run", "m3-denials")
        finished("m3-denials")
        denial_run = rpc("console", "m3-denials", "0", "")["runId"]
        history = rpc("history", "500")
        events = [e for e in history["events"] if e["script"] == "m3-denials" and e["detail"].split(";")[0] == "run=" + denial_run]
        assert len([e for e in events if e["kind"] == "denied"]) == 8
        assert any(e["kind"] == "run-end" and "denied=100" in e["detail"] for e in events)
        assert any(e["script"] == "m3-rpc" and e["kind"] == "approve" and revision in e["detail"] for e in history["events"])
        assert all(isinstance(line, str) for line in history["writes"])
        last_write = root("if [ -f /data/adb/memoryksu/state/writes.log ]; then tail -n 1 /data/adb/memoryksu/state/writes.log; fi").strip()
        if last_write:
            assert last_write in history["writes"]
        rpc("history", "0", ok=False)
        rpc("history", "501", ok=False)
        rejected = rpc("history", "2")["events"]
        assert len(rejected) == 2 and all(e["script"] == "" and e["detail"].startswith("history:") for e in rejected)
        passed("History persists real permission/run/denial/WAL records with bounded denial spam")

        root(DAEMON + " stop")
        root(DAEMON + " start --module-dir /data/adb/modules/memoryksu")
        history = rpc("history", "500")
        assert any(e["script"] == "m3-rpc" and e["kind"] == "run-end" and e["detail"].split(";")[0] == "run=" + fresh["runId"] for e in history["events"])
        rpc("approve", "m3-rpc", replacement["revision"], "1", ok=False)
        reset = rpc("console", "m3-rpc", "600", data["runId"])
        assert reset["reset"] and reset["runId"] == "" and reset["lines"] == []
        passed("History survives restart; stale revisions and vanished VM cursors do not carry over")
        print("PASS M3:", len(checks), "checks", flush=True)
    finally:
        installed = {s["name"] for s in rpc("list")}
        for name in names:
            if name in installed:
                rpc("remove", name)


if __name__ == "__main__":
    main()
