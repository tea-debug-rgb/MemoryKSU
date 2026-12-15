# Lua API — MemoryKSU

Official Lua **5.4.9**, not LuaJIT. Each run gets an independent VM in the daemon.
A manifest requests access; root administration approves individual requests
([Permissions](Permissions.md)). Every capability call checks the live C++ grant store.
Errors raise Lua errors, catchable with `pcall`, except stop/deadline cancellation cannot
be swallowed by `pcall`. A failed write can have applied a prefix: inspect the error and WAL;
never blindly retry a write.

## Runtime and limits

- Base, table, string, math and utf8 libraries. No os, package, debug, coroutine, dofile,
  loadfile, load, require, string.dump, metatable mutation, collectgarbage or warn.
- `print(message)` is `log.i("print", message)`, requires `logs`, takes one string.
- 64 MiB Lua heap per run, 30-second runtime budget, up to four concurrent runs and 32
  installed scripts. Stop is checked every 1,000 Lua instructions and inside native loops.
  Native standard-library operations are not preempted mid-call.
- Address arguments: nonnegative Lua integer or strict decimal/`0x` hex string. No floating
  addresses, signs, whitespace or NUL suffix. All lengths and PIDs must be Lua integers.
- `mem.attach` does **not** attach a debugger or stop a process. It selects a verified
  user-0 package process and records its start time. Every later call rechecks its identity.
- Process discovery is metadata and needs no package grant. Reading mappings/modules does.
- `script` functions use the implicit lifecycle permission. Sandboxed IO cannot reach
  manifests, script code, other scripts or the grant database.

## Process discovery

| Function | Returns | Permission | Minimal example |
|---|---|---|---|
| `proc.list()` | Array of `{pid,uid,name,package,context}` | implicit metadata | `local all = proc.list()` |
| `proc.by_package(package)` | Same tables, filtered by verified package | implicit metadata | `local p = proc.by_package("com.android.systemui")` |
| `proc.modules(pid)` | Distinct nonempty mapped paths | target `read` | `local modules = proc.modules(p[1].pid)` |

Native processes, isolated UIDs, root targets and other Android users do not acquire a
package grant. Shared-UID packages share an OS security principal: name+UID matching is
not an isolation boundary between packages with the **same UID**.

## Memory

| Function | Returns | Permission | Minimal example |
|---|---|---|---|
| `mem.attach(pid)` | `true` | target `read` **or** `write` | `mem.attach(p[1].pid)` |
| `mem.regions()` | Array of `{start,["end"],perms,path}`; addresses hex strings | selected target `read` | `local r = mem.regions()[1]` |
| `mem.read(addr,length[,via])` | Binary Lua string; 1..1,048,576 bytes | selected target `read` | `local bytes = mem.read(r.start,16)` |
| `mem.write(addr,bytes[,"mem"])` | `true`; binary payload 1..1,048,576 bytes | selected target `write` | `mem.write(address,string.pack("<I4",42))` |
| `mem.scan(pattern,addr,length[,via])` | `matches,truncated`; array of ascending hex addresses | selected target `read` | `local hits,limited = mem.scan("ABC",r.start,64)` |

`via` for reads/scans is `"vm"` (default, process_vm_readv) or `"mem"` (/proc/PID/mem).
Lua writes always use a **pinned /proc/PID/mem descriptor**: exit, exec or PID reuse cannot
redirect the write into a replacement address space. Explicit `"vm"` writes are refused;
the root diagnostic CLI retains both low-level interfaces.

Scans are literal binary matching, including NULs, not wildcard expressions. Pattern length
1..4,096; scan range 1..16,777,216 bytes. Matches may overlap and cross the 64 KiB read
boundary. The first 1,024 matches are returned; `truncated=true` means a 1,025th was found
and the rest of the range was not scanned. An unreadable portion raises an error, never a
silently skipped page. Adjacent reads are not an atomic snapshot of changing memory.

The full range must pass the maps permission preflight. Since the target keeps running,
a concurrent remap/protection change can still produce a short transfer after that check.
Read-only-map refusal is a best-effort preflight, not a way to freeze mappings.

## Logging and console

| Function | Permission | Example |
|---|---|---|
| `log.i(tag,message)` | `logs` | `log.i("demo","ready")` |
| `log.w(tag,message)` | `logs` | `log.w("demo","target gone")` |
| `log.e(tag,message)` | `logs` | `log.e("demo","cannot read")` |

Returns no values. Tags at most 128 bytes, messages at most 4,096, no NUL. The last 256
lines of each run are available through `script show`; daemon logs also receive them.
Script errors always reach administration, even when the script lacks `logs`.

## Overlay

| Function | Permission | Example |
|---|---|---|
| `ui.toast(message)` | `overlay` | `ui.toast("Ready")` |
| `ui.notify(title,body)` | `overlay` | `ui.notify("Demo","Ready")` |

Both return `true` when the daemon accepts an event into the active companion session,
**not** a receipt that Android displayed it. Start the companion floating button first and
approve the script's `overlay` capability in the WebUI. Toasts appear as attributed transient
overlay messages; notifications use the companion's Android notification channel.

Messages must be valid UTF-8 without NUL. Toast messages and notification bodies are at most
2,048 bytes; notification titles at most 256 bytes. Empty strings are allowed. The queue
holds at most 64 pending events; overflow raises `overlay queue full`. No active session
raises `front-end unavailable: no active overlay session`. A stopped, disconnected or killed
companion cannot silently consume output: its lease expires after 15 seconds without polling,
discarding pending events. Revoking overlay access, disabling/removing/replacing a script or
reducing its approval discards that script's daemon-queued output. Events already drained
to the companion (including its bounded display queue) cannot be recalled by a later grant
change. The companion displays each attributed message for six seconds or until dismissed.

The companion needs Android overlay special access and separately approved KernelSU root.
Android notification permission/channel settings control visible notifications. Nothing is
injected into another app. See [companion setup](Build.md#companion-overlay-m4).

```lua
-- manifest: capability = overlay; approve it before running
ui.toast("Ready")
ui.notify("Inspector", "Inspection finished")
```

## Sandboxed files

| Function | Returns | Permission | Example |
|---|---|---|---|
| `io.readfile(filename)` | Binary string, at most 1 MiB | `sandbox-io` | `local s = io.readfile("value.bin")` |
| `io.writefile(filename,data)` | `true`, atomic replacement, at most 1 MiB | `sandbox-io` | `io.writefile("value.bin","saved")` |

Files live in `scripts/<id>/data/`. Filenames are 1..128 ASCII letters/digits/dot/underscore/
hyphen, cannot start with a dot; no separators, NUL or paths. Reads reject links, special
files and non-root-owned files. Writes replace the directory entry atomically and never
follow a symlink. No API creates links or directories.

## Script lifecycle

| Function | Returns | Permission | Example |
|---|---|---|---|
| `script.state()` | `{name,attached,stopping}` | implicit | `local name = script.state().name` |
| `script.stop()` | Stops the current run | implicit | `script.stop()` |
| `script.sleep(milliseconds)` | No values, cancellable 0..10,000 ms | implicit | `script.sleep(100)` |

Top-level return ends a run. Re-running creates a fresh VM; data files and grants persist,
Lua globals do not. Daemon restart does not automatically re-run installed scripts.

## Samples and sources

Module `samples/` and repository `scripts/samples/` contain matching `manifest.conf` and
`script.lua` pairs: `01-hello` (logs only), `02-regions` (read-only mappings),
`03-watch-value` (bounded scan/watch; explicit write opt-in for an app you control),
`04-overlay` (toast, notification and live console; no memory target).

Primary Lua contracts: [manual §4 C API](https://www.lua.org/manual/5.4/manual.html#4),
[§4.6 protected errors and C++ exceptions](https://www.lua.org/manual/5.4/manual.html#4.6),
[lua_Alloc](https://www.lua.org/manual/5.4/manual.html#lua_Alloc),
[lua_sethook](https://www.lua.org/manual/5.4/manual.html#lua_sethook),
[luaL_loadbufferx](https://www.lua.org/manual/5.4/manual.html#luaL_loadbufferx),
[lua_pcall](https://www.lua.org/manual/5.4/manual.html#lua_pcall),
[luaL_requiref](https://www.lua.org/manual/5.4/manual.html#luaL_requiref).
The vendored `.c`/`.h` files are unmodified from
[lua-5.4.9.tar.gz](https://www.lua.org/ftp/lua-5.4.9.tar.gz), archive SHA256
`2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6`
([official checksums](https://www.lua.org/ftp/)). `jni/lua54/SHA256SUMS` pins individual
files; the build compiles only the reachable library subset as C++, with no OS/file/package
library linked. `licenses/Lua.txt` accompanies every module zip.
