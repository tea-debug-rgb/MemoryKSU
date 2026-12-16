# Building MemoryKSU

`build.sh` is the single entry point: it cross-compiles the daemon, builds/signs the companion, packs
`dist/memoryksu-<version>.zip` and runs `verify.sh`. Sources only — nothing built is
committed.

## Prerequisites

| Tool | Version | Used for | Source |
|---|---|---|---|
| Android NDK | r30 LTS (`30.0.16248370`) or newer, with Clang | compiling `memk-sud` for arm64 | <https://developer.android.com/ndk/downloads> |
| Android SDK | platform 36, Build Tools 36.0.0 | source-built companion APK | <https://developer.android.com/tools> |
| JDK | 17 or newer (`javac` on PATH) | Java companion classes and SDK tools | — |
| Node.js | 22 or newer | WebUI syntax and bridge checks | <https://nodejs.org/> |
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
Configure your retained companion signing key and a private one-line password file outside
the repository. The build never creates a key, prints passwords, or commits signed artifacts:

```sh
export MEMORYKSU_KEYSTORE=/path/to/retained/companion.keystore
export MEMORYKSU_KEYSTORE_PASSWORD_FILE=/path/to/private/companion.password
export MEMORYKSU_KEY_ALIAS=memoryksu   # default
```

Keep the key and password backed up securely: Android requires the same signing identity
for future companion updates. A different key requires explicitly uninstalling the old app
first. Do not solve signature failures by silently uninstalling it. Use `keytool` or your
existing signing process to create the maintainer-controlled key; see
[Android app signing](https://developer.android.com/studio/publish/app-signing).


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
3. compile vector/adaptive icon resources with `aapt2`, link them with the manifest, compile
   Java against the public SDK, dex with `d8`, align/sign with
   `zipalign`/`apksigner`, verify signature and matching package/version; no Gradle/dependencies;
4. stage the daemon, companion APK and module files into `build/stage/` and pack deterministically
   with `tools/module_zip.py` (sorted entries, fixed timestamps, LF-only text);
5. run `verify.sh`, the package-verifier regression checks and focused WebUI bridge tests.

Output: `dist/memoryksu-<version>.zip`. `build/` and `dist/` are regenerated on every run.

## What `verify.sh` checks

Implemented in `tools/module_zip.py`; one `FAIL` line per violation, exit status 1.

| Check | Rule |
|---|---|
| Zip content | required module files including `companion/companion.apk`, plus `webroot/` and `samples/`. Reject APKs elsewhere, unsafe names, duplicates and CRC failures. |
| Companion | compiled manifest, exactly one dex, no native libraries. SDK build separately verifies signing certificate and package identity/version. |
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

Same source tree, same SDK/NDK/JDK, retained signing key and repository path → deterministic
entry metadata and inputs: the build id is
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

### Companion overlay (M4)

1. Install the module ZIP through KernelSU (hot install; no reboot).
2. Open **WebUI → Home → Install / update companion**. This explicit action installs only
   `com.memoryksu.companion` for Android user 0; module installation alone does not install it.
3. **Open companion**, grant overlay special access in Android Settings, then start the
   floating button. Approve this app's root request in KernelSU. Notification permission is
   optional: blocked script notifications are explicitly displayed in the overlay instead.
4. Tap/drag **MK**. The menu shows installed scripts, actual per-target Read/Write grants,
   run/stop toggles and a selectable live console. Approve script grants in the WebUI.
5. Install `04-overlay` from the samples directory, approve `logs` and `overlay`, then run.
   Its console, attributed transient message and notification demonstrate actual delivery.

Stopping the button, losing root/daemon access or revoking Android overlay access removes
the window. No app data stores scripts or history. M5 remembers only overlay lifecycle
intent; permission/daemon failures disable recovery until the user presses Start again.

With the companion stopped, run the focused daemon/UI transport checks:

```sh
python tools/test_m4.py --adb <adb> --serial <serial> --lease-expiry
```

The test owns an administrative overlay session, installs one uniquely named script, checks
missing/undeclared grants, exact ordered payloads, byte bounds, malformed UTF-8/NULs, queue
overflow, revocation/code replacement purges, session displacement/close and real lease expiry,
then removes its script. It does not test Android rendering; verify the actual phone surface
separately. Host WebUI checks cover explicit installation, secondary-user refusal and package
installation errors. Do not use global permission grants, app-op edits or SELinux changes to
bypass the real Android/KernelSU consent screens.

### Lifecycle and zygote resilience (M5)

Update the module and companion, then press **Start floating button** once. M4 did not
persist enabled intent, so upgrading alone must not opt the user into recovery.

Before testing a framework restart, save your work on the phone. The restart must be
initiated personally by the user, outside this project. It replaces Android app/framework
processes, can disconnect wireless ADB, and may affect temporary-root availability.
MemoryKSU, its tests and its documentation never execute restart commands.

Capture a baseline while the daemon and overlay are healthy:

```sh
python tools/test_m5.py prepare --adb <adb> --serial <serial> --checkpoint build/m5-checkpoint.json
```

The user then initiates their chosen zygote-only restart and unlocks Android user 0 when
it returns. Allow Android's boot broadcasts to finish: a visible launcher does not mean
delivery is complete, and overlay recovery can be delayed. Do not open the companion or
press Start before automatic-recovery observation.
Reconnect the same authorized ADB device if necessary, then run (use its current
transport name for `--serial`; the kernel boot ID must still match):

```sh
python tools/test_m5.py verify --adb <adb> --serial <serial> --checkpoint build/m5-checkpoint.json --expect-overlay visible
```

The observer is a point-in-time check, not a recovery trigger. If a snapshot is taken before
boot delivery completes, retain the checkpoint and verify again after the button returns;
do not classify a manual Start as automatic recovery.

The observer never changes app/module/script state. It requires the same kernel boot ID,
a changed zygote and `system_server` identity, the original daemon PID **and start time**,
and unchanged installed bundle/approval/enablement state. A new daemon, a full device boot
or merely killing/reopening the companion cannot pass as zygote survival.

For a deliberately stopped overlay, use `--expect-overlay hidden` and a separate
`--checkpoint build/m5-stopped.json` in **both** phases after pressing Stop.
No stopped intent may restore a window. Sticky
process-death recovery can be checked separately by terminating only the companion process,
never any framework process; it is not a replacement for the real zygote observation.

If Android/OEM policy suppresses recovery, record the missing automatic overlay first.
Check Android overlay access, KernelSU root and module status, then explicitly open the
companion and press Start. The observer's `--recovery manual` classification must be used
for this case; manual recovery is not automatic success. Force-stop is never bypassed.
Do not change global SELinux policy, global lifecycle settings or write cgroups to make
a test pass. Android restriction/storage errors are shown in the companion setup screen.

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
