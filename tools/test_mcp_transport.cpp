// Focused host/device native checks. No sockets, device files, grants or memory writes.
// Compile with jni/mcp/json.cpp + jni/mcp/jsonrpc.cpp; no third-party dependencies.
#include "mcp/jsonrpc.h"

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace memk::mcp;
void require(bool condition,const char* message) {
    if(!condition) throw std::runtime_error(message);
}
void revokedDuringAudit() {
    // Reproduces an actual transport boundary: audit may block on the scheduler
    // while the administrator disables/rotates the authenticated enable period.
    std::promise<void> auditing, release;
    auto entered=auditing.get_future();
    auto resume=release.get_future().share();
    std::atomic<bool> oldPeriod{true};
    std::atomic<unsigned> sideEffects{0};
    Audit audit=[&](std::string_view event,std::string_view,std::string&) {
        if(event=="mcp-tool") {auditing.set_value();resume.wait();}
        return true;
    };
    Handler handler=[&](std::string_view,const Json&,const Admission&) {
        ++sideEffects;
        return Json::dict({{"content",Json::list()}});
    };
    Admission authorized=[&] {return oldPeriod.load();};
    const std::string body=R"({"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"script_install","arguments":{},"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28","io.modelcontextprotocol/clientCapabilities":{}}}})";
    const Headers headers={{"mcp-protocol-version","2026-07-28"},{"mcp-method","tools/call"},{"mcp-name","script_install"}};
    auto result=std::async(std::launch::async,[&] {return dispatchRpc(body,headers,handler,audit,"192.168.1.2:1234 request=1",authorized);});
    bool reached=entered.wait_for(std::chrono::seconds(2))==std::future_status::ready;
    oldPeriod=false;
    // A replacement period does not reactivate the captured old period.
    release.set_value();
    require(result.wait_for(std::chrono::seconds(2))==std::future_status::ready,"dispatch did not finish after releasing audit");
    RpcReply reply=result.get();
    require(reached,"test request did not reach the blocking audit boundary");
    require(sideEffects.load()==0,"revoked request reached a mutating tool handler");
    const Json* error=reply.body.get("error");
    const Json* code=error?error->get("code"):nullptr;
    require(reply.status==503&&code&&code->is(Json::Kind::Number)&&code->text=="-32603","revoked request was not rejected");
}
void durableReviewParser() {
    // HTTP has its own smaller cap; persisted pending-review documents can be
    // 1800 KiB. Parse the actual payload content, not merely its envelope.
    const std::string source(1800*1024,'x');
    const std::string input=Json::dict({{"source",Json::string(source)}}).dump();
    Json value;std::string error;
    require(parseJson(input,value,error),"durable review under 2MiB was rejected");
    const Json* parsed=value.get("source");
    require(parsed&&parsed->is(Json::Kind::String)&&parsed->text==source,"durable review source was corrupted");
    require(!parseJson(std::string(2*1024*1024+1,' '),value,error),"parser byte limit was not enforced");
}
}
int main() {
    try {
        revokedDuringAudit();
        durableReviewParser();
        std::cout<<"PASS transport audit-revocation and durable-review JSON regressions\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<"FAIL "<<error.what()<<'\n';
        return 1;
    }
}
