#pragma once

#include "core/storage/async_writer.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>
#include <string_view>

namespace castor::core {

// Zero-Qt JSON persistence layer for runtime projects, sessions, events, and manifests.
// All writes flow through AsyncFileWriter so disk fsync never stalls event loops.
class RuntimeStore {
public:
    RuntimeStore(std::filesystem::path dataDir, AsyncFileWriter &writer);

    static std::filesystem::path defaultDataDir();
    static std::string sanitizeKey(std::string_view raw, std::string_view fallback = "default");

    const std::filesystem::path &dataDir() const noexcept { return m_dataDir; }

    nlohmann::json loadJson(const std::filesystem::path &relativePath,
                            const nlohmann::json &fallback = nlohmann::json::object()) const;
    void saveJson(const std::filesystem::path &relativePath, const nlohmann::json &value);

    nlohmann::json loadProjects() const;
    void saveProjects(const nlohmann::json &projects);

    nlohmann::json loadSessions() const;
    void saveSessions(const nlohmann::json &sessions);

    nlohmann::json loadSessionEvents(std::string_view sessionId) const;
    void saveSessionEvents(std::string_view sessionId, const nlohmann::json &events);

    std::filesystem::path manifestPath(std::string_view instanceName) const;
    void saveManifest(std::string_view instanceName, const nlohmann::json &manifest);
    void removeManifest(std::string_view instanceName);

    void flush();

private:
    std::filesystem::path m_dataDir;
    AsyncFileWriter &m_writer;
};

} // namespace castor::core
