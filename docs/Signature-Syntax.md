# Signature and offset syntax

All calls below require the attached package's live **read** grant. They never stop
or attach a debugger to the target. Exporting an address or signature does not grant
write permission: every subsequent byte/typed write still uses the same permission
engine, pinned proc-mem descriptor and write-ahead log.

## Grammar

`mem.find(pattern, opts?)` accepts an actual Lua string in either form:

```text
literal   = ("0x" | "0X") HEX{1,16}
signature = SPACE* token (SPACE+ token)* SPACE*
token     = HEX HEX | "?" | "??"
HEX       = "0".."9" | "a".."f" | "A".."F"
SPACE     = ASCII space, tab, CR, LF, form feed or vertical tab
```

A literal is an unsigned numeric value encoded **little-endian** using the explicit
hex digit width, rounded up to whole bytes. Leading zeros preserve width:
`"0x31323334"` searches `34 33 32 31`; `"0x001"` searches `01 00`;
`"0x0"` searches one zero byte. It is not an absolute-address search.
For bytes in displayed order, use `"31 32 33 34"` instead.

A signature has 1..4,096 tokens. Hex digits are case-insensitive; each `?` or `??`
consumes exactly one arbitrary byte. Example: `"DE AD BE ? ? ? ? E0 00 00"` has
10 bytes. Nonhex tokens such as `EX`, nibble masks (`A?`), separators other than
whitespace, NUL, signs, empty patterns and malformed/overflowing literals are errors.
There is no regex, Lua-pattern or implicit text-search interpretation.
The original `mem.scan(binary, addr, length, via?)` remains a literal **binary** API.

## Find

```lua
local hits, truncated = mem.find("DE AD BE ? ? ? ? E0 00 00", {
    prot = "rw", backed = "anon", max_bytes = 16 * 1024 * 1024,
    max_results = 1024,
})
```

Results are ascending hex-string addresses. Overlapping matches and matches crossing
64 KiB read chunks are supported. Matching resets at each mapping boundary; a
signature never bridges two different maps records, even if they are adjacent.
`opts.start` and `opts["end"]` restrict the scan to a start-inclusive/end-exclusive
address interval. They use the normal Address format. Empty/reversed intervals fail.

Options accept all [region filters](Lua-API.md#region-filters), plus:

- `max_bytes`: positive integer, default 16 MiB, maximum 256 MiB. Counts bytes
  actually read from selected mappings, not holes or excluded mappings.
- `max_results`: positive integer, default 1,024, maximum 65,536.
- `access`: `"vm"` (default) or `"mem"`, as in `mem.read`.

Only readable mappings are scanned, even when filters select others. An error in
any visited transfer aborts; there is no skip-unreadable fallback or partial-result
success. `truncated=true` means another selected byte would exceed `max_bytes`, or
an additional match beyond `max_results` was found. Exactly reaching a cap at normal
completion does not by itself mean truncation. Identity, grants and cancellation
are checked around each bounded read and at early return. A scan is not an atomic
snapshot; changing target memory can change its results.

## Export offset

```lua
local offset = mem.export_offset(address, "/data/app/.../lib/arm64/libowned.so")
```

The module selector is an exact maps path or basename. Basenames matching multiple
paths, multiple load instances, unmapped addresses and addresses outside the selected
module fail. The daemon reads the target's mapped arm64 ELF64 header/program headers
through the same read gate. The module base is the lowest `PT_LOAD` virtual page at
its actual load bias; output is `address - module_base`, as lower-case hex text.
It is **not** an ELF symbol address or a file offset. An ELF segment's `p_vaddr`
need not equal its `p_offset`. Header candidates are resolved against every
file-backed `PT_LOAD` page using virtual address, file offset and file identity.
Several mappings can legitimately have rounded file offset zero within one image;
they are not automatically treated as multiple instances. Distinct complete load
biases remain ambiguous. An unrelated mmap of the same path does not become a
module address merely by sharing its pathname.

A readable mapped ELF header at file offset zero is required, with its bounded
program-header table in that header mapping. Anonymous/BSS-only selectors, raw
non-ELF files and an APK container path without a mapped ELF header fail explicitly;
there is no guessed base. Results do not reserve the module against unload/reload.

## Export signature

```lua
local exact = mem.export_signature(address, 10)
local manual = mem.export_signature(address, 10,
    {true, true, true, false, false, false, false, true, true, true})
local heuristic = mem.export_signature(address, 32, "auto")
```

Length is 1..4,096 bytes. Output uses uppercase two-digit bytes separated by spaces
and `??` wildcards. Omitted/nil mask exports all bytes exactly. A manual boolean
array must have one entry per byte: **true keeps, false masks**. A string of exactly
one `x` (keep) or `?` (mask) per byte is also accepted, e.g. `"xxx????xxx"`.

`"auto"` is an explicitly heuristic **arm64** mode, not a disassembler or relocation
proof. It masks aligned 8-byte values that currently point inside any target mapping.
In executable mappings it also masks whole aligned 4-byte AArch64 branch-immediate,
ADR/ADRP, literal-load/prefetch, move-wide and add/sub-immediate instructions. Whole
instructions are masked because this byte-pattern grammar cannot retain individual
opcode bits within a byte. False positives and missed pointers/immediates are possible;
review the output and prefer a manual mask for stable production signatures. An
all-wildcard signature is legal and can match almost everywhere, so always bound scans.

For exact round-trip, without intervening target changes:

```lua
local signature = mem.export_signature(address, 10)
local hits, truncated = mem.find(signature, {start=address, ["end"]=end_address})
-- Search the returned array for address; multiple matches can be legitimate.
```

## Runnable controlled fixture samples

Build only the source-built helper (no external app is modified):

```sh
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android31-clang++" \
  -std=c++20 -O2 tools/test_m7_fixture.cpp -o build/m7-fixture
adb shell su -c 'test ! -e /data/local/tmp/memoryksu/m7-samples && mkdir -p /data/local/tmp/memoryksu/m7-samples && chown 2000:2000 /data/local/tmp/memoryksu/m7-samples'
adb push build/m7-fixture /data/local/tmp/memoryksu/m7-samples/fixture
adb shell chmod 755 /data/local/tmp/memoryksu/m7-samples/fixture
adb shell -T /data/local/tmp/memoryksu/m7-samples/fixture
```

Keep that non-root Shell terminal open. The helper publishes its PID, address and
size. Install the sample manifest/source through WebUI, review its requests, approve
only those intended, enable and run:

- `03-watch-value`: read-only; type `c` in the fixture terminal to change its counter.
  The callback stops after five observed changes, or use Stop earlier.
- `04-pattern-scan`: read-only wildcard find, exact export/find round-trip, manual
  mask and module offset export.
- `05-pointer-chain`: reads a known two-hop chain, reads u32/f32 values and writes
  those same values back **only to this disposable fixture**, with independent write
  approval and WAL attribution.

Type `q` to exit the helper, remove only the sample scripts you installed and this
specific helper artifact. Never overwrite another session's helper or script IDs.
On Windows use the NDK's `windows-x86_64/bin/clang++.exe` with
`--target=aarch64-linux-android31`; create the local `build/` directory first.
SELinux/identity denials require reporting, not disabling enforcement.

## Primary sources

- [Lua 5.4 values, integer precision and binary strings](https://www.lua.org/manual/5.4/manual.html#2.1)
- [Lua registry references](https://www.lua.org/manual/5.4/manual.html#luaL_ref),
  [private execution stacks](https://www.lua.org/manual/5.4/manual.html#lua_newthread),
  [hook reentrancy restrictions](https://www.lua.org/manual/5.4/manual.html#lua_Hook),
  [protected C++ errors](https://www.lua.org/manual/5.4/manual.html#4.6)
- [Linux process_vm_readv: partial/non-atomic transfers](https://man7.org/linux/man-pages/man2/process_vm_readv.2.html)
- [Linux maps: permissions, offsets and inode meaning](https://man7.org/linux/man-pages/man5/proc_pid_maps.5.html)
- [AOSP kernel maps flag rendering](https://android.googlesource.com/kernel/common/+/refs/heads/android-mainline/fs/proc/task_mmu.c)
- [AOSP Bionic ELF load-bias semantics](https://android.googlesource.com/platform/bionic/+/refs/heads/main/linker/linker_phdr.cpp)
- [AOSP AArch64 instruction masks](https://android.googlesource.com/kernel/common/+/refs/heads/android-mainline/arch/arm64/include/asm/insn.h)
- [`sysconf(_SC_PAGESIZE)`](https://man7.org/linux/man-pages/man3/sysconf.3.html)
