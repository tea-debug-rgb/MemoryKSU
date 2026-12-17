// Region table parsed from /proc/<pid>/maps.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace memk {

// One line of /proc/<pid>/maps, i.e. one mapping of the process.
struct Region {
    uint64_t start = 0;  // inclusive
    uint64_t end = 0;    // exclusive
    bool readable = false;
    bool writable = false;
    bool executable = false;
    bool shared = false;  // 's' instead of 'p'
    uint64_t fileOffset = 0;
    unsigned deviceMajor = 0;
    unsigned deviceMinor = 0;
    uint64_t inode = 0;
    std::string path;  // may be empty; may contain spaces
};

// Parses the content of a maps file. Returns false with `error` set on the first malformed
// line or when the lines are not sorted and disjoint, as the kernel emits them.
bool parseRegions(std::string_view maps, std::vector<Region>& regions, std::string& error);

// The mapping that contains `addr`, or nullptr when the address is not mapped.
const Region* findRegion(const std::vector<Region>& regions, uint64_t addr);

// Optional booleans require the exact flag value; path is a substring, module is
// an exact path or basename. All supplied filters are combined with AND.
struct RegionFilter {
    std::optional<bool> readable, writable, executable, shared, anonymous;
    std::string path, module, prot, backed;
    std::optional<uint64_t> minSize, maxSize;
};
bool matchesRegion(const Region& region, const RegionFilter& filter);

enum class RegionAccess : uint8_t { Read, Write };

// Checks that [addr, addr + len) lies inside mappings that grant `access`. Returns an empty
// string when it does, otherwise a description of the first violation.
std::string checkRange(const std::vector<Region>& regions, uint64_t addr, size_t len, RegionAccess access);

// "<start>-<end> <rwxp> <path>" as the maps file shows it.
std::string describeRegion(const Region& region);

// Lower-case hex with a 0x prefix.
std::string hex(uint64_t value);

}  // namespace memk
