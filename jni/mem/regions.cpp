#include "regions.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <system_error>

#include "../util/format.h"

namespace memk {
namespace {

// Requires at least one space and advances past all of them.
bool skipSpaces(const char*& cursor, const char* end) {
    if (cursor == end || *cursor != ' ') return false;
    while (cursor < end && *cursor == ' ') ++cursor;
    return true;
}

// Parses an unsigned number; the character after it must be `terminator`.
bool number(const char*& cursor, const char* end, int base, char terminator, uint64_t& value) {
    const auto result = std::from_chars(cursor, end, value, base);
    if (result.ec != std::errc{}) return false;
    cursor = result.ptr;
    return cursor < end && *cursor == terminator;
}

// One maps line, as fs/proc/task_mmu.c prints it:
// "<start>-<end> <perms> <file offset> <major>:<minor> <inode>[ <path>]"
bool parseLine(std::string_view line, Region& region) {
    const char* cursor = line.data();
    const char* const end = cursor + line.size();

    uint64_t start = 0;
    uint64_t endAddress = 0;
    uint64_t major = 0;
    uint64_t minor = 0;
    if (!number(cursor, end, 16, '-', start)) return false;
    ++cursor;
    if (!number(cursor, end, 16, ' ', endAddress) || endAddress < start) return false;
    ++cursor;
    if (end - cursor < 4) return false;

    const char perms[4] = {cursor[0], cursor[1], cursor[2], cursor[3]};
    cursor += 4;
    const bool wellFormed = (perms[0] == 'r' || perms[0] == '-') && (perms[1] == 'w' || perms[1] == '-') &&
                            (perms[2] == 'x' || perms[2] == '-') && (perms[3] == 's' || perms[3] == 'p');
    if (!wellFormed) return false;
    region.readable = perms[0] == 'r';
    region.writable = perms[1] == 'w';
    region.executable = perms[2] == 'x';
    region.shared = perms[3] == 's';

    // The inode is the last fixed field; the path, when there is one, follows after spaces
    // and may itself contain spaces.
    if (!skipSpaces(cursor, end)) return false;
    if (!number(cursor, end, 16, ' ', region.fileOffset)) return false;
    if (!skipSpaces(cursor, end)) return false;
    if (!number(cursor, end, 16, ':', major)) return false;
    ++cursor;
    if (!number(cursor, end, 16, ' ', minor)) return false;
    if (!skipSpaces(cursor, end)) return false;
    const auto inode = std::from_chars(cursor, end, region.inode, 10);
    if (inode.ec != std::errc{}) return false;
    cursor = inode.ptr;

    region.start = start;
    region.end = endAddress;
    region.deviceMajor = static_cast<unsigned>(major);
    region.deviceMinor = static_cast<unsigned>(minor);
    region.path.clear();
    if (cursor < end) {
        if (!skipSpaces(cursor, end)) return false;
        region.path.assign(cursor, static_cast<size_t>(end - cursor));
    }
    return true;
}

}  // namespace

bool parseRegions(std::string_view maps, std::vector<Region>& regions, std::string& error) {
    regions.clear();
    size_t position = 0;
    while (position < maps.size()) {
        const size_t lineEnd = maps.find('\n', position);
        const size_t length = (lineEnd == std::string_view::npos ? maps.size() : lineEnd) - position;
        const std::string_view line = maps.substr(position, length);
        position = lineEnd == std::string_view::npos ? maps.size() : lineEnd + 1;
        if (line.empty()) continue;

        Region region;
        if (!parseLine(line, region)) {
            error = format("malformed maps line: %.*s", static_cast<int>(line.size()), line.data());
            return false;
        }
        if (!regions.empty() && region.start < regions.back().end) {
            error = "the maps file is not sorted into disjoint mappings";
            return false;
        }
        regions.push_back(std::move(region));
    }
    return true;
}

bool matchesRegion(const Region& region, const RegionFilter& filter) {
    if ((filter.readable && region.readable != *filter.readable) ||
        (filter.writable && region.writable != *filter.writable) ||
        (filter.executable && region.executable != *filter.executable) ||
        (filter.shared && region.shared != *filter.shared) ||
        (filter.anonymous && (region.path.empty() || region.path.front() == '[') != *filter.anonymous))
        return false;
    const uint64_t size = region.end - region.start;
    if ((filter.minSize && size < *filter.minSize) || (filter.maxSize && size > *filter.maxSize)) return false;
    for (char flag : filter.prot) {
        if ((flag == 'r' && !region.readable) || (flag == 'w' && !region.writable) ||
            (flag == 'x' && !region.executable) || (flag == 's' && !region.shared) ||
            (flag == 'p' && region.shared)) return false;
    }
    const bool file = region.inode != 0;
    if ((filter.backed == "file" && !file) || (filter.backed == "anon" && file)) return false;
    if (!filter.path.empty() && region.path.find(filter.path) == std::string::npos) return false;
    const auto slash = region.path.find_last_of('/');
    const std::string_view basename = std::string_view(region.path).substr(slash == std::string::npos ? 0 : slash + 1);
    return filter.module.empty() || region.path == filter.module || basename == filter.module;
}

const Region* findRegion(const std::vector<Region>& regions, uint64_t addr) {
    const auto next = std::upper_bound(regions.begin(), regions.end(), addr,
                                       [](uint64_t value, const Region& region) { return value < region.start; });
    if (next == regions.begin()) return nullptr;
    const Region& candidate = *std::prev(next);
    return addr < candidate.end ? &candidate : nullptr;
}

std::string checkRange(const std::vector<Region>& regions, uint64_t addr, size_t len, RegionAccess access) {
    if (len == 0) return {};
    const uint64_t rangeEnd = addr + len;
    if (rangeEnd < addr) return format("the range %s + 0x%zx wraps around", hex(addr).c_str(), len);

    const bool reading = access == RegionAccess::Read;
    for (uint64_t cursor = addr; cursor < rangeEnd;) {
        const Region* region = findRegion(regions, cursor);
        if (region == nullptr) return format("address %s is not mapped", hex(cursor).c_str());
        if (!(reading ? region->readable : region->writable)) {
            return format("%s lies in a mapping without %s permission: %s", hex(cursor).c_str(),
                          reading ? "read" : "write", describeRegion(*region).c_str());
        }
        if (region->end >= rangeEnd) return {};
        cursor = region->end;
    }
    return {};
}

std::string describeRegion(const Region& region) {
    char perms[5];
    perms[0] = region.readable ? 'r' : '-';
    perms[1] = region.writable ? 'w' : '-';
    perms[2] = region.executable ? 'x' : '-';
    perms[3] = region.shared ? 's' : 'p';
    perms[4] = '\0';
    return format("%s-%s %s %s", hex(region.start).c_str(), hex(region.end).c_str(), perms, region.path.c_str());
}

std::string hex(uint64_t value) {
    char buffer[19];
    const int size = std::snprintf(buffer, sizeof(buffer), "0x%llx", static_cast<unsigned long long>(value));
    return std::string(buffer, static_cast<size_t>(size));
}

}  // namespace memk
