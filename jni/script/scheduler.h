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
namespace memk::script {
constexpr const char* kScriptsDir = "/data/adb/memoryksu/scripts";
struct Reply { bool ok; std::string json; };
// One instance owned by the daemon. Only the server thread mutates installed bundles and
// grants. Each running script has an independent VM/thread, not access to this manager.
class Scheduler {
public:
    ~Scheduler();
    bool init(std::string& error);
    Reply command(const std::vector<std::string>& args);
    void shutdown();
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
    struct Entry { Manifest manifest; std::string source; std::shared_ptr<Run> run; std::string revision; };
    struct Upload {
        std::string token, bytes;
        size_t total = 0;
        std::chrono::steady_clock::time_point deadline;
    };
    Reply execute(const std::vector<std::string>& args);
    bool install(const std::string& source, std::string& error);
    bool installBundle(const std::string& bundle, std::string& name, std::string& error);
    std::string uniqueId();
    std::string console(const Entry& entry, uint64_t after, const std::string& runId);
    bool start(const std::string& name, std::string& error);
    void stop(Entry& entry);
    std::string describe(const std::string& name, const Entry& entry, bool console = true);
    std::map<std::string, Entry> entries_;
    perms::Store store_;
    Activity activity_;
    Upload upload_;
    std::string session_;
    uint64_t serial_ = 0;
};
}  // namespace memk::script
