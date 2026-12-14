#include "bridge_ui.h"

#include <string>

#include "bridge.h"
#include "log/log.h"

namespace memk::bridge {
namespace {

bool requireOverlay(lua_State* state) {
    auto* ctx = context(state);
    std::string reason;
    if (ctx == nullptr || ctx->engine == nullptr ||
        ctx->engine->check(perms::Capability::Overlay, "", reason) != perms::Decision::Allowed) {
        permissionDenied(state, reason.empty() ? "overlay capability not granted" : reason);
        return false;
    }
    return true;
}

// ui.toast(msg)
int l_ui_toast(lua_State* state) {
    const char* msg = luaL_checkstring(state, 1);
    if (!requireOverlay(state)) return 0;
    (void)msg;
    return luaL_error(state, "front-end unavailable: overlay delivery requires M4");
}

// ui.notify(title, body)
int l_ui_notify(lua_State* state) {
    const char* title = luaL_checkstring(state, 1);
    const char* body = luaL_checkstring(state, 2);
    if (!requireOverlay(state)) return 0;
    (void)title;
    (void)body;
    return luaL_error(state, "front-end unavailable: overlay delivery requires M4");
}

}  // namespace

void registerUi(lua_State* state) {
    lua_newtable(state);
    lua_pushcfunction(state, l_ui_toast);
    lua_setfield(state, -2, "toast");
    lua_pushcfunction(state, l_ui_notify);
    lua_setfield(state, -2, "notify");
    lua_setglobal(state, "ui");
}

}  // namespace memk::bridge
