#include "memory_api.h"
#include <algorithm>
#include <array>
#include <limits>
#include "elf_offset.h"
#include <unistd.h>
#include "mem/procmem.h"

namespace memk::pattern {
namespace {
int digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
bool fail(std::string& error, const char* text) { error = text; return false; }
}
bool parse(std::string_view text, Signature& out, std::string& error) {
    out.bytes.clear(); out.fixed.clear();
    if (text.starts_with("0x") || text.starts_with("0X")) {
        text.remove_prefix(2);
        if (text.empty() || text.size() > 16) return fail(error, "hex literal needs 1..16 hex digits");
        // A numeric literal describes the little-endian value, with its explicit byte width.
        for (size_t end = text.size(); end;) {
            int a = end >= 2 ? digit(text[end - 2]) : 0, b = digit(text[end - 1]);
            if (a < 0 || b < 0) return fail(error, "nonhex literal");
            out.bytes.push_back(static_cast<uint8_t>((a << 4) | b)); out.fixed.push_back(1);
            end = end >= 2 ? end - 2 : 0;
        }
        return true;
    }
    while (!text.empty()) {
        while (!text.empty() && space(text.front())) text.remove_prefix(1);
        if (text.empty()) break;
        size_t end = 0;
        while (end < text.size() && !space(text[end])) ++end;
        auto token = text.substr(0, end); text.remove_prefix(end);
        if (out.bytes.size() == 4096) return fail(error, "signature exceeds 4096 bytes");
        if (token == "?" || token == "??") { out.bytes.push_back(0); out.fixed.push_back(0); }
        else {
            if (token.size() != 2 || digit(token[0]) < 0 || digit(token[1]) < 0)
                return fail(error, "signature tokens must be hexadecimal bytes, ? or ??");
            out.bytes.push_back(static_cast<uint8_t>((digit(token[0]) << 4) | digit(token[1]))); out.fixed.push_back(1);
        }
    }
    return !out.bytes.empty() || fail(error, "empty signature");
}
bool validateOptions(const Options& opts, std::string& error) {
    if (!opts.maxBytes || opts.maxBytes > (256u << 20) || !opts.maxResults || opts.maxResults > 65536 ||
        (opts.start && opts.end && *opts.start >= *opts.end) ||
        (opts.filter.minSize && opts.filter.maxSize && *opts.filter.minSize > *opts.filter.maxSize) ||
        opts.filter.prot.find_first_not_of("rwxsp") != std::string::npos ||
        (!opts.filter.backed.empty() && opts.filter.backed != "file" && opts.filter.backed != "anon") ||
        opts.filter.module.find('\0') != std::string::npos || opts.filter.path.find('\0') != std::string::npos)
        return fail(error, "invalid scan bounds or filters");
    return true;
}
bool validateMask(size_t len, std::string_view mask, std::string& error) {
    if (!len || len > 4096 || (!mask.empty() && mask != "auto" && mask.size() != len))
        return fail(error, "invalid signature length or mask");
    if (!mask.empty() && mask != "auto" && mask.find_first_not_of("x?") != std::string_view::npos)
        return fail(error, "mask uses x or ? only");
    return true;
}

Session::Session(perms::Engine& engine, pid_t pid, std::optional<uint64_t> start,
                 std::function<bool(std::string&)> checkpoint)
    : engine_(engine), pid_(pid), start_(start), checkpoint_(std::move(checkpoint)) {}
bool Session::check(perms::Capability capability, std::string& error) {
    if (checkpoint_ && !checkpoint_(error)) return false;
    ProcessInfo current;
    if (!identifyProcess(pid_, current, error)) return false;
    if (current.uid == 0 || current.package.empty()) return fail(error, "permission denied: target has no non-root verified package");
    if ((start_ && current.startTime != *start_) || (identified_ &&
        (identity_.startTime != current.startTime || identity_.uid != current.uid ||
         identity_.package != current.package || identity_.name != current.name)))
        return fail(error, "target identity changed");
    if (engine_.check(capability, current.package, error) != perms::Decision::Allowed) {
        error = "permission denied: " + error; return false;
    }
    if (!identified_) { identity_ = std::move(current); identified_ = true; }
    return true;
}
bool Session::regions(std::vector<Region>& out, std::string& error) {
    if (!check(perms::Capability::Read, error)) return false;
    std::string maps;
    return readMaps(pid_, maps, error) && parseRegions(maps, out, error) && check(perms::Capability::Read, error);
}
bool Session::read(uint64_t addr, void* out, size_t len, Access via, std::string& error) {
    if (!len || len > (1u << 20)) return fail(error, "read length must be 1..1048576");
    const uint64_t max = via == Access::ProcMem ? static_cast<uint64_t>(std::numeric_limits<off_t>::max()) : std::numeric_limits<uintptr_t>::max();
    if (addr > max || len > max - addr) return fail(error, "read address overflow");
    return check(perms::Capability::Read, error) && readMemory(pid_, addr, out, len, via, error) && check(perms::Capability::Read, error);
}
bool Session::write(uint64_t addr, std::string_view data, std::string& error) {
    if (data.empty() || data.size() > (1u << 20)) return fail(error, "write length must be 1..1048576");
    const uint64_t max = static_cast<uint64_t>(std::numeric_limits<off_t>::max());
    if (addr > max || data.size() > max - addr) return fail(error, "write address overflow");
    if (!check(perms::Capability::Write, error)) return false;
    ProcMem memory; int err = 0;
    return ProcMem::open(pid_, memory, error, err) && check(perms::Capability::Write, error) &&
        writeMemoryPinned(memory, identity_, addr, data.data(), data.size(), engine_.script(), engine_, error) &&
        check(perms::Capability::Write, error);
}
bool Session::find(std::string_view text, const Options& opts, std::vector<uint64_t>& hits, bool& truncated, std::string& error) {
    hits.clear(); truncated = false;
    if (!validateOptions(opts, error)) return false;
    Signature sig; if (!parse(text, sig, error)) return false;
    std::vector<Region> maps; if (!regions(maps, error)) return false;
    // Shift-And: wildcard matching in bounded O(bytes * ceil(pattern/64)); no
    // quadratic backtracking, and state survives read chunks but not map boundaries.
    const size_t words = (sig.bytes.size() + 63) / 64;
    std::vector<uint64_t> masks(256 * words, 0), state(words, 0);
    for (size_t i = 0; i < sig.bytes.size(); ++i)
        for (unsigned c = 0; c < 256; ++c)
            if (!sig.fixed[i] || sig.bytes[i] == c) masks[c * words + i / 64] |= uint64_t{1} << (i % 64);
    std::array<unsigned char, 65536> buffer{};
    size_t scanned = 0;
    for (const auto& region : maps) {
        if (!region.readable || !matchesRegion(region, opts.filter)) continue;
        uint64_t begin = std::max(region.start, opts.start.value_or(region.start));
        uint64_t end = std::min(region.end, opts.end.value_or(region.end));
        if (begin >= end) continue;
        std::fill(state.begin(), state.end(), 0);
        for (uint64_t cursor = begin; cursor < end;) {
            if (scanned == opts.maxBytes) { truncated = true; return check(perms::Capability::Read, error); }
            const size_t count = static_cast<size_t>(std::min<uint64_t>({buffer.size(), end - cursor, opts.maxBytes - scanned}));
            if (!read(cursor, buffer.data(), count, opts.access, error)) return false;
            for (size_t i = 0; i < count; ++i) {
                if ((i & 4095) == 0 && checkpoint_ && !checkpoint_(error)) return false;
                uint64_t carry = 1;
                for (size_t w = 0; w < words; ++w) {
                    const uint64_t next = state[w] >> 63;
                    state[w] = ((state[w] << 1) | carry) & masks[buffer[i] * words + w]; carry = next;
                }
                if (state.back() & (uint64_t{1} << ((sig.bytes.size() - 1) % 64))) {
                    if (hits.size() == opts.maxResults) { truncated = true; return check(perms::Capability::Read, error); }
                    hits.push_back(cursor + i + 1 - sig.bytes.size());
                }
            }
            cursor += count; scanned += count;
        }
    }
    return check(perms::Capability::Read, error);
}
bool Session::offset(uint64_t addr, std::string_view module, std::string& out, std::string& error) {
    if (module.empty() || module.find('\0') != std::string_view::npos)
        return fail(error, "module must be a nonempty path or basename");
    std::vector<Region> maps; if (!regions(maps, error)) return false;
    return resolveElfOffset(maps, addr, module, static_cast<uint64_t>(sysconf(_SC_PAGESIZE)),
        [this](uint64_t address, void* data, size_t length, std::string& reason) {
            return read(address, data, length, Access::Vm, reason);
        }, out, error, [this](std::string& reason) { return check(perms::Capability::Read, reason); });
}
bool Session::signature(uint64_t addr, size_t len, std::string_view mask, std::string& out, std::string& error) {
    if (!validateMask(len, mask, error)) return false;
    std::vector<uint8_t> data(len), wildcard(len, 0);
    if (!read(addr, data.data(), len, Access::Vm, error)) return false;
    if (mask == "auto") {
        std::vector<Region> maps; if (!regions(maps, error)) return false;
        // arm64 only: aligned mapped 64-bit pointers and PC-relative instruction
        // immediates, move-wide and add/sub-immediate. Whole instructions are
        // masked. Opcode masks checked against AOSP arch/arm64/include/asm/insn.h:
        // https://android.googlesource.com/kernel/common/+/refs/heads/android-mainline/arch/arm64/include/asm/insn.h
        for (size_t i = 0; i + 8 <= len; ++i) if ((addr + i) % 8 == 0) {
            uint64_t value = 0; for (unsigned j = 0; j < 8; ++j) value |= uint64_t(data[i + j]) << (j * 8);
            if (findRegion(maps, value)) std::fill_n(wildcard.begin() + i, 8, 1);
        }
        const Region* owner = findRegion(maps, addr);
        if (owner) for (size_t i = 0; i + 4 <= len; ++i) if ((addr + i) % 4 == 0) {
            const Region* instruction = findRegion(maps, addr + i);
            if (!instruction || !instruction->executable) continue;
            uint32_t v = 0; for (unsigned j = 0; j < 4; ++j) v |= uint32_t(data[i + j]) << (j * 8);
            if ((v & 0x7c000000u) == 0x14000000u || (v & 0x1f000000u) == 0x10000000u ||
                (v & 0x3b000000u) == 0x18000000u || (v & 0xff000010u) == 0x54000000u ||
                (v & 0x7e000000u) == 0x34000000u || (v & 0x7e000000u) == 0x36000000u ||
                (v & 0x1f800000u) == 0x12800000u || (v & 0x1f000000u) == 0x11000000u)
                std::fill_n(wildcard.begin() + i, 4, 1);
        }
    } else if (!mask.empty()) for (size_t i = 0; i < len; ++i) {
        if (mask[i] != 'x' && mask[i] != '?') return fail(error, "mask uses x or ? only");
        wildcard[i] = mask[i] == '?';
    }
    constexpr char digits[] = "0123456789ABCDEF";
    out.clear(); out.reserve(len * 3 - 1);
    for (size_t i = 0; i < len; ++i) {
        if (i) out += ' ';
        out += wildcard[i] ? '?' : digits[data[i] >> 4]; out += wildcard[i] ? '?' : digits[data[i] & 15];
    }
    return check(perms::Capability::Read, error);
}
} // namespace memk::pattern
