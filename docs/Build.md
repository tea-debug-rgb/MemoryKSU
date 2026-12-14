# Building MemoryKSU

`build.sh` is the single entry point: it cross-compiles the daemon, packs
`dist/memoryksu-<version>.zip` and runs `verify.sh`. Sources only — nothing built is
committed.

## Prerequisites

| Tool | Version | Used for | Source |
|---|---|---|---|
| Android NDK | r30 LTS (`30.0.16248370`) or newer, with Clang | compiling `memk-sud` for arm64 | <https://developer.android.com/ndk/downloads> |
| Python | 3.8 or newer | packing and verifying the zip | — |
| Bash | any; on Windows use Git Bash | `build.sh`, `verify.sh` | — |
| Android platform-tools | current | device tests only (`adb`) | <https://developer.android.com/tools/releases/platform-tools> |

The NDK and the repository path must not contain spaces (an `ndk-build` limitation).
Download and use of the NDK are governed by the Android SDK licence.

## Locating the NDK

`build.sh` takes the first match:

1. `$ANDROID_NDK_HOME`, then `$ANDROID_NDK_ROOT`, then `$ANDROID_NDK_LATEST_HOME`;
2. the newest directory under `<SDK>/ndk` for `<SDK>` = `$ANDROID_HOME`, `$ANDROID_SDK_ROOT`,
   `~/Android/Sdk` (Windows: `%LOCALAPPDATA%\Android\Sdk`), `~/Library/Android/sdk`.

Set `ANDROID_NDK_HOME` in CI to pin a version.

## Build

```sh
./build.sh               # daemon → zip → verify.sh
./build.sh --no-verify   # skip the post-build checks
./verify.sh              # run the checks alone on the existing zip
```

Steps of `build.sh`:

1. read `version` from `module.prop` and derive the build id (`git describe --always
   --dirty`, or `unknown`), written to `build/generated/memk_build_id.h`;
2. `ndk-build` with `jni/Android.mk` and `jni/Application.mk` (arm64-v8a, API 31,
   `c++_static`, release) into `build/libs/arm64-v8a/memk-sud`;
3. stage the module into `build/stage/` and pack it deterministically with
   `tools/module_zip.py` (sorted entries, fixed timestamps, LF-only text);
4. run `verify.sh`.

Output: `dist/memoryksu-<version>.zip`. `build/` and `dist/` are regenerated on every run.

## What `verify.sh` checks

Implemented in `tools/module_zip.py`; one `FAIL` line per violation, exit status 1.

| Check | Rule |
|---|---|
| Zip content | required module files plus `webroot/` and `samples/` only. Reject `frontend/`, APK filenames regardless of case, unsafe names, duplicate entries and CRC failures. |
| `module.prop` | all required keys non-empty, `id=memoryksu`, integer `versionCode`, `key=value` lines only |
| Version consistency | `module.prop` `version` equals `MEMK_VERSION` in `jni/daemon/version.h` |
| Text files | UTF-8, LF only, trailing newline, scripts start with `#!/system/bin/sh` |
| Daemon binary | 64-bit little-endian arm64 ELF, Android linker, no `libc++_shared.so`, no `ptrace` string |
| Safety scan of scripts and native sources | no `reboot`, `fastboot`, `dd`, `flash_image`, `/dev/block`, `mount`/`umount`, `chcon`, `setenforce`, `magiskpolicy`, `ptrace`; no bare `stop`/`start` line; every absolute path inside the `AGENTS.md` §1.4 allowlist (`/data/adb/memoryksu`, `/data/adb/modules`, `/data/local/tmp/memoryksu`) or on the short read-only list |
| Repository tree | every top-level entry and every child of `jni/`, `docs/`, `tools/` appears in `REPO_LAYOUT.md` (`AGENTS.md` §6.1) |

A new path or a new file therefore requires a deliberate edit to the verifier or to
`REPO_LAYOUT.md` before the build passes.

`build.sh` then runs `tools/test_module_zip.py`: it packs a synthetic module broken in one
way per case (stray file, `reboot` in code, path outside the allowlist, non-arm64 daemon,
`ptrace` reference, …) and requires the rejection for each, and it requires modules that
only *mention* these things in comments to pass. Run it alone with
`python tools/test_module_zip.py`.

## Reproducibility

Same source tree, same NDK, same repository path → byte-identical zip: the build id is
derived from git state only, the packer fixes timestamps and order, and no host locale or
time leaks in. Building from an uncommitted tree yields `unknown`/`-dirty` ids, so cut
releases from a clean commit.

## Installing on a device

- **KernelSU manager**: Modules → install from zip.
- **Command line**: `ksud module install <zip>` (present in v3.3.2,
  [cli.rs](https://github.com/tiann/KernelSU/blob/v3.3.2/userspace/ksud/src/cli.rs)).

On KernelSU versions with hot install (v3.3.2 does) the daemon starts during the install
and no reboot is needed; the installer prints "no reboot required". `customize.sh` refuses
non-KernelSU environments, non-arm64 devices and Android below 12.

## Testing

### Host

`./build.sh` cross-compiles the daemon and runs `verify.sh` plus the verifier self-test. No
host runs the daemon itself: it is an arm64 Android executable.

### M3 WebUI

Node.js 22+ is required for ES-module syntax and focused bridge regression checks; there
is no npm install or frontend build dependency. `build.sh` packages the actual `webroot/`
files and runs `node --test tools/test_webui.mjs` as well as native/module verification.

After hot-installing, open KernelSU Manager → Modules → MemoryKSU → WebUI. Home displays
the actual daemon and reported boot-state property; Scripts manages installs and approvals;
Console follows one script's live output; History is persistent daemon activity and WAL.

```sh
python tools/test_m3.py --adb <adb> --serial <serial>
```

For browser-driven development against the **real device daemon**, the host-only helper
serves `webroot/` and an authenticated loopback ADB transport:

```sh
node tools/webui_test_server.mjs <adb> <serial> 8765
```

It is never packaged, is not a production bridge fallback, and does not replace checking
the page inside KernelSU's actual WebView. Testing uses normal page controls; no manager
preferences or SELinux settings need to change. Android activity/screenshot tools are
documented in the [ADB guide](https://developer.android.com/tools/adb). The host adapter
uses [Node execFile + child stdin](https://nodejs.org/api/child_process.html#child_processexecfilefile-args-options-callback)
to stream quoted commands through `adb shell -T su -c sh`, avoiding Windows' command-line
length limit for 16 KiB hex upload chunks. Device tests refuse to overwrite existing test IDs.

### M2 device regression checks

Build and hot-install the module first. Then run the focused integration checks:

```sh
python tools/test_m2.py --adb <platform-tools/adb> --serial <adb-serial> --ndk <ndk-directory>
```

The helper is compiled from `tools/m2_fixture.cpp`, launched as non-root Shell, and holds
known bytes. Lua writes target only that helper. Checks cover ungranted/approved/revoked
capabilities, binary scans across chunk boundaries, explicit truncation, sandbox traversal
and symlink refusals, cancellation under pcall, heap exhaustion, restart persistence,
non-root IPC refusal and corrupt-store startup rejection. Test-owned scripts are removed.
The corruption test stops the daemon, saves/restores its grants byte-for-byte and restarts
it; it never touches another module or any partition. Runtime test artifacts stay under
`/data/local/tmp/memoryksu/`.

Lua source checksums are verified in addition to the native safety scan. The known pristine
upstream sources are checksum-checked rather than treated as project code: unused OS/file/
package standard libraries are not compiled or exposed. Samples and Lua license ship in
every module zip.

### Device (milestone M1)

The commands below verify M1 on an arm64 device. They need a root shell:
`adb shell su -c '…'` triggers
KernelSU's superuser prompt once (grant it to "Shell").

```sh
adb push dist/memoryksu-<version>.zip /data/local/tmp/memoryksu/
adb shell su -c 'ksud module install /data/local/tmp/memoryksu/memoryksu-<version>.zip'
adb shell su -c '/data/adb/modules/memoryksu/bin/memk-sud status --json'   # daemon, context
adb shell su -c '/data/adb/modules/memoryksu/bin/memk-sud selftest'       # the M1 test
adb shell su -c '/data/adb/modules/memoryksu/bin/memk-sud ps --package com.android.systemui'
adb shell su -c '/data/adb/modules/memoryksu/bin/memk-sud maps <pid> | head -c 2000'   # a real app
adb shell su -c '/data/adb/modules/memoryksu/bin/memk-sud read <pid> <addr> 64 --via mem'
adb shell su -c 'cat /data/adb/memoryksu/logs/daemon.log /data/adb/memoryksu/state/writes.log'
```

`selftest` covers the M1 criteria — the read/write round trip on a helper process through
both `process_vm_readv` and `/proc/<pid>/mem`, and the proof that the helper is never
traced or stopped (see `docs/Architecture.md`). `ps`, `maps` and `read` against a real app
add the case the helper cannot cover: a target in another SELinux domain.
`/data/local/tmp/memoryksu/` is the build/test location of the `AGENTS.md` §1.4 allowlist.
