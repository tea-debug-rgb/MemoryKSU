# Permissions — MemoryKSU

> Status: **M0 (scaffold)**. This page fixes the contract the permission engine has to
> meet. The manifest file format, the grant store and the WebUI dialogs are implemented
> and documented in milestone M2; nothing here is callable yet.

## The model

MemoryKSU scripts get exactly the access the user granted them and nothing else. Every
capability a script can use goes through a check in the C++ daemon on **every** call, and
the check **fails closed**: no grant, no call — the script receives a clear error, never a
silently degraded result (`AGENTS.md` §4.1).

| Who | Can | Cannot |
|---|---|---|
| Script | use the grants it was given | escalate, change its own or another script's grants, touch the permission store |
| User (WebUI) | approve or deny each requested grant before a script's first run; revoke later | be bypassed by a script |
| Daemon | enforce grants, keep the store root-owned | — |

## What a script declares

A script ships a **manifest** with (`AGENTS.md` §4.2, `PROJECT.md`):

- the **target packages** it wants to work on;
- per-package **`read`** and **`write`** grants;
- separate **capabilities**: `overlay` (toasts and notifications), `logs` (console output),
  `sandbox-io` (files in the script's own sandbox directory).

The user approves or denies each item in the WebUI before the first run; the same
information is shown as read/write badges in the floating mini menu.

## Permission required per API category

From `PROJECT.md`; the per-function reference is `docs/Lua-API.md` once the bindings
exist (M2).

| Category | Examples | Gate |
|---|---|---|
| `proc` | `proc.list()`, `proc.by_package(name)`, `proc.modules(pid)` | none |
| `mem` | `mem.attach(pid)`, `mem.regions()`, `mem.read(addr, n)` | `read` for the target's package |
| `mem` | `mem.write(addr, data)` | `write` for the target's package |
| `log` | `log.i/w/e(tag, msg)` | `logs` |
| `ui` | `ui.toast(msg)`, `ui.notify(title, body)` | `overlay` |
| `io` | `io.readfile` / `io.writefile` | `sandbox-io`, own sandbox directory only |
| `script` | `script.stop()`, `script.state()` | implicit |

## Guarantees the engine must keep

- Runtime checks on every call, not only at load time (§4.1, §4.2).
- No script can escalate from inside itself or modify any manifest or the permission
  database (§4.3). The store is root-owned inside `/data/adb/memoryksu/` (§4.4).
- Every write is attributable: script id, target package, address range and length are
  logged **before** the write happens, in the write-ahead log inside the sandbox (§2.3).
