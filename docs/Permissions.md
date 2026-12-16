# Permissions — MemoryKSU

Fail closed: every Lua capability call goes through C++, checks the script's requested
permission **and the live user approval**, then acts. Approval does not imply enabling a
script; enabling does not approve any capability. Revocation affects the next call.

## Manifest

A directory supplied to `script install` contains `manifest.conf` and `script.lua`:

```ini
name = my-inspector
version = 1.0
description = Reads mappings of one app
target = com.android.systemui
read = com.android.systemui
capability = logs
```

Printable ASCII, LF separators, blank lines and full-line `#` comments. `name` required,
1..64 ASCII letters/digits/dot/underscore/hyphen, not starting with dot or containing `..`.
Version/description optional and single-use. Up to 16 distinct `target` lines; zero for a
logs-only script. `read` and `write` each request that bit for a previously declared target
(order independent). `capability` values: `logs`, `overlay`, `sandbox-io`, one per line.
Unknown keys, duplicates, empty values, malformed package names or control/NUL characters
are rejected, not ignored. Package names follow the user-0 package database.

The manifest is not executable Lua. A script has no API to write it or its installed source.

## Approving in the WebUI

Open MemoryKSU's WebUI from KernelSU Manager. In **Scripts**, choose two files
(`manifest.conf` and `script.lua`), paste their text, or install a bundled reference script.
Imported/replaced code starts disabled and ungranted. Open **Permissions** and review each
package's Read RAM / Write RAM checkbox and each capability. Unchecked requests remain
denied. **Save permissions** applies the selection atomically, without enabling or starting
the script. A script replaced while the dialog is open requires fresh review.

Then enable the script and press **Run**. **Console** shows incremental output and errors
for the selected script; **History** shows past runs, permission changes and memory-write
intents/results. **Disable** stops a running script. **Remove** requires confirmation and
deletes its code, approvals and sandbox files. Closing a permission dialog without saving
changes nothing.

Root commands below remain available for administration and verification.

## Root administration

Commands below use the installed daemon client as root (for example inside `adb shell su`).
The client sends argument strings over a private Unix socket, never evaluates shell code.
Responses are JSON `{ "ok": true, "data": ... }` or `{ "ok": false, "error": ... }`.
Exit 0 means the request was accepted; asynchronous run failures appear in `script show`.

```sh
D=/data/adb/modules/memoryksu/bin/memk-sud
$D script install /data/adb/modules/memoryksu/samples/01-hello
$D script show hello
$D script enable hello
$D script run hello                # run ends with a permission error: logs not approved
$D script grant hello capability logs
$D script run hello
$D script show hello               # running flag, console lines, error, requests and grants
$D script revoke hello capability logs
$D script disable hello
```

Package grants are separate, per operation:

```sh
$D script install /data/adb/modules/memoryksu/samples/02-regions
$D script grant regions com.android.systemui read
$D script grant regions capability logs
$D script enable regions
$D script run regions
```

| Subcommand | Effect |
|---|---|
| `script list` | installed scripts, state and manifest/grants metadata; no console snapshots |
| `script show <id>` | one script's metadata and latest 256 console lines |
| `script install <directory>` | validates manifest and text-only Lua syntax; installs atomically |
| `script grant/revoke <id> <package> read/write` | changes exactly one requested package bit |
| `script grant/revoke <id> capability logs/overlay/sandbox-io` | changes one requested capability |
| `script enable/disable <id>` | permits runs / revokes run permission and stops current run |
| `script run/stop <id>` | starts an independent VM / requests cancellation and waits for it |
| `script reset <id>` | removes approvals, disables, stops; keeps code and data |
| `script remove <id>` | revokes approvals, stops, removes code and its sandbox files |

Unrequested grants cannot be approved. Every code replacement resets all approvals and
leaves the script disabled; updated code never inherits consent intended for older code.
Live Lua VMs cannot invoke the administrative IPC or obtain a shell/native socket API.
Only root clients pass `SO_PEERCRED`; socket mode 0600 under a 0700 sandbox adds filesystem
protection. Root administrators remain trusted and can already control device memory.

## Persistence and identity

- Root-owned `state/grants.conf`, **0600**, regular file, single link, no symlink components.
  Missing file means zero approvals; malformed/unsafe file prevents daemon startup.
- Human-readable `enabled/disabled = <id>`, `package = <id> <package> read,write`, and
  `capability = <id> logs,sandbox-io`. Treat it as daemon-owned; use administration, not
  manual edits. Writes use exclusive temporary files, fsync, atomic rename, directory fsync.
  A durability error is reported, not silently accepted.
- Installed `scripts/<id>/bundle` atomically contains a decimal manifest-byte-length line,
  manifest bytes, then source bytes. `data/` is separate and the only script-writable area.
- Verified package name + UID + process start time gate memory operations. Native/root,
  isolated and non-user-0 targets are denied. Packages sharing a UID share the Android
  security principal: a same-UID process can choose its own name. This is not stronger than
  Android's UID isolation and is not an anti-spoof boundary within a shared UID.
- Every memory write records script id, package, PID, address, length and interface **before**
  the write. Partial writes are reported and their actual byte count is logged.
- No partitions, AVB, mounts, SELinux changes or reboots. All persistence stays under
  `/data/adb/memoryksu/`; uninstall removes it. See [Safety](Safety.md).

## Companion approvals (M4)

Home's **Install / update companion** action is the only module path that installs the
companion APK. In the app, grant Android overlay special access and separately approve
KernelSU `su` access. Neither permission approves any Lua capability. The floating menu
can enable/run or stop/disable scripts and display their actual package read/write grants;
it cannot approve a script, edit manifests, or access target memory itself. Approve script
grants in the WebUI. Root administrators remain trusted.

The companion keeps script metadata and console output in RAM only. M5 persists just one
private overlay-enabled lifecycle boolean; it is not a script grant and cannot enable or
start any Lua script. Recovery still needs Android overlay access and approved KernelSU
root before drawing. Explicit Stop or failed daemon/permission checks disable recovery;
Android/OEM restrictions may require the user to reopen the app and press Start.

A 15-second daemon lease bounds pending overlay messages; revocation, disabling and code
replacement purge queued output. Disabling the module stops the daemon, and the companion hides its overlay
on its next bounded poll. Uninstall removes the companion through Package Manager for the
primary user, including its private Android lifecycle data.

API signatures, limits and examples: [Lua API](Lua-API.md).
