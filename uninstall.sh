#!/system/bin/sh
# MemoryKSU uninstall hook. KernelSU runs it (and waits) from the module directory before
# deleting that directory, at the next boot or soft reboot after the user picks "Uninstall"
# in the manager.
# Contract: https://github.com/tiann/KernelSU/blob/v3.3.2/userspace/ksud/src/module.rs
#           (prune_modules runs uninstall.sh, then removes the module directory)
# Safety (AGENTS.md §1.5): stops the daemon (and with it every script) and removes only the
# module sandbox and its companion through Package Manager. Nothing outside the §1.4
# allowlist is touched. The sandbox holds user
# scripts, grants and history: uninstalling deletes them (docs/Safety.md).
MODDIR=${0%/*}

if [ -x "$MODDIR/bin/memk-sud" ]; then
  "$MODDIR/bin/memk-sud" stop
fi
# Only this primary-user companion package is covered by AGENTS.md §1.4.
# https://developer.android.com/tools/adb#pm
# Do not use -k: Package Manager must remove the companion's private lifecycle data.
if pm path --user 0 com.memoryksu.companion 2>/dev/null | grep -q '^package:'; then
  am force-stop --user 0 com.memoryksu.companion
  pm uninstall --user 0 com.memoryksu.companion || {
    echo "! Could not remove MemoryKSU companion; remove it from Android Settings." >&2
    exit 1
  }
fi
rm -rf /data/adb/memoryksu
