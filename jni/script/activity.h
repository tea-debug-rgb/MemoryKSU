#pragma once
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
namespace memk::script {
int64_t activityMillis();
bool validUtf8(std::string_view text);
// Keep valid UTF-8, replace malformed bytes; never return a partial code point.
std::string displayText(std::string_view text, size_t limit = 4096);
class Activity {
public:
    ~Activity();
    bool init(std::string& error);
    bool record(std::string_view kind, std::string_view script, std::string_view detail, std::string& error);
    bool history(size_t limit, std::string& json, std::string& error);
private:
    struct Event { int64_t time; std::string kind, script, detail; };
    bool openCurrent(std::string& error);
    std::mutex mutex_;
    int fd_ = -1;
    size_t bytes_ = 0;
    bool truncated_ = false;
    std::string fault_;
    std::deque<Event> events_;
};
}
