// Access to another process through process_vm_readv / process_vm_writev (AGENTS.md §2.1).
//
// These syscalls only pass a ptrace *permission* check (PTRACE_MODE_ATTACH_REALCREDS); they
// never attach, so the target keeps running.
#pragma once

#include <sys/types.h>

#include <cstddef>
#include <cstdint>

namespace memk {

// Moves `len` bytes between `local` and [addr, addr + len) of `pid`. Returns the number of
// bytes moved, or -1 with errno set (EPERM when access is denied, ESRCH when the process is
// gone, EFAULT for an address that is not mapped). A short count means the remote range
// stopped being mapped part-way through.
ssize_t readVm(pid_t pid, uint64_t addr, void* local, size_t len);
ssize_t writeVm(pid_t pid, uint64_t addr, const void* local, size_t len);

}  // namespace memk
