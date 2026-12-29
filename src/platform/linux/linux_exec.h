#pragma once

#include <optional>
#include <string>

namespace pc::linux_os {

bool haveProgram(const std::string& prog);
std::string envOr(const char* key, const std::string& fallback = "");
std::string shellQuote(const std::string& raw);
std::string toLower(std::string s);

// Run shell command and capture stdout. Returns std::nullopt on non-zero exit or timeout.
std::optional<std::string> runCapture(const std::string& cmd, int timeout_ms = 5000);

// Run shell command quietly, returning true if exit code == 0.
bool runQuiet(const std::string& cmd, int timeout_ms = 5000);

// Run shell command piping stdin_data to its stdin. Returns true if exit code == 0.
bool runWithStdin(const std::string& cmd, const std::string& stdin_data, int timeout_ms = 5000);

// Launch a detached background GUI process (double-fork + setsid) so it never blocks.
bool launchDetached(const std::string& command);

} // namespace pc::linux_os
