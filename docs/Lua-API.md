# Lua API — MemoryKSU

MemoryKSU embeds official **Lua 5.4.9**, not LuaJIT. Scripts execute in independent
VMs in the root daemon, not in the WebUI, companion or target process. The APIs below
are already implemented; there is no shell, injection, debugger attach or native-module API.

## Category index

| Category | Exposed functions |
|---|---|
| [Process discovery](#process-discovery) | `proc.list`, `proc.by_package`, `proc.modules` |
| [Memory](#memory) | `mem.attach`, `mem.regions`, `mem.read`, `mem.write`, `mem.scan` |
| [Patterns and exports](#patterns-and-exports) | `mem.find`, `mem.export_offset`, `mem.export_signature` |
| [Typed memory](#typed-memory) | `mem.read_u8/u16/u32/u64/f32/f64/str`, corresponding `mem.write_*` |
| [Pointer chains](#pointer-chains) | `mem.deref` |
| [Polling watches](#polling-watches) | `watch.add`, `watch.remove` |
| [Logging and console](#logging-and-console) | `print`, `log.i`, `log.w`, `log.e` |
| [Overlay](#overlay) | `ui.toast`, `ui.notify` |
| [Sandboxed files](#sandboxed-files) | `io.readfile`, `io.writefile` |
| [Script lifecycle](#script-lifecycle) | `script.state`, `script.stop`, `script.sleep` |
| [Lua runtime](#runtime-types-and-errors) | Restricted base, `table`, `string`, `math`, `utf8`; cancellation-aware `pcall` |

Start with [Your first script](#your-first-script-webui), then use the reference and
[controlled-fixture examples](#controlled-fixture-memory-examples). All memory-write
examples target only the repository's disposable fixture, never SystemUI or a live app.

## Your first script: WebUI

Prerequisites: MemoryKSU is installed and its daemon is available; open the module's
WebUI inside KernelSU Manager. A regular desktop browser does not provide KernelSU's
administration bridge. The companion is **not required** for this first script.

1. Create a plain-text file named **`manifest.conf`**:

   ```ini
   name = first-script
   version = 1.0
   description = Logs a greeting and demonstrates a denied capability
   capability = logs
   capability = sandbox-io
   ```

2. Create **`script.lua`** beside it:

   ```lua
   print("Hello from MemoryKSU")
   local state = script.state()
   log.i("first", "Script: " .. state.name .. "; attached PID: " .. state.attached)

   -- Deliberately request but do not approve sandbox-io on the first run.
   local ok, result = pcall(io.writefile, "example.bin", "hello\0world")
   if ok then
       log.i("first", "Sandbox write approved")
   else
       log.w("first", "Expected denial: " .. tostring(result))
   end
   ```

   Save the manifest as printable ASCII with LF line endings, and Lua as UTF-8 text
   without NUL bytes in the source file. The Lua escape `\0` above creates a NUL in
   the runtime string; it is not a literal NUL in the source.

3. In **Scripts → Install from files**, choose the **Manifest file** and **Lua file**,
   or paste their contents into **Manifest text** and **Lua source**. Review both,
   then press **Install disabled**. The WebUI normalizes line endings to LF.
   Syntax/manifest errors reject the import; installation does not execute the script.
4. Find `first-script`. It starts **Disabled**, with **logs denied** and
   **sandbox-io denied**. Open **Permissions**. There are no package targets.
   Check **Console output** (`logs`); leave **Own sandbox files** (`sandbox-io`)
   unchecked. Press **Save permissions**. Saving neither enables nor runs code.
5. Press **Disabled** to switch to **Enabled**, then **Run**. In **Console**, choose
   `first-script`. The tab polls while visible and shows the greeting, state and
   expected `permission denied: ... sandbox-io ...` warning. The denied call creates
   no file. This is a caught capability error, so the script can finish normally.
   **History** records permission changes, run outcomes and denials independently
   of the script's `logs` approval.
6. Optional: approve **Own sandbox files**, save, and run again. The same call now
   returns `true` and creates/replaces `example.bin` inside this script's data sandbox.
   To demonstrate an **uncaught** denial without editing code, uncheck **Console
   output**, save and run: the initial `print` fails. Console's run-error display
   still reports the permission error even though no script log line was allowed.
7. Use **Stop** while a run is active, or switch **Enabled** off to stop and disable
   it. **Remove** requires confirmation and deletes code, approvals and sandbox files.

Every source replacement resets **all** approvals and leaves the script disabled;
stop a running script before replacing it. Re-review its contents and grants, then
enable and run again. A top-level return or the end of `script.lua` ends ordinary execution;
active watches keep the same run alive to service callbacks on its owning worker.
Removing the last watch finishes that run. There is no automatic rerun. See [Permissions](Permissions.md)
for the complete grant and administration model.

### Manifest essentials

Only `name` is required. `version` and `description` are optional, single-use text
values. Use one line per capability or package operation:

```ini
name = owned-reader
version = 1.0
description = Reads an app I control
target = com.example.ownedapp
read = com.example.ownedapp
capability = logs
```

Leading/trailing ASCII spaces are trimmed. `target`
declares a package but grants nothing. `read` and `write` request **independent** bits
for that target; write does not imply read. `capability` accepts `logs`, `overlay`, `sandbox-io`, `time-unlimited` and `mcp-run`.
To request multiple capabilities, repeat the key with distinct values.
`runtime_seconds` is an optional integer 1..3600, default 30. Only a requested and
currently user-approved `time-unlimited` capability removes that deadline; requesting
it alone does not. Revocation restores the original deadline, not a fresh budget.
`mcp-run` separately allows an agent to start the script; Lua cannot approve either.
Zero targets is valid. Target/request order is irrelevant.

The manifest is at most 64 KiB, printable ASCII and LF only (no tabs, CR or BOM).
Blank lines and full-line `#` comments are allowed, not inline comments. Script names
are 1..64 ASCII letters/digits/dot/underscore/hyphen, cannot start with a dot or contain
`..`. Up to 16 distinct targets are allowed. A package name is 1..255 bytes, with
nonempty dot-separated segments beginning with an ASCII letter and continuing with
letters, digits or underscore. Requests must name declared targets. Unknown keys,
empty values, duplicate scalar/target/request/capability entries and invalid names
are errors. Lua source is at most 1 MiB and must pass the text-only Lua syntax loader.
A name identifies the installed script: importing that name replaces its code, not
an additional copy.

## Runtime, types and errors

- Available standard libraries: restricted base (`_G`), `table`, `string`, `math`,
  `utf8`. They follow the [Lua 5.4 manual](https://www.lua.org/manual/5.4/), except for
  the explicit overrides here. `io` is **only** the two sandbox functions below,
  not Lua's standard file library.
- Unavailable: `os`, `package`, `debug`, `coroutine`, `dofile`, `loadfile`, `load`,
  `require`, `xpcall`, `setmetatable`, `getmetatable`, `collectgarbage`, `warn`,
  `string.dump`. There is no `io.open`, `io.popen`, network or shell interface.
  Automatic garbage collection still operates. `print` and `pcall` are overridden.
- Each run has a **64 MiB Lua-allocator heap limit** and its manifest's
  **`runtime_seconds` wall-clock budget** (default 30 seconds), including sleeps
  and watch callbacks. A live user-granted `time-unlimited` capability removes the
  cap, never Stop or permission checks. Revoking it reuses the original deadline.
  This is not a 64 MiB limit on all native daemon memory.
  At most four scripts run concurrently, at most one run per installed script,
  and at most 32 scripts are installed. Run failures are asynchronous: accepting
  **Run** does not mean the script completed successfully.
- Cancellation is checked every 1,000 Lua VM instructions, in cancellable native
  operations and at scan chunk boundaries. `script.sleep` checks about every 10 ms.
  Native standard-library operations and kernel/file transfers are not interrupted
  mid-call; the runtime budget is not a hard real-time preemption guarantee.
- The custom bridges raise Lua errors, not `(nil, error)` results, on invalid
  arguments, missing approvals, target changes, inaccessible memory or IO failures.
  Successful return shapes are listed below. No-value returns differ from `false`.
  Validation can fail before the permission check, so a denied call with malformed
  arguments may report an argument error first.
- `pcall(f, ...)` normally returns `true, ...results` or `false, errorObject`, as in
  [Lua's protected-call contract](https://www.lua.org/manual/5.4/manual.html#pdf-pcall).
  MemoryKSU checks cancellation before and after the protected body: **Stop, deadline
  expiry and `script.stop()` propagate out of every enclosing `pcall`**. Do not rely
  on code after a protected call for cancellation cleanup. `xpcall` is unavailable.
- Permission failures start with `permission denied:`. The live C++ grant check
  requires an enabled script, matching manifest identity, a requested operation,
  and the current user approval. Package calls additionally require the declared
  verified target. Approval revocation affects subsequent checks, not a rollback
  of an already performed operation. No Lua API can enable itself or change grants.
  Discovery and lifecycle functions have no capability-store gate; they are usable
  during an administratively enabled run without extra manifest capabilities.
- Uncaught errors reach the administrative run-error display even without `logs`.
  A caught denial is still security metadata; durable denial records are bounded to
  the first eight per run. Do not catch-and-retry denied calls in a tight loop.

### Argument and address precision

Signatures below use `?` for optional parameters; omit them or pass `nil` where a
mode default is documented. Arrays are ordinary **1-based Lua tables**, including
empty tables for no results. `Process`, `Region` and `Address` below describe return
shapes, not Lua classes or constructors.

`proc.*` and `mem.*` enforce their stated argument counts. PIDs and memory lengths
must have Lua's **integer subtype**: `12` is accepted, `12.0` and `"12"` are not.
PIDs are positive and fit native `pid_t` (on the shipped Android target, at most
2,147,483,647). Memory bytes, scan patterns, package names and mode arguments must
be actual Lua strings, not numbers.

An `Address` argument is either a nonnegative Lua integer or an exact unsigned
64-bit decimal/hex string (`"1234"`, `"0x4d2"`, `"0X4D2"`). No sign, whitespace,
separator, empty hex suffix, embedded NUL or trailing text is allowed. Floats are
rejected even when integral. Additionally, `addr + length` must not exceed the
interface limit: native `uintptr_t` maximum for `"vm"`, signed `off_t` maximum for
`"mem"` (2^63−1 on the shipped arm64 build). Overflow is an argument error.

The shipped Lua configuration uses signed 64-bit integers and double-precision
floats. Integer arithmetic is exact **within range**, but wraps on overflow;
floating-point arithmetic cannot represent all integers above 2^53 exactly.
Keep returned addresses as hex **strings** when passing them back. Do not use
`+ 0.0`, `/`, `%f`, or a float intermediate for address calculations. For small
offsets on a verified address that fits a positive Lua integer, use:

```lua
local base = assert(math.tointeger(tonumber(region.start)), "Address needs string handling")
assert(base >= 0 and base <= math.maxinteger - 32, "Address offset would overflow")
local next_address = base + 32
```

Here `region` must come from `mem.regions()` after an authorized attach. If an
address does not fit the positive signed-integer range, keep it as a string;
there is no built-in unsigned address-arithmetic helper. Decimal strings outside
that range may convert through a rounded float; hexadecimal conversion may wrap
into a negative signed integer. Neither is a safe way to recover an unsigned
address for arithmetic. See [Lua values and types](https://www.lua.org/manual/5.4/manual.html#2.1)
and [numeral/conversion rules](https://www.lua.org/manual/5.4/manual.html#3.4.3).

Logging, overlay and sandbox-string parameters use Lua's `luaL_checklstring`:
numbers can be coerced to strings; other types fail. Prefer explicit strings.
Those bridges, and lifecycle functions, do not reject trailing extra arguments;
extras are ignored, **not** joined or interpreted as options. `script.sleep`
uses `luaL_checkinteger`, which also accepts values exactly convertible to an
integer (for example `100.0` or `"100"`), unlike memory lengths/PIDs.

## Process discovery

`Process = {pid=integer, uid=integer, name=string, package=string, context=string}`.
`name` is the command-line process name, including any `:suffix`. `package` is the
verified package or `""`; `context` is the SELinux context or `""` if unavailable.
Discovery is a changing metadata view, not a reservation of a PID.

### `proc.list() -> Process[]`

**Gate:** no package or capability grant. Returns discoverable live processes sorted
by ascending PID; processes that cannot be identified during enumeration are skipped.
The array can include native/root processes with no usable package identity. `/proc`
enumeration failure raises `proc.list failed: ...`.

```lua
local processes = proc.list()
```

### `proc.by_package(package: string) -> Process[]`

**Gate:** no package or capability grant. Filters discovery by exact **verified**
package; the array is PID-sorted and may be empty. A package string must be nonempty
and contain no NUL. The binding does not validate the full manifest package grammar.
Discovery failures raise `proc.by_package failed: ...`.

```lua
local candidates = proc.by_package("com.example.ownedapp")
```

This queries metadata only; replace the example package with the package you own.
Do not assume `candidates[1]` is its main process. Compare `name` to the process
name you intend, and account for empty results or multiple `:service` processes.

### `proc.modules(pid: integer) -> string[]`

**Gate:** verified target's **read** request and live approval; no attach required.
Returns distinct nonempty `path` fields from that PID's maps, in first-mapping order.
These are **strings, not module objects**: no `.base`, `.size`, `.name`, offset or
symbol lookup. The strings can include pseudo-paths such as `[heap]`, not just
shared libraries. Use `mem.regions()` for mapping boundaries and permissions;
a library may occupy several mappings. Maps/parse failures raise `proc.modules
failed: ...`; invalid target/grant raises a permission error. Identity/grant are
rechecked after reading maps.

```lua
-- fixture_pid is the exact current PID from the controlled-fixture setup below.
local paths = proc.modules(fixture_pid)
```

### Target identity and safe discovery

Memory access rejects root-owned processes and processes without a verified user-0
package identity. Package verification matches the command-line package (before
`:suffix`) and UID against Android's package database. Native processes, isolated
UIDs and other Android users do not become authorized merely by choosing a name.
Missing/unreadable identity metadata can make an otherwise present target unavailable.
Shared-UID packages share an OS security principal: a same-UID process can choose its
name, so this is **not** an isolation boundary within a shared UID. Grant only the
specific target/operation needed.

Read-only discovery example: run your own app first; import this as `script.lua`
with the `owned-reader` manifest above and approve only its read and logs requests.
It selects an exact main-process name, never a guessed PID, and reads only maps:

```lua
local package_name = "com.example.ownedapp" -- change this and the manifest together
local selected
for _, process in ipairs(proc.by_package(package_name)) do
    if process.name == package_name then selected = process; break end
end
assert(selected, "Owned app main process is not running or not identifiable")
mem.attach(selected.pid)
for _, region in ipairs(mem.regions()) do
    log.i("maps", region.start .. "-" .. region["end"] .. " " .. region.perms .. " " .. region.path)
end
```

## Memory

`mem.attach` selects one PID **per run**; it does not attach a debugger, stop, freeze
or inject into the process. A later successful attach replaces the selection.
Selection is checked by PID/start time and current package identity/grants on later
operations; operations also revalidate around transfers/maps. A disappearing or
reused PID fails, rather than automatically attaching to a replacement. These checks
do not make separately performed reads atomic against exec/remaps or target changes.

### `mem.attach(pid: integer) -> true`

**Gate:** target **read OR write**, not both. Records the verified target PID and
start time. Invalid/unidentifiable/root/unapproved targets raise `permission denied:
...`. A write-only grant permits attach and write, **not** regions/modules/read/scan.

```lua
-- Requires the controlled fixture and its approved read or write grant.
assert(mem.attach(fixture_pid))
```

### `mem.regions(filters: table?) -> Region[]`

**Gate:** attached target **read**. Each record is
`{start=hexString, ["end"]=hexString, perms=string, path=string}`. The range is
**start-inclusive, end-exclusive**; `path` can be empty or a pseudo-path. `perms`
is four characters: `r/-`, `w/-`, `x/-`, and `s` (shared) or `p` (private).
Maps/parse errors raise `mem.regions failed: ...`. Maps input is limited to **8 MiB**
for regions/modules and memory preflight; malformed or overlapping maps are errors.
Use `region["end"]`, since `end` is a Lua keyword. This is a maps snapshot, not a
guarantee of later readability.

```lua
local regions = mem.regions() -- after the authorized fixture attach
```

### `mem.read(addr: Address, length: integer, via: string? = "vm") -> string`

**Gate:** attached target **read**. Returns exactly `length` raw bytes, including
NULs, on success. Length is **1..1,048,576**. `via` is `"vm"` (default,
`process_vm_readv`) or `"mem"` (`/proc/PID/mem`). The latter opens a read/write
proc-mem descriptor internally, but the Lua operation is still a **read** and
requires only read approval. OS/SELinux access can differ between interfaces.
The whole requested range must pass readable-map preflight. Unmapped/unreadable
ranges, OS errors and short transfers raise `mem.read failed: ...`; no partial
string is returned.

```lua
local bytes = mem.read(base, 4) -- base is the fixture's published buffer address
```

### `mem.write(addr: Address, bytes: string, via: string? = "mem") -> true`

**Gate:** attached target **write**, independently of read. Binary payload length
is **1..1,048,576**. Omit `via`, pass `nil`, or pass `"mem"`; **`"vm"` writes
are refused** with `writes require pinned 'mem' access; 'vm' is unsafe`.

Lua writes always use a **pinned `/proc/PID/mem` descriptor**, opened before final
identity/grant checks, so exit, exec or PID reuse cannot redirect the transfer into
a replacement address space. The full range must pass writable-map preflight;
read-only maps are refused even if the kernel's proc-mem interface could force a write.
The daemon records a write-ahead intent (script id, verified package, PID, address,
length and interface) **before** the transfer and an outcome with actual byte count.
If the intent cannot be logged, the write is refused. Administrative History exposes
write activity; the WAL is `/data/adb/memoryksu/state/writes.log`.

```lua
-- ONLY in the fixture-only write example below, with its exact PID/base and grants.
assert(mem.write(base + 32, string.pack("c4", "WXYZ"), "mem"))
```

A raised error does **not** prove no bytes changed: a short transfer can have written
a prefix, or post-transfer identity/grant revalidation can fail after a full transfer.
No automatic rollback is provided. Inspect the error, target and WAL; **never blindly
retry**. Preflight cannot freeze the target: concurrent remapping/protection changes
can still cause failures or short transfers. Do not write to arbitrary mapping starts,
addresses copied from another run, scan hits without an ownership protocol, SystemUI,
or any other live application.

### `mem.scan(pattern: string, addr: Address, length: integer, via: string? = "vm") -> Address[], boolean`

**Gate:** attached target **read**. Pattern is **1..4,096 bytes**; range length is
**1..16,777,216 bytes**. `via` accepts the same read modes/default as `mem.read`.
The two results are `matches, truncated`: ascending hex-string match addresses and
a boolean. Matching is **literal binary**, including NULs, not Lua patterns, regex,
hex text decoding or wildcards. Matches may overlap and cross 64 KiB chunk boundaries.
A pattern longer than the range is valid and produces no matches after reading it.

```lua
local hits, truncated = mem.scan(string.char(0xaa, 0xde, 0xca, 0xfe, 0xba, 0xbe, 0x11, 0x22), base, 131072)
```

The first **1,024** matches are retained. `truncated=true` means a **1,025th** was
found and scanning returned early; `false` means the requested range was scanned
without exceeding the cap (even if it contained exactly 1,024 matches).
Each visited read chunk gets readable-map preflight and identity/grant revalidation;
there is **no upfront validation of all later chunks**. An unreadable visited chunk
raises `mem.scan failed: ...`, not a skipped page or partial-match return. Early
truncation says nothing about unreadable pages later in the unvisited range.
Adjacent reads are not an atomic snapshot of changing memory.

### Region filters

`mem.regions(filters)` and `mem.find(pattern, opts)` share these optional fields;
all supplied conditions are combined with AND:

| Field | Meaning |
|---|---|
| `prot` | String of required flags: `r`, `w`, `x`, `s` (shared), `p` (private); e.g. `"rw"` does not forbid executable |
| `module` | Exact maps pathname or basename, e.g. `"libowned.so"` |
| `min_size`, `max_size` | Inclusive unsigned mapping-size bounds (Address integer/string form) |
| `backed` | `"file"` for nonzero maps inode, `"anon"` for zero inode |
| `readable`, `writable`, `executable`, `shared` | Optional booleans requiring the exact flag value |
| `anonymous` | Optional boolean: empty/bracket pseudo-path versus a named path |
| `path` | Literal pathname substring |

`backed="anon"` uses the kernel's inode field; it includes BSS and other inode-free
pseudo mappings, not just heap. `anonymous` is a pathname classification instead.
An empty table selects every mapping. Invalid flags, backing modes and reversed size
bounds raise errors. Region enumeration does not read the mapped bytes.

```lua
local writable = mem.regions({prot="rw", backed="anon", min_size=64})
```

## Patterns and exports

### `mem.find(pattern: string, opts: table?) -> Address[], boolean`

**Gate:** attached target **read**. Accepts strict hexadecimal numeric literals
or byte/wildcard signatures, not the binary input of `mem.scan`.
Options include the region filters above, `start`, `["end"]`, `max_bytes`
(default 16 MiB, max 256 MiB), `max_results` (default 1,024, max 65,536),
and `access="vm"|"mem"`. Bounds/limits and matching behavior are defined in
[Signature syntax](Signature-Syntax.md#find). The second result reports truncation.
Only readable selected mappings are visited; a failed visited read aborts.

```lua
local hits, truncated = mem.find("DE AD BE ? ? ? ? E0 00 00", {prot="rw", backed="anon"})
```

### `mem.export_offset(addr: Address, module: string) -> string`

**Gate:** attached target **read**. Returns lower-case hex displacement from the
selected arm64 ELF module's lowest loaded `PT_LOAD` page. Resolves exact path or
unambiguous basename, reads bounded mapped ELF headers, and fails instead of guessing
when the module/header/load instance is ambiguous or unavailable.
See [module base semantics](Signature-Syntax.md#export-offset).

```lua
local offset = mem.export_offset(address_in_owned_module, "libowned.so")
```

### `mem.export_signature(addr: Address, length: integer, mask: table|string?) -> string`

**Gate:** attached target **read**. Length 1..4,096. Returns uppercase bytes and
`??` tokens. No mask keeps all bytes; a boolean array (true=keep, false=mask), an
`x`/`?` string per byte, or `"auto"` selects masking. Auto mode heuristically masks
aligned mapped pointers and AArch64 immediate instructions; it is not guaranteed stable.
See [mask semantics and cautions](Signature-Syntax.md#export-signature).

```lua
local signature = mem.export_signature(base, 4, {true, false, false, true})
```

## Typed memory

All typed transfers are **little-endian** on the supported arm64 target, allow
unaligned addresses, and use the same maps, live permission, identity and cancellation
checks as byte access. Writes always use pinned proc-mem and the same WAL path.
There is no unchecked typed-write API. Typed functions enforce their exact argument
counts; no optional access-mode argument is accepted.

Unsigned u8/u16/u32 reads return Lua integers. **u64 always returns an exact
lower-case hex string**, including small values. Its writer accepts the Address
unsigned integer/decimal/hex-string form; negative integers, floats, overflow and
inexact number conversions are rejected. Keep large u64 values as strings.
Other unsigned writers require Lua's integer subtype and the corresponding range.
Float writers accept actual Lua numbers only, reject nonfinite/overflowing values,
and f32 rounds to native float precision. Float reads preserve target IEEE values
including NaN/infinity; Lua NaN compares unequal even to itself.

### `mem.read_u8(addr: Address) -> integer`

**Gate:** **read**. Example: `local value = mem.read_u8(base)` (0..255).

### `mem.read_u16(addr: Address) -> integer`

**Gate:** **read**. Example: `local value = mem.read_u16(base)` (0..65,535).

### `mem.read_u32(addr: Address) -> integer`

**Gate:** **read**. Example: `local value = mem.read_u32(base)` (0..4,294,967,295).

### `mem.read_u64(addr: Address) -> string`

**Gate:** **read**. Example: `local exact = mem.read_u64(base)`; never a rounded float.

### `mem.read_f32(addr: Address) -> number`

**Gate:** **read**. Example: `local value = mem.read_f32(base)`.

### `mem.read_f64(addr: Address) -> number`

**Gate:** **read**. Example: `local value = mem.read_f64(base)`.

### `mem.read_str(addr: Address, max: integer) -> string`

**Gate:** **read**. Reads exactly `max` bytes (1..1,048,576), returns the prefix
before the first NUL, or the whole buffer if no NUL. The **whole bounded range**
must be readable, even when a terminator occurs early. No Unicode conversion.
Example: `local text = mem.read_str(base, 32)`.

### `mem.write_u8(addr: Address, value: integer) -> true`

**Gate:** **write**. Range 0..255. Fixture-only example: `mem.write_u8(base, 42)`.

### `mem.write_u16(addr: Address, value: integer) -> true`

**Gate:** **write**. Range 0..65,535. Fixture-only example: `mem.write_u16(base, 42)`.

### `mem.write_u32(addr: Address, value: integer) -> true`

**Gate:** **write**. Range 0..4,294,967,295. Fixture-only example: `mem.write_u32(base, 42)`.

### `mem.write_u64(addr: Address, value: Address) -> true`

**Gate:** **write**. Range 0..2^64−1. Fixture-only example:
`mem.write_u64(base, "0xffffffffffffffff")`.

### `mem.write_f32(addr: Address, value: number) -> true`

**Gate:** **write**. Finite representable float. Fixture-only example:
`mem.write_f32(base, 1.25)`.

### `mem.write_f64(addr: Address, value: number) -> true`

**Gate:** **write**. Finite double. Fixture-only example: `mem.write_f64(base, 1.25)`.

### `mem.write_str(addr: Address, value: string) -> true`

**Gate:** **write**. Writes a NUL-free byte string **plus one NUL terminator**;
0..1,048,575 input bytes, including empty input. Embedded NUL is rejected.
For binary data use unchanged `mem.write` instead. Fixture-only example:
`mem.write_str(base, "hello")` writes six bytes, not five.

## Pointer chains

### `mem.deref(base: Address, offsets: integer[]) -> Address`

**Gate:** attached target **read**. Resolves 1..32 hops of **64-bit little-endian**
pointers. For each offset, read the pointer at the current address, reject null,
add the signed offset with checked unsigned arithmetic, and validate readability
of the resulting address. The final address is returned as hex text. Each hop
gets new maps/grant/identity checks; this is not an atomic object-graph snapshot.
No native pointer is ever dereferenced inside the daemon itself.

```lua
local field = mem.deref(pointer_slot, {0x8, 0x10})
local value = mem.read_u32(field)
```

`offsets` are integer-subtype values, not numeric strings or floats. An invalid
storage slot, overflowing subtraction/addition, inaccessible final result or
target change raises an error; it never falls back to a guessed address.

## Polling watches

### `watch.add(addr: Address, type: string, interval_ms: integer, callback: function) -> integer`

**Gate:** attached target **read**, checked at registration and **each poll**.
Types: `u8`, `u16`, `u32`, `u64`, `f32`, `f64`. Interval 10..60,000 ms; at most
64 watches per run. Registration reads the initial value but does not call back.
Each observed raw-byte change calls `callback(new_value, old_value, id)` once.
u64 callback values use the same exact strings as typed reads.

```lua
local id = watch.add(counter_address, "u32", 100, function(value, previous, id)
    log.i("watch", tostring(previous) .. " -> " .. tostring(value)) -- separately needs logs
    if value == 10 then watch.remove(id) end
end)
```

Callbacks run **only on the owning Lua OS worker**, on a private execution stack
sharing the same VM/registry/heap, at cancellation checkpoints and during sleep.
The independent stack keeps instruction-hook cancellation active even when dispatch
originates inside a Lua hook. No background thread enters Lua and no ptrace is used. They may use
the normal permissioned APIs, add/remove watches or stop the script. Nested watch
dispatch is suppressed. A callback error aborts the run. Returning from the main
chunk keeps active watches alive until removed, stopped, expired or failed.
Each watch is pinned to the PID/start time selected when added: reattaching a
different target fails the watch rather than silently watching a replacement.

Polling observes samples, not every target write: multiple changes between polls
can coalesce, and a value that changes and changes back can be missed. Scheduling
and long native calls can delay callbacks. Equal raw bits do not retrigger, even
for NaNs; different NaN payloads or signed-zero bit patterns count as changes.
Target exit, permission revocation and runtime cancellation fail closed.
Stop/error/VM destruction drops all watches; they do not survive into another run.

### `watch.remove(id: integer) -> boolean`

**Gate:** lifecycle only; removal needs no memory grant. Returns true if removed,
false for an unknown positive ID; invalid/nonpositive IDs error. Safe from inside a
callback, including self-removal. Example: `local removed = watch.remove(id)`.

## Logging and console

All four functions require the **`logs` request and live approval** on every call.
Tags are at most **128 bytes**, messages at most **4,096 bytes**; empty strings are
allowed, NUL bytes are rejected. Logging does not require valid UTF-8, but console
rendering sanitizes control/invalid bytes: it is not a binary transport. Excess length
raises `log tag/message exceed 128/4096 bytes`; NUL raises `log strings cannot contain
NUL bytes`. No file/native stdout handle is exposed.

### `print(message: string) -> no values`

Equivalent to `log.i("print", message)`, **not** standard Lua's variadic print.
Only the first argument is used; extras are ignored, not tab-joined. Missing first
argument or non-string/non-number input errors. Use `tostring` for booleans/tables.

```lua
print("Ready")
```

### `log.i(tag: string, message: string) -> no values`

Emits an informational line to daemon logging and the run's console.

```lua
log.i("demo", "Ready")
```

### `log.w(tag: string, message: string) -> no values`

Emits a warning line to daemon logging and the run's console.

```lua
log.w("demo", "Owned target is not running")
```

### `log.e(tag: string, message: string) -> no values`

Emits an error-level line; this **does not stop the script**. Use `error(...)` to
raise a Lua error when that is intended.

```lua
log.e("demo", "Inspection could not complete")
```

The daemon retains the latest **256 lines of the current/latest run**. WebUI Console
fetches them incrementally; lagging readers can lose lines when that ring rolls over.
Root `script show` includes a console snapshot limited to 512 KiB of encoded lines,
so a large snapshot need not include all retained lines. A new run gets a new console;
globals and old console lines do not persist into it. These log calls do not turn
Console into a Lua REPL. Uncaught run errors are shown separately and do not need
`logs`; History is the bounded audit view, not an archive of every script log message.

## Overlay

Both functions require the **`overlay` request and live approval**, plus an active
companion session. They return `true` only when the daemon **enqueues** an event,
**not** when Android displays it. No session raises `front-end unavailable: no active
overlay session`; a full queue raises `overlay queue full: at most 64 pending events`.
The grant is rechecked while enqueueing under the same lock as grant mutations.

### `ui.toast(message: string) -> true`

Enqueues an attributed transient **companion overlay message**, not a direct Android
`Toast` from the daemon. Message is at most **2,048 UTF-8 bytes**.

```lua
ui.toast("Inspection ready")
```

### `ui.notify(title: string, body: string) -> true`

Enqueues a notification for the companion's Android notification channel. Title is
at most **256 UTF-8 bytes**; body at most **2,048 UTF-8 bytes**.

```lua
ui.notify("Inspector", "Inspection finished")
```

Both accept empty strings but reject NUL, malformed UTF-8 and excess byte lengths
with argument errors. The daemon queue holds at most **64 pending events across
scripts**, not 64 per function/script. A session's lease expires after **15 seconds**
without polling and discards pending events. Revoking overlay approval, disabling,
removing or replacing a script discards that script's daemon-queued output. Reducing
other grants while keeping the script enabled and overlay-approved does not purge it.
Events already drained to the companion, including its bounded display queue,
cannot be recalled by a later grant change. Transient messages are displayed for
six seconds or until dismissed; notification lifetime is controlled by Android/user.

### Overlay setup and contextual example

1. In WebUI **Home**, explicitly choose **Install / update companion**, then open
   `com.memoryksu.companion`.
2. Grant its Android overlay special access in Settings and independently approve its
   KernelSU `su` request. These are separate from the script's `overlay` approval.
3. Start the companion floating button; keep its session active. For notifications,
   also allow Android notification permission (where applicable) and its channel.
4. Import this manifest/source pair, approve only the requested capabilities, enable
   and run. The companion is a UI client; only the daemon performs script/memory work.

```ini
name = overlay-demo
capability = overlay
capability = logs
```

```lua
local ok, result = pcall(ui.toast, "Ready")
if not ok then
    log.w("overlay", tostring(result))
    return
end
log.i("overlay", "Toast accepted into daemon queue, not a display receipt")
ui.notify("Overlay demo", "Request accepted; visibility depends on Android settings")
```

This uses the companion's public Android overlay window, never code injected into
SystemUI or another app. Android may adjust overlay visibility, and notification
permission/channel settings can prevent a visible notification after enqueue success.
See [companion setup](Build.md#install-the-module-then-explicitly-install-the-companion), Android's
[`TYPE_APPLICATION_OVERLAY`](https://developer.android.com/reference/android/view/WindowManager.LayoutParams#TYPE_APPLICATION_OVERLAY),
[overlay special access](https://developer.android.com/reference/android/provider/Settings#ACTION_MANAGE_OVERLAY_PERMISSION)
and [notification permission](https://developer.android.com/develop/ui/views/notifications/notification-permission).

## Sandboxed files

Both functions require the **`sandbox-io` request and live approval**. Files live only
in `/data/adb/memoryksu/scripts/<id>/data/`. These are **plain filenames, not paths**:
1..128 bytes of ASCII letters/digits/dot/underscore/hyphen, not starting with a dot.
No separators, whitespace, NUL, non-ASCII, absolute paths or `../` traversal. A later
`..` inside a plain filename is allowed (`a..b`); the no-`..` rule for script ids is
different. No directories, links, enumeration or deletion API is exposed.

### `io.readfile(filename: string) -> string`

Returns the complete binary contents, **0..1,048,576 bytes**. A missing file raises
an error, not `nil`. Rejects symlinks, non-regular files, multiple hard links,
non-root-owned files and files exceeding 1 MiB. OS errors include a path/reason.

```lua
local bytes = io.readfile("example.bin") -- requires a previously written file
```

### `io.writefile(filename: string, data: string) -> true`

Creates or **atomically replaces**, never appends. Data is **0..1,048,576 bytes**,
including arbitrary NULs; empty data creates an empty file. The temporary root-owned
0600 file is synced, renamed into place and the directory synced. It never follows
an existing destination symlink; it replaces the directory entry. IO/durability
failures raise an error; a post-rename sync failure can mean replacement already
happened. The sandbox cannot reach installed source, manifest, grants or other scripts.

```lua
assert(io.writefile("example.bin", "saved\0bytes"))
```

The current writer uses `<filename>.tmp` as its temporary name. **Do not use a pair
such as `example.bin` and `example.bin.tmp` as independent persistent files**: writing
`example.bin` removes/reuses `example.bin.tmp`. Atomic replacement is per operation,
not a transaction spanning several files or a promise to preserve that temp entry.

### Binary packing and sandbox round-trip

This standalone example needs no target or companion. Import, approve `sandbox-io`
and `logs`, enable and run:

```ini
name = binary-demo
capability = sandbox-io
capability = logs
```

```lua
-- Explicit little-endian 4-byte unsigned integer plus four literal bytes.
local payload = string.pack("<I4c4", 42, "A\0BC")
assert(#payload == 8)
assert(io.writefile("example.bin", payload))
local restored = io.readfile("example.bin")
local value, marker, next_byte = string.unpack("<I4c4", restored)
assert(value == 42 and marker == "A\0BC" and next_byte == 9)
log.i("binary", "Binary sandbox round-trip succeeded")
```

Lua strings are immutable byte sequences; `#bytes` counts bytes, not Unicode
characters. `string.pack` returns bytes; `string.unpack` returns decoded values
**and the next unread 1-based position**. `<I4` means little-endian unsigned
four-byte integer, `<i4` signed four-byte integer, and `c4` exactly four string bytes.
Use a layout you know from your owned target's protocol; a byte sequence or scan
match does not reveal its type, pointer size, structure padding or lifetime. Consult
[pack/unpack formats](https://www.lua.org/manual/5.4/manual.html#6.4.2),
[`string.pack`](https://www.lua.org/manual/5.4/manual.html#pdf-string.pack) and
[`string.unpack`](https://www.lua.org/manual/5.4/manual.html#pdf-string.unpack).

## Script lifecycle

No additional manifest request or capability-store check applies to these functions.
The administrator must still have enabled the script to start its run.

### `script.state() -> {name: string, attached: integer, stopping: boolean}`

Returns the script **id** from its manifest, selected PID (`0` before attach), and
current stop-request flag. It performs no target identity revalidation or cancellation
check itself. `attached` is selection state, not proof the process is still alive.
Normally cancellation raises before Lua can observe `stopping=true`; polling this
field is not a replacement for cancellable operations.

```lua
local state = script.state()
```

### `script.stop() -> does not return`

Sets the current run's stop flag and raises `script stopped`. This stops only the
calling run, not the daemon, target or another script. Even `pcall(script.stop)`
propagates cancellation to the host; it never returns `false` to continuing Lua code.

```lua
script.stop() -- nothing after this call executes
```

### `script.sleep(milliseconds: integer) -> no values`

Cancellable sleep of **0..10,000 ms**; zero still checks stop/deadline. Checks roughly
every 10 ms, so it is not a precision timer and can wake late. Out-of-range values
raise `sleep must be 0..10000 milliseconds`; non-convertible arguments raise a Lua
type error. Sleep time counts toward the manifest's runtime budget. Due watch
callbacks are serviced on this same worker during sleep.

```lua
script.sleep(100)
```

### Bounded work and cancellation example

With `name = cancellable-demo` and `capability = logs`, approve logs and run:

```lua
for tick = 1, 20 do
    log.i("loop", "Tick " .. tick)
    script.sleep(250)
end
return -- normal completion; Stop in the WebUI can cancel during the loop
```

Prefer bounded loops and short sleeps. Do not wrap work in retry loops to defeat
Stop or the deadline. Complete any normal file persistence before deliberately
calling `script.stop`; there is no guaranteed Lua shutdown callback. Re-running
creates a fresh VM: Lua globals and attach selection reset; sandbox data and grants
persist. Daemon restart does not automatically rerun installed scripts. Stop is not
disable: an enabled script can be run again until administratively disabled.

## Controlled-fixture memory examples

These are **developer-only**, not a prerequisite for the first script. They require
the disposable repository helper [`tools/m2_fixture.cpp`](../tools/m2_fixture.cpp),
not an arbitrary app with a convenient mapping. The complete device harness
[`tools/test_m2.py`](../tools/test_m2.py) documents its NDK compilation/launch protocol;
that harness runs tests and exits, so it is not a persistent fixture provider.

### Exact prerequisites and input

- Build the helper for the device and stage it only under
  `/data/local/tmp/memoryksu/` (the harness uses `m2-tests/fixture`). Run it as
  **Android Shell, UID 2000, never root**, keeping stdin open. Its executable path/
  `argv[0]` must have room for `com.android.shell`; the harness path does.
- Its first stdout line is **`PID 0xBASE 131072`**, using the actual current PID and
  mapping base. The helper advertises `com.android.shell`; the daemon must verify
  that package against UID 2000 on this device. If it cannot, stop: do not substitute
  another process or weaken access controls.
- Keep this same helper alive, unchanged, through the run. Do not send its `n`/`r`
  rename commands. Never obtain a PID by taking the first `com.android.shell` result:
  other shell processes share that identity. Use **only its printed PID/base**.
- The helper owns a 131,072-byte writable buffer initially filled with `A`, with
  `aa de ca fe ba be 11 22` at offset **65,534**, crossing the 64 KiB scan boundary.
  The following page is `PROT_NONE`; no example accesses it.
- Import the following manifest and read/scan source as `fixture-inspector`, then
  approve **read, logs and sandbox-io only** initially. Leave write unapproved.

```ini
name = fixture-inspector
target = com.android.shell
read = com.android.shell
write = com.android.shell
capability = logs
capability = sandbox-io
```

After import, in an **interactive root administration shell**, run the block below.
The first command waits for one line: paste the helper's exact first stdout line,
then press Enter. Do not paste labels, guessed numbers or output from an earlier
helper run. This writes input only to the installed script's allowed data sandbox:

```sh
IFS= read -r FIXTURE_LINE
printf '%s\n' "$FIXTURE_LINE" > /data/adb/memoryksu/scripts/fixture-inspector/data/fixture.txt
chown 0:0 /data/adb/memoryksu/scripts/fixture-inspector/data/fixture.txt
chmod 600 /data/adb/memoryksu/scripts/fixture-inspector/data/fixture.txt
```

These are administrator actions, not Lua APIs. The grants and file must be prepared
before **Run**; this example uses the default 30-second budget. Refresh `fixture.txt` each
time the helper is restarted. Do not change global SELinux policy, restart Android
services or bypass a reported access denial.

### Read and scan `script.lua`

```lua
local input = io.readfile("fixture.txt")
local pid_text, base_text, length_text = input:match("^(%d+) (0x%x+) (%d+)\n?$")
assert(pid_text and length_text == "131072", "Expected current fixture PID/base/size line")
local fixture_pid = assert(math.tointeger(tonumber(pid_text)))
local base = assert(math.tointeger(tonumber(base_text)))
assert(base >= 0 and base <= math.maxinteger - 131072, "Fixture address cannot be offset safely")

local exact_fixture = false
for _, process in ipairs(proc.by_package("com.android.shell")) do
    if process.pid == fixture_pid and process.uid == 2000 and process.name == "com.android.shell" then
        exact_fixture = true
        break
    end
end
assert(exact_fixture, "Published fixture PID is no longer identifiable")
mem.attach(fixture_pid)
local paths = proc.modules(fixture_pid) -- path strings, not objects with base addresses
local regions = mem.regions() -- mappings; no memory writes
assert(mem.read(base, 8) == "AAAAAAAA")
assert(mem.read(base, 8, "mem") == "AAAAAAAA")

local pattern = string.char(0xaa, 0xde, 0xca, 0xfe, 0xba, 0xbe, 0x11, 0x22)
local hits, truncated = mem.scan(pattern, base, 131072)
assert(not truncated and #hits == 1 and hits[1] == string.format("0x%x", base + 65534))
local overlapping, limited = mem.scan("AA", base, 131072)
assert(limited and #overlapping == 1024)
assert(overlapping[2] == string.format("0x%x", base + 1))
log.i("fixture", "Read and bounded binary scans succeeded")
```

This source requests write so that you can review it as a separate denied bit, but
performs **no write**. `paths` and `regions` illustrate their return shapes without
selecting a destination from arbitrary maps. Scanning this owned buffer is safe;
do not transplant its base/size into a different process.

### Fixture-only write

Only after the read/scan example succeeds against the **same running helper**, append
the following to that source, stop before replacing, and re-import. Replacement
revokes all grants: review the updated source, approve read/write **only for
`com.android.shell`**, logs and sandbox-io, then enable and run. This package grant
can authorize other matching shell processes; it is the explicit PID and fixture
protocol above, not the grant alone, that makes this particular example controlled.
The helper must be fresh or otherwise still have `AAAA` at offset 32.

```lua
-- Uses only base/fixture_pid established by the complete fixture source above.
assert(mem.read(base + 32, 4) == "AAAA", "Fixture precondition changed; do not write")
local replacement = string.pack("c4", "WXYZ")
assert(mem.write(base + 32, replacement, "mem"))
assert(mem.read(base + 32, 4) == replacement)
log.i("fixture", "Four owned fixture bytes changed; confirm through helper stdin")
```

For independent confirmation, send the **single byte `v`** to the helper's original
stdin: it prints **`5758595a`**, the hex encoding of `WXYZ` at `base+32`. A trailing
newline is a second command and prints another response. Inspect History and the
WAL for this script/PID/range. Do not retry this write example on a changed address
or failed transfer, and never replace the target with SystemUI.

### Fixture teardown

In the root administration shell, stop and disable this test script first:

```sh
/data/adb/modules/memoryksu/bin/memk-sud script disable fixture-inspector
```

In the helper's original non-root terminal/session, send the single byte **`q`**
and wait for the helper to exit. This ends only the disposable fixture, not a
framework component or device. Then, in the root administration shell:

```sh
/data/adb/modules/memoryksu/bin/memk-sud script remove fixture-inspector
unset FIXTURE_LINE
```

Removal revokes approvals and deletes this installed script and its `fixture.txt`
sandbox input. If you staged the helper executable yourself, remove only that
specific test artifact under `/data/local/tmp/memoryksu/`; do not delete a shared
test directory or another session's files. No device restart or framework restart
is required for setup or cleanup.

## Samples and primary sources

Module `samples/` and repository `scripts/samples/` contain matching `manifest.conf`
and `script.lua` pairs. `01-hello` demonstrates logs, `02-regions` read-only maps,
`03-watch-value` controlled-fixture polling, `04-pattern-scan` signature round-trip,
`05-pointer-chain` fixture-only typed reads/writes, `04-overlay` companion output,
and `05-sandbox-io` a binary sandbox round-trip. The M7 fixture setup is in
[Signature syntax](Signature-Syntax.md#runnable-controlled-fixture-samples).
Install samples disabled through the
WebUI, inspect their actual requests, then grant only what you intend to run.
No bundled sample needs write access to SystemUI.

Lua semantics and embedding contracts:
[values/types](https://www.lua.org/manual/5.4/manual.html#2.1),
[protected errors](https://www.lua.org/manual/5.4/manual.html#2.3),
[standard libraries](https://www.lua.org/manual/5.4/manual.html#6),
[`pcall`](https://www.lua.org/manual/5.4/manual.html#pdf-pcall),
[pack/unpack](https://www.lua.org/manual/5.4/manual.html#6.4.2),
[`luaL_checkinteger`](https://www.lua.org/manual/5.4/manual.html#luaL_checkinteger),
[`luaL_checklstring`](https://www.lua.org/manual/5.4/manual.html#luaL_checklstring),
[C++ protected errors](https://www.lua.org/manual/5.4/manual.html#4.6),
[`lua_Alloc`](https://www.lua.org/manual/5.4/manual.html#lua_Alloc),
[`lua_sethook`](https://www.lua.org/manual/5.4/manual.html#lua_sethook),
[`luaL_loadbufferx`](https://www.lua.org/manual/5.4/manual.html#luaL_loadbufferx),
[`luaL_requiref`](https://www.lua.org/manual/5.4/manual.html#luaL_requiref).
The host restrictions and permission checks in this reference take precedence over
features available in a standalone Lua installation.

Platform contracts:
[KernelSU module WebUI](https://kernelsu.org/guide/module-webui.html),
[Android application overlays](https://developer.android.com/reference/android/view/WindowManager.LayoutParams#TYPE_APPLICATION_OVERLAY),
[overlay special access](https://developer.android.com/reference/android/provider/Settings#ACTION_MANAGE_OVERLAY_PERMISSION),
[notification permission](https://developer.android.com/develop/ui/views/notifications/notification-permission),
[Linux `process_vm_readv`/`process_vm_writev`](https://man7.org/linux/man-pages/man2/process_vm_readv.2.html),
[`/proc/PID/mem`](https://man7.org/linux/man-pages/man5/proc_pid_mem.5.html),
[`/proc/PID/maps`](https://man7.org/linux/man-pages/man5/proc_pid_maps.5.html).

The vendored `.c`/`.h` files are unmodified from
[lua-5.4.9.tar.gz](https://www.lua.org/ftp/lua-5.4.9.tar.gz), archive SHA256
`2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6`
([official checksums](https://www.lua.org/ftp/)). `jni/lua54/SHA256SUMS` pins individual
files; the build compiles the reachable library subset as C++, with no OS/file/package
library linked. `licenses/Lua.txt` accompanies every module zip.
