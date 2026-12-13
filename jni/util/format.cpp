#include "format.h"

#include <cstdarg>
#include <cstdio>
#include <vector>

namespace memk {

std::string format(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);

    va_list probe;
    va_copy(probe, args);
    const int needed = std::vsnprintf(nullptr, 0, fmt, probe);
    va_end(probe);

    std::string result;
    if (needed > 0) {
        std::vector<char> buffer(static_cast<size_t>(needed) + 1);
        std::vsnprintf(buffer.data(), buffer.size(), fmt, args);
        result.assign(buffer.data(), static_cast<size_t>(needed));
    }
    va_end(args);
    return result;
}

}  // namespace memk
