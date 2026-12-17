#include "http.h"
#include "auth.h"

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

// Socket, poll, SO_BINDTODEVICE, MSG_NOSIGNAL and shutdown semantics:
// https://man7.org/linux/man-pages/man7/socket.7.html
// Read-only route event subscription: https://man7.org/linux/man-pages/man7/rtnetlink.7.html
// HTTP message framing: https://www.rfc-editor.org/rfc/rfc9112.html#name-message-body-length
// MCP binding: https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/streamable-http
namespace memk::mcp {
namespace {
using Clock=std::chrono::steady_clock;
constexpr size_t maxHeaders=16384,maxBody=1024*1024,maxResponse=4*1024*1024,maxClients=16,maxQueue=16;
std::string lower(std::string_view s) {std::string out(s);for(char& c:out) if(c>='A'&&c<='Z') c=static_cast<char>(c-'A'+'a');return out;}
std::string_view trim(std::string_view s) {while(!s.empty()&&(s.front()==' '||s.front()=='\t')) s.remove_prefix(1);while(!s.empty()&&(s.back()==' '||s.back()=='\t')) s.remove_suffix(1);return s;}
bool tokenChar(unsigned char c) {return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||(c!=0&&std::strchr("!#$%&'*+-.^_`|~",c)!=nullptr);}
bool media(std::string_view field,std::string_view wanted) {
    // q=0 does not advertise an acceptable representation.
    while(!field.empty()) {
        size_t comma=field.find(',');std::string_view item=trim(field.substr(0,comma));
        size_t semi=item.find(';');std::string name=lower(trim(item.substr(0,semi)));bool allowed=true;
        while(semi!=std::string_view::npos) {
            item.remove_prefix(semi+1);semi=item.find(';');std::string parameter=lower(trim(item.substr(0,semi)));
            if(parameter=="q=0"||parameter=="q=0.0"||parameter=="q=0.00"||parameter=="q=0.000") allowed=false;
        }
        if(name==wanted&&allowed) return true;
        if(comma==std::string_view::npos) break;field.remove_prefix(comma+1);
    } return false;
}
std::string_view get(const Headers& h,const char* key) {auto it=h.find(key);return it==h.end()?std::string_view{}:it->second;}
const char* reason(int status) {
    switch(status) {case 200:return "OK";case 202:return "Accepted";case 400:return "Bad Request";case 401:return "Unauthorized";case 403:return "Forbidden";case 404:return "Not Found";case 405:return "Method Not Allowed";case 406:return "Not Acceptable";case 408:return "Request Timeout";case 411:return "Length Required";case 413:return "Content Too Large";case 415:return "Unsupported Media Type";case 417:return "Expectation Failed";case 431:return "Request Header Fields Too Large";case 500:return "Internal Server Error";case 503:return "Service Unavailable";case 504:return "Gateway Timeout";default:return "Bad Request";}
}
std::string response(int status,std::string body={},std::string_view origin={}) {
    std::string out="HTTP/1.1 "+std::to_string(status)+" "+reason(status)+"\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n";
    if(status==401) out+="WWW-Authenticate: Bearer realm=\"MemoryKSU\"\r\n";
    if(status==405) out+="Allow: POST\r\n";
    if(!origin.empty()) {out+="Access-Control-Allow-Origin: ";out+=origin;out+="\r\nVary: Origin\r\n";}
    if(!body.empty()) out+="Content-Type: application/json\r\n";
    out+="Content-Length: "+std::to_string(body.size())+"\r\n\r\n";out+=body;return out;
}
struct Period {
    WlanAddress wlan;std::string token,authority,origin;uint16_t port=0;int listener=-1,monitor=-1;
    Handler handler;Audit audit;std::atomic<bool> active{true};
    std::mutex networkMutex;
    ~Period() {if(monitor>=0) close(monitor);}
};
// Subscribe before the final enable validation. Polling addresses alone can miss a
// down/change/up transition that restores the same IP between polls.
bool networkUnchanged(Period& p) {
    std::lock_guard<std::mutex> lock(p.networkMutex);
    if(!p.active||!sameWlanAddress(p.wlan)) {p.active=false;return false;}
    for(unsigned datagram=0;datagram<32;++datagram) {
        alignas(nlmsghdr) char buffer[8192];
        sockaddr_nl source{};iovec vector{buffer,sizeof(buffer)};
        msghdr message{};message.msg_name=&source;message.msg_namelen=sizeof(source);message.msg_iov=&vector;message.msg_iovlen=1;
        ssize_t size=recvmsg(p.monitor,&message,MSG_DONTWAIT);
        if(size<0&&(errno==EAGAIN||errno==EWOULDBLOCK)) return p.active;
        if(size<0&&errno==EINTR) continue;
        if(size<=0||size>static_cast<ssize_t>(sizeof(buffer))||(message.msg_flags&MSG_TRUNC)||source.nl_pid!=0) {p.active=false;return false;}
        int remaining=static_cast<int>(size);
        auto* h=reinterpret_cast<nlmsghdr*>(buffer);
        for(;NLMSG_OK(h,remaining);h=NLMSG_NEXT(h,remaining)) {
            if(h->nlmsg_type==NLMSG_ERROR||h->nlmsg_type==NLMSG_OVERRUN) {p.active=false;return false;}
            if(h->nlmsg_type==RTM_NEWLINK||h->nlmsg_type==RTM_DELLINK) {
                if(h->nlmsg_len<NLMSG_LENGTH(sizeof(ifinfomsg))) {p.active=false;return false;}
                auto* link=static_cast<ifinfomsg*>(NLMSG_DATA(h));
                if(link->ifi_index==static_cast<int>(p.wlan.index)) {p.active=false;return false;}
            } else if(h->nlmsg_type==RTM_NEWADDR||h->nlmsg_type==RTM_DELADDR) {
                if(h->nlmsg_len<NLMSG_LENGTH(sizeof(ifaddrmsg))) {p.active=false;return false;}
                auto* address=static_cast<ifaddrmsg*>(NLMSG_DATA(h));
                if(address->ifa_index==p.wlan.index&&address->ifa_family==AF_INET) {p.active=false;return false;}
            }
        }
        if(remaining) {p.active=false;return false;}
    }
    // A flooded or overrun monitor cannot establish that the binding stayed unchanged.
    p.active=false;return false;
}
struct Pending {
    std::mutex mutex;bool ready=false;std::string wire;
    std::atomic<bool> connected{true};
};
struct Job {std::shared_ptr<Period> period;std::shared_ptr<Pending> pending;Headers headers;std::string body,peer,origin;int status=0;};
struct Client {
    int fd=-1;std::string peer,input,wire,origin;Headers headers;
    size_t bodyStart=0,bodyLength=0,sent=0,discarded=0;
    bool headerDone=false,waiting=false,discardInput=false,draining=false,readEof=false;
    Clock::time_point deadline=Clock::now()+std::chrono::seconds(3);
    std::shared_ptr<Pending> pending;
};
// Returns a transport status; zero means headers are valid (not necessarily authorized).
int parseHeaders(Client& c,size_t end) {
    std::string_view input(c.input.data(),end);
    size_t lineEnd=input.find("\r\n");if(lineEnd==std::string_view::npos) return 400;
    std::string_view first=input.substr(0,lineEnd);
    size_t a=first.find(' '),b=a==std::string_view::npos?a:first.find(' ',a+1);
    if(a==std::string_view::npos||b==std::string_view::npos||first.find(' ',b+1)!=std::string_view::npos||first.substr(b+1)!="HTTP/1.1") return 400;
    std::string_view method=first.substr(0,a),path=first.substr(a+1,b-a-1);
    if(method.empty()) return 400;
    for(unsigned char ch:method) if(!tokenChar(ch)) return 400;
    // Store request-line values separately from wire headers to prevent spoofing.
    c.headers.emplace(":method",method);c.headers.emplace(":path",path);
    size_t pos=lineEnd+2, count=0;
    while(pos<input.size()) {
        size_t next=input.find("\r\n",pos);if(next==std::string_view::npos) return 400;
        auto line=input.substr(pos,next-pos);pos=next+2;
        if(line.empty()) return pos==input.size()?0:400;
        if(++count>64) return 431;
        size_t colon=line.find(':');if(colon==std::string_view::npos||!colon) return 400;
        for(unsigned char ch:line.substr(0,colon)) if(!tokenChar(ch)) return 400;
        auto value=trim(line.substr(colon+1));
        for(unsigned char ch:value) if(ch<32&&ch!='\t') return 400;else if(ch>=127) return 400;
        if(!c.headers.emplace(lower(line.substr(0,colon)),value).second) return 400;
    } return 400;
}
int validateHeaders(Client& c,const Period& p) {
    if(!bearerMatches(get(c.headers,"authorization"),p.token)) return 401;
    auto host=get(c.headers,"host");
    if(host!=p.authority&&!(p.port==80&&host==p.wlan.address)) return 403;
    auto origin=c.headers.find("origin");
    if(origin!=c.headers.end()&&origin->second!=p.origin&&!(p.port==80&&origin->second=="http://"+p.wlan.address)) return 403;
    if(origin!=c.headers.end()) c.origin=origin->second;
    if(get(c.headers,":path")!="/mcp") return 404;
    if(get(c.headers,":method")!="POST") return 405;
    if(c.headers.count("transfer-encoding")) return 400;
    if(c.headers.count("expect")) return 417;
    if(c.headers.count("content-encoding")) return 415;
    auto contentType=get(c.headers,"content-type");
    if(contentType.find(',')!=std::string_view::npos||lower(trim(contentType.substr(0,contentType.find(';'))))!="application/json") return 415;
    if(!media(get(c.headers,"accept"),"application/json")||!media(get(c.headers,"accept"),"text/event-stream")) return 406;
    auto length=c.headers.find("content-length");if(length==c.headers.end()) return 411;
    if(length->second.empty()) return 400;
    size_t size=0;
    for(unsigned char ch:length->second) {if(ch<'0'||ch>'9') return 400;size_t digit=ch-'0';if(size>(maxBody-digit)/10) return 413;size=size*10+digit;}
    c.bodyLength=size;return 0;
}
void finish(Client& c,int status,std::string body={}) {
    c.wire=response(status,std::move(body),c.origin);c.input.clear();c.headers.clear();c.waiting=false;c.discardInput=true;c.sent=0;c.deadline=Clock::now()+std::chrono::seconds(3);
}
void closeClient(Client& c) {if(c.pending) c.pending->connected=false;if(c.fd>=0) {close(c.fd);c.fd=-1;}}
}
struct Server::Impl {
    mutable std::mutex lifecycle;
    Handler handler;Audit audit;std::shared_ptr<Period> current;
    std::thread io,worker;
    std::mutex jobsMutex;std::condition_variable jobsChanged;std::deque<Job> jobs;bool stopping=false;
    uint64_t serial=0;
    Impl() {worker=std::thread([this]{work();});}
    ~Impl() {shutdown();}
    void shutdown() {
        std::lock_guard<std::mutex> lifecycleLock(lifecycle);
        disableLocked();
        {std::lock_guard<std::mutex> lock(jobsMutex);stopping=true;jobs.clear();}jobsChanged.notify_one();
        if(worker.joinable()) worker.join();
    }
    void disableLocked() {
        if(current) current->active=false;
        // IO only polls nonblocking sockets, never a scheduler callback. Bound: one 100ms poll.
        if(io.joinable()) io.join();
        if(current) {
            std::lock_guard<std::mutex> lock(jobsMutex);
            for(auto it=jobs.begin();it!=jobs.end();) {if(it->period==current) {it->pending->connected=false;it=jobs.erase(it);}else ++it;}
        }
        current.reset();
    }
    bool enqueue(Job job) {
        std::lock_guard<std::mutex> lock(jobsMutex);if(stopping||jobs.size()>=maxQueue) return false;
        jobs.push_back(std::move(job));jobsChanged.notify_one();return true;
    }
    void work() {
        for(;;) {
            Job job;
            {std::unique_lock<std::mutex> lock(jobsMutex);jobsChanged.wait(lock,[this]{return stopping||!jobs.empty();});if(stopping) return;job=std::move(jobs.front());jobs.pop_front();}
            if(!job.period->active||!job.pending->connected) continue;
            if(!networkUnchanged(*job.period)) continue;
            RpcReply reply;
            if(job.status) {
                std::string error;
                if(!job.period->audit||!job.period->audit("mcp-session",job.peer,error)) reply={503,rpcError(Json::null(),-32603,"Audit unavailable"),false};
                else reply={job.status,rpcError(Json::null(),-32600,"HTTP request rejected"),false};
            } else {
                Admission authorized=[p=job.period,pending=job.pending] {
                    return p->active&&pending->connected&&networkUnchanged(*p);
                };
                // The same generation-bound predicate crosses the scheduler lock
                // boundary; checking only here would race disable/re-enable.
                reply=dispatchRpc(job.body,job.headers,job.period->handler,job.period->audit,job.peer,authorized);
            }
            if(!job.period->active||!job.pending->connected) continue;
            std::string body=reply.empty?std::string{}:reply.body.dump();
            if(body.size()>maxResponse) {reply.status=500;body=rpcError(Json::null(),-32603,"Response exceeds transport limit").dump();}
            std::string wire=response(reply.status,std::move(body),job.origin);
            std::lock_guard<std::mutex> lock(job.pending->mutex);job.pending->wire=std::move(wire);job.pending->ready=true;
        }
    }
    bool queueClient(Client& c,const std::shared_ptr<Period>& p,int status=0) {
        c.pending=std::make_shared<Pending>();
        c.discardInput=status!=0;
        Job job;job.period=p;job.pending=c.pending;job.headers=std::move(c.headers);job.peer=c.peer+" request="+std::to_string(++serial);job.origin=c.origin;job.status=status;
        if(!status) {job.body=std::move(c.input);job.body.erase(0,c.bodyStart);}
        c.input.clear();
        if(!enqueue(std::move(job))) {finish(c,503);return false;}
        c.waiting=true;c.deadline=Clock::now()+std::chrono::seconds(10);return true;
    }
    void serve(std::shared_ptr<Period> p) {
        std::vector<Client> clients;clients.reserve(maxClients);
        auto nextNetwork=Clock::now();
        while(p->active) {
            auto now=Clock::now();
            if(now>=nextNetwork) {if(!networkUnchanged(*p)) break;nextNetwork=now+std::chrono::milliseconds(250);}
            for(auto& c:clients) {
                if(c.waiting) {
                    std::lock_guard<std::mutex> lock(c.pending->mutex);
                    if(c.pending->ready) {c.wire=std::move(c.pending->wire);c.waiting=false;c.discardInput=true;c.deadline=now+std::chrono::seconds(3);}
                }
                if(now>=c.deadline) {
                    if(c.pending) c.pending->connected=false;
                    if(c.draining||!c.wire.empty()) closeClient(c);else finish(c,c.waiting?504:408);
                }
            }
            for(auto it=clients.begin();it!=clients.end();) {if(it->fd<0) it=clients.erase(it);else ++it;}
            std::vector<pollfd> fds;fds.reserve(clients.size()+2);
            fds.push_back({p->listener,POLLIN,0});
            fds.push_back({p->monitor,POLLIN,0});
            for(const auto& c:clients) {
                short interest=static_cast<short>((c.readEof?0:POLLIN)|(c.wire.empty()?0:POLLOUT));
                // A request may half-close its write side while awaiting its response.
                // Exclude that socket until a result is ready instead of spinning on HUP.
                fds.push_back({interest?c.fd:-1,interest,0});
            }
            int polled=poll(fds.data(),fds.size(),100);
            if(polled<0) {if(errno==EINTR) continue;p->active=false;break;}
            if(!p->active) break;
            if(fds[1].revents) {
                if(fds[1].revents&(POLLERR|POLLHUP|POLLNVAL)||!networkUnchanged(*p)) {p->active=false;break;}
            }
            // Process only clients represented by this poll snapshot, before accepting new ones.
            for(size_t i=0;i<clients.size();++i) {
                auto& c=clients[i];short events=fds[i+2].revents;
                if(events&(POLLERR|POLLNVAL)) {closeClient(c);continue;}
                if(events&POLLIN) {
                    if(c.waiting||!c.wire.empty()||c.draining) {
                        // Header-time rejections still have an unread request body.
                        // Consume it without parsing another request, including while
                        // the audit callback is pending and while sending the error.
                        char discarded[8192];ssize_t n=recv(c.fd,discarded,sizeof(discarded),0);
                        if(n>0) {
                            c.discarded+=static_cast<size_t>(n);
                            if(c.discarded>maxBody+maxHeaders) {closeClient(c);continue;}
                            if(!c.discardInput&&!c.draining) {
                                // A complete accepted request cannot have another body.
                                // Reject pipelining, revoke queued work, and drain only.
                                if(c.pending) c.pending->connected=false;
                                finish(c,400);
                            }
                        } else if(n==0) {
                            c.readEof=true;
                            if(c.draining) {closeClient(c);continue;}
                        } else if(errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR) {closeClient(c);continue;}
                    } else {
                        char buffer[8192];ssize_t n=recv(c.fd,buffer,sizeof(buffer),0);
                        if(n<=0) {if(n==0||(errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR)) closeClient(c);continue;}
                        c.input.append(buffer,static_cast<size_t>(n));
                        if(!c.headerDone) {
                            size_t end=c.input.find("\r\n\r\n");
                            if(end==std::string::npos) {if(c.input.size()>maxHeaders) finish(c,431);continue;}
                            end+=4;
                            if(end>maxHeaders) {finish(c,431);continue;}
                            int status=parseHeaders(c,end);
                            if(status) {finish(c,status);continue;}
                            c.headerDone=true;c.bodyStart=end;
                            status=validateHeaders(c,*p);
                            if(status) {
                                // Invalid tokens are never queued or reflected; all token-authenticated denials are audited.
                                if(status==401) finish(c,401);
                                else queueClient(c,p,status);
                                continue;
                            }
                            c.deadline=Clock::now()+std::chrono::seconds(5);
                        }
                        size_t available=c.input.size()-c.bodyStart;
                        if(available>c.bodyLength) {queueClient(c,p,400);continue;}
                        if(available==c.bodyLength) queueClient(c,p);
                    }
                }
                if(c.fd<0) continue;
                if(!c.wire.empty()&&(events&POLLOUT)) {
                    ssize_t n=send(c.fd,c.wire.data()+c.sent,c.wire.size()-c.sent,MSG_NOSIGNAL);
                    if(n>0) {
                        c.sent+=static_cast<size_t>(n);
                        if(c.sent==c.wire.size()) {
                            // A close with unread body bytes sends RST on Linux and
                            // can erase the HTTP rejection at the peer. Send FIN on
                            // our write side, then drain until peer EOF or 1s total.
                            if(::shutdown(c.fd,SHUT_WR)!=0) {closeClient(c);continue;}
                            if(c.pending) c.pending->connected=false;
                            if(c.readEof) {closeClient(c);continue;}
                            c.wire.clear();c.sent=0;c.draining=true;c.discardInput=true;
                            c.deadline=Clock::now()+std::chrono::seconds(1);
                        }
                    } else if(n==0||(errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR)) {closeClient(c);continue;}
                }
                if((events&POLLHUP)&&!(events&POLLIN)) {
                    c.readEof=true;
                    if(c.draining||(!c.waiting&&c.wire.empty())) closeClient(c);
                }
            }
            if(fds[0].revents&(POLLERR|POLLHUP|POLLNVAL)) {p->active=false;break;}
            if(fds[0].revents&POLLIN) {
                // Bound acceptance per tick even under a connection flood.
                for(size_t accepted=0;accepted<maxClients;++accepted) {
                    sockaddr_in remote{};socklen_t length=sizeof(remote);
                    int fd=accept4(p->listener,reinterpret_cast<sockaddr*>(&remote),&length,SOCK_NONBLOCK|SOCK_CLOEXEC);
                    if(fd<0) {if(errno==EINTR) continue;break;}
                    if(clients.size()>=maxClients||remote.sin_family!=AF_INET||!lanPeer(p->wlan,remote.sin_addr.s_addr)||!networkUnchanged(*p)) {close(fd);continue;}
                    char address[INET_ADDRSTRLEN]{};
                    if(!inet_ntop(AF_INET,&remote.sin_addr,address,sizeof(address))) {close(fd);continue;}
                    Client c;c.fd=fd;c.peer=std::string(address)+":"+std::to_string(ntohs(remote.sin_port));clients.push_back(std::move(c));
                }
            }
        }
        p->active=false;
        for(auto& c:clients) closeClient(c);
        close(p->listener);
    }
};
Server::Server():impl_(std::make_unique<Impl>()) {}
Server::~Server()=default;
void Server::configure(Handler handler,Audit audit) {
    std::lock_guard<std::mutex> lock(impl_->lifecycle);impl_->disableLocked();impl_->handler=std::move(handler);impl_->audit=std::move(audit);
}
bool Server::enable(const std::string& address,uint16_t port,std::string& error) {
    std::lock_guard<std::mutex> lock(impl_->lifecycle);impl_->disableLocked();
    {
        std::lock_guard<std::mutex> jobsLock(impl_->jobsMutex);
        if(impl_->stopping) {error="MCP server is shut down";return false;}
    }
    if(!impl_->handler||!impl_->audit) {error="MCP handler and audit must be configured";return false;}
    auto p=std::make_shared<Period>();
    if(!verifyWlanAddress(address,p->wlan,error)||!randomToken(p->token,error)) return false;
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(fd<0) {error="Cannot create MCP listener";return false;}
    // Binding an exact IP is not enough on Linux's weak-host network model: pin ingress to WLAN too.
    if(setsockopt(fd,SOL_SOCKET,SO_BINDTODEVICE,p->wlan.interface.c_str(),p->wlan.interface.size()+1)!=0) {close(fd);error="Cannot pin MCP listener to WLAN";return false;}
    sockaddr_in local{};local.sin_family=AF_INET;local.sin_port=htons(port);inet_pton(AF_INET,address.c_str(),&local.sin_addr);
    if(bind(fd,reinterpret_cast<sockaddr*>(&local),sizeof(local))!=0||listen(fd,16)!=0) {close(fd);error="Cannot bind MCP WLAN listener";return false;}
    p->monitor=socket(AF_NETLINK,SOCK_RAW|SOCK_NONBLOCK|SOCK_CLOEXEC,NETLINK_ROUTE);
    if(p->monitor<0) {close(fd);error="Cannot monitor WLAN address changes";return false;}
    sockaddr_nl subscription{};subscription.nl_family=AF_NETLINK;subscription.nl_groups=RTMGRP_LINK|RTMGRP_IPV4_IFADDR;
    if(bind(p->monitor,reinterpret_cast<sockaddr*>(&subscription),sizeof(subscription))!=0) {close(fd);error="Cannot subscribe to WLAN address changes";return false;}
    socklen_t size=sizeof(local);
    if(getsockname(fd,reinterpret_cast<sockaddr*>(&local),&size)!=0||!networkUnchanged(*p)) {close(fd);error="WLAN address changed during enable";return false;}
    p->listener=fd;p->port=ntohs(local.sin_port);p->authority=address+":"+std::to_string(p->port);p->origin="http://"+p->authority;p->handler=impl_->handler;p->audit=impl_->audit;
    if(!p->audit("mcp-enable",p->authority,error)) {close(fd);error="Cannot audit MCP enable";return false;}
    impl_->current=p;
    try {impl_->io=std::thread([impl=impl_.get(),p]{impl->serve(p);});}
    catch(const std::system_error&) {p->active=false;close(fd);impl_->current.reset();error="Cannot start MCP network worker";return false;}
    error.clear();return true;
}
void Server::disable() {std::lock_guard<std::mutex> lock(impl_->lifecycle);impl_->disableLocked();}
void Server::shutdown() {impl_->shutdown();}
Json Server::status() const {
    std::lock_guard<std::mutex> lock(impl_->lifecycle);auto p=impl_->current;
    bool enabled=p&&p->active;
    return Json::dict({{"enabled",Json::booleanValue(enabled)},{"address",Json::string(enabled?p->wlan.address:"")},{"port",Json::integer(enabled?p->port:0)},{"token",Json::string(enabled?p->token:"")},{"url",Json::string(enabled?p->origin+"/mcp":"")}});
}
} // namespace memk::mcp
