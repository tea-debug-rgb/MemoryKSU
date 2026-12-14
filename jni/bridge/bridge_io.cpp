#include "bridge_io.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <cerrno>
#include <cstring>
#include "bridge.h"
#include "util/files.h"
namespace memk::bridge {
namespace {
constexpr size_t kLimit = 1u << 20;
std::string filename(lua_State* state) {
    size_t size = 0;
    const char* text = luaL_checklstring(state, 1, &size);
    if (size == 0 || size > 128 || text[0] == '.' || memchr(text, '\0', size) != nullptr)
        luaL_argerror(state, 1, "expected a plain filename, 1..128 bytes, not starting with '.'");
    for (size_t i = 0; i < size; ++i) {
        const unsigned char c = text[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            luaL_argerror(state, 1, "filename may contain only letters, digits, dot, underscore and hyphen");
    }
    return std::string(text, size);
}
void requireIo(lua_State* state) {
    script::checkCancellation(state);
    auto* ctx = context(state);
    std::string reason;
    if (ctx->engine->check(perms::Capability::SandboxIo, "", reason) != perms::Decision::Allowed)
        permissionDenied(state, reason);
}
int readfile(lua_State* state) {
    const std::string name = filename(state);
    requireIo(state);
    auto* ctx = context(state);
    std::string content, error;
    // Parent data directory is private and cannot be changed by script code.
    if (!readRegular(ctx->sandboxDir + "/" + name, kLimit, content, error)) return luaL_error(state, "%s", error.c_str());
    lua_pushlstring(state, content.data(), content.size());
    return 1;
}
int writefile(lua_State* state) {
    const std::string name = filename(state);
    size_t size = 0;
    const char* data = luaL_checklstring(state, 2, &size);
    if (size > kLimit) return luaL_argerror(state, 2, "payload exceeds 1 MiB");
    requireIo(state);
    auto* ctx = context(state);
    std::string error;
    if (!writeAtomic(ctx->sandboxDir, name, std::string_view(data, size), error)) return luaL_error(state, "%s", error.c_str());
    lua_pushboolean(state, 1);
    return 1;
}
}
void registerIo(lua_State* state) {
    lua_newtable(state);
    lua_pushcfunction(state, readfile); lua_setfield(state, -2, "readfile");
    lua_pushcfunction(state, writefile); lua_setfield(state, -2, "writefile");
    lua_setglobal(state, "io");
}
}  // namespace memk::bridge
