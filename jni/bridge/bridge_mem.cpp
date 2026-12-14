#include "bridge_mem.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "bridge.h"
#include "mem/memory.h"
#include "mem/process.h"
#include "mem/procmem.h"
#include "mem/regions.h"

namespace memk::bridge {
namespace {

constexpr size_t kTransferLimit = 1u << 20;
constexpr size_t kScanLimit = 16u << 20;
constexpr size_t kMatchLimit = 1024;

void arguments(lua_State* state, int minimum, int maximum) {
    const int count = lua_gettop(state);
    if (count < minimum || count > maximum) luaL_error(state, "invalid argument count");
}

script::ScriptContext* activeContext(lua_State* state) {
    auto* ctx = context(state);
    if (!ctx) luaL_error(state, "missing script context");
    if (ctx->stopRequested && ctx->stopRequested->load(std::memory_order_relaxed))
        luaL_error(state, "script stopped");
    if (std::chrono::steady_clock::now() >= ctx->deadline) luaL_error(state, "script deadline exceeded");
    return ctx;
}

lua_Integer integer(lua_State* state, int index) {
    if (!lua_isinteger(state, index)) luaL_argerror(state, index, "expected integer");
    return lua_tointeger(state, index);
}

pid_t processId(lua_State* state, int index) {
    const auto value = integer(state, index);
    if (value <= 0 || static_cast<uint64_t>(value) > static_cast<uint64_t>(std::numeric_limits<pid_t>::max()))
        luaL_argerror(state, index, "pid is out of range");
    return static_cast<pid_t>(value);
}

size_t length(lua_State* state, int index, size_t maximum) {
    const auto value = integer(state, index);
    if (value <= 0 || static_cast<uint64_t>(value) > maximum)
        luaL_argerror(state, index, "length is out of range");
    return static_cast<size_t>(value);
}

std::string_view bytes(lua_State* state, int index) {
    luaL_checktype(state, index, LUA_TSTRING);
    size_t size = 0;
    const char* data = lua_tolstring(state, index, &size);
    return {data, size};
}

uint64_t address(lua_State* state, int index) {
    if (lua_isinteger(state, index)) {
        const auto value = lua_tointeger(state, index);
        if (value < 0) luaL_argerror(state, index, "address must be non-negative");
        return static_cast<uint64_t>(value);
    }
    if (lua_type(state, index) != LUA_TSTRING)
        luaL_argerror(state, index, "expected integer or decimal/hex address string");
    std::string_view text = bytes(state, index);
    int base = 10;
    if (text.starts_with("0x") || text.starts_with("0X")) {
        text.remove_prefix(2);
        base = 16;
    }
    uint64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        luaL_argerror(state, index, "invalid address");
    return value;
}

Access accessMode(lua_State* state, int index, bool writing = false) {
    if (lua_isnoneornil(state, index)) return writing ? Access::ProcMem : Access::Vm;
    const auto mode = bytes(state, index);
    if (mode == "mem") return Access::ProcMem;
    if (mode == "vm" && !writing) return Access::Vm;
    luaL_argerror(state, index, writing ? "writes require pinned 'mem' access; 'vm' is unsafe" :
                                        "access mode must be 'vm' or 'mem'");
    return Access::Vm;
}

void addressRange(lua_State* state, uint64_t addr, size_t len, Access access, int index) {
    const uint64_t maximum = access == Access::ProcMem ?
        static_cast<uint64_t>(std::numeric_limits<off_t>::max()) :
        static_cast<uint64_t>(std::numeric_limits<uintptr_t>::max());
    if (addr > maximum || len > maximum - addr || len > std::numeric_limits<uint64_t>::max() - addr)
        luaL_argerror(state, index, "address range is out of range");
}

bool target(lua_State* state, pid_t pid, std::optional<uint64_t> expectedStart, ProcessInfo& info, std::string& reason) {
    activeContext(state);
    if (!identifyProcess(pid, info, reason)) return false;
    if (expectedStart && info.startTime != *expectedStart) {
        reason = "attached process changed (pid was reused)";
        return false;
    }
    if (info.uid == 0) {
        reason = "root-owned processes cannot be targets";
        return false;
    }
    if (info.package.empty()) {
        reason = "process has no verified user-0 package identity";
        return false;
    }
    return true;
}

bool authorized(lua_State* state, const ProcessInfo& info, perms::Capability capability, std::string& reason) {
    auto* ctx = activeContext(state);
    if (!ctx->engine) {
        reason = "permission engine unavailable";
        return false;
    }
    return ctx->engine->check(capability, info.package, reason) == perms::Decision::Allowed;
}

bool attached(lua_State* state, perms::Capability capability, ProcessInfo& info, std::string& reason) {
    auto* ctx = activeContext(state);
    if (ctx->attached <= 0) {
        reason = "no process attached (call mem.attach(pid) first)";
        return false;
    }
    return target(state, ctx->attached, ctx->attachedStart, info, reason) && authorized(state, info, capability, reason);
}

void revalidate(lua_State* state, const ProcessInfo& before, perms::Capability capability) {
    ProcessInfo after;
    std::string reason;
    if (!target(state, before.pid, before.startTime, after, reason) || !authorized(state, after, capability, reason))
        permissionDenied(state, reason);
    if (before.uid != after.uid || before.package != after.package || before.name != after.name)
        luaL_error(state, "target identity changed during operation");
}

void pushProcess(lua_State* state, const ProcessInfo& info) {
    lua_createtable(state, 0, 5);
    lua_pushinteger(state, info.pid);
    lua_setfield(state, -2, "pid");
    lua_pushinteger(state, static_cast<lua_Integer>(info.uid));
    lua_setfield(state, -2, "uid");
    lua_pushlstring(state, info.name.data(), info.name.size());
    lua_setfield(state, -2, "name");
    lua_pushlstring(state, info.package.data(), info.package.size());
    lua_setfield(state, -2, "package");
    lua_pushlstring(state, info.context.data(), info.context.size());
    lua_setfield(state, -2, "context");
}

int l_proc_list(lua_State* state) {
    arguments(state, 0, 0);
    activeContext(state);
    std::vector<ProcessInfo> processes;
    std::string error;
    if (!listProcesses(processes, error)) return luaL_error(state, "proc.list failed: %s", error.c_str());
    lua_createtable(state, static_cast<int>(processes.size()), 0);
    lua_Integer index = 1;
    for (const auto& info : processes) {
        activeContext(state);
        pushProcess(state, info);
        lua_rawseti(state, -2, index++);
    }
    return 1;
}

int l_proc_by_package(lua_State* state) {
    arguments(state, 1, 1);
    const auto package = bytes(state, 1);
    if (package.empty() || package.find('\0') != std::string_view::npos)
        return luaL_argerror(state, 1, "invalid package name");
    activeContext(state);
    std::vector<ProcessInfo> processes;
    std::string error;
    if (!listProcesses(processes, error)) return luaL_error(state, "proc.by_package failed: %s", error.c_str());
    lua_newtable(state);
    lua_Integer index = 1;
    for (const auto& info : processes) {
        activeContext(state);
        if (info.package != package) continue;
        pushProcess(state, info);
        lua_rawseti(state, -2, index++);
    }
    return 1;
}

int l_proc_modules(lua_State* state) {
    arguments(state, 1, 1);
    const pid_t pid = processId(state, 1);
    ProcessInfo info;
    std::string error;
    if (!target(state, pid, std::nullopt, info, error) || !authorized(state, info, perms::Capability::Read, error))
        return permissionDenied(state, error);
    std::string maps;
    std::vector<Region> regions;
    if (!readMaps(pid, maps, error) || !parseRegions(maps, regions, error))
        return luaL_error(state, "proc.modules failed: %s", error.c_str());
    revalidate(state, info, perms::Capability::Read);
    lua_newtable(state);
    std::set<std::string_view> seen;
    lua_Integer index = 1;
    for (const auto& region : regions) {
        activeContext(state);
        if (region.path.empty() || !seen.insert(region.path).second) continue;
        lua_pushlstring(state, region.path.data(), region.path.size());
        lua_rawseti(state, -2, index++);
    }
    return 1;
}

int l_mem_attach(lua_State* state) {
    arguments(state, 1, 1);
    const pid_t pid = processId(state, 1);
    auto* ctx = activeContext(state);
    ProcessInfo info;
    std::string reason;
    if (!target(state, pid, std::nullopt, info, reason)) return permissionDenied(state, reason);
    if (!authorized(state, info, perms::Capability::Read, reason) &&
        !authorized(state, info, perms::Capability::Write, reason)) return permissionDenied(state, reason);
    ctx->attached = pid;
    ctx->attachedStart = info.startTime;
    lua_pushboolean(state, 1);
    return 1;
}

int l_mem_regions(lua_State* state) {
    arguments(state, 0, 0);
    ProcessInfo info;
    std::string error;
    if (!attached(state, perms::Capability::Read, info, error)) return permissionDenied(state, error);
    std::string maps;
    std::vector<Region> regions;
    if (!readMaps(info.pid, maps, error) || !parseRegions(maps, regions, error))
        return luaL_error(state, "mem.regions failed: %s", error.c_str());
    revalidate(state, info, perms::Capability::Read);
    lua_createtable(state, static_cast<int>(regions.size()), 0);
    lua_Integer index = 1;
    for (const auto& region : regions) {
        activeContext(state);
        lua_createtable(state, 0, 4);
        lua_pushstring(state, hex(region.start).c_str());
        lua_setfield(state, -2, "start");
        lua_pushstring(state, hex(region.end).c_str());
        lua_setfield(state, -2, "end");
        const char permissions[5] = {region.readable ? 'r' : '-', region.writable ? 'w' : '-',
            region.executable ? 'x' : '-', region.shared ? 's' : 'p', '\0'};
        lua_pushstring(state, permissions);
        lua_setfield(state, -2, "perms");
        lua_pushlstring(state, region.path.data(), region.path.size());
        lua_setfield(state, -2, "path");
        lua_rawseti(state, -2, index++);
    }
    return 1;
}

int l_mem_read(lua_State* state) {
    arguments(state, 2, 3);
    const uint64_t addr = address(state, 1);
    const size_t len = length(state, 2, kTransferLimit);
    const Access access = accessMode(state, 3);
    addressRange(state, addr, len, access, 1);
    ProcessInfo info;
    std::string error;
    if (!attached(state, perms::Capability::Read, info, error)) return permissionDenied(state, error);
    std::string data(len, '\0');
    if (!readMemory(info.pid, addr, data.data(), len, access, error))
        return luaL_error(state, "mem.read failed: %s", error.c_str());
    revalidate(state, info, perms::Capability::Read);
    lua_pushlstring(state, data.data(), data.size());
    return 1;
}

int l_mem_write(lua_State* state) {
    arguments(state, 2, 3);
    const uint64_t addr = address(state, 1);
    const auto data = bytes(state, 2);
    if (data.empty() || data.size() > kTransferLimit) return luaL_argerror(state, 2, "payload length must be 1..1048576");
    const Access access = accessMode(state, 3, true);
    addressRange(state, addr, data.size(), access, 1);
    ProcessInfo info;
    std::string error;
    if (!attached(state, perms::Capability::Write, info, error)) return permissionDenied(state, error);
    ProcMem memory;
    int err = 0;
    if (!ProcMem::open(info.pid, memory, error, err))
        return luaL_error(state, "mem.write failed: %s", error.c_str());
    // The fd pins the address space before the final identity/grant check. An exec
    // or PID reuse cannot redirect the ensuing write into the replacement's mm.
    revalidate(state, info, perms::Capability::Write);
    auto* ctx = activeContext(state);
    if (!writeMemoryPinned(memory, info, addr, data.data(), data.size(), ctx->name, *ctx->engine, error))
        return luaL_error(state, "mem.write failed: %s", error.c_str());
    revalidate(state, info, perms::Capability::Write);
    lua_pushboolean(state, 1);
    return 1;
}

// mem.scan(pattern, addr, len [, via]) -> matches, truncated
int l_mem_scan(lua_State* state) {
    arguments(state, 3, 4);
    const auto pattern = bytes(state, 1);
    if (pattern.empty() || pattern.size() > 4096) return luaL_argerror(state, 1, "pattern length must be 1..4096");
    const uint64_t addr = address(state, 2);
    const size_t len = length(state, 3, kScanLimit);
    const Access access = accessMode(state, 4);
    addressRange(state, addr, len, access, 2);
    ProcessInfo initial;
    std::string error;
    if (!attached(state, perms::Capability::Read, initial, error)) return permissionDenied(state, error);

    // KMP is linear even for repeated binary prefixes; the state carries matches
    // across chunk boundaries without recopying overlap bytes.
    std::vector<size_t> prefix(pattern.size(), 0);
    for (size_t i = 1, matched = 0; i < pattern.size(); ++i) {
        while (matched && pattern[i] != pattern[matched]) matched = prefix[matched - 1];
        if (pattern[i] == pattern[matched]) ++matched;
        prefix[i] = matched;
    }
    constexpr size_t kChunk = 64u << 10;
    std::vector<char> chunk(std::min(kChunk, len));
    size_t matched = 0, matches = 0;
    lua_newtable(state);
    for (size_t offset = 0; offset < len;) {
        revalidate(state, initial, perms::Capability::Read);
        const size_t want = std::min(kChunk, len - offset);
        if (!readMemory(initial.pid, addr + offset, chunk.data(), want, access, error))
            return luaL_error(state, "mem.scan failed: %s", error.c_str());
        revalidate(state, initial, perms::Capability::Read);
        for (size_t i = 0; i < want; ++i) {
            while (matched && chunk[i] != pattern[matched]) matched = prefix[matched - 1];
            if (chunk[i] == pattern[matched]) ++matched;
            if (matched != pattern.size()) continue;
            if (matches == kMatchLimit) {
                lua_pushboolean(state, 1);
                return 2;
            }
            lua_pushstring(state, hex(addr + offset + i + 1 - pattern.size()).c_str());
            lua_rawseti(state, -2, static_cast<lua_Integer>(++matches));
            matched = prefix[matched - 1];
        }
        offset += want;
    }
    activeContext(state);
    lua_pushboolean(state, 0);
    return 2;
}

}  // namespace

void registerProc(lua_State* state) {
    lua_newtable(state);
    lua_pushcfunction(state, l_proc_list);
    lua_setfield(state, -2, "list");
    lua_pushcfunction(state, l_proc_by_package);
    lua_setfield(state, -2, "by_package");
    lua_pushcfunction(state, l_proc_modules);
    lua_setfield(state, -2, "modules");
    lua_setglobal(state, "proc");
}

void registerMem(lua_State* state) {
    lua_newtable(state);
    lua_pushcfunction(state, l_mem_attach);
    lua_setfield(state, -2, "attach");
    lua_pushcfunction(state, l_mem_regions);
    lua_setfield(state, -2, "regions");
    lua_pushcfunction(state, l_mem_read);
    lua_setfield(state, -2, "read");
    lua_pushcfunction(state, l_mem_write);
    lua_setfield(state, -2, "write");
    lua_pushcfunction(state, l_mem_scan);
    lua_setfield(state, -2, "scan");
    lua_setglobal(state, "mem");
}

}  // namespace memk::bridge
