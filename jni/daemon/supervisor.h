// Daemon lifecycle: the supervisor loop, detached start, status and stop.
#pragma once

#include <chrono>
#include <string>

#include "state.h"

namespace memk {

struct StartOptions {
    // Directory KernelSU installed the module into (/data/adb/modules/memoryksu). When set,
    // the daemon exits by itself as soon as KernelSU's `disable` or `remove` flag appears
    // there: the manager only drops those flags and runs nothing, so without this check the
    // daemon would outlive "Disable"/"Uninstall" until the next reboot (AGENTS.md §1.5).
    std::string module_dir;
};

// How long the supervisor loop sleeps when nothing else happens.
inline constexpr std::chrono::seconds kSupervisorTick{2};

// Runs the daemon loop in the current process. The caller must hold the lock on `pidFile`
// and have recorded its pid in it. Returns the process exit code (0 for every planned stop).
int runDaemonLoop(const StartOptions& options, PidFile& pidFile, int readyFd = -1);

// Runs the daemon in the foreground (debugging). An already running daemon is an error.
int runForeground(const StartOptions& options);

// Starts a detached daemon (double fork + setsid) and waits until it reports the result of
// its startup. Returns 0 when a daemon is running afterwards (newly started or already up),
// 1 on error.
int startDetached(const StartOptions& options);

// Prints whether a daemon is running. Exit codes: 0 running, 3 not running, 1 error.
int printStatus(bool json);

// Stops the running daemon: SIGTERM, then SIGKILL if it has not exited after 5 seconds.
int stopDaemon();

}  // namespace memk
