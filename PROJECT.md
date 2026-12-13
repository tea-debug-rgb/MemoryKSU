# PROJECT.md — MemoryKSU Project Description

**MemoryKSU** is a native, standalone KernelSU module for rooted Android devices that
delivers professional real-time memory (RAM) inspection — read and write — through a
Lua-based scripting framework governed by strict, user-approved permissions. It ships a
WebUI and an on-screen floating-button front-end, with **no secondary APK the user has to
install**: the UI front-end is a compiled dex loaded directly by the module itself, backed
by a C++ daemon.

## Why

Rooted Android today has essentially one serious option for runtime memory access —
frida-server — and it brings costs: a host-side client workflow, an injected JavaScript
engine inside the target process, a pause/hook execution model, and no permission model
whatsoever. There is no compact, modern, permission-scoped, script-first tool. MemoryKSU
fills that gap:

- **Non-blocking**: reads/writes via `process_vm_readv`/`process_vm_writev` and
  `/proc/<pid>/mem` — the target app is never paused or stopped for debugging.
- **Permissioned**: LSPosed-style per-script grants — the *user* decides which package a
  script may read, which it may write to, whether it may draw, and what it may log.
- **Self-contained**: one module zip. Overlay UI comes from a dex the module loads into a
  privileged process with root-elevated WindowManager access — using only the **public**
  `TYPE_APPLICATION_OVERLAY` API, no private SurfaceFlinger/internal APIs, because
  cross-device compatibility matters more than cleverness.
- **Dual-root compatible**: identical module for full rooted (unlocked bootloader) and
  soft-root (locked bootloader, temporary root) users — enforced by the absolute no-boot-write
  policy in `AGENTS.md` §1.

## Architecture

```
┌────────────────────────────── KernelSU Manager ─────────────────────────────┐
│  WebUI (webroot/, dark modern design, bottom icon bar)                      │
│  Home · Scripts · Console · History                                         │
└───────────────┬────────────────────────────────────────────────────────────┘
                │ KernelSU WebUI JS bridge (root exec)
                ▼
┌────────────────────────── memk-sud (C++ daemon) ───────────────────────────┐
│  • memory core      process_vm_readv/writev, /proc/<pid>/mem, /maps        │
│  • Lua 5.4 host    sandboxed script VMs, one per running script            │
│  • permission eng.  fail-closed checks on every capability call            │
│  • script mgr       install/enable/disable, manifests, run lifecycle        │
│  • logger           console ring-buffer → WebUI Console + History           │
│  • inject/orchestr. loads dex front-end, monitors host process liveness     │
└──────┬───────────────────────────────┬─────────────────────────────────────┘
       │ Unix domain socket IPC         │ dex injection + supervision
       ▼                               ▼
┌────────────── overlay front-end (compiled dex, public APIs only) ──────────┐
│  floating button  →  mini menu: scripts on/off with per-script read/write  │
│                      badges, and a live script console view                │
└─────────────────────────────────────────────────────────────────────────────┘
       ▲
       │ process_vm_readv / /proc/<pid>/mem (never pauses the target)
  target apps (any PID, permission-gated)
```

Hard rules baked into the architecture: the dex front-end **never** touches memory itself —
it is a menu and a viewport; all memory work happens in the daemon behind IPC.

## Lua scripting framework

- Official **Lua 5.4** embedded in the daemon; each script gets its own sandboxed VM.
- Every script ships a **manifest**: target package name(s), requested grants
  (`read`, `write` per package), and capabilities (`overlay`, `logs`, `sandbox-io`).
- Grants are approved by the user in the WebUI (and viewable from the floating mini menu
  as read/write badges). Runtime permission checks are enforced in C++ on **every** call,
  fail-closed.

API categories (full, exampled reference will live in `docs/Lua-API.md`, sorted by
category):

| Category | Representative calls (names indicative) | Permission gate |
|---|---|---|
| `proc` | `proc.list()`, `proc.by_package(name)`, `proc.modules(pid)` | — |
| `mem` | `mem.attach(pid)`, `mem.regions()`, `mem.read(addr, n)`, `mem.write(addr, data)`, `mem.scan(pattern)` | `read` / `write` per package |
| `log` | `log.i/w/e(tag, msg)` | `logs` |
| `ui` | `ui.toast(msg)`, `ui.notify(title, body)` | `overlay` |
| `io` | `io.readfile/writefile` — restricted to the script's own sandbox dir | `sandbox-io` |
| `script` | `script.stop()`, `script.state()` | implicit |

Docs must be outgoing and easy to understand: category index page, per-function signature,
one minimal example each, and the exact permission required.

## WebUI

Dark, modern, lightweight, easy to understand. Navigation is a **bottom side-bar of tab
icons** (comfortable thumb reach on phones):

- **Home** — daemon status, KernelSU/soft-root mode indicator, quick stats, safety banner.
- **Scripts** — installed scripts, their manifests, permission grant dialogs
  (read/write checkboxes per target app), enable/disable, install from file.
- **Console** — live console output of running scripts, with per-script filtering.
- **History** (activity) — past runs, write-ahead write log (per `AGENTS.md` §2.3),
  permission changes.

The WebUI communicates with the daemon through the KernelSU WebUI bridge (verify the
current `ksu.exec`/bridge API against KernelSU docs during M3).

## Overlay front-end (dex)

Only real Android app processes can create overlays via the public API — so MemoryKSU
loads its compiled dex/apk front-end into a privileged host process with root-elevated
WindowManager access, and from there uses **only public APIs** (`TYPE_APPLICATION_OVERLAY`,
standard Views) to draw:

- a draggable **floating button**;
- a **mini menu** on tap: script list with on/off toggles, each script showing its
  read/write permission badges, and a mini console for that script's live output.

No private APIs, no SurfaceFlinger hacks, no native-surface rendering — see `AGENTS.md` §3.

## Soft reboot (Zygote-only restart) support

A zygote-only restart ("soft reboot") restarts app processes and `system_server`, but not
the daemon (started via KernelSU's `service.sh`, outside zygote). Requirement:

- The **daemon survives** and keeps script state.
- The **front-end dies with its host process**; the daemon detects this (PID/liveness
  watch) and **re-injects automatically**, restoring the floating button without a full
  reboot. Target behavior: after a zygote-only soft reboot, MemoryKSU is fully operational
  again with no user action.

This is milestone M5 and must be tested against an actual zygote restart.

## Supported environments

- KernelSU module slot (primary). APatch/Magisk-compat later, non-goal for v1.
- Android 12+, arm64-v8a.
- Both rooted modes: full root (unlocked bootloader) and soft root (locked bootloader,
  temporary root). Identical module content; **zero boot-chain writes ever** (`AGENTS.md` §1).

## Non-goals (v1)

- Anti-detection / stealth of any kind
- Writing to `/system`, `/vendor`, or any partition (`AGENTS.md` allowlist only)
- ptrace-based freezing/hooking (incompatible with real-time requirement)
- Multi-user/profile-aware scripting

## Safety summary

All safety rules live in `AGENTS.md` and override everything else: absolutely no writes to
bootloader-protected partitions or images (boot, init_boot, vendor_boot, dtbo, vbmeta/AVB,
recovery, preloader, lk, tee, modem, efs, persist...), no raw block-device writes at all,
persistence confined to `/data/adb/memoryksu/`, full uninstallability, no reboots triggered
by the module, and fail-closed permissions. The project must remain brick-proof on both
rooted device classes.
