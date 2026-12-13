// Append-only files and small-file reads on top of plain file descriptors.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace memk {

// Append-only file with size-based rotation: once it holds `rotateBytes` bytes it is renamed
// to <path>.1 (replacing the previous generation) before the next record is appended.
class AppendFile {
public:
    AppendFile() = default;
    ~AppendFile();
    AppendFile(const AppendFile&) = delete;
    AppendFile& operator=(const AppendFile&) = delete;

    // Opens or creates the file (0600). Returns false with `error` set.
    bool open(const std::string& path, long rotateBytes, std::string& error);
    bool isOpen() const { return fd_ >= 0; }
    const std::string& path() const { return path_; }
    long rotateBytes() const { return rotateBytes_; }

    // Appends one record with a single write(2), so that concurrent appenders never
    // interleave lines. With `sync` the record is forced to disk first; a failed flush
    // fails the call.
    bool append(std::string_view record, bool sync, std::string& error);

private:
    int fd_ = -1;
    long size_ = 0;
    long rotateBytes_ = 0;
    std::string path_;
};

// Whole content of a file of at most `limit` bytes. Returns false with `error` set (and
// `errno` of the failed call in `err` when given).
bool readFile(const std::string& path, size_t limit, std::string& content, std::string& error, int* err = nullptr);

}  // namespace memk
