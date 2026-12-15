# MemoryKSU companion

`com.memoryksu.companion` is the M4 public-API overlay host. No injection, hidden APIs,
third-party libraries or memory-access implementation. Java sources build to one dex in a
signed APK included in the module; no keys or signed artifacts are committed.

Use the root `build.sh` entry point; SDK/signing requirements are in [Build](../docs/Build.md).
The APK installs/updates only after **WebUI → Home → Install / update companion**. Then
open the companion, grant Android overlay/notification access and separately approve
KernelSU root. Start the floating button. Tap to open script controls/console, drag to move.
Script grants stay in the WebUI; the app can run/stop scripts, not approve permissions.

Script metadata, output and cursors stay in RAM. The service removes its overlay on lost
root/daemon/overlay access. Uninstall removes only this package for user 0 through Package
Manager. M4 requires an explicit restart after recovery; zygote resilience remains M5.

Architecture and the public API source register:
[Architecture](../docs/Architecture.md#android-companion-app-m4-design).

Primary references consulted for the implementation:
- [Android overlay access](https://developer.android.com/reference/android/provider/Settings)
- [Public application overlay](https://developer.android.com/reference/android/view/WindowManager.LayoutParams#TYPE_APPLICATION_OVERLAY)
- [Special-use foreground service](https://developer.android.com/develop/background-work/services/fgs/service-types#special-use)
- [Runtime notification permission](https://developer.android.com/develop/ui/views/notifications/notification-permission)
- [KernelSU app root approval](https://kernelsu.org/guide/app-profile.html)
