#!/system/bin/sh
# MemoryKSU module installer customization.
#
# The KernelSU installer SOURCES this file after extracting the zip into $MODPATH and
# applying default permissions (dirs 0755, files 0644, u:object_r:system_file:s0).
# Contract verified against KernelSU v3.3.2:
#   https://kernelsu.org/guide/module.html#customization
#   https://github.com/tiann/KernelSU/blob/v3.3.2/userspace/ksud/src/installer.sh
#
# Safety (AGENTS.md §1): this file only sets the mode of one file inside $MODPATH
# (KernelSU-managed, §1.4) and requests a hot install. It never touches partitions,
# mounts or SELinux policy, and it never reboots the device.

MODVER=$(sed -n 's/^version=//p' "$MODPATH/module.prop" | head -n 1)

ui_print "*******************************"
ui_print "   MemoryKSU $MODVER"
ui_print "*******************************"

# KernelSU only: Magisk and APatch do not set KSU (compatibility is a v1 non-goal).
[ "$KSU" = "true" ] || abort "! MemoryKSU is a KernelSU module: install it from the KernelSU manager."

# Only an arm64 build is shipped; refuse anything else instead of installing a dead module.
[ "$ARCH" = "arm64" ] || abort "! MemoryKSU ships arm64-v8a only; this device reports ARCH=$ARCH."

# Android 12 is the oldest supported release (PROJECT.md). A non-numeric API fails this test too.
[ "$API" -ge 31 ] 2>/dev/null || abort "! MemoryKSU needs Android 12 (API 31) or newer; this device reports API=$API."

# The installer leaves every file at 0644; the daemon has to be executable.
set_perm "$MODPATH/bin/memk-sud" 0 0 0755 || abort "! Failed to set permissions on bin/memk-sud"

if [ "$KSU_HAS_HOT_INSTALL" = "true" ]; then
  # Take effect without a reboot: KernelSU swaps the module directory in place and runs
  # hotinstall.sh, which (re)starts the daemon. AGENTS.md §1.6: this module never asks
  # for a reboot.
  export MODULE_HOT_INSTALL_REQUEST=true
  export MODULE_HOT_RUN_SCRIPT=hotinstall.sh
else
  # Older KernelSU: nothing runs until the user decides to reboot.
  ui_print "- This KernelSU has no hot install; the daemon starts at the next boot"
fi

ui_print "- Companion APK included; install it explicitly from WebUI Home"
ui_print "- Nothing is mounted and no system file is modified"
