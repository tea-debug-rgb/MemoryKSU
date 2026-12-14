// Process discovery and identity: pid -> name, uid, package, SELinux context.
#pragma once

#include <sys/types.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace memk {

struct ProcessInfo {
    pid_t pid = 0;
    uid_t uid = 0;        // real uid from /proc/<pid>/status
    std::string name;     // first command-line argument: the package name for app processes
    std::string package;  // package this process belongs to; empty unless name AND uid match
    std::string context;  // SELinux context; empty when it cannot be read
    uint64_t startTime = 0;  // /proc/<pid>/stat field 22, clock ticks since boot
};

// Describes one live process. Returns false with `error` set when the process is gone,
// is a kernel thread or a zombie, its identity changes during discovery, or its required
// proc entries are malformed/unreadable. Package identity is resolved for Android user 0 only.
bool identifyProcess(pid_t pid, ProcessInfo& info, std::string& error);

// Every user process, sorted by pid. Processes that vanish meanwhile are left out.
bool listProcesses(std::vector<ProcessInfo>& processes, std::string& error);

// The package part of a process name: "com.app:service" -> "com.app", anything else unchanged.
std::string packageNameOf(std::string_view name);

struct TaskStatus {
    char state = '?';      // first letter of "State:" (R, S, D, T, t, Z, ...)
    pid_t tracerPid = 0;   // "TracerPid:" — non-zero only for a traced (stopped) process
    uid_t uid = 0;         // real uid
};
// Requires valid State, TracerPid and all four Uid fields; never defaults a missing UID to root.
bool readTaskStatus(pid_t pid, TaskStatus& status, std::string& error);

// SELinux context of a process ("/proc/<pid>/attr/current"); empty when unavailable.
std::string processContext(pid_t pid);

}  // namespace memk
