// memk-sud: entry point and command line of the MemoryKSU back-end daemon.
//
// Who calls what (docs/Architecture.md):
//   start   service.sh (boot), hotinstall.sh (hot install), action.sh
//   status  action.sh and the WebUI (status --json)
//   stop    hotinstall.sh, uninstall.sh
#include <csignal>
#include <cstdio>
#include <string>
#include <string_view>

#include "state.h"
#include "supervisor.h"
#include "version.h"

namespace {

void printUsage(std::FILE* out) {
    std::fprintf(out,
                 "memk-sud %s (build %s) - MemoryKSU back-end daemon\n"
                 "\n"
                 "usage: memk-sud <command> [options]\n"
                 "\n"
                 "  start [--module-dir DIR]   start detached; reports the running pid if already up\n"
                 "  run [--module-dir DIR]     run in the foreground (debugging)\n"
                 "  status [--json]            exit 0 when running, 3 when not, 1 on error\n"
                 "  stop                       SIGTERM the daemon; SIGKILL after 5 s\n"
                 "  version                    print the version and build id\n"
                 "\n"
                 "The daemon keeps all of its state in %s.\n",
                 MEMK_VERSION, MEMK_BUILD_ID, memk::kSandboxDir);
}

struct CommandLine {
    std::string command;
    std::string module_dir;
    bool json = false;
    bool help = false;
};

bool parseCommandLine(int argc, char** argv, CommandLine& out, std::string& error) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            out.help = true;
            return true;
        }
        if (arg == "--json") {
            out.json = true;
        } else if (arg == "--module-dir") {
            if (i + 1 == argc) {
                error = "--module-dir needs a directory";
                return false;
            }
            out.module_dir = argv[++i];
        } else if (arg.starts_with('-')) {
            error = "unknown option " + std::string(arg);
            return false;
        } else if (!out.command.empty()) {
            error = "unexpected argument " + std::string(arg);
            return false;
        } else {
            out.command = arg;
        }
    }
    return true;
}

bool validateCommandLine(const CommandLine& cli, std::string& error) {
    const bool usesModuleDir = cli.command == "start" || cli.command == "run";
    if (!cli.module_dir.empty() && !usesModuleDir) {
        error = "--module-dir is only valid for start and run";
        return false;
    }
    if (cli.json && cli.command != "status") {
        error = "--json is only valid for status";
        return false;
    }
    if (!cli.module_dir.empty() && (cli.module_dir.front() != '/' || cli.module_dir.back() == '/')) {
        error = "--module-dir needs an absolute path without a trailing slash";
        return false;
    }
    return true;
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
    if (cli.command.empty() || !validateCommandLine(cli, error)) {
        if (cli.command.empty()) error = "no command given";
        std::fprintf(stderr, "memk-sud: %s\n", error.c_str());
        printUsage(stderr);
        return 2;
    }

    const memk::StartOptions options{cli.module_dir};
    if (cli.command == "start") return memk::startDetached(options);
    if (cli.command == "run") return memk::runForeground(options);
    if (cli.command == "status") return memk::printStatus(cli.json);
    if (cli.command == "stop") return memk::stopDaemon();
    if (cli.command == "version") {
        std::printf("memk-sud %s (build %s)\n", MEMK_VERSION, MEMK_BUILD_ID);
        return 0;
    }

    std::fprintf(stderr, "memk-sud: unknown command '%s'\n", cli.command.c_str());
    printUsage(stderr);
    return 2;
}
