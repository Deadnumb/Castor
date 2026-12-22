#include "platform/fs/platform_paths.h"
#include "platform/win_utf8.h"

namespace castor::platform {

std::filesystem::path utf8ToPath(std::string_view utf8)
{
    return std::filesystem::path(utf8ToWide(utf8));
}

std::string pathToUtf8(const std::filesystem::path &path)
{
    return wideToUtf8(path.wstring());
}

std::string getEnvUtf8(const char *name)
{
    if (!name || *name == '\0') {
        return {};
    }
    return getEnvUtf8(utf8ToWide(name).c_str());
}

std::filesystem::path defaultRuntimeDataDir()
{
    const std::string localAppData = getEnvUtf8("LOCALAPPDATA");
    if (!localAppData.empty()) {
        return utf8ToPath(localAppData) / "Castor";
    }
    const std::string userProfile = getEnvUtf8("USERPROFILE");
    if (!userProfile.empty()) {
        return utf8ToPath(userProfile) / "AppData" / "Local" / "Castor";
    }
    return std::filesystem::temp_directory_path() / "Castor";
}

bool isPathCaseSensitive() noexcept
{
    return false;
}

bool shouldProbeHostTerminalConfig() noexcept
{
    return true;
}

std::vector<std::filesystem::path> hostTerminalConfigCandidates()
{
    const std::string localAppData = getEnvUtf8("LOCALAPPDATA");
    if (localAppData.empty()) {
        return {};
    }
    const std::filesystem::path base = utf8ToPath(localAppData);
    return {
        base / "Packages/Microsoft.WindowsTerminal_8wekyb3d8bbwe/LocalState/settings.json",
        base / "Packages/Microsoft.WindowsTerminalPreview_8wekyb3d8bbwe/LocalState/settings.json",
        base / "Microsoft/Windows Terminal/settings.json",
    };
}

std::vector<std::string> hostShellExecutableCandidates()
{
    std::vector<std::string> out;
    if (const std::string pf = getEnvUtf8("ProgramFiles"); !pf.empty()) {
        out.push_back(pathToUtf8(utf8ToPath(pf) / "PowerShell/7/pwsh.exe"));
    }
    if (const std::string pf86 = getEnvUtf8("ProgramFiles(x86)"); !pf86.empty()) {
        out.push_back(pathToUtf8(utf8ToPath(pf86) / "PowerShell/7/pwsh.exe"));
    }
    if (const std::string localAppData = getEnvUtf8("LOCALAPPDATA"); !localAppData.empty()) {
        out.push_back(pathToUtf8(utf8ToPath(localAppData) / "Microsoft/WindowsApps/pwsh.exe"));
    }
    return out;
}

} // namespace castor::platform
