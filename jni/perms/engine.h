// Every script capability is checked against its requests and the current approval store.
#pragma once

#include <string>
#include <string_view>

#include "script/manifest.h"
#include "store.h"

namespace memk::perms {

enum class Capability : unsigned char { Read, Write, Logs, Overlay, SandboxIo, TimeUnlimited, McpRun };
enum class Decision : unsigned char { Allowed, NoGrant, NotTarget };

class Engine {
public:
    // The store must outlive the engine. Revocation applies to the very next check.
    Engine(std::string name, script::Manifest manifest, Store& store);

    Decision check(Capability capability, std::string_view package, std::string& reason) const;
    bool allows(Capability capability, std::string_view package) const;

    const std::string& script() const { return name_; }
    const script::Manifest& manifest() const { return manifest_; }

private:
    std::string name_;
    script::Manifest manifest_;
    Store& store_;
};

const char* decisionName(Decision decision);

}  // namespace memk::perms
