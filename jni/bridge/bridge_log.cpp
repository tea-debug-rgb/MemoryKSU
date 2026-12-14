#include "bridge_log.h"

#include <cstring>
#include <string>

#include "bridge.h"
#include "log/log.h"

namespace memk::bridge {
namespace {

int emitLog(lua_State* state, const char* levelTag, log::Level level) {
    size_t tagSize = 0, messageSize = 0;
    const char* tag = luaL_checklstring(state, 1, &tagSize);
    const char* msg = luaL_checklstring(state, 2, &messageSize);
    if (tagSize > 128 || messageSize > 4096) return luaL_error(state, "log tag/message exceed 128/4096 bytes");
    if (memchr(tag, '\0', tagSize) || memchr(msg, '\0', messageSize))
        return luaL_error(state, "log strings cannot contain NUL bytes");
    script::checkCancellation(state);

    auto* ctx = context(state);
    std::string reason;
    if (ctx == nullptr || ctx->engine == nullptr ||
        ctx->engine->check(perms::Capability::Logs, "", reason) != perms::Decision::Allowed) {
        return permissionDenied(state, reason.empty() ? "logs capability not granted" : reason);
    }
    if (ctx->log) {
        ctx->log(levelTag, tag, msg);
    }
    log::logf(level, "[lua:%s/%s] %s", ctx->name.c_str(), tag, msg);
    return 0;
}

int l_log_i(lua_State* state) { return emitLog(state, "I", log::Level::Info); }
int l_log_w(lua_State* state) { return emitLog(state, "W", log::Level::Warn); }
int l_log_e(lua_State* state) { return emitLog(state, "E", log::Level::Error); }

}  // namespace

void registerLog(lua_State* state) {
    lua_newtable(state);
    lua_pushcfunction(state, l_log_i);
    lua_setfield(state, -2, "i");
    lua_pushcfunction(state, l_log_w);
    lua_setfield(state, -2, "w");
    lua_pushcfunction(state, l_log_e);
    lua_setfield(state, -2, "e");
    lua_setglobal(state, "log");
    lua_pushcfunction(state, [](lua_State* inner) -> int {
        luaL_checkstring(inner, 1);
        lua_pushliteral(inner, "print");
        lua_insert(inner, 1);
        return l_log_i(inner);
    });
    lua_setglobal(state, "print");
}

}  // namespace memk::bridge
