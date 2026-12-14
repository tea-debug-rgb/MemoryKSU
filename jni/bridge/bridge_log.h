// log.* bindings.
#pragma once

struct lua_State;
namespace memk::bridge {
void registerLog(lua_State* state);
}  // namespace memk::bridge
