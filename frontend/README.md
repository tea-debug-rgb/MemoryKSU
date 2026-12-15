# MemoryKSU companion

`com.memoryksu.companion` is the M4 public-API overlay host. No injection, hidden APIs,
third-party libraries or memory-access implementation. Java sources build to one dex in a
signed APK included in the module; no keys or signed artifacts are committed.

The launcher icon is a mint memory chip with an M cutout on the companion's dark background.
Its source-only vector layers live in `res/`; Android supplies the launcher mask. Android 13+
launchers that support themed icons can tint the same transparent-cutout foreground through
the adaptive icon's monochrome layer. No bitmap assets or image dependencies are shipped.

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
- [Adaptive icons, safe zone and monochrome layer](https://developer.android.com/develop/ui/views/launch/icon_design_adaptive)
- [VectorDrawable paths and evenOdd cutouts](https://developer.android.com/reference/android/graphics/drawable/VectorDrawable)
- [AAPT2 resource compilation and linking](https://developer.android.com/tools/aapt2)
