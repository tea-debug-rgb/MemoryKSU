# AGENTS.md — MemoryKSU Agent Ruleset

This file is **binding** for every contributor, human or AI (Oh My Pi / any LLM agent).
If a task, ticket, or pull request conflicts with this file, this file wins. Raise the
conflict instead of resolving it silently.

Project summary lives in `PROJECT.md`; repository structure in `REPO_LAYOUT.md`.
This file is the rulebook.

---

## 1. Bootloader & partition safety — ABSOLUTE, zero tolerance

MemoryKSU must be usable on **unlocked-bootloader rooted devices** and on
**soft-rooted devices with a LOCKED bootloader** (temporary root). There must be
**zero possibility of bricking any device's boot chain**. Therefore:

1.1. **Never write to any bootloader-protected partition or image.** This includes, without
exception: `boot`, `boot_a`, `boot_b`, `init_boot`, `vendor_boot`, `recovery`, `dtbo`,
`dtbo_a/b`, `vbmeta`, `vbmeta_system`, `vbmeta_vendor`, `preloader`, `xloader`, `lk`,
`tee`, `modem`, `efs`, `persist`, and any partition whose name contains `boot`, `dtbo`,
`vbmeta`, `preloader`, `xloader`, `lk`, `tee`, or `modem`. `dtbo`-style aliases count too.
When in doubt about a partition name, it is forbidden.

1.2. **Never write, move, truncate, or rehash Android Verified Boot (AVB) structures** —
no AVB footer, VBMeta hashtree, or rollback-index writes of any kind.

1.3. **No raw block-device writes.** `dd`, `flash_image`, direct `open()/write()` on
`/dev/block/*` or `/dev/block/by-name/*` are forbidden in all project code, installer
scripts, test scripts, and documentation examples. Reading `/dev/block/*` is allowed only
for device-info detection, and only read-only.

1.4. **Allowlist for persistence.** The only writable locations in the entire project are:
- `/data/adb/memoryksu/` — module sandbox: scripts, manifests, logs, state
- `/data/adb/modules/memoryksu/` — the installed module itself (managed by KernelSU)
- `/data/local/tmp/memoryksu/` — build/test artifacts only
- `/data/app/` entries assigned by Android Package Manager to `com.memoryksu.companion`
  (for example `/data/app/~~*/com.memoryksu.companion-*/`) — companion APK and package-managed
  runtime artifacts only. The module may install/update this package only from an explicit
  user action in its WebUI; module uninstall removes it through Package Manager.
- `/data/user/0/com.memoryksu.companion/` — Android-managed private package lifecycle data
  for the primary user. The app must not persist scripts, grants, memory contents, or history
  here; Package Manager removes this directory when the companion is uninstalled.

Everything else is read-only by default. Any new writable path requires a written change to
this section first. The two companion-package entries above are the maintainer-approved M4
exception; no other app package, user profile, or `/data/app` path is writable.

1.5. **Uninstallability.** Uninstalling the module must restore the device to its prior
state: no residue outside the allowlist, no lingering system modifications, no injected
code left running. The module uninstall hook removes its `com.memoryksu.companion` package
through Android Package Manager; disabling the module makes the companion hide its overlay
when the daemon stops.

1.6. **No reboot- or bootloader-triggering actions.** The module never calls `reboot`,
`fastboot`, or touches A/B slot switching. A full device reboot is a user decision, never
a project action.

## 2. Runtime memory-access rules

2.1. Read/write must use **`process_vm_readv` / `process_vm_writev`** or
**`/proc/<pid>/mem`** (with `/proc/<pid>/maps` for addresses). These do not stop the
target process.

2.2. **`ptrace` attach is forbidden** as a read/write mechanism: it pauses the target
and defeats the "real-time, no-pause" requirement. (`process_vm_readv` and `/proc/mem`
themselves require `CAP_SYS_PTRACE`, which root provides — that is fine; the rule is about
*stopping* the target.)

2.3. Every write performed by a script must be attributable: log the script id, target
package, address range, and length, before the write happens. Write-ahead logging lives in
the module sandbox (§1.4).

2.4. SELinux: the daemon must run in a context that permits its syscalls; if a device
enforces and blocks access, report and degrade gracefully — **never propose weakening
global SELinux policy** without an explicit written approval task.

## 3. Overlay & API compatibility rules

3.1. **Public Android APIs only** for the front-end: `WindowManager`,
`TYPE_APPLICATION_OVERLAY`, `SYSTEM_ALERT_WINDOW`, standard Views. No hidden/internal
SDK APIs, no reflection into `@hide` framework classes, no SurfaceFlinger private
interfaces, no custom native-surface hacks. Rationale: cross-device compatibility is a
project pillar; private APIs are exactly how overlay projects break between OEM builds.

3.2. **M4 host decision (maintainer-approved):** ship a separate, user-installed Android
companion package `com.memoryksu.companion`. The KernelSU v3.3.2 manager does not declare
`SYSTEM_ALERT_WINDOW`, while the public `InMemoryDexClassLoader` loads code only into the
process that calls it; there is no public cross-process dex injection API. Do not inject
code into System UI or another package. The companion is installed/updated only after an
explicit WebUI action, requests overlay special access through Android Settings, and uses
only its own application context and the public APIs in §3.1. A user separately grants this
package KernelSU `su` access before it can administer scripts. This decision replaces the
original in-process-host design.

3.3. **The companion app never performs memory access itself.** It may issue bounded,
shell-quoted `memk-sud script ...` administration commands through user-approved KernelSU
`su`; the root-only C++ daemon remains the only process that opens targets or accesses
memory. The front-end is a UI client, not a scripting or memory runtime.

## 4. Permission model rules (LSPosed-style, fail-closed)

4.1. Every Lua capability goes through the C++ permission engine. **Fail closed**: no
grant, no call — errors returned to the script, never silent degradation.

4.2. Scripts declare a manifest: target package names, and per-package `read` / `write`
grants, plus separate capabilities (`overlay`, `logs`, `sandbox-io`). The user approves or
denies each grant in the WebUI before first run. Runtime checks happen on **every** call,
not just at load time.

4.3. No permission can be escalated from within a script, and no script may modify its
own manifest, another script's manifest, or the permission database.

4.4. The permission store is root-owned; scripts run with exactly the privileges their
grants imply and nothing more.

## 5. Code standards

5.1. Back-end: modern C++ (NDK `libc++`), arm64-v8a primary (armeabi-v7a optional later).
Lua host embeds **official Lua 5.4** sources; every Lua-facing C function checks its
arguments and permission before acting.

5.2. Companion front-end: minimal Java, no third-party UI dependencies, one dex in a
separately signed APK included in the module zip. Building requires an Android SDK and a
maintainer-controlled signing key; never commit a key or signed artifact.

5.3. WebUI: vanilla JS or a single bundled lightweight front-end; must work inside the
KernelSU manager's WebView as-is.

5.4. All user-facing strings in English; code identifiers in English.

5.5. Every syscall or public API used must appear (with a documentation link) in the
relevant doc file — this is how we satisfy the "verify against real docs" rule.

## 6. Repository workflow

6.1. Keep the tree exactly as `REPO_LAYOUT.md` describes; additions require updating that
file in the same change.

6.2. `build.sh` must be the single reproducible entry point producing the module zip.
No artifact is committed; sources only.

6.3. Documentation updates ship **with** the change they describe — code that adds a Lua
function without its `docs/Lua-API.md` entry is incomplete and not mergeable.

6.4. Sample scripts in `scripts/samples/` must be runnable reference implementations, kept
in sync with the API docs.

## 7. Verification duty

Before writing code against KernelSU or Android behavior, consult primary sources
(kernelsu.org, developer.android.com, AOSP, lua.org) — internet is available. Record the
consulted link in a comment or doc entry. **Never invent an API signature from memory
alone.** Unverifiable items get marked `TODO(verify)` and surfaced to the maintainer.

## 8. Safety impact reporting

Every commit message ends with one line:

```
Safety: <none | describes any touch on §1 allowlist paths, mounts, SELinux, injection>
```

A commit touching injection, the permission engine, or any §1-adjacent area must describe
why the change cannot affect the boot chain.

## 9. Prohibited outright

- Bootloader/unlock/relock tooling of any kind inside this repo
- Shipped binaries from unknown origins; everything is built from source in-repo
- "Temporary" hacks that write outside the §1.4 allowlist
- Obfuscation of the memory-access or permission-check code paths
