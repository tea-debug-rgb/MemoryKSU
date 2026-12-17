#pragma once
#include <atomic>
#include <string>
#include <thread>
#include <vector>
#include "script/scheduler.h"
#include "mcp/http.h"
namespace memk::ipc {
inline constexpr const char* kSocket = "/data/adb/memoryksu/run/control.sock";
class Server {
public:
    ~Server();
    bool start(std::string& error);
    void stop();
private:
    void serve();
    int fd_ = -1;
    std::atomic_bool stopping_{false};
    std::thread thread_;
    script::Scheduler scheduler_;
    // Destroy the MCP handler worker before the scheduler it calls.
    mcp::Server mcp_;
};
// Sends argv to the daemon, prints its JSON reply. No shell is ever evaluated.
int request(const std::vector<std::string>& args);
}  // namespace memk::ipc
