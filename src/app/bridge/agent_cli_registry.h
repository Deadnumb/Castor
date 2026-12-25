#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
#include <thread>

struct AgentCliOverride {
    QString customCommand;
    QString extraArgs;
    QString envText;
};

/**
 * Local Agent CLI registry and zero-npm official installer guide.
 *
 * Distinct from model providers: manages local agent executables (Codex,
 * Claude Code, OpenCode, Cursor CLI, Antigravity), resolving binaries in order
 * (custom command override -> PATH -> cross-platform user directories), probing
 * versions asynchronously, persisting per-agent overrides, and providing
 * zero-npm official installation scripts per OS.
 */
class AgentCliRegistry : public QObject {
    Q_OBJECT

public:
    explicit AgentCliRegistry(const QString &dataDir = QString(), QObject *parent = nullptr);
    ~AgentCliRegistry() override;

    QVariantList entries() const { return m_entries; }
    bool scanning() const { return m_scanning; }
    QString platformTag() const;

    AgentCliOverride overrideFor(const QString &agentId) const;
    void setOverride(const QString &agentId,
                     const QString &customCommand,
                     const QString &extraArgs,
                     const QString &envText);
    void resetOverride(const QString &agentId);
    void syncModelCounts(const QVariantList &discoveryCatalog);
    void refreshAsync();

    static QStringList splitArgs(const QString &rawArgs);
    static QString officialInstallCommand(const QString &agentId, bool isWindows);

signals:
    void entriesChanged();
    void scanningChanged();
    void overrideChanged(const QString &agentId);

private:
    QString configPath() const;
    void loadOverrides();
    void saveOverrides() const;
    QVariantList buildSnapshot(bool probeVersions) const;

    QString m_dataDir;
    QHash<QString, AgentCliOverride> m_overrides;
    QHash<QString, int> m_modelCounts;
    QVariantList m_entries;
    bool m_scanning = false;

    std::atomic<bool> m_shuttingDown{false};
    std::atomic<bool> m_scanInFlight{false};
    std::atomic<bool> m_scanPending{false};
    std::thread m_scanThread;
};
