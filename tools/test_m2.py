#!/usr/bin/env python3
"""M2 device checks; all memory writes target our non-root fixture, never another app.
Run after build.sh: python tools/test_m2.py --adb <adb> --serial <serial> --ndk <ndk>
Requires the installed M2 daemon. Test files stay inside the AGENTS.md test allowlist.
"""
import argparse
import json
from pathlib import Path
import shlex
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
DEVICE = "/data/local/tmp/memoryksu/m2-tests"
DAEMON = "/data/adb/modules/memoryksu/bin/memk-sud"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--adb", required=True)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--ndk", required=True)
    args = parser.parse_args()
    adb = [args.adb, "-s", args.serial]
    checks = []

    def call(command, *, root=True, check=True):
        shell = ["shell", "su", "-c", shlex.quote(command)] if root else ["shell", command]
        result = subprocess.run(adb + shell, capture_output=True, text=True, timeout=15)
        if check and result.returncode:
            raise AssertionError(command + "\n" + result.stdout + result.stderr)
        return result

    def admin(*words, ok=True):
        result = call(" ".join(shlex.quote(x) for x in [DAEMON, "script", *words]), check=False)
        obj = json.loads(result.stdout)
        assert obj["ok"] == ok, obj
        return obj.get("data") if ok else obj["error"]

    def passed(name):
        checks.append(name)
        print("PASS", name, flush=True)

    def finished(name):
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            state = admin("show", name)
            if not state["running"]:
                return state
            time.sleep(0.02)
        raise AssertionError("script did not finish: " + name)

    def run(name, error=None):
        admin("run", name)
        state = finished(name)
        if error is None:
            assert state["error"] == "", state
        else:
            assert error in state["error"], state
        return state

    with tempfile.TemporaryDirectory() as temporary:
        scratch = Path(temporary)
        call("mkdir -p " + DEVICE + "; chown 2000:2000 " + DEVICE + "; chmod 755 " + DEVICE)
        platform = "windows-x86_64" if __import__("os").name == "nt" else "linux-x86_64"
        compiler = Path(args.ndk) / "toolchains/llvm/prebuilt" / platform / "bin/clang++"
        if platform.startswith("windows"):
            compiler = compiler.with_suffix(".exe")
        fixture = scratch / "fixture"
        subprocess.run([str(compiler), "--target=aarch64-linux-android31", "-std=c++20", "-O2",
                        str(ROOT / "tools/m2_fixture.cpp"), "-o", str(fixture)], check=True, timeout=30)
        subprocess.run(adb + ["push", str(fixture), DEVICE + "/fixture"], check=True, capture_output=True)
        call("chmod 755 " + DEVICE + "/fixture")
        helper = subprocess.Popen(adb + ["shell", "-T", DEVICE + "/fixture"], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
        try:
            line = helper.stdout.readline().strip()
            assert line, helper.stderr.read()
            pid_text, address, length = line.split()
            pid = int(pid_text)
            base = int(address, 16)
            header = ("target = com.android.shell\nread = com.android.shell\nwrite = com.android.shell\n"
                      "capability = logs\ncapability = sandbox-io\ncapability = overlay\n")

            def install(name, source, requested=header, enable=True):
                directory = scratch / name
                directory.mkdir(exist_ok=True)
                with (directory / "manifest.conf").open("w", encoding="ascii", newline="\n") as output:
                    output.write("name = " + name + "\n" + requested)
                with (directory / "script.lua").open("w", encoding="ascii", newline="\n") as output:
                    output.write(source)
                remote = DEVICE + "/" + name
                call("mkdir -p " + remote + "; chown -R 2000:2000 " + remote + "; chmod 755 " + remote)
                subprocess.run(adb + ["push", str(directory / "manifest.conf"), str(directory / "script.lua"), remote + "/"],
                               check=True, capture_output=True)
                call("chown -R 0:0 " + remote)
                admin("install", remote)
                if enable:
                    admin("enable", name)

            install("m2-hello", 'log.i("hello", "Lua 5.4 permission gate works")', "capability = logs\n")
            run("m2-hello", "permission denied")
            passed("ungranted logging fails with a permission error")
            admin("grant", "m2-hello", "capability", "logs")
            state = run("m2-hello")
            assert state["console"] == ["I [hello] Lua 5.4 permission gate works"], state
            passed("approved sample logs through daemon console")
            admin("grant", "m2-hello", "capability", "overlay", ok=False)
            passed("undeclared capability cannot be approved")

            prefix = "mem.attach(" + str(pid) + "); local addr=" + str(base) + ";\n"
            source = prefix + '''
assert(mem.read(addr, 8) == string.rep("A",8))
assert(mem.read(addr, 8, "mem") == string.rep("A",8))
assert(#mem.regions() > 0 and #proc.modules(''' + str(pid) + ''') > 0)
local hits, truncated = mem.scan(string.char(170,222,202,254,186,190,17,34), addr, 131072)
assert(not truncated and #hits == 1 and tonumber(hits[1]) == addr + 65534)
local many, limit = mem.scan("AA", addr, 131072)
assert(limit and #many == 1024 and tonumber(many[2]) == addr + 1)
local ok, reason = pcall(mem.write, addr + 32, "WXYZ")
assert(not ok and reason:find("permission denied",1,true))
log.i("memory", "read, scan boundary, overlapping matches and denied write verified")
'''
            install("m2-memory", source)
            admin("grant", "m2-memory", "capability", "logs")
            run("m2-memory", "permission denied")
            admin("grant", "m2-memory", "com.android.shell", "read")
            run("m2-memory")
            passed("read grant gates attach/regions/modules/read/scan; writes remain separately denied")
            passed("binary scan crosses 64 KiB boundary, overlaps, reports truncation")

            install("m2-write", prefix + 'assert(mem.write(addr+32,"WXYZ")); assert(mem.read(addr+32,4)=="WXYZ")')
            admin("grant", "m2-write", "com.android.shell", "read")
            admin("grant", "m2-write", "com.android.shell", "write")
            run("m2-write")
            helper.stdin.write("v\n"); helper.stdin.flush()
            assert helper.stdout.readline().strip() == "5758595a"
            # Discard response to newline as fixture treats each byte as a query.
            helper.stdout.readline()
            wal = call("cat /data/adb/memoryksu/state/writes.log").stdout
            assert " m2-write " + str(pid) + " com.android.shell " in wal
            passed("granted pinned write reaches only fixture and is attributed in WAL")

            invalid = prefix + '''
for _, f in ipairs({function() mem.read(-1,4) end, function() mem.read(addr,0) end,
 function() mem.read(addr,1048577) end, function() mem.read(1.5,4) end,
 function() mem.read("0x",4) end, function() mem.read("12\\0junk",4) end,
 function() mem.attach(4294967297) end, function() mem.write(addr,"") end,
 function() mem.write(addr,"x","vm") end, function() mem.scan("",addr,4) end,
 function() mem.scan("A",addr,16777217) end, function() mem.read("0xffffffffffffffff",4) end}) do
 local ok = pcall(f); assert(not ok)
end
local ok = pcall(mem.read, addr+131072, 4); assert(not ok)
assert(os==nil and package==nil and debug==nil and coroutine==nil and load==nil and loadfile==nil and dofile==nil)
assert(string.dump==nil and setmetatable==nil and getmetatable==nil)
'''
            install("m2-invalid", invalid)
            admin("grant", "m2-invalid", "com.android.shell", "read")
            admin("grant", "m2-invalid", "com.android.shell", "write")
            run("m2-invalid")
            passed("invalid arguments, overflow, oversized transfers/scans and inaccessible mapping are refused")
            passed("no shell, native loader, bytecode, debug or alternate VM escape")

            install("m2-io", '''
assert(io.writefile("data.bin", "safe\\0bytes"))
assert(io.readfile("data.bin") == "safe\\0bytes")
for _, path in ipairs({"../manifest.conf", "/data/adb/memoryksu/state/grants.conf", "other/script.lua", "x\\0y"}) do
 assert(not pcall(io.writefile,path,"bad"))
end
''')
            run("m2-io", "permission denied")
            admin("grant", "m2-io", "capability", "sandbox-io")
            run("m2-io")
            passed("sandbox IO requires grant, round-trips binary data, forbids traversal/NUL/separators")
            call("ln -s /data/adb/memoryksu/state/grants.conf /data/adb/memoryksu/scripts/m2-io/data/link")
            install("m2-link", 'assert(not pcall(io.readfile,"link"))')
            # Read a link in its own data directory, never the source/manifest directory.
            call("ln -s /data/adb/memoryksu/state/grants.conf /data/adb/memoryksu/scripts/m2-link/data/link")
            admin("grant", "m2-link", "capability", "sandbox-io")
            run("m2-link")
            passed("sandbox IO rejects symlinks to grants")

            install("m2-revoke", 'for i=1,100 do log.i("live","tick"); script.sleep(50) end', "capability = logs\n")
            admin("grant", "m2-revoke", "capability", "logs")
            admin("run", "m2-revoke")
            time.sleep(0.12)
            admin("revoke", "m2-revoke", "capability", "logs")
            assert "permission denied" in finished("m2-revoke")["error"]
            passed("live grant revocation affects the next capability call")

            install("m2-stop", 'while true do pcall(function() while true do end end) end', "")
            admin("run", "m2-stop")
            time.sleep(0.05)
            state = admin("stop", "m2-stop")
            assert not state["running"]
            passed("stop cancels an infinite loop even when pcall tries to swallow it")
            install("m2-oom", 'local t={}; while true do t[#t+1]=string.rep("x",1048576) end', "")
            run("m2-oom", "memory")
            admin("list")
            passed("Lua heap exhaustion ends one VM, daemon remains responsive")

            install("m2-ui", 'ui.toast("hello")', "capability = overlay\n")
            run("m2-ui", "permission denied")
            admin("grant", "m2-ui", "capability", "overlay")
            run("m2-ui", "front-end unavailable: no active overlay session")
            passed("overlay checks grant then reports absent frontend, never fake success")

            assert call(DAEMON + " script list", root=False, check=False).returncode != 0
            passed("non-root IPC caller cannot administer scripts")
            # Invalid syntax/manifests must not replace the previously installed sample.
            install("m2-bad", 'log.i("x","x")', "capability = logs\n")
            remote = DEVICE + "/m2-bad"
            call("printf 'name = ../bad\\n' > " + remote + "/manifest.conf")
            admin("install", remote, ok=False)
            passed("malformed manifest cannot install")
            install("m2-hello", 'log.i("hello", "updated")', "capability = logs\n", enable=False)
            state = admin("show", "m2-hello")
            assert not state["enabled"] and state["capabilitiesGranted"] == 0
            passed("code replacement revokes approvals and disables script")

            call(DAEMON + " stop")
            call(DAEMON + " start --module-dir /data/adb/modules/memoryksu")
            state = admin("show", "m2-write")
            assert state["enabled"] and state["targets"][0]["granted"] == 3
            run("m2-write")
            passed("installed bundles and grants persist across daemon restart")

            install("m2-identity", prefix + 'script.sleep(300); mem.read(addr,4)')
            admin("grant", "m2-identity", "com.android.shell", "read")
            admin("run", "m2-identity")
            time.sleep(0.08)
            helper.stdin.write("n"); helper.stdin.flush()
            assert helper.stdout.readline().strip() == "renamed"
            assert "permission denied" in finished("m2-identity")["error"]
            helper.stdin.write("r"); helper.stdin.flush()
            assert helper.stdout.readline().strip() == "renamed"
            passed("same PID changing to a package with a different UID loses access")
            admin("run", "m2-identity")
            time.sleep(0.08)
            helper.stdin.write("q"); helper.stdin.flush()
            helper.communicate(timeout=5)
            assert "permission denied" in finished("m2-identity")["error"]
            passed("attached target exit refuses subsequent memory access")

            # Corrupt only the approval store, preserve it byte-for-byte, restore in finally.
            path = "/data/adb/memoryksu/state/grants.conf"
            call(DAEMON + " stop")
            call("cp -p " + path + " " + path + ".m2-backup")
            try:
                call("printf 'enabled = m2-write\\nunknown = escalated\\n' > " + path)
                result = call(DAEMON + " start --module-dir /data/adb/modules/memoryksu", check=False)
                assert result.returncode != 0, result.stdout
                passed("corrupt permission store refuses daemon startup, fail-closed")
            finally:
                call("mv " + path + ".m2-backup " + path)
                call(DAEMON + " start --module-dir /data/adb/modules/memoryksu")
            print("PASS M2:", len(checks), "checks", flush=True)
        finally:
            if helper.poll() is None:
                helper.stdin.write("q"); helper.stdin.flush()
                helper.communicate(timeout=5)
            # Remove only our test scripts/data through the root shell, after disabling.
            result = admin("list")
            for item in result:
                if item["name"].startswith("m2-"):
                    admin("disable", item["name"])
                    admin("remove", item["name"])
            call("rm -rf " + DEVICE)


if __name__ == "__main__":
    main()
