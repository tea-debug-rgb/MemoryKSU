#include "procmem.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <limits>

#include "../util/append_file.h"
#include "../util/format.h"

namespace memk {
namespace {

// The kernel serves /proc/<pid>/mem one page at a time; a whole maps file of a process
// with many mappings stays far below this.
constexpr size_t kMapsLimit = 8u << 20;

std::string procPath(pid_t pid, const char* leaf) {
    return format("/proc/%d/%s", static_cast<int>(pid), leaf);
}

// Moves bytes through the open file until everything is done or the kernel stops serving
// pages. Anything moved so far is reported instead of the error, like process_vm_readv does.
ssize_t transfer(int fd, uint64_t addr, void* local, size_t len, bool write) {
    if (len == 0) return 0;
    const auto maximum = static_cast<uint64_t>(std::numeric_limits<off_t>::max());
    if (len > static_cast<size_t>(std::numeric_limits<ssize_t>::max()) ||
        addr > maximum || len - 1 > maximum - addr) {
        errno = EOVERFLOW;
        return -1;
    }
    size_t done = 0;
    while (done < len) {
        const char* data = static_cast<const char*>(local) + done;
        char* space = static_cast<char*>(local) + done;
        const off_t offset = static_cast<off_t>(addr + done);
        const ssize_t moved = write ? pwrite(fd, data, len - done, offset) : pread(fd, space, len - done, offset);
        if (moved < 0) {
            if (errno == EINTR) continue;
            break;
        }
        // read() returning 0 means the process lost its address space while we held it open.
        if (moved == 0) {
            errno = EIO;
            break;
        }
        done += static_cast<size_t>(moved);
    }
    return done > 0 ? static_cast<ssize_t>(done) : (len == 0 ? 0 : -1);
}

}  // namespace

ProcMem::~ProcMem() {
    if (fd_ >= 0) ::close(fd_);
}

bool ProcMem::open(pid_t pid, ProcMem& out, std::string& error, int& err) {
    err = 0;
    if (pid <= 0 || out.fd_ >= 0) {
        err = pid <= 0 ? EINVAL : EBUSY;
        error = pid <= 0 ? "pid must be positive" : "proc memory descriptor is already open";
        return false;
    }
    const std::string path = procPath(pid, "mem");
    const int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        err = errno;
        error = format("cannot open %s: %s", path.c_str(), strerror(err));
        return false;
    }
    out.fd_ = fd;
    return true;
}

ssize_t ProcMem::read(uint64_t addr, void* local, size_t len) {
    return transfer(fd_, addr, local, len, false);
}

ssize_t ProcMem::write(uint64_t addr, const void* local, size_t len) {
    return transfer(fd_, addr, const_cast<void*>(local), len, true);
}

bool readMaps(pid_t pid, std::string& content, std::string& error) {
    return readFile(procPath(pid, "maps"), kMapsLimit, content, error);
}

}  // namespace memk
