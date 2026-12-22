#pragma once

#include "core/json/json_value.h"
#include "core/storage/async_writer.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace castor::core {

// JSON persistence layer for runtime sessions, events, and manifests.
// All writes flow through AsyncFileWriter so disk fsync never stalls event loops.
class RuntimeStore {
public:
    RuntimeStore(std::filesystem::path dataDir, AsyncFileWriter &writer);

    static std::filesystem::path defaultDataDir();
    static std::string sanitizeKey(std::string_view raw, std::string_view fallback = "default");

    const std::filesystem::path &dataDir() const noexcept { return m_dataDir; }

    castor::json::JsonValue loadJson(const std::filesystem::path &relativePath,
                                     const castor::json::JsonValue &fallback = castor::json::JsonValue::object()) const;
    void saveJson(const std::filesystem::path &relativePath, const castor::json::JsonValue &value);

    castor::json::JsonValue loadSessions() const;
    void saveSessions(const castor::json::JsonValue &sessions);

    castor::json::JsonValue loadSessionEvents(std::string_view sessionId) const;
    void saveSessionEvents(std::string_view sessionId, const castor::json::JsonValue &events);

    std::filesystem::path manifestPath(std::string_view instanceName) const;
    void saveManifest(std::string_view instanceName, const castor::json::JsonValue &manifest);
    void removeManifest(std::string_view instanceName);

    void flush();

private:
    std::filesystem::path m_dataDir;
    AsyncFileWriter &m_writer;
};

} // namespace castor::core
