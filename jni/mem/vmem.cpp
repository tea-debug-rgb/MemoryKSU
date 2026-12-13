#include "vmem.h"

#include <sys/uio.h>

#include <cerrno>

namespace memk {
namespace {

ssize_t transfer(pid_t pid, uint64_t addr, void* local, size_t len, bool write) {
    if (len == 0) return 0;
    iovec localIov {};
    localIov.iov_base = local;
    localIov.iov_len = len;
    iovec remoteIov {};
    remoteIov.iov_base = reinterpret_cast<void*>(addr);
    remoteIov.iov_len = len;
    for (;;) {
        const ssize_t moved = write ? process_vm_writev(pid, &localIov, 1, &remoteIov, 1, 0)
                                    : process_vm_readv(pid, &localIov, 1, &remoteIov, 1, 0);
        // A retry is safe: an interrupted call reports no transfer at all.
        if (moved < 0 && errno == EINTR) continue;
        return moved;
    }
}

}  // namespace

ssize_t readVm(pid_t pid, uint64_t addr, void* local, size_t len) {
    return transfer(pid, addr, local, len, false);
}

ssize_t writeVm(pid_t pid, uint64_t addr, const void* local, size_t len) {
    return transfer(pid, addr, const_cast<void*>(local), len, true);
}

}  // namespace memk
