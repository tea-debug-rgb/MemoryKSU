// Lua C bindings: the only way a script reaches the daemon (AGENTS.md §4.1, §5.1).
//
// Every function follows the same order: check arguments, ask the permission engine, act.
// A refusal raises a Lua error carrying "permission denied: <reason>", so a script can
// pcall() it and the console shows exactly what was missing.
#pragma once

#include <string>

#include "script/lua_include.h"
#include "script/host.h"

namespace memk::bridge {

// Pushes the bridge tables (proc, mem, log, ui, io, script) into the globals of `state`
// and pins `context` for the lifetime of the state. Returns false on a Lua error.
bool registerAll(lua_State* state, script::ScriptContext* context);

// The ScriptContext of the running state (internal to the bridge).
script::ScriptContext* context(lua_State* state);

// Raises a Lua error "permission denied: <reason>" from a refused call.
int permissionDenied(lua_State* state, const std::string& reason);

}  // namespace memk::bridge
