#!/system/bin/sh
# MemoryKSU boot hook: late_start service stage (non-blocking).
# Starts the memk-sud daemon from the module directory. Idempotent: a daemon that is
# already running is left alone, so its state survives a KernelSU soft reboot (this
# stage runs again there).
# Contract: https://kernelsu.org/guide/module.html#boot-scripts
# Safety (AGENTS.md §1): the daemon writes only inside /data/adb/memoryksu (§1.4).
MODDIR=${0%/*}
"$MODDIR/bin/memk-sud" start --module-dir "$MODDIR"
