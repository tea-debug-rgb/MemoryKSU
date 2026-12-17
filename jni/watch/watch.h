#pragma once
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
namespace memk::watch {
struct Entry {
    uint64_t id = 0, address = 0, startTime = 0;
    int pid = 0, callback = -2;
    std::string type, previous;
    std::chrono::milliseconds interval{100};
    std::chrono::steady_clock::time_point next;
};
// Never accessed outside the owning Lua worker. Lua registry references keep
// callbacks alive; lua_close releases all references on stop/error/VM disposal.
struct State {
    std::array<Entry, 64> entries;
    uint64_t nextId = 1;
    size_t count = 0;
    int worker = -2;
};
}
