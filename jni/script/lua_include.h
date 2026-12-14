// Official Lua 5.4 (https://www.lua.org/manual/5.4/), pristine sources in jni/lua54.
// Both the library and bindings use C++ linkage and exception unwinding.
#pragma once

// Lua is compiled as C++ so its protected errors unwind C++ RAII objects in bindings.
// The pristine source supports this directly (manual §4.6, ldo.c LUAI_THROW).
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
