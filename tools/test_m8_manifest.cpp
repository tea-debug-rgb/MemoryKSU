// Host-only parser/permission edges. No files are read/written and no process is targeted.
#include "script/manifest.h"
#include "perms/engine.h"
#include <cassert>
#include <string>

int main() {
    using namespace memk;
    script::Manifest manifest;
    std::string error;
    assert(script::parseManifest("name = budget\n", manifest, error));
    assert(manifest.runtimeSeconds == 30);
    for (const char* value : {"1", "3600"}) {
        assert(script::parseManifest(std::string("name = budget\nruntime_seconds = ") + value + "\n", manifest, error));
        assert(manifest.runtimeSeconds == static_cast<unsigned>(std::stoul(value)));
    }
    for (const char* value : {"0", "3601", "-1", "+1", "1.5", "1e2", "4294967296", "", "30 seconds"}) {
        assert(!script::parseManifest(std::string("name = budget\nruntime_seconds = ") + value + "\n", manifest, error));
        assert(manifest.name.empty());
    }
    assert(!script::parseManifest("name = budget\nruntime_seconds = 1\nruntime_seconds = 2\n", manifest, error));
    assert(script::parseManifest("name = budget\ncapability = time-unlimited\ncapability = mcp-run\nruntime_seconds = 1\n", manifest, error));
    assert(manifest.capabilities == 24);
    // Merely requesting unlimited/agent runs must never bypass an unloaded/no-grant store.
    perms::Store store;
    perms::Engine engine("budget", manifest, store);
    assert(!engine.allows(perms::Capability::TimeUnlimited, ""));
    assert(!engine.allows(perms::Capability::McpRun, ""));
    assert(!script::parseManifest("name = budget\ncapability = time-unlimited\ncapability = time-unlimited\n", manifest, error));
}
