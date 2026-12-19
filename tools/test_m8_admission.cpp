// Real scheduler, deliberately not initialized: canceled MCP must fail before any
// activity/store initialization or script compilation. This test never touches RAM.
#include "script/scheduler.h"
#include <cassert>
#include <chrono>
#include <future>
#include <iostream>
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
void stalledAdmission(const char* tool) {
    memk::script::Scheduler scheduler;
    std::promise<void> checking, release;
    auto entered=checking.get_future();
    auto resume=release.get_future().share();
    auto request=std::async(std::launch::async,[&] {
        return scheduler.mcpCall("tools/call",Json::dict({
            {"name",Json::string(tool)},{"arguments",Json::dict()}}),[&] {
                checking.set_value();
                resume.wait();
                return false;
            });
    });
    const bool reached=entered.wait_for(std::chrono::seconds(1))==std::future_status::ready;
    auto controls=std::async(std::launch::async,[&] {
        emptyData(scheduler.command({"list"}));
        emptyData(scheduler.command({"reviews"}));
        // Exercise the companion's actual open/poll/close commands without store writes.
        const auto opened=scheduler.command({"overlay-open"});
        assert(opened.ok);Json value;std::string error;
        assert(memk::mcp::parseJson(opened.json,value,error));
        const auto token=value.get("data")->get("token")->text;
        assert(scheduler.command({"overlay-poll",token}).ok);
        assert(scheduler.command({"overlay-close",token}).ok);
    });
    const bool responsive=controls.wait_for(std::chrono::seconds(1))==std::future_status::ready;
    // Release before asserting: failure must not strand an async worker or deadlock teardown.
    release.set_value();
    canceled(request.get());
    controls.get();
    assert(reached&&responsive);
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
    for(const char* tool:{"mem_read","mem_write","mem_scan","mem_export","script_install","docs_search"})
        stalledAdmission(tool);
    std::cout<<"PASS canceled MCP admission and concurrent UI control/lease requests\n";
}
