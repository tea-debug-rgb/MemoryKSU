// Pure production deadline-policy check; no elapsed 120-second run required.
#include "script/host.h"
#include <cassert>
#include <chrono>
int main() {
    using namespace std::chrono;
    memk::script::ScriptContext context;
    const steady_clock::time_point started{};
    context.deadline = started + seconds(120);
    assert(!memk::script::runtimeLimitExceeded(context, started + seconds(119)));
    assert(!memk::script::runtimeLimitExceeded(context, context.deadline - nanoseconds(1)));
    assert(memk::script::runtimeLimitExceeded(context, context.deadline));
    assert(memk::script::runtimeLimitExceeded(context, started + seconds(121)));
    bool granted = true;
    context.unlimited = [&] { return granted; };
    assert(!memk::script::runtimeLimitExceeded(context, started + hours(24)));
    granted = false;
    assert(memk::script::runtimeLimitExceeded(context, started + hours(24)));
    assert(!memk::script::runtimeLimitExceeded(context, started + seconds(119)));
    assert(context.deadline == started + seconds(120));
}
