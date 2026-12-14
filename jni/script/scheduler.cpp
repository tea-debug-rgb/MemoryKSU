#include "scheduler.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <charconv>
#include <cstring>
#include "daemon/state.h"
#include "log/log.h"
#include "mem/memory.h"
#include "util/files.h"
#include "util/format.h"
#include "util/json.h"
namespace memk::script {
namespace {
constexpr size_t kSourceLimit = 1u << 20;
constexpr size_t kMaxScripts = 32;
std::string child(const std::string& directory, const char* name) { return directory + "/" + name; }
Reply failure(const std::string& reason) { return {false, "{\"ok\":false,\"error\":" + jsonString(reason) + "}"}; }
Reply success(const std::string& data = "null") { return {true, "{\"ok\":true,\"data\":" + data + "}"}; }
bool decodeBundle(const std::string& data, Manifest& manifest, std::string& source, std::string& error) {
    const size_t newline = data.find('\n');
    size_t size = 0;
    if (newline == std::string::npos) { error = "invalid bundle header"; return false; }
    const auto parsed = std::from_chars(data.data(), data.data() + newline, size);
    if (parsed.ec != std::errc{} || parsed.ptr != data.data() + newline || size > 65536 || size > data.size() - newline - 1) {
        error = "invalid bundle manifest length"; return false;
    }
    if (!parseManifest(std::string_view(data).substr(newline + 1, size), manifest, error)) return false;
    source = data.substr(newline + 1 + size);
    return true;
}
}
Scheduler::~Scheduler() { shutdown(); }
void Scheduler::stop(Entry& entry) {
    if (!entry.run) return;
    entry.run->stop.store(true);
    if (entry.run->worker.joinable()) entry.run->worker.join();
}
void Scheduler::shutdown() {
    for (auto& [name, entry] : entries_) { (void)name; if (entry.run) entry.run->stop.store(true); }
    for (auto& [name, entry] : entries_) { (void)name; stop(entry); }
}
bool Scheduler::init(std::string& error) {
    if (!privateDirectory(kScriptsDir, error) || !store_.load(error)) return false;
    DIR* dir = opendir(kScriptsDir);
    if (dir == nullptr) { error = "cannot enumerate installed scripts"; return false; }
    while (const dirent* item = readdir(dir)) {
        const std::string name = item->d_name;
        if (name == "." || name == "..") continue;
        if (!validScriptName(name) || entries_.size() >= kMaxScripts) {
            error = "invalid installed script directory or more than 32 scripts"; closedir(dir); return false;
        }
        const std::string path = std::string(kScriptsDir) + "/" + name;
        std::string data;
        Entry entry;
        if (!privateDirectory(path, error) || !privateDirectory(child(path, "data"), error) ||
            !readRegular(child(path, "bundle"), kSourceLimit + 65560, data, error) ||
            !decodeBundle(data, entry.manifest, entry.source, error) || entry.manifest.name != name) {
            if (error.empty()) error = "installed bundle name does not match directory";
            closedir(dir); return false;
        }
        entries_.emplace(name, std::move(entry));
    }
    closedir(dir);
    return true;
}
bool Scheduler::install(const std::string& sourceDir, std::string& error) {
    std::string manifestText, source;
    const std::string base = sourceDir + "/";
    Manifest manifest;
    if (!readRegular(base + "manifest.conf", 65536, manifestText, error) ||
        !parseManifest(manifestText, manifest, error) || !readRegular(base + "script.lua", kSourceLimit, source, error)) return false;
    const auto found = entries_.find(manifest.name);
    if (found != entries_.end() && found->second.run && found->second.run->running.load()) {
        error = "stop the script before replacing it"; return false;
    }
    if (found == entries_.end() && entries_.size() >= kMaxScripts) { error = "at most 32 installed scripts"; return false; }
    // Syntax-check with the same text-only loader as execution. No script runs here.
    Host validator;
    ScriptContext ctx;
    std::atomic_bool canceled{false};
    ctx.stopRequested = &canceled;
    ctx.deadline = std::chrono::steady_clock::time_point::max();
    if (!validator.create(std::move(ctx), error) || !validator.validate(source, error)) return false;
    const std::string directory = std::string(kScriptsDir) + "/" + manifest.name;
    const bool fresh = found == entries_.end();
    struct stat status {};
    if (fresh && (lstat(directory.c_str(), &status) == 0 || errno != ENOENT)) {
        error = "untracked script directory already exists";
        return false;
    }
    const auto rollback = [&] {
        // Only a directory created by this installation is eligible for cleanup.
        if (fresh) {
            unlink(child(directory, "bundle.tmp").c_str());
            unlink(child(directory, "bundle").c_str());
            rmdir(child(directory, "data").c_str());
            rmdir(directory.c_str());
        }
        return false;
    };
    if (!privateDirectory(directory, error) || !privateDirectory(child(directory, "data"), error)) return rollback();
    // Updating code always revokes prior approvals, even when requested capabilities shrink.
    if (!store_.remove(manifest.name, error)) return rollback();
    const std::string bundle = std::to_string(manifestText.size()) + "\n" + manifestText + source;
    if (!writeAtomic(directory, "bundle", bundle, error)) return rollback();
    if (found != entries_.end()) stop(found->second);
    const std::string name = manifest.name;
    entries_[name] = Entry{std::move(manifest), std::move(source), {}};
    return true;
}
bool Scheduler::start(const std::string& name, std::string& error) {
    Entry& entry = entries_.at(name);
    if (entry.run && entry.run->running.load()) { error = "script is already running"; return false; }
    size_t active = 0;
    for (const auto& [id, current] : entries_) { (void)id; if (current.run && current.run->running.load()) ++active; }
    if (active >= 4) { error = "at most four scripts may run concurrently"; return false; }
    if (!store_.grants(name).enabled) { error = "permission denied: script is not enabled by user"; return false; }
    stop(entry);
    auto run = std::make_shared<Run>();
    run->running.store(true);
    const Manifest manifest = entry.manifest;
    const std::string source = entry.source;
    run->worker = std::thread([this, name, manifest, source, run] {
        perms::Engine engine(name, manifest, store_);
        ScriptContext ctx;
        ctx.name = name;
        ctx.engine = &engine;
        ctx.stopRequested = &run->stop;
        ctx.sandboxDir = child(std::string(kScriptsDir) + "/" + name, "data");
        ctx.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        ctx.log = [run](const char* level, const std::string& tag, const std::string& message) {
            std::lock_guard<std::mutex> lock(run->mutex);
            if (run->lines.size() == 256) run->lines.pop_front();
            run->lines.push_back(format("%s [%s] %s", level, tag.c_str(), message.c_str()));
        };
        Host host;
        std::string reason;
        const bool ok = host.create(std::move(ctx), reason) && host.run(name, source, reason);
        if (!ok) {
            std::lock_guard<std::mutex> lock(run->mutex);
            run->error = reason;
            log::logf(log::Level::Warn, "script %s ended: %s", name.c_str(), reason.c_str());
        }
        run->running.store(false);
    });
    entry.run = std::move(run);
    return true;
}
std::string Scheduler::describe(const std::string& name, const Entry& entry, bool console) {
    const auto grants = store_.grants(name);
    std::string targets = "[";
    for (const auto& target : entry.manifest.targets) {
        if (targets.size() != 1) targets += ',';
        const auto requested = entry.manifest.requested.find(target);
        const auto granted = grants.packages.find(target);
        targets += format("{\"package\":%s,\"requested\":%u,\"granted\":%u}", jsonString(target).c_str(),
                           requested == entry.manifest.requested.end() ? 0u : requested->second,
                           granted == grants.packages.end() ? 0u : granted->second);
    }
    targets += ']';
    std::string lines = "[", error;
    if (entry.run) {
        std::lock_guard<std::mutex> lock(entry.run->mutex);
        error = entry.run->error;
        if (console) {
            for (const auto& line : entry.run->lines) { if (lines.size() != 1) lines += ','; lines += jsonString(line); }
        }
    }
    lines += ']';
    return format("{\"name\":%s,\"version\":%s,\"description\":%s,\"enabled\":%s,\"running\":%s,"
                  "\"capabilitiesRequested\":%u,\"capabilitiesGranted\":%u,\"targets\":%s,\"error\":%s,\"console\":%s}",
                  jsonString(name).c_str(), jsonString(entry.manifest.version).c_str(), jsonString(entry.manifest.description).c_str(),
                  grants.enabled ? "true" : "false", entry.run && entry.run->running.load() ? "true" : "false",
                  entry.manifest.capabilities, grants.capabilities, targets.c_str(), jsonString(error).c_str(), lines.c_str());
}
Reply Scheduler::command(const std::vector<std::string>& args) {
    if (args.empty()) return failure("script needs list/install/show/grant/revoke/enable/disable/run/stop/reset");
    const std::string& op = args[0];
    std::string error;
    if (op == "list" && args.size() == 1) {
        std::string out = "[";
        for (const auto& [name, entry] : entries_) { if (out.size() != 1) out += ','; out += describe(name, entry, false); }
        return success(out + "]");
    }
    if (op == "install" && args.size() == 2) return install(args[1], error) ? success() : failure(error);
    if (args.size() < 2 || !validScriptName(args[1]) || entries_.count(args[1]) == 0) return failure("unknown installed script");
    const std::string& name = args[1];
    Entry& entry = entries_.at(name);
    if (op == "show" && args.size() == 2) return success(describe(name, entry));
    if (op == "run" && args.size() == 2) return start(name, error) ? success() : failure(error);
    if (op == "stop" && args.size() == 2) { stop(entry); return success(describe(name, entry)); }
    if (op == "remove" && args.size() == 2) {
        if (!store_.remove(name, error)) return failure(error);
        stop(entry);
        const std::string directory = std::string(kScriptsDir) + "/" + name;
        Fd data(open(child(directory, "data").c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (data.get() < 0) return failure("cannot open script data directory");
        DIR* listing = fdopendir(dup(data.get()));
        if (listing == nullptr) return failure("cannot enumerate script data");
        bool removed = true;
        while (const dirent* item = readdir(listing)) {
            if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0) continue;
            if (unlinkat(data.get(), item->d_name, 0) != 0) removed = false;
        }
        closedir(listing);
        if (!removed || unlink(child(directory, "bundle").c_str()) != 0 ||
            rmdir(child(directory, "data").c_str()) != 0 || rmdir(directory.c_str()) != 0)
            return failure("script cleanup failed; approvals were revoked");
        entries_.erase(name);
        return success();
    }
    if (op == "reset" && args.size() == 2) {
        if (!store_.remove(name, error)) return failure(error);
        stop(entry); return success();
    }
    auto grants = store_.grants(name);
    if ((op == "enable" || op == "disable") && args.size() == 2) {
        grants.enabled = op == "enable";
        if (!store_.setGrants(name, grants, error)) return failure(error);
        if (!grants.enabled) stop(entry);
        return success();
    }
    if ((op == "grant" || op == "revoke") && args.size() == 4) {
        const bool allow = op == "grant";
        if (args[2] == "capability") {
            unsigned bit = 0;
            if (!capabilityFromName(args[3], bit) || (entry.manifest.capabilities & bit) == 0) return failure("capability is not requested by manifest");
            if (allow) grants.capabilities |= bit; else grants.capabilities &= ~bit;
        } else {
            const unsigned bit = args[3] == "read" ? 1u : args[3] == "write" ? 2u : 0u;
            const auto requested = entry.manifest.requested.find(args[2]);
            if (bit == 0 || requested == entry.manifest.requested.end() || (requested->second & bit) == 0) return failure("package permission is not requested by manifest");
            if (allow) grants.packages[args[2]] |= bit; else grants.packages[args[2]] &= ~bit;
            if (grants.packages[args[2]] == 0) grants.packages.erase(args[2]);
        }
        return store_.setGrants(name, grants, error) ? success() : failure(error);
    }
    return failure("invalid script subcommand or arguments");
}
}  // namespace memk::script
