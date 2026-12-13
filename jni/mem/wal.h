// Write-ahead log of memory writes (AGENTS.md §2.3).
#pragma once

#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "../util/append_file.h"

namespace memk {

// Append-only log in the module sandbox. Two lines per write, the first one forced to disk
// before the target is touched:
//
//   W <unix ms> <actor> <pid> <target> <address> <length> <interface>   intent
//   R <unix ms> <actor> <pid> <address> <applied bytes> <ok or error>   outcome
//
// `actor` is the script id (later the Lua script, today the invoking command), `target` the
// package of the target process or "-" when it has none.
class WriteAheadLog {
public:
    // Opens or creates the log (0600); it rotates at 8 MiB. Returns false with `error` set.
    bool open(const std::string& path, std::string& error);
    bool isOpen() const { return open_; }

    // Records the intent and flushes it. The caller may write only when this returns true.
    bool intent(std::string_view actor, pid_t pid, std::string_view target, uint64_t addr, size_t len,
                const char* interface, std::string& error);
    // Records the outcome. Best effort: an outcome line is evidence, never a precondition.
    void outcome(std::string_view actor, pid_t pid, uint64_t addr, size_t applied, std::string_view error);

private:
    AppendFile file_;
    bool open_ = false;
};

}  // namespace memk
