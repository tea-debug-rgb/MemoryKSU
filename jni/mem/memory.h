// Memory core entry points: checked reads and writes into another process.
//
// Both kernel interfaces of AGENTS.md §2.1 are available and share one contract:
//   - the address range must be mapped with the needed permission according to
//     /proc/<pid>/maps, otherwise nothing happens and the reason is returned;
//   - a transfer that moves fewer bytes than requested is an error;
//   - every write is recorded in the write-ahead log and flushed before it is attempted;
//   - the target is never stopped or attached to.
#pragma once

#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace memk {

class ProcMem;
struct ProcessInfo;
namespace perms { class Engine; }

enum class Access : uint8_t { Vm, ProcMem };

// Reads [addr, addr + len) of `pid` into `local`. Returns false with `error` set.
bool readMemory(pid_t pid, uint64_t addr, void* local, size_t len, Access access, std::string& error);

// Writes `data` to [addr, addr + len) of `pid` on behalf of `actor` (the one to blame in the
// write-ahead log). Returns false with `error` set on failure; a failed/short syscall
// may already have modified part of the range, and the WAL records that byte count.
bool writeMemory(pid_t pid, uint64_t addr, const void* data, size_t len, Access access, std::string_view actor,
                 std::string& error);

// Script write through an already-open fd. The caller must open it after resolving
// `expected`, then revalidate identity and permission. This function checks maps,
// revalidates expected pid/starttime/uid/package/name and the C++ engine again, flushes
// the WAL intent, and writes through that SAME fd. PID reuse/exec cannot retarget it.
// Maps are a best-effort preflight: mappings can change without stopping the process.
bool writeMemoryPinned(ProcMem& memory, const ProcessInfo& expected, uint64_t addr, const void* data, size_t len,
                       std::string_view actor, const perms::Engine& permissions, std::string& error);

// Opens the write-ahead log in the sandbox; writes are refused until it is open. The daemon
// calls this at startup, one-shot commands before their first write.
bool openWriteAheadLog(std::string& error);

// Human-readable reason of a failed access; on EPERM/EACCES it names both SELinux contexts so
// that a denial can be reported precisely (AGENTS.md §2.4).
std::string describeAccessFailure(const char* operation, pid_t pid, int err);

}  // namespace memk
