#include "store.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <set>
#include <string_view>
#include <utility>

#include "../script/manifest.h"
#include "../util/format.h"

namespace memk::perms {
namespace {

constexpr const char* kGrantsFile = "grants.conf";
constexpr size_t kGrantsLimit = 1u << 20;
std::atomic<unsigned long long> temporarySequence {0};

// POSIX descriptor-relative operations keep every path component free of symlinks:
// https://pubs.opengroup.org/onlinepubs/9799919799/functions/open.html
// Atomic replacement and file + directory durability:
// https://pubs.opengroup.org/onlinepubs/9799919799/functions/rename.html
// https://pubs.opengroup.org/onlinepubs/9799919799/functions/fsync.html
class Descriptor {
public:
    explicit Descriptor(int fd = -1) : fd_(fd) {}
    ~Descriptor() { if (fd_ >= 0) ::close(fd_); }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    int get() const { return fd_; }
    void reset(int fd) {
        if (fd_ >= 0) ::close(fd_);
        fd_ = fd;
    }
    int release() {
        const int fd = fd_;
        fd_ = -1;
        return fd;
    }
private:
    int fd_;
};

bool systemError(const char* operation, std::string& error) {
    const int saved = errno;
    error = format("permission store: %s: %s", operation, std::strerror(saved));
    return false;
}

bool secureDirectory(int fd, std::string& error) {
    struct stat status {};
    if (::fstat(fd, &status) != 0) return systemError("inspect directory", error);
    if (!S_ISDIR(status.st_mode) || status.st_uid != 0 || (status.st_mode & 0022) != 0) {
        error = "permission store: sandbox and state directories must be root-owned and not writable by group or others";
        return false;
    }
    return true;
}

bool openStateDirectory(Descriptor& directory, std::string& error) {
    directory.reset(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    if (directory.get() < 0) return systemError("open root directory", error);
    unsigned depth = 0;
    for (const char* component : {"data", "adb", "memoryksu", "state"}) {
        const int next = ::openat(directory.get(), component, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (next < 0) return systemError("open /data/adb/memoryksu/state without symlinks", error);
        directory.reset(next);
        // /data is platform-owned; the module's own directories must be protected.
        if (++depth >= 3 && !secureDirectory(directory.get(), error)) return false;
    }
    return true;
}

bool secureFile(const struct stat& status, std::string& error) {
    if (!S_ISREG(status.st_mode) || status.st_uid != 0 || (status.st_mode & 07777) != 0600 || status.st_nlink != 1) {
        error = "permission store: grants.conf must be a root-owned regular file with mode 0600 and one link";
        return false;
    }
    if (status.st_size < 0 || static_cast<unsigned long long>(status.st_size) > kGrantsLimit) {
        error = "permission store exceeds 1 MiB";
        return false;
    }
    return true;
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    return text;
}

struct Fields {
    std::array<std::string_view, 3> values {};
    size_t count = 0;
};

// No valid record has more than three fields. Count a fourth without allocating.
Fields words(std::string_view text) {
    Fields result;
    while (!(text = trim(text)).empty()) {
        if (result.count == result.values.size()) {
            ++result.count;
            break;
        }
        const size_t space = text.find(' ');
        result.values[result.count++] = text.substr(0, space);
        if (space == std::string_view::npos) break;
        text.remove_prefix(space + 1);
    }
    return result;
}

bool parseBits(std::string_view value, bool capabilities, unsigned& result) {
    result = 0;
    while (!value.empty()) {
        const size_t comma = value.find(',');
        const std::string_view word = value.substr(0, comma);
        unsigned bit = 0;
        if (capabilities) {
            if (!script::capabilityFromName(word, bit)) return false;
        } else if (word == "read") {
            bit = 1u;
        } else if (word == "write") {
            bit = 2u;
        } else {
            return false;
        }
        if ((result & bit) != 0) return false;
        result |= bit;
        if (comma == std::string_view::npos) return true;
        value.remove_prefix(comma + 1);
    }
    return false;  // Empty value or trailing comma.
}

bool parseStore(std::string_view text, std::map<std::string, ScriptGrants>& entries, std::string& error) {
    for (const unsigned char c : text) {
        if (c != '\n' && (c < 0x20 || c > 0x7e)) {
            error = "permission store must contain only printable ASCII and LF line separators";
            return false;
        }
    }
    std::set<std::string> statusSeen;
    std::set<std::string> capabilitiesSeen;
    size_t position = 0;
    size_t lineNumber = 0;
    while (position < text.size()) {
        const size_t end = text.find('\n', position);
        const std::string_view line = trim(text.substr(position, (end == std::string_view::npos ? text.size() : end) - position));
        position = end == std::string_view::npos ? text.size() : end + 1;
        ++lineNumber;
        if (line.empty() || line.front() == '#') continue;
        const auto fail = [&](const char* message) {
            error = format("permission store line %zu: %s", lineNumber, message);
            return false;
        };
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) return fail("expected key = value");
        const std::string_view key = trim(line.substr(0, equals));
        const auto fields = words(line.substr(equals + 1));
        if (fields.count == 0 || !script::validScriptName(fields.values[0])) return fail("invalid or missing script name");
        const std::string name(fields.values[0]);
        if (key == "enabled" || key == "disabled") {
            if (fields.count != 1) return fail("malformed enabled/disabled declaration");
            if (!statusSeen.insert(name).second) return fail("duplicate enabled/disabled declaration");
            entries[name].enabled = key == "enabled";
        } else if (key == "package") {
            if (fields.count != 3 || !script::validPackageName(fields.values[1])) return fail("malformed package declaration");
            unsigned bits = 0;
            if (!parseBits(fields.values[2], false, bits)) return fail("invalid or duplicate read/write permission");
            if (!entries[name].packages.emplace(std::string(fields.values[1]), bits).second) return fail("duplicate package declaration");
        } else if (key == "capability") {
            if (fields.count != 2) return fail("malformed capability declaration");
            unsigned bits = 0;
            if (!parseBits(fields.values[1], true, bits)) return fail("invalid or duplicate capability");
            if (!capabilitiesSeen.insert(name).second) return fail("duplicate capability declaration");
            entries[name].capabilities = bits;
        } else {
            return fail("unknown store key");
        }
    }
    for (const auto& entry : entries) {
        if (statusSeen.count(entry.first) == 0) {
            error = "permission store: missing enabled/disabled declaration for " + entry.first;
            return false;
        }
    }
    return true;
}

bool validGrants(const std::string& name, const ScriptGrants& grants, std::string& error) {
    if (!script::validScriptName(name)) {
        error = "permission store: invalid script name";
        return false;
    }
    if ((grants.capabilities & ~script::kAllCapabilities) != 0) {
        error = "permission store: unknown capability bits";
        return false;
    }
    for (const auto& item : grants.packages) {
        if (!script::validPackageName(item.first) || item.second == 0 || (item.second & ~3u) != 0) {
            error = "permission store: invalid package name or permission bits";
            return false;
        }
    }
    return true;
}

bool serialize(const std::map<std::string, ScriptGrants>& entries, std::string& text, std::string& error) {
    text = "# MemoryKSU approvals; only the daemon may write this file.\n";
    for (const auto& [name, grants] : entries) {
        text += grants.enabled ? "enabled = " : "disabled = ";
        text += name;
        text += '\n';
        if (grants.capabilities != 0) {
            text += "capability = ";
            text += name;
            text += ' ';
            bool first = true;
            for (const unsigned bit : {1u, 2u, 4u, 8u, 16u}) {
                if ((grants.capabilities & bit) == 0) continue;
                if (!first) text += ',';
                text += script::capabilityName(bit);
                first = false;
            }
            text += '\n';
        }
        if (text.size() > kGrantsLimit) {
            error = "permission store exceeds 1 MiB";
            return false;
        }
        for (const auto& [package, bits] : grants.packages) {
            text += "package = ";
            text += name;
            text += ' ';
            text += package;
            text += bits == 3 ? " read,write\n" : bits == 1 ? " read\n" : " write\n";
            if (text.size() > kGrantsLimit) {
                error = "permission store exceeds 1 MiB";
                return false;
            }
        }
    }
    return true;
}

bool syncFile(int fd, std::string& error, const char* operation) {
    while (::fsync(fd) != 0) {
        if (errno != EINTR) return systemError(operation, error);
    }
    return true;
}

}  // namespace

bool Store::load(std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    error.clear();
    grants_.clear();
    loaded_ = false;
    Descriptor directory;
    if (!openStateDirectory(directory, error)) return false;
    Descriptor file(::openat(directory.get(), kGrantsFile, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (file.get() < 0) {
        if (errno != ENOENT) return systemError("open grants.conf", error);
        loaded_ = true;
        return true;
    }
    struct stat status {};
    if (::fstat(file.get(), &status) != 0) return systemError("inspect grants.conf", error);
    if (!secureFile(status, error)) return false;
    std::string text;
    text.reserve(static_cast<size_t>(status.st_size));
    char buffer[4096];
    for (;;) {
        const ssize_t count = ::read(file.get(), buffer, sizeof(buffer));
        if (count < 0) {
            if (errno == EINTR) continue;
            return systemError("read grants.conf", error);
        }
        if (count == 0) break;
        if (static_cast<size_t>(count) > kGrantsLimit - text.size()) {
            error = "permission store exceeds 1 MiB";
            return false;
        }
        text.append(buffer, static_cast<size_t>(count));
    }
    std::map<std::string, ScriptGrants> parsed;
    if (!parseStore(text, parsed, error)) return false;
    grants_.swap(parsed);
    loaded_ = true;
    return true;
}

bool Store::saveUnlocked(std::string& error) const {
    std::string text;
    if (!serialize(grants_, text, error)) return false;
    Descriptor directory;
    if (!openStateDirectory(directory, error)) return false;
    struct stat existing {};
    if (::fstatat(directory.get(), kGrantsFile, &existing, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!secureFile(existing, error)) return false;
    } else if (errno != ENOENT) {
        return systemError("inspect grants.conf before replacement", error);
    }

    Descriptor temporary;
    std::string temporaryName;
    // O_EXCL never follows a pre-existing symlink; stale crash files only consume a name.
    for (;;) {
        temporaryName = ".grants." + std::to_string(temporarySequence.fetch_add(1, std::memory_order_relaxed)) + ".tmp";
        const int fd = ::openat(directory.get(), temporaryName.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd >= 0) {
            temporary.reset(fd);
            break;
        }
        if (errno != EEXIST) return systemError("create temporary grants file", error);
    }
    const auto discard = [&]() {
        ::unlinkat(directory.get(), temporaryName.c_str(), 0);
        return false;
    };
    if (::fchmod(temporary.get(), 0600) != 0) {
        systemError("set temporary grants mode", error);
        return discard();
    }
    struct stat status {};
    if (::fstat(temporary.get(), &status) != 0) {
        systemError("inspect temporary grants file", error);
        return discard();
    }
    if (!secureFile(status, error)) return discard();
    size_t written = 0;
    while (written < text.size()) {
        const ssize_t count = ::write(temporary.get(), text.data() + written, text.size() - written);
        if (count <= 0) {
            if (count < 0 && errno == EINTR) continue;
            if (count == 0) errno = EIO;
            systemError("write temporary grants file", error);
            return discard();
        }
        written += static_cast<size_t>(count);
    }
    if (!syncFile(temporary.get(), error, "fsync temporary grants file")) return discard();
    // Linux closes the descriptor even on a reported close failure; never retry close.
    if (::close(temporary.release()) != 0) {
        systemError("close temporary grants file", error);
        return discard();
    }
    if (::renameat(directory.get(), temporaryName.c_str(), directory.get(), kGrantsFile) != 0) {
        systemError("replace grants.conf", error);
        return discard();
    }
    if (!syncFile(directory.get(), error, "fsync state directory")) {
        // The atomic rename happened, but durability is unknown. The caller rolls back
        // memory and must report this failure; never claim an approval was committed.
        error += "; disk replacement occurred but its durability is unknown";
        return false;
    }
    return true;
}

ScriptGrants Store::grants(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = grants_.find(name);
    return found == grants_.end() ? ScriptGrants {} : found->second;
}

bool Store::setGrants(const std::string& name, const ScriptGrants& grants, std::string& error) {
    error.clear();
    if (!validGrants(name, grants, error)) return false;
    // Allocate the replacement node before removing the old one; rollback never allocates.
    std::map<std::string, ScriptGrants> replacement;
    replacement.emplace(name, grants);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!loaded_) {
        error = "permission store must be loaded successfully before changing grants";
        return false;
    }
    auto previous = grants_.extract(name);
    grants_.insert(replacement.extract(replacement.begin()));
    if (saveUnlocked(error)) return true;
    grants_.erase(name);
    if (!previous.empty()) grants_.insert(std::move(previous));
    return false;
}

bool Store::remove(const std::string& name, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    error.clear();
    if (!script::validScriptName(name)) {
        error = "permission store: invalid script name";
        return false;
    }
    if (!loaded_) {
        error = "permission store must be loaded successfully before removing grants";
        return false;
    }
    auto previous = grants_.extract(name);
    if (previous.empty()) return true;
    if (saveUnlocked(error)) return true;
    grants_.insert(std::move(previous));
    return false;
}

std::map<std::string, ScriptGrants> Store::all() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return grants_;
}

}  // namespace memk::perms
