#include "platform/fs/platform_paths.h"

#include <cstdlib>

namespace castor::platform {

std::filesystem::path utf8ToPath(std::string_view utf8)
{
    return std::filesystem::path(std::string(utf8));
}

std::string pathToUtf8(const std::filesystem::path &path)
{
    return path.string();
}

std::string getEnvUtf8(const char *name)
{
    if (!name || *name == '\0') {
        return {};
    }
    const char *val = std::getenv(name);
    return val ? std::string(val) : std::string();
}

std::filesystem::path defaultRuntimeDataDir()
{
    const std::string xdg = getEnvUtf8("XDG_DATA_HOME");
    if (!xdg.empty()) {
        return utf8ToPath(xdg) / "castor";
    }
    const std::string home = getEnvUtf8("HOME");
    if (!home.empty()) {
        return utf8ToPath(home) / ".local" / "share" / "castor";
    }
    return std::filesystem::temp_directory_path() / "castor";
}

bool isPathCaseSensitive() noexcept
{
    return true;
}

bool shouldProbeHostTerminalConfig() noexcept
{
    return false;
}

std::vector<std::filesystem::path> hostTerminalConfigCandidates()
{
    return {};
}

std::vector<std::string> hostShellExecutableCandidates()
{
    return {};
}

} // namespace castor::platform
