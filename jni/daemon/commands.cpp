#include "commands.h"

#include <algorithm>
#include <charconv>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <system_error>
#include <vector>

#include "../util/format.h"
#include "../util/json.h"
#include "mem/memory.h"
#include "mem/process.h"
#include "mem/procmem.h"
#include "mem/regions.h"
#include "mem/selftest.h"
#include "ipc/server.h"

namespace memk {
namespace {

// The command line reads at most this much in one go.
constexpr size_t kReadLimit = 1u << 20;

void report(const std::string& error) {
    std::fprintf(stderr, "memk-sud: %s\n", error.c_str());
}

// "<hex digits>" -> bytes. Accepts upper and lower case digits, no separators.
bool parseHex(std::string_view text, std::vector<uint8_t>& bytes) {
    if (text.size() % 2 != 0) return false;
    bytes.clear();
    bytes.reserve(text.size() / 2);
    for (size_t i = 0; i < text.size(); i += 2) {
        const std::string_view pair = text.substr(i, 2);
        unsigned long long value = 0;
        const auto parsed = std::from_chars(pair.data(), pair.data() + 2, value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != pair.data() + 2) return false;
        bytes.push_back(static_cast<uint8_t>(value));
    }
    return !bytes.empty();
}

}  // namespace

bool parseNumber(std::string_view text, unsigned long long& value) {
    if (text.empty()) return false;
    const char* first = text.data();
    const char* const last = first + text.size();
    int base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        first += 2;
    }
    const auto parsed = std::from_chars(first, last, value, base);
    return parsed.ec == std::errc{} && parsed.ptr == last;
}

int cmdListProcesses(const std::string& package) {
    std::vector<ProcessInfo> processes;
    std::string error;
    if (!listProcesses(processes, error)) {
        report(error);
        return 1;
    }
    std::string out = "[";
    bool first = true;
    for (const ProcessInfo& info : processes) {
        if (!package.empty() && info.package != package) continue;
        if (!first) out += ',';
        first = false;
        out += format("{\"pid\":%d,\"uid\":%u,\"name\":%s,\"package\":%s,\"context\":%s}", static_cast<int>(info.pid),
                      static_cast<unsigned>(info.uid), jsonString(info.name).c_str(), jsonString(info.package).c_str(),
                      jsonString(info.context).c_str());
    }
    out += "]\n";
    std::fputs(out.c_str(), stdout);
    return 0;
}

int cmdMaps(pid_t pid) {
    std::string maps;
    std::vector<Region> regions;
    std::string error;
    if (!readMaps(pid, maps, error) || !parseRegions(maps, regions, error)) {
        report(error);
        return 1;
    }
    std::string out = "[";
    bool first = true;
    for (const Region& region : regions) {
        if (!first) out += ',';
        first = false;
        char perms[5];
        perms[0] = region.readable ? 'r' : '-';
        perms[1] = region.writable ? 'w' : '-';
        perms[2] = region.executable ? 'x' : '-';
        perms[3] = region.shared ? 's' : 'p';
        perms[4] = '\0';
        out += format("{\"start\":\"%s\",\"end\":\"%s\",\"perms\":\"%s\",\"offset\":\"%s\",\"device\":\"%02x:%02x\","
                      "\"inode\":%llu,\"path\":%s}",
                      hex(region.start).c_str(), hex(region.end).c_str(), perms, hex(region.fileOffset).c_str(),
                      region.deviceMajor, region.deviceMinor, static_cast<unsigned long long>(region.inode),
                      jsonString(region.path).c_str());
    }
    out += "]\n";
    std::fputs(out.c_str(), stdout);
    return 0;
}

int cmdRead(pid_t pid, uint64_t addr, size_t len, Access access) {
    if (len == 0 || len > kReadLimit) {
        report(format("the length must be between 1 and %zu bytes", kReadLimit));
        return 1;
    }
    std::vector<uint8_t> bytes(len);
    std::string error;
    if (!readMemory(pid, addr, bytes.data(), len, access, error)) {
        report(error);
        return 1;
    }
    for (size_t offset = 0; offset < len; offset += 16) {
        const size_t count = std::min<size_t>(16, len - offset);
        std::string digits;
        std::string text;
        for (size_t i = 0; i < 16; ++i) {
            if (i == 8) digits += ' ';
            digits += i < count ? format("%02x ", bytes[offset + i]) : std::string("   ");
        }
        for (size_t i = 0; i < count; ++i) {
            const uint8_t byte = bytes[offset + i];
            text.push_back(byte >= 0x20 && byte < 0x7f ? static_cast<char>(byte) : '.');
        }
        const std::string line = format("%s  %s |%s|\n", hex(addr + offset).c_str(), digits.c_str(), text.c_str());
        std::fputs(line.c_str(), stdout);
    }
    return 0;
}

int cmdWrite(pid_t pid, uint64_t addr, std::string_view hexText, Access access) {
    std::vector<uint8_t> bytes;
    if (!parseHex(hexText, bytes)) {
        report("the data must be an even number of hexadecimal digits");
        return 1;
    }
    std::string error;
    if (!writeMemory(pid, addr, bytes.data(), bytes.size(), access, "cli", error)) {
        report(error);
        return 1;
    }
    std::printf("memk-sud: wrote %zu bytes at %s in process %d\n", bytes.size(), hex(addr).c_str(),
                static_cast<int>(pid));
    return 0;
}

int cmdSelfTest(bool json) {
    const SelfTestReport result = runSelfTest();
    if (json) {
        std::string out = format("{\"passed\":%zu,\"total\":%zu,\"pageSize\":%zu,\"regionCount\":%zu,"
                                "\"testerContext\":%s,\"targetContext\":%s,\"checks\":[",
                                result.passed, result.checks.size(), result.pageSize, result.regionCount,
                                jsonString(result.testerContext).c_str(), jsonString(result.targetContext).c_str());
        bool first = true;
        for (const SelfTestCheck& check : result.checks) {
            if (!first) out += ',';
            first = false;
            out += format("{\"name\":%s,\"passed\":%s,\"detail\":%s}", jsonString(check.name).c_str(),
                          check.passed ? "true" : "false", jsonString(check.detail).c_str());
        }
        out += "]}\n";
        std::fputs(out.c_str(), stdout);
    } else {
        for (const SelfTestCheck& check : result.checks) {
            std::printf("%s  %s%s%s\n", check.passed ? "PASS" : "FAIL", check.name.c_str(),
                        check.detail.empty() ? "" : " - ", check.detail.c_str());
        }
        std::printf("%zu of %zu checks passed\n", result.passed, result.checks.size());
    }
    return result.passed == result.checks.size() ? 0 : 1;
}

int cmdScript(const std::vector<std::string>& args) {
    return ipc::request(args);
}

}  // namespace memk
