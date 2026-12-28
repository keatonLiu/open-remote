#pragma once

#include <string>

namespace openremote {

// Initializes the rolling file logger (safe to call multiple times).
void InitLogger(const std::string& profile = "default");

// Returns the active log file path (e.g. ~/Library/Logs/OpenRemote/openremote.log on macOS,
// %LOCALAPPDATA%\OpenRemote\openremote.log on Windows).
std::string GetLogFilePath();

// Appends a timestamped formatted line to the log file (and stderr when attached).
void Logf(const char* tag, const char* fmt, ...);

} // namespace openremote
