#pragma once
#include "jsonrpc.h"
#include <cstdint>
#include <memory>
#include <string>

namespace memk::mcp {
class Server {
public:
    Server();
    ~Server();
    void configure(Handler handler,Audit audit);
    bool enable(const std::string& address,uint16_t port,std::string& error);
    void disable();
    // Terminal teardown: unlike disable(), also waits for the in-flight Handler.
    void shutdown();
    Json status() const;
    Server(const Server&)=delete;
    Server& operator=(const Server&)=delete;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace memk::mcp
