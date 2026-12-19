# MemoryKSU companion

`com.memoryksu.companion` is the public-API overlay host. No injection, hidden APIs,
third-party libraries or memory-access implementation. Java sources build to one dex in a
signed APK included in the module; no keys or signed artifacts are committed.

The launcher icon is a mint memory chip with an M cutout on the companion's dark background.
Its source-only vector layers live in `res/`; Android supplies the launcher mask. Android 13+
launchers that support themed icons can tint the same transparent-cutout foreground through
the adaptive icon's monochrome layer. No bitmap assets or image dependencies are shipped.

Use the root `build.sh` entry point; SDK/signing requirements are in [Build](../docs/Build.md).
The APK installs/updates only after **WebUI → Home → Install / update companion**. Then
open the companion, grant Android overlay/notification access and separately approve
KernelSU root. Setup separates required overlay access from optional notifications; opening
setup does not start controls. Recovery and safety details are initially collapsed.
Start the floating button, then tap it to open **Scripts**, **Console**, or **Reviews**.
Drag the header to move the pair; drag the bubble to dock it on any panel edge, or move it
freely while collapsed. Drag the resize grip, tap it to reset, or use its accessibility
Smaller / Larger / Reset size actions. Geometry and tab state are RAM-only.
**Collapse** hides controls without stopping the overlay; **Stop overlay** removes both
windows and disables saved recovery, without stopping independent scripts.
Existing script grants remain editable in WebUI Scripts. Agent-submitted scripts and memory
requests also appear in **Reviews**, with a live pending count and fixed decisions:
inspect every package read/write request,
capability (including `time-unlimited` and `mcp-run`), runtime budget, complete manifest/source
and update diff, then explicitly approve a subset or reject. All requests start unchecked.
Approval leaves scripts disabled; enable/run separately in WebUI Scripts. Every update
requires fresh review. The WebUI independently polls the same pending reviews and provides
a dialog even if the overlay is unavailable. Concurrent decisions carry the exact revision;
the daemon rejects stale approvals. A truly granted unlimited runtime has a distinct badge
in both the mini menu and WebUI Scripts.

**Logs** explicitly selects a script's Console. Local companion Enable/Run and Run again
open that script's Console immediately; starts from WebUI/MCP never change your tab or
selection. Starting is not proof of Running: the refreshed daemon state is authoritative.
Console output wraps and is selectable. Scroll upward to read without being pulled back
down by polling; **Latest** follows the end. New scripts/runs start at their latest output.
The displayed transport tail remains bounded to 32 Ki characters. Scripts' **Details**
disclose descriptions, package permissions and requested capability states.

Review grants start unchecked even when previously granted. Complete manifest, source and
bounded update diff are disclosures in the review's single scrolling body; decisions stay
outside it. A new revision resets choices and presents Reviews once; stable polls preserve
choices, disclosures and navigation. Approval of memory access does not replay a failed
operation. Deferring a review by switching tabs or collapsing grants nothing.

Script metadata, output and cursors stay in RAM. The service removes its overlay on lost
root/daemon/overlay access. Uninstall removes only this package for user 0 through Package
Manager. M5 remembers only one private user-enabled lifecycle boolean. Android may restore
an enabled service after process death or protected boot/package-update broadcasts; actual
drawing still requires overlay access and an approved live root/daemon session. Stop or
failed permission/daemon checks disable recovery. Android force-stop is never bypassed.

Automatic recovery depends on Android/OEM policy. If the button does not return after
Android recovers and you unlock user 0, open this app and press Start. The app does not
start itself merely because you opened its setup screen, and never starts scripts or the
daemon. Upgrading from M4 requires pressing Start once to record this lifecycle intent.

## MCP pairing and discovery

WebUI **Settings** is a separate tab. MCP is off after every daemon restart. Enter the
device's actual Wi-Fi IPv4 address and port (0 selects an available port), then explicitly
enable it. Settings displays the daemon's actual URL and private pairing token, including
when this APK is absent or stopped. Use `Authorization: Bearer <token>` in your own agent
configuration. Disabling closes the listener; re-enabling rotates the token. Neither UI
persists the token, and the companion never publishes it in service names, TXT records,
notifications or logs.

The active companion uses only public `NsdManager` registration for `_memoryksu._tcp`,
gated on the Wi-Fi `Network` matching the enabled daemon address. Registration follows
actual `mcp-status`, not a saved toggle. Disable, daemon disconnect, service stop, Wi-Fi
loss or address change withdraws it (daemon changes are observed at the next bounded poll).
Pending registration callbacks also honor teardown, so a late success is unregistered.
NSD failures do not enable a listener or bypass authentication; manual pairing remains usable.
Android T extension 3+ scopes the advertisement to the matching Wi-Fi network. Older
supported devices use the public legacy registration: Android chooses announcement
networks, but the root listener still binds only the verified Wi-Fi IPv4 address and
requires authentication. No token is advertised on any interface. OEM multicast policy
and network isolation can prevent discovery even when manual pairing works.

`INTERNET` is required for NSD local-network operations at target SDK 36.
`ACCESS_NETWORK_STATE` permits public Wi-Fi `NetworkCallback` observation and matching the
daemon IPv4 address against `LinkProperties`. No Wi-Fi scan, location, multicast-lock,
network-change or broad local-network runtime permission is requested. Android's current
guidance explicitly says not to request `ACCESS_LOCAL_NETWORK` while targeting SDK 36.
The app does not open the MCP listener or perform HTTP/memory operations; those remain in
the root daemon.

## Focused verification

For companion-only changes, run the Android-independent geometry assertions with JDK 17+:

```sh
mkdir -p build/companion-geometry-check
javac -encoding UTF-8 --release 8 -d build/companion-geometry-check frontend/src/com/memoryksu/companion/OverlayGeometry.java tools/CompanionGeometryTest.java
java -cp build/companion-geometry-check com.memoryksu.companion.CompanionGeometryTest
```

With the documented SDK and retained signing paths configured, build only the affected APK:

```sh
bash frontend/build.sh "$ANDROID_HOME" build/companion-ui "$(sed -n 's/^version=//p' module.prop)" "$(sed -n 's/^versionCode=//p' module.prop)"
```

This does not build a module ZIP; root `build.sh` remains the sole module-ZIP entry point.
Host assertions and compilation do not establish native appearance or interaction.
Use a dedicated disposable user0 device and matching installed certificate for deployment,
through **WebUI Home → Install / update companion**, never a silent package replacement.
Observe local versus external starts, console reading/Latest, revision-pinned decisions,
all four docks, resizing, collapse/messages and repeated rotation on the actual overlay.
Keep decisions visible with long disclosed source and large fonts. Stop or access/session
loss must remove both windows; opening setup must not start anything.

Exercise the real WebUI in a browser with a controlled
KernelSU bridge fixture, then in KernelSU on a device: Settings navigation and
keyboard focus; off/default state; invalid IPv4/port; enable/disable and token rotation;
manual URL/token with companion stopped; token cleared on tab exit/disconnect; all five
capability grants; distinct granted-only unlimited badges. Never capture the token in
screenshots or test logs.

Submit script/memory requests and updates, then verify both actual UI surfaces show every
target/request, full source/manifest and update diff. Approve only read and one capability;
writes and unchecked capabilities must remain denied. Approval must not enable/run.
Replace a submission while its review is open and attempt the old decision, then resolve
the same revision concurrently from both UIs: only one valid decision may succeed.
Reject and confirm no install/grant. Verify source containing HTML-like strings stays text.

On an Android device, check NSD resolves only the enabled Wi-Fi endpoint and exposes no
token/TXT data; disable, stop the companion, disconnect Wi-Fi, change the Wi-Fi address and
stop the daemon, including during pending registration. Android/OEM NSD callbacks, overlay
special access, KernelSU root approval, foreground-service policy and network isolation
cannot be established by desktop browser or Java compilation alone. No reboot, framework
restart, SELinux change or protected-partition write is part of verification.

Architecture and the public API source register:
[Architecture](../docs/Architecture.md#android-companion-app-m4-design).

Primary references consulted for the implementation:
- [Android overlay access](https://developer.android.com/reference/android/provider/Settings)
- [Public application overlay](https://developer.android.com/reference/android/view/WindowManager.LayoutParams#TYPE_APPLICATION_OVERLAY)
- [Special-use foreground service](https://developer.android.com/develop/background-work/services/fgs/service-types#special-use)
- [Runtime notification permission](https://developer.android.com/develop/ui/views/notifications/notification-permission)
- [KernelSU app root approval](https://kernelsu.org/guide/app-profile.html)
- [Adaptive icons, safe zone and monochrome layer](https://developer.android.com/develop/ui/views/launch/icon_design_adaptive)
- [VectorDrawable paths and evenOdd cutouts](https://developer.android.com/reference/android/graphics/drawable/VectorDrawable)
- [AAPT2 resource compilation and linking](https://developer.android.com/tools/aapt2)
- [Sticky foreground-service recreation](https://developer.android.com/reference/android/app/Service#START_STICKY)
- [Background start and boot restrictions](https://developer.android.com/develop/background-work/services/fgs/restrictions-bg-start)
- [Lifecycle preference commit result](https://developer.android.com/reference/android/content/SharedPreferences.Editor#commit())
- [Public NSD registration and lifecycle](https://developer.android.com/develop/connectivity/wifi/use-nsd)
- [NsdManager registration listeners](https://developer.android.com/reference/android/net/nsd/NsdManager)
- [Network-scoped NSD service information](https://developer.android.com/reference/android/net/nsd/NsdServiceInfo#setNetwork(android.net.Network))
- [Wi-Fi network callbacks and required permission](https://developer.android.com/reference/android/net/ConnectivityManager#registerNetworkCallback(android.net.NetworkRequest,android.net.ConnectivityManager.NetworkCallback,android.os.Handler))
- [Local-network permission at target SDK 36](https://developer.android.com/privacy-and-security/local-network-permission)
- [Runtime SDK extension availability](https://developer.android.com/guide/sdk-extensions)
- [Public review checkboxes](https://developer.android.com/reference/android/widget/CheckBox)
- [Selectable complete source text](https://developer.android.com/reference/android/widget/TextView#setTextIsSelectable(boolean))
- [Independent vertical output scrolling](https://developer.android.com/reference/android/widget/ScrollView)
- [Installed-script selector](https://developer.android.com/reference/android/widget/Spinner)
- [Selector adapter](https://developer.android.com/reference/android/widget/ArrayAdapter)
- [Resize accessibility actions](https://developer.android.com/reference/android/view/accessibility/AccessibilityNodeInfo.AccessibilityAction)
- [Public accessibility dispatch](https://developer.android.com/reference/android/view/View.AccessibilityDelegate)
