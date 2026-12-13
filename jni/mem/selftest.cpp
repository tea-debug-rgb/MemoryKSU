#include "selftest.h"

#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../daemon/state.h"
#include "../util/append_file.h"
#include "../util/format.h"
#include "memory.h"
#include "process.h"
#include "procmem.h"
#include "regions.h"

namespace memk {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr size_t kPayload = 64;
constexpr size_t kHeartbeat = 0;              // [0, 8): counter the helper keeps raising
constexpr size_t kFirstArea = 8;              // [8, 72): read, then written via process_vm_writev
constexpr size_t kSecondArea = 8 + kPayload;  // [72, 136): written via /proc/<pid>/mem
constexpr uint8_t kInitial = 0x11;
constexpr uint8_t kWrittenByVm = 0x22;
constexpr uint8_t kWrittenByMem = 0x33;
constexpr uint8_t kConstant = 0x77;
constexpr auto kExchangeTimeout = 5000ms;

// What the helper reports about its own mappings.
struct Handshake {
    uint64_t writable;
    uint64_t readOnly;
    uint64_t inaccessible;
    uint64_t pageSize;
};

// A reproducible byte pattern: seed + 7 * index.
void fill(uint8_t* data, size_t len, uint8_t seed) {
    for (size_t i = 0; i < len; ++i) data[i] = static_cast<uint8_t>(seed + i * 7);
}

bool matches(const uint8_t* data, size_t len, uint8_t seed) {
    for (size_t i = 0; i < len; ++i) {
        if (data[i] != static_cast<uint8_t>(seed + i * 7)) return false;
    }
    return true;
}

// The helper: holds three mappings, raises a counter about once per millisecond and answers
// verification requests by looking at its own memory. It exits when the pipe closes.
[[noreturn]] void helperMain(int commandFd, int replyFd) {
    const auto pageSize = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    void* writable = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    void* readOnly = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    void* inaccessible = mmap(nullptr, pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (writable == MAP_FAILED || readOnly == MAP_FAILED || inaccessible == MAP_FAILED) _exit(3);

    auto* bytes = static_cast<uint8_t*>(writable);
    fill(bytes + kFirstArea, kPayload, kInitial);
    auto* constant = static_cast<uint8_t*>(readOnly);
    fill(constant, kPayload, kConstant);
    mprotect(readOnly, pageSize, PROT_READ);

    const Handshake handshake {reinterpret_cast<uint64_t>(writable), reinterpret_cast<uint64_t>(readOnly),
                               reinterpret_cast<uint64_t>(inaccessible), pageSize};
    if (write(replyFd, &handshake, sizeof(handshake)) != static_cast<ssize_t>(sizeof(handshake))) _exit(2);

    uint64_t counter = 0;
    for (;;) {
        ++counter;
        std::memcpy(bytes + kHeartbeat, &counter, sizeof(counter));

        struct pollfd waiter {};
        waiter.fd = commandFd;
        waiter.events = POLLIN;
        if (poll(&waiter, 1, 1) < 0) _exit(4);
        if (waiter.revents & POLLIN) {
            uint8_t command = 0;
            if (read(commandFd, &command, 1) != 1) _exit(0);
            const uint8_t verdict = command == 1 && matches(bytes + kFirstArea, kPayload, kWrittenByVm) &&
                                            matches(bytes + kSecondArea, kPayload, kWrittenByMem)
                                        ? 1
                                        : 0;
            if (write(replyFd, &verdict, 1) != 1) _exit(0);
        } else if (waiter.revents & (POLLHUP | POLLERR)) {
            _exit(0);
        }
    }
}

// Sends a short message in one write.
bool send(int fd, const void* data, size_t size) {
    return write(fd, data, size) == static_cast<ssize_t>(size);
}

// Receives exactly `size` bytes, waiting at most `timeout`.
bool receive(int fd, void* data, size_t size, std::chrono::milliseconds timeout) {
    struct pollfd waiter {};
    waiter.fd = fd;
    waiter.events = POLLIN;
    if (poll(&waiter, 1, static_cast<int>(timeout.count())) <= 0) return false;
    return read(fd, data, size) == static_cast<ssize_t>(size);
}

// The helper's counter, read through the memory core itself.
bool heartbeat(pid_t target, uint64_t address, uint64_t& value) {
    value = 0;
    std::string ignored;
    return readMemory(target, address, &value, sizeof(value), Access::Vm, ignored);
}

// Waits until the counter has grown past `before`. A helper that was stopped or traced for
// even that long never gets there.
bool keepsRunning(pid_t target, uint64_t address, uint64_t before, uint64_t& after) {
    const auto deadline = Clock::now() + 2s;
    for (;;) {
        if (heartbeat(target, address, after) && after > before) return true;
        if (Clock::now() >= deadline) return false;
        std::this_thread::sleep_for(1ms);
    }
}

}  // namespace

SelfTestReport runSelfTest() {
    SelfTestReport report;
    const auto check = [&report](std::string name, bool passed, std::string detail = {}) {
        if (passed) ++report.passed;
        report.checks.push_back(SelfTestCheck {std::move(name), passed, std::move(detail)});
    };
    // A call that must be refused: it fails and the reason contains `expected`.
    const auto refused = [&](std::string name, bool attempted, const std::string& reason, const char* expected) {
        const bool ok = !attempted && (expected == nullptr || reason.find(expected) != std::string::npos);
        check(std::move(name), ok,
              ok ? reason : attempted ? "it succeeded instead of being refused" : "unexpected reason: " + reason);
    };
    std::string error;
    report.testerContext = processContext(getpid());

    int command[2] = {-1, -1};
    int reply[2] = {-1, -1};
    if (pipe(command) != 0 || pipe(reply) != 0) {
        const std::string reason = strerror(errno);
        for (const int fd : {command[0], command[1], reply[0], reply[1]}) {
            if (fd >= 0) ::close(fd);
        }
        check("start the helper process", false, "cannot create pipes: " + reason);
        return report;
    }

    const pid_t target = fork();
    if (target < 0) {
        const std::string reason = strerror(errno);
        for (const int fd : {command[0], command[1], reply[0], reply[1]}) ::close(fd);
        check("start the helper process", false, "cannot fork: " + reason);
        return report;
    }
    if (target == 0) {
        ::close(command[1]);
        ::close(reply[0]);
        helperMain(command[0], reply[1]);
    }
    ::close(command[0]);
    ::close(reply[1]);

    // Whatever happens below, the helper is killed and reaped and the pipes are closed.
    struct Cleanup {
        pid_t pid = -1;
        int commandFd = -1;
        int replyFd = -1;
        ~Cleanup() {
            if (pid > 0) {
                kill(pid, SIGKILL);
                int status = 0;
                waitpid(pid, &status, 0);
            }
            if (commandFd >= 0) ::close(commandFd);
            if (replyFd >= 0) ::close(replyFd);
        }
    } cleanup {target, command[1], reply[0]};

    Handshake handshake {};
    if (!receive(reply[0], &handshake, sizeof(handshake), kExchangeTimeout)) {
        check("helper process reports its mappings", false, "no handshake within 5 seconds");
        return report;
    }
    check("helper process reports its mappings", true);
    report.pageSize = static_cast<size_t>(handshake.pageSize);
    report.targetContext = processContext(target);

    ProcessInfo info;
    if (identifyProcess(target, info, error)) {
        const bool ok = !info.name.empty() && info.uid == getuid();
        check("process identity (pid, uid, name, context)", ok,
              format("pid %d, uid %d, name %s, context %s", static_cast<int>(info.pid), static_cast<unsigned>(info.uid),
                     info.name.c_str(), info.context.c_str()));
    } else {
        check("process identity (pid, uid, name, context)", false, error);
    }

    std::string maps;
    std::vector<Region> regions;
    if (readMaps(target, maps, error) && parseRegions(maps, regions, error)) {
        report.regionCount = regions.size();
        const Region* writableRegion = findRegion(regions, handshake.writable);
        const Region* readOnlyRegion = findRegion(regions, handshake.readOnly);
        const Region* inaccessibleRegion = findRegion(regions, handshake.inaccessible);
        const bool ok = writableRegion != nullptr && writableRegion->writable && !writableRegion->shared &&
                        readOnlyRegion != nullptr && readOnlyRegion->readable && !readOnlyRegion->writable &&
                        inaccessibleRegion != nullptr && !inaccessibleRegion->readable && !inaccessibleRegion->writable;
        check("maps show the helper's rw, r-- and --- mappings", ok,
              format("%zu mappings in total", regions.size()));
    } else {
        check("maps show the helper's rw, r-- and --- mappings", false, error);
    }

    uint8_t buffer[kPayload];
    for (const Access access : {Access::Vm, Access::ProcMem}) {
        const std::string label = access == Access::Vm ? "process_vm_readv" : "/proc/pid/mem";
        if (readMemory(target, handshake.writable + kFirstArea, buffer, kPayload, access, error)) {
            const bool ok = matches(buffer, kPayload, kInitial);
            check("read through " + label, ok, ok ? "" : "the content differs from what the helper wrote");
        } else {
            check("read through " + label, false, error);
        }
    }

    uint64_t before = 0;
    const bool started = heartbeat(target, handshake.writable, before);

    fill(buffer, kPayload, kWrittenByVm);
    const bool writtenByVm =
        writeMemory(target, handshake.writable + kFirstArea, buffer, kPayload, Access::Vm, "selftest", error);
    check("write through process_vm_writev", writtenByVm, writtenByVm ? "" : error);
    uint8_t echo[kPayload];
    bool ok = writtenByVm && readMemory(target, handshake.writable + kFirstArea, echo, kPayload, Access::ProcMem, error) &&
              matches(echo, kPayload, kWrittenByVm);
    check("that write is visible through /proc/pid/mem", ok, ok ? "" : error);

    fill(buffer, kPayload, kWrittenByMem);
    const bool writtenByMem =
        writeMemory(target, handshake.writable + kSecondArea, buffer, kPayload, Access::ProcMem, "selftest", error);
    check("write through /proc/pid/mem", writtenByMem, writtenByMem ? "" : error);
    ok = writtenByMem && readMemory(target, handshake.writable + kSecondArea, echo, kPayload, Access::Vm, error) &&
         matches(echo, kPayload, kWrittenByMem);
    check("that write is visible through process_vm_readv", ok, ok ? "" : error);

    // The helper judges its own memory: the one view that is not ours.
    uint8_t verdict = 0;
    if (send(command[1], "\x01", 1) && receive(reply[0], &verdict, 1, kExchangeTimeout)) {
        check("the helper sees both writes in its own memory", verdict == 1,
              verdict == 1 ? "" : "the helper reports different content");
    } else {
        check("the helper sees both writes in its own memory", false, "the helper did not answer");
    }

    // Evidence that the helper was never stopped or attached to while we worked on it.
    uint64_t after = before;
    TaskStatus status;
    const bool advanced = started && keepsRunning(target, handshake.writable, before, after);
    const bool tracerKnown = readTaskStatus(target, status, error);
    const bool untraced = tracerKnown && status.tracerPid == 0 && status.state != 't' && status.state != 'T';
    check("helper kept running and was never traced", advanced && untraced,
          format("counter %llu -> %llu, state %c, tracer pid %d", static_cast<unsigned long long>(before),
                 static_cast<unsigned long long>(after), tracerKnown ? status.state : '?',
                 tracerKnown ? static_cast<int>(status.tracerPid) : -1));

    // Refusals. Nothing below may change the helper's memory.
    const char* const noRead = "without read permission";
    const char* const noWrite = "without write permission";
    refused("reading a PROT_NONE page is refused", readMemory(target, handshake.inaccessible, buffer, 8, Access::Vm, error),
            error, noRead);
    refused("writing a read-only page is refused (process_vm_writev)",
            writeMemory(target, handshake.readOnly, buffer, kPayload, Access::Vm, "selftest", error), error, noWrite);
    refused("writing a read-only page is refused (/proc/pid/mem)",
            writeMemory(target, handshake.readOnly, buffer, kPayload, Access::ProcMem, "selftest", error), error, noWrite);
    ok = readMemory(target, handshake.readOnly, buffer, kPayload, Access::Vm, error) && matches(buffer, kPayload, kConstant);
    check("the read-only page is unchanged", ok, ok ? "" : error);
    // Nothing is mapped above the last region, so a read that starts inside it and crosses
    // its end must be refused as unmapped. (Any other mapping may have a neighbour.)
    const Region* top = regions.empty() ? nullptr : &regions.back();
    if (top != nullptr && top->readable) {
        refused("reading across the end of a mapping is refused",
                readMemory(target, top->end - 8, buffer, 16, Access::Vm, error), error, "not mapped");
    } else {
        check("reading across the end of a mapping is refused", false, "no readable last mapping to cross");
    }

    // AGENTS.md §2.3: both writes were logged before they happened.
    std::string log;
    const std::string marker = format(" selftest %d ", static_cast<int>(target));
    const std::string address = hex(handshake.writable + kFirstArea);
    const bool recorded = readFile(kWriteAheadLog, 16u << 20, log, error) && log.find(marker) != std::string::npos &&
                          log.find(address) != std::string::npos && log.find("W ") != std::string::npos &&
                          log.find("R ") != std::string::npos;
    check("write-ahead log holds intent and outcome of the writes", recorded, recorded ? "" : error);

    // A process that is gone cannot be touched any more.
    kill(target, SIGKILL);
    int exitStatus = 0;
    waitpid(target, &exitStatus, 0);
    cleanup.pid = -1;
    refused("a dead process cannot be read", readMemory(target, handshake.writable, buffer, kPayload, Access::Vm, error),
            error, nullptr);
    refused("a dead process cannot be written",
            writeMemory(target, handshake.writable, buffer, kPayload, Access::Vm, "selftest", error), error, nullptr);
    return report;
}

}  // namespace memk
