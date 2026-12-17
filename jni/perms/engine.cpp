#include "engine.h"

#include <algorithm>
#include <utility>

namespace memk::perms {

Engine::Engine(std::string name, script::Manifest manifest, Store& store)
    : name_(std::move(name)), manifest_(std::move(manifest)), store_(store) {}

Decision Engine::check(Capability capability, std::string_view package, std::string& reason) const {
    reason.clear();
    // Read the live entry under the store's mutex, without copying its package map.
    std::lock_guard<std::mutex> lock(store_.mutex_);
    const auto entry = store_.grants_.find(name_);
    if (!store_.loaded_ || entry == store_.grants_.end() || !entry->second.enabled) {
        reason = "the script is not enabled by the user";
        return Decision::NoGrant;
    }
    if (name_ != manifest_.name || !script::validScriptName(name_)) {
        reason = "the script identity does not match its manifest";
        return Decision::NoGrant;
    }
    const ScriptGrants& granted = entry->second;
    switch (capability) {
        case Capability::Read:
        case Capability::Write: {
            if (std::find(manifest_.targets.begin(), manifest_.targets.end(), package) == manifest_.targets.end()) {
                reason = "the package is not a declared target";
                return Decision::NotTarget;
            }
            const unsigned needed = capability == Capability::Read ? 1u : 2u;
            const auto requested = std::find_if(manifest_.requested.begin(), manifest_.requested.end(),
                [package](const auto& item) { return item.first == package; });
            if (requested == manifest_.requested.end() || (requested->second & needed) == 0) {
                reason = capability == Capability::Read ? "the script does not request read access to this package"
                                                      : "the script does not request write access to this package";
                return Decision::NotTarget;
            }
            const auto approved = granted.packages.find(requested->first);
            if (approved == granted.packages.end() || (approved->second & needed) == 0) {
                reason = capability == Capability::Read ? "the user has not granted read access to this package"
                                                      : "the user has not granted write access to this package";
                return Decision::NoGrant;
            }
            return Decision::Allowed;
        }
        case Capability::Logs:
        case Capability::Overlay:
        case Capability::SandboxIo:
        case Capability::TimeUnlimited:
        case Capability::McpRun: {
            const unsigned bit = capability == Capability::Logs ? 1u : capability == Capability::Overlay ? 2u :
                capability == Capability::SandboxIo ? 4u : capability == Capability::TimeUnlimited ? 8u : 16u;
            if ((manifest_.capabilities & bit) == 0) {
                reason = std::string("the script does not request the ") + script::capabilityName(bit) + " capability";
                return Decision::NotTarget;
            }
            if ((granted.capabilities & bit) == 0) {
                reason = std::string("the user has not granted the ") + script::capabilityName(bit) + " capability";
                return Decision::NoGrant;
            }
            return Decision::Allowed;
        }
    }
    reason = "unknown capability";
    return Decision::NoGrant;
}

bool Engine::allows(Capability capability, std::string_view package) const {
    std::string ignored;
    return check(capability, package, ignored) == Decision::Allowed;
}

const char* decisionName(Decision decision) {
    switch (decision) {
        case Decision::Allowed: return "allowed";
        case Decision::NoGrant: return "no-grant";
        case Decision::NotTarget: return "not-target";
    }
    return "unknown";
}

}  // namespace memk::perms
