#!/system/bin/sh
# MemoryKSU early hook: post-fs-data stage (BLOCKING, so this stays trivial).
# Establishes the module sandbox root inside the AGENTS.md §1.4 allowlist, root-owned 0700.
# Additive only: this stage also runs during a KernelSU soft reboot while the daemon and
# its run/ state are still alive, so nothing here may delete or reset anything. The daemon
# creates its own sub-directories at startup, so nothing here is load-bearing.
# Contract: https://kernelsu.org/guide/module.html#boot-scripts
mkdir -p /data/adb/memoryksu
chown 0:0 /data/adb/memoryksu
chmod 0700 /data/adb/memoryksu
