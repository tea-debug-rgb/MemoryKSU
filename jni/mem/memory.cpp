#include "memory.h"

#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <vector>

#include "../daemon/state.h"
#include "../util/format.h"
#include "process.h"
#include "procmem.h"
#include "regions.h"
#include "vmem.h"
#include "wal.h"

namespace memk {
namespace {

WriteAheadLog g_writeAheadLog;

bool loadRegions(pid_t pid, std::vector<Region>& regions, std::string& error) {
    std::string maps;
    if (!readMaps(pid, maps, error)) {
        error = "cannot read the memory map of process " + std::to_string(static_cast<int>(pid)) + ": " + error;
        return false;
    }
    if (!parseRegions(maps, regions, error)) return false;
    return true;
}

// Moves the bytes through the chosen interface; a short transfer keeps errno untouched and is
// reported by the caller.
bool transfer(pid_t pid, uint64_t addr, void* local, size_t len, Access access, bool write, std::string& error) {
    ssize_t moved = -1;
    if (access == Access::Vm) {
        moved = write ? writeVm(pid, addr, local, len) : readVm(pid, addr, local, len);
    } else {
        ProcMem mem;
        int err = 0;
        if (!ProcMem::open(pid, mem, error, err)) {
            error = describeAccessFailure("opening /proc/pid/mem", pid, err);
            return false;
        }
        moved = write ? mem.write(addr, local, len) : mem.read(addr, local, len);
    }
    if (moved < 0) {
        error = describeAccessFailure(write ? "write" : "read", pid, errno);
        return false;
    }
    if (static_cast<size_t>(moved) != len) {
        error = format("only %zd of %zu bytes could be %s at %s in process %d: the range stopped being mapped",
                       moved, len, write ? "written" : "read", hex(addr).c_str(), static_cast<int>(pid));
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
    // One-shot commands may run before the daemon has ever created the sandbox.
    if (!ensureSandbox(error)) return false;
    return g_writeAheadLog.open(kWriteAheadLog, error);
}

bool readMemory(pid_t pid, uint64_t addr, void* local, size_t len, Access access, std::string& error) {
    if (len == 0) return true;
    std::vector<Region> regions;
    if (!loadRegions(pid, regions, error)) return false;
    const std::string violation = checkRange(regions, addr, len, RegionAccess::Read);
    if (!violation.empty()) {
        error = violation;
        return false;
    }
    return transfer(pid, addr, local, len, access, false, error);
}

bool writeMemory(pid_t pid, uint64_t addr, const void* data, size_t len, Access access, std::string_view actor,
                 std::string& error) {
    if (len == 0) return true;
    std::vector<Region> regions;
    if (!loadRegions(pid, regions, error)) return false;
    const std::string violation = checkRange(regions, addr, len, RegionAccess::Write);
    if (!violation.empty()) {
        error = violation;
        return false;
    }

    ProcessInfo target;
    std::string ignored;
    identifyProcess(pid, target, ignored);
    const std::string blame = target.package.empty() ? target.name : target.package;

    // AGENTS.md §2.3: attributable before anything is modified.
    if (!g_writeAheadLog.intent(actor, pid, blame, addr, len, access == Access::Vm ? "vm" : "mem", error)) return false;

    void* local = const_cast<void*>(data);
    if (transfer(pid, addr, local, len, access, true, error)) {
        g_writeAheadLog.outcome(actor, pid, addr, len, {});
        return true;
    }
    g_writeAheadLog.outcome(actor, pid, addr, 0, error);
    return false;
}

}  // namespace memk
