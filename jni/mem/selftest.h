// On-device test of the memory core (milestone M1).
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace memk {

struct SelfTestCheck {
    std::string name;
    bool passed = false;
    std::string detail;
};

struct SelfTestReport {
    std::vector<SelfTestCheck> checks;
    size_t passed = 0;        // successful checks
    size_t pageSize = 0;      // page size of the device
    size_t regionCount = 0;   // mappings of the helper process
    std::string testerContext;  // SELinux context of the process running the test
    std::string targetContext;  // SELinux context of the helper process
};

// Forks a helper process that holds known data, then reads and writes it through both kernel
// interfaces of the memory core while watching that the helper keeps running untraced.
// Refusals (read-only page, unmapped address, dead process) and the write-ahead log are
// checked as well.
SelfTestReport runSelfTest();

}  // namespace memk
