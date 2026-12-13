#!/system/bin/sh
# MemoryKSU hot-install hook (requested by customize.sh when KernelSU supports it).
# KernelSU runs this once the new module version is live in /data/adb/modules/memoryksu,
# so an install or update takes effect without a reboot. It waits up to 30 seconds.
# Contract: https://kernelsu.org/guide/module.html#hot-install
#           https://github.com/tiann/KernelSU/blob/v3.3.2/userspace/ksud/src/hot_install.rs
# Safety (AGENTS.md §1): restarts the daemon only. The sandbox is kept (scripts, grants and
# history survive updates) and no reboot is triggered.
MODDIR=${0%/*}
"$MODDIR/bin/memk-sud" stop
"$MODDIR/bin/memk-sud" start --module-dir "$MODDIR"
