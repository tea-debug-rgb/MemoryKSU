// JSON output helpers. The daemon only emits JSON; it never parses any.
#pragma once

#include <string>
#include <string_view>

namespace memk {

// `text` as a JSON string literal, quotes included, with the escapes JSON requires.
std::string jsonString(std::string_view text);

}  // namespace memk
