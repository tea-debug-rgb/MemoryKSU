// Access to another process through /proc/<pid>/mem, and the raw /proc/<pid>/maps text.
//
// Opening /proc/<pid>/mem passes a ptrace *permission* check (PTRACE_MODE_ATTACH) and
// nothing else: the target is neither attached nor stopped (AGENTS.md §2.1, §2.2).
#pragma once

#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace memk {

// An open /proc/<pid>/mem pins the mm_struct selected at open, not a numeric PID.
// After exec/exit this fd never starts accessing a replacement address space.
// https://github.com/torvalds/linux/blob/master/fs/proc/base.c (proc_mem_open, mem_rw)
class ProcMem {
public:
    ProcMem() = default;
    ~ProcMem();
    ProcMem(const ProcMem&) = delete;
    ProcMem& operator=(const ProcMem&) = delete;

    // Opens /proc/<pid>/mem for reading and writing. Fails with `error` set and `err`
    // holding errno when the process does not exist or access is denied.
    // `out` must not already hold an open fd.
    static bool open(pid_t pid, ProcMem& out, std::string& error, int& err);

    // Bytes moved, or -1 with errno set. A short count means the remote range stopped
    // being mapped part-way through. /proc/mem may force access to protected pages;
    // callers must separately check the current maps permissions before transferring.
    ssize_t read(uint64_t addr, void* local, size_t len);
    ssize_t write(uint64_t addr, const void* local, size_t len);

private:
    int fd_ = -1;
};

// Content of /proc/<pid>/maps (one line per mapping). Fails with `error` set.
bool readMaps(pid_t pid, std::string& content, std::string& error);

}  // namespace memk
