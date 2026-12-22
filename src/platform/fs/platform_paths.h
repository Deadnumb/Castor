#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace castor::platform {

// Converts a UTF-8 byte sequence into a native filesystem path.
std::filesystem::path utf8ToPath(std::string_view utf8);

// Converts a native filesystem path into a UTF-8 string.
std::string pathToUtf8(const std::filesystem::path &path);

// Reads an environment variable as UTF-8; returns empty if unset or unreadable.
std::string getEnvUtf8(const char *name);

// Returns the platform-standard persistent data directory for castor-runtime.
std::filesystem::path defaultRuntimeDataDir();

// Returns true when the host filesystem compares paths case-sensitively.
bool isPathCaseSensitive() noexcept;

// Returns true when the host platform provides a Windows Terminal config to probe.
bool shouldProbeHostTerminalConfig() noexcept;

// Returns candidate configuration file paths for host terminal defaults.
std::vector<std::filesystem::path> hostTerminalConfigCandidates();

// Returns candidate fallback install paths for preferred host shells (e.g. pwsh).
std::vector<std::string> hostShellExecutableCandidates();

} // namespace castor::platform
