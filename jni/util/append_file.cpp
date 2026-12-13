#include "append_file.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>

#include "format.h"

namespace memk {
namespace {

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

AppendFile::~AppendFile() {
    if (fd_ >= 0) ::close(fd_);
}

bool AppendFile::open(const std::string& path, long rotateBytes, std::string& error) {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    const int fd = ::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        error = format("cannot open %s: %s", path.c_str(), strerror(errno));
        return false;
    }
    struct stat status {};
    if (fstat(fd, &status) != 0) {
        error = format("cannot inspect %s: %s", path.c_str(), strerror(errno));
        ::close(fd);
        return false;
    }
    fd_ = fd;
    size_ = static_cast<long>(status.st_size);
    rotateBytes_ = rotateBytes;
    path_ = path;
    return true;
}

bool AppendFile::append(std::string_view record, bool sync, std::string& error) {
    if (fd_ < 0) {
        error = "no file is open";
        return false;
    }
    if (rotateBytes_ > 0 && size_ > 0 && size_ + static_cast<long>(record.size()) > rotateBytes_) {
        ::close(fd_);
        fd_ = -1;
        rename(path_.c_str(), (path_ + ".1").c_str());
        if (!open(path_, rotateBytes_, error)) return false;
    }
    if (!writeAll(fd_, record.data(), record.size())) {
        error = format("cannot write %s: %s", path_.c_str(), strerror(errno));
        return false;
    }
    size_ += static_cast<long>(record.size());
    if (sync && fdatasync(fd_) != 0) {
        error = format("cannot flush %s: %s", path_.c_str(), strerror(errno));
        return false;
    }
    return true;
}

bool readFile(const std::string& path, size_t limit, std::string& content, std::string& error, int* err) {
    if (err != nullptr) *err = 0;
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err != nullptr) *err = errno;
        error = format("cannot open %s: %s", path.c_str(), strerror(errno));
        return false;
    }
    content.clear();
    char buffer[8192];
    for (;;) {
        const ssize_t size = ::read(fd, buffer, sizeof(buffer));
        if (size < 0) {
            if (errno == EINTR) continue;
            error = format("cannot read %s: %s", path.c_str(), strerror(errno));
            ::close(fd);
            return false;
        }
        if (size == 0) break;
        if (content.size() + static_cast<size_t>(size) > limit) {
            error = format("%s is larger than %zu bytes", path.c_str(), limit);
            ::close(fd);
            return false;
        }
        content.append(buffer, static_cast<size_t>(size));
    }
    ::close(fd);
    return true;
}

}  // namespace memk
