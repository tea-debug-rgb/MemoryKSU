#include "manifest.h"

#include <algorithm>
#include <charconv>
#include <utility>

#include "../util/append_file.h"
#include "../util/format.h"

namespace memk::script {
namespace {

constexpr size_t kManifestLimit = 64u << 10;
constexpr size_t kMaxTargets = 16;
constexpr size_t kMaxName = 64;

bool asciiLetter(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool asciiDigit(char c) {
    return c >= '0' && c <= '9';
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    return text;
}

}  // namespace

bool validPackageName(std::string_view name) {
    if (name.empty() || name.size() > 255) return false;
    bool segmentStart = true;
    for (const char c : name) {
        if (c == '.') {
            if (segmentStart) return false;
            segmentStart = true;
        } else {
            if (segmentStart ? !asciiLetter(c) : !(asciiLetter(c) || asciiDigit(c) || c == '_')) return false;
            segmentStart = false;
        }
    }
    return !segmentStart;
}

bool validScriptName(std::string_view name) {
    if (name.empty() || name.size() > kMaxName || name.front() == '.' || name.find("..") != std::string_view::npos) return false;
    for (const char c : name) {
        if (!asciiLetter(c) && !asciiDigit(c) && c != '.' && c != '_' && c != '-') return false;
    }
    return true;
}

bool capabilityFromName(std::string_view name, unsigned& bit) {
    bit = 0;
    if (name == "logs") bit = static_cast<unsigned>(Capability::Logs);
    else if (name == "overlay") bit = static_cast<unsigned>(Capability::Overlay);
    else if (name == "sandbox-io") bit = static_cast<unsigned>(Capability::SandboxIo);
    else if (name == "time-unlimited") bit = static_cast<unsigned>(Capability::TimeUnlimited);
    else if (name == "mcp-run") bit = static_cast<unsigned>(Capability::McpRun);
    else return false;
    return true;
}

const char* capabilityName(unsigned bit) {
    switch (bit) {
        case static_cast<unsigned>(Capability::Logs): return "logs";
        case static_cast<unsigned>(Capability::Overlay): return "overlay";
        case static_cast<unsigned>(Capability::SandboxIo): return "sandbox-io";
        case static_cast<unsigned>(Capability::TimeUnlimited): return "time-unlimited";
        case static_cast<unsigned>(Capability::McpRun): return "mcp-run";
        default: return "?";
    }
}

bool parseManifest(std::string_view text, Manifest& manifest, std::string& error) {
    manifest = Manifest {};
    error.clear();
    if (text.size() > kManifestLimit) {
        error = "manifest exceeds 64 KiB";
        return false;
    }
    for (const unsigned char c : text) {
        if (c != '\n' && (c < 0x20 || c > 0x7e)) {
            error = "manifest must contain only printable ASCII and LF line separators";
            return false;
        }
    }

    Manifest parsed;
    unsigned scalars = 0;
    size_t position = 0;
    size_t lineNumber = 0;
    while (position < text.size()) {
        const size_t end = text.find('\n', position);
        const std::string_view line = trim(text.substr(position, (end == std::string_view::npos ? text.size() : end) - position));
        position = end == std::string_view::npos ? text.size() : end + 1;
        ++lineNumber;
        if (line.empty() || line.front() == '#') continue;
        const auto fail = [&](const char* message) {
            error = format("line %zu: %s", lineNumber, message);
            return false;
        };
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) return fail("expected key = value");
        const std::string_view key = trim(line.substr(0, equals));
        const std::string_view value = trim(line.substr(equals + 1));
        if (value.empty()) return fail("expected a nonempty value");

        if (key == "name" || key == "version" || key == "description") {
            const unsigned scalar = key == "name" ? 1u : key == "version" ? 2u : 4u;
            if ((scalars & scalar) != 0) return fail("duplicate scalar key");
            scalars |= scalar;
            if (key == "name") {
                if (!validScriptName(value)) return fail("invalid script name (1..64 ASCII letters, digits, '.', '_' or '-'; no leading '.' or '..')");
                parsed.name = value;
            } else if (key == "version") {
                parsed.version = value;
            } else {
                parsed.description = value;
            }
        } else if (key == "runtime_seconds") {
            if ((scalars & 8u) != 0) return fail("duplicate runtime_seconds");
            scalars |= 8u;
            unsigned seconds = 0;
            const auto result = std::from_chars(value.data(), value.data() + value.size(), seconds);
            if (result.ec != std::errc{} || result.ptr != value.data() + value.size() || seconds < 1 || seconds > 3600)
                return fail("runtime_seconds must be an unsigned integer 1..3600");
            parsed.runtimeSeconds = seconds;
        } else if (key == "target" || key == "read" || key == "write") {
            if (!validPackageName(value)) return fail("invalid package name");
            if (key == "target") {
                if (std::find(parsed.targets.begin(), parsed.targets.end(), value) != parsed.targets.end()) return fail("duplicate target");
                if (parsed.targets.size() >= kMaxTargets) return fail("at most 16 targets are allowed");
                parsed.targets.emplace_back(value);
            } else {
                const unsigned bit = key == "read" ? 1u : 2u;
                unsigned& bits = parsed.requested[std::string(value)];
                if ((bits & bit) != 0) return fail("duplicate package permission request");
                bits |= bit;
            }
        } else if (key == "capability") {
            unsigned bit = 0;
            if (!capabilityFromName(value, bit)) return fail("unknown capability (expected logs, overlay, sandbox-io, time-unlimited or mcp-run)");
            if ((parsed.capabilities & bit) != 0) return fail("duplicate capability request");
            parsed.capabilities |= bit;
        } else {
            return fail("unknown manifest key");
        }
    }
    if (parsed.name.empty()) {
        error = "the manifest has no name";
        return false;
    }
    for (const auto& requested : parsed.requested) {
        if (std::find(parsed.targets.begin(), parsed.targets.end(), requested.first) == parsed.targets.end()) {
            error = "permissions requested for an undeclared target: " + requested.first;
            return false;
        }
    }
    std::sort(parsed.targets.begin(), parsed.targets.end());
    manifest = std::move(parsed);
    return true;
}

bool loadManifest(const std::string& directory, Manifest& manifest, std::string& error) {
    manifest = Manifest {};
    error.clear();
    const std::string path = directory + "/" + "manifest.conf";
    std::string text;
    if (!readFile(path, kManifestLimit, text, error)) return false;
    if (!parseManifest(text, manifest, error)) {
        error = path + ": " + error;
        return false;
    }
    return true;
}

}  // namespace memk::script
