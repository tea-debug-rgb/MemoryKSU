// printf-style string formatting with compiler-checked format strings.
#pragma once

#include <string>

namespace memk {

// Formats like printf. Call sites are checked by the compiler (-Werror=format), which is
// why every format string in the daemon is a literal.
std::string format(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

}  // namespace memk
