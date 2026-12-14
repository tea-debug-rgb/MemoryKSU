#include "activity.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include "daemon/state.h"
#include "util/files.h"
#include "util/json.h"
namespace memk::script {
namespace {
constexpr size_t kRotate = 1u << 20;
constexpr size_t kTail = 128u << 10;
constexpr size_t kResponse = 512u << 10;
const std::string kPath = std::string(kStateDir) + "/" + "activity.log";
bool ioError(std::string& error) { error = std::string("activity/history: ") + strerror(errno); return false; }
bool regular(int fd, struct stat& st, std::string& error) {
    if (fstat(fd, &st) != 0) return ioError(error);
    if (!S_ISREG(st.st_mode) || st.st_uid != 0 || st.st_nlink != 1 || (st.st_mode & 0077) != 0) {
        error = "activity/history requires root-only regular files without links"; return false;
    }
    return true;
}
// Primary API: https://pubs.opengroup.org/onlinepubs/9799919799/functions/pread.html
// Snapshot the size, read only its tail, and discard incomplete edge records.
bool tail(const std::string& path, std::deque<std::string>& lines, bool& truncated, std::string& error, size_t budget = kTail) {
    Fd fd(open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    if (fd.get() < 0) { if (errno == ENOENT) return true; return ioError(error); }
    struct stat st {};
    if (!regular(fd.get(), st, error)) return false;
    const off_t offset = st.st_size > static_cast<off_t>(budget) ? st.st_size - static_cast<off_t>(budget) : 0;
    if (offset != 0) truncated = true;
    std::string data(static_cast<size_t>(st.st_size - offset), '\0');
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t count = pread(fd.get(), data.data() + done, data.size() - done, offset + static_cast<off_t>(done));
        if (count < 0) { if (errno == EINTR) continue; return ioError(error); }
        if (count == 0) break;
        done += static_cast<size_t>(count);
    }
    data.resize(done);
    size_t at = 0;
    if (offset != 0) { const size_t end = data.find('\n'); if (end == std::string::npos) return true; at = end + 1; }
    while (at < data.size()) {
        const size_t end = data.find('\n', at);
        if (end == std::string::npos) { truncated = true; break; }
        if (end - at <= 20000) {
            if (lines.size() == 1000) { lines.pop_front(); truncated = true; }
            lines.emplace_back(data.substr(at, end - at));
        } else truncated = true;
        at = end + 1;
    }
    return true;
}
std::string hex(std::string_view text) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out; out.reserve(text.size() * 2);
    for (unsigned char c : text) { out += digits[c >> 4]; out += digits[c & 15]; }
    return out;
}
size_t utf8Length(std::string_view text, size_t i) {
    const unsigned char c = text[i];
    const size_t n = c < 0x80 ? 1 : c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
    if (n == 0 || i + n > text.size()) return 0;
    for (size_t j = 1; j < n; ++j) if ((static_cast<unsigned char>(text[i + j]) & 0xc0) != 0x80) return 0;
    if (n >= 3) {
        const unsigned char next = text[i + 1];
        if ((c == 0xe0 && next < 0xa0) || (c == 0xed && next >= 0xa0) ||
            (c == 0xf0 && next < 0x90) || (c == 0xf4 && next >= 0x90)) return 0;
    }
    return n;
}
bool unhex(std::string_view text, std::string& out) {
    if (text.size() % 2 != 0 || text.size() > 8192) return false;
    const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    out.clear(); out.reserve(text.size() / 2);
    for (size_t i = 0; i < text.size(); i += 2) {
        const int hi = digit(text[i]), lo = digit(text[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out += static_cast<char>((hi << 4) | lo);
    }
    return true;
}
}
int64_t activityMillis() {
    timespec now {}; clock_gettime(CLOCK_REALTIME, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}
bool validUtf8(std::string_view text) {
    for (size_t i = 0; i < text.size();) {
        const size_t length = utf8Length(text, i);
        if (length == 0) return false;
        i += length;
    }
    return true;
}
std::string displayText(std::string_view text, size_t limit) {
    std::string out; out.reserve(std::min(text.size(), limit));
    for (size_t i = 0; i < text.size() && out.size() < limit;) {
        const size_t n = utf8Length(text, i);
        if (n == 0) { if (out.size() + 3 > limit) break; out += "\xef\xbf\xbd"; ++i; }
        else { if (out.size() + n > limit) break; out.append(text.substr(i, n)); i += n; }
    }
    return out;
}
Activity::~Activity() { if (fd_ >= 0) close(fd_); }
bool Activity::openCurrent(std::string& error) {
    // O_NOFOLLOW rejects the final-component symlink; fstat checks ownership/type.
    // https://pubs.opengroup.org/onlinepubs/9799919799/functions/open.html
    const int fd = open(kPath.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0) return ioError(error);
    struct stat st {};
    if (!regular(fd, st, error)) { close(fd); return false; }
    if (st.st_size > static_cast<off_t>(kRotate)) { close(fd); error = "activity journal exceeds 1 MiB rotation bound"; return false; }
    fd_ = fd; bytes_ = static_cast<size_t>(st.st_size);
    return true;
}
bool Activity::init(std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!privateDirectory(kStateDir, error)) return false;
    std::deque<std::string> lines;
    if (!tail(kPath + ".1", lines, truncated_, error, kRotate) || !tail(kPath, lines, truncated_, error, kRotate)) return false;
    bool incomplete = false;
    {
        Fd current(open(kPath.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
        if (current.get() < 0 && errno != ENOENT) return ioError(error);
        if (current.get() >= 0) {
            struct stat st {};
            if (!regular(current.get(), st, error)) return false;
            if (st.st_size > 0) {
                char last = '\0';
                ssize_t count;
                do { count = pread(current.get(), &last, 1, st.st_size - 1); } while (count < 0 && errno == EINTR);
                if (count != 1) {
                    if (count < 0) return ioError(error);
                    error = "activity journal changed while reading its final record"; return false;
                }
                incomplete = last != '\n';
            }
        }
    }
    for (const auto& line : lines) {
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1),
                     c = b == std::string::npos ? b : line.find('\t', b + 1);
        if (a == std::string::npos || b == std::string::npos || c == std::string::npos) { truncated_ = true; continue; }
        Event event {};
        const auto parsed = std::from_chars(line.data(), line.data() + a, event.time);
        if (parsed.ec != std::errc{} || parsed.ptr != line.data() + a || event.time < 0 ||
            !unhex(std::string_view(line).substr(a + 1, b - a - 1), event.kind) || event.kind.empty() ||
            !unhex(std::string_view(line).substr(b + 1, c - b - 1), event.script) ||
            !unhex(std::string_view(line).substr(c + 1), event.detail)) { truncated_ = true; continue; }
        event.kind = displayText(event.kind, 64); event.script = displayText(event.script, 64); event.detail = displayText(event.detail);
        if (events_.size() == 500) { events_.pop_front(); truncated_ = true; }
        events_.push_back(std::move(event));
    }
    if (!openCurrent(error)) return false;
    // A crash may leave a partial final record. Separate it before future appends, so
    // the next durable event is independently recoverable without rewriting history.
    if (incomplete && bytes_ < kRotate) {
        ssize_t count;
        do { count = write(fd_, "\n", 1); } while (count < 0 && errno == EINTR);
        if (count != 1) {
            if (count < 0) return ioError(error);
            error = "cannot separate the incomplete activity record"; return false;
        }
        ++bytes_;
    }
    Fd directory(open(kStateDir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (fsync(fd_) != 0 || directory.get() < 0 || fsync(directory.get()) != 0) return ioError(error);
    return true;
}
bool Activity::record(std::string_view kind, std::string_view script, std::string_view detail, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!fault_.empty()) { error = fault_; return false; }
    Event event {activityMillis(), displayText(kind, 64), displayText(script, 64), displayText(detail)};
    const std::string line = std::to_string(event.time) + '\t' + hex(event.kind) + '\t' + hex(event.script) + '\t' + hex(event.detail) + '\n';
    const auto failed = [&] { fault_ = error; return false; };
    if (fd_ < 0) { error = "activity journal is not initialized"; return failed(); }
    if (bytes_ > 0 && bytes_ + line.size() > kRotate) {
        // renameat never follows the destination symlink; sync the directory after rotation.
        // https://pubs.opengroup.org/onlinepubs/9799919799/functions/rename.html
        Fd directory(open(kStateDir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (directory.get() < 0 || renameat(directory.get(), "activity.log", directory.get(), "activity.log.1") != 0) { ioError(error); return failed(); }
        close(fd_); fd_ = -1;
        if (!openCurrent(error) || fsync(directory.get()) != 0) { if (error.empty()) ioError(error); return failed(); }
        truncated_ = true;
    }
    size_t done = 0;
    while (done < line.size()) {
        const ssize_t count = write(fd_, line.data() + done, line.size() - done);
        if (count <= 0) { if (count < 0 && errno == EINTR) continue; ioError(error); return failed(); }
        done += static_cast<size_t>(count);
    }
    if (fsync(fd_) != 0) { ioError(error); return failed(); }
    bytes_ += line.size();
    if (events_.size() == 500) { events_.pop_front(); truncated_ = true; }
    events_.push_back(std::move(event));
    return true;
}
bool Activity::history(size_t limit, std::string& json, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!fault_.empty()) { error = fault_; return false; }
    bool truncated = truncated_ || events_.size() > limit;
    json = "{\"events\":[";
    size_t count = 0;
    for (auto it = events_.rbegin(); it != events_.rend() && count < limit; ++it) {
        const std::string event = "{\"time\":" + std::to_string(it->time) + ",\"kind\":" + jsonString(it->kind) +
            ",\"script\":" + jsonString(it->script) + ",\"detail\":" + jsonString(it->detail) + "}";
        if (json.size() + event.size() > kResponse / 2) { truncated = true; break; }
        if (count++) json += ',';
        json += event;
    }
    std::deque<std::string> writes;
    if (!tail(std::string(kWriteAheadLog) + ".1", writes, truncated, error) || !tail(kWriteAheadLog, writes, truncated, error)) return false;
    json += "],\"writes\":["; count = 0;
    for (auto it = writes.rbegin(); it != writes.rend(); ++it) {
        if (count == limit) { truncated = true; break; }
        const std::string line = jsonString(displayText(*it));
        if (json.size() + line.size() + 32 > kResponse) { truncated = true; break; }
        if (count++) json += ',';
        json += line;
    }
    json += std::string("],\"truncated\":") + (truncated ? "true}" : "false}");
    return true;
}
}
