#include "auth.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <utility>

// getifaddrs/if_nametoindex: https://man7.org/linux/man-pages/man3/getifaddrs.3.html
// cfg80211 creates the phy80211 netdev link (not an interface-name heuristic):
// https://github.com/torvalds/linux/blob/master/net/wireless/core.c
// getrandom: https://man7.org/linux/man-pages/man2/getrandom.2.html
namespace memk::mcp {
namespace {
bool privateIp(uint32_t n) {
    return (n&0xff000000u)==0x0a000000u || (n&0xfff00000u)==0xac100000u || (n&0xffff0000u)==0xc0a80000u;
}
bool wireless(const char* name) {
    // Never interpolate arbitrary paths; names come from the kernel but remain bounded.
    size_t n=std::strlen(name);
    if(!n||n>=IFNAMSIZ) return false;
    for(size_t i=0;i<n;++i) if(!((name[i]>='a'&&name[i]<='z')||(name[i]>='A'&&name[i]<='Z')||(name[i]>='0'&&name[i]<='9')||name[i]=='_'||name[i]=='-')) return false;
    // Excludes Wi-Fi Direct virtual interfaces; phy80211 is mandatory on every accepted interface.
    if(std::strncmp(name,"wl",2)!=0) return false;
    struct stat s{};
    return stat((std::string("/sys/class/net/")+name+"/phy80211").c_str(),&s)==0&&S_ISDIR(s.st_mode);
}
}
bool verifyWlanAddress(const std::string& address,WlanAddress& out,std::string& error) {
    in_addr wanted{}; char normalized[INET_ADDRSTRLEN]{};
    if(inet_pton(AF_INET,address.c_str(),&wanted)!=1||!privateIp(ntohl(wanted.s_addr))||!inet_ntop(AF_INET,&wanted,normalized,sizeof(normalized))||address!=normalized) {
        error="A canonical private WLAN IPv4 address is required";return false;
    }
    ifaddrs* list=nullptr;
    if(getifaddrs(&list)!=0) {error="Cannot verify WLAN interfaces";return false;}
    bool found=false;WlanAddress candidate;
    for(auto* p=list;p;p=p->ifa_next) {
        if(!p->ifa_addr||!p->ifa_netmask||!p->ifa_name||p->ifa_addr->sa_family!=AF_INET||p->ifa_netmask->sa_family!=AF_INET) continue;
        if(reinterpret_cast<sockaddr_in*>(p->ifa_addr)->sin_addr.s_addr!=wanted.s_addr) continue;
        unsigned flags=p->ifa_flags;
        if((flags&(IFF_UP|IFF_RUNNING))!=(IFF_UP|IFF_RUNNING)||(flags&(IFF_LOOPBACK|IFF_POINTOPOINT))||!wireless(p->ifa_name)) continue;
        uint32_t mask=ntohl(reinterpret_cast<sockaddr_in*>(p->ifa_netmask)->sin_addr.s_addr), ip=ntohl(wanted.s_addr);
        uint32_t hosts=~mask;
        if(!mask||hosts<3||(hosts&(hosts+1))||!(ip&hosts)||(ip&hosts)==hosts) continue;
        unsigned index=if_nametoindex(p->ifa_name);if(!index) continue;
        if(found) {freeifaddrs(list);error="Ambiguous WLAN address";return false;}
        candidate={address,p->ifa_name,ip,mask,index};found=true;
    }
    freeifaddrs(list);
    if(!found) {error="Address is not an active verified WLAN interface";return false;}
    out=std::move(candidate);error.clear();return true;
}
bool sameWlanAddress(const WlanAddress& address) {
    WlanAddress now;std::string error;
    return verifyWlanAddress(address.address,now,error)&&now.interface==address.interface&&now.index==address.index&&now.mask==address.mask;
}
bool lanPeer(const WlanAddress& local,uint32_t peerNetworkOrder) {
    uint32_t peer=ntohl(peerNetworkOrder), hosts=~local.mask;
    return privateIp(peer)&&(peer&local.mask)==(local.ipv4&local.mask)&&(peer&hosts)!=0&&(peer&hosts)!=hosts;
}
bool randomToken(std::string& token,std::string& error) {
    unsigned char bytes[32];size_t n=0;
    while(n<sizeof(bytes)) {ssize_t got=getrandom(bytes+n,sizeof(bytes)-n,GRND_NONBLOCK);if(got<0&&errno==EINTR) continue;if(got<=0) {error="Cryptographic entropy unavailable";return false;}n+=static_cast<size_t>(got);}
    static constexpr char hex[]="0123456789abcdef";token.resize(64);
    for(size_t i=0;i<sizeof(bytes);++i) {token[i*2]=hex[bytes[i]>>4];token[i*2+1]=hex[bytes[i]&15];bytes[i]=0;}
    error.clear();return true;
}
bool bearerMatches(std::string_view authorization,std::string_view token) {
    constexpr std::string_view prefix="Bearer ";
    if(authorization.size()!=prefix.size()+token.size()||token.empty()) return false;
    for(size_t i=0;i<prefix.size();++i) {
        char c=authorization[i];if(c>='A'&&c<='Z') c=static_cast<char>(c-'A'+'a');
        char expected=prefix[i];if(expected>='A'&&expected<='Z') expected=static_cast<char>(expected-'A'+'a');
        if(c!=expected) return false;
    }
    unsigned difference=0;
    for(size_t i=0;i<token.size();++i) difference|=static_cast<unsigned char>(authorization[prefix.size()+i])^static_cast<unsigned char>(token[i]);
    return difference==0;
}
} // namespace memk::mcp
