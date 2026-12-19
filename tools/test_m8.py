#!/usr/bin/env python3
"""Explicit device integration test for M8 denial, stale review and update boundaries.

Run only after installing the integrated build and enabling MCP on Wi-Fi:
  MEMORYKSU_MCP_TOKEN=... python tools/test_m8.py --adb adb --serial SERIAL --url http://WIFI_IP:PORT/mcp
Default mode uses a unique, no-memory-access script and nonexistent package, never target RAM.
Optional --ipc-fixture tests read/write/scan/export only on a controlled non-root fixture
after explicit temporary permission approval in the normal UI, then removes that grant.
Root approval calls in default mode are deliberate test actions, not MCP approval
functionality. Cleanup removes only this invocation's artifacts. Server settings stay unchanged.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import shlex
import subprocess
import threading
import time
import urllib.error
import urllib.request
import uuid

DAEMON = "/data/adb/modules/memoryksu/bin/memk-sud"


def require(condition, message):
    if not condition:
        raise AssertionError(message)


class Client:
    def __init__(self, args):
        self.args = args
        self.token = os.environ.get(args.token_env)
        require(self.token, "pairing token missing from requested environment variable")
        self.sequence = 0
        self.session = None

    def root(self, *args, ok=True):
        command = shlex.join([DAEMON, "script", *args])
        result = subprocess.run([self.args.adb, "-s", self.args.serial, "shell", "-T", "su", "-c", "sh"],
                                input=command + "\n", text=True, capture_output=True, timeout=15)
        # Do not echo token, source or arbitrary device output on failure.
        try:
            value = json.loads(result.stdout)
        except (ValueError, TypeError) as error:
            raise AssertionError("root command returned non-JSON") from error
        require(value.get("ok") is ok, "unexpected root command approval/denial")
        return value.get("data") if ok else value

    def rpc(self, method, params):
        self.sequence += 1
        request = urllib.request.Request(self.args.url, json.dumps({"jsonrpc": "2.0", "id": self.sequence,
            "method": method, "params": params}).encode(), method="POST", headers={
            "Authorization": "Bearer " + self.token, "Content-Type": "application/json",
            "Accept": "application/json, text/event-stream", "MCP-Protocol-Version": "2025-11-25"})
        if self.session:
            request.add_header("Mcp-Session-Id", self.session)
        try:
            with urllib.request.urlopen(request, timeout=10) as response:
                self.session = response.headers.get("Mcp-Session-Id", self.session)
                data = response.read(4 * 1024 * 1024 + 1)
        except urllib.error.HTTPError as error:
            raise AssertionError("MCP HTTP request failed with status " + str(error.code)) from None
        require(len(data) <= 4 * 1024 * 1024, "MCP response exceeded test bound")
        response = json.loads(data)
        require("error" not in response, "unexpected JSON-RPC error")
        return response["result"]

    def initialized(self):
        request = urllib.request.Request(self.args.url, json.dumps({"jsonrpc": "2.0",
            "method": "notifications/initialized"}).encode(), method="POST", headers={
            "Authorization": "Bearer " + self.token, "Content-Type": "application/json",
            "Accept": "application/json, text/event-stream", "MCP-Protocol-Version": "2025-11-25"})
        if self.session:
            request.add_header("Mcp-Session-Id", self.session)
        with urllib.request.urlopen(request, timeout=10) as response:
            require(response.status == 202, "initialization notification was not accepted")

    def call(self, name, arguments, error=False):
        result = self.rpc("tools/call", {"name": name, "arguments": arguments})
        require(bool(result.get("isError", False)) is error, "unexpected tool approval/denial: " + name)
        return json.loads(result["content"][0]["text"])


def ipc_liveness(client, fixture_path):
    """Controlled RAM round trips with real concurrent UI administrative requests."""
    unique = uuid.uuid4().hex[:16]
    directory = "/data/local/tmp/memoryksu/m8-ipc-" + unique
    package = "com.android.shell"
    fixture = None
    own_reviews = {}
    ready = False

    def shell(command):
        return subprocess.run([client.args.adb, "-s", client.args.serial, "shell", command],
                              capture_output=True, text=True, timeout=15, check=True).stdout.strip()

    def control_loop(stop, started):
        count = 0
        longest = 0
        while not stop.is_set():
            began = time.monotonic()
            for operation in ("list", "reviews", "info"):
                client.root(operation)
            longest = max(longest, time.monotonic() - began)
            count += 1
            started.set()
        return count, longest

    grants = client.root("show", "mcp-agent")
    require(not any(t["package"] == package for t in grants["targets"]),
            "refusing to alter an existing Shell memory grant")
    require(not any(any(t["package"] == package for t in r["targets"])
                    for r in client.root("reviews")), "refusing existing Shell review")
    try:
        # mkdir without -p makes the unique invocation directory collision-safe.
        shell("mkdir -p /data/local/tmp/memoryksu && mkdir " + shlex.quote(directory))
        ready = True
        subprocess.run([client.args.adb, "-s", client.args.serial, "push",
                        fixture_path, directory + "/com.android.shell-fixture"],
                       capture_output=True, timeout=15, check=True)
        shell("chmod 0755 " + shlex.quote(directory + "/com.android.shell-fixture"))
        fixture = subprocess.Popen([client.args.adb, "-s", client.args.serial, "shell", "-T",
                                    directory + "/com.android.shell-fixture"],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE, text=True, bufsize=1)
        fields = fixture.stdout.readline().strip().split()
        require(len(fields) == 3, "controlled non-root fixture failed to initialize")
        pid, address, size = int(fields[0]), int(fields[1], 16), int(fields[2])
        common = {"package": package, "pid": pid}
        client.call("mem_read", {**common, "address": hex(address), "length": 1}, error=True)
        client.call("mem_write", {**common, "address": hex(address + 1040), "data": "31D40000"}, error=True)
        review = next(r for r in client.root("reviews")
                      if r["kind"] == "memory" and any(t["package"] == package for t in r["targets"]))
        own_reviews[review["id"]] = review["revision"]
        print("Review the temporary com.android.shell read/write request in the normal UI.", flush=True)
        input("After explicit approval, press Enter to test only the controlled fixture: ")
        grants = client.root("show", "mcp-agent")
        require(grants["enabled"] and any(t["package"] == package and t["granted"] == 3
                                         for t in grants["targets"]), "fixture grant was not approved")
        stop, started = threading.Event(), threading.Event()
        with concurrent.futures.ThreadPoolExecutor(max_workers=1) as pool:
            controls = pool.submit(control_loop, stop, started)
            try:
                require(started.wait(5), "UI controls failed before memory testing")
                # Each memory tool is called repeatedly while the real IPC client refreshes.
                for _ in range(3):
                    read = client.call("mem_read", {**common, "address": hex(address), "length": 16})
                    require(read["data"] == "41" * 16, "read did not return fixture RAM")
                    client.call("mem_write", {**common, "address": hex(address + 1040), "data": "31D40000"})
                    fixture.stdin.write("v")
                    fixture.stdin.flush()
                    require(fixture.stdout.readline().strip() == "54321", "fixture did not observe the write")
                    scan = client.call("mem_scan", {**common, "pattern": "DE AD BE ? ? ? ? E0 00 00",
                        "opts": {"start": hex(address), "end": hex(address + size),
                                 "max_bytes": size, "max_results": 16}})
                    require(hex(address + 65534).lower() in [hit.lower() for hit in scan["addresses"]],
                            "scan missed the fixture's cross-chunk signature")
                    signature = client.call("mem_export", {**common, "address": hex(address + 65534), "length": 10})
                    require(signature["signature"] == "DE AD BE 12 34 56 78 E0 00 00",
                            "signature export did not match fixture RAM")
            finally:
                stop.set()
            count, longest = controls.result(timeout=15)
        require(count >= 1, "no concurrent UI IPC cycle completed")
        print(f"PASS all four MCP memory tools; {count} concurrent UI IPC cycles, "
              f"longest {longest:.3f}s", flush=True)
    finally:
        if fixture is not None:
            if fixture.poll() is None:
                try:
                    fixture.stdin.write("q")
                    fixture.stdin.flush()
                    fixture.communicate(timeout=5)
                except (BrokenPipeError, subprocess.TimeoutExpired):
                    fixture.kill()
                    fixture.communicate(timeout=5)
        for review in client.root("reviews"):
            if own_reviews.get(review["id"]) == review["revision"]:
                client.root("review-reject", review["id"], review["revision"])
        # Remove only this invocation's previously absent test permission bits.
        if ready:
            client.root("revoke", "mcp-agent", package, "read")
            client.root("revoke", "mcp-agent", package, "write")
            shell("rm -f " + shlex.quote(directory + "/com.android.shell-fixture")
                  + " && rmdir " + shlex.quote(directory))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--adb", default="adb")
    parser.add_argument("--serial", required=True)
    parser.add_argument("--url", required=True)
    parser.add_argument("--token-env", default="MEMORYKSU_MCP_TOKEN")
    parser.add_argument("--ipc-fixture", help="Run only UI IPC/memory liveness checks using a built test_m7_fixture")
    args = parser.parse_args()
    require(args.url.startswith("http://") and args.url.endswith("/mcp"), "use the opt-in LAN /mcp URL")
    client = Client(args)
    client.rpc("initialize", {"protocolVersion": "2025-11-25", "capabilities": {},
                              "clientInfo": {"name": "memoryksu-m8-edges", "version": "1"}})
    client.initialized()
    if args.ipc_fixture:
        ipc_liveness(client, args.ipc_fixture)
        return
    unique = uuid.uuid4().hex[:16]
    name = "m8-review-" + unique
    package = "com.memoryksu.m8" + unique
    source1 = "local answer = 21 * 2\n"
    source2 = "local answer = 6 * 7\n"
    manifest = ("name = " + name + "\ntarget = " + package
                + "\nruntime_seconds = 1\ncapability = mcp-run\ncapability = time-unlimited\n")
    created = {}
    own_hashes = {hashlib.sha256((str(len(manifest)) + "\n" + manifest + source).encode()).hexdigest()
                  for source in (source1, source2)}
    initial_scripts = client.root("list")
    initial_reviews = client.root("reviews")
    require(not any(entry["name"] == name for entry in initial_scripts), "refusing test script ID collision")
    require(not any(r["name"] == name or any(t["package"] == package for t in r["targets"])
                    for r in initial_reviews), "refusing test review ID/package collision")
    memory_grants = client.root("show", "mcp-agent")
    require(not any(t["package"] == package for t in memory_grants["targets"]), "refusing test package grant collision")
    try:
        index = client.call("api_docs", {})
        categories = {entry["name"]: entry for entry in index["categories"]}
        require({"memory", "pattern", "ptr", "watch"} <= categories.keys(),
                "API index omitted implemented categories")
        require("watch.add" in categories["watch"]["functions"], "API index omitted watch registration")
        memory_docs = client.call("api_docs", {"category": "memory"})
        require(memory_docs["text"].startswith("## Memory\n")
                and "### `mem.read(" in memory_docs["text"],
                "memory category returned an index or unrelated document")
        for selector, expected in (("read_u32", "mem.read_u32"), ("mem.read_u32", "mem.read_u32"),
                                   ("watch.add", "watch.add")):
            function_docs = client.call("api_docs", {"function": selector})
            require(function_docs["function"] == expected
                    and function_docs["text"].startswith("### `" + expected + "(")
                    and "**Gate:**" in function_docs["text"],
                    "function lookup did not return its complete reference subsection")
            require("## Category index" not in function_docs["text"] and not function_docs["truncated"],
                    "function lookup returned an index or clipped a small subsection")
        watch_docs = client.call("api_docs", {"category": "watch"})
        require("### `watch.add(" in watch_docs["text"] and "### `watch.remove(" in watch_docs["text"],
                "watch category omitted documented lifecycle operations")
        fuzzy = client.call("docs_search", {"query": "pollng"})
        require(any("polling" in hit["snippet"].lower() for hit in fuzzy["results"]),
                "fuzzy docs search did not resolve a one-character typo")
        client.call("api_docs", {"category": "../../state/grants.conf"}, error=True)
        client.call("api_docs", {"function": "../../state/grants.conf"}, error=True)
        first = client.call("script_install", {"manifest": manifest, "source": source1})
        created.setdefault(first["id"], set()).add(first["revision"])
        reviews = client.root("reviews")
        review = next(r for r in reviews if r["id"] == first["id"])
        require(review["source"] == source1 and review["manifest"] == manifest, "review omitted complete request")
        require(review["capabilitiesRequested"] == 24 and review["runtimeSeconds"] == 1, "review omitted runtime grants")
        client.call("script_run", {"name": name}, error=True)
        updated = client.call("script_install", {"manifest": manifest, "source": source2})
        created.setdefault(updated["id"], set()).add(updated["revision"])
        require(updated["revision"] != first["revision"], "changed content reused an approval revision")
        updated_review = next(r for r in client.root("reviews") if r["id"] == updated["id"])
        require(updated_review["source"] == source2 and updated_review["manifest"] == manifest,
                "updated review omitted complete new request")
        require(isinstance(updated_review["diff"], str) and updated_review["diff"],
                "updated review omitted its diff")
        client.root("review-approve", updated["id"], updated["revision"], "32", ok=False)
        client.root("review-approve", first["id"], first["revision"], "24", ok=False)
        client.root("review-reject", first["id"], first["revision"], ok=False)
        client.root("review-approve", updated["id"], updated["revision"], "0", package + "=0")
        status = client.root("show", name)
        require(not status["enabled"] and status["capabilitiesGranted"] == 0 and not status["unlimited"],
                "review approval enabled or silently broadened a script")
        require(status["contentHash"] in own_hashes, "installed metadata omitted the stable bundle hash")
        unchanged = client.call("script_install", {"manifest": manifest, "source": source2})
        require(unchanged.get("unchanged") is True,
                "identical MCP content created a review because its approval revision differs from its hash")
        client.root("enable", name)
        client.call("script_run", {"name": name}, error=True)
        client.root("grant", name, "capability", "mcp-run")
        client.call("script_run", {"name": name})
        client.root("disable", name)
        client.call("script_run", {"name": name}, error=True)
        update = client.call("script_install", {"manifest": manifest, "source": source1})
        created.setdefault(update["id"], set()).add(update["revision"])
        client.call("script_run", {"name": name}, error=True)
        client.root("approve", name, status["revision"], "24", ok=False)
        current = client.root("show", name)
        require(current["capabilitiesGranted"] == 0 and not current["enabled"], "pending update retained old permissions")
        client.root("review-approve", update["id"], update["revision"], "24")
        current = client.root("show", name)
        require(not current["enabled"] and current["unlimited"], "explicit unlimited grant was not reflected accurately")
        client.call("script_run", {"name": name}, error=True)
        # Malformed scans/exports must not prompt the user for package access.
        invalid_scans = [
            {"pattern": "EX AM PL"}, {"pattern": "DE AD BE", "opts": False},
            {"pattern": "DE", "opts": {"start": "0x20", "end": "0x10"}},
            {"pattern": "DE", "opts": {"max_bytes": 0}},
            {"pattern": "DE", "opts": {"prot": "z"}},
            {"pattern": "DE", "opts": {"backed": "device"}},
            {"pattern": "DE", "opts": {"min_size": 20, "max_size": 10}},
            {"pattern": "DE", "opts": {"module": "libx.so\0"}},
        ]
        for invalid in invalid_scans:
            client.call("mem_scan", {"package": package, "pid": 1, **invalid}, error=True)
        invalid_exports = [
            {"module": 1}, {"module": ""}, {"module": "libx.so", "length": 1},
            {"module": "libx.so\0"}, {"length": 0}, {"length": 2, "mask": "x"},
            {"length": 1, "mask": "z"}, {"length": 1, "mask": False},
        ]
        for invalid in invalid_exports:
            client.call("mem_export", {"package": package, "pid": 1, "address": "0x0", **invalid}, error=True)
        unexpected = [r for r in client.root("reviews") if r["kind"] == "memory"
                      and any(t["package"] == package for t in r["targets"])]
        for review in unexpected:
            created.setdefault(review["id"], set()).add(review["revision"])
        require(not unexpected, "invalid memory call created a user review")
        # New package bits must create a failed review, never touch root pid 1.
        client.call("mem_read", {"package": package, "pid": 1, "address": "0x0", "length": 1}, error=True)
        memory1 = next(r for r in client.root("reviews") if r["kind"] == "memory" and any(t["package"] == package for t in r["targets"]))
        created.setdefault(memory1["id"], set()).add(memory1["revision"])
        require(memory1["targets"][0]["requested"] == 1, "read request broadened memory permission")
        client.call("mem_write", {"package": package, "pid": 1, "address": "0x0", "data": "DEADBE"}, error=True)
        memory2 = next(r for r in client.root("reviews") if r["id"] == memory1["id"])
        created.setdefault(memory2["id"], set()).add(memory2["revision"])
        require(memory2["revision"] != memory1["revision"] and memory2["targets"][0]["requested"] == 3,
                "new package bit did not require a fresh exact review")
        client.root("review-approve", memory1["id"], memory1["revision"], "0", package + "=1", ok=False)
        # Invalid nonhex must be rejected before it can create another request.
        client.call("mem_write", {"package": package, "pid": 1, "address": "0x0", "data": "EXAMPL"}, error=True)
        after = next(r for r in client.root("reviews") if r["id"] == memory2["id"])
        require(after["revision"] == memory2["revision"], "invalid bytes replaced the review")
        print("M8 permission denial, stale approvals, complete review and pending updates passed")
    finally:
        for review in client.root("reviews"):
            if review["id"] in created and review["revision"] in created[review["id"]]:
                client.root("review-reject", review["id"], review["revision"])
        installed = client.root("list")
        own = next((entry for entry in installed if entry["name"] == name), None)
        if own is not None:
            require(own["contentHash"] in own_hashes, "test script changed externally; refusing cleanup")
            client.root("remove", name)


if __name__ == "__main__":
    main()
