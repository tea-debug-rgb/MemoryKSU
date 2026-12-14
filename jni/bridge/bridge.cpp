#include "bridge.h"

#include <string>

#include "bridge_mem.h"
#include "bridge_io.h"
#include "bridge_log.h"
#include "bridge_script.h"
#include "bridge_ui.h"
#include "util/format.h"

namespace memk::bridge {
namespace {

// Registry key the context pointer is stored under; its address is the key.
int g_contextKey = 0;

}  // namespace

script::ScriptContext* context(lua_State* state) {
    lua_rawgetp(state, LUA_REGISTRYINDEX, &g_contextKey);
    auto* found = static_cast<script::ScriptContext*>(lua_touserdata(state, -1));
    lua_pop(state, 1);
    return found;
}

int permissionDenied(lua_State* state, const std::string& reason) {
    auto* ctx = context(state);
    if (ctx != nullptr && ctx->permissionDenied) ctx->permissionDenied(reason);
    return luaL_error(state, "permission denied: %s", reason.c_str());
}

bool registerAll(lua_State* state, script::ScriptContext* scriptContext) {
    lua_pushlightuserdata(state, scriptContext);
    lua_rawsetp(state, LUA_REGISTRYINDEX, &g_contextKey);

    registerProc(state);
    registerMem(state);
    registerLog(state);
    registerUi(state);
    registerIo(state);
    registerScript(state);
    return true;
}

}  // namespace memk::bridge
