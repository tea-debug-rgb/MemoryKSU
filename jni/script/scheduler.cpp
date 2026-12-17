#include "scheduler.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <charconv>
#include <cstring>
#include <cerrno>
#include <algorithm>
#include <utility>
#include "daemon/state.h"
#include "daemon/version.h"
#include "mem/process.h"
#include "log/log.h"
#include "mem/memory.h"
#include "util/files.h"
#include "util/format.h"
#include "util/json.h"
#include "mcp/tools.h"
namespace memk::script {
namespace {
constexpr size_t kSourceLimit = 1u << 20;
constexpr size_t kMaxScripts = 32;
constexpr size_t kBundleLimit = kSourceLimit + 65560;
constexpr size_t kConsoleBytes = 512u << 10;
bool decimal(std::string_view text, uint64_t& value) {
    if (text.empty()) return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}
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
    const std::string_view text = std::string_view(data).substr(newline + 1 + size);
    if (text.size() > kSourceLimit || text.find('\0') != std::string_view::npos || !validUtf8(text)) {
        error = "script source must be UTF-8 text without NUL bytes, at most 1 MiB"; return false;
    }
    source.assign(text);
    return true;
}
}
Scheduler::~Scheduler() { shutdown(); }
void Scheduler::expireOverlay() {
    if (!overlayToken_.empty() && std::chrono::steady_clock::now() >= overlayDeadline_) {
        overlayToken_.clear();
        overlayEvents_.clear();
    }
}
void Scheduler::discardOverlay(const std::string& name) {
    std::erase_if(overlayEvents_, [&name](const OverlayEvent& event) { return event.script == name; });
}
bool Scheduler::setGrants(const std::string& name, const perms::ScriptGrants& grants, std::string& error) {
    std::lock_guard<std::mutex> lock(overlayMutex_);
    if (!store_.setGrants(name, grants, error)) return false;
    if (!grants.enabled || (grants.capabilities & static_cast<unsigned>(Capability::Overlay)) == 0)
        discardOverlay(name);
    return true;
}
bool Scheduler::removeGrants(const std::string& name, std::string& error) {
    std::lock_guard<std::mutex> lock(overlayMutex_);
    if (!store_.remove(name, error)) return false;
    discardOverlay(name);
    return true;
}
void Scheduler::stop(Entry& entry) {
    if (!entry.run) return;
    entry.run->stop.store(true);
    if (entry.run->worker.joinable()) entry.run->worker.join();
}
void Scheduler::shutdown() {
    std::lock_guard<std::mutex> manager(managerMutex_);
    {
        std::lock_guard<std::mutex> lock(overlayMutex_);
        overlayToken_.clear();
        overlayEvents_.clear();
    }
    for (auto& [name, entry] : entries_) { (void)name; if (entry.run) entry.run->stop.store(true); }
    for (auto& [name, entry] : entries_) { (void)name; stop(entry); }
}
bool Scheduler::init(std::string& error) {
    std::lock_guard<std::mutex> manager(managerMutex_);
    if (!activity_.init(error) || !privateDirectory(kScriptsDir, error) || !store_.load(error)) return false;
    session_ = std::to_string(getpid()) + "-" + std::to_string(activityMillis()) + "-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    DIR* dir = opendir(kScriptsDir);
    if (dir == nullptr) { error = "cannot enumerate installed scripts"; return false; }
    while (const dirent* item = readdir(dir)) {
        const std::string name = item->d_name;
        if (name == "." || name == "..") continue;
        if (!validScriptName(name) || name == "mcp-agent" || entries_.size() >= kMaxScripts) {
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
        entry.revision = uniqueId();
        entry.contentHash = mcp::contentHash(data);
        entries_.emplace(name, std::move(entry));
    }
    closedir(dir);
    return loadReviews(error);
}
bool Scheduler::install(const std::string& sourceDir, std::string& error) {
    std::string manifestText, source;
    const std::string base = sourceDir + "/";
    if (!readRegular(base + "manifest.conf", 65536, manifestText, error) ||
        !readRegular(base + "script.lua", kSourceLimit, source, error)) return false;
    const std::string bundle = std::to_string(manifestText.size()) + "\n" + manifestText + source;
    std::string name;
    return installBundle(bundle, name, error);
}
std::string Scheduler::uniqueId() { return session_ + "-" + std::to_string(++serial_); }
bool Scheduler::installBundle(const std::string& bundle, std::string& installedName, std::string& error) {
    Manifest manifest;
    std::string source;
    if (bundle.size() > kBundleLimit || !decodeBundle(bundle, manifest, source, error)) {
        if (error.empty()) error = "bundle exceeds import limit";
        return false;
    }
    if (manifest.name == "mcp-agent") { error = "mcp-agent is reserved for MCP memory permissions"; return false; }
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
    if (!removeGrants(manifest.name, error)) return rollback();
    if (!writeAtomic(directory, "bundle", bundle, error)) return rollback();
    if (found != entries_.end()) stop(found->second);
    const std::string name = manifest.name;
    entries_[name] = Entry{std::move(manifest), std::move(source), {}, uniqueId(), mcp::contentHash(bundle)};
    installedName = name;
    if (!activity_.record("install", name, fresh ? "installed; disabled with no approvals" : "replaced; disabled with all approvals revoked", error)) {
        error = "bundle installed but " + error; return false;
    }
    return true;
}
bool Scheduler::start(const std::string& name, std::string& error) {
    Entry& entry = entries_.at(name);
    if (pendingScript(name)) { error = "script has an unreviewed submission"; return false; }
    if (entry.run && entry.run->running.load()) { error = "script is already running"; return false; }
    size_t active = 0;
    for (const auto& [id, current] : entries_) { (void)id; if (current.run && current.run->running.load()) ++active; }
    if (active >= 4) { error = "at most four scripts may run concurrently"; return false; }
    if (!store_.grants(name).enabled) { error = "permission denied: script is not enabled by user"; return false; }
    stop(entry);
    auto run = std::make_shared<Run>();
    run->id = uniqueId();
    if (!activity_.record("run-start", name, "run=" + run->id, error)) return false;
    run->running.store(true);
    const Manifest manifest = entry.manifest;
    const std::string source = entry.source;
    const std::string revision = entry.revision;
    run->worker = std::thread([this, name, manifest, source, revision, run] {
        perms::Engine engine(name, manifest, store_);
        ScriptContext ctx;
        uint64_t denied = 0;
        ctx.name = name;
        ctx.engine = &engine;
        ctx.stopRequested = &run->stop;
        ctx.sandboxDir = child(std::string(kScriptsDir) + "/" + name, "data");
        ctx.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(manifest.runtimeSeconds);
        if ((manifest.capabilities & static_cast<unsigned>(Capability::TimeUnlimited)) != 0)
            ctx.unlimited = [&engine] { return engine.allows(perms::Capability::TimeUnlimited, ""); };
        ctx.permissionDenied = [this, name, run, &denied](const std::string& reason) {
            // Denials are security metadata, independent of the logs grant. A script
            // can catch them in a tight pcall loop: bound durable writes per run.
            if (++denied > 8) return;
            std::string error;
            if (!activity_.record("denied", name, "run=" + run->id + "; " + displayText(reason), error)) {
                std::lock_guard<std::mutex> lock(run->mutex);
                run->error = error;
                run->stop.store(true);
                log::logf(log::Level::Error, "%s", error.c_str());
            }
        };
        ctx.overlay = [this, name, revision, run, &engine](const char* kind, std::string_view title,
                                                        std::string_view body) -> const char* {
            std::lock_guard<std::mutex> lock(overlayMutex_);
            expireOverlay();
            // Recheck under the same lock as grant mutations: a call already past
            // the bridge check cannot enqueue after revocation/disable/removal.
            if (!engine.allows(perms::Capability::Overlay, ""))
                return "permission denied: overlay capability not granted or script disabled";
            if (run->stop.load()) return "script stopped";
            if (overlayToken_.empty()) return "front-end unavailable: no active overlay session";
            if (overlayEvents_.size() >= 64) return "overlay queue full: at most 64 pending events";
            overlayEvents_.push_back({name, revision, kind, std::string(title), std::string(body)});
            return nullptr;
        };
        ctx.log = [run](const char* level, const std::string& tag, const std::string& message) {
            std::lock_guard<std::mutex> lock(run->mutex);
            if (run->lines.size() == 256) run->lines.pop_front();
            run->lines.push_back({run->next++, activityMillis(), displayText(format("%s [%s] %s", level, tag.c_str(), message.c_str()), 8192)});
        };
        Host host;
        std::string reason;
        const bool ok = host.create(std::move(ctx), reason) && host.run(name, source, reason);
        if (!ok) {
            std::lock_guard<std::mutex> lock(run->mutex);
            run->error = displayText(reason);
            log::logf(log::Level::Warn, "script %s ended: %s", name.c_str(), reason.c_str());
        }
        std::string auditError;
        const bool stopped = run->stop.load();
        if (!activity_.record(stopped ? "run-stop" : ok ? "run-end" : "run-error", name,
                              "run=" + run->id + "; " + (stopped ? "stop requested; " : "") +
                              (ok ? "completed" : displayText(reason)) + "; denied=" + std::to_string(denied), auditError)) {
            std::lock_guard<std::mutex> lock(run->mutex);
            run->error += (run->error.empty() ? "" : "; ") + auditError;
            log::logf(log::Level::Error, "%s", auditError.c_str());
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
            for (const auto& line : entry.run->lines) {
                const std::string rendered = jsonString(line.text);
                if (lines.size() + rendered.size() > kConsoleBytes) break;
                if (lines.size() != 1) lines += ',';
                lines += rendered;
            }
        }
    }
    lines += ']';
    return format("{\"name\":%s,\"revision\":%s,\"contentHash\":%s,\"version\":%s,\"description\":%s,\"enabled\":%s,\"running\":%s,"
                  "\"capabilitiesRequested\":%u,\"capabilitiesGranted\":%u,\"runtimeSeconds\":%u,\"unlimited\":%s,\"targets\":%s,\"error\":%s,\"console\":%s}",
                  jsonString(name).c_str(), jsonString(entry.revision).c_str(), jsonString(entry.contentHash).c_str(),
                  jsonString(entry.manifest.version).c_str(), jsonString(entry.manifest.description).c_str(),
                  grants.enabled ? "true" : "false", entry.run && entry.run->running.load() ? "true" : "false",
                  entry.manifest.capabilities, grants.capabilities, entry.manifest.runtimeSeconds,
                  (entry.manifest.capabilities & grants.capabilities & 8u) != 0 ? "true" : "false",
                  targets.c_str(), jsonString(error).c_str(), lines.c_str());
}
std::string Scheduler::console(const Entry& entry, uint64_t after, const std::string& runId) {
    if (!entry.run) return "{\"runId\":\"\",\"reset\":" + std::string(runId.empty() ? "false" : "true") +
        ",\"cursor\":0,\"oldest\":0,\"lost\":0,\"running\":false,\"error\":\"\",\"lines\":[]}";
    const auto& run = entry.run;
    std::lock_guard<std::mutex> lock(run->mutex);
    const uint64_t latest = run->next - 1;
    const uint64_t oldest = run->lines.empty() ? run->next : run->lines.front().seq;
    const bool reset = runId != run->id || after > latest;
    if (reset) after = 0;
    const uint64_t lost = after < oldest - 1 ? oldest - 1 - after : 0;
    uint64_t cursor = reset ? oldest - 1 : after;
    std::string lines = "[";
    for (const auto& line : run->lines) {
        if (line.seq <= after) continue;
        const std::string item = "{\"seq\":" + std::to_string(line.seq) + ",\"time\":" +
            std::to_string(line.time) + ",\"text\":" + jsonString(line.text) + "}";
        if (lines.size() + item.size() > kConsoleBytes) break;
        if (lines.size() != 1) lines += ',';
        lines += item; cursor = line.seq;
    }
    lines += ']';
    return "{\"runId\":" + jsonString(run->id) + ",\"reset\":" + (reset ? "true" : "false") +
        ",\"cursor\":" + std::to_string(cursor) + ",\"oldest\":" + std::to_string(oldest) +
        ",\"lost\":" + std::to_string(lost) + ",\"running\":" + (run->running.load() ? "true" : "false") +
        ",\"error\":" + jsonString(run->error) + ",\"lines\":" + lines + "}";
}
Reply Scheduler::command(const std::vector<std::string>& args) {
    std::lock_guard<std::mutex> manager(managerMutex_);
    if (!upload_.token.empty() && std::chrono::steady_clock::now() >= upload_.deadline) upload_ = {};
    auto reply = execute(args);
    if (reply.json.size() > (2u << 20))
        reply = failure("response exceeds 2 MiB; use show for one script");
    const std::string op = args.empty() ? "" : args[0];
    const bool permission = op == "approve" || op == "grant" || op == "revoke" || op == "reset" ||
                            op == "enable" || op == "disable" || op == "remove";
    const bool scriptSubject = permission || op == "show" || op == "run" || op == "stop" || op == "console";
    const std::string name = scriptSubject && args.size() > 1 && validScriptName(args[1]) ? args[1] : "";
    if (!reply.ok || permission || op == "stop") {
        std::string detail;
        if (!reply.ok) detail = reply.json;
        else {
            for (size_t i = 2; i < args.size(); ++i) { if (!detail.empty()) detail += ' '; detail += args[i]; }
            if (detail.empty()) detail = op == "stop" ? "stop requested" : "updated";
        }
        std::string error;
        if (!activity_.record(reply.ok ? op : "denied", name, (reply.ok ? "" : op + ": ") + detail, error))
            return failure("activity journal failure; command may already have applied: " + error);
    }
    return reply;
}
Reply Scheduler::execute(const std::vector<std::string>& args) {
    if (args.empty()) return failure("script needs list/install/show/grant/revoke/enable/disable/run/stop/reset");
    const std::string& op = args[0];
    std::string error;
    if (args.size() > 32) return failure("at most 32 command arguments");
    for (size_t i = 0; i < args.size(); ++i) {
        const size_t limit = op == "import-chunk" && i == 3 ? 32768 : 4096;
        if (args[i].size() > limit || args[i].find('\0') != std::string::npos) return failure("invalid command argument length or NUL byte");
    }
    if (op == "reviews" || op == "review-approve" || op == "review-reject") return reviewCommand(args);
    if (op == "overlay-open" || op == "overlay-poll" || op == "overlay-close") {
        std::lock_guard<std::mutex> lock(overlayMutex_);
        expireOverlay();
        if (op == "overlay-open") {
            if (args.size() != 1) return failure("overlay-open takes no arguments");
            overlayToken_ = uniqueId();
            overlayDeadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            overlayEvents_.clear();
            return success("{\"token\":" + jsonString(overlayToken_) + "}");
        }
        if (args.size() != 2) return failure(op + " needs one overlay token");
        if (overlayToken_.empty() || args[1] != overlayToken_)
            return failure("unknown or expired overlay token");
        if (op == "overlay-close") {
            overlayToken_.clear();
            overlayEvents_.clear();
            return success();
        }
        overlayDeadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        std::string events = "[";
        while (!overlayEvents_.empty()) {
            const auto& event = overlayEvents_.front();
            const auto entry = entries_.find(event.script);
            // Revision additionally pins queued output to installed code.
            if (entry == entries_.end() || entry->second.revision != event.revision) {
                overlayEvents_.pop_front(); continue;
            }
            const std::string item = "{\"script\":" + jsonString(event.script) + ",\"kind\":" + jsonString(event.kind) +
                ",\"title\":" + jsonString(event.title) + ",\"body\":" + jsonString(event.body) + "}";
            if (events.size() + item.size() > (128u << 10)) break;
            if (events.size() != 1) events += ',';
            events += item;
            overlayEvents_.pop_front();
        }
        return success("{\"events\":" + events + "],\"reviews\":" + reviewsJson().dump() + "}");
    }
    if (op == "info" && args.size() == 1) {
        size_t enabled = 0, running = 0;
        for (const auto& [name, entry] : entries_) {
            if (store_.grants(name).enabled) ++enabled;
            if (entry.run && entry.run->running.load()) ++running;
        }
        return success("{\"version\":" + jsonString(MEMK_VERSION) + ",\"build\":" + jsonString(MEMK_BUILD_ID) +
            ",\"pid\":" + std::to_string(getpid()) + ",\"context\":" + jsonString(processContext(getpid())) +
            ",\"scripts\":" + std::to_string(entries_.size()) + ",\"enabled\":" + std::to_string(enabled) +
            ",\"running\":" + std::to_string(running) +
            ",\"limits\":{\"heapMiB\":64,\"runtimeSeconds\":30,\"maxRunning\":4,\"maxScripts\":32}}");
    }
    if (op == "history" && args.size() <= 2) {
        uint64_t limit = 100;
        if (args.size() == 2 && (!decimal(args[1], limit) || limit < 1 || limit > 500)) return failure("history limit must be 1..500");
        std::string json;
        return activity_.history(static_cast<size_t>(limit), json, error) ? success(json) : failure(error);
    }
    if (op == "import-begin" && args.size() == 2) {
        uint64_t total = 0;
        if (!decimal(args[1], total) || total == 0 || total > kBundleLimit) return failure("bundle total must be 1..1114136 bytes");
        if (!upload_.token.empty()) return failure("an import is already active");
        upload_.token = uniqueId(); upload_.total = static_cast<size_t>(total); upload_.bytes.reserve(upload_.total);
        upload_.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
        return success("{\"token\":" + jsonString(upload_.token) + "}");
    }
    if (op.starts_with("import-")) {
        if (args.size() < 2 || upload_.token.empty() || args[1] != upload_.token) return failure("unknown or expired import token");
        if (op == "import-cancel" && args.size() == 2) { upload_ = {}; return success(); }
        if (op == "import-chunk" && args.size() == 4) {
            uint64_t offset = 0;
            const auto& hex = args[3];
            if (!decimal(args[2], offset) || offset != upload_.bytes.size() || hex.empty() || hex.size() % 2 != 0 ||
                hex.size() > 32768 || hex.size() / 2 > upload_.total - upload_.bytes.size()) return failure("invalid import offset or chunk size");
            const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
            for (char c : hex) if (digit(c) < 0) return failure("invalid import hex");
            for (size_t i = 0; i < hex.size(); i += 2) upload_.bytes += static_cast<char>((digit(hex[i]) << 4) | digit(hex[i + 1]));
            return success("{\"received\":" + std::to_string(upload_.bytes.size()) + "}");
        }
        if (op == "import-finish") {
            Upload pending = std::move(upload_); upload_ = {};
            if (args.size() != 2) return failure("import-finish needs only its token");
            if (pending.bytes.size() != pending.total) return failure("import is incomplete");
            std::string name;
            return installBundle(pending.bytes, name, error) ? success(describe(name, entries_.at(name))) : failure(error);
        }
        return failure("invalid import subcommand or arguments");
    }
    if (op == "list" && args.size() == 1) {
        std::string out = "[";
        for (const auto& [name, entry] : entries_) { if (out.size() != 1) out += ','; out += describe(name, entry, false); }
        return success(out + "]");
    }
    if (op == "install" && args.size() == 2) return install(args[1], error) ? success() : failure(error);
    if (args.size() >= 2 && args[1] == "mcp-agent") {
        auto grants = store_.grants("mcp-agent");
        if (op == "show" && args.size() == 2) {
            std::string packages = "[";
            for (const auto& [package, bits] : grants.packages) {
                if (packages.size() != 1) packages += ',';
                packages += "{\"package\":" + jsonString(package) + ",\"requested\":" + std::to_string(bits) +
                    ",\"granted\":" + std::to_string(bits) + "}";
            }
            return success("{\"name\":\"mcp-agent\",\"enabled\":" + std::string(grants.enabled ? "true" : "false") +
                ",\"targets\":" + packages + "]}");
        }
        if (op == "reset" && args.size() == 2)
            return removeGrants("mcp-agent", error) ? success() : failure(error);
        if (op == "disable" && args.size() == 2)
            return removeGrants("mcp-agent", error) ? success() : failure(error);
        if (op == "revoke" && args.size() == 4) {
            const unsigned bit = args[3] == "read" ? 1u : args[3] == "write" ? 2u : 0u;
            if (bit == 0 || !validPackageName(args[2])) return failure("invalid package or memory permission");
            const auto found = grants.packages.find(args[2]);
            if (found != grants.packages.end()) {
                found->second &= ~bit;
                if (found->second == 0) grants.packages.erase(found);
            }
            return setGrants("mcp-agent", grants, error) ? success() : failure(error);
        }
        return failure("mcp-agent grants require a fresh memory review; supported administration: show/revoke/disable/reset");
    }
    if (args.size() < 2 || !validScriptName(args[1]) || entries_.count(args[1]) == 0) return failure("unknown installed script");
    const std::string& name = args[1];
    Entry& entry = entries_.at(name);
    if (op == "show" && args.size() == 2) return success(describe(name, entry));
    if (op == "console" && args.size() == 4) {
        uint64_t after = 0;
        if (!decimal(args[2], after)) return failure("console cursor must be an unsigned decimal sequence");
        return success(console(entry, after, args[3]));
    }
    if (op == "approve" && args.size() >= 4 && args.size() <= 20) {
        if (pendingScript(name)) return failure("pending MCP submission requires review-approve");
        if (args[2] != entry.revision) return failure("stale script revision; reload before approving");
        uint64_t capabilities = 0;
        if (!decimal(args[3], capabilities) || (capabilities & ~static_cast<uint64_t>(entry.manifest.capabilities)) != 0)
            return failure("approval capabilities must be a subset of manifest requests");
        auto replacement = store_.grants(name);
        replacement.capabilities = static_cast<unsigned>(capabilities);
        replacement.packages.clear();
        for (size_t i = 4; i < args.size(); ++i) {
            const size_t equals = args[i].find('=');
            if (equals == std::string::npos) return failure("approval target must be package=bits");
            const std::string package = args[i].substr(0, equals);
            uint64_t bits = 0;
            const auto requested = entry.manifest.requested.find(package);
            const unsigned requestedBits = requested == entry.manifest.requested.end() ? 0u : requested->second;
            if (!validPackageName(package) || !decimal(std::string_view(args[i]).substr(equals + 1), bits) || bits > 3 ||
                std::find(entry.manifest.targets.begin(), entry.manifest.targets.end(), package) == entry.manifest.targets.end() ||
                (bits & ~static_cast<uint64_t>(requestedBits)) != 0 ||
                !replacement.packages.emplace(package, static_cast<unsigned>(bits)).second)
                return failure("invalid, duplicate or unrequested approval target");
        }
        for (auto it = replacement.packages.begin(); it != replacement.packages.end();) {
            if (it->second == 0) it = replacement.packages.erase(it); else ++it;
        }
        return setGrants(name, replacement, error) ? success(describe(name, entry)) : failure(error);
    }
    if (op == "run" && args.size() == 2) return start(name, error) ? success() : failure(error);
    if (op == "stop" && args.size() == 2) { stop(entry); return success(describe(name, entry)); }
    if (op == "remove" && args.size() == 2) {
        if (!removeGrants(name, error)) return failure(error);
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
        if (!removeGrants(name, error)) return failure(error);
        stop(entry); return success();
    }
    auto grants = store_.grants(name);
    if ((op == "enable" || op == "disable") && args.size() == 2) {
        if (op == "enable" && pendingScript(name)) return failure("script has an unreviewed submission");
        grants.enabled = op == "enable";
        if (!setGrants(name, grants, error)) return failure(error);
        if (!grants.enabled) stop(entry);
        return success();
    }
    if ((op == "grant" || op == "revoke") && args.size() == 4) {
        const bool allow = op == "grant";
        if (allow && pendingScript(name)) return failure("pending MCP submission requires review-approve");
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
        return setGrants(name, grants, error) ? success() : failure(error);
    }
    return failure("invalid script subcommand or arguments");
}
}  // namespace memk::script
