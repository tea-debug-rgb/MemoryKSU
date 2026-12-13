# Lua API — MemoryKSU

> Status: **M0 (scaffold)**. No binding exists yet. Names below are the indicative names
> from `PROJECT.md`; each function gets its final signature, permission and example in the
> same change that adds it (`AGENTS.md` §6.3), and the complete pass is milestone M6.

## Runtime

- Official **Lua 5.4**, embedded in the daemon — not LuaJIT. Planned source:
  [lua-5.4.9.tar.gz](https://www.lua.org/ftp/lua-5.4.9.tar.gz) from lua.org
  (sha256 `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6`, listed at
  <https://www.lua.org/ftp/>). Reference: <https://www.lua.org/manual/5.4/>.
- Each script runs in its own sandboxed `lua_State`. Scripts never wait for a debugger and
  never pause their target: memory access happens in the daemon through
  `process_vm_readv`/`writev` and `/proc/<pid>/mem`.
- Every call checks its arguments, then the permission, then acts. A missing grant is an
  error returned to the script (`docs/Permissions.md`).

## Categories

| Category | Functions (indicative) | Permission |
|---|---|---|
| `proc` | `proc.list()`, `proc.by_package(name)`, `proc.modules(pid)` | none |
| `mem` | `mem.attach(pid)`, `mem.regions()`, `mem.read(addr, n)`, `mem.write(addr, data)`, `mem.scan(pattern)` | `read` / `write` per package |
| `log` | `log.i/w/e(tag, msg)` | `logs` |
| `ui` | `ui.toast(msg)`, `ui.notify(title, body)` | `overlay` |
| `io` | `io.readfile`, `io.writefile` | `sandbox-io` |
| `script` | `script.stop()`, `script.state()` | implicit |

## Reference

Filled in by milestone:

- **M2** — the bindings above, with signature, return value, error cases and one minimal
  example each.
- **M4** — `ui.*` behaviour once the overlay front-end exists.
- **M6** — full categorized pass; `scripts/samples/` kept in sync (`AGENTS.md` §6.4).

## Samples

`scripts/samples/` is added with the first runnable bindings (M2):

| Sample | Shows |
|---|---|
| `01-hello` | logging only |
| `02-regions` | `read`: list the memory regions of a granted package |
| `03-watch-value` | `read` + scan + watch, with a `write`-gated variant |
