#pragma once
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "mem/memory.h"
#include "mem/process.h"
#include "mem/regions.h"
#include "perms/engine.h"

namespace memk::pattern {
struct Signature { std::vector<uint8_t> bytes, fixed; };
bool parse(std::string_view text, Signature& out, std::string& error);
struct Options {
    RegionFilter filter;
    std::optional<uint64_t> start, end;
    size_t maxBytes = 16u << 20, maxResults = 1024;
    Access access = Access::Vm;
};
// Pure input preflight, shared by Lua and MCP before any permission review.
bool validateOptions(const Options& options, std::string& error);
bool validateMask(size_t len, std::string_view mask, std::string& error);

// All operations check the same live Engine and pinned process identity. checkpoint
// must return false on cancellation. No Lua or other consumer may bypass this adapter.
class Session {
public:
    Session(perms::Engine& engine, pid_t pid, std::optional<uint64_t> start = {},
            std::function<bool(std::string&)> checkpoint = {});
    bool regions(std::vector<Region>& out, std::string& error);
    bool read(uint64_t addr, void* out, size_t len, Access via, std::string& error);
    bool write(uint64_t addr, std::string_view data, std::string& error);
    bool find(std::string_view text, const Options& options, std::vector<uint64_t>& hits,
              bool& truncated, std::string& error);
    bool offset(uint64_t addr, std::string_view module, std::string& out, std::string& error);
    // mask: empty = exact, "auto" = conservative AArch64 instruction/pointer heuristic,
    // or one 'x' (keep) / '?' (wildcard) per byte.
    bool signature(uint64_t addr, size_t len, std::string_view mask, std::string& out, std::string& error);
private:
    bool check(perms::Capability capability, std::string& error);
    perms::Engine& engine_;
    pid_t pid_;
    std::optional<uint64_t> start_;
    ProcessInfo identity_;
    bool identified_ = false;
    std::function<bool(std::string&)> checkpoint_;
};
} // namespace memk::pattern
