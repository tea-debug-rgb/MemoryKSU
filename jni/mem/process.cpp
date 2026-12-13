#include "process.h"

#include <dirent.h>
#include <unistd.h>

#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <system_error>

#include "../util/append_file.h"
#include "../util/format.h"

namespace memk {
namespace {

// Written by the framework's package manager (Settings.java): one line per package,
// "<package> <uid> <debuggable> <data dir> <seinfo> <gids> ...". Readable by root only.
constexpr const char* kPackageList = "/data/system/packages.list";
constexpr size_t kPackageListLimit = 8u << 20;
constexpr size_t kCmdlineLimit = 256u << 10;
constexpr size_t kStatusLimit = 64u << 10;

std::mutex g_packagesMutex;
std::string g_packages;          // guarded by g_packagesMutex
off_t g_packagesSize = -1;       // guarded by g_packagesMutex
time_t g_packagesMtime = -1;     // guarded by g_packagesMutex

// The package list only changes when apps are installed or removed, so it is re-read when
// its size or modification time changes. The returned view is valid until the next call.
std::string_view cachedPackages() {
    std::lock_guard<std::mutex> lock(g_packagesMutex);
    struct stat status {};
    if (stat(kPackageList, &status) != 0) {
        g_packages.clear();
        g_packagesSize = -1;
        return g_packages;
    }
    if (status.st_size == g_packagesSize && status.st_mtime == g_packagesMtime) return g_packages;
    std::string loaded;
    std::string ignored;
    if (readFile(kPackageList, kPackageListLimit, loaded, ignored)) {
        g_packages.swap(loaded);
        g_packagesSize = status.st_size;
        g_packagesMtime = status.st_mtime;
    }
    return g_packages;
}

std::string procPath(pid_t pid, const char* leaf) {
    return format("/proc/%d/%s", static_cast<int>(pid), leaf);
}

// The uid the package list assigns to `package`, when it is installed.
std::optional<uid_t> packageUid(std::string_view packages, std::string_view package) {
    size_t position = 0;
    while (position < packages.size()) {
        const size_t lineEnd = packages.find('\n', position);
        const size_t length = (lineEnd == std::string_view::npos ? packages.size() : lineEnd) - position;
        const std::string_view line = packages.substr(position, length);
        position = lineEnd == std::string_view::npos ? packages.size() : lineEnd + 1;

        const size_t space = line.find(' ');
        if (space == std::string_view::npos || line.substr(0, space) != package) continue;
        const std::string_view uidText = line.substr(space + 1);
        unsigned long value = 0;
        const auto parsed = std::from_chars(uidText.data(), uidText.data() + uidText.size(), value);
        if (parsed.ec != std::errc{}) return std::nullopt;
        return static_cast<uid_t>(value);
    }
    return std::nullopt;
}

// Text without the trailing NUL and white space that proc entries often carry.
std::string trimmed(const std::string& text) {
    size_t end = text.size();
    while (end > 0 && static_cast<unsigned char>(text[end - 1]) <= ' ') --end;
    return text.substr(0, end);
}

// Parses a "<key>:   <number>" line of /proc/<pid>/status into `value`.
bool statusNumber(std::string_view line, std::string_view key, unsigned long& value) {
    if (!line.starts_with(key)) return false;
    const size_t start = line.find_first_not_of(" \t", key.size());
    if (start == std::string_view::npos) return false;
    const std::string_view field = line.substr(start);
    return std::from_chars(field.data(), field.data() + field.size(), value).ec == std::errc{};
}

bool identifyWith(pid_t pid, std::string_view packages, ProcessInfo& info, std::string& error) {
    info = ProcessInfo {};
    info.pid = pid;

    std::string cmdline;
    int err = 0;
    if (!readFile(procPath(pid, "cmdline"), kCmdlineLimit, cmdline, error, &err)) {
        if (err == ENOENT || err == ESRCH) error = format("process %d does not exist", static_cast<int>(pid));
        return false;
    }
    if (cmdline.empty()) {
        error = format("process %d has no command line (kernel thread or zombie)", static_cast<int>(pid));
        return false;
    }
    info.name = std::string(std::string_view(cmdline).substr(0, cmdline.find('\0')));

    TaskStatus status;
    if (!readTaskStatus(pid, status, error)) return false;
    info.uid = status.uid;
    info.context = processContext(pid);

    // A process can rewrite its own command line, so the name alone proves nothing: it is
    // only an app's process when the package list knows the name and assigns it this uid.
    const std::string package = packageNameOf(info.name);
    if (!package.empty()) {
        const std::optional<uid_t> expected = packageUid(packages, package);
        if (expected.has_value() && *expected == info.uid) info.package = package;
    }
    return true;
}

}  // namespace

std::string packageNameOf(std::string_view name) {
    return std::string(name.substr(0, name.find(':')));
}

bool readTaskStatus(pid_t pid, TaskStatus& status, std::string& error) {
    std::string text;
    if (!readFile(procPath(pid, "status"), kStatusLimit, text, error)) return false;
    status = TaskStatus {};

    size_t position = 0;
    while (position < text.size()) {
        const size_t lineEnd = text.find('\n', position);
        const size_t length = (lineEnd == std::string::npos ? text.size() : lineEnd) - position;
        const std::string_view line = std::string_view(text).substr(position, length);
        position = lineEnd == std::string::npos ? text.size() : lineEnd + 1;

        // The key includes its colon, so "Uid:" cannot match "Gid:" or a longer key.
        unsigned long number = 0;
        if (line.size() > 6 && line.starts_with("State:")) {
            const size_t start = line.find_first_not_of(" \t", 6);
            if (start != std::string_view::npos) status.state = line[start];
        } else if (statusNumber(line, "TracerPid:", number)) {
            status.tracerPid = static_cast<pid_t>(number);
        } else if (statusNumber(line, "Uid:", number)) {
            status.uid = static_cast<uid_t>(number);
        }
    }
    return true;
}

std::string processContext(pid_t pid) {
    std::string context;
    std::string ignored;
    readFile(procPath(pid, "attr/current"), 256, context, ignored);
    return trimmed(context);
}

bool identifyProcess(pid_t pid, ProcessInfo& info, std::string& error) {
    const std::string packages(cachedPackages());
    return identifyWith(pid, packages, info, error);
}

bool listProcesses(std::vector<ProcessInfo>& processes, std::string& error) {
    const std::string packages(cachedPackages());
    std::string ignored;

    DIR* directory = opendir("/proc");
    if (directory == nullptr) {
        error = format("cannot read /proc: %s", strerror(errno));
        return false;
    }
    processes.clear();
    ProcessInfo info;
    while (const dirent* entry = readdir(directory)) {
        const std::string_view name = entry->d_name;
        int pid = 0;
        if (std::from_chars(name.data(), name.data() + name.size(), pid).ec != std::errc{} || pid <= 0) continue;
        // Kernel threads, zombies and processes that exited meanwhile are simply skipped.
        if (identifyWith(pid, packages, info, ignored)) processes.push_back(info);
    }
    closedir(directory);
    std::sort(processes.begin(), processes.end(), [](const ProcessInfo& a, const ProcessInfo& b) { return a.pid < b.pid; });
    return true;
}

}  // namespace memk
