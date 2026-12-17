// Line-based manifest.conf next to script.lua. All permissions here are requests.
// Printable ASCII only, LF-separated; blank lines and full-line '#' comments are allowed.
//
//   name = com.example.demo       required unique script id (1..64 ASCII characters)
//   version = 1.0                 optional display text, at most once
//   description = Demo            optional display text, at most once
//   target = com.example.app      repeatable, 0..16 distinct packages
//   read = com.example.app        read request for a declared target
//   write = com.example.app       write request for a declared target
//   capability = logs             logs | overlay | sandbox-io | time-unlimited | mcp-run
//   runtime_seconds = 30          optional integer 1..3600
//
// Unknown keys, duplicate declarations, empty values and malformed requests are errors.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace memk::script {

enum class Capability : unsigned { Logs = 1u, Overlay = 2u, SandboxIo = 4u, TimeUnlimited = 8u, McpRun = 16u };
constexpr unsigned kAllCapabilities = 31;

bool capabilityFromName(std::string_view name, unsigned& bit);
const char* capabilityName(unsigned bit);

struct Manifest {
    std::string name;
    std::string version;
    std::string description;
    std::vector<std::string> targets;
    std::map<std::string, unsigned> requested;
    unsigned capabilities = 0;
    unsigned runtimeSeconds = 30;
};

// Failures leave manifest empty, never partially populated.
bool parseManifest(std::string_view text, Manifest& manifest, std::string& error);
bool loadManifest(const std::string& directory, Manifest& manifest, std::string& error);

// Names cannot contain separators, start with '.', or contain '..'. No locale-dependent rules.
bool validScriptName(std::string_view name);
bool validPackageName(std::string_view name);

}  // namespace memk::script
