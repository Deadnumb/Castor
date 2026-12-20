#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <atomic>
#include <thread>

/**
 * Result snapshot produced by local agent and model discovery.
 *
 * Only non-sensitive metadata (provider labels, model IDs, reasoning efforts,
 * context windows, and normalized approval policy hints) is stored or cached.
 */
struct AgentDiscoverySnapshot {
    QVariantList providers;
    QString detectedApprovalPolicy;
};

/**
 * Asynchronous local agent CLI and model catalog discovery service.
 *
 * Loads cached results synchronously from `<dataDir>/agent-discovery-cache.json`
 * for instant startup, then refreshes from local filesystem paths and config
 * files on a background thread without spawning external CLI processes.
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

    // Pure filesystem scan helper (safe to call from background threads).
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
    std::thread m_refreshThread;
};
