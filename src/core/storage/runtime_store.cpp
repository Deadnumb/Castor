#include "core/storage/runtime_store.h"
#include "platform/win_utf8.h"

#include <fstream>
#include <sstream>
#include <system_error>

namespace castor::core {

RuntimeStore::RuntimeStore(std::filesystem::path dataDir, AsyncFileWriter &writer)
    : m_dataDir(std::move(dataDir))
    , m_writer(writer)
{
}

std::filesystem::path RuntimeStore::defaultDataDir()
{
#ifdef _WIN32
    const std::string localAppData = castor::platform::getEnvUtf8("LOCALAPPDATA");
    if (!localAppData.empty()) {
        return castor::platform::utf8ToPath(localAppData) / "Castor";
    }
    const std::string userProfile = castor::platform::getEnvUtf8("USERPROFILE");
    if (!userProfile.empty()) {
        return castor::platform::utf8ToPath(userProfile) / "AppData" / "Local" / "Castor";
    }
    return std::filesystem::temp_directory_path() / "Castor";
#else
    const std::string xdg = castor::platform::getEnvUtf8("XDG_DATA_HOME");
    if (!xdg.empty()) {
        return castor::platform::utf8ToPath(xdg) / "castor";
    }
    const std::string home = castor::platform::getEnvUtf8("HOME");
    if (!home.empty()) {
        return castor::platform::utf8ToPath(home) / ".local" / "share" / "castor";
    }
    return std::filesystem::temp_directory_path() / "castor";
#endif
}

std::string RuntimeStore::sanitizeKey(std::string_view raw, std::string_view fallback)
{
    std::string out;
    out.reserve(raw.size());
    for (char ch : raw) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_') {
            out.push_back(ch);
        }
    }
    if (out.empty()) {
        out.assign(fallback.data(), fallback.size());
    }
    return out;
}

nlohmann::json RuntimeStore::loadJson(const std::filesystem::path &relativePath,
                                      const nlohmann::json &fallback) const
{
    const std::filesystem::path fullPath = relativePath.is_absolute() ? relativePath : (m_dataDir / relativePath);
    std::error_code ec;
    if (!std::filesystem::exists(fullPath, ec) || ec) {
        return fallback;
    }
    std::ifstream in(fullPath, std::ios::binary);
    if (!in.is_open()) {
        return fallback;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    if (text.empty()) {
        return fallback;
    }
    const nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
    if (parsed.is_discarded()) {
        return fallback;
    }
    return parsed;
}

void RuntimeStore::saveJson(const std::filesystem::path &relativePath, const nlohmann::json &value)
{
    const std::filesystem::path fullPath = relativePath.is_absolute() ? relativePath : (m_dataDir / relativePath);
    m_writer.enqueue(fullPath, value.dump(2));
}

nlohmann::json RuntimeStore::loadProjects() const
{
    return loadJson("projects.json", nlohmann::json::array());
}

void RuntimeStore::saveProjects(const nlohmann::json &projects)
{
    saveJson("projects.json", projects);
}

nlohmann::json RuntimeStore::loadSessions() const
{
    return loadJson("runtime-sessions.json", nlohmann::json::array());
}

void RuntimeStore::saveSessions(const nlohmann::json &sessions)
{
    saveJson("runtime-sessions.json", sessions);
}

nlohmann::json RuntimeStore::loadSessionEvents(std::string_view sessionId) const
{
    const std::string key = sanitizeKey(sessionId, "session");
    return loadJson(std::filesystem::path("events") / (key + ".json"), nlohmann::json::array());
}

void RuntimeStore::saveSessionEvents(std::string_view sessionId, const nlohmann::json &events)
{
    const std::string key = sanitizeKey(sessionId, "session");
    saveJson(std::filesystem::path("events") / (key + ".json"), events);
}

std::filesystem::path RuntimeStore::manifestPath(std::string_view instanceName) const
{
    const std::string key = sanitizeKey(instanceName, "default");
    return m_dataDir / ("runtime-" + key + ".json");
}

void RuntimeStore::saveManifest(std::string_view instanceName, const nlohmann::json &manifest)
{
    saveJson(manifestPath(instanceName), manifest);
}

void RuntimeStore::removeManifest(std::string_view instanceName)
{
    std::error_code ec;
    std::filesystem::remove(manifestPath(instanceName), ec);
}

void RuntimeStore::flush()
{
    m_writer.flush();
}

} // namespace castor::core
