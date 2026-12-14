#include "supervisor.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#include "../log/log.h"
#include "../mem/memory.h"
#include "../mem/process.h"
#include "../util/format.h"
#include "../util/json.h"
#include "../ipc/server.h"
#include "version.h"

namespace memk {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// `status` and `stop` hold the pid-file lock only for microseconds; a daemon holds it for
// its whole lifetime. Keep retrying this long before concluding that a daemon is running.
constexpr auto kProbeGrace = 500ms;
// Grace period between SIGTERM and SIGKILL when stopping.
constexpr auto kTermGrace = 5s;
// A detached daemon must report the result of its startup within this time.
constexpr auto kReadyTimeout = 10s;
constexpr auto kPollStep = 20ms;

constexpr int kNotRunningExit = 3;

void report(const std::string& error) {
    std::fprintf(stderr, "memk-sud: %s\n", error.c_str());
}

// SIGTERM and SIGINT are blocked in every process of the daemon tree and consumed by
// sigtimedwait() in the supervisor loop: no handler ever runs, so no async-signal-unsafe
// code can be interrupted. Blocked in the parent before any fork, inherited by the children.
void blockTerminationSignals() {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    sigprocmask(SIG_BLOCK, &set, nullptr);
}

enum class Acquire { Locked, AlreadyRunning, Failed };

Acquire acquirePidFile(PidFile& file, pid_t& holder, std::string& error) {
    const auto deadline = Clock::now() + kProbeGrace;
    for (;;) {
        if (file.tryLock()) return Acquire::Locked;
        const int err = errno;
        if (err != EWOULDBLOCK) {
            error = format("cannot lock %s: %s", kPidFile, strerror(err));
            return Acquire::Failed;
        }
        if (Clock::now() >= deadline) {
            holder = -1;
            file.readPid(holder);
            return Acquire::AlreadyRunning;
        }
        std::this_thread::sleep_for(kPollStep);
    }
}

// Shared by `start` and `run`: sandbox, pid file, single-instance lock.
Acquire prepareInstance(PidFile& pidFile, pid_t& holder, std::string& error) {
    if (!ensureSandbox(error)) return Acquire::Failed;
    if (!pidFile.open(true, error)) return Acquire::Failed;
    return acquirePidFile(pidFile, holder, error);
}

// True when the daemon must stop because its module was switched off or removed.
bool moduleDeactivated(const std::string& moduleDir, std::string& reason) {
    // Anything but "definitely absent" counts as present: when in doubt, stop (AGENTS.md §1.5).
    const auto absent = [](const std::string& path) {
        struct stat status {};
        return stat(path.c_str(), &status) != 0 && (errno == ENOENT || errno == ENOTDIR);
    };
    const std::string flags = moduleDir + "/";
    if (absent(moduleDir)) {
        reason = "the module directory " + moduleDir + " disappeared";
        return true;
    }
    if (!absent(flags + "disable")) {
        reason = "the module was disabled in the KernelSU manager";
        return true;
    }
    if (!absent(flags + "remove")) {
        reason = "the module was marked for removal in the KernelSU manager";
        return true;
    }
    return false;
}

// The fully detached daemon process. Reports "<ok|err> <text>" to the parent through
// `readyFd`, then never returns.
[[noreturn]] void daemonMain(const StartOptions& options, PidFile& pidFile, int readyFd) {
    std::string error;
    if (!pidFile.writePid(getpid())) {
        error = format("cannot write %s: %s", kPidFile, strerror(errno));
    } else if (!log::open(kDaemonLog, error)) {
        // `error` was set by log::open.
    }
    if (!error.empty()) {
        dprintf(readyFd, "err %s\n", error.c_str());
        report(error);
        _exit(1);
    }

    // No terminal from here on: diagnostics go to the log file only.
    const int nullFd = ::open("/dev/null", O_RDWR);
    if (nullFd >= 0) {
        dup2(nullFd, STDIN_FILENO);
        dup2(nullFd, STDOUT_FILENO);
        dup2(nullFd, STDERR_FILENO);
        if (nullFd > STDERR_FILENO) ::close(nullFd);
    }
    umask(027);
    if (chdir("/") != 0) log::logf(log::Level::Warn, "chdir(\"/\") failed: %s", strerror(errno));

    _exit(runDaemonLoop(options, pidFile, readyFd));
}

// Reads the daemon's startup report from `readyFd`. Returns 0 with the daemon pid in
// `daemonPid`, or 1 with `error` set.
int awaitStartup(int readyFd, pid_t& daemonPid, std::string& error) {
    struct pollfd waiter {};
    waiter.fd = readyFd;
    waiter.events = POLLIN;
    const int timeoutMs =
        static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(kReadyTimeout).count());
    if (poll(&waiter, 1, timeoutMs) == 0) {
        error = "the daemon did not report its startup within 10 seconds";
        return 1;
    }

    char buffer[512];
    const ssize_t size = read(readyFd, buffer, sizeof(buffer) - 1);
    if (size <= 0) {
        error = format("the daemon exited during startup (details in %s)", kDaemonLog);
        return 1;
    }
    buffer[size] = '\0';
    const std::string_view message(buffer, size);

    if (message.starts_with("ok ")) {
        const std::string_view pidText = message.substr(3);
        int pid = 0;
        const char* first = pidText.data();
        const char* last = first + pidText.size();
        if (std::from_chars(first, last, pid).ec == std::errc{} && pid > 0) {
            daemonPid = pid;
            return 0;
        }
    }
    const size_t space = message.find(' ');
    error = space == std::string_view::npos ? std::string(message) : std::string(message.substr(space + 1));
    while (!error.empty() && error.back() == '\n') error.pop_back();
    return 1;
}

}  // namespace

int runDaemonLoop(const StartOptions& options, PidFile& pidFile, int readyFd) {
    log::logf(log::Level::Info, "memk-sud %s (build %s) running as pid %d", MEMK_VERSION, MEMK_BUILD_ID,
              static_cast<int>(getpid()));
    if (!options.module_dir.empty()) {
        log::logf(log::Level::Info, "watching %s for the disable/remove flags", options.module_dir.c_str());
    }
    // Recorded for support: memory access is governed by SELinux contexts (AGENTS.md §2.4).
    log::logf(log::Level::Info, "running in SELinux context %s", processContext(getpid()).c_str());
    // Fail closed: a daemon that cannot attribute writes must not offer them.
    std::string error;
    ipc::Server server;
    if (!openWriteAheadLog(error) || !server.start(error)) {
        log::logf(log::Level::Error, "daemon initialization failed: %s", error.c_str());
        if (readyFd >= 0) { dprintf(readyFd, "err %s\n", error.c_str()); ::close(readyFd); }
        pidFile.remove();
        return 1;
    }
    if (readyFd >= 0) { dprintf(readyFd, "ok %d\n", static_cast<int>(getpid())); ::close(readyFd); }

    sigset_t termination;
    sigemptyset(&termination);
    sigaddset(&termination, SIGTERM);
    sigaddset(&termination, SIGINT);
    timespec tick {};
    tick.tv_sec = static_cast<time_t>(kSupervisorTick.count());

    std::string reason;
    for (;;) {
        if (!options.module_dir.empty() && moduleDeactivated(options.module_dir, reason)) break;

        const int signalNumber = sigtimedwait(&termination, nullptr, &tick);
        if (signalNumber >= 0) {
            reason = signalNumber == SIGTERM ? "SIGTERM" : "SIGINT";
            break;
        }
        if (errno != EAGAIN) {
            // No handler is installed, so nothing can interrupt the wait (no EINTR): any
            // other failure is unexpected. Log it and pause so the loop cannot spin.
            log::logf(log::Level::Warn, "sigtimedwait failed: %s", strerror(errno));
            std::this_thread::sleep_for(kSupervisorTick);
        }
    }

    log::logf(log::Level::Info, "stopping: %s", reason.c_str());
    server.stop();
    // The lock is still held, so no other process can be mid-way through `start`: removing
    // the pid file cannot race with a new daemon.
    pidFile.remove();
    return 0;
}

int runForeground(const StartOptions& options) {
    blockTerminationSignals();
    PidFile pidFile;
    pid_t holder = -1;
    std::string error;
    switch (prepareInstance(pidFile, holder, error)) {
        case Acquire::AlreadyRunning:
            report(format("another daemon is running (pid %d); stop it first", static_cast<int>(holder)));
            return 1;
        case Acquire::Failed:
            report(error);
            return 1;
        case Acquire::Locked:
            break;
    }
    if (!pidFile.writePid(getpid())) {
        report(format("cannot write %s: %s", kPidFile, strerror(errno)));
        return 1;
    }
    log::setMirrorStderr(true);
    if (!log::open(kDaemonLog, error)) {
        report(error);
        return 1;
    }
    return runDaemonLoop(options, pidFile);
}

int startDetached(const StartOptions& options) {
    blockTerminationSignals();
    PidFile pidFile;
    pid_t daemonPid = -1;
    std::string error;
    switch (prepareInstance(pidFile, daemonPid, error)) {
        case Acquire::AlreadyRunning:
            std::printf("memk-sud: already running (pid %d)\n", static_cast<int>(daemonPid));
            return 0;
        case Acquire::Failed:
            report(error);
            return 1;
        case Acquire::Locked:
            break;
    }

    int ready[2];
    if (pipe(ready) != 0) {
        report(format("cannot create the startup pipe: %s", strerror(errno)));
        return 1;
    }

    const pid_t intermediate = fork();
    if (intermediate < 0) {
        report(format("cannot fork: %s", strerror(errno)));
        return 1;
    }
    if (intermediate == 0) {
        // Child 1: become a session leader, then fork again so that the daemon is not a
        // session leader and can never acquire a controlling terminal.
        ::close(ready[0]);
        if (setsid() < 0) {
            const std::string failure = format("cannot detach (setsid): %s", strerror(errno));
            dprintf(ready[1], "err %s\n", failure.c_str());
            _exit(1);
        }
        const pid_t daemon = fork();
        if (daemon < 0) {
            const std::string failure = format("cannot fork the daemon: %s", strerror(errno));
            dprintf(ready[1], "err %s\n", failure.c_str());
            _exit(1);
        }
        if (daemon > 0) _exit(0);
        daemonMain(options, pidFile, ready[1]);
    }

    // Parent: the daemon inherited the lock through the shared open file description, so it
    // stays held after this process exits.
    ::close(ready[1]);
    int status = 0;
    waitpid(intermediate, &status, 0);
    const int result = awaitStartup(ready[0], daemonPid, error);
    ::close(ready[0]);
    if (result != 0) {
        report(error);
        return result;
    }
    std::printf("memk-sud: started (pid %d)\n", static_cast<int>(daemonPid));
    return 0;
}

int printStatus(bool json) {
    bool running = false;
    pid_t pid = -1;
    PidFile pidFile;
    std::string error;
    if (!pidFile.open(false, error)) {
        if (pidFile.err() != ENOENT) {
            report(error);
            return 1;
        }
    } else if (!pidFile.tryLock()) {
        if (errno != EWOULDBLOCK) {
            report(format("cannot lock %s: %s", kPidFile, strerror(errno)));
            return 1;
        }
        running = true;
        pidFile.readPid(pid);
    } else {
        pidFile.unlock();
    }

    if (json) {
        std::printf("{\"running\":%s,\"pid\":%d,\"version\":\"%s\",\"build\":\"%s\",\"sandbox\":\"%s\",\"context\":%s}\n",
                    running ? "true" : "false", static_cast<int>(pid), MEMK_VERSION, MEMK_BUILD_ID, kSandboxDir,
                    jsonString(processContext(getpid())).c_str());
    } else if (running) {
        std::printf("memk-sud: running (pid %d), version %s, build %s\n", static_cast<int>(pid), MEMK_VERSION,
                    MEMK_BUILD_ID);
    } else {
        std::printf("memk-sud: not running\n");
    }
    return running ? 0 : kNotRunningExit;
}

int stopDaemon() {
    PidFile pidFile;
    std::string error;
    if (!pidFile.open(false, error)) {
        if (pidFile.err() != ENOENT) {
            report(error);
            return 1;
        }
        std::printf("memk-sud: not running\n");
        return 0;
    }

    pid_t pid = -1;
    // 0: SIGTERM stage, 1: SIGKILL stage. `stageSent` is reset when the stage advances.
    int stage = 0;
    bool stageSent = false;
    auto deadline = Clock::now() + kTermGrace;
    for (;;) {
        if (pidFile.tryLock()) {
            // The lock is free again: no daemon is running.
            pidFile.unlock();
            break;
        }
        if (errno != EWOULDBLOCK) {
            report(format("cannot lock %s: %s", kPidFile, strerror(errno)));
            return 1;
        }
        if (Clock::now() >= deadline) {
            if (stage == 1) {
                report(format("pid %d did not exit after SIGKILL", static_cast<int>(pid)));
                return 1;
            }
            ++stage;
            stageSent = false;
            deadline = Clock::now() + kTermGrace;
        }
        if (!stageSent) {
            stageSent = true;
            if (!pidFile.readPid(pid)) {
                report(format("%s is locked but holds no pid", kPidFile));
                return 1;
            }
            // ESRCH only means the daemon is already exiting.
            kill(pid, stage == 0 ? SIGTERM : SIGKILL);
        }
        std::this_thread::sleep_for(kPollStep);
    }

    if (!stageSent) {
        std::printf("memk-sud: not running\n");
    } else if (stage == 1) {
        std::printf("memk-sud: stopped pid %d (forced with SIGKILL)\n", static_cast<int>(pid));
    } else {
        std::printf("memk-sud: stopped (pid %d)\n", static_cast<int>(pid));
    }
    return 0;
}

}  // namespace memk
