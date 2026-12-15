# MemoryKSU — Oh My Pi Kickoff Prompt

> Paste everything below this line as your first message to the Oh My Pi agent.

---

I am starting **MemoryKSU**, a native KernelSU module for rooted Android devices that provides
professional, real-time memory (RAM) inspection — read and write — through a permission-gated,
Lua-based scripting framework with a WebUI and an on-screen floating-button front-end.

Existing options (frida-server and friends) are heavyweight, need a host-side client, pause or
hook the target, and have no permission model. MemoryKSU is meant to be compact, modern, and
safe: a C++ back-end daemon plus a small Android companion app, both built from source and
packaged in a single KernelSU module zip. The companion is installed or updated only after
an explicit WebUI action. **No injection into System UI or another app.**

## Read these files first — they are binding

1. **`AGENTS.md`** — the ruleset. Every rule in it is non-negotiable, especially the
   bootloader-safety policy. If any task conflicts with `AGENTS.md`, `AGENTS.md` wins; stop and ask.
2. **`PROJECT.md`** — the full project description, architecture, and API surface.
3. **`REPO_LAYOUT.md`** — the repository structure you must create and maintain.

## Use the internet — do not guess APIs

Internet access is available and expected. Before you write code that touches a platform
boundary, verify against primary documentation and link the source in the relevant doc file:

- KernelSU module structure (`module.prop`, `service.sh`, `post-fs-data.sh`, installer,
  WebUI contract): https://kernelsu.org/ and the KernelSU GitHub wiki
- KernelSU WebUI JavaScript bridge (`ksu.exec` and friends) — check the current API version
  you are targeting; it has changed between manager releases
- Android public APIs: `process_vm_readv`/`process_vm_writev` (man7.org / AOSP),
  `/proc/<pid>/maps` and `/proc/<pid>/mem` semantics, `WindowManager` /
  `TYPE_APPLICATION_OVERLAY` and `SYSTEM_ALERT_WINDOW` (developer.android.com)
- Lua 5.4 C API (https://www.lua.org/manual/5.4/) — we embed official Lua 5.4, not LuaJIT

If documentation and your memory disagree, documentation wins. If you still cannot confirm an
API contract, mark the code clearly with `// TODO(verify)` and ask me.

## Build order — milestones

Work milestone by milestone. Do not start milestone N+1 until milestone N is done, building,
and tested; report at the end of each milestone with what works, what is mocked, and what is
risky.

| # | Milestone | Done when |
|---|-----------|-----------|
| M0 | Repo scaffold: `module.prop`, installer scripts, `build.sh`, docs skeleton | `build.sh` produces an installable module zip with a stub daemon |
| M1 | Memory core: C++ daemon resolving PIDs, reading/writing via `process_vm_readv` and `/proc/<pid>/mem`, region enumeration from `/proc/<pid>/maps` | Round-trip read/write verified on a test process; non-blocking (no `ptrace` attach) confirmed |
| M2 | Lua 5.4 embedded + permission engine: script manifests, per-app read/write grants, fail-closed capability checks in C++ | A sample script runs, and an un-granted call fails with a clear permission error |
| M3 | WebUI: Home / Scripts / Console / History tabs, bottom icon bar, talking to the daemon through the KernelSU bridge | I can install a script, grant permissions, and watch live console output in the WebUI |
| M4 | Overlay front-end: user-approved companion app with SYSTEM_ALERT_WINDOW; floating button opens script toggles, read/write badges and console; no injection | Floating button visible; toggling works; output visible; public APIs only |
| M5 | Zygote soft-reboot resilience: verify daemon survival and public Android companion-service recovery, without injection | After a user-initiated zygote restart, verify recovery or document the required user action; the module never triggers a restart |
| M6 | Documentation pass: `docs/Lua-API.md` fully categorized with examples, Permissions, Safety, Build docs; sample scripts | A new user can write and install a script from the docs alone |

## How I want you to work

- Small, reviewable commits; every commit message states a one-line **safety impact**
  (per `AGENTS.md` §8).
- Never "just try" a dangerous path. Anything touching partitions, mounts, or SELinux policy
  beyond the allowed sandbox requires an explicit plan and my approval first.
- When something is ambiguous (device matrix, naming, an API version), ask — do not invent.
- Keep the C++ back-end and the companion app strictly IPC-separated; only the daemon
  accesses target memory. The app cannot approve script permissions.
