#include "files.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <cerrno>
#include <cstring>
#include "format.h"
namespace memk {
namespace {
bool fail(const std::string& path, std::string& error) {
    error = format("%s: %s", path.c_str(), strerror(errno));
    return false;
}
}
bool privateDirectory(const std::string& path, std::string& error) {
    if (mkdir(path.c_str(), 0700) != 0 && errno != EEXIST) return fail(path, error);
    Fd fd(open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    struct stat status {};
    if (fd.get() < 0 || fstat(fd.get(), &status) != 0) return fail(path, error);
    if (status.st_uid != 0) { error = path + ": directory must be root-owned"; return false; }
    if (fchmod(fd.get(), 0700) != 0) return fail(path, error);
    return true;
}
bool readRegular(const std::string& path, size_t limit, std::string& text, std::string& error) {
    Fd fd(open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    struct stat status {};
    if (fd.get() < 0 || fstat(fd.get(), &status) != 0) return fail(path, error);
    if (!S_ISREG(status.st_mode) || status.st_nlink != 1 || status.st_uid != 0) {
        error = path + ": expected root-owned regular file without links";
        return false;
    }
    text.clear();
    char buffer[8192];
    for (;;) {
        const ssize_t count = read(fd.get(), buffer, sizeof(buffer));
        if (count < 0) { if (errno == EINTR) continue; return fail(path, error); }
        if (count == 0) return true;
        if (text.size() + static_cast<size_t>(count) > limit) { error = path + ": file too large"; return false; }
        text.append(buffer, static_cast<size_t>(count));
    }
}
bool writeAtomic(const std::string& directory, const std::string& name, std::string_view text, std::string& error) {
    Fd dir(open(directory.c_str(), O_RDONLY | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC));
    if (dir.get() < 0) return fail(directory, error);
    const std::string temporary = name + ".tmp";
    // Only the daemon writes these directories. Leftover temporary files are never followed.
    if (unlinkat(dir.get(), temporary.c_str(), 0) != 0 && errno != ENOENT) return fail(temporary, error);
    Fd fd(openat(dir.get(), temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (fd.get() < 0) return fail(temporary, error);
    size_t done = 0;
    while (done < text.size()) {
        const ssize_t count = write(fd.get(), text.data() + done, text.size() - done);
        if (count <= 0) { if (count < 0 && errno == EINTR) continue; return fail(temporary, error); }
        done += static_cast<size_t>(count);
    }
    if (fsync(fd.get()) != 0 || renameat(dir.get(), temporary.c_str(), dir.get(), name.c_str()) != 0 || fsync(dir.get()) != 0)
        return fail(name, error);
    return true;
}
}  // namespace memk
