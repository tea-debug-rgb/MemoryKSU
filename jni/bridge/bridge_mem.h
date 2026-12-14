// proc.* and mem.* bindings.
#pragma once

struct lua_State;
namespace memk::bridge {
void registerProc(lua_State* state);
void registerMem(lua_State* state);
}  // namespace memk::bridge
