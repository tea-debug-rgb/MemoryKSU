# Safety — MemoryKSU

This is the user-facing form of the rules in `AGENTS.md` §1 and §2. `AGENTS.md` is the
binding text; if this page and `AGENTS.md` ever disagree, `AGENTS.md` wins.

> Version 0.5.0 includes a companion APK. Only an explicit WebUI action installs or updates it;
> Android overlay access and KernelSU root access still require separate approval.

## What MemoryKSU never does

- **Never writes a bootloader-protected partition or image.** Not `boot`, `init_boot`,
  `vendor_boot`, `recovery`, `dtbo`, `vbmeta`, `preloader`, `lk`, `tee`, `modem`, `efs`,
  `persist`, nor anything with such a name. There is no code path for it: the module ships
  no `dd`, no image flashing, no raw block-device access (`AGENTS.md` §1.1–1.3).
- **Never touches Verified Boot.** No AVB footer, hashtree or rollback-index write (§1.2).
- **Never mounts anything.** The zip has no `system/` directory; KernelSU overlays nothing
  (§1.5).
- **Never changes SELinux policy.** The module ships no `sepolicy.rule`. If a device's
  policy blocks the daemon, MemoryKSU reports it and stops; it never weakens the policy
  (§2.4).
- **Never reboots the device**, fully or softly. Installs use KernelSU's hot install when
  available; otherwise the module waits for a reboot the *user* decides to do (§1.6).
- **Never stops a target app.** Reads and writes use `process_vm_readv`/`writev` and
  `/proc/<pid>/mem`; `ptrace` is not used (§2.1–2.2). The memory core's self-test proves on
  the device that the target keeps running untraced.

This holds for every rooted device the same way: with an unlocked bootloader (full root)
and with a locked bootloader (temporary root). The module content is identical for both
and nothing in it depends on the bootloader state.

## Where MemoryKSU writes

Only these locations exist on the device (`AGENTS.md` §1.4):

| Location | Owner | Content |
|---|---|---|
| `/data/adb/memoryksu/` | the daemon | sandbox: pid file, logs, scripts, grants, history and write log |
| `/data/adb/modules/memoryksu/` | KernelSU | the installed module (daemon binary and scripts) |
| `/data/local/tmp/memoryksu/` | the developer | device build and test artifacts only |
| `/data/app/` entries assigned to `com.memoryksu.companion` | Android Package Manager | companion APK and package-managed runtime artifacts only |
| `/data/user/0/com.memoryksu.companion/` | Android | private package lifecycle data only; no persisted scripts, grants, memory contents or history |

The sandbox is root-owned with mode `0700`. KernelSU assigns module file labels and sets
the daemon executable to mode `0755`. APK installation streams only the fixed source-built
companion to Package Manager for user 0; it never grants Android permissions or root access.
The app has no memory-access implementation and does not inject code into another package.
Its only private application-written state is one overlay-enabled lifecycle boolean, inside
the approved user-0 package directory. Scripts, Lua approvals, RAM contents and history
remain outside that private directory. Android-controlled recovery never initiates a device
or framework restart and never starts Lua scripts.

## How memory writes are gated

- A read or a write only happens when `/proc/<pid>/maps` shows the whole range as mapped
  with that permission. A read-only or unmapped range is refused before transfer. Because
  the target stays running, concurrent remaps can still cause partial transfers; errors
  report the partial result and the WAL records actual bytes written.
- Every write is recorded **before** it happens in `/data/adb/memoryksu/state/writes.log`:
  who wrote (script id once M2 exists, otherwise the command), which process and package,
  address, length and the interface used — followed by the outcome. A write whose record
  could not be saved to disk is not performed.
- A process only counts as an app's process when its name and its uid both match the
  package list. Packages sharing a UID share the Android security principal; this is not
  isolation between same-UID packages. Start times detect PID reuse, and Lua writes pin the
  original address space before the final identity/grant check.

## What the build enforces

`./build.sh` ends with `verify.sh`, which fails whenever the module zip or the native
sources contain:

- a reference to `reboot`, `fastboot`, `dd`, `flash_image`, `/dev/block`, `mount`,
  `umount`, `chcon`, `setenforce`, a policy-loading tool, or `ptrace`;
- a path outside the three locations above in a script or in the native sources;
- a daemon binary that does not contain both `process_vm_readv` and `process_vm_writev`;
- a bare `stop`/`start` line (Android's soft-reboot commands);
- an absolute path outside the three locations above (plus `/dev/null` and
  `/system/bin/sh`, which are only read or executed);
- a file the module does not consist of, or one that `REPO_LAYOUT.md` does not list.

The verifier permits exactly `companion/companion.apk`, requires a compiled manifest and
one dex, and rejects native APK libraries, extra dex files and APKs elsewhere in the module.
The build additionally verifies APK signatures with `apksigner` and package identity/version
with `aapt2`. Native and companion Java sources are safety-scanned. These static checks are
not a proof against arbitrary malicious code or a binary disguised with another extension.

## Disable, uninstall, undo

| Action in the KernelSU manager | Immediately | At the next boot or KernelSU soft reboot |
|---|---|---|
| **Disable** | the daemon notices the `disable` flag within 2 seconds and exits; every script stops | KernelSU skips the module |
| **Enable** (after disable) | nothing runs until the daemon is started again: open the WebUI, tap the module's **Action** button, or run `memk-sud start` as root | `service.sh` starts the daemon |
| **Uninstall** | the daemon notices the `remove` flag within 2 seconds and exits | `uninstall.sh` stops anything left and **deletes `/data/adb/memoryksu/`**, then KernelSU deletes the module |
| **Undo uninstall** (before the reboot) | nothing to do: the sandbox was kept | — |

**Uninstalling deletes the sandbox.** Save any scripts, grants and history you need before
removal. The uninstall hook stops the daemon, removes `com.memoryksu.companion` for user 0
through Package Manager without retaining app data, then removes `/data/adb/memoryksu/`.
No other package is removed. If Package Manager refuses removal, the hook reports the
failure; remove the companion from Android Settings. Disable/removal flags stop the daemon;
the companion hides its window and disables recovery when its bounded health check loses
access. Only previously user-enabled intent may request Android-managed recovery after
process death, protected boot completion or an APK update. Overlay access and root/daemon
authentication must succeed before drawing resumes. Android/OEM policies can still require
opening the companion and pressing Start. Explicit Stop disables recovery; force-stop is
not bypassed. If Android cannot durably save Stop because storage is failing, the app
reports that limitation and directs the user to force-stop it until storage works.

## Why the module cannot cause a boot loop

MemoryKSU does not participate in boot: its `post-fs-data.sh` creates one directory and
sets its mode, which is all it does in a blocking boot stage; the daemon starts in the
non-blocking `late_start` stage and is not part of `zygote` or `system_server`. If it ever
fails, it logs why and exits; Android boots regardless. KernelSU's own
[safe mode](https://kernelsu.org/guide/rescue-from-bootloop.html) disables the module like
any other.

## Reporting a problem

Include the output of `memk-sud version` and `memk-sud status --json` (run as root) and the
last lines of `/data/adb/memoryksu/logs/daemon.log`.
