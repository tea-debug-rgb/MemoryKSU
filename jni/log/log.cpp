#include "log.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>
#include <string_view>

#include "../util/format.h"

namespace memk::log {
namespace {

std::mutex g_mutex;
FILE* g_file = nullptr;  // guarded by g_mutex
long g_size = 0;         // bytes in the file since it was (re)opened; guarded by g_mutex
std::string g_path;      // guarded by g_mutex
bool g_mirror_stderr = false;

constexpr char kTags[] = {'D', 'I', 'W', 'E'};

// Appends one log line. Called with g_mutex held.
void writeLocked(const std::string& line) {
    // Without an open file (never opened, open failed, or a write failed) stderr is the only sink.
    if (g_mirror_stderr || g_file == nullptr) {
        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fflush(stderr);
    }
    if (g_path.empty()) return;

    if (g_file != nullptr && g_size + static_cast<long>(line.size()) > kRotateBytes) {
        std::fclose(g_file);
        g_file = nullptr;
        rename(g_path.c_str(), (g_path + ".1").c_str());
    }
    // A file lost after a failed write is opened again on the next line (e.g. once a full disk
    // has been freed); a failed open only drops that line.
    if (g_file == nullptr) {
        const int fd = ::open(g_path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0) return;
        FILE* file = fdopen(fd, "a");
        if (file == nullptr) {
            ::close(fd);
            return;
        }
        struct stat status {};
        g_size = fstat(fd, &status) == 0 ? static_cast<long>(status.st_size) : 0;
        g_file = file;
    }
    if (std::fwrite(line.data(), 1, line.size(), g_file) == line.size()) {
        g_size += static_cast<long>(line.size());
    } else {
        std::fclose(g_file);
        g_file = nullptr;
    }
}

}  // namespace

bool open(const std::string& path, std::string& error) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file != nullptr) {
        std::fclose(g_file);
        g_file = nullptr;
    }
    g_path = path;

    const int fd = ::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        error = memk::format("cannot open %s: %s", path.c_str(), strerror(errno));
        return false;
    }
    FILE* file = fdopen(fd, "a");
    if (file == nullptr) {
        error = memk::format("cannot open %s: %s", path.c_str(), strerror(errno));
        ::close(fd);
        return false;
    }
    struct stat status {};
    g_size = fstat(fd, &status) == 0 ? static_cast<long>(status.st_size) : 0;
    g_file = file;
    return true;
}

void setMirrorStderr(bool enabled) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_mirror_stderr = enabled;
}

void write(Level level, std::string_view message) {
    timespec now {};
    clock_gettime(CLOCK_REALTIME, &now);
    std::tm utc {};
    gmtime_r(&now.tv_sec, &utc);
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ", utc.tm_year + 1900, utc.tm_mon + 1,
                  utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec, static_cast<long>(now.tv_nsec / 1'000'000));

    const std::string line =
        memk::format("%s %c %.*s\n", stamp, kTags[static_cast<int>(level)], static_cast<int>(message.size()),
                     message.data());
    std::lock_guard<std::mutex> lock(g_mutex);
    writeLocked(line);
}

void logf(Level level, const char* fmt, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, fmt);
    const int size = std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    if (size < 0) {
        write(level, "<log message: invalid format>");
        return;
    }
    // Longer messages are truncated to the buffer (the compiler-checked formats in the daemon
    // never get near that).
    const size_t length = static_cast<size_t>(size) < sizeof(buffer) ? static_cast<size_t>(size) : sizeof(buffer) - 1;
    write(level, std::string_view(buffer, length));
}

}  // namespace memk::log
