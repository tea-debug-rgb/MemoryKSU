#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace memk::mcp {
struct WlanAddress {
    std::string address, interface;
    uint32_t ipv4=0, mask=0; // host byte order
    unsigned index=0;
};
bool verifyWlanAddress(const std::string& address,WlanAddress& out,std::string& error);
bool sameWlanAddress(const WlanAddress& address);
bool lanPeer(const WlanAddress& local,uint32_t peerNetworkOrder);
bool randomToken(std::string& token,std::string& error);
bool bearerMatches(std::string_view authorization,std::string_view token);
} // namespace memk::mcp
