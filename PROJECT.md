# PROJECT.md — MemoryKSU Project Description

**MemoryKSU** is a KernelSU module for rooted Android devices. Version 0.6.0 ships the
C++ daemon, sandboxed Lua scripts, KernelSU WebUI and a source-built signed companion APK.
The companion is installed or updated only through an explicit WebUI action; it is never
injected into another process.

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
- **Dual-root compatible**: identical module for full rooted (unlocked bootloader) and
  soft-root (locked bootloader, temporary root) users — enforced by the absolute no-boot-write
  policy in `AGENTS.md` §1.

## Architecture

The KernelSU Manager WebUI communicates with `memk-sud` through the module CLI.
The daemon owns Lua execution, permission decisions, memory access and audit records.

## Lua scripting framework

- Official **Lua 5.4** embedded in the daemon; each script gets its own sandboxed VM.
- Every script ships a **manifest**: target package name(s), requested grants
  (`read`, `write` per package), and capabilities (`overlay`, `logs`, `sandbox-io`).
- Grants are approved by the user in the WebUI (and viewable from the floating mini menu
  as read/write badges). Runtime permission checks are enforced in C++ on **every** call,
  fail-closed.

The [Lua reference](docs/Lua-API.md) includes a first-script walkthrough, categorized
signatures, return values, examples, limits and exact permissions:

| Category | Representative calls | Permission gate |
|---|---|---|
| `proc` | `proc.list()`, `proc.by_package(name)`, `proc.modules(pid)` | discovery: implicit metadata; modules: target `read` |
| `mem` | `mem.attach(pid)`, `mem.regions()`, `mem.read(addr, n)`, `mem.write(addr, data)`, `mem.scan(pattern)` | `read` / `write` per package |
| `log` | `log.i/w/e(tag, msg)` | `logs` |
| `ui` | `ui.toast(msg)`, `ui.notify(title, body)` | `overlay` |
| `io` | `io.readfile/writefile` — restricted to the script's own sandbox dir | `sandbox-io` |
| `script` | `script.state()`, `script.stop()`, `script.sleep(milliseconds)` | implicit lifecycle |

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

## Overlay companion app (M4)

The host is a separate Android app with explicit user consent: a draggable floating button,
script run/stop toggles, actual per-package read/write grant badges and a selected-script
console. Permission approvals stay in the WebUI. Home installs/updates the APK and opens
its setup screen; Android overlay access and KernelSU root access require separate approval.
The companion only sends bounded root administrative CLI requests; the daemon remains the
sole Lua/memory runtime. Lua overlay messages use a bounded, short-lived daemon session.
See the [host decision](docs/Architecture.md#android-companion-app-m4-design).

## Soft reboot resilience (M5)

A zygote-only restart ("soft reboot") replaces app processes and `system_server`. The
detached daemon is intended to survive: verification must compare its PID and process
start time, not merely find another running daemon. Installed bundles, approvals and script
enablement remain in the root sandbox; Lua globals and target-process identities are not
serialized or replayed.

The companion remembers only the user's overlay-enabled lifecycle boolean in its approved
primary-user private data. Android sticky-service recovery and protected boot/package-update
broadcasts may restore that enabled service. Actual drawing waits for Android overlay access
and a root-authenticated live daemon session. Explicit Stop and failed permission/daemon
checks disable recovery. Android force-stop blocks recovery until user interaction;
on Android 15+, reopening can deliver a boot broadcast and resume saved enabled intent.
Use the companion's Stop control to keep controls off. Nothing grants root, starts scripts,
injects code or restarts Android automatically.

Android/OEM lifecycle restrictions can suppress recovery. The setup screen explains the
manual path: open the companion and press Start after checking overlay access, KernelSU
root and the module daemon. Actual zygote tests are user-initiated; project tools only
observe before/after state and distinguish automatic from manual recovery.

## Getting started

1. [Build and install](docs/Build.md) the module; the companion is optional for non-overlay scripts.
2. Follow the [Lua reference](docs/Lua-API.md) to create and import your first script.
3. Review [Permissions](docs/Permissions.md) before approving access.
4. Read [Safety and removal](docs/Safety.md) before testing memory writes or uninstalling.

Bundled references cover logging, read-only mappings, read-only scan/watch, overlay output
and binary sandbox files. Memory-write examples require a controlled target; no bundled
sample requests write access to System UI.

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
script/runtime persistence confined to `/data/adb/memoryksu/`, and companion installation
and lifecycle data confined to the separately approved package-managed paths. Uninstall
and its failure cases are described in [Safety](docs/Safety.md). The module never triggers
a reboot and permissions fail closed. The boot-chain policy applies to both rooted device classes.
