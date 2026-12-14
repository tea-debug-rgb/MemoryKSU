// Root command-line commands on top of the memory core: inspection, the write test, and
// the on-device self-test of milestone M1.
#pragma once

#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "mem/memory.h"

namespace memk {

int cmdListProcesses(const std::string& package);
int cmdMaps(pid_t pid);
int cmdRead(pid_t pid, uint64_t addr, size_t len, Access access);
int cmdWrite(pid_t pid, uint64_t addr, std::string_view hex, Access access);
int cmdSelfTest(bool json);
int cmdScript(const std::vector<std::string>& args);

// A command-line number: decimal, or hexadecimal with a 0x prefix. The whole text must be
// consumed.
bool parseNumber(std::string_view text, unsigned long long& value);

}  // namespace memk
