// io.* bindings (script sandbox directory only).
#pragma once

struct lua_State;
namespace memk::bridge {
void registerIo(lua_State* state);
}  // namespace memk::bridge
