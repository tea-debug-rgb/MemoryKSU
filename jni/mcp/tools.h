#pragma once
#include <string>
#include <string_view>
#include "json.h"
namespace memk::mcp {
// SHA-256 over exact bundle bytes, including manifest length framing.
std::string contentHash(std::string_view text);
Json toolSchemas();
Json toolResult(Json value, bool error = false);
}
