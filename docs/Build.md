# Building and installing MemoryKSU

`build.sh` is the single build entry point. It compiles the arm64 daemon, builds and signs
the companion APK from source, packages `dist/memoryksu-<version>.zip`, then runs host checks.
It does not connect to a phone or install anything. Built APKs/ZIPs and signing secrets
must not be committed.

If you already have a trusted module ZIP, skip to [Installing on a device](#installing-on-a-device).
After installation, follow [Permissions](Permissions.md) to author, review and run a script.
Read [Safety](Safety.md) before granting target-memory access.

## Host prerequisites

| Requirement | Actual use |
|---|---|
| Android NDK r30+ (project baseline; pin an installed revision) | `ndk-build`, Clang and Android arm64 toolchain. The build locates an NDK but does not enforce its revision. |
| Android SDK platform **36** and Build Tools **36.0.0** | `platforms/android-36/android.jar`; `aapt2`, `d8`, `zipalign`, `apksigner` under `build-tools/36.0.0`. These paths are fixed by the build. |
| JDK **17+**, with `javac` and Java tools available | Compiles Java 8 bytecode against public Android SDK stubs; runs SDK tools. |
| Node.js **22+** on PATH | WebUI ES-module syntax checks and focused bridge tests. No npm dependencies. |
| Python **3.8+** | ZIP packer/verifier and test scripts. Build probes `python3`, then `python`, then `py`. Use the working Python 3 interpreter for commands below. |
| Bash **4+** and normal GNU-style shell utilities | `mapfile`, `sort -V`, `find`, `sed`, etc. On Windows use Git Bash, not Command Prompt/PowerShell for the shell scripts. macOS's stock Bash 3 is insufficient. |
| Retained signing keystore and private password file | Required even for a local build; see below. No bundled/private maintainer credentials are assumed. |
| Git (recommended) | Checkout and build identity. A tree outside Git builds with ID `unknown`. |

Use a host supported by your installed SDK/NDK. Keep **both the checkout and NDK paths
free of spaces** for `ndk-build`; moving only the shell's working directory does not fix a
space-containing checkout path. Device testing additionally needs current Android
platform-tools, an authorized ADB transport, and explicit Shell root approval in KernelSU.

Install SDK platform 36, Build Tools 36.0.0 and your chosen NDK through the Android SDK
Manager; accept their licenses. Official sources:
[SDK tools](https://developer.android.com/tools),
[SDK package management](https://developer.android.com/tools/sdkmanager),
[NDK downloads](https://developer.android.com/ndk/downloads),
[NDK setup](https://developer.android.com/ndk/guides/ndk-build),
[platform-tools](https://developer.android.com/tools/releases/platform-tools).

### SDK and NDK selection

Prefer explicit host paths (replace these placeholders with your installed directories):

```sh
export ANDROID_HOME=/path/to/Android/Sdk
export ANDROID_NDK_HOME=/path/to/Android/Sdk/ndk/your-installed-revision
```

NDK lookup uses the first valid explicit variable in this order:
`ANDROID_NDK_HOME`, `ANDROID_NDK_ROOT`, `ANDROID_NDK_LATEST_HOME`. Otherwise it selects the
newest version directory **in the first matching SDK's `ndk/` directory**, trying
`ANDROID_HOME`, `ANDROID_SDK_ROOT`, `~/Android/Sdk`, `~/Library/Android/sdk`, then
`$LOCALAPPDATA/Android/Sdk`. Set the explicit NDK path to avoid silent toolchain changes.

SDK lookup is separate: first `ANDROID_HOME`, then `ANDROID_SDK_ROOT`, then the directory
two levels above the selected NDK, and only a candidate containing
`platforms/android-36/android.jar` qualifies. An NDK-only download is not the SDK.
Build Tools 36.0.0 must be in the chosen SDK, not merely on PATH.

### Retained companion signing identity

Obtain or provision a signing key through your own controlled signing process; this guide
and the build do **not** create one. You do not need the project's private release key to
build your own distribution. You do need the same retained identity for every future
update to an already installed companion from that distribution.

Keep the keystore and a private one-line keystore-password file **outside the repository**,
with access limited to the signing operator. Do not paste passwords into shell commands,
source, issue reports or CI logs. Configure only paths and the key alias:

```sh
export MEMORYKSU_KEYSTORE=/path/to/private/retained-companion.keystore
export MEMORYKSU_KEYSTORE_PASSWORD_FILE=/path/to/private/companion.password
export MEMORYKSU_KEY_ALIAS=memoryksu
```

`MEMORYKSU_KEY_ALIAS` defaults to `memoryksu`; set the actual alias if yours differs.
The script passes the password file to `apksigner --ks-pass file:...`; it has no separate
key-password-file option. For unattended builds use a retained entry whose key password
can be unlocked with the keystore password. A separately password-protected key may need
an interactive SDK prompt; do not assume hidden CI credentials will supply it.

Back up the identity and password securely and retain the public certificate fingerprint
from `apksigner` output for release records. A self-built APK signed with your key cannot
update an app signed with someone else's key. MemoryKSU never silently uninstalls an app
to bypass that failure. To switch distributions, explicitly uninstall the old companion
in Android Settings (losing its Android permissions/private lifecycle intent), then
install/reapprove the intended companion. Module scripts/grants live separately.
See [Android app signing](https://developer.android.com/studio/publish/app-signing) and
[`apksigner`](https://developer.android.com/tools/apksigner).

## Build

From the repository root in Bash, after configuring the prerequisites:

```sh
./build.sh
```

The build:

1. Reads `version`/`versionCode` from `module.prop`. Build ID is
   `git describe --always --dirty` or `unknown`, generated in `build/generated/`.
2. Recreates `build/` and compiles `memk-sud` with `jni/Android.mk` and
   `jni/Application.mk`: arm64-v8a, minimum Android API 31, C++20, release,
   statically linked `libc++` (not a fully static executable).
3. Builds the companion with public SDK tools: resource compilation/linking, `javac`,
   one `classes.dex` via `d8`, `zipalign`, and retained-key signing requesting APK signature
   schemes v2/v3. It verifies the signature for the supported API range and checks package
   `com.memoryksu.companion` and matching version/code with `aapt2`. No Gradle is used.
4. Recreates `dist/`, stages module files/binary/APK/WebUI/samples/licenses/docs in
   `build/stage/`, then packs sorted entries with fixed timestamps and LF-normalized text.
5. Runs `verify.sh`, `tools/test_module_zip.py` and `node --test tools/test_webui.mjs`.

Output is `dist/memoryksu-<version>.zip`. Intermediate APK:
`build/companion/companion.apk`. **Both `build/` and `dist/` are deleted/recreated by a
build**, including any M5 checkpoints stored under `build/`; preserve needed observations
before building again.

For an existing ZIP, the package/source checks can be run separately:

```sh
./verify.sh
./verify.sh /path/to/memoryksu-version.zip
```

`./build.sh --no-verify` skips only the final verifier/regression-test group. It still
builds/signs the APK and runs WebUI syntax checks and SDK signature/identity checks.
Do not treat a skipped gate as a verified release.

### Reproducibility limits

The packer fixes ZIP order/timestamps and the APK assembly fixes entry metadata. Pin the
source revision, SDK/NDK/JDK, signing identity, Python/Node tools and build environment for
comparable output. Dirty Git state changes the build ID; a clean release commit is preferable.
Fixed packaging metadata is **not** a promise of byte-identical complete signed artifacts
across toolchains, signing algorithms, host paths or environments.

### Publishing a release

Commit the intended sources before building the release ZIP. The WebUI displays the build
ID embedded in the daemon at build time: committing after a build does not remove its
`-dirty` suffix. Keep that suffix on development builds; do not strip it or edit the
installed binary to disguise uncommitted sources. Build from a clean committed checkout
(or an isolated worktree of that commit) and publish the generated ZIP as a GitHub Release
asset, never as a tracked source file. Include its SHA-256 digest and the companion signing
certificate fingerprint in the release notes. Release archives include both the project
MIT license and Lua's separate notice.

## Installing on a device

### Requirements

- A working **KernelSU** setup/manager with module support and approved root access.
  MemoryKSU does not install KernelSU, unlock a bootloader or make temporary root persistent.
  Magisk/APatch installation is rejected.
- An **arm64** device on **Android 12 / API 31 or newer**; the installer rejects other
  ABIs/older Android. This is the supported build target, not a claim that every OEM
  configuration has been tested. SELinux may still deny specific target access.
- Android **user 0** for companion installation/use and Lua package targets; secondary
  users, work profiles and private-space copies are not supported.
- A trusted source-built module ZIP and enough storage for installation/logging.

### Install the module, then explicitly install the companion

1. In **KernelSU Manager → Modules**, install the MemoryKSU ZIP. No partition flashing,
   system-file modification or metamodule is needed by MemoryKSU.
2. When KernelSU advertises hot-install support, the installer requests it. KernelSU
   activates the module and `hotinstall.sh` stops/starts **only `memk-sud`**, preserving
   scripts/grants/data/history but ending running VMs. The contract was checked against
   KernelSU **v3.3.2**. KernelSU can skip hot installation and leave a staged update;
   read the manager's result rather than assuming advertised support means activation.
   If the manager does not advertise support, the installer says the daemon starts at
   the next boot the user independently chooses; this module never initiates a reboot.
   Module install success alone is not daemon-health evidence.
3. Open MemoryKSU's **WebUI** in the manager. **Home** should show the daemon version,
   PID and SELinux context. If the enabled module's daemon is stopped, use **Start daemon**
   or the module's **Action** button. Ordinary external browsers lack the production root bridge.
4. For floating controls, tap Home's **Install / update companion**, wait for success,
   then **Open companion**. Installing the module ZIP alone **does not install the app**.
   After a module update, repeat this explicit action to update the included APK.
5. In the companion, tap **Allow overlay access** and grant Android's special access to
   MemoryKSU. Return and press **Start floating button**; separately approve
   `com.memoryksu.companion`'s root request in KernelSU. Granting root to Shell does not
   grant it to the companion.
6. On Android 13+, notifications are optional. If denied/blocked, script notifications
   are explicitly displayed inside the overlay; the service notice remains available
   through Android's Active apps UI. Android permission is not a Lua script grant.
7. Follow [Permissions: your first script](Permissions.md#your-first-script-no-target-memory-access)
   to import/review/approve/enable/run it. A logs-only script works without the companion.
   Floating output additionally needs that script's `overlay` approval and a live session.

KernelSU's module contract and WebUI bridge are documented in the
[module guide](https://kernelsu.org/guide/module.html),
[WebUI guide](https://kernelsu.org/guide/module-webui.html) and
[v3.3.2 hot-install implementation](https://github.com/tiann/KernelSU/blob/v3.3.2/userspace/ksud/src/hot_install.rs).
Android's [overlay Settings](https://developer.android.com/reference/android/provider/Settings#ACTION_MANAGE_OVERLAY_PERMISSION)
and [notification permission](https://developer.android.com/develop/ui/views/notifications/notification-permission)
explain the separate platform approvals.

## Verification and controlled tests

No command in this section flashes partitions, changes SELinux or initiates a device or
framework restart. **Do not test arbitrary writes against System UI or production apps.**
Use host fixtures first; device-mutating checks belong on a dedicated, disposable test
installation, not an everyday installation containing user scripts/data.

### Host-only checks

The default build runs these; to run just the focused regressions:

```sh
python tools/test_module_zip.py
node --test tools/test_webui.mjs
```

Use your Python 3 executable if it is named differently. Module-verifier regressions build
synthetic fixtures; WebUI checks use a controlled bridge harness, not a real root session.
`verify.sh` checks ZIP structure/names/CRC, required files, module metadata/version,
UTF-8/LF text, arm64 Android ELF requirements, companion manifest/one-dex/no-native-library
structure, known unsafe-operation/path patterns and repository-layout conformance.
It checksum-checks pristine vendored Lua and scans project native/companion Java sources.
The SDK build, not `verify.sh` alone, verifies APK signatures and package identity.
These are static gates, not a proof of runtime safety or universal device compatibility.

### Device fixtures: opt-in, disposable installation only

First install the intended build, authorize the specified ADB device and approve **Shell**
root in KernelSU. Stop all runs and stop the companion's floating controls. These helpers
administer the real daemon and leave audit history, so use a dedicated test installation
with no valuable user state. `--adb`, `--serial` and `--ndk` are required paths/transport
arguments, not assumed local credentials.

| Helper | Scope and side effects |
|---|---|
| `memk-sud selftest` | Native memory round trips through both interfaces on its own helper process; checks that the helper is untraced/unstopped. Not a real-app compatibility test. |
| `tools/test_m2.py` | Compiles/launches non-root `m2_fixture.cpp`, writes only its known memory, tests Lua grants/IO/limits/identity. Stops/restarts the module daemon and deliberately corrupts then restores its approval store. **Requires an isolated test store. It has no test-ID collision guard and cleans up every installed `m2-*` script. Never use where user `m2-*` scripts or production grants exist.** Fixture compilation currently selects Windows or Linux NDK host paths. |
| `tools/test_m3.py` | Controlled script-import/permissions/console/history checks; refuses its existing test IDs. Stops/restarts the module daemon, losing all live VMs/console snapshots. No external app memory writes. |
| `tools/test_m4.py --lease-expiry` | Controlled overlay transport/permissions/queue/lease checks, including actual lease expiry; refuses its test ID and removes it. Takes/displaces the daemon's administrative overlay session, so keep companion controls stopped. Does not verify Android rendering. |

On that isolated test installation only, from the host:

```sh
python tools/test_m2.py --adb <adb-path> --serial <test-device-serial> --ndk <ndk-path>
python tools/test_m3.py --adb <adb-path> --serial <test-device-serial>
python tools/test_m4.py --adb <adb-path> --serial <test-device-serial> --lease-expiry
```

Do not run these as everyday troubleshooting or hand-copy their store-corruption/cleanup
steps. Device artifacts remain within `/data/local/tmp/memoryksu/` and the module sandbox.
For UI checks, install the bundled logs-only/overlay/sandbox samples, review their exact
requests, and use normal controls on the real surface. Grant no SystemUI write access.
Script Remove cleans own files but shared history/WAL survive until module uninstall.

The optional development adapter `node tools/webui_test_server.mjs <adb-path>
<test-device-serial> 8765` serves the real WebUI through an authenticated loopback ADB
transport. Treat access as root administration of that test device; keep it private and
stop it when done. It is not packaged and is not a production bridge fallback. A browser
harness does not replace checking the actual KernelSU WebView/Android overlay. See
[ADB documentation](https://developer.android.com/tools/adb).

### Phase 2 focused checks (M7/M8)

After building the intended sources, use `tools/test_m7.py` for signatures, wildcard/chunk
boundaries, export round trips, typed-value bounds, pointer hops, `/proc` region-filter
ground truth, watched changes, cancellation and unlimited revocation. Build its controlled
non-root target `tools/test_m7_fixture.cpp` with the same NDK/API31 arm64 compiler and pass
the resulting binary through `--fixture`. `tools/test_m7_runtime.cpp` exercises production
runtime policy with controlled monotonic timestamps, including the exact 120-second
boundary; it does not pretend to measure real-device scheduler latency.

Unlike the older M2 helper, M7 refuses script-ID/helper-directory collisions and cleans up
only its own scripts and fixture. It still changes the live daemon's administrative state
and appends audit records: use only with the device owner's supervision and grant no
unrelated app access. Do not run M2's store-corruption tests against a valued installation.

For the MCP/UI concurrency regression, build `tools/test_m8_admission.cpp` against the
daemon's native objects (excluding `daemon/main.cpp`) and run it: stalled/revoked MCP
admission must not block script-list, review or overlay lease requests. It uses no device
store or target RAM. On a supervised device with MCP enabled, run `tools/test_m8.py` with
its normal connection arguments plus `--ipc-fixture <built-test_m7_fixture>`. This mode
requires no pre-existing Shell MCP grant/review, requests temporary Shell read/write
permission for the controlled fixture, and pauses for explicit approval in the normal
review UI. It then verifies all four memory tools alongside concurrent UI refresh
commands, and removes only its own fixture, pending review and temporary Shell grant.
Keep the actual WebUI and companion open to observe both surfaces during the check.

`tools/mcp_probe --url <numeric-Wi-Fi-URL>` tests the real HTTP listener without modifying
scripts, grants or target RAM. It prompts for the token without echo, or reads
`MEMK_MCP_TOKEN`; do not put a token in a URL or command argument. It covers both current
per-request MCP and legacy initialization, rejected authentication/Origin/Host, malformed
JSON, metadata mismatches and framing limits. `--slow-clients` additionally tests bounded
slow-header/body handling. Token rotation, explicit disable and real Android NSD discovery
need supervised lifecycle/UI checks. See [MCP](MCP.md) and the companion
[platform references](../frontend/README.md).

The build checks sources and packaging; it does not run device tests, restart Android,
or change global security policy.

### Read-only lifecycle observation (M5)

`tools/test_m5.py` is an observer, **not a restart or recovery trigger**. For an independently
planned, user-controlled lifecycle event on a test device, it can compare before/after
snapshots. Neither phase changes module/app/script state; checkpoints are host files under
this repository's `build/` only. Prepare with a healthy daemon and visible opted-in overlay:

```sh
python tools/test_m5.py prepare --adb <adb-path> --serial <test-device-serial> --checkpoint build/m5-checkpoint.json
```

No restart procedure is supplied here. If the external event occurred, unlock Android
user 0, keep the screen on, reconnect the authorized ADB transport if needed, and allow
boot broadcasts to finish. A visible launcher does **not** mean delivery has finished.
Do not open the companion or press Start before observing automatic recovery:

```sh
python tools/test_m5.py verify --adb <adb-path> --serial <test-device-serial> --checkpoint build/m5-checkpoint.json --expect-overlay visible
```

The comparison requires the **same kernel boot ID**, changed zygote/`system_server`
PID/starttime identities, the **original daemon PID and starttime**, and unchanged script
bundles, approvals and enablement. Killing/reopening only the companion, a new daemon or a
full boot is not evidence of daemon survival across a framework event. Automatic mode also
relies on the operator truthfully declaring no recovery intervention; two snapshots cannot
prove that on their own.

If the first snapshot is early, keep the checkpoint and observe again after delayed boot
delivery. If recovery is absent, record that before manually opening/starting; a later
verify with `--recovery manual` is explicitly **not automatic success**. For Stop behavior,
press the companion's Stop first and use a separate checkpoint such as
`build/m5-stopped.json` and `--expect-overlay hidden` in **both** phases.

Android force-stop blocks recovery until user interaction. On Android 15+, reopening can
deliver a boot broadcast and resume a still-saved overlay opt-in; companion Stop clears that
intent. OEM/background restrictions can still require explicit Start. Do not change global
lifecycle/security policy to force a pass. See [Safety: recovery](Safety.md#companion-recovery-and-force-stop)
and Android's [stopped-state changes](https://developer.android.com/about/versions/15/behavior-changes-all#enhanced-stop-states).

## Troubleshooting

| Symptom | Safe next step |
|---|---|
| NDK/SDK/tool not found | Set explicit installed paths; SDK platform 36 and Build Tools 36.0.0 must coexist in the selected SDK. Check Bash/Java/Node/Python versions and space-free checkout/NDK paths. |
| Missing keystore/password or signing failure | Supply your own retained identity, real alias and private password file. Do not generate throwaway replacement keys for an installed distribution or paste credentials into logs. |
| Companion update rejected / signature mismatch | Keep the installed app intact; use the original signing identity or explicitly choose the distribution switch described above. No automatic uninstall bypass exists. |
| Companion unavailable in another user/profile | Switch to Android user 0; do not grant cross-profile access as a workaround. |
| WebUI says no root bridge | Open from KernelSU Manager. A normal browser is not the production root bridge. |
| Daemon unavailable | Ensure module is enabled/not pending removal; use Home's Start daemon/Action. Read initialization errors before retrying. Corrupt grants/bundles, unsafe files and unwritable audit storage fail closed. Do not erase production state to start it. |
| Lua permission error | Review source, manifest requests and actual approvals separately, then enable and Run. Replacement resets approvals; stale review dialogs must be reopened. |
| No overlay / `front-end unavailable` | Explicitly install/open companion, check Android overlay access and companion KernelSU root, then press Start. The script additionally needs `overlay`; Android/root permissions alone do not approve it. |
| Access denied despite approval | Target may have exited/changed identity, be unsupported, or be blocked by SELinux. Preserve enforcement; report daemon and target contexts/errors. |
| Write error / partial transfer | Stop the experiment and inspect only your controlled fixture. Failure can mean some bytes changed; WAL is not rollback. Never blindly retry on production data. |
| Recovery delayed/missing | Wait for boot delivery; record automatic outcome before manual intervention. Check separate grants/module health. Explicit Stop and failed checks disable recovery; reopening after force-stop can resume saved intent on Android 15+. |
| Uninstall error | Package Manager failure can leave companion and sandbox; see [Safety](Safety.md#stop-disable-remove-and-uninstall-are-different). Preserve errors rather than using broad cleanup commands. |

Read-only diagnostics in an already authorized root shell:

```sh
D=/data/adb/modules/memoryksu/bin/memk-sud
$D version
$D status --json
$D script list
$D script show my-first-script
```

Inspect relevant excerpts of `/data/adb/memoryksu/logs/daemon.log`, History and
`/data/adb/memoryksu/state/writes.log`; redact private script output, package data and
addresses before sharing. Do not include signing secrets or target memory dumps.
