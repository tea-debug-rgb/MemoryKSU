# MCP — MemoryKSU

MCP provides authenticated, opt-in agent access to the root daemon. It is not a root
administration endpoint. The companion and WebUI are the only interactive approval
surfaces; an agent cannot approve its own script or memory permissions.

## Pairing and discovery

In **WebUI Settings**, enable MCP on the device's current Wi-Fi IPv4 address. The
server is off after every daemon restart. It binds only to a verified private Wi-Fi
address, never a wildcard, cellular interface, VPN or public address. A network/address
change invalidates access. Disable closes the listener. Re-enabling rotates the random
token; old tokens must be replaced in the user's agent configuration.

Copy the displayed `/mcp` URL and pairing token into your MCP client's HTTP connection.
Use `Authorization: Bearer <token>` on every request. Never paste the token into script
source, reviews, public issue reports or shared logs. The endpoint uses unencrypted LAN
HTTP: the token and content can be observed by someone controlling that network. Use a
trusted Wi-Fi network; there is no internet relay or router/firewall configuration.

The companion advertises `_memoryksu._tcp` using Android's public
[NsdManager](https://developer.android.com/reference/android/net/nsd/NsdManager) only
while it is running and MCP is enabled. Manual URL/token pairing in WebUI Settings works
without discovery. Discovery never carries the token or grants access.

Root-only alternatives:

```sh
D=/data/adb/modules/memoryksu/bin/memk-sud
$D script mcp-status
$D script mcp-enable 192.168.1.7 0
$D script mcp-disable
```

Use the device's actual verified Wi-Fi address, not the example blindly. Port `0` asks
the operating system for an available port; status returns the actual endpoint. Only
root administration receives the token.

## Tools and permission boundaries

`tools/list` exposes complete object input schemas; unknown properties and wrong types
are rejected. Addresses accept unsigned decimal/`0x` hexadecimal strings or exact
integer numbers. Prefer strings to avoid a client's floating-point precision loss.
Every authenticated request/tool action is attributable in History.

| Tool | Arguments | Behavior |
|---|---|---|
| `script_install` | `manifest`, `source` strings | Submit complete UTF-8 Lua source and printable-ASCII LF manifest for mandatory user review. No execution. |
| `script_list` | `{}` | Installed metadata, enabled/running state, runtime budget and actual grants. |
| `script_status` | `name` | Metadata, run error and bounded latest console. |
| `script_run` | `name` | Requires an approved, separately user-enabled script and its live `mcp-run` grant. Pending submissions cannot run. |
| `script_stop` | `name` | Stop safely; no grant required. Logged, never an undo of memory writes. |
| `mem_read` | `package`, `pid`, `address`, `length` | Read 1–1,048,576 bytes as hex under `mcp-agent` package read approval. |
| `mem_write` | `package`, `pid`, `address`, `data` | Strict, even-length hex bytes (maximum 1 MiB); package write approval, pinned process identity and durable write-ahead logging. |
| `mem_scan` | `package`, `pid`, `pattern`, optional `opts` object | Shared native signature grammar and scan engine; read approval only. |
| `mem_export` | `package`, `pid`, `address`, either `module` or `length` plus optional `mask` | Read-only module-relative offset or signature export; module and signature options are exclusive. |
| `api_docs` | optional `category` or `function` | No selector returns the Lua API category index with actual function names. A category returns its reference section; a function selects its exact documented subsection, not index mentions. Sections explicitly report clipping at 64 KiB. |
| `docs_search` | `query` | Bounded fuzzy search over packaged docs, returning ranked snippets. |

`mem_scan.opts` uses the same fields as Lua: `start`, `end`, `max_bytes` (1–16 MiB),
`max_results` (1–1024), `access` (`vm` or `mem`), `module`, `path`, `prot`, `backed`,
`min_size`, `max_size`, and boolean `readable`, `writable`, `executable`, `shared`,
`anonymous`. Filters are ANDed; see [Lua API](Lua-API.md) and
[Signature syntax](Signature-Syntax.md). Scans report `truncated` rather than implying
a bounded scan searched the entire address space. Memory calls have a 30-second native
operation deadline; script unlimited grants do not extend MCP memory operations.

Signature exports use `length` 1–4096 and mask `""` (exact), `"auto"` (conservative
heuristic), or one `x`/`?` per byte. No export writes target memory. Unknown/nonhex
signature tokens such as `EX AM PL` are errors; `DE AD BE` is a valid hex sequence.

## Mandatory review

New code or any exact bundle content-hash change produces a pending user review.
Pending updates stop and revoke the installed script immediately and block further
runs. Review includes the complete source/manifest, all requested package and capability
bits, runtime budget and a bounded diff. Approval is revision-pinned: an old popup cannot
approve changed content. Only root UI/admin commands can approve/reject.

Installed metadata exposes a stable SHA-256 `contentHash` separately from the root
approval `revision`. Root revisions change on every installation and daemon restart,
so old permission dialogs cannot approve a later installation. Pending review bases
are pinned to content hashes and remain reviewable after restart if installed content
has not changed.

Approving selected requested bits installs a script **disabled**. The user must then
explicitly enable it. Even an approved `mcp-run` never silently re-enables user-disabled
code. `time-unlimited` is an independent user grant; default runtime is 30 seconds or
`runtime_seconds` 1–3600. Revoking unlimited restores the original run deadline.

Memory tools use reserved identity `mcp-agent`; ordinary scripts cannot take that name.
The first new package/bit request creates a memory review and **fails without accessing
RAM**. A later write request cannot reuse a read-only review: it creates a fresh revision
showing the additional bit. Approval grants only displayed selected bits and never
replays the failed operation. The agent must issue a new call after approval.

Root `script disable mcp-agent` (like `reset mcp-agent`) clears that identity's stored
memory approvals, so a later review cannot silently reactivate other packages. Per-package
`revoke` removes only the named bit.

Queued requests recheck that their authenticated enabled period is still active after
entering the scheduler lock. Disabling/re-enabling invalidates old admissions as well as
tokens; native memory checkpoints cancel work from an expired period.

The same Engine rechecks live grants and verified package/PID identity; memory writes
use the shared pinned write path and WAL. No tool reaches arbitrary root commands,
installs without review, or reads permission-store paths. Stop/revoke cannot undo prior
writes. See [Permissions](Permissions.md) and [Safety](Safety.md).

Review storage and complete aggregate display are bounded at 1800 KiB serialized JSON.
Oversized submissions fail, rather than silently truncating the request. Pending reviews
persist under `/data/adb/memoryksu/state/`; crash recovery never automatically runs code.
Rejecting an update does not restore revoked old grants.

## Documentation scope

`api_docs` categories are `process`, `memory`, `pattern`, `typed-memory`, `ptr`, `watch`,
`logs`, `overlay`, `io`, `script`, and `runtime`; documented section titles are also
accepted. Function lookup accepts full names such as `mem.read_u32` or `watch.add`,
and unambiguous short names such as `read_u32`. Only actual reference headings match;
examples and category-index mentions cannot shadow a function's documentation.

Docs tools read only the packaged module `docs/` directory, configured by the daemon,
never a client path. Every path component is opened without following symlinks; documents
must be root-owned regular single-link UTF-8 files and non-writable by group/others.
Traversal, special files, links and arbitrary filesystem listings are unavailable.
The index is limited to 64 top-level Markdown documents, each at most 512 KiB; search
reads at most 8 MiB total and returns at most 12 ranked 1200-byte snippets. Fuzzy search
accepts bounded tokens with one-character spelling differences, not filesystem globs.

## Protocol references

Implemented against the primary [2026-07-28 tools specification](https://modelcontextprotocol.io/specification/2026-07-28/server/tools),
with the transport's older `2025-11-25` initialize compatibility for standard clients.
Current clients send required protocol/client metadata on each request; legacy clients
initialize first. Tool/domain denials return text content with `isError: true`; malformed
RPC envelopes and unknown tools are JSON-RPC errors. No approval tool exists.

Filesystem scope relies on POSIX [open/openat](https://pubs.opengroup.org/onlinepubs/9799919799/functions/open.html),
[fstat](https://pubs.opengroup.org/onlinepubs/9799919799/functions/fstat.html),
[rename](https://pubs.opengroup.org/onlinepubs/9799919799/functions/rename.html) and
[fsync](https://pubs.opengroup.org/onlinepubs/9799919799/functions/fsync.html).
Read-only directory streams use [fdopendir](https://pubs.opengroup.org/onlinepubs/9799919799/functions/fdopendir.html),
[readdir](https://pubs.opengroup.org/onlinepubs/9799919799/functions/readdir.html),
[closedir](https://pubs.opengroup.org/onlinepubs/9799919799/functions/closedir.html),
[read](https://pubs.opengroup.org/onlinepubs/9799919799/functions/read.html),
[close](https://pubs.opengroup.org/onlinepubs/9799919799/functions/close.html) and
[lstat](https://pubs.opengroup.org/onlinepubs/9799919799/functions/lstat.html).
Stable content digests use [FIPS 180-4 SHA-256](https://csrc.nist.gov/pubs/fips/180-4/upd1/final).
