#pragma once
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "activity.h"
#include "host.h"
#include "manifest.h"
#include "perms/engine.h"
#include "mcp/json.h"
namespace memk::script {
constexpr const char* kScriptsDir = "/data/adb/memoryksu/scripts";
struct Reply { bool ok; std::string json; };
// One instance owned by the daemon. IPC and MCP serialize installed bundles, reviews and
// grant administration. Memory operations and VMs use independently checked live grants.
class Scheduler {
public:
    ~Scheduler();
    bool init(std::string& error);
    Reply command(const std::vector<std::string>& args);
    void shutdown();
    mcp::Json mcpCall(std::string_view method, const mcp::Json& params, const std::function<bool()>& authorized);
    bool auditMcp(std::string_view event, std::string_view detail, std::string& error);
    void setDocsDirectory(std::string directory);
private:
    struct Run {
        std::atomic_bool stop{false};
        std::atomic_bool running{false};
        std::thread worker;
        std::mutex mutex;
        struct Line { uint64_t seq; int64_t time; std::string text; };
        std::deque<Line> lines;
        uint64_t next = 1;
        std::string id;
        std::string error;
    };
    struct Entry { Manifest manifest; std::string source; std::shared_ptr<Run> run; std::string revision, contentHash; };
    struct Review {
        std::string id, revision, kind, name, bundle, baseHash;
        Manifest manifest;
    };
    bool loadReviews(std::string& error);
    bool saveReviews(std::string& error);
    mcp::Json reviewsJson();
    Reply reviewCommand(const std::vector<std::string>& args);
    bool pendingScript(const std::string& name) const;
    bool requestMemory(const std::string& package, unsigned bits, std::string& error);
    mcp::Json callTool(const std::string& name, const mcp::Json& args, const std::function<bool()>& authorized);
    mcp::Json docsTool(const std::string& name, const mcp::Json& args);
    std::mutex managerMutex_;
    std::map<std::string, Review> reviews_;
    std::string docsDirectory_;
    struct Upload {
        std::string token, bytes;
        size_t total = 0;
        std::chrono::steady_clock::time_point deadline;
    };
    Reply execute(const std::vector<std::string>& args);
    struct OverlayEvent { std::string script, revision, kind, title, body; };
    void expireOverlay();  // overlayMutex_ held
    bool setGrants(const std::string& name, const perms::ScriptGrants& grants, std::string& error);
    bool removeGrants(const std::string& name, std::string& error);
    void discardOverlay(const std::string& name);  // overlayMutex_ held
    bool install(const std::string& source, std::string& error);
    bool installBundle(const std::string& bundle, std::string& name, std::string& error);
    std::string uniqueId();
    std::string console(const Entry& entry, uint64_t after, const std::string& runId);
    bool start(const std::string& name, std::string& error);
    void stop(Entry& entry);
    std::string describe(const std::string& name, const Entry& entry, bool console = true);
    // Lock order: overlayMutex_ -> Store mutex. Never join workers while holding it.
    // entries_ requires managerMutex_; VM workers capture their immutable revision.
    std::mutex overlayMutex_;
    std::deque<OverlayEvent> overlayEvents_;
    std::string overlayToken_;
    std::chrono::steady_clock::time_point overlayDeadline_{};
    std::map<std::string, Entry> entries_;
    perms::Store store_;
    Activity activity_;
    Upload upload_;
    std::string session_;
    uint64_t serial_ = 0;
};
}  // namespace memk::script
