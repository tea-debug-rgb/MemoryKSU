# Safety — MemoryKSU

`AGENTS.md` is binding. This guide explains the shipped safety boundaries and what they
**do not** guarantee. MemoryKSU can change a running app's RAM; a valid grant does not make
an address, value or script safe. Start with the [logs-only tutorial](Permissions.md#your-first-script-no-target-memory-access)
and use only controlled fixtures for write experiments.

## Device and architecture boundaries

MemoryKSU's module code:

- Does not write protected partitions/images, raw block devices or Android Verified Boot
  structures, including boot images, VBMeta, hashtrees and rollback indices.
- Does not mount a `system/` tree, change global SELinux policy, flash anything, switch
  slots, or initiate device/framework restarts. There is no `sepolicy.rule` or injection
  into System UI, zygote, `system_server` or another app.
- Uses `process_vm_readv` / `process_vm_writev` and `/proc/<pid>/mem` with mappings from
  `/proc/<pid>/maps`. It does not attach with `ptrace` or intentionally suspend targets.
  A target continues running and changing during access; this is not snapshot isolation.
- Runs memory access and Lua in the root C++ daemon. A separately signed Android companion
  uses its own application context and public overlay APIs. Its bounded, shell-quoted
  commands administer scripts only; it is not the memory runtime.
- Installs/updates the companion only after the explicit **Install / update companion**
  WebUI action, through Android Package Manager for user 0. No Android/root/Lua permission
  is granted by installing either the module or the APK.

The same module is intended for compatible KernelSU setups with unlocked or locked
bootloaders/temporary root. This is **not** a claim that every device, OEM policy or root
setup has been tested. MemoryKSU does not create root or make temporary root persistent.
Reported boot-state properties in Home are informational, not attestation.

The blocking `post-fs-data.sh` only creates the module sandbox and sets its mode.
`service.sh` launches the daemon in KernelSU's non-blocking late-start stage; an already
running daemon is left alone. Hot installation restarts **only the module daemon**, keeping
its sandbox, and stops its active Lua VMs. These boundaries reduce boot-chain exposure;
static checks are not a proof of universal failure immunity. See the
[KernelSU module/boot-script contract](https://kernelsu.org/guide/module.html#boot-scripts)
and KernelSU's [safe-mode guide](https://kernelsu.org/guide/rescue-from-bootloop.html).
No restart command is part of installation or troubleshooting here.

## Where persistence is allowed

| Location | Content / owner |
|---|---|
| `/data/adb/memoryksu/` | Root-owned module sandbox: scripts, own-script files, grants, PID/socket state, daemon logs, activity history and write log. |
| `/data/adb/modules/memoryksu/` | KernelSU-managed installed module, binary, bundled samples and companion APK. |
| `/data/local/tmp/memoryksu/` | Build/test artifacts only. Not a script's general-purpose writable directory. |
| `/data/app/` entries assigned to `com.memoryksu.companion` | Package Manager-managed APK/runtime artifacts for this package only. |
| `/data/user/0/com.memoryksu.companion/` | Android-managed private lifecycle data: the app writes one overlay-enabled boolean, not scripts, grants, memory contents or history. |

The module sandbox is root-owned, mode `0700`. Lua's `sandbox-io` permission is narrower:
only bounded files in `/data/adb/memoryksu/scripts/<id>/data/`, with no arbitrary paths,
traversal or symlinks. The companion keeps script metadata and console output in RAM.
It does not copy them into Android private storage. Logs/history may still contain
sensitive package names, addresses or anything a script deliberately logs; review and
redact them before sharing.

## Memory access risks and the write-ahead log

1. A Lua operation must have the manifest request **and** live approval for its specific
   package/operation or capability. Read and write are independent; `write` is never an
   implicit `read` grant, nor vice versa. Enabling does not approve capabilities.
2. A target must resolve to a non-root verified user-0 package identity. The daemon checks
   process name, package UID and PID start time; operations revalidate identity. Lua writes
   hold a `/proc/<pid>/mem` descriptor for the original address space before the final
   identity/grant check, reducing the PID-reuse/exec race. This does not freeze memory.
3. A mapped range must permit the operation. Mapping checks can race with the running
   target's exit, remap or mutation, so **a failed write can already have changed bytes**.
   Successful multi-byte access is not a transaction or an atomic update visible to the app.
4. Before a write, `/data/adb/memoryksu/state/writes.log` records a durable intent: script
   ID (or root command actor), target package/name, PID, address, requested length and
   interface. If the intent cannot be durably appended, no transfer is performed.
5. An outcome record reports actual bytes transferred and errors, including partial
   writes. Outcome logging is best effort, not synchronously durable: a crash, storage
   failure or interruption can leave an intent without a matching result. That is not
   evidence that zero bytes changed. Logs rotate and are not an unlimited archive.

**The WAL stores audit metadata, not original bytes. There is no automatic rollback.**
Do not retry a failed write blindly. Reinspect the controlled target's identity, mappings
and data first. Stop, revoke, disable, script removal and module uninstall only prevent
future activity; none reverses changes already made. Even RAM-only edits can crash the
app or influence what that app later saves or sends. Avoid production/system processes
for write testing and never copy an address between unrelated process lifetimes.

Package verification is not stronger than Android's UID isolation. Packages sharing a UID
share a security principal, and a same-UID process can choose its own name. Unidentified
native, root, isolated and secondary-user processes are not available through the Lua
package API. Other root administrators remain trusted: Lua grants do not restrict what
an unrelated root program can do. Background: Android's
[application sandbox](https://source.android.com/docs/security/app-sandbox), Linux
[proc interfaces](https://docs.kernel.org/filesystems/proc.html) and the Linux
[`process_vm_readv` / `process_vm_writev` interface](https://man7.org/linux/man-pages/man2/process_vm_readv.2.html).

## Phase 2 agent and runtime boundaries

MCP is OFF by default and after a daemon restart. Enabling binds one verified Wi-Fi
private IPv4 address, never a wildcard/cellular/VPN fallback. A fresh cryptographic bearer
token is required on every request and rotates on re-enable. The server validates numeric
Host/Origin and LAN peers; Android/OEM networking or SELinux restrictions fail closed.
This is plain HTTP on a trusted LAN: pairing does not encrypt memory contents or tokens
against a network observer. Keep the network private, disable when finished, and do not
forward its port. Discovery never advertises the token.

Agent submissions and changed code require fresh explicit local-user review. An agent has
no approval tool; granting `mcp-run` is separate from target-memory permissions. Reviewed
scripts remain disabled until explicitly enabled. Memory tools run under the reserved
`mcp-agent` identity through the same fail-closed engine; first-use requests cannot execute
before their package grants are approved. Typed, scanned and pointer-derived writes still
use write-ahead attribution. Read-only docs tools cannot access scripts or grants.

Bounded scripts have manifest budgets of 1..3600 seconds (default 30). Only the requested,
user-approved and still-enabled `time-unlimited` capability removes that deadline. Stop
always remains available; unlimited does not remove heap, transfer, scan or watch-count
limits. Unlimited grants are distinctly badged in both UIs, and runs remain in History.
Polling observes sampled changes, not every intermediate write made between samples.

## Stop, disable, remove and uninstall are different

| Action | What stops / what survives |
|---|---|
| **Script Stop** | Cancels and waits for that run. Source, approvals, enabled flag and own data remain; another Run is allowed. |
| **Script disable** | Stops that run and prevents Run until enabled again. Approvals, code and data remain. Re-enabling does not execute it. |
| **Script reset** (root command) | Stops, disables and clears approvals. Source and own data remain. |
| **Replace script** | Requires a stopped run; replaces source/manifest, clears every approval and disables it. Own data remains. |
| **Script Remove** | Revokes approvals, stops, deletes that script's code and own data. Shared daemon/activity/WAL records remain. Cleanup errors are reported, not a promise of complete deletion. |
| **Stop floating button** / companion notification **Stop** | Hides the companion controls, closes its session and clears overlay-recovery intent. Does **not** stop/disable Lua scripts or erase their approvals. |
| **Android force-stop companion** | Stops the Android app until user interaction; not the daemon or Lua VMs, and not a durable opt-out of saved recovery intent. |
| **KernelSU module Disable** | Daemon normally notices the flag on its next 2-second supervisor check and exits, cancelling VMs. Companion hides on a subsequent bounded health check and disables recovery. Source, grants, enabled flags, sandbox data and history remain; KernelSU skips disabled module startup. |
| **Re-enable module** | Does not itself restart a stopped daemon. Use WebUI Home's **Start daemon** or the module's **Action** button once enabled; normal boot service startup also starts it. No saved script auto-runs. Start the companion explicitly if its recovery was disabled. |
| **KernelSU module Uninstall** | The remove flag stops the daemon like Disable. Actual deletion is deferred until KernelSU executes the uninstall hook, not the initial tap. |

Before module removal, retain any source or records you need; there is no WebUI backup
export workflow. Keep original authored files separately. The successful uninstall hook
stops the daemon, force-stops/removes **only** `com.memoryksu.companion` for user 0 through
Package Manager without retaining app data, then deletes `/data/adb/memoryksu/`.
KernelSU removes the installed module directory. This deletes scripts, grants, sandbox
files, logs, history and the companion's saved lifecycle intent. Developer test artifacts
in `/data/local/tmp/memoryksu/` are not removed by this hook.

If Package Manager refuses companion removal, the hook reports failure and exits **before
sandbox deletion**. Do not claim a clean uninstall: the companion and sandbox may remain.
Remove the companion through Android Settings and retain the error for maintenance; do not
use broad deletion commands. Cancelling a pending uninstall before hook execution keeps
the sandbox but does not restore stopped VMs or overlay recovery automatically. KernelSU's
version-specific removal flow is documented in
[v3.3.2 module handling](https://github.com/tiann/KernelSU/blob/v3.3.2/userspace/ksud/src/module.rs).

## Companion recovery and force-stop

**Start floating button** saves only an overlay-enabled choice for Android user 0.
A fresh install defaults off. Android may recover healthy controls after process death,
post-unlock `BOOT_COMPLETED`, or `MY_PACKAGE_REPLACED`. It must still have Android overlay
access, approved companion KernelSU root and a running authenticated daemon before drawing.
It never launches the daemon or starts a Lua script as part of recovery. Module/daemon
updates preserve script approvals but restart no saved runs.

Boot broadcasts can arrive **after** the launcher is visible; a visible home screen is not
proof that recovery is finished. Android/OEM delivery and foreground-service restrictions
can delay or prevent it. First record missing automatic recovery without opening the app;
then check module status, overlay access and KernelSU approval and, if needed, reopen and
press Start. That is **manual recovery**, not automatic-success evidence. A failed
permission, daemon or startup check disables recovery until explicit Start.

**Force-stop is not bypassed.** Android's stopped-package state blocks recovery until the
user directly or indirectly interacts with the app. It does not necessarily erase the
saved boolean. On **Android 15+**, removing the stopped state through user interaction
(such as reopening the app) can deliver `BOOT_COMPLETED`; the receiver may then resume
that saved opt-in. Use **Stop floating button** for a durable off choice before expecting
controls to stay off after reopening. Do not equate Android force-stop or killing a process
with the companion's Stop.

If Android cannot durably save Stop and cannot remove the old preference, the setup screen
warns that old enabled intent may remain. Force-stop via Android Settings until storage is
healthy; remember reopening can permit recovery, then use Stop again to save the off choice.
No global lifecycle settings, app-op edits or SELinux changes are needed or recommended.
Primary sources: [Android stopped-state changes](https://developer.android.com/about/versions/15/behavior-changes-all#enhanced-stop-states),
[foreground-service restrictions/exemptions](https://developer.android.com/develop/background-work/services/fgs/restrictions-bg-start).

## Fail-closed troubleshooting and verification limits

- Missing/unapproved/unrequested grants return errors; they are not silently enabled.
  A stale permission-review revision requires reloading and reviewing again.
- Missing grants storage means no approvals; malformed/unsafe storage or installed bundles
  refuse daemon startup. Preserve evidence and recover through trusted administration,
  not hand-editing permissions or deleting production state to make checks pass.
- Denied memory access can be SELinux/domain policy even when root and Lua approval are
  present. Keep enforcement intact; report daemon/target contexts and the error.
- Unavailable overlay sessions, lost root, removed overlay access, full disk and unsafe
  log files are errors. An absent companion does not produce fake message-delivery success.

The build checks packaged files, architecture, Lua source checksums, companion structure,
and known forbidden-operation/path patterns in module/native/Java sources. APK signing and
identity are checked during the SDK build. These checks are finite static checks, **not**
a malware proof, a review of every imported script, or a claim that all devices passed.
See [Build](Build.md#verification-and-controlled-tests) for controlled-fixture checks and
read-only diagnostics. Include version/build, status, relevant script error and redacted
log excerpts in a report; never publish memory contents or private signing material.
