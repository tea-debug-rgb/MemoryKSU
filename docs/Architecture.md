# Architecture — MemoryKSU

> Status: **M0 (scaffold)**. Everything marked *planned* is intent, not code.
> Binding rules live in `AGENTS.md`, the product specification in `PROJECT.md`.

## Components

| Component | Code | Milestone | State |
|---|---|---|---|
| Installer and boot hooks | `module.prop`, `*.sh` | M0 | written, not yet exercised on a device |
| Daemon process: start/stop/status, single instance, module-flag watch | `jni/daemon`, `jni/log`, `jni/util` | M0 | builds; not yet run on a device |
| Memory core (`process_vm_readv`/`writev`, `/proc/<pid>/mem`, maps) | `jni/mem` | M1 | planned |
| Lua 5.4 host, manifests, permission engine, Lua bindings | `jni/script`, `jni/perms`, `jni/bridge`, `jni/lua54` | M2 | planned |
| IPC server and wire protocol | `jni/ipc` | M2–M4 | planned |
| WebUI | `webroot/` | M3 | planned |
| Overlay dex front-end and its loader | `frontend/`, `jni/inject` | M4 | planned |
| Zygote soft-reboot resilience | `jni/daemon/supervisor.*`, `jni/daemon/state.*` | M5 | planned |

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
uninstall.sh       stops the daemon, removes the sandbox
bin/memk-sud       arm64 PIE executable: the whole native back-end
```

`webroot/` (M3) and `frontend/` (M4) are added when they exist. The module ships no
`system/` directory, so nothing is overlaid onto any partition, nothing is mounted and no
metamodule is required. `tools/module_zip.py` rejects any other file in the zip.

## Sandbox

The daemon writes to exactly one directory tree
(`/data/adb/memoryksu/`, the `AGENTS.md` §1.4 allowlist):

```
run/memk-sud.pid   pid of the running daemon; doubles as the single-instance lock
logs/daemon.log    daemon log; rotated to daemon.log.1 at 1 MiB
```

`scripts/` (installed scripts) and `state/` (grants, write-ahead log, persisted run state)
are added with M2.

## Daemon lifecycle

### Start

| Trigger | Script | Effect |
|---|---|---|
| Boot, late_start service stage | `service.sh` | `memk-sud start --module-dir "$MODDIR"` |
| Install or update with hot install | `customize.sh` → `hotinstall.sh` | `memk-sud stop`, then `start` |
| Manager "Action" button | `action.sh` | `memk-sud status`; `start` when it is not running |
| KernelSU soft reboot (`ksud soft-reboot`) | `service.sh` runs again | daemon already up → no-op (M5 adds front-end re-injection) |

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
| `uninstall.sh` (next boot or soft reboot) | `memk-sud stop`, then `rm -rf /data/adb/memoryksu` |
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

## Command line

```
memk-sud start [--module-dir DIR]   start detached; exit 0 when a daemon runs afterwards
memk-sud run [--module-dir DIR]     foreground, mirrors the log to stderr (debugging)
memk-sud status [--json]            exit 0 running, 3 not running, 1 error
memk-sud stop                       SIGTERM, SIGKILL after 5 s
memk-sud version
```

`status --json` prints one object (`running`, `pid`, `version`, `build`, `sandbox`) and is
the status source of the WebUI (M3). `--module-dir` is the directory KernelSU installed the
module into; passing `$MODDIR` follows the KernelSU rule not to hardcode the module path in
scripts.

## Supervisor loop

`SIGTERM` and `SIGINT` are blocked in every process of the daemon tree and consumed by
[`sigtimedwait(2)`](https://man7.org/linux/man-pages/man2/sigtimedwait.2.html) in the loop,
so no signal handler ever runs and nothing can be interrupted mid-operation. Each wake-up
(every 2 s, or immediately on a termination signal) checks the module flags. M2 adds script
scheduling and M5 front-end supervision to the same loop.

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
stay free of a bundler (`AGENTS.md` §5.3). Two constraints matter for the design: `spawn`
concatenates command and arguments **unquoted** into a shell command line, so every
argument passed to `memk-sud` must be shell-safe; and `exec` returns only when the command
ends, so live console output has to come from a streaming `memk-sud` subcommand through
`spawn`.

## Planned: IPC protocol (M2–M4)

Not designed yet. Open points to settle with the implementer of M2: filesystem socket
inside the sandbox (restricted by directory mode and peer-credential check) versus an
abstract-namespace socket (no file, but no permission bits); message framing; and how the
streaming console reaches both the WebUI (`ksu.spawn`) and the overlay front-end.

## Planned: dex front-end loading and supervision (M4–M5)

`AGENTS.md` §3.2 fixes the approach — a compiled dex loaded into a privileged host process
that uses public `TYPE_APPLICATION_OVERLAY` APIs — and forbids redesigning it without a
written decision record. The concrete loading mechanism (which host process, which public
means of loading) is **not decided**; it needs research against primary sources and the
maintainer's approval before any code is written.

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

Deliberately absent: [`ptrace(2)`](https://man7.org/linux/man-pages/man2/ptrace.2.html)
(`AGENTS.md` §2.2). `tools/module_zip.py` fails the build when the daemon binary or a
native source references it.

### Build tooling

| Used | Reference |
|---|---|
| `ndk-build` (`NDK_OUT`, `NDK_LIBS_OUT`) | <https://developer.android.com/ndk/guides/ndk-build> |
| `Android.mk`: `LOCAL_MODULE`, `LOCAL_SRC_FILES`, `LOCAL_C_INCLUDES`, `LOCAL_CPPFLAGS`, `BUILD_EXECUTABLE` | <https://developer.android.com/ndk/guides/android_mk> |
| `Application.mk`: `APP_ABI`, `APP_PLATFORM`, `APP_STL`, `APP_OPTIM`, `APP_CPPFLAGS` | <https://developer.android.com/ndk/guides/application_mk> |
