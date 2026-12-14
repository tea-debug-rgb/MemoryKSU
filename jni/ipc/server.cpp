#include "server.h"
#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include "util/files.h"
#include "util/json.h"
#include "log/log.h"
namespace memk::ipc {
namespace {
constexpr size_t kMaxFrame = 2u << 20;
bool exchange(int fd, void* buffer, size_t size, bool writing) {
    char* bytes = static_cast<char*>(buffer);
    while (size != 0) {
        const ssize_t count = writing ? send(fd, bytes, size, MSG_NOSIGNAL) : recv(fd, bytes, size, 0);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        bytes += count;
        size -= static_cast<size_t>(count);
    }
    return true;
}
void word(std::string& data, uint32_t value) {
    const uint32_t net = htonl(value);
    data.append(reinterpret_cast<const char*>(&net), sizeof(net));
}
bool take(std::string_view& data, uint32_t& value) {
    if (data.size() < 4) return false;
    memcpy(&value, data.data(), 4); value = ntohl(value); data.remove_prefix(4); return true;
}
bool frame(int fd, std::string& data, bool writing) {
    uint32_t length = writing ? htonl(static_cast<uint32_t>(data.size())) : 0;
    if (!exchange(fd, &length, 4, writing)) return false;
    if (!writing) {
        const size_t size = ntohl(length);
        if (size == 0 || size > kMaxFrame) return false;
        data.resize(size);
    }
    return exchange(fd, data.data(), data.size(), writing);
}
sockaddr_un address() {
    sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    strcpy(addr.sun_path, kSocket);
    return addr;
}
void timeouts(int fd) {
    timeval timeout {2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
}
bool rootPeer(int fd) {
    ucred credentials {};
    socklen_t size = sizeof(credentials);
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &size) == 0 && size == sizeof(credentials) && credentials.uid == 0;
}
}
Server::~Server() { stop(); }
bool Server::start(std::string& error) {
    if (!scheduler_.init(error)) return false;
    fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd_ < 0) { error = strerror(errno); return false; }
    if (unlink(kSocket) != 0 && errno != ENOENT) { error = strerror(errno); return false; }
    const auto addr = address();
    if (bind(fd_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 || chmod(kSocket, 0600) != 0 || listen(fd_, 8) != 0) {
        error = strerror(errno); return false;
    }
    thread_ = std::thread([this] { serve(); });
    return true;
}
void Server::stop() {
    stopping_.store(true);
    if (thread_.joinable()) thread_.join();
    scheduler_.shutdown();
    if (fd_ >= 0) { close(fd_); fd_ = -1; unlink(kSocket); }
}
void Server::serve() {
    while (!stopping_.load()) {
        pollfd waiter {fd_, POLLIN, 0};
        if (poll(&waiter, 1, 100) <= 0) continue;
        Fd client(accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC));
        if (client.get() < 0 || !rootPeer(client.get())) continue;
        timeouts(client.get());
        std::string data;
        if (!frame(client.get(), data, false)) continue;
        std::string_view input(data);
        uint32_t count = 0;
        if (!take(input, count) || count > 32) continue;
        std::vector<std::string> args;
        bool valid = true;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t length = 0;
            const size_t limit = i == 3 && !args.empty() && args[0] == "import-chunk" ? 32768 : 4096;
            if (!take(input, length) || length > input.size() || length > limit || input.substr(0, length).find('\0') != std::string_view::npos) { valid = false; break; }
            args.emplace_back(input.substr(0, length)); input.remove_prefix(length);
        }
        if (!valid || !input.empty()) continue;
        auto reply = scheduler_.command(args);
        if (reply.json.size() > kMaxFrame) reply.json = "{\"ok\":false,\"error\":\"response exceeds 2 MiB; use show for one script\"}";
        frame(client.get(), reply.json, true);
    }
}
int request(const std::vector<std::string>& args) {
    if (args.size() > 32) { std::fputs("at most 32 command arguments\n", stderr); return 1; }
    for (size_t i = 0; i < args.size(); ++i) {
        const size_t limit = i == 3 && !args.empty() && args[0] == "import-chunk" ? 32768 : 4096;
        if (args[i].size() > limit || args[i].find('\0') != std::string::npos) {
            std::fputs("invalid command argument length or NUL byte\n", stderr); return 1;
        }
    }
    Fd fd(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    if (fd.get() < 0) { std::fprintf(stderr, "socket: %s\n", strerror(errno)); return 1; }
    timeouts(fd.get());
    const auto addr = address();
    if (connect(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 || !rootPeer(fd.get())) {
        std::fprintf(stderr, "cannot reach root daemon: %s\n", strerror(errno)); return 1;
    }
    std::string data;
    word(data, static_cast<uint32_t>(args.size()));
    for (const auto& arg : args) { word(data, static_cast<uint32_t>(arg.size())); data += arg; }
    if (data.size() > kMaxFrame || !frame(fd.get(), data, true) || !frame(fd.get(), data, false)) {
        std::fputs("daemon protocol error or timeout\n", stderr); return 1;
    }
    std::fputs((data + "\n").c_str(), stdout);
    return data.starts_with("{\"ok\":true,") ? 0 : 1;
}
}  // namespace memk::ipc
