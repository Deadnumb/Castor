#include "core/storage/runtime_store.h"
#include "platform/fs/platform_paths.h"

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
    return castor::platform::defaultRuntimeDataDir();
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

castor::json::JsonValue RuntimeStore::loadJson(const std::filesystem::path &relativePath,
                                               const castor::json::JsonValue &fallback) const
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
    auto parsed = castor::json::parseJson(text);
    if (!parsed.ok) {
        return fallback;
    }
    return std::move(parsed.value);
}

void RuntimeStore::saveJson(const std::filesystem::path &relativePath, const castor::json::JsonValue &value)
{
    const std::filesystem::path fullPath = relativePath.is_absolute() ? relativePath : (m_dataDir / relativePath);
    m_writer.enqueue(fullPath, value.dump(true));
}

castor::json::JsonValue RuntimeStore::loadSessions() const
{
    return loadJson("runtime-sessions.json", castor::json::JsonValue::array());
}

void RuntimeStore::saveSessions(const castor::json::JsonValue &sessions)
{
    saveJson("runtime-sessions.json", sessions);
}

castor::json::JsonValue RuntimeStore::loadSessionEvents(std::string_view sessionId) const
{
    const std::string key = sanitizeKey(sessionId, "session");
    return loadJson(std::filesystem::path("events") / (key + ".json"), castor::json::JsonValue::array());
}

void RuntimeStore::saveSessionEvents(std::string_view sessionId, const castor::json::JsonValue &events)
{
    const std::string key = sanitizeKey(sessionId, "session");
    saveJson(std::filesystem::path("events") / (key + ".json"), events);
}

std::filesystem::path RuntimeStore::manifestPath(std::string_view instanceName) const
{
    const std::string key = sanitizeKey(instanceName, "default");
    return m_dataDir / ("runtime-" + key + ".json");
}

void RuntimeStore::saveManifest(std::string_view instanceName, const castor::json::JsonValue &manifest)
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
