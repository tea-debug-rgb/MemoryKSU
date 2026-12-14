#pragma once
#include <string>
#include <string_view>
#include <unistd.h>

namespace memk {
class Fd {
public:
    explicit Fd(int value = -1) : value_(value) {}
    ~Fd() { if (value_ >= 0) ::close(value_); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    int get() const { return value_; }
private:
    int value_;
};
// No symlinks/special files/hardlinks; root-owned files only. No path is writable here.
bool readRegular(const std::string& path, size_t limit, std::string& text, std::string& error);
// Atomic 0600 replacement; fsync file and parent directory before reporting success.
bool writeAtomic(const std::string& directory, const std::string& name, std::string_view text, std::string& error);
bool privateDirectory(const std::string& path, std::string& error);
}  // namespace memk
