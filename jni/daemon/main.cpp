// memk-sud: entry point and command line of the MemoryKSU back-end daemon.
//
// Who calls what (docs/Architecture.md):
//   start      service.sh (boot), hotinstall.sh (hot install), action.sh
//   status     action.sh and the WebUI (status --json)
//   stop       hotinstall.sh, uninstall.sh
//   ps, maps, read, write, selftest   the root shell: inspection and the M1 test
#include <climits>
#include <csignal>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "commands.h"
#include "mem/memory.h"
#include "state.h"
#include "util/format.h"
#include "supervisor.h"
#include "version.h"

namespace {

void printUsage(std::FILE* out) {
    std::fprintf(out,
                 "memk-sud %s (build %s) - MemoryKSU back-end daemon\n"
                 "\n"
                 "usage: memk-sud <command> [options]\n"
                 "\n"
                 "  start [--module-dir DIR]                 start detached; reports the running pid if already up\n"
                 "  run [--module-dir DIR]                   run in the foreground (debugging)\n"
                 "  status [--json]                          exit 0 when running, 3 when not, 1 on error\n"
                 "  stop                                     SIGTERM the daemon; SIGKILL after 5 s\n"
                 "  ps [--package NAME]                      list processes as JSON\n"
                 "  maps <pid>                               list the memory regions of a process as JSON\n"
                 "  read <pid> <addr> <len> [--via vm|mem]   hex dump of another process's memory\n"
                 "  write <pid> <addr> <hexdigits> [--via vm|mem]  write to another process (logged first)\n"
                 "  selftest [--json]                        test the memory core on a helper process\n"
                 "  script <list|install|show|grant|revoke|enable|disable|run|stop|reset|remove> ...  root-only daemon IPC\n"
                 "  version                                  print the version and build id\n"
                 "\n"
                 "The daemon keeps all of its state in %s.\n",
                 MEMK_VERSION, MEMK_BUILD_ID, memk::kSandboxDir);
}

struct CommandLine {
    std::string command;
    std::vector<std::string> args;
    std::string moduleDir;
    std::string package;
    memk::Access access = memk::Access::Vm;
    bool accessGiven = false;
    bool json = false;
    bool help = false;
};

bool parseCommandLine(int argc, char** argv, CommandLine& out, std::string& error) {
    const auto value = [&](int& index, const char* option, std::string& target) {
        if (index + 1 == argc) {
            error = std::string(option) + " needs a value";
            return false;
        }
        target = argv[++index];
        return true;
    };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            out.help = true;
            return true;
        }
        if (arg == "--json") {
            out.json = true;
        } else if (arg == "--module-dir") {
            if (!value(i, "--module-dir", out.moduleDir)) return false;
        } else if (arg == "--package") {
            if (!value(i, "--package", out.package)) return false;
        } else if (arg == "--via") {
            std::string via;
            if (!value(i, "--via", via)) return false;
            if (via != "vm" && via != "mem") {
                error = "--via must be vm or mem";
                return false;
            }
            out.accessGiven = true;
            out.access = via == "vm" ? memk::Access::Vm : memk::Access::ProcMem;
        } else if (arg.starts_with('-')) {
            error = "unknown option " + std::string(arg);
            return false;
        } else if (out.command.empty()) {
            out.command = arg;
        } else {
            out.args.emplace_back(arg);
        }
    }
    return true;
}

// Which options each command accepts, and how many plain arguments it takes.
struct CommandSpec {
    std::string_view name;
    size_t arguments;
    bool moduleDir;
    bool package;
    bool via;
    bool json;
};

constexpr CommandSpec kCommands[] = {
    {"start", 0, true, false, false, false},    {"run", 0, true, false, false, false},
    {"status", 0, false, false, false, true},   {"stop", 0, false, false, false, false},
    {"ps", 0, false, true, false, false},       {"maps", 1, false, false, false, false},
    {"read", 3, false, false, true, false},     {"write", 3, false, false, true, false},
    {"selftest", 0, false, false, false, true}, {"version", 0, false, false, false, false},
};

// 0-3: command-line mistakes, 1: the command failed.
int dispatch(const CommandLine& cli, std::string& error) {
    if (cli.command == "script") {
        if (!cli.moduleDir.empty() || !cli.package.empty() || cli.accessGiven || cli.json) {
            error = "script subcommands do not accept top-level options";
            return 2;
        }
        return memk::cmdScript(cli.args);
    }
    const CommandSpec* spec = nullptr;
    for (const CommandSpec& candidate : kCommands) {
        if (candidate.name == cli.command) spec = &candidate;
    }
    if (spec == nullptr) {
        error = "unknown command '" + cli.command + "'";
        return 2;
    }
    // True, and sets `error`, when an option was given that this command does not accept.
    const auto only = [&](bool accepted, bool used, const char* option) {
        if (accepted || !used) return false;
        error = std::string(option) + " is not valid for " + std::string(cli.command);
        return true;
    };
    if (cli.args.size() != spec->arguments) {
        error = memk::format("%s takes %zu argument(s), %zu given", std::string(spec->name).c_str(), spec->arguments,
                             cli.args.size());
        return 2;
    }
    if (only(spec->moduleDir, !cli.moduleDir.empty(), "--module-dir") ||
        only(spec->package, !cli.package.empty(), "--package") || only(spec->via, cli.accessGiven, "--via") ||
        only(spec->json, cli.json, "--json")) {
        return 2;
    }

    if (cli.command == "start") return memk::startDetached({cli.moduleDir});
    if (cli.command == "run") return memk::runForeground({cli.moduleDir});
    if (cli.command == "status") return memk::printStatus(cli.json);
    if (cli.command == "stop") return memk::stopDaemon();
    if (cli.command == "ps") return memk::cmdListProcesses(cli.package);
    if (cli.command == "version") {
        std::printf("memk-sud %s (build %s)\n", MEMK_VERSION, MEMK_BUILD_ID);
        return 0;
    }
    if (cli.command == "selftest") {
        // The test performs writes, which must be attributable like any other.
        if (!memk::openWriteAheadLog(error)) return 1;
        return memk::cmdSelfTest(cli.json);
    }

    // maps, read and write all start with a pid.
    unsigned long long pidNumber = 0;
    unsigned long long address = 0;
    unsigned long long amount = 0;
    if (!memk::parseNumber(cli.args[0], pidNumber) || pidNumber == 0 || pidNumber > INT_MAX) {
        error = "the pid must be a positive number";
        return 2;
    }
    const pid_t pid = static_cast<pid_t>(pidNumber);
    if (cli.command == "maps") return memk::cmdMaps(pid);
    if (!memk::parseNumber(cli.args[1], address)) {
        error = "the address must be a number (0x prefix for hexadecimal)";
        return 2;
    }
    if (cli.command == "write") {
        if (!memk::openWriteAheadLog(error)) return 1;
        return memk::cmdWrite(pid, address, cli.args[2], cli.access);
    }
    if (!memk::parseNumber(cli.args[2], amount) || amount == 0 || amount > (1ull << 20)) {
        error = "the length must be between 1 and 1048576 bytes";
        return 2;
    }
    return memk::cmdRead(pid, address, static_cast<size_t>(amount), cli.access);
}

}  // namespace

int main(int argc, char** argv) {
    // Writes to a closed pipe must surface as EPIPE, not kill the daemon.
    std::signal(SIGPIPE, SIG_IGN);

    CommandLine cli;
    std::string error;
    if (!parseCommandLine(argc, argv, cli, error)) {
        std::fprintf(stderr, "memk-sud: %s\n", error.c_str());
        printUsage(stderr);
        return 2;
    }
    if (cli.help) {
        printUsage(stdout);
        return 0;
    }
    if (cli.command.empty()) {
        std::fputs("memk-sud: no command given\n", stderr);
        printUsage(stderr);
        return 2;
    }
    if (!cli.moduleDir.empty() && (cli.moduleDir.front() != '/' || cli.moduleDir.back() == '/')) {
        std::fputs("memk-sud: --module-dir needs an absolute path without a trailing slash\n", stderr);
        return 2;
    }

    const int result = dispatch(cli, error);
    if (result == 2) {
        std::fprintf(stderr, "memk-sud: %s\n", error.c_str());
        printUsage(stderr);
    } else if (result != 0 && !error.empty()) {
        std::fprintf(stderr, "memk-sud: %s\n", error.c_str());
    }
    return result;
}
