#include "log.h"

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>
#include <string_view>

#include "../util/append_file.h"
#include "../util/format.h"

namespace memk::log {
namespace {

std::mutex g_mutex;
AppendFile g_file;             // guarded by g_mutex
std::string g_path;            // guarded by g_mutex
bool g_mirror_stderr = false;  // guarded by g_mutex

constexpr char kTags[] = {'D', 'I', 'W', 'E'};

std::string timestamp() {
    timespec now {};
    clock_gettime(CLOCK_REALTIME, &now);
    std::tm utc {};
    gmtime_r(&now.tv_sec, &utc);
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ", utc.tm_year + 1900, utc.tm_mon + 1,
                  utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec, static_cast<long>(now.tv_nsec / 1'000'000));
    return stamp;
}

// Appends one log line. Called with g_mutex held.
void writeLocked(const std::string& line) {
    // Without an open file (never opened, open failed, or a write failed) stderr is the only sink.
    if (g_mirror_stderr || !g_file.isOpen()) {
        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fflush(stderr);
    }
    if (g_path.empty()) return;

    // A file lost after a failed write is opened again on the next line (e.g. once a full
    // disk has been freed); a failed open only drops that line.
    std::string ignored;
    if (!g_file.isOpen() && !g_file.open(g_path, kRotateBytes, ignored)) return;
    g_file.append(line, false, ignored);
}

}  // namespace

bool open(const std::string& path, std::string& error) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_path = path;
    return g_file.open(path, kRotateBytes, error);
}

void setMirrorStderr(bool enabled) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_mirror_stderr = enabled;
}

void write(Level level, std::string_view message) {
    const std::string line =
        memk::format("%s %c %.*s\n", timestamp().c_str(), kTags[static_cast<int>(level)],
                     static_cast<int>(message.size()), message.data());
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
