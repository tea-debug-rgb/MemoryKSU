// Real scheduler, deliberately not initialized: canceled MCP must fail before any
// activity/store initialization or script compilation. This test never touches RAM.
#include "script/scheduler.h"
#include <cassert>
#include <string>

namespace {
using memk::mcp::Json;
void canceled(const Json& result) {
    const auto* failed=result.get("isError");
    assert(failed&&failed->is(Json::Kind::Boolean)&&failed->boolean);
    const auto* content=result.get("content");
    assert(content&&content->is(Json::Kind::Array)&&!content->array.empty());
    const auto* text=content->array.front().get("text");
    assert(text&&text->is(Json::Kind::String));
    Json payload;std::string error;
    assert(memk::mcp::parseJson(text->text,payload,error));
    const auto* reason=payload.get("error");
    assert(reason&&reason->is(Json::Kind::String));
    // Distinguish cancellation at admission from an uninitialized journal/store
    // failure after dispatch, which must not be used as an authentication gate.
    assert(reason->text.find("enabled period expired")!=std::string::npos);
}
void emptyData(const memk::script::Reply& reply) {
    assert(reply.ok);Json value;std::string error;
    assert(memk::mcp::parseJson(reply.json,value,error));
    const auto* data=value.get("data");assert(data&&data->is(Json::Kind::Array)&&data->array.empty());
}
}
int main() {
    memk::script::Scheduler scheduler;
    const std::function<bool()> revoked=[] { return false; };
    canceled(scheduler.mcpCall("tools/list",Json::dict(),revoked));
    canceled(scheduler.mcpCall("tools/call",Json::dict({
        {"name",Json::string("script_install")},
        {"arguments",Json::dict({{"manifest",Json::string("name = m8-admission-never-installed\n")},
                                 {"source",Json::string("error('revoked request must not execute')\n")}})}}),revoked));
    emptyData(scheduler.command({"reviews"}));
    emptyData(scheduler.command({"list"}));
}
