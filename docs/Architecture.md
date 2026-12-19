# Architecture — MemoryKSU

> Version 0.9.0 adds redesigned companion setup and resizable Scripts / Console / Reviews tabs, with dockable floating controls, stable console scrolling and fixed review decisions.
> Binding rules live in `AGENTS.md`, the product specification in `PROJECT.md`.

## Components

| Component | Code | Milestone | State |
|---|---|---|---|
| Installer and boot hooks | `module.prop`, `*.sh` | M0 | hot install and hooks exercised on device |
| Daemon process: start/stop/status, single instance, module-flag watch | `jni/daemon`, `jni/log`, `jni/util` | M0 | lifecycle exercised on device |
| Memory core: checked reads/writes, regions, process identity, write-ahead log | `jni/mem` | M1 | round-trip helper and cross-domain reads exercised on device |
| Lua 5.4 host, manifests, permission engine, Lua bindings | `jni/script`, `jni/perms`, `jni/bridge`, `jni/lua54` | M2 | implemented; UI output uses the leased companion transport |
| IPC server and wire protocol | `jni/ipc` | M2 | root-only administrative transport |
| WebUI | `webroot/` | M3 | Home / Scripts / Console / History, native KernelSU bridge |
| Android overlay companion | `frontend/` | M4 | separately approved overlay app; public SDK, no injection |
| Zygote soft-reboot resilience | detached daemon, companion service/lifecycle receiver | M5 | Android-managed recovery with an explicit manual fallback; verify with before/after observer |
| Authoring reference and runnable samples | `docs/`, `scripts/samples/` | M6 | categorized API, approval workflow, build/safety guides and least-privilege examples |
| Lua expansion and runtime policy | `jni/pattern`, `jni/watch`, Lua host/bindings | M7 | typed memory, signatures, checked pointer chains, worker-owned polling and granted-only unlimited runtime |
| Native MCP and explicit agent review | `jni/mcp`, scheduler, both UIs | M8 | opt-in authenticated Wi-Fi listener; revision-pinned review; same memory permission engine |

## Module layout

`dist/memoryksu-<version>.zip` is a plain KernelSU module zip
([module guide](https://kernelsu.org/guide/module.html)); it installs into
`/data/adb/modules/memoryksu/`:

```
module.prop        identity (id=memoryksu)
customize.sh       installer hook: KernelSU/arm64/API checks, 0755 for the daemon, hot-install request
post-fs-data.sh    early stage: creates the sandbox root (root, 0700)
service.sh         late_start stage: starts the daemon (idempotent)
hotinstall.sh      hot install: restarts the daemon from the new version
action.sh          manager "Action" button: prints the status, starts a stopped daemon
uninstall.sh       stops the daemon; removes the companion through Package Manager, then the sandbox
bin/memk-sud       arm64 PIE executable: the whole native back-end
```

The module includes `webroot/`, samples, read-only `docs/`, the Lua license and `companion/companion.apk`.
The verifier rejects APKs at any other path, multiple dex files and native APK libraries.
`build.sh` verifies the APK's signature, package identity and matching module version.
The module ships no `system/` directory and requires no mounts or metamodule.

## Sandbox

The daemon writes to exactly one directory tree
(`/data/adb/memoryksu/`, the `AGENTS.md` §1.4 allowlist):

```
run/memk-sud.pid   pid of the running daemon; doubles as the single-instance lock
logs/daemon.log    daemon log; rotated to daemon.log.1 at 1 MiB
state/writes.log   write-ahead log: intent and outcome of every memory write
```

`scripts/<id>/bundle` holds installed code/manifest; `scripts/<id>/data/` holds script IO.
`state/grants.conf` is the root-owned approval store; `run/control.sock` is administrative IPC.

## Daemon lifecycle

### Start

| Trigger | Script | Effect |
|---|---|---|
| Boot, late_start service stage | `service.sh` | `memk-sud start --module-dir "$MODDIR"` |
| Install or update with hot install | `customize.sh` → `hotinstall.sh` | `memk-sud stop`, then `start` |
| Manager "Action" button | `action.sh` | `memk-sud status`; `start` when it is not running |
| User-initiated framework restart | detached daemon; Android companion lifecycle | original daemon can survive; any later hook start is idempotent, not proof of survival. See the M5 observer below. |

Hot install is requested by `customize.sh` when the installer exports
`KSU_HAS_HOT_INSTALL=true` ([contract](https://kernelsu.org/guide/module.html#hot-install),
[source](https://github.com/tiann/KernelSU/blob/v3.3.2/userspace/ksud/src/hot_install.rs)).
It makes the module live without a reboot, which is what keeps `AGENTS.md` §1.6 ("the
module never asks for a reboot") true on KernelSU v3.3. On older managers the module
becomes active at the next boot the user chooses to do.

`start` detaches the daemon with `fork` → `setsid` → `fork`, so it is not a session leader
and never owns a controlling terminal. The child reports `ok <pid>` or `err <message>`
through a pipe; the caller waits at most 10 seconds and prints the outcome. On success the
daemon's standard streams point to `/dev/null` and diagnostics go to the log file.

### Stop

| Trigger | Effect |
|---|---|
| Module **disabled** in the manager (`disable` flag) | daemon exits within one supervisor tick (2 s); sandbox kept |
| Module **uninstalled** in the manager (`remove` flag) | same; sandbox kept, so "Undo uninstall" loses nothing |
| `uninstall.sh` (next boot or soft reboot) | `memk-sud stop`, remove only user-0 companion through Package Manager, then remove sandbox |
| `hotinstall.sh` | `memk-sud stop`: SIGTERM, SIGKILL after 5 s |
| `SIGTERM` / `SIGINT` | the same graceful path |

### Why the daemon watches the module flags itself

KernelSU's manager only drops a flag file when a module is disabled or uninstalled
(`disable_module`, `uninstall_module` in
[module.rs](https://github.com/tiann/KernelSU/blob/v3.3.2/userspace/ksud/src/module.rs));
`uninstall.sh` runs much later, in `prune_modules` at the next boot. Without a watch, a
running daemon would outlive "Disable"/"Uninstall" until then, violating `AGENTS.md` §1.5
("no lingering … code left running"). The daemon therefore checks
`<module-dir>/disable` and `<module-dir>/remove` every tick and exits when either appears
or the module directory disappears. Anything but "definitely absent" counts as present.

### Single instance

One daemon per device. `start` opens `run/memk-sud.pid` and takes a non-blocking exclusive
[`flock(2)`](https://man7.org/linux/man-pages/man2/flock.2.html) on it; the lock is held
for the daemon's whole lifetime and released by the kernel when it dies, so a leftover file
from an earlier boot is harmless. `status` and `stop` answer "is it running?" by trying to
take that lock (they hold it only for microseconds, hence `start` retries for 500 ms before
reporting "already running"). The lock is taken before the fork and inherited through the
shared open file description, so there is no window in which two daemons can start.

## Lua host and script administration (M2)

The daemon owns `script::Scheduler`, its root-owned permission store and all running VMs.
CLI `memk-sud script ...` is only a socket client: scripts never run in a transient WebUI
shell. Each run has an independent bounded heap and worker; cancellation is atomic, console
buffers are bounded, shutdown cancels and joins workers before removing the daemon lock.
Startup reports ready only after the permission store and IPC listener initialize.
VMs are not auto-restarted after daemon replacement; bundles and approvals persist.

Lua sources remain byte-for-byte upstream; compiling them as C++ selects documented C++
exception unwinding instead of longjmp across binding-local C++ resources. Only safe
libraries are registered. See [Lua API](Lua-API.md) and [Permissions](Permissions.md).

### IPC framing

Path `/data/adb/memoryksu/run/control.sock`, AF_UNIX/SOCK_STREAM, mode 0600.
Both endpoints verify peer UID 0 using `SO_PEERCRED`; socket parent directory is 0700.
Each connection carries one request and one response:

- Outer frame: unsigned 32-bit **network byte order** byte length, then payload, max 2 MiB.
- Request: network uint32 argument count (max 32), then for each argument a network uint32
  byte length and bytes (max 4096 each, except `import-chunk` hex at 32768; no NUL).
  These are the words after CLI `script`.
- Response: UTF-8 JSON `{ok:true,data:...}` or `{ok:false,error:"..."}`.
- Bad frames close the connection. Two-second read/write timeouts bound stalled clients.
- `run` starts asynchronously. `show` reports running/error/console; `list` omits consoles.
- Control commands are serialized, VMs run concurrently, store checks are mutex-protected.

The WebUI bridge invokes the CLI as root. The daemon treats each request as data.

MCP is a separate, untrusted network entry point, not an argv-to-root-command bridge.
The HTTP dispatcher exposes only published MCP methods and tool schemas. Scheduler
administration and MCP calls serialize installed-code/grant/review changes, not memory
execution. MCP memory operations release the manager lock after permission-review
preparation; their owned manifest and live, mutex-protected permission checks remain in
effect throughout target access. WebUI refresh, companion lease polling and local
revocation can therefore proceed during a scan or blocked target syscall. Documentation
tools snapshot the configured read-only directory before reading/searching it. Neither
initial MCP admission checks nor MCP audit/result handling hold the manager lock.
VM workers remain independent. At shutdown the listener and transport worker stop before the scheduler joins
VMs, so no handler can retain a destroyed manager. Pairing is RAM-only and always OFF after
a daemon restart. See [MCP](MCP.md) for wire versions, pairing and review semantics.

Runtime deadlines use `steady_clock`: `runtime_seconds` is an integer 1..3600, default 30.
`time-unlimited` removes the deadline only while the live permission engine allows it.
Revocation reinstates the original deadline, not a new budget. Lua instruction hooks and
bounded native checkpoints enforce cancellation; OS scheduling/syscalls prevent a hard
real-time promise of execution ending at an exact wall-clock instant. Watches run on their
VM's owning worker and retain the same cancellation/permission checks. Signature/typed/
pointer-chain operations share a permission-checked session with MCP and pinned WAL writes.


Primary IPC contracts: [unix(7)](https://man7.org/linux/man-pages/man7/unix.7.html),
[socket(2)](https://man7.org/linux/man-pages/man2/socket.2.html),
[bind(2)](https://man7.org/linux/man-pages/man2/bind.2.html),
[listen(2)](https://man7.org/linux/man-pages/man2/listen.2.html),
[accept4(2)](https://man7.org/linux/man-pages/man2/accept.2.html),
[connect(2)](https://man7.org/linux/man-pages/man2/connect.2.html),
[getsockopt(2)](https://man7.org/linux/man-pages/man2/getsockopt.2.html),
[setsockopt(2)](https://man7.org/linux/man-pages/man2/setsockopt.2.html),
[send/recv(2)](https://man7.org/linux/man-pages/man2/recv.2.html),
[htonl/ntohl(3)](https://man7.org/linux/man-pages/man3/htonl.3.html).

New filesystem contracts: descriptor-relative no-follow opens, mode/ownership/link checks,
exclusive temporary files and atomic replacement:
[open/openat](https://pubs.opengroup.org/onlinepubs/9799919799/functions/open.html),
[rename/renameat](https://pubs.opengroup.org/onlinepubs/9799919799/functions/rename.html),
[fsync](https://pubs.opengroup.org/onlinepubs/9799919799/functions/fsync.html),
[fchmod](https://man7.org/linux/man-pages/man2/fchmod.2.html),
[fstat/fstatat](https://man7.org/linux/man-pages/man2/stat.2.html),
[unlink/unlinkat](https://man7.org/linux/man-pages/man2/unlink.2.html),
[rmdir](https://man7.org/linux/man-pages/man2/rmdir.2.html),
[fdopendir](https://man7.org/linux/man-pages/man3/fdopendir.3.html).
Process start time is field 22 of
[/proc/PID/stat](https://man7.org/linux/man-pages/man5/proc_pid_stat.5.html).
Pinned memory descriptors retain the original mm:
[proc_mem_open/mem_rw](https://github.com/torvalds/linux/blob/master/fs/proc/base.c).
Mappings still change concurrently; failed writes can modify a prefix, which the WAL records.

## KernelSU WebUI (M3)

The vanilla ES-module front-end is `webroot/index.html`; no bundle step, framework, CDN or
external network request. It uses the callback form verified against **KernelSU v3.3.2**
(the tag's npm wrapper is **3.3.0**, not a synchronous `exec` return):

```js
ksu.exec(command, "{}", callbackName);
// window[callbackName](exitCode, stdout, stderr)
```

`ksu.moduleInfo()` must identify `memoryksu` at its canonical module directory before any
root command. Every argument is individually shell-quoted. The bridge has bounded timeouts
and serialized commands; mutation failures are surfaced, never silently retried.
CSP allows inline execution only because KernelSU dispatches callbacks with `javascript:`
URLs. Shipped HTML has no inline scripts/handlers; all imported content and log output is
rendered as text, never HTML.

Primary sources at the exact supported tag:
[JS wrapper](https://github.com/tiann/KernelSU/blob/v3.3.2/js/index.js),
[wrapper version](https://github.com/tiann/KernelSU/blob/v3.3.2/js/package.json),
[native exec/moduleInfo](https://github.com/tiann/KernelSU/blob/v3.3.2/manager/app/src/main/java/me/weishu/kernelsu/ui/webui/WebViewInterface.kt),
[WebView setup/file chooser](https://github.com/tiann/KernelSU/blob/v3.3.2/manager/app/src/main/java/me/weishu/kernelsu/ui/webui/WebViewHelper.kt),
[inset ownership](https://github.com/tiann/KernelSU/blob/v3.3.2/manager/app/src/main/java/me/weishu/kernelsu/ui/webui/WebUIScreen.kt),
[module contract](https://kernelsu.org/guide/module-webui.html).

### New daemon requests

- `info`: daemon version/build/PID/context, script statistics and runtime limits.
- `approve id revision capabilityMask [package=bits ...]`: atomic requested-subset approval.
  Revisions change on reinstall/restart; a stale permission dialog cannot approve new code.
  This preserves enablement and does not start a script.
- `import-begin totalBytes`, `import-chunk token offset hex`, `import-finish token`,
  `import-cancel token`: one RAM-only upload at a time, max 1,114,136 bytes, 16 KiB raw
  chunks, exact offsets and 120-second expiry. Finish validates the complete text bundle
  and installs disabled with all approvals cleared. No shell temp files or archive extraction.
- `console id after runId`: sequence cursor, run identity, exact missing-line count,
  structured timestamped lines, runtime state and errors. It reports gaps when the ring
  overwrote unread lines; identical messages still have distinct sequence numbers.
- `history [limit]`: recent lifecycle and permission events plus bounded current/rotated
  WAL tails; limit 1..500. Activity persists across daemon restarts. Output is bounded;
  `truncated` reports incomplete retention windows.

`state/activity.log` stores timestamp + hex-encoded fields, root-owned 0600, durable append,
rotation at 1 MiB with one previous generation. In-memory history keeps 500 events. Malformed
or incomplete old records are omitted with `truncated=true`, never injected into JSON.
Persistent denial entries are capped at eight per run; the ending event includes total
denials, so a denied script cannot spam synchronous disk writes without bound.

Only the selected visible tab polls; console requests are incremental. Hidden documents
pause refresh and stale replies cannot update a new selection. Script-list status refresh
is shared; history re-renders only when its data/filter changes.

### Web platform and Android observation register

| API | Use / primary contract |
|---|---|
| `Blob.arrayBuffer`, file inputs | [W3C File API](https://w3c.github.io/FileAPI/): read user-selected manifest/source; no root path inferred from filenames |
| `TextEncoder`, fatal UTF-8 `TextDecoder` | [WHATWG Encoding](https://encoding.spec.whatwg.org/): bounded byte uploads, no encoding guessing |
| DOM creation, textContent, events, document fragments | [DOM Standard](https://dom.spec.whatwg.org/): safe text-only rendering |
| HTML dialog, tabs/labels, file inputs | [HTML Standard](https://html.spec.whatwg.org/multipage/interactive-elements.html#the-dialog-element) |
| Visibility state, timers | [Page visibility](https://html.spec.whatwg.org/multipage/interaction.html#page-visibility), [timers](https://html.spec.whatwg.org/multipage/timers-and-user-prompts.html#timers) |
| `getprop ro.boot.verifiedbootstate` (read only) | [AOSP boot-state communication](https://source.android.com/docs/security/features/verifiedboot/boot-flow#communicate-verified-boot-state-to-android); displayed as **reported**, not proof of root persistence or integrity |
| Bounded `pread` journal tails | [POSIX pread](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pread.html) |

No property is changed. No manager settings are edited. The module remains identical for
unlocked-root and locked-bootloader temporary-root setups; it does not infer a root technique
from potentially overridden properties.

## Command line

```
memk-sud start [--module-dir DIR]         start detached; exit 0 when a daemon runs afterwards
memk-sud run [--module-dir DIR]           foreground, mirrors the log to stderr (debugging)
memk-sud status [--json]                  exit 0 running, 3 not running, 1 error
memk-sud stop                             SIGTERM, SIGKILL after 5 s
memk-sud ps [--package NAME]              processes as JSON (pid, uid, name, package, context)
memk-sud maps <pid>                       memory regions of a process as JSON
memk-sud read <pid> <addr> <len>          hex dump, at most 1 MiB per call
memk-sud write <pid> <addr> <hexdigits>   write; logged in the write-ahead log as actor "cli"
memk-sud selftest [--json]                the M1 test described below
memk-sud version
```

`read` and `write` take `--via vm` (default: `process_vm_readv`/`writev`) or `--via mem`
(`/proc/<pid>/mem`). Addresses are decimal or `0x` hexadecimal. The five inspection and
test commands run in the calling root process; they exist for verification and
administration until the IPC of M2 replaces direct calls.

`status --json` prints one object (`running`, `pid`, `version`, `build`, `sandbox`,
`context`) and is the status source of the WebUI (M3). `--module-dir` is the directory
KernelSU installed the module into; passing `$MODDIR` follows the KernelSU rule not to
hardcode the module path in scripts.

## Memory core (M1)

### Two interfaces, one contract

| Interface | Code | Mechanism | Permission check in the kernel |
|---|---|---|---|
| `vm` | `vmem.cpp` | [`process_vm_readv(2)`](https://man7.org/linux/man-pages/man2/process_vm_readv.2.html) / [`process_vm_writev(2)`](https://man7.org/linux/man-pages/man2/process_vm_writev.2.html) | `PTRACE_MODE_ATTACH_REALCREDS` — a check, not an attach |
| `mem` | `procmem.cpp` | `open("/proc/<pid>/mem")` then [`pread(2)`](https://man7.org/linux/man-pages/man2/pread.2.html) / [`pwrite(2)`](https://man7.org/linux/man-pages/man2/pwrite.2.html) | `PTRACE_MODE_ATTACH` at `open` ([proc_pid_mem(5)](https://man7.org/linux/man-pages/man5/proc_pid_mem.5.html)) |

`memory.cpp` puts one contract on top of both (`readMemory`, `writeMemory`):

1. **The range must be mapped with the needed permission.** `regions.cpp` parses
   `/proc/<pid>/maps` and checks every byte of the range. Otherwise nothing happens and the
   reason is returned: "address 0x… is not mapped" or "0x… lies in a mapping without write
   permission: 0x…-0x… r--p /apex/…". The daemon checks this itself on purpose: on kernels
   before the `vm.proc_mem` rework, writes through `/proc/<pid>/mem` were forced
   (`FOLL_FORCE`) into read-only private mappings, so the kernel alone would not refuse
   them ([fs/proc/base.c](https://github.com/torvalds/linux/blob/master/fs/proc/base.c)).
2. **A short transfer is an error.** Both interfaces report fewer bytes when the range
   stops being mapped; the caller never gets a silently partial result.
3. **Every write is logged before it is attempted** (below).
4. **The target is never stopped.** Neither interface attaches; the target has no tracer
   and keeps its scheduling (AGENTS.md §2.1, §2.2).

The maps parser follows the kernel's own printer
([fs/proc/task_mmu.c](https://github.com/torvalds/linux/blob/master/fs/proc/task_mmu.c)):
`<start>-<end> <rwxp> <file offset> <major>:<minor> <inode>[ <path>]`, one mapping per
line, the path padded and possibly empty or containing spaces.

### Process identity (`process.cpp`)

`/proc/<pid>/cmdline` holds the process name: for app processes the package name, or
`package:suffix` for secondary processes, because the zygote sets argv[0] to the "nice
name" ([Zygote.java](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/core/java/com/android/internal/os/Zygote.java)).
A process can rewrite its own command line, so a pid only counts as an app's process when
**both** hold:

- the name up to the first `:` is listed in `/data/system/packages.list`, and
- the process's real uid equals the uid listed there.

`/data/system/packages.list` is written by the framework's package manager — one line per
package, `<package> <uid> <debuggable> <data dir> <seinfo> <gids> …`
([Settings.java](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/services/core/java/com/android/server/pm/Settings.java))
— and is readable by root only. It is cached until its size or modification time changes.
Isolated processes (their uid differs from the package's) and native daemons resolve to no
package; from M2 on that means no grant and no access. This rule is what the permission
engine will key grants on.

### Write-ahead log (`wal.cpp`)

`state/writes.log` (0600, rotates at 8 MiB), two lines per write — the first one flushed
with [`fdatasync(2)`](https://man7.org/linux/man-pages/man2/fdatasync.2.html) before the
target is touched:

```
W <unix ms> <actor> <pid> <target> <address> <length> <interface>
R <unix ms> <actor> <pid> <address> <applied bytes> <ok or error>
```

`actor` is who is to blame (today `selftest` or `cli`, from M2 on the script id), `target`
the package of the target process or `-`. A daemon that cannot write the log refuses to
start, and a write whose intent could not be flushed is not performed (AGENTS.md §2.3,
fail closed).

### SELinux

The module ships no policy (AGENTS.md §2.4). The daemon logs its own context at startup,
`status --json` reports it, and an access denied with `EPERM`/`EACCES` names both sides:
`… failed: Permission denied [access check denied: this process is u:r:su:s0, the target is
u:r:untrusted_app:s0:c…]`. KernelSU v3.3.2 itself declares its root domain permissive and
adds `allow <domain> ALL ALL ALL`
([kernel/selinux/rules.c](https://github.com/tiann/KernelSU/blob/v3.3.2/kernel/selinux/rules.c)),
so no further policy is expected to be needed — the self-test below is what verifies that
on the device.

### Self-test (`memk-sud selftest`)

`selftest.cpp` forks a helper that maps three pages (`rw`, `r--`, `---`), fills them with
known patterns and raises a counter in the first page about once per millisecond. The
parent then checks, through the core:

| Check | Evidence |
|---|---|
| identity | the helper's pid resolves to name, uid and SELinux context |
| maps | the three mappings are listed as `rw-p`, `r--p`, `---p` |
| reads | both interfaces return the initial pattern |
| writes | `process_vm_writev` and `/proc/<pid>/mem` each write a pattern; each is read back through the *other* interface, and the helper confirms both from its own memory |
| never stopped | the counter keeps rising across all operations, `TracerPid` stays 0, the state is never `t` or `T` |
| refusals | reading the `---` page, writing the `r--` page (through both interfaces) and reading across the end of a mapping all fail with their reason; the read-only page is unchanged |
| write-ahead log | holds intent and outcome lines for the two writes |
| dead process | after the helper is killed, reading and writing its pid fail |

Exit status 0 only when every check passes; `--json` prints the report.

## Supervisor loop

`SIGTERM` and `SIGINT` are blocked in every process of the daemon tree and consumed by
[`sigtimedwait(2)`](https://man7.org/linux/man-pages/man2/sigtimedwait.2.html) in the loop,
so no signal handler ever runs and nothing can be interrupted mid-operation. Each wake-up
(every 2 s, or immediately on a termination signal) checks the module flags. The loop opens
the write-ahead log first and refuses to run without it. M2 adds script scheduling and M5
front-end supervision to the same loop.

## Logging

`logs/daemon.log` gets one line per event, `<ISO-8601 UTC> <D|I|W|E> <message>`. Timestamps
are UTC on purpose: a daemon started by init has no time zone. Lines are mirrored to stderr
in `run` mode and whenever no log file is open.

## KernelSU WebUI bridge (verified; transport from M3 on)

The WebUI runs in the KernelSU manager's WebView, which injects a `ksu` object
([WebViewHelper.kt](https://github.com/tiann/KernelSU/blob/v3.3.2/manager/app/src/main/java/me/weishu/kernelsu/ui/webui/WebViewHelper.kt),
`addJavascriptInterface(…, "ksu")`). Methods, from
[WebViewInterface.kt](https://github.com/tiann/KernelSU/blob/v3.3.2/manager/app/src/main/java/me/weishu/kernelsu/ui/webui/WebViewInterface.kt)
at v3.3.2 (the manager version on the reference device):

| Call | Behaviour |
|---|---|
| `ksu.exec(cmd, optionsJson, callbackName)` | runs `cmd` in a **root** shell; `options` may set `cwd` and `env`; calls `window[callbackName](code, stdout, stderr)` with output lines joined by `\n` |
| `ksu.exec(cmd)` | synchronous variant returning stdout |
| `ksu.spawn(command, argsJson, optionsJson, callbackName)` | streams a root process: `callback.stdout.on('data', …)`, `.stderr`, `emit('exit', code)`, `emit('error', err)` |
| `ksu.toast(msg)` | Android toast |
| `ksu.fullScreen(bool)`, `ksu.enableEdgeToEdge(bool)` | window mode |
| `ksu.moduleInfo()` | JSON of this module, includes `moduleDir` |
| `ksu.exit()` | closes the WebUI |
| `ksu.io()`, `ksu.pm()` | file and package-manager helpers |

The official wrapper is the npm package [`kernelsu`](https://www.npmjs.com/package/kernelsu)
(3.3.0); it only forwards to `window.ksu`, so the WebUI can call `window.ksu` directly and
stay free of a bundler (`AGENTS.md` §5.3). The visible console polls for new lines using
its run ID and cursor. Each request uses the callback form of `exec`.

## Android companion app (M4 design)

The maintainer approved a separate Android app for the overlay. Android requires
[`SYSTEM_ALERT_WINDOW`](https://developer.android.com/reference/android/view/WindowManager.LayoutParams#TYPE_APPLICATION_OVERLAY)
for an application overlay. The [KernelSU Manager 3.3.2 manifest](https://github.com/tiann/KernelSU/blob/v3.3.2/manager/app/src/main/AndroidManifest.xml)
omits that permission. The public [DEX class loader](https://developer.android.com/reference/dalvik/system/InMemoryDexClassLoader)
loads classes in the calling process. The design rules out injection into System UI or other apps.

### Installation and permissions

The module contains a signed one-dex APK, package `com.memoryksu.companion`, minimum API 31,
target API 36. **Home → Install / update companion** streams exactly that APK to
`pm install -r --user 0 -S <bytes>` with no path (stdin). No boot/installer/service hook
installs it. The path is omitted rather than passing `-`, which the reference OEM parser
rejects as an unknown option.
Streaming avoids granting system_server access to the root-only module directory and
creates no shell temporary APK. Package Manager owns package code/data lifecycle within
the approved exception; no raw writes to `/data/app` or app-private paths occur.

**Open companion** launches its setup activity. The user grants Android overlay special
access through Settings, notification permission through Android's runtime dialog, and
KernelSU root separately. Grants for Lua scripts remain exclusively in the WebUI.
The build never silently creates a signing key. Retain the maintainer key to update an
installed APK; Android rejects incompatible signatures.

The app uses its application context and public `WindowManager.TYPE_APPLICATION_OVERLAY`.
A user-started `specialUse` foreground service owns the draggable floating button/menu.
The menu invokes bounded, individually shell-quoted `memk-sud script` commands through
user-approved `su`; it cannot perform memory access or grant Lua permissions.
Script metadata, console cursors and output stay in RAM, not Android private storage.

### UI event transport

`ScriptContext` submits checked Lua UI messages to the scheduler's RAM-only queue after
the normal permission-engine check; the queue lock serializes submission and grant
revocation, and live grants are checked again under that lock.

| Root CLI request | Data / effect |
|---|---|
| `script overlay-open` | `{token}`; replace existing session and discard old output |
| `script overlay-poll token` | `{events:[{script,kind,title,body}]}`; drain in order and renew lease |
| `script overlay-close token` | `null`; clear matching session/output |

One 15-second monotonic lease, at most 64 queued events. Message limits are 256 title bytes,
2,048 body bytes; valid UTF-8, no NUL. No lease, queue overflow or missing grant raises an
explicit Lua error. Success acknowledges enqueue only, not Android display. Revoking the
overlay capability, disabling, resetting, removal and replacement purge affected script events.
Reducing another permission while keeping overlay approved does not purge overlay events.
Poll drains exactly once; a broken transport can lose an accepted event, never replay it.
Any root administrator may replace the session; root remains a trusted principal.

The companion polls every two seconds expanded or four seconds collapsed. It renders
six-second attributed output cards for `toast` and `notify`, including while collapsed.
`notify` additionally posts an Android notification when permission/channel settings allow;
otherwise its card explicitly reports blocked notification delivery. Notification permission
is optional for the foreground service. The companion holds at most 64 display events and
eight rotating notifications (60-second expiry). A later grant change cannot retract events
already drained into the companion; overlay revocation purges daemon-queued events.
Daemon unavailability, root
denial/revocation or lost Android overlay access stops the service and removes both windows.
Stop closes the session best effort; a killed app leaves only the bounded expiring lease.
Module disable stops the daemon; the app notices on its next bounded poll. Uninstall
force-stops/removes only this primary-user package through Package Manager, without `-k`.
A new session never restarts Lua VMs or replays previously drained UI output.

### Lifecycle recovery (M5)

The app persists one boolean only: `overlay_lifecycle.enabled` in its normal primary-user
private `SharedPreferences`. This is the package lifecycle-data exception in `AGENTS.md`
§1.4, not a second script/grant/history store. First installation or upgrade from M4 defaults
to disabled until the user presses Start.

- Explicit **Start floating button** saves enabled intent before starting the service.
- Activity, menu and notification **Stop** controls save disabled intent, even if the
  service is absent. Permission/root/daemon failures disable recovery and hide the window.
- Ordinary Android destruction does not erase enabled intent. An enabled started service
  uses `START_STICKY`; Android may recreate it with a null intent. This is not a guarantee
  after `system_server` itself dies.
- A non-exported receiver handles only protected `BOOT_COMPLETED` and
  `MY_PACKAGE_REPLACED` broadcasts. It requests recovery only for prior enabled intent
  and current overlay access; it does not run before credential unlock, grant permissions,
  launch an activity, start the daemon or run scripts.
- A recovery service must authenticate through approved KernelSU `su` and obtain a fresh
  daemon lease before attaching its actual overlay window.
- Expected Android background-start restrictions produce recovery guidance rather than
  retries. The setup activity never directly starts controls without Start. Force-stop
  remains Android's boundary; the app does not fight it. Android's [stopped-package contract](https://developer.android.com/about/versions/15/behavior-changes-all#enhanced-stop-states)
  requires user interaction before the package leaves that state. Android 15+ sends
  `BOOT_COMPLETED` on that interaction too, so reopening may resume saved enabled intent.
  Use the companion's own Stop to durably disable recovery, including after reopening.

Lifecycle writes check `SharedPreferences.Editor.commit()`. A failed Stop write disables
this process and attempts deletion of only that preference file. If storage refuses both
operations, durable disabled intent cannot be guaranteed across process death: the UI
reports the failure and asks the user to force-stop the companion in Android Settings
until storage works. No whole-app data reset or additional persistent sentinel is used.

The daemon already runs detached with parent PID 1; it has no zygote/app dependency.
A root lease expires after frontend loss without injecting or loading dex anywhere.
Its surviving PID/start-time, unchanged kernel boot ID, changed framework identities and
unchanged bundle/grant digests are the evidence required by `tools/test_m5.py`.
A full device boot or a replaced daemon cannot pass as zygote-only survival.

Android/OEM boot delivery, autostart and foreground-service policies can suppress recovery.
If the button is absent after Android returns and the primary user unlocks, check overlay
special access, KernelSU approval and module status, then open the companion and press
Start. Record this as **manual recovery**, never automatic re-attachment. The observer
does not initiate any framework/device restart.

### Android companion API register

| Public API | Primary contract |
|---|---|
| Activity lifecycle, `startActivity`, runtime notification permission | [Activity](https://developer.android.com/reference/android/app/Activity), [notification permission](https://developer.android.com/develop/ui/views/notifications/notification-permission) |
| `Settings.canDrawOverlays`, `ACTION_MANAGE_OVERLAY_PERMISSION` | [Settings](https://developer.android.com/reference/android/provider/Settings) |
| `WindowManager` add/update/removeView, window metrics, overlay layout flags | [WindowManager](https://developer.android.com/reference/android/view/WindowManager), [LayoutParams](https://developer.android.com/reference/android/view/WindowManager.LayoutParams) |
| Service lifecycle, `startForegroundService`, `startForeground`, `stopForeground`, `stopSelf` | [Service](https://developer.android.com/reference/android/app/Service), [specialUse foreground service](https://developer.android.com/develop/background-work/services/fgs/service-types#special-use) |
| Notification, channel, manager, immutable PendingIntent | [Notification](https://developer.android.com/reference/android/app/Notification), [NotificationChannel](https://developer.android.com/reference/android/app/NotificationChannel), [NotificationManager](https://developer.android.com/reference/android/app/NotificationManager), [PendingIntent](https://developer.android.com/reference/android/app/PendingIntent) |
| Views/layouts, touch/drag gestures, insets, shape drawing | [View](https://developer.android.com/reference/android/view/View), [MotionEvent](https://developer.android.com/reference/android/view/MotionEvent), [widgets](https://developer.android.com/reference/android/widget/package-summary), [GradientDrawable](https://developer.android.com/reference/android/graphics/drawable/GradientDrawable), [edge-to-edge](https://developer.android.com/develop/ui/views/layout/edge-to-edge) |
| Script state switch tint | [Switch.setThumbTintList](https://developer.android.com/reference/android/widget/Switch#setThumbTintList(android.content.res.ColorStateList)), [Switch.setTrackTintList](https://developer.android.com/reference/android/widget/Switch#setTrackTintList(android.content.res.ColorStateList)) |
| Script selector and adapter | [Spinner](https://developer.android.com/reference/android/widget/Spinner), [ArrayAdapter](https://developer.android.com/reference/android/widget/ArrayAdapter), [AdapterView.OnItemSelectedListener](https://developer.android.com/reference/android/widget/AdapterView.OnItemSelectedListener) |
| Independent console/review scrolling, layout anchoring and selectable text | [ScrollView](https://developer.android.com/reference/android/widget/ScrollView), [setSmoothScrollingEnabled](https://developer.android.com/reference/android/widget/ScrollView#setSmoothScrollingEnabled(boolean)), [TextView](https://developer.android.com/reference/android/widget/TextView#setTextIsSelectable(boolean)) |
| Accessible resize actions and dispatch | [AccessibilityAction](https://developer.android.com/reference/android/view/accessibility/AccessibilityNodeInfo.AccessibilityAction), [View.AccessibilityDelegate](https://developer.android.com/reference/android/view/View.AccessibilityDelegate) |
| Handler/Looper and configuration changes | [Handler](https://developer.android.com/reference/android/os/Handler), [Looper](https://developer.android.com/reference/android/os/Looper), [Configuration](https://developer.android.com/reference/android/content/res/Configuration) |
| Application-derived window context, primary display, monotonic heartbeat | [Context.createWindowContext](https://developer.android.com/reference/android/content/Context#createWindowContext(android.view.Display,int,android.os.Bundle)), [DisplayManager](https://developer.android.com/reference/android/hardware/display/DisplayManager), [SystemClock](https://developer.android.com/reference/android/os/SystemClock) |
| ProcessBuilder, Process timeouts/destruction, bounded input reading | [ProcessBuilder](https://developer.android.com/reference/java/lang/ProcessBuilder), [Process](https://developer.android.com/reference/java/lang/Process), [InputStream](https://developer.android.com/reference/java/io/InputStream), [concurrency](https://developer.android.com/reference/java/util/concurrent/package-summary) |
| JSON response decoding | [JSONObject](https://developer.android.com/reference/org/json/JSONObject), [JSONArray](https://developer.android.com/reference/org/json/JSONArray) |
| Lifecycle enabled intent, durable write result, scoped preference deletion | [SharedPreferences](https://developer.android.com/reference/android/content/SharedPreferences), [Editor.commit](https://developer.android.com/reference/android/content/SharedPreferences.Editor#commit()), [Context.deleteSharedPreferences](https://developer.android.com/reference/android/content/Context#deleteSharedPreferences(java.lang.String)) |
| Android-managed started-service recreation | [Service.START_STICKY](https://developer.android.com/reference/android/app/Service#START_STICKY), [background-start restrictions](https://developer.android.com/develop/background-work/services/fgs/restrictions-bg-start) |
| Protected boot/package replacement recovery | [BroadcastReceiver](https://developer.android.com/reference/android/content/BroadcastReceiver), [Intent broadcast actions](https://developer.android.com/reference/android/content/Intent), [Android 15 boot restrictions](https://developer.android.com/about/versions/15/behavior-changes-15#fgs-boot-completed) |
| Primary-user lifecycle persistence guard | [UserManager.isSystemUser](https://developer.android.com/reference/android/os/UserManager#isSystemUser()) |
| Package Manager install from stdin, `path`, uninstall `--user 0`; activity launch/force-stop | [ADB shell tools](https://developer.android.com/tools/adb#pm), [AOSP Android 16 package shell implementation](https://github.com/aosp-mirror/platform_frameworks_base/blob/android16-release/services/core/java/com/android/server/pm/PackageManagerShellCommand.java) |
| KernelSU per-app `su` approval | [app profiles](https://kernelsu.org/guide/app-profile.html) |
| SDK APK compile/dex/align/sign | [aapt2](https://developer.android.com/tools/aapt2), [d8](https://developer.android.com/tools/d8), [zipalign](https://developer.android.com/tools/zipalign), [apksigner](https://developer.android.com/tools/apksigner) |

## API and syscall register (`AGENTS.md` §5.5)

Every syscall and public API the daemon uses, with its documentation.

### KernelSU module and WebUI contract

| Used | Reference |
|---|---|
| `module.prop` fields, `id` format, LF requirement | <https://kernelsu.org/guide/module.html> |
| `customize.sh`: `ui_print`, `abort`, `set_perm`, `KSU`, `ARCH`, `API`, `MODPATH`, `KSU_HAS_HOT_INSTALL` | <https://kernelsu.org/guide/module.html#customization>, [installer.sh v3.3.2](https://github.com/tiann/KernelSU/blob/v3.3.2/userspace/ksud/src/installer.sh) |
| Hot install: `MODULE_HOT_INSTALL_REQUEST`, `MODULE_HOT_RUN_SCRIPT` | <https://kernelsu.org/guide/module.html#hot-install> |
| Boot stages `post-fs-data.sh` (blocking), `service.sh` (non-blocking), `action.sh`, `uninstall.sh` | <https://kernelsu.org/guide/module.html#boot-scripts> |
| `webroot/index.html`, `window.ksu` bridge | <https://kernelsu.org/guide/module-webui.html>, [`kernelsu` on npm](https://www.npmjs.com/package/kernelsu) |

### C / POSIX calls in the daemon

Android availability is documented in the
[bionic status](https://android.googlesource.com/platform/bionic/+/master/docs/status.md):
`sigtimedwait` since API 23, everything else below is older.

| Call | Used for | Reference |
|---|---|---|
| `mkdir`, `chmod` | sandbox directories, 0700 | [mkdir(2)](https://man7.org/linux/man-pages/man2/mkdir.2.html), [chmod(2)](https://man7.org/linux/man-pages/man2/chmod.2.html) |
| `open`, `close`, `read`, `write`, `pread`, `ftruncate`, `unlink` | pid file, log file, `/dev/null` | [open(2)](https://man7.org/linux/man-pages/man2/open.2.html), [close(2)](https://man7.org/linux/man-pages/man2/close.2.html), [read(2)](https://man7.org/linux/man-pages/man2/read.2.html), [write(2)](https://man7.org/linux/man-pages/man2/write.2.html), [pread(2)](https://man7.org/linux/man-pages/man2/pread.2.html), [ftruncate(2)](https://man7.org/linux/man-pages/man2/ftruncate.2.html), [unlink(2)](https://man7.org/linux/man-pages/man2/unlink.2.html) |
| `flock` | single-instance lock | [flock(2)](https://man7.org/linux/man-pages/man2/flock.2.html) |
| `stat`, `fstat` | module flags, log size | [stat(2)](https://man7.org/linux/man-pages/man2/stat.2.html) |
| `fork`, `setsid`, `waitpid`, `_exit` | detached start | [fork(2)](https://man7.org/linux/man-pages/man2/fork.2.html), [setsid(2)](https://man7.org/linux/man-pages/man2/setsid.2.html), [wait(2)](https://man7.org/linux/man-pages/man2/wait.2.html), [_exit(2)](https://man7.org/linux/man-pages/man2/_exit.2.html) |
| `pipe`, `poll`, `dup2` | startup report, stream redirection | [pipe(2)](https://man7.org/linux/man-pages/man2/pipe.2.html), [poll(2)](https://man7.org/linux/man-pages/man2/poll.2.html), [dup2(2)](https://man7.org/linux/man-pages/man2/dup2.2.html) |
| `chdir`, `umask`, `getpid`, `rename` | daemon hygiene, log rotation | [chdir(2)](https://man7.org/linux/man-pages/man2/chdir.2.html), [umask(2)](https://man7.org/linux/man-pages/man2/umask.2.html), [getpid(2)](https://man7.org/linux/man-pages/man2/getpid.2.html), [rename(2)](https://man7.org/linux/man-pages/man2/rename.2.html) |
| `sigemptyset`, `sigaddset`, `sigprocmask`, `sigtimedwait`, `signal`, `kill` | termination handling, `stop` | [sigsetops(3)](https://man7.org/linux/man-pages/man3/sigsetops.3.html), [sigprocmask(2)](https://man7.org/linux/man-pages/man2/sigprocmask.2.html), [sigtimedwait(2)](https://man7.org/linux/man-pages/man2/sigtimedwait.2.html), [signal(2)](https://man7.org/linux/man-pages/man2/signal.2.html), [kill(2)](https://man7.org/linux/man-pages/man2/kill.2.html) |
| `clock_gettime`, `gmtime_r` | log timestamps | [clock_gettime(2)](https://man7.org/linux/man-pages/man2/clock_gettime.2.html), [gmtime(3)](https://man7.org/linux/man-pages/man3/gmtime.3.html) |
| `fdopen`, `fwrite`, `fclose`, `fflush` | log file | [fdopen(3)](https://man7.org/linux/man-pages/man3/fdopen.3.html), [fwrite(3)](https://man7.org/linux/man-pages/man3/fwrite.3.html), [fclose(3)](https://man7.org/linux/man-pages/man3/fclose.3.html), [fflush(3)](https://man7.org/linux/man-pages/man3/fflush.3.html) |
| `printf`, `dprintf`, `snprintf`, `vsnprintf`, `va_start` | CLI output, formatting | [printf(3)](https://man7.org/linux/man-pages/man3/printf.3.html), [dprintf(3)](https://man7.org/linux/man-pages/man3/dprintf.3.html), [snprintf(3)](https://man7.org/linux/man-pages/man3/snprintf.3.html), [va_start(3)](https://man7.org/linux/man-pages/man3/va_start.3.html) |
| `strtol`, `strerror` | pid file parsing, error text | [strtol(3)](https://man7.org/linux/man-pages/man3/strtol.3.html), [strerror(3)](https://man7.org/linux/man-pages/man3/strerror.3.html); bionic's `strerror` is thread-safe ([source](https://android.googlesource.com/platform/bionic/+/master/libc/bionic/strerror.cpp)) |

| `process_vm_readv`, `process_vm_writev` | reading and writing another process without stopping it | [process_vm_readv(2)](https://man7.org/linux/man-pages/man2/process_vm_readv.2.html), [process_vm_writev(2)](https://man7.org/linux/man-pages/man2/process_vm_writev.2.html); kernel side [mm/process_vm_access.c](https://github.com/torvalds/linux/blob/master/mm/process_vm_access.c) |
| `pread`, `pwrite` | `/proc/<pid>/mem` | [pread(2)](https://man7.org/linux/man-pages/man2/pread.2.html), [pwrite(2)](https://man7.org/linux/man-pages/man2/pwrite.2.html) |
| `fdatasync` | flushing a write-ahead record before the write | [fdatasync(2)](https://man7.org/linux/man-pages/man2/fdatasync.2.html) |
| `opendir`, `readdir`, `closedir` | listing `/proc` | [opendir(3)](https://man7.org/linux/man-pages/man3/opendir.3.html), [readdir(3)](https://man7.org/linux/man-pages/man3/readdir.3.html), [closedir(3)](https://man7.org/linux/man-pages/man3/closedir.3.html) |
| `mmap`, `mprotect`, `sysconf` | the helper's mappings in the self-test | [mmap(2)](https://man7.org/linux/man-pages/man2/mmap.2.html), [mprotect(2)](https://man7.org/linux/man-pages/man2/mprotect.2.html), [sysconf(3)](https://man7.org/linux/man-pages/man3/sysconf.3.html) |
| `/proc/<pid>/maps`, `/status`, `/cmdline`, `/attr/current` (read only) | regions, uid and tracer state, process name, SELinux contexts | printed by [fs/proc/task_mmu.c](https://github.com/torvalds/linux/blob/master/fs/proc/task_mmu.c), [fs/proc/array.c](https://github.com/torvalds/linux/blob/master/fs/proc/array.c), [fs/proc/base.c](https://github.com/torvalds/linux/blob/master/fs/proc/base.c) |
| `/data/system/packages.list` (read only) | package → uid | [Settings.java](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/services/core/java/com/android/server/pm/Settings.java) |

Deliberately absent: [`ptrace(2)`](https://man7.org/linux/man-pages/man2/ptrace.2.html)
(`AGENTS.md` §2.2). `tools/module_zip.py` fails the build when the daemon binary or a
native source references it.

### Build tooling

| Used | Reference |
|---|---|
| `ndk-build` (`NDK_OUT`, `NDK_LIBS_OUT`) | <https://developer.android.com/ndk/guides/ndk-build> |
| `Android.mk`: `LOCAL_MODULE`, `LOCAL_SRC_FILES`, `LOCAL_C_INCLUDES`, `LOCAL_CPPFLAGS`, `BUILD_EXECUTABLE` | <https://developer.android.com/ndk/guides/android_mk> |
| `Application.mk`: `APP_ABI`, `APP_PLATFORM`, `APP_STL`, `APP_OPTIM`, `APP_CPPFLAGS` | <https://developer.android.com/ndk/guides/application_mk> |
