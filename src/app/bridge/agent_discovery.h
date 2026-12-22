#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <atomic>
#include <thread>

/**
 * Result snapshot produced by live agent and model discovery.
 *
 * Only non-sensitive metadata (provider labels, model IDs, reasoning efforts,
 * context windows, and normalized approval policy hints) is stored or cached.
 * Model lists come exclusively from live protocol probes or user-maintained
 * local configuration: an agent that yields neither reports an honest empty
 * list.
 */
struct AgentDiscoverySnapshot {
    QVariantList providers;
    QString detectedApprovalPolicy;
};

/**
 * Asynchronous agent CLI and model catalog discovery service.
 *
 * Loads the last real probed snapshot synchronously from
 * `<dataDir>/agent-catalog-cache.json` for instant startup, then re-probes
 * every installed agent through its own protocol on parallel background
 * threads: Codex via the native `codex app-server` JSON-RPC `model/list`
 * method, Claude Code via the stream-json `control_request` model listing
 * (zero API turns, custom gateways honored), and OpenCode / Cursor /
 * Antigravity via their native `models` subcommands, merged with any real
 * models configured in user config files.
 */
class AgentDiscovery : public QObject {
    Q_OBJECT

public:
    explicit AgentDiscovery(const QString &dataDir = QString(), QObject *parent = nullptr);
    ~AgentDiscovery() override;

    QVariantList catalog() const { return m_catalog; }
    bool loading() const { return m_loading; }
    QString detectedApprovalPolicy() const { return m_detectedApprovalPolicy; }

    void loadCache();
    void refreshAsync();

    // Full live probe pass over every installed agent (parallel internally;
    // safe to call from any thread). All probes are bounded by timeouts, so a
    // hung CLI never blocks the caller beyond its deadline.
    static AgentDiscoverySnapshot scanLocalHost(const QString &homeDir = QString());

signals:
    void catalogChanged();
    void loadingChanged();
    void approvalPolicyDetected(const QString &policy);

private:
    QString cacheFilePath() const;
    static AgentDiscoverySnapshot readCacheFile(const QString &path);
    static void writeCacheFile(const QString &path, const AgentDiscoverySnapshot &snapshot);

    QString m_dataDir;
    QVariantList m_catalog;
    QString m_detectedApprovalPolicy;
    bool m_loading = false;

    std::atomic<bool> m_shuttingDown{false};
    std::atomic<bool> m_refreshInFlight{false};
    std::atomic<bool> m_refreshPending{false};
    std::thread m_refreshThread;
};
