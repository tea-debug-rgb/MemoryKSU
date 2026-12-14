#include "bridge_script.h"

#include "bridge.h"
#include <thread>

namespace memk::bridge {
namespace {

// script.stop() -> sets stopRequested and raises a clean stop error
int l_script_stop(lua_State* state) {
    auto* ctx = context(state);
    ctx->stopRequested->store(true);
    return luaL_error(state, "script stopped");
}

// script.state() -> returns table {name, attached, stopping}
int l_script_state(lua_State* state) {
    auto* ctx = context(state);
    lua_createtable(state, 0, 3);
    lua_pushstring(state, ctx != nullptr ? ctx->name.c_str() : "");
    lua_setfield(state, -2, "name");
    lua_pushinteger(state, ctx != nullptr ? static_cast<lua_Integer>(ctx->attached) : 0);
    lua_setfield(state, -2, "attached");
    const bool stopping = ctx != nullptr && ctx->stopRequested->load();
    lua_pushboolean(state, stopping ? 1 : 0);
    lua_setfield(state, -2, "stopping");
    return 1;
}

}  // namespace

int sleep(lua_State* state) {
    const lua_Integer ms = luaL_checkinteger(state, 1);
    if (ms < 0 || ms > 10000) return luaL_argerror(state, 1, "sleep must be 0..10000 milliseconds");
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    do {
        script::checkCancellation(state);
        if (std::chrono::steady_clock::now() >= end) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    } while (true);
    return 0;
}

void registerScript(lua_State* state) {
    lua_newtable(state);
    lua_pushcfunction(state, l_script_stop);
    lua_setfield(state, -2, "stop");
    lua_pushcfunction(state, l_script_state);
    lua_setfield(state, -2, "state");
    lua_pushcfunction(state, sleep);
    lua_setfield(state, -2, "sleep");
    lua_setglobal(state, "script");
}

}  // namespace memk::bridge
