#include "process.h"

#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <system_error>
#include <utility>

#include "../util/append_file.h"
#include "../util/format.h"

namespace memk {
namespace {

constexpr const char* kPackageList = "/data/system/packages.list";
constexpr size_t kPackageListLimit = 8u << 20;
constexpr size_t kCmdlineLimit = 256u << 10;
constexpr size_t kStatusLimit = 64u << 10;
constexpr uid_t kFirstOtherUserUid = 100000;

std::mutex g_packagesMutex;
std::shared_ptr<const std::string> g_packages;
struct stat g_packagesStat {};

bool sameFile(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size &&
           a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec &&
           a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}

// Immutable snapshots remain alive after the lock is released; discovery never copies the
// entire package database and a concurrent refresh cannot invalidate a reader's view.
std::shared_ptr<const std::string> cachedPackages() {
    std::lock_guard<std::mutex> lock(g_packagesMutex);
    struct stat before {};
    if (stat(kPackageList, &before) != 0) {
        g_packages.reset();
        return {};
    }
    if (g_packages && sameFile(before, g_packagesStat)) return g_packages;
    std::string loaded, ignored;
    struct stat after {};
    if (!readFile(kPackageList, kPackageListLimit, loaded, ignored) ||
        stat(kPackageList, &after) != 0 || !sameFile(before, after)) {
        g_packages.reset();
        return {};
    }
    g_packages = std::make_shared<const std::string>(std::move(loaded));
    g_packagesStat = after;
    return g_packages;
}

std::string procPath(pid_t pid, const char* leaf) {
    return format("/proc/%d/%s", static_cast<int>(pid), leaf);
}

std::string_view token(std::string_view& text) {
    const size_t start = text.find_first_not_of(" \t\r\n");
    if (start == std::string_view::npos) {
        text = {};
        return {};
    }
    text.remove_prefix(start);
    const size_t end = text.find_first_of(" \t\r\n");
    const std::string_view result = text.substr(0, end);
    text.remove_prefix(result.size());
    return result;
}

template <typename T>
bool number(std::string_view text, T& value) {
    if (text.empty()) return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

std::optional<uid_t> packageUid(std::string_view packages, std::string_view package) {
    while (!packages.empty()) {
        const size_t end = packages.find('\n');
        std::string_view line = packages.substr(0, end);
        packages.remove_prefix(end == std::string_view::npos ? packages.size() : end + 1);
        if (token(line) != package) continue;
        uid_t uid = 0;
        if (!number(token(line), uid) || uid >= kFirstOtherUserUid) return std::nullopt;
        return uid;
    }
    return std::nullopt;
}

std::string trimmed(const std::string& text) {
    size_t end = text.size();
    while (end > 0 && static_cast<unsigned char>(text[end - 1]) <= ' ') --end;
    return text.substr(0, end);
}

bool readStartTime(pid_t pid, uint64_t& startTime, std::string& error) {
    std::string text;
    if (!readFile(procPath(pid, "stat"), kStatusLimit, text, error)) return false;
    // comm (field 2) is parenthesized and can itself contain spaces and ')'. All
    // subsequent fields are numeric except state, so the final ')' closes comm.
    // https://man7.org/linux/man-pages/man5/proc_pid_stat.5.html (field 22)
    const size_t open = text.find('('), close = text.rfind(')');
    pid_t statPid = 0;
    std::string_view prefix = std::string_view(text).substr(0, open);
    if (open == std::string::npos || close == std::string::npos || close <= open ||
        !number(token(prefix), statPid) || !token(prefix).empty() || statPid != pid ||
        close + 1 >= text.size() || text[close + 1] != ' ') {
        error = "malformed /proc/pid/stat";
        return false;
    }
    std::string_view fields = std::string_view(text).substr(close + 1);
    for (unsigned field = 3; field <= 22; ++field) {
        const std::string_view value = token(fields);
        if (value.empty() || (field == 3 && value.size() != 1) ||
            (field == 22 && !number(value, startTime))) {
            error = "malformed /proc/pid/stat starttime";
            return false;
        }
    }
    return true;
}

bool identifyWith(pid_t pid, std::string_view packages, ProcessInfo& info, std::string& error) {
    info = ProcessInfo {};
    if (pid <= 0) {
        error = "pid must be positive";
        return false;
    }
    ProcessInfo found;
    found.pid = pid;
    if (!readStartTime(pid, found.startTime, error)) return false;
    std::string cmdline;
    int err = 0;
    if (!readFile(procPath(pid, "cmdline"), kCmdlineLimit, cmdline, error, &err)) {
        if (err == ENOENT || err == ESRCH) error = format("process %d does not exist", static_cast<int>(pid));
        return false;
    }
    const size_t nameEnd = cmdline.find('\0');
    if (cmdline.empty() || nameEnd == 0) {
        error = format("process %d has no command line (kernel thread or zombie)", static_cast<int>(pid));
        return false;
    }
    found.name = cmdline.substr(0, nameEnd);
    TaskStatus status;
    if (!readTaskStatus(pid, status, error)) return false;
    if (status.state == 'Z' || status.state == 'X' || status.state == 'x') {
        error = "process is a zombie or dead";
        return false;
    }
    found.uid = status.uid;
    found.context = processContext(pid);
    const std::string package = packageNameOf(found.name);
    if (!package.empty() && found.uid < kFirstOtherUserUid) {
        const auto expected = packageUid(packages, package);
        if (expected && *expected == found.uid) found.package = package;
    }
    uint64_t after = 0;
    if (!readStartTime(pid, after, error)) return false;
    if (after != found.startTime) {
        error = "process changed during identity lookup";
        return false;
    }
    info = std::move(found);
    return true;
}

}  // namespace

std::string packageNameOf(std::string_view name) {
    return std::string(name.substr(0, name.find(':')));
}

bool readTaskStatus(pid_t pid, TaskStatus& status, std::string& error) {
    status = TaskStatus {};
    if (pid <= 0) {
        error = "pid must be positive";
        return false;
    }
    std::string text;
    if (!readFile(procPath(pid, "status"), kStatusLimit, text, error)) return false;
    TaskStatus parsed;
    bool stateSeen = false, tracerSeen = false, uidSeen = false;
    std::string_view lines = text;
    // https://man7.org/linux/man-pages/man5/proc_pid_status.5.html
    while (!lines.empty()) {
        const size_t end = lines.find('\n');
        std::string_view line = lines.substr(0, end);
        lines.remove_prefix(end == std::string_view::npos ? lines.size() : end + 1);
        bool valid = true;
        if (line.starts_with("State:")) {
            line.remove_prefix(6);
            const auto state = token(line);
            valid = !stateSeen && state.size() == 1 &&
                    std::string_view("RSDTtZXxKWPI").find(state.front()) != std::string_view::npos;
            if (valid) parsed.state = state.front();
            stateSeen = true;
        } else if (line.starts_with("TracerPid:")) {
            line.remove_prefix(10);
            valid = !tracerSeen && number(token(line), parsed.tracerPid) && parsed.tracerPid >= 0 && token(line).empty();
            tracerSeen = true;
        } else if (line.starts_with("Uid:")) {
            line.remove_prefix(4);
            valid = !uidSeen;
            for (unsigned i = 0; i < 4; ++i) {
                uid_t uid = 0;
                if (!number(token(line), uid)) valid = false;
                if (i == 0) parsed.uid = uid;
            }
            valid = valid && token(line).empty();
            uidSeen = true;
        }
        if (!valid) {
            error = "malformed /proc/pid/status identity fields";
            return false;
        }
    }
    if (!stateSeen || !tracerSeen || !uidSeen) {
        error = "missing /proc/pid/status identity fields";
        return false;
    }
    status = parsed;
    return true;
}

std::string processContext(pid_t pid) {
    std::string context, ignored;
    readFile(procPath(pid, "attr/current"), 256, context, ignored);
    return trimmed(context);
}

bool identifyProcess(pid_t pid, ProcessInfo& info, std::string& error) {
    const auto packages = cachedPackages();
    return identifyWith(pid, packages ? std::string_view(*packages) : std::string_view{}, info, error);
}

bool listProcesses(std::vector<ProcessInfo>& processes, std::string& error) {
    const auto packages = cachedPackages();
    std::string ignored;
    std::unique_ptr<DIR, decltype(&closedir)> directory(opendir("/proc"), closedir);
    if (!directory) {
        error = format("cannot read /proc: %s", strerror(errno));
        return false;
    }
    processes.clear();
    for (;;) {
        errno = 0;
        const dirent* entry = readdir(directory.get());
        if (!entry) {
            if (errno != 0) {
                error = format("cannot enumerate /proc: %s", strerror(errno));
                return false;
            }
            break;
        }
        pid_t pid = 0;
        if (!number(std::string_view(entry->d_name), pid) || pid <= 0) continue;
        ProcessInfo info;
        if (identifyWith(pid, packages ? std::string_view(*packages) : std::string_view{}, info, ignored))
            processes.push_back(std::move(info));
    }
    std::sort(processes.begin(), processes.end(), [](const ProcessInfo& a, const ProcessInfo& b) { return a.pid < b.pid; });
    return true;
}

}  // namespace memk
