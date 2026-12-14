// Lua contracts: https://www.lua.org/manual/5.4/manual.html#4
#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <string>

#include "lua_include.h"
#include "perms/engine.h"

namespace memk::script {
using LogSink = std::function<void(const char*, const std::string&, const std::string&)>;
struct ScriptContext {
    std::string name;
    std::string sandboxDir;
    perms::Engine* engine = nullptr;
    LogSink log;
    std::function<void(const std::string&)> permissionDenied;
    std::atomic_bool* stopRequested = nullptr;
    pid_t attached = 0;
    uint64_t attachedStart = 0;
    std::chrono::steady_clock::time_point deadline;
};

// Called from both the Lua instruction hook and bounded native operations.
void checkCancellation(lua_State* state);
class Host {
public:
    ~Host();
    Host() = default;
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    bool create(ScriptContext context, std::string& error);
    bool run(const std::string& chunkName, const std::string& source, std::string& error);
    bool validate(const std::string& source, std::string& error);
private:
    static void* allocate(void*, void*, size_t, size_t);
    static int initialize(lua_State*);
    lua_State* state_ = nullptr;
    ScriptContext context_;
    size_t used_ = 0;
};
}  // namespace memk::script
