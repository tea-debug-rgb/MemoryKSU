#include "memory.h"

#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <mutex>
#include <vector>

#include "../daemon/state.h"
#include "../perms/engine.h"
#include "../util/format.h"
#include "process.h"
#include "procmem.h"
#include "regions.h"
#include "vmem.h"
#include "wal.h"

namespace memk {
namespace {

WriteAheadLog g_writeAheadLog;
std::mutex g_walMutex;

bool loadRegions(pid_t pid, std::vector<Region>& regions, std::string& error) {
    std::string maps;
    if (!readMaps(pid, maps, error)) {
        error = "cannot read the memory map of process " + std::to_string(static_cast<int>(pid)) + ": " + error;
        return false;
    }
    return parseRegions(maps, regions, error);
}

bool mappedRange(pid_t pid, uint64_t addr, size_t len, RegionAccess access, std::string& error) {
    std::vector<Region> regions;
    if (!loadRegions(pid, regions, error)) return false;
    error = checkRange(regions, addr, len, access);
    return error.empty();
}

bool transferResult(pid_t pid, uint64_t addr, size_t len, ssize_t moved, bool write, std::string& error) {
    if (moved < 0) {
        const int err = errno;
        error = describeAccessFailure(write ? "write" : "read", pid, err);
        return false;
    }
    if (static_cast<size_t>(moved) != len) {
        error = format("only %zd of %zu bytes could be %s at %s in process %d: the range stopped being mapped",
                       moved, len, write ? "written" : "read", hex(addr).c_str(), static_cast<int>(pid));
        return false;
    }
    return true;
}

// Keep the kernel's partial byte count: failed writes may already have changed memory.
ssize_t transfer(pid_t pid, uint64_t addr, void* local, size_t len, Access access, bool write, std::string& error) {
    if (access == Access::Vm) return write ? writeVm(pid, addr, local, len) : readVm(pid, addr, local, len);
    ProcMem memory;
    int err = 0;
    if (!ProcMem::open(pid, memory, error, err)) {
        errno = err;
        return -1;
    }
    return write ? memory.write(addr, local, len) : memory.read(addr, local, len);
}

bool intent(std::string_view actor, const ProcessInfo& target, uint64_t addr, size_t len,
            const char* access, std::string& error) {
    std::lock_guard<std::mutex> lock(g_walMutex);
    return g_writeAheadLog.intent(actor, target.pid, target.package.empty() ? target.name : target.package,
                                 addr, len, access, error);
}

void outcome(std::string_view actor, pid_t pid, uint64_t addr, ssize_t moved, std::string_view error) {
    std::lock_guard<std::mutex> lock(g_walMutex);
    g_writeAheadLog.outcome(actor, pid, addr, moved > 0 ? static_cast<size_t>(moved) : 0, error);
}

bool sameIdentity(const ProcessInfo& expected, const ProcessInfo& current, std::string& error) {
    if (expected.pid != current.pid || expected.startTime != current.startTime || expected.uid != current.uid ||
        expected.package != current.package || expected.name != current.name) {
        error = "target identity changed before write";
        return false;
    }
    return true;
}

}  // namespace

std::string describeAccessFailure(const char* operation, pid_t pid, int err) {
    std::string text = format("%s in process %d failed: %s", operation, static_cast<int>(pid), strerror(err));
    if (err == EPERM || err == EACCES) {
        text += format(" [access check denied: this process is %s, the target is %s]", processContext(getpid()).c_str(),
                       processContext(pid).c_str());
    }
    return text;
}

bool openWriteAheadLog(std::string& error) {
    if (!ensureSandbox(error)) return false;
    std::lock_guard<std::mutex> lock(g_walMutex);
    return g_writeAheadLog.open(kWriteAheadLog, error);
}

bool readMemory(pid_t pid, uint64_t addr, void* local, size_t len, Access access, std::string& error) {
    if (len == 0) return true;
    if (!mappedRange(pid, addr, len, RegionAccess::Read, error)) return false;
    const ssize_t moved = transfer(pid, addr, local, len, access, false, error);
    return transferResult(pid, addr, len, moved, false, error);
}

bool writeMemory(pid_t pid, uint64_t addr, const void* data, size_t len, Access access, std::string_view actor,
                 std::string& error) {
    if (len == 0) return true;
    ProcessInfo target;
    if (!identifyProcess(pid, target, error)) return false;
    if (!mappedRange(pid, addr, len, RegionAccess::Write, error)) return false;
    ProcessInfo current;
    if (!identifyProcess(pid, current, error) || !sameIdentity(target, current, error)) return false;
    if (!intent(actor, current, addr, len, access == Access::Vm ? "vm" : "mem", error)) return false;
    const ssize_t moved = transfer(pid, addr, const_cast<void*>(data), len, access, true, error);
    const bool success = transferResult(pid, addr, len, moved, true, error);
    outcome(actor, pid, addr, moved, success ? std::string_view{} : std::string_view(error));
    return success;
}

bool writeMemoryPinned(ProcMem& memory, const ProcessInfo& expected, uint64_t addr, const void* data, size_t len,
                       std::string_view actor, const perms::Engine& permissions, std::string& error) {
    if (len == 0 || len > (1u << 20)) {
        error = "script write length must be 1..1048576";
        return false;
    }
    if (!mappedRange(expected.pid, addr, len, RegionAccess::Write, error)) return false;
    ProcessInfo current;
    if (!identifyProcess(expected.pid, current, error) || !sameIdentity(expected, current, error)) return false;
    if (current.uid == 0 || current.package.empty()) {
        error = "write requires a non-root verified user-0 package identity";
        return false;
    }
    if (permissions.check(perms::Capability::Write, current.package, error) != perms::Decision::Allowed) return false;
    if (!intent(actor, current, addr, len, "mem", error)) return false;
    const ssize_t moved = memory.write(addr, data, len);
    const bool success = transferResult(current.pid, addr, len, moved, true, error);
    outcome(actor, current.pid, addr, moved, success ? std::string_view{} : std::string_view(error));
    return success;
}

}  // namespace memk
