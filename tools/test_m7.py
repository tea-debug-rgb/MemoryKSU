#!/usr/bin/env python3
"""Focused M7 device checks. --fixture is a source-built test_m7_fixture binary.
Only our non-root Shell fixture receives memory writes. No reboot/SELinux changes.
"""
import argparse
import json
from pathlib import Path
import shlex
import subprocess
import time

DAEMON = "/data/adb/modules/memoryksu/bin/memk-sud"
DEVICE = "/data/local/tmp/memoryksu/m7-tests"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--adb", required=True)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    args = parser.parse_args()
    adb = [args.adb, "-s", args.serial]

    def root(command):
        result = subprocess.run(adb + ["shell", "-T", "su", "-c", "sh"], input=command + "\n",
                                capture_output=True, text=True, timeout=15)
        assert result.returncode == 0, result.stdout + result.stderr
        return result.stdout

    def rpc(*words, ok=True):
        data = json.loads(root(" ".join(shlex.quote(s) for s in [DAEMON, "script", *words])))
        if ok is not None:
            assert data["ok"] == ok, data
        return data.get("data") if data["ok"] else data["error"]

    names = ["m7-edge", "m7-watch", "m7-revoke", "m7-unlimited", "m7-stop", "m7-hook-cancel", "m7-watch-error"]
    assert not {s["name"] for s in rpc("list")}.intersection(names), "test IDs already installed"
    installed = []

    def install(name, source, requested="", grants=()):
        manifest = ("name = " + name + "\n" + requested).encode("ascii")
        data = str(len(manifest)).encode("ascii") + b"\n" + manifest + source.encode("utf-8")
        token = rpc("import-begin", str(len(data)))["token"]
        try:
            for offset in range(0, len(data), 16384):
                rpc("import-chunk", token, str(offset), data[offset:offset + 16384].hex())
            rpc("import-finish", token)
        except BaseException:
            rpc("import-cancel", token, ok=None)
            raise
        installed.append(name)
        for grant in grants:
            rpc("grant", name, *grant)
        rpc("enable", name)

    def finished(name, expected="", timeout=4):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            state = rpc("show", name)
            if not state["running"]:
                assert (state["error"] == "" if not expected else expected in state["error"]), state
                return state
            time.sleep(0.02)
        raise AssertionError("script did not finish: " + name)

    helper = None
    staged = False
    try:
        root("test ! -e " + DEVICE + " && mkdir -p " + DEVICE + " && chown 2000:2000 " + DEVICE + " && chmod 755 " + DEVICE)
        staged = True
        subprocess.run(adb + ["push", str(args.fixture), DEVICE + "/fixture"], check=True, capture_output=True)
        root("chmod 755 " + DEVICE + "/fixture")
        helper = subprocess.Popen(adb + ["shell", "-T", DEVICE + "/fixture"], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
        line = helper.stdout.readline().strip()
        assert line, "fixture did not publish its identity"
        pid, address, size = line.split()
        base = int(address, 16)
        prefix = "mem.attach(" + pid + "); local base=" + str(base) + ";\n"
        target = "target = com.android.shell\nread = com.android.shell\nwrite = com.android.shell\ncapability = logs\n"
        read = ("com.android.shell", "read")
        write = ("com.android.shell", "write")
        logs = ("capability", "logs")
        maps = root("cat /proc/" + pid + "/maps")
        expected = []
        for line in maps.splitlines():
            fields = line.split()
            lo, hi = [int(x, 16) for x in fields[0].split("-")]
            if fields[1].startswith("rw") and fields[4] == "0" and 16 <= hi - lo <= 1048576:
                expected.append(hex(lo))
        groundtruth = "local expected={" + ",".join("[" + json.dumps(s) + "]=true" for s in expected) + "};\n"
        source = prefix + groundtruth + r'''
local function denied(f) local ok=pcall(f); assert(not ok) end
local opts={start=base,["end"]=base+131072,max_bytes=131072}
local hits,truncated=mem.find("DE AD BE ? ?? ? ? E0 00 00",opts)
assert(not truncated and #hits==1 and tonumber(hits[1])==base+65534)
local sig=mem.export_signature(base+65534,10)
local round,cut=mem.find(sig,opts); assert(not cut and #round==1 and round[1]==hits[1])
local masked=mem.export_signature(base+65534,3,{true,false,true}); assert(masked=="DE ?? BE")
assert(mem.export_signature(base+65534,3,"x?x")==masked)
local literal=mem.find("0x1234",opts); assert(#literal==0)
local one,limited=mem.find("? ?",{start=base,["end"]=base+8,max_results=2})
assert(limited and #one==2 and tonumber(one[2])==base+1)
local boundary=mem.find("DE AD BE 12 34 56 78 E0 00 00",{start=base,["end"]=base+131072})
assert(#boundary==1 and tonumber(boundary[1])==base+65534)
local cap,bytes_cut=mem.find("FE ED",{start=base,["end"]=base+32,max_bytes=4})
assert(bytes_cut and #cap==0)
for _,bad in ipairs({"EX AM PL","A?","0x","0xz1","0x10000000000000000",""}) do denied(function() mem.find(bad,opts) end) end
local filtered=mem.regions({prot="rw",backed="anon",min_size=16,max_size=1048576})
local expected_count=0; for _ in pairs(expected) do expected_count=expected_count+1 end
assert(#filtered==expected_count)
for _,r in ipairs(filtered) do
 assert(expected[r.start])
 assert(r.perms:sub(1,2)=="rw"); local size=tonumber(r["end"])-tonumber(r.start); assert(size>=16 and size<=1048576)
end
local long={}; for i=1,130 do long[i]="41" end; long[65]="?"
local longhits,longcut=mem.find(table.concat(long," "),{start=base,["end"]=base+131})
assert(not longcut and #longhits==2)
local exactcap,exactcut=mem.find("41",{start=base,["end"]=base+2,max_results=2,max_bytes=2})
assert(not exactcut and #exactcap==2)
assert(#mem.regions({prot="r",readable=false})==0)
denied(function() mem.regions({backed="bogus"}) end)
denied(function() mem.regions({min_size=8,max_size=4}) end)
for _,t in ipairs({"u8","u16","u32"}) do
 local max=({u8=255,u16=65535,u32=4294967295})[t]
 assert(mem["write_"..t](base+64,max)); assert(mem["read_"..t](base+64)==max)
 denied(function() mem["write_"..t](base+64,max+1) end)
 denied(function() mem["write_"..t](base+64,-1) end)
end
assert(mem.write_u64(base+64,"0xffffffffffffffff")); assert(mem.read_u64(base+64)=="0xffffffffffffffff")
assert(mem.write_u64(base+64,"18446744073709551615")); assert(mem.read_u64(base+64)=="0xffffffffffffffff")
denied(function() mem.write_u64(base+64,-1) end)
denied(function() mem.write_u64(base+64,1.0) end)
denied(function() mem.write_u64(base+64,"18446744073709551616") end)
for _,t in ipairs({"f32","f64"}) do assert(mem["write_"..t](base+80,1.25)); assert(mem["read_"..t](base+80)==1.25) end
denied(function() mem.write_f32(base+80,1e100) end)
denied(function() mem.write_f64(base+80,0/0) end)
assert(mem.write_str(base+96,"hello")); assert(mem.read_str(base+96,6)=="hello")
assert(mem.read(base+96,6)=="hello\0"); denied(function() mem.write_str(base+96,"a\0b") end)
assert(mem.deref(base+520,{8,16})==string.format("0x%x",base+1040))
assert(mem.read_u32(mem.deref(base+520,{8,16}))==123456)
assert(mem.write_u32(mem.deref(base+520,{8,16}),654321))
assert(mem.export_signature(base+520,8,"auto")=="?? ?? ?? ?? ?? ?? ?? ??")
assert(mem.export_signature(mem.read_u64(base+528),8,"auto")=="?? ?? ?? ?? 1F 20 03 D5")
assert(mem.write_u64(base+120,"0x1")); assert(mem.read(base+120,8)=="\1\0\0\0\0\0\0\0")
local odd=mem.find("0x001",{start=base+120,["end"]=base+128}); assert(#odd==1)
assert(mem.write_u64(base+120,0)); denied(function() mem.deref(base+120,{0}) end)
assert(mem.write_u64(base+120,"0xffffffffffffffff")); denied(function() mem.deref(base+120,{1}) end)
assert(mem.write_u64(base+120,"0x1")); denied(function() mem.deref(base+120,{-2}) end)
denied(function() mem.deref(base+520,{}) end)
denied(function() mem.read_u32(base+131072) end)
for _,r in ipairs(mem.regions({backed="file"})) do
 if r.path:sub(1,1)=="/" then assert(mem.export_offset(r.start,r.path):sub(1,2)=="0x"); break end
end
log.i("m7","edges passed")
'''
        install("m7-edge", source, target, (read, write, logs))
        rpc("run", "m7-edge")
        finished("m7-edge")
        helper.stdin.write("v"); helper.stdin.flush()
        assert helper.stdout.readline().strip() == "654321", "target did not observe typed pointer-chain write"
        wal = root("cat /data/adb/memoryksu/state/writes.log")
        assert " m7-edge " + pid + " com.android.shell " in wal
        print("PASS scan grammar/boundary/roundtrip/filters/typed bounds/u64/deref/WAL", flush=True)
        install("m7-watch", prefix + '''
local calls=0
mem.write_u32(base+264,1)
watch.add(base+264,"u32",10,function(value,old,id)
 calls=calls+1
 assert(value==old+1)
 if calls==1 then mem.write_u32(base+264,3) else assert(calls==2); assert(watch.remove(id)); log.i("watch","two changes") end
end)
script.sleep(30); assert(calls==0)
mem.write_u32(base+264,2)
''', target, (read, write, logs))
        rpc("run", "m7-watch")
        state = finished("m7-watch")
        assert state["console"] == ["I [watch] two changes"], state
        print("PASS worker callback mutation and automatic watch drain", flush=True)
        install("m7-revoke", prefix + 'watch.add(base+264,"u32",10,function() end); log.i("watch","armed")', target, (read, logs))
        rpc("run", "m7-revoke")
        armed_deadline = time.monotonic() + 2
        while True:
            status = rpc("show", "m7-revoke")
            assert status["running"], status
            if "I [watch] armed" in status["console"]:
                break
            assert time.monotonic() < armed_deadline, status
            time.sleep(0.01)
        rpc("revoke", "m7-revoke", "com.android.shell", "read")
        finished("m7-revoke", "permission denied")
        print("PASS watch read revocation fails closed", flush=True)
        install("m7-hook-cancel", prefix + '''
mem.write_u32(base+264,1)
watch.add(base+264,"u32",100,function()
 log.i("watch","hook callback"); while true do end
end)
mem.write_u32(base+264,2)
while true do end
''', target + "runtime_seconds = 1\n", (read, write, logs))
        rpc("run", "m7-hook-cancel")
        state = finished("m7-hook-cancel", "runtime limit exceeded")
        assert "I [watch] hook callback" in state["console"], state
        print("PASS infinite callback dispatched from busy Lua remains cancellable", flush=True)
        install("m7-watch-error", prefix + '''
mem.write_u32(base+264,1)
watch.add(base+264,"u32",10,function() error("callback rejected") end)
mem.write_u32(base+264,2)
while true do pcall(function() script.sleep(10) end) end
''', target, (read, write))
        rpc("run", "m7-watch-error")
        finished("m7-watch-error", "callback rejected")
        print("PASS callback failures cannot be swallowed by nested pcall", flush=True)
        install("m7-unlimited", 'while true do script.sleep(10) end',
                "runtime_seconds = 1\ncapability = time-unlimited\n", (("capability", "time-unlimited"),))
        rpc("run", "m7-unlimited")
        time.sleep(1.1)
        assert rpc("show", "m7-unlimited")["running"]
        rpc("revoke", "m7-unlimited", "capability", "time-unlimited")
        finished("m7-unlimited", "runtime limit exceeded")
        install("m7-stop", 'while true do pcall(function() while true do end end) end',
                "runtime_seconds = 1\ncapability = time-unlimited\n", (("capability", "time-unlimited"),))
        rpc("run", "m7-stop"); rpc("stop", "m7-stop")
        assert not rpc("show", "m7-stop")["running"]
        print("PASS dynamic unlimited revocation preserves original deadline; explicit stop", flush=True)
    finally:
        for name in reversed(installed):
            rpc("stop", name, ok=None)
            rpc("remove", name, ok=None)
        if helper:
            if helper.poll() is None:
                helper.stdin.write("q"); helper.stdin.flush()
                try:
                    helper.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    helper.terminate(); helper.wait(timeout=3)
        if staged:
            root("rm -f " + DEVICE + "/fixture; rmdir " + DEVICE)


if __name__ == "__main__":
    main()
