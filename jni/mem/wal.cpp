#include "wal.h"

#include <time.h>

#include "../util/format.h"
#include "regions.h"

namespace memk {
namespace {

constexpr long kRotateBytes = 8l << 20;

long long unixMillis() {
    timespec now {};
    clock_gettime(CLOCK_REALTIME, &now);
    return static_cast<long long>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

// Free text made safe for one space-separated log line.
std::string oneLine(std::string_view text) {
    std::string out;
    for (const char c : text) out.push_back(static_cast<unsigned char>(c) <= ' ' ? '_' : c);
    return out;
}

}  // namespace

bool WriteAheadLog::open(const std::string& path, std::string& error) {
    open_ = false;
    if (!file_.open(path, kRotateBytes, error)) return false;
    open_ = true;
    return true;
}

bool WriteAheadLog::intent(std::string_view actor, pid_t pid, std::string_view target, uint64_t addr, size_t len,
                           const char* interface, std::string& error) {
    if (!open_) {
        error = "the write-ahead log is not open";
        return false;
    }
    const std::string line = format("W %lld %s %d %s %s %zu %s\n", unixMillis(), oneLine(actor).c_str(),
                                    static_cast<int>(pid), target.empty() ? "-" : oneLine(target).c_str(),
                                    hex(addr).c_str(), len, interface);
    if (!file_.append(line, true, error)) {
        error = "cannot record the write before performing it: " + error;
        return false;
    }
    return true;
}

void WriteAheadLog::outcome(std::string_view actor, pid_t pid, uint64_t addr, size_t applied, std::string_view error) {
    if (!open_) return;
    const std::string line = format("R %lld %s %d %s %zu %s\n", unixMillis(), oneLine(actor).c_str(),
                                    static_cast<int>(pid), hex(addr).c_str(), applied,
                                    error.empty() ? "ok" : oneLine(error).c_str());
    std::string ignored;
    file_.append(line, false, ignored);
}

}  // namespace memk
