#include "host.h"

#include <cstdlib>
#include <thread>

#include "bridge/bridge.h"

namespace memk::script {
namespace {
constexpr size_t kHeapLimit = 64u << 20;

// pcall cannot swallow cancellation: after the protected body returns (even with an
// error), cancellation propagates through each surrounding pcall to the host.
int safePcall(lua_State* state) {
    checkCancellation(state);
    const int count = lua_gettop(state);
    luaL_checkany(state, 1);
    const int status = lua_pcall(state, count - 1, LUA_MULTRET, 0);
    checkCancellation(state);
    lua_pushboolean(state, status == LUA_OK);
    lua_insert(state, 1);
    return lua_gettop(state);
}
void hook(lua_State* state, lua_Debug*) { checkCancellation(state); }
int drainWatches(lua_State* state) {
    auto* ctx = bridge::context(state);
    while (ctx->watches && ctx->watches->count) {
        checkCancellation(state);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return 0;
}
}  // namespace

void checkCancellation(lua_State* state) {
    const auto* ctx = bridge::context(state);
    if (ctx == nullptr) return;
    if (ctx->stopRequested && ctx->stopRequested->load()) luaL_error(state, "script stopped");
    if (runtimeLimitExceeded(*ctx, std::chrono::steady_clock::now()))
        luaL_error(state, "script runtime limit exceeded");
    if (!ctx->watchError.empty()) luaL_error(state, "%s", ctx->watchError.c_str());
    if (ctx->watches && ctx->watches->count && ctx->pollWatches && !ctx->pollingWatches)
        ctx->pollWatches(state);
}
Host::~Host() { if (state_ != nullptr) lua_close(state_); }

void* Host::allocate(void* opaque, void* pointer, size_t oldSize, size_t newSize) {
    auto* host = static_cast<Host*>(opaque);
    // lua_Alloc: oldSize is a type tag, NOT a byte count, for a null pointer.
    if (pointer == nullptr) oldSize = 0;
    if (newSize == 0) {
        std::free(pointer);
        host->used_ -= oldSize;
        return nullptr;
    }
    if (newSize > oldSize && newSize - oldSize > kHeapLimit - host->used_) return nullptr;
    void* result = std::realloc(pointer, newSize);
    if (result != nullptr) host->used_ = host->used_ - oldSize + newSize;
    return result;
}

int Host::initialize(lua_State* state) {
    auto* host = static_cast<Host*>(lua_touserdata(state, 1));
    const luaL_Reg libraries[] = {{"_G", luaopen_base}, {"table", luaopen_table},
                                 {"string", luaopen_string}, {"math", luaopen_math}, {"utf8", luaopen_utf8}};
    for (const auto& library : libraries) {
        luaL_requiref(state, library.name, library.func, 1);
        lua_pop(state, 1);
    }
    // No OS access, module loading, alternate VMs, binary chunks or arbitrary finalizers.
    // Removing metatable mutation prevents unbounded __gc/__close callbacks at VM teardown.
    for (const char* name : {"dofile", "loadfile", "load", "require", "xpcall", "setmetatable",
                             "getmetatable", "collectgarbage", "warn"}) {
        lua_pushnil(state);
        lua_setglobal(state, name);
    }
    lua_getglobal(state, "string");
    lua_pushnil(state);
    lua_setfield(state, -2, "dump");
    lua_pop(state, 1);
    lua_pushcfunction(state, safePcall);
    lua_setglobal(state, "pcall");
    bridge::registerAll(state, &host->context_);
    return 0;
}

bool Host::create(ScriptContext ctx, std::string& error) {
    if (state_ != nullptr) { lua_close(state_); state_ = nullptr; }
    context_ = std::move(ctx);
    used_ = 0;
    state_ = lua_newstate(allocate, this);
    if (state_ == nullptr) { error = "cannot allocate Lua state"; return false; }
    lua_pushcfunction(state_, initialize);
    lua_pushlightuserdata(state_, this);
    if (lua_pcall(state_, 1, 0, 0) != LUA_OK) {
        error = lua_tostring(state_, -1);
        return false;
    }
    lua_sethook(state_, hook, LUA_MASKCOUNT, 1000);
    return true;
}
bool Host::validate(const std::string& source, std::string& error) {
    const int status = luaL_loadbufferx(state_, source.data(), source.size(), "install", "t");
    if (status != LUA_OK) error = lua_tostring(state_, -1);
    lua_pop(state_, 1);
    return status == LUA_OK;
}

bool Host::run(const std::string& name, const std::string& source, std::string& error) {
    int status = luaL_loadbufferx(state_, source.data(), source.size(), name.c_str(), "t");
    if (status == LUA_OK) status = lua_pcall(state_, 0, 0, 0);
    if (status == LUA_OK) {
        lua_pushcfunction(state_, drainWatches);
        status = lua_pcall(state_, 0, 0, 0);
    }
    if (status != LUA_OK) {
        const char* message = lua_tostring(state_, -1);
        error = message != nullptr ? message : "non-string Lua error";
        lua_pop(state_, 1);
        return false;
    }
    return true;
}
}  // namespace memk::script
