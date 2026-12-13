#include "state.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <string>

#include "../util/format.h"

namespace memk {
namespace {

std::string describe(const char* action, const char* path, int error) {
    return format("cannot %s %s: %s", action, path, strerror(error));
}

bool writeAll(int fd, const char* data, size_t size) {
    while (size > 0) {
        const ssize_t written = ::write(fd, data, size);
        if (written < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        data += written;
        size -= static_cast<size_t>(written);
    }
    return true;
}

}  // namespace

bool ensureSandbox(std::string& error) {
    for (const char* dir : {kSandboxDir, kRunDir, kLogDir, kStateDir}) {
        if (mkdir(dir, 0700) != 0 && errno != EEXIST) {
            error = describe("create", dir, errno);
            return false;
        }
        // Repair the mode when something else created the directory under a looser umask.
        if (chmod(dir, 0700) != 0) {
            error = describe("chmod", dir, errno);
            return false;
        }
    }
    return true;
}

PidFile::~PidFile() {
    if (fd_ >= 0) ::close(fd_);
}

bool PidFile::open(bool create, std::string& error) {
    err_ = 0;
    const int flags = O_RDWR | O_CLOEXEC | (create ? O_CREAT : 0);
    fd_ = ::open(kPidFile, flags, 0600);
    if (fd_ < 0) {
        err_ = errno;
        error = describe("open", kPidFile, err_);
        return false;
    }
    return true;
}

bool PidFile::tryLock() {
    return flock(fd_, LOCK_EX | LOCK_NB) == 0;
}

void PidFile::unlock() {
    flock(fd_, LOCK_UN);
}

bool PidFile::readPid(pid_t& pid) {
    char buffer[32];
    const ssize_t size = pread(fd_, buffer, sizeof(buffer) - 1, 0);
    if (size <= 0) return false;
    buffer[size] = '\0';

    // Exactly one decimal pid, optionally followed by newlines.
    char* end = nullptr;
    const long value = strtol(buffer, &end, 10);
    if (value <= 0 || end == buffer) return false;
    while (*end == '\n') ++end;
    if (*end != '\0') return false;

    pid = static_cast<pid_t>(value);
    return true;
}

bool PidFile::writePid(pid_t pid) {
    const std::string text = format("%ld\n", static_cast<long>(pid));
    if (ftruncate(fd_, 0) != 0) return false;
    return writeAll(fd_, text.data(), text.size());
}

void PidFile::remove() {
    unlink(kPidFile);
}

}  // namespace memk
