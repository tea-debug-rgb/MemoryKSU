#include "bridge_mem.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <array>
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
#include "pattern/memory_api.h"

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
    script::checkCancellation(state);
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

RegionFilter regionFilter(lua_State* state, int index) {
    RegionFilter filter;
    if (lua_isnoneornil(state, index)) return filter;
    luaL_checktype(state, index, LUA_TTABLE);
    const auto flag = [&](const char* key, std::optional<bool>& value) {
        lua_getfield(state, index, key);
        if (!lua_isnil(state, -1)) {
            luaL_checktype(state, -1, LUA_TBOOLEAN); value = lua_toboolean(state, -1) != 0;
        }
        lua_pop(state, 1);
    };
    flag("readable", filter.readable); flag("writable", filter.writable);
    flag("executable", filter.executable); flag("shared", filter.shared); flag("anonymous", filter.anonymous);
    for (auto item : {std::pair{"path", &filter.path}, std::pair{"module", &filter.module},
                      std::pair{"prot", &filter.prot}, std::pair{"backed", &filter.backed}}) {
        lua_getfield(state, index, item.first);
        if (!lua_isnil(state, -1)) {
            const auto text = bytes(state, -1);
            if (text.find('\0') != std::string_view::npos) luaL_error(state, "filter contains NUL");
            item.second->assign(text);
        }
        lua_pop(state, 1);
    }
    for (auto item : {std::pair{"min_size", &filter.minSize}, std::pair{"max_size", &filter.maxSize}}) {
        lua_getfield(state, index, item.first);
        if (!lua_isnil(state, -1)) *item.second = address(state, -1);
        lua_pop(state, 1);
    }
    if (filter.prot.find_first_not_of("rwxsp") != std::string::npos ||
        (!filter.backed.empty() && filter.backed != "file" && filter.backed != "anon") ||
        (filter.minSize && filter.maxSize && *filter.minSize > *filter.maxSize))
        luaL_argerror(state, index, "invalid region filters");
    return filter;
}

int l_mem_regions(lua_State* state) {
    arguments(state, 0, 1);
    const auto filter = regionFilter(state, 1);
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
        if (!matchesRegion(region, filter)) continue;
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

pattern::Session session(lua_State* state) {
    auto* ctx = activeContext(state);
    if (!ctx->engine) luaL_error(state, "permission engine unavailable");
    if (ctx->attached <= 0) luaL_error(state, "no process attached");
    return pattern::Session(*ctx->engine, ctx->attached, ctx->attachedStart,
        [state](std::string&) { activeContext(state); return true; });
}

int failure(lua_State* state, const std::string& error) {
    if (error.starts_with("permission denied: ")) return permissionDenied(state, error.substr(19));
    return luaL_error(state, "%s", error.c_str());
}

int l_mem_find(lua_State* state) {
    arguments(state, 1, 2);
    const auto text = bytes(state, 1);
    pattern::Options opts;
    opts.filter = regionFilter(state, 2);
    if (!lua_isnoneornil(state, 2)) {
        for (auto field : {std::pair{"start", &opts.start}, std::pair{"end", &opts.end}}) {
            lua_getfield(state, 2, field.first);
            if (!lua_isnil(state, -1)) *field.second = address(state, -1);
            lua_pop(state, 1);
        }
        for (auto field : {std::pair{"max_bytes", &opts.maxBytes}, std::pair{"max_results", &opts.maxResults}}) {
            lua_getfield(state, 2, field.first);
            if (!lua_isnil(state, -1)) *field.second = length(state, -1, field.second == &opts.maxBytes ? 256u << 20 : 65536);
            lua_pop(state, 1);
        }
        lua_getfield(state, 2, "access"); opts.access = accessMode(state, -1); lua_pop(state, 1);
    }
    auto memory = session(state);
    std::vector<uint64_t> hits; bool truncated = false; std::string error;
    if (!memory.find(text, opts, hits, truncated, error)) return failure(state, error);
    lua_createtable(state, static_cast<int>(hits.size()), 0);
    for (size_t i = 0; i < hits.size(); ++i) {
        lua_pushstring(state, hex(hits[i]).c_str()); lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
    }
    lua_pushboolean(state, truncated);
    return 2;
}

int l_export_offset(lua_State* state) {
    arguments(state, 2, 2);
    const auto addr = address(state, 1); const auto module = bytes(state, 2);
    auto memory = session(state); std::string out, error;
    if (!memory.offset(addr, module, out, error)) return failure(state, error);
    lua_pushlstring(state, out.data(), out.size()); return 1;
}

size_t arrayLength(lua_State* state, int index, size_t maximum) {
    luaL_checktype(state, index, LUA_TTABLE);
    const size_t size = lua_rawlen(state, index);
    if (size > maximum) luaL_argerror(state, index, "array is too long");
    lua_pushnil(state);
    size_t count = 0;
    while (lua_next(state, index)) {
        if (!lua_isinteger(state, -2) || lua_tointeger(state, -2) <= 0 ||
            static_cast<uint64_t>(lua_tointeger(state, -2)) > size)
            luaL_argerror(state, index, "expected a dense array");
        ++count; lua_pop(state, 1);
    }
    if (count != size) luaL_argerror(state, index, "expected a dense array");
    return size;
}

int l_export_signature(lua_State* state) {
    arguments(state, 2, 3);
    const auto addr = address(state, 1); const auto len = length(state, 2, 4096);
    std::string mask;
    if (lua_type(state, 3) == LUA_TTABLE) {
        if (arrayLength(state, 3, 4096) != len) return luaL_argerror(state, 3, "mask must have one boolean per byte");
        mask.reserve(len);
        for (size_t i = 1; i <= len; ++i) {
            lua_rawgeti(state, 3, static_cast<lua_Integer>(i)); luaL_checktype(state, -1, LUA_TBOOLEAN);
            mask += lua_toboolean(state, -1) ? 'x' : '?'; lua_pop(state, 1);
        }
    } else if (!lua_isnoneornil(state, 3)) mask = bytes(state, 3);
    auto memory = session(state); std::string out, error;
    if (!memory.signature(addr, len, mask, out, error)) return failure(state, error);
    lua_pushlstring(state, out.data(), out.size()); return 1;
}

size_t typeSize(lua_State* state, std::string_view type) {
    if (type == "u8") return 1;
    if (type == "u16") return 2;
    if (type == "u32" || type == "f32") return 4;
    if (type == "u64" || type == "f64") return 8;
    luaL_error(state, "type must be u8/u16/u32/u64/f32/f64"); return 0;
}
void pushValue(lua_State* state, std::string_view type, std::string_view raw) {
    uint64_t value = 0;
    for (size_t i = 0; i < raw.size(); ++i) value |= uint64_t(static_cast<unsigned char>(raw[i])) << (8 * i);
    if (type == "f32") { const uint32_t bits = static_cast<uint32_t>(value); float number; std::memcpy(&number, &bits, 4); lua_pushnumber(state, number); }
    else if (type == "f64") { double number; std::memcpy(&number, &value, 8); lua_pushnumber(state, number); }
    else if (type == "u64") lua_pushstring(state, hex(value).c_str());
    else lua_pushinteger(state, static_cast<lua_Integer>(value));
}
std::string readValue(lua_State* state, uint64_t addr, std::string_view type) {
    std::string raw(typeSize(state, type), '\0'), error;
    auto memory = session(state);
    if (!memory.read(addr, raw.data(), raw.size(), Access::Vm, error)) failure(state, error);
    return raw;
}
int l_typed_read(lua_State* state) {
    const auto type = bytes(state, lua_upvalueindex(1));
    arguments(state, type == "str" ? 2 : 1, type == "str" ? 2 : 1);
    const uint64_t addr = address(state, 1);
    if (type == "str") {
        const size_t len = length(state, 2, kTransferLimit);
        std::string raw(len, '\0'), error; auto memory = session(state);
        if (!memory.read(addr, raw.data(), len, Access::Vm, error)) return failure(state, error);
        const size_t nul = raw.find('\0');
        lua_pushlstring(state, raw.data(), nul == std::string::npos ? raw.size() : nul);
    } else { const auto raw = readValue(state, addr, type); pushValue(state, type, raw); }
    return 1;
}
int l_typed_write(lua_State* state) {
    arguments(state, 2, 2);
    const auto addr = address(state, 1);
    const auto type = bytes(state, lua_upvalueindex(1));
    std::string raw;
    if (type == "str") {
        const auto text = bytes(state, 2);
        if (text.size() >= kTransferLimit || text.find('\0') != std::string_view::npos)
            return luaL_argerror(state, 2, "string must be NUL-free and shorter than 1048576 bytes");
        raw.assign(text); raw += '\0';
    } else {
        const size_t size = typeSize(state, type); uint64_t value = 0;
        if (type == "f32" || type == "f64") {
            luaL_checktype(state, 2, LUA_TNUMBER);
            const double number = lua_tonumber(state, 2);
            if (!std::isfinite(number)) return luaL_argerror(state, 2, "value must be finite");
            if (type == "f32") {
                if (std::abs(number) > std::numeric_limits<float>::max()) return luaL_argerror(state, 2, "f32 overflow");
                const float f = static_cast<float>(number); uint32_t bits; std::memcpy(&bits, &f, 4); value = bits;
            } else std::memcpy(&value, &number, 8);
        } else {
            value = type == "u64" ? address(state, 2) : static_cast<uint64_t>(integer(state, 2));
            if (type != "u64" && (lua_tointeger(state, 2) < 0 || value >= (uint64_t{1} << (size * 8))))
                return luaL_argerror(state, 2, "unsigned value out of range");
        }
        raw.resize(size);
        for (size_t i = 0; i < size; ++i) raw[i] = static_cast<char>(value >> (i * 8));
    }
    auto memory = session(state); std::string error;
    if (!memory.write(addr, raw, error)) return failure(state, error);
    lua_pushboolean(state, 1); return 1;
}
int l_deref(lua_State* state) {
    arguments(state, 2, 2); uint64_t addr = address(state, 1);
    const size_t count = arrayLength(state, 2, 32);
    if (!count || count > 32) return luaL_argerror(state, 2, "chain needs 1..32 signed offsets");
    for (size_t i = 1; i <= count; ++i) {
        lua_rawgeti(state, 2, static_cast<lua_Integer>(i)); const lua_Integer offset = integer(state, -1); lua_pop(state, 1);
        const auto raw = readValue(state, addr, "u64");
        uint64_t pointer = 0;
        for (size_t j = 0; j < raw.size(); ++j) pointer |= uint64_t(static_cast<unsigned char>(raw[j])) << (j * 8);
        if (!pointer) return luaL_error(state, "null pointer at chain hop %d", static_cast<int>(i));
        const uint64_t magnitude = offset < 0 ? uint64_t(-(offset + 1)) + 1 : static_cast<uint64_t>(offset);
        if ((offset < 0 && pointer < magnitude) || (offset >= 0 && pointer > UINT64_MAX - magnitude))
            return luaL_error(state, "pointer offset overflow");
        addr = offset < 0 ? pointer - magnitude : pointer + magnitude;
        // Final address, as well as each pointer storage slot, must be readable.
        char probe; std::string error; auto memory = session(state);
        if (!memory.read(addr, &probe, 1, Access::Vm, error)) return failure(state, error);
    }
    lua_pushstring(state, hex(addr).c_str()); return 1;
}
int pollWatches(lua_State* state) {
    auto* ctx = context(state);
    auto& watches = *ctx->watches;
    for (auto& entry : watches.entries) {
        if (!entry.id || std::chrono::steady_clock::now() < entry.next) continue;
        if (entry.pid != ctx->attached || entry.startTime != ctx->attachedStart)
            return luaL_error(state, "watched target changed");
        entry.next = std::chrono::steady_clock::now() + entry.interval;
        const auto raw = readValue(state, entry.address, entry.type);
        if (raw == entry.previous) continue;
        // Capture all values before callback: it may remove this or another watch.
        lua_rawgeti(state, LUA_REGISTRYINDEX, entry.callback);
        pushValue(state, entry.type, raw); pushValue(state, entry.type, entry.previous);
        lua_pushinteger(state, static_cast<lua_Integer>(entry.id));
        entry.previous = raw;
        if (lua_pcall(state, 3, 0, 0) != LUA_OK) return lua_error(state);
        script::checkCancellation(state);
    }
    return 0;
}
int l_watch_add(lua_State* state) {
    arguments(state, 4, 4);
    const auto addr = address(state, 1); const auto type = bytes(state, 2);
    typeSize(state, type);
    const auto ms = integer(state, 3);
    if (ms < 10 || ms > 60000) return luaL_argerror(state, 3, "watch interval must be 10..60000 ms");
    luaL_checktype(state, 4, LUA_TFUNCTION);
    const auto initial = readValue(state, addr, type);
    auto* ctx = activeContext(state);
    auto& watches = *ctx->watches;
    if (watches.nextId > static_cast<uint64_t>(LUA_MAXINTEGER)) return luaL_error(state, "watch IDs exhausted");
    for (auto& entry : watches.entries) if (!entry.id) {
        entry.address = addr; entry.type.assign(type);
        entry.pid = ctx->attached; entry.startTime = ctx->attachedStart;
        entry.previous = initial; entry.interval = std::chrono::milliseconds(ms);
        entry.next = std::chrono::steady_clock::now() + entry.interval;
        lua_pushvalue(state, 4); entry.callback = luaL_ref(state, LUA_REGISTRYINDEX);
        entry.id = watches.nextId++; ++watches.count;
        lua_pushinteger(state, static_cast<lua_Integer>(entry.id)); return 1;
    }
    return luaL_error(state, "at most 64 watches per run");
}
int l_watch_remove(lua_State* state) {
    arguments(state, 1, 1);
    const auto id = integer(state, 1); auto* ctx = activeContext(state);
    if (id <= 0) return luaL_argerror(state, 1, "watch ID must be positive");
    for (auto& entry : ctx->watches->entries) if (entry.id == static_cast<uint64_t>(id)) {
        luaL_unref(state, LUA_REGISTRYINDEX, entry.callback); entry = {}; --ctx->watches->count;
        lua_pushboolean(state, 1); return 1;
    }
    lua_pushboolean(state, 0); return 1;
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
    for (auto binding : {std::pair{"find", l_mem_find}, std::pair{"export_offset", l_export_offset},
                         std::pair{"export_signature", l_export_signature}, std::pair{"deref", l_deref}}) {
        lua_pushcfunction(state, binding.second); lua_setfield(state, -2, binding.first);
    }
    for (const char* type : {"u8", "u16", "u32", "u64", "f32", "f64", "str"}) {
        lua_pushstring(state, type); lua_pushcclosure(state, l_typed_read, 1);
        lua_setfield(state, -2, (std::string("read_") + type).c_str());
        lua_pushstring(state, type); lua_pushcclosure(state, l_typed_write, 1);
        lua_setfield(state, -2, (std::string("write_") + type).c_str());
    }
    lua_setglobal(state, "mem");
    auto* ctx = context(state); ctx->watches = std::make_shared<watch::State>();
    // Hooks disable further hooks on their own Lua stack (manual lua_Hook).
    // An internal Lua thread shares this VM/registry/allocator and OS worker, but
    // has an independent hook state, so even a callback dispatched from a count
    // hook remains cancellable. Never expose the thread/coroutine API to scripts.
    // https://www.lua.org/manual/5.4/manual.html#lua_newthread
    lua_newthread(state); ctx->watches->worker = luaL_ref(state, LUA_REGISTRYINDEX);
    ctx->pollWatches = [](lua_State* vm) {
        auto* ctx = context(vm);
        bool due = false;
        const auto now = std::chrono::steady_clock::now();
        for (const auto& entry : ctx->watches->entries)
            if (entry.id && now >= entry.next) { due = true; break; }
        if (!due) return;
        lua_rawgeti(vm, LUA_REGISTRYINDEX, ctx->watches->worker);
        auto* worker = lua_tothread(vm, -1); lua_pop(vm, 1);
        lua_sethook(worker, lua_gethook(vm), lua_gethookmask(vm), lua_gethookcount(vm));
        ctx->pollingWatches = true;
        lua_pushcfunction(worker, pollWatches);
        const int status = lua_pcall(worker, 0, 0, 0);
        ctx->pollingWatches = false;
        if (status != LUA_OK) {
            size_t length = 0;
            const char* message = lua_type(worker, -1) == LUA_TSTRING ? lua_tolstring(worker, -1, &length) : nullptr;
            ctx->watchError = "watch failed: ";
            if (message) ctx->watchError.append(message, std::min<size_t>(length, 4096));
            else ctx->watchError += "non-string callback error";
            lua_xmove(worker, vm, 1);
            lua_error(vm);
        }
    };
    lua_newtable(state);
    lua_pushcfunction(state, l_watch_add); lua_setfield(state, -2, "add");
    lua_pushcfunction(state, l_watch_remove); lua_setfield(state, -2, "remove");
    lua_setglobal(state, "watch");
}

}  // namespace memk::bridge
