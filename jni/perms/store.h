// Root-owned approval database; manifests only request permissions.
#pragma once

#include <map>
#include <mutex>
#include <string>

namespace memk::perms {

struct ScriptGrants {
    bool enabled = false;
    std::map<std::string, unsigned> packages;  // package -> Read (1) | Write (2)
    unsigned capabilities = 0;                // script::Capability bits
};

class Store {
public:
    Store() = default;
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    // Missing grants.conf is empty. Any other failure discards ALL in-memory grants.
    // Call successfully before mutations; a corrupt store cannot be overwritten implicitly.
    bool load(std::string& error);
    ScriptGrants grants(const std::string& name) const;
    bool setGrants(const std::string& name, const ScriptGrants& grants, std::string& error);
    bool remove(const std::string& name, std::string& error);
    std::map<std::string, ScriptGrants> all() const;

private:
    friend class Engine;
    bool saveUnlocked(std::string& error) const;

    mutable std::mutex mutex_;
    std::map<std::string, ScriptGrants> grants_;
    bool loaded_ = false;
};

}  // namespace memk::perms
