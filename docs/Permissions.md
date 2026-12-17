# Permissions — MemoryKSU

MemoryKSU embeds Lua 5.4 in the root daemon; the companion is only a UI client.
A manifest **requests** access; it does not grant it. Every capability operation checks
both the request and the current user approval in C++. Missing approval fails with an
error. Enabling a script and approving its permissions are separate actions.

For module installation and companion setup, start with [Build: installing](Build.md#installing-on-a-device).
For the complete scripting surface and limits, see [Lua API](Lua-API.md). The
[official Lua manual](https://www.lua.org/manual/5.4/manual.html) describes the language,
not additional libraries available in this restricted host.

## Your first script: no target memory access

Create two plain-text files on your computer. Save the manifest as printable ASCII with
LF line endings; save Lua as UTF-8 text. Do not zip the files for the WebUI import.

`manifest.conf`:

```ini
name = my-first-script
version = 1.0
description = Writes one console message
capability = logs
```

`script.lua`:

```lua
log.i("first", "Hello from MemoryKSU")
```

1. In KernelSU Manager, open MemoryKSU's **WebUI → Scripts → Install from files**.
2. Choose both files, or paste their contents into **Manifest text** and **Lua source**.
   Review both texts before pressing **Install disabled**. Imports are syntax-checked,
   not executed. The WebUI normalizes line endings to LF.
3. Find `my-first-script`, open **Permissions**, select **Console output** (`logs`),
   and press **Save permissions**. No package Read RAM or Write RAM is needed.
4. Toggle **Disabled** to **Enabled**, then press **Run**. In **Console**, select
   `my-first-script`; expect `I [first] Hello from MemoryKSU`. This short run can be
   idle again before the next screen refresh. Check its error field as well as output.
5. For a longer script, **Stop** ends the current run but leaves it enabled and approved.
   Toggle **Enabled** off to stop it and prevent another run. **Remove** asks for
   confirmation, then deletes that script's code, approvals and sandbox files.

No companion, Android overlay permission or target app is required for this example.
**Reference scripts → Install sample** is another import route; samples also start
unapproved and disabled. Read their source and prerequisites before running them.

## Exact manifest syntax

The installed script ID is the `name` value, not the source folder name or filename.
A root `script install <directory>` reads exactly `manifest.conf` and `script.lua` from
that directory. WebUI import accepts the same contents without requiring a device directory.

A memory-target declaration might look like this (replace the example with your own
controlled test app; this is not needed for the hello script):

```ini
name = own-app-inspector
version = 1.0
description = Reads mappings from my test app
target = com.example.memoryfixture
read = com.example.memoryfixture
capability = logs
```

| Key | Accepted value and meaning |
|---|---|
| `name` | Required once. 1–64 ASCII letters, digits, `.`, `_` or `-`; no leading `.` and no `..` anywhere. |
| `version` | Optional, once; nonempty printable ASCII text. Informational, not an approval boundary. |
| `description` | Optional, once; nonempty printable ASCII text. |
| `target` | One package per line; at most 16 distinct packages. May be omitted entirely. Declaring a target alone requests no read/write bit. |
| `read` | One declared package per line; requests only its read bit. |
| `write` | One declared package per line; requests only its write bit. Omit for read-only scripts. |
| `capability` | Exactly one of `logs`, `overlay`, `sandbox-io`, `time-unlimited`, `mcp-run` per line. Repeat for different capabilities. |
| `runtime_seconds` | Optional once: unsigned decimal integer **1–3600**, default **30**. The original run deadline remains in effect unless `time-unlimited` is currently granted. |

Rules enforced by the parser:

- Manifest maximum: **64 KiB**. Only printable ASCII (`0x20`–`0x7e`) and LF are accepted;
  tabs, CR/CRLF, NUL, BOM and non-ASCII text are rejected by the daemon parser.
- Lines are `key = value`, with optional ASCII spaces around the key/value. Keys and
  capability names are case-sensitive. Blank lines and full-line `#` comments are allowed.
  There are no quoted values, escape processing or inline comments: quotes or `#` after
  a value are literal characters, not INI syntax.
- `target`, `read` and `write` lines may appear in any order, but every read/write package
  must have a matching `target` somewhere. Each package name is 1–255 characters; each
  dot-separated segment starts with an ASCII letter, followed by ASCII letters, digits
  or `_`. No empty segments. Syntax acceptance does not prove a package is installed.
- Repeated scalar keys, duplicate targets, duplicate read/write requests for the same bit,
  duplicate capabilities, unknown keys/capabilities and empty values are errors.
  Do not use comma-separated package or capability lists in a manifest.
- Lua source is at most **1 MiB**, valid UTF-8 text without literal NUL bytes; binary Lua
  bytecode is rejected. A Lua string escape such as `"\0"` is source text and is allowed.

The manifest is not executable Lua. Scripts cannot change their own installed source,
manifest, another script's files or the permission database through the scripting API.

## Requested versus granted

| Access | Request | Separate approval | Permits |
|---|---|---|---|
| Package read | `target = <package>` and `read = <package>` | That package's **Read RAM** | Mappings/module paths, reads and scans. |
| Package write | `target = <package>` and `write = <package>` | That package's **Write RAM** | Writes to that verified package; never implies read. |
| Console | `capability = logs` | **Console output** | `log.i/w/e` and the restricted `print`. |
| Overlay | `capability = overlay` | **Companion overlay output** | Script messages/notifications through a live companion session. |
| Files | `capability = sandbox-io` | **Own sandbox files** | Bounded files in this script's own `data/` directory, not arbitrary device files. |
| Unlimited runtime | `capability = time-unlimited` | **Unlimited runtime** | Remove the declared runtime cap while this live grant remains approved. Revocation restores the original deadline, not a new budget. |
| Agent runs | `capability = mcp-run` | **Agent-triggered runs** | Permit MCP to start this reviewed script only while the user has separately enabled it. Never implies memory, unlimited runtime, or approval of updates. |

Read and write are independent **in both the manifest and the approval store**. Read
never permits write, and write never permits read. A known PID can be attached with either
approved package bit. PID discovery (`proc.list`/`proc.by_package`) needs no package grant;
mappings/module paths, reads, scans and reading back a write still require read.
See the individual API prerequisites in [Lua API](Lua-API.md).
Unrequested permissions cannot be approved, even by the administrative grant command.

In **Permissions**, disabled package checkboxes are not requested. Unchecked requests
remain denied. **Save permissions** replaces the selection atomically but does not enable
or run the script. Cancel or closing without saving changes nothing. A stale dialog after
code replacement is rejected; reopen it and review the new source/requests.

Approvals are checked again on each operation; revocation blocks subsequent calls, not
past effects or an already completed transfer. Runtime permission errors are not an excuse
to broaden a manifest blindly. Approve only the actual operation and target you reviewed.

### Replacing a script

Stop a running script before importing another bundle with the same `name`. Replacement
is refused while it is running. Every successful replacement, even identical source or a
smaller manifest, clears **all** approvals, leaves it disabled and requires fresh review.
Changing `version` does not preserve consent. Its existing sandbox `data/` survives;
replacement is not a clean-data reset. Source installation is atomic, but an I/O failure
can already have revoked old approvals. Refresh state after any reported mutation error
instead of assuming nothing changed.

## Three distinct approval layers for floating controls

Module installation includes an APK but **does not install the Android app**.

1. In WebUI **Home**, tap **Install / update companion**, then **Open companion**.
   Installation is only for Android user 0 and updates need the original signing identity.
2. In the companion, tap **Allow overlay access** and enable MemoryKSU in Android's
   special-access Settings screen. Return and tap **Start floating button**.
3. Separately approve `com.memoryksu.companion`'s **KernelSU root request**. Shell's root
   approval and the manager's root bridge are not the companion's approval.
4. Approve each **Lua script's** package bits and capabilities in the WebUI as above.
   Neither Android overlay access nor companion root approves any Lua grant.

On Android 13+, **Allow notifications (optional)** controls Android notifications, not the
Lua `overlay` grant. Blocked script notifications are explicitly shown in the overlay
instead; the foreground-service notice may be visible only in Android's Active apps UI.
See Android's [overlay Settings](https://developer.android.com/reference/android/provider/Settings#ACTION_MANAGE_OVERLAY_PERMISSION)
and [notification permission](https://developer.android.com/develop/ui/views/notifications/notification-permission).

The floating **MK** button/menu displays actual grants, manages enable/run/stop/disable,
and shows a selected script's live console. It can display and explicitly approve or reject pending MCP reviews, but cannot edit
source, and the companion never accesses target memory. The daemon's overlay session has
a renewable 15-second lease; messages are bounded, not durable delivery. Removing the
overlay grant, disabling or replacing code purges that script's queued messages.

**Stop floating button** hides controls and clears saved overlay-recovery intent; it does
**not** stop Lua scripts. Use each script's Stop/disable separately. Android force-stop
blocks companion recovery until user interaction, but does not clear the saved opt-in.
On Android 15+, reopening can deliver `BOOT_COMPLETED` and resume a still-saved opt-in.
For controls to stay off after reopening, use the companion's Stop. Details:
[Safety: companion recovery](Safety.md#companion-recovery-and-force-stop).

## Root administration

These commands are optional alternatives to the WebUI, entered in an already authorized
root shell. They administer the bundled logs-only sample; they do not touch target RAM.
Installing an already present `hello` replaces it and resets its approvals, so use the
WebUI's separately named first-script example if you need to preserve that sample.

```sh
D=/data/adb/modules/memoryksu/bin/memk-sud
$D script install /data/adb/modules/memoryksu/samples/01-hello
$D script show hello
$D script grant hello capability logs
$D script enable hello
$D script run hello
$D script show hello
$D script stop hello
$D script disable hello
```

The private Unix-socket client passes arguments, not executable shell text. Responses are
JSON `{ "ok": true, "data": ... }` or `{ "ok": false, "error": ... }`. Exit 0 accepts
the request; a run is asynchronous, so inspect `script show`/Console for completion errors.
A mutation may already have applied if subsequent activity-journal persistence fails.

| Subcommand after `script` | Effect |
|---|---|
| `list` / `show <id>` | List metadata / show one script, error and latest console (up to 256 lines). |
| `install <directory>` | Validate and install source; disabled, no approvals. |
| `grant <id> <package> read` / `write` | Grant exactly one requested bit; replace the final word to choose the operation. |
| `revoke <id> <package> read` / `write` | Revoke exactly that bit, not the other bit. |
| `grant <id> capability logs` | Grant a requested capability; use `overlay` or `sandbox-io` instead of `logs` as appropriate. `revoke` removes it. |
| `enable <id>` / `disable <id>` | Allow future runs / stop and prevent runs; retain grants and data. Enabling does not run. |
| `run <id>` / `stop <id>` | Start a new independent Lua VM / cancel and wait for that run; Stop keeps enablement/grants. |
| `reset <id>` | Stop, disable, clear approvals; retain source and data. |
| `remove <id>` | Revoke approvals, stop and delete installed source and own sandbox files. Shared history/WAL remain. |

Only root clients pass the daemon's peer-credential check; socket mode `0600` and a
root-owned `0700` sandbox add filesystem protection. These Lua restrictions are not a
security boundary against other root administrators, who can already change device RAM.

## MCP review and runtime controls

MCP is unprivileged. New or changed submissions are stored as **pending**, not installed
or executed. The root-only overlay/WebUI review shows the complete manifest/source,
all requested package bits and capabilities, the runtime budget and a bounded update
diff. A SHA-256 digest identifies exact bundle content; each changed pending request
also has a fresh revision. Old approval/rejection dialogs are rejected.

A pending update revokes and stops the installed script and blocks runs and ordinary
approval/grant/enable commands. Rejection discards the submission; it does not restore
revoked approvals. Root changes to the installed script make an earlier review stale.
Identical already-installed MCP content is a no-op; identical pending content reuses
that pending review unless its installed base changed.

Review approval installs a script **disabled**, granting only the selected requested
subset. The user must separately enable it. MCP never auto-enables a disabled script,
even if `mcp-run` was approved. MCP Stop needs no grant and is recorded in History.
An Unlimited badge represents a request **and** actual grant, never a request alone.

Direct memory tools use reserved identity **`mcp-agent`**, the same live C++ Engine,
verified package/PID identity and pinned, write-ahead-logged writes as Lua. A new
package or additional requested bit creates a memory review and **fails the operation**.
Approval never replays that failed request. Read and write remain independent; review
selection is a subset of the displayed per-package bits.

Root administration:

- `script reviews` lists complete pending requests.
- `script review-approve <id> <revision> <capabilityBits> [package=bits ...]`
  approves exactly that revision; package bits are `1` read, `2` write, `3` both.
  Capability bits are logs `1`, overlay `2`, sandbox-io `4`, time-unlimited `8`, mcp-run `16`.
- `script review-reject <id> <revision>` discards that exact pending request.
- `script show mcp-agent` displays memory grants. `revoke mcp-agent <package> read|write`,
  `disable mcp-agent`, and `reset mcp-agent` revoke access. New access always needs a
  memory review; the reserved identity cannot be installed as a script.

Pending reviews persist in root-owned sandbox `state/reviews.json`, atomically replaced
and synchronized. Unsafe or malformed persisted review state fails startup closed.
Review display/persistence is bounded to 1800 KiB of serialized JSON in aggregate;
oversized submissions fail rather than hiding or clipping source or permission requests.
Diffs may truncate with an explicit notice; complete new manifest/source remains visible.
See [MCP](MCP.md) for pairing, tools and transport limits.

## Persistence, target identity and failures

- Approvals/enablement live in root-owned `/data/adb/memoryksu/state/grants.conf` (`0600`,
  regular file, single link, no symlink components). Missing file means zero approvals;
  malformed/unsafe state prevents startup. Do not hand-edit it to bypass a rejection.
- Installed `scripts/<id>/bundle` contains the manifest/source; `scripts/<id>/data/` is
  separate. Approvals, code, sandbox data and activity history survive daemon/module
  updates. Running VMs and console snapshots do not survive daemon restart; scripts do
  not auto-run merely because their enabled flag survived.
- Memory operations require a verified user-0 package name and UID, with PID start time
  and identity checks. Native/unidentified, root, isolated and other-user targets are
  unavailable to Lua. Packages sharing a UID share Android's security principal: a
  same-UID process can choose its own name. This is not an anti-spoof boundary within
  a shared UID. See Android's [application sandbox](https://source.android.com/docs/security/app-sandbox).
- Writes can be partial and are not transactional. A durable write-intent record is
  required before transfer, but the WAL is an audit trail, **not an undo log**. Stop,
  disable, revoke, remove and uninstall cannot reverse earlier RAM effects. See
  [Safety](Safety.md#memory-access-risks-and-the-write-ahead-log).

If a call fails, consult Console and History first. A missing grant, absent companion
session, dead/changed target, denied SELinux access, full disk or unsafe permission store
is an error to resolve, not a reason to weaken device security. Installation/setup and
recovery troubleshooting are in [Build](Build.md#troubleshooting).
