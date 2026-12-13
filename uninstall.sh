#!/system/bin/sh
# MemoryKSU uninstall hook. KernelSU runs it (and waits) from the module directory before
# deleting that directory, at the next boot or soft reboot after the user picks "Uninstall"
# in the manager.
# Contract: https://github.com/tiann/KernelSU/blob/v3.3.2/userspace/ksud/src/module.rs
#           (prune_modules runs uninstall.sh, then removes the module directory)
# Safety (AGENTS.md §1.5): stops the daemon (and with it every script) and removes only the
# module sandbox. Nothing outside the §1.4 allowlist is touched. The sandbox holds user
# scripts, grants and history: uninstalling deletes them (docs/Safety.md).
MODDIR=${0%/*}

if [ -x "$MODDIR/bin/memk-sud" ]; then
  "$MODDIR/bin/memk-sud" stop
fi
rm -rf /data/adb/memoryksu
