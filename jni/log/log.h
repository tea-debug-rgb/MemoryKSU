// Line-oriented file logger of the MemoryKSU daemon.
#pragma once

#include <string>
#include <string_view>

namespace memk::log {

enum class Level : int { Debug, Info, Warn, Error };

// When the log grows past this size it is rotated to <path>.1 (one previous generation).
inline constexpr long kRotateBytes = 1 << 20;

// Opens `path` for appending and creates it (0600) when missing. Returns false with `error`
// set when the file cannot be opened. As long as no file is open, every line goes to stderr.
bool open(const std::string& path, std::string& error);

// Additionally copies every line to stderr (foreground `run` mode).
void setMirrorStderr(bool enabled);

// Appends "<ISO-8601 UTC> <D|I|W|E> <message>\n". Thread-safe.
void write(Level level, std::string_view message);

// printf-style `write`; the format string is checked at compile time.
void logf(Level level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));

}  // namespace memk::log
