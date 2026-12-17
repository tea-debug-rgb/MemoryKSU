// Bounded in-repo JSON for the MCP transport; no third-party parser.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace memk::mcp {
struct Json {
    enum class Kind { Null, Boolean, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool boolean = false;
    std::string text;
    std::vector<Json> array;
    std::map<std::string, Json> object;
    static Json null();
    static Json booleanValue(bool value);
    static Json number(std::string value);
    static Json integer(int64_t value);
    static Json string(std::string value);
    static Json list(std::vector<Json> value = {});
    static Json dict(std::map<std::string, Json> value = {});
    const Json* get(std::string_view key) const;
    bool is(Kind value) const { return kind == value; }
    std::string dump() const;
};
bool parseJson(std::string_view input, Json& value, std::string& error);
}  // namespace memk::mcp
