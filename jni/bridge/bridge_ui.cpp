#include "bridge_ui.h"

#include <string>

#include "bridge.h"
#include "script/activity.h"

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

// Lua strings may contain NUL and arbitrary bytes; always use their actual lengths.
// https://www.lua.org/manual/5.4/manual.html#luaL_checklstring
// https://www.lua.org/manual/5.4/manual.html#luaL_argerror
std::string_view text(lua_State* state, int argument, size_t limit) {
    size_t length = 0;
    const char* bytes = luaL_checklstring(state, argument, &length);
    const std::string_view value(bytes, length);
    if (length > limit) luaL_argerror(state, argument, "overlay text exceeds byte limit");
    if (value.find('\0') != std::string_view::npos)
        luaL_argerror(state, argument, "overlay text must not contain NUL bytes");
    if (!script::validUtf8(value)) luaL_argerror(state, argument, "overlay text must be valid UTF-8");
    return value;
}

int submit(lua_State* state, const char* kind, std::string_view title, std::string_view body) {
    if (!requireOverlay(state)) return 0;
    script::checkCancellation(state);
    auto* ctx = context(state);
    const char* error = ctx->overlay ? ctx->overlay(kind, title, body)
                                     : "front-end unavailable: no active overlay session";
    if (error != nullptr) return luaL_error(state, "%s", error);
    // https://www.lua.org/manual/5.4/manual.html#lua_pushboolean
    lua_pushboolean(state, 1);
    return 1;
}

// ui.toast(msg): at most 2048 UTF-8 bytes.
int l_ui_toast(lua_State* state) {
    const auto body = text(state, 1, 2048);
    return submit(state, "toast", {}, body);
}

// ui.notify(title, body): at most 256 / 2048 UTF-8 bytes.
int l_ui_notify(lua_State* state) {
    const auto title = text(state, 1, 256);
    const auto body = text(state, 2, 2048);
    return submit(state, "notify", title, body);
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
