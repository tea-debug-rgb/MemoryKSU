#!/system/bin/sh
# MemoryKSU "Action" button in the KernelSU manager. KernelSU runs it as root and shows its
# output. Prints the daemon status and starts the daemon when it is not running (for example
# after the module was disabled and re-enabled without a reboot: KernelSU restarts nothing).
# Contract: https://kernelsu.org/guide/module.html (action.sh)
# Safety (AGENTS.md §1): starts the daemon only; never reboots, never touches partitions.
MODDIR=${0%/*}
"$MODDIR/bin/memk-sud" status || "$MODDIR/bin/memk-sud" start --module-dir "$MODDIR"
