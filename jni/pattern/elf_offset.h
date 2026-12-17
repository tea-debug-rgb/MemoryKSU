#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include "mem/regions.h"
namespace memk::pattern {
// No process access here: Session supplies its permissioned reader. Keeping the
// map/ELF relation resolver separate permits deterministic synthetic ELF tests.
using ElfReader = std::function<bool(uint64_t, void*, size_t, std::string&)>;
bool resolveElfOffset(const std::vector<Region>& maps, uint64_t address,
                      std::string_view module, uint64_t pageSize, const ElfReader& read,
                      std::string& out, std::string& error,
                      const std::function<bool(std::string&)>& checkpoint = {});
}
