// script.* bindings.
#pragma once

struct lua_State;
namespace memk::bridge {
void registerScript(lua_State* state);
}  // namespace memk::bridge
