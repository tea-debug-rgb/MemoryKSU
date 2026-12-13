// Sandbox layout and the daemon's single-instance pid file.
#pragma once

#include <sys/types.h>

#include <string>

namespace memk {

// The module sandbox is the only directory tree the daemon ever writes to
// (AGENTS.md §1.4 allowlist).
constexpr const char* kSandboxDir = "/data/adb/memoryksu";
constexpr const char* kRunDir = "/data/adb/memoryksu/run";    // pid file; IPC socket from M2 on
constexpr const char* kLogDir = "/data/adb/memoryksu/logs";   // daemon.log
constexpr const char* kStateDir = "/data/adb/memoryksu/state";  // write-ahead log; grants and run state from M2 on
constexpr const char* kPidFile = "/data/adb/memoryksu/run/memk-sud.pid";
constexpr const char* kDaemonLog = "/data/adb/memoryksu/logs/daemon.log";
constexpr const char* kWriteAheadLog = "/data/adb/memoryksu/state/writes.log";

// Creates the sandbox directories that are missing and tightens every one of them to
// 0700. Returns false (with `error` set) when a directory cannot be created or fixed;
// callers must then refuse to run.
bool ensureSandbox(std::string& error);

// The pid file doubles as the single-instance lock: exactly one daemon holds an exclusive
// flock(2) on it for its whole lifetime and records its pid in the file. The kernel drops
// the lock when the holder dies, so a leftover file from an earlier boot is harmless and
// "is a daemon running?" is answered by trying to take the lock.
class PidFile {
public:
    PidFile() = default;
    ~PidFile();
    PidFile(const PidFile&) = delete;
    PidFile& operator=(const PidFile&) = delete;

    // Opens the file; without `create` a missing file fails with err() == ENOENT.
    bool open(bool create, std::string& error);
    // errno of the failed system call behind the last false returned by open().
    int err() const { return err_; }

    // Non-blocking exclusive lock. Returns false with errno == EWOULDBLOCK while another
    // process holds the lock.
    bool tryLock();
    void unlock();

    // Reads the pid recorded by the lock holder; false when the file holds no pid.
    bool readPid(pid_t& pid);
    // Records `pid` as the lock holder, replacing the content of the file.
    bool writePid(pid_t pid);
    // Removes the file. Only meaningful while holding the lock.
    void remove();

private:
    int fd_ = -1;
    int err_ = 0;
};

}  // namespace memk
