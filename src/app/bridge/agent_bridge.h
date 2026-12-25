#pragma once

#include <QAbstractListModel>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
#include <memory>
#include <thread>

class AgentCliRegistry;
class AgentDiscovery;
class DesktopSessionAdapter;
class ProjectStore;
class SessionStore;

/**
 * Thin QML-facing facade over `ProjectStore`, `SessionStore`, and `DesktopSessionAdapter`.
 *
 * Exposes workspace, file-browser, session, and streaming state to Qt Quick
 * while keeping desktop-only UI dependencies (such as `QClipboard` and theme
 * polarity) strictly at the UI boundary.
 */
class AgentBridge : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString workspaceName READ workspaceName WRITE setWorkspaceName NOTIFY workspaceChanged)
    Q_PROPERTY(QString workspacePath READ workspacePath WRITE setWorkspacePath NOTIFY workspaceChanged)
    Q_PROPERTY(QString activeProjectId READ activeProjectId NOTIFY workspaceChanged)
    Q_PROPERTY(QString activeWorkspaceId READ activeWorkspaceId NOTIFY activeWorkspaceChanged)
    Q_PROPERTY(QVariantList activeProjectWorkspaces READ activeProjectWorkspaces NOTIFY workspacesChanged)
    Q_PROPERTY(QString activeModel READ activeModel WRITE setActiveModel NOTIFY modelChanged)
    Q_PROPERTY(QString activeModelDisplayName READ activeModelDisplayName NOTIFY modelChanged)
    Q_PROPERTY(QString activeEffort READ activeEffort WRITE setActiveEffort NOTIFY modelChanged)
    Q_PROPERTY(QStringList activeModelEfforts READ activeModelEfforts NOTIFY modelChanged)
    Q_PROPERTY(QString activeProvider READ activeProvider NOTIFY sessionChanged)
    Q_PROPERTY(QVariantList agentCatalog READ agentCatalog NOTIFY agentCatalogChanged)
    Q_PROPERTY(bool agentCatalogLoading READ agentCatalogLoading NOTIFY agentCatalogLoadingChanged)
    Q_PROPERTY(QVariantList agentCliList READ agentCliList NOTIFY agentCliListChanged)
    Q_PROPERTY(bool agentCliScanning READ agentCliScanning NOTIFY agentCliScanningChanged)
    Q_PROPERTY(QString agentPlatformTag READ agentPlatformTag CONSTANT)
    Q_PROPERTY(QString streamingSessionId READ streamingSessionId NOTIFY streamingChanged)
    Q_PROPERTY(QString approvalPolicy READ approvalPolicy WRITE setApprovalPolicy NOTIFY approvalPolicyChanged)
    Q_PROPERTY(int contextUsedTokens READ contextUsedTokens NOTIFY contextUsageChanged)
    Q_PROPERTY(int contextLimitTokens READ contextLimitTokens NOTIFY contextUsageChanged)
    Q_PROPERTY(double contextUsageRatio READ contextUsageRatio NOTIFY contextUsageChanged)
    Q_PROPERTY(QString activeSessionId READ activeSessionId NOTIFY sessionChanged)
    Q_PROPERTY(QString activeSessionTitle READ activeSessionTitle NOTIFY sessionChanged)
    Q_PROPERTY(bool sessionLive READ sessionLive NOTIFY sessionChanged)
    Q_PROPERTY(bool darkMode READ darkMode WRITE setDarkMode NOTIFY darkModeChanged)
    Q_PROPERTY(bool streaming READ streaming NOTIFY streamingChanged)
    Q_PROPERTY(QVariantList projects READ projects NOTIFY projectsChanged)
    Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)
    Q_PROPERTY(QAbstractListModel* messageModel READ messageModel NOTIFY sessionChanged)
    Q_PROPERTY(QVariantList projectFiles READ projectFiles NOTIFY projectFilesChanged)
    Q_PROPERTY(QString fileBrowserRelPath READ fileBrowserRelPath NOTIFY projectFilesChanged)
    Q_PROPERTY(int gitDirtyCount READ gitDirtyCount NOTIFY gitChanged)
    Q_PROPERTY(QString gitBranch READ gitBranch NOTIFY gitChanged)
    Q_PROPERTY(QVariantList gitChangedFiles READ gitChangedFiles NOTIFY gitChanged)
    Q_PROPERTY(QVariantList gitCommits READ gitCommits NOTIFY gitChanged)
    Q_PROPERTY(bool runtimeConnected READ runtimeConnected NOTIFY runtimeStateChanged)
    Q_PROPERTY(int runtimePid READ runtimePid NOTIFY runtimeStateChanged)

public:
    explicit AgentBridge(const QString &dataDir = QString(), QObject *parent = nullptr);
    ~AgentBridge() override;

    QString workspaceName() const;
    void setWorkspaceName(const QString &name);

    QString workspacePath() const;
    void setWorkspacePath(const QString &path);

    QString activeProjectId() const;
    QString activeWorkspaceId() const;
    QVariantList activeProjectWorkspaces() const;

    QString activeModel() const;
    void setActiveModel(const QString &model);

    QString activeModelDisplayName() const;
    QString activeEffort() const;
    void setActiveEffort(const QString &effort);
    QStringList activeModelEfforts() const;

    QVariantList agentCatalog() const;
    bool agentCatalogLoading() const;
    QVariantList agentCliList() const;
    bool agentCliScanning() const;
    QString agentPlatformTag() const;
    QString streamingSessionId() const;

    QString approvalPolicy() const { return m_approvalPolicy; }
    void setApprovalPolicy(const QString &policy);

    int contextUsedTokens() const { return m_contextUsedTokens; }
    int contextLimitTokens() const { return m_contextLimitTokens; }
    double contextUsageRatio() const { return m_contextUsageRatio; }

    QString activeProvider() const;
    QString activeSessionId() const;
    QString activeSessionTitle() const;
    bool sessionLive() const;

    bool darkMode() const { return m_darkMode; }
    void setDarkMode(bool dark);
    Q_INVOKABLE void refreshMarkdownStyle();

    bool streaming() const;
    QVariantList projects() const;
    QVariantList messages() const;
    QAbstractListModel *messageModel() const;
    Q_INVOKABLE QObject *sessionMessageModel(const QString &sessionId);
    Q_INVOKABLE bool isSessionStreaming(const QString &sessionId) const;
    Q_INVOKABLE QString sessionMessageTextAt(const QString &sessionId, int row) const;
    Q_INVOKABLE QString sessionProvider(const QString &sessionId) const;
    Q_INVOKABLE QString messageTextAt(int row) const;
    QVariantList projectFiles() const;
    QString fileBrowserRelPath() const;
    int gitDirtyCount() const;
    QString gitBranch() const;
    QVariantList gitChangedFiles() const;
    QVariantList gitCommits() const;
    bool runtimeConnected() const { return m_runtimeConnected; }
    int runtimePid() const { return m_runtimePid; }

    // Workspace and session management
    Q_INVOKABLE QString openProjectFolder(const QString &folderPath);
    Q_INVOKABLE void removeProject(const QString &projectId);
    Q_INVOKABLE void setProjectAppearance(const QString &projectId, const QString &iconName, int colorIndex);
    Q_INVOKABLE void selectProject(const QString &projectId);
    Q_INVOKABLE void selectSession(const QString &sessionId);
    Q_INVOKABLE QVariantList projectWorkspaces(const QString &projectId = QString()) const;
    Q_INVOKABLE bool setActiveWorkspace(const QString &workspaceId);
    Q_INVOKABLE QString createWorkspace(const QString &projectId,
                                        const QString &name,
                                        const QString &worktreePath = QString(),
                                        const QString &branch = QString());
    Q_INVOKABLE bool removeWorkspace(const QString &workspaceId, bool deleteSessions = false);
    Q_INVOKABLE bool renameWorkspace(const QString &workspaceId, const QString &newName);
    Q_INVOKABLE bool updateWorkspaceSettings(const QString &workspaceId, const QString &newName, const QString &iconName);
    Q_INVOKABLE bool renameSession(const QString &sessionId, const QString &newTitle);
    Q_INVOKABLE bool moveSessionToWorkspace(const QString &sessionId, const QString &targetWorkspaceId);
    Q_INVOKABLE bool deleteSession(const QString &sessionId);
    Q_INVOKABLE QVariantList projectWorktrees(const QString &projectId) const;
    Q_INVOKABLE QString resolveProjectWorkDir(const QString &projectId, const QString &worktreeName = QString()) const;
    Q_INVOKABLE QString startNewTask(const QString &projectId = QString(),
                                     const QString &provider = QString(),
                                     const QString &worktreeName = QString());
    // Opens a chat draft without creating a session row; the first prompt
    // materializes the session and emits draftSessionMaterialized.
    Q_INVOKABLE void prepareDraftChat(const QString &projectId = QString(),
                                      const QString &provider = QString());
    Q_INVOKABLE void setSessionStatus(const QString &sessionId, const QString &status);
    Q_INVOKABLE void setSessionVendor(const QString &sessionId, const QString &vendor);
    Q_INVOKABLE void refreshAgentCatalog();
    Q_INVOKABLE void refreshAgentCliList();
    Q_INVOKABLE void setAgentCliOverride(const QString &agentId,
                                         const QString &customCommand,
                                         const QString &extraArgs,
                                         const QString &envText);
    Q_INVOKABLE void resetAgentCliOverride(const QString &agentId);
    Q_INVOKABLE void selectModelConfig(const QString &providerId,
                                       const QString &modelId,
                                       const QString &modelLabel = QString(),
                                       const QString &effort = QString());

    // Lightweight native Git inspection and commit
    Q_INVOKABLE void refreshGitStatus();
    Q_INVOKABLE QString commitAllChanges(const QString &message);

    // File browsing, document rendering, and desktop clipboard adapter
    Q_INVOKABLE void browseProjectSubdir(const QString &relPath);
    Q_INVOKABLE void browseProjectUp();
    Q_INVOKABLE void refreshProjectFiles();
    Q_INVOKABLE QVariantMap readFileDocument(const QString &absFilePath) const;
    Q_INVOKABLE QVariantList renderMarkdownBlocks(const QString &markdown) const;
    Q_INVOKABLE void copyToClipboard(const QString &text) const;

    // Agent turn control and headless runtime daemon bridge
    Q_INVOKABLE void sendUserMessage(const QString &prompt);
    Q_INVOKABLE void sendUserMessageToSession(const QString &sessionId, const QString &prompt);
    Q_INVOKABLE void stopStreaming();
    Q_INVOKABLE void stopStreamingForSession(const QString &sessionId);
    void injectSyntheticStreamTurnForTesting(const QString &prompt, const QString &ndjsonLines);
    Q_INVOKABLE bool ensureRuntimeDaemon();
    Q_INVOKABLE bool stopBackgroundRuntime();
    Q_INVOKABLE void stopBackgroundRuntimeAsync();

signals:
    void workspaceChanged();
    void activeWorkspaceChanged();
    void workspacesChanged();
    void modelChanged();
    void agentCatalogChanged();
    void agentCatalogLoadingChanged();
    void agentCliListChanged();
    void agentCliScanningChanged();
    void approvalPolicyChanged();
    void contextUsageChanged();
    void sessionChanged();
    void projectsChanged();
    void projectFilesChanged();
    void gitChanged();
    void darkModeChanged();
    void streamingChanged();
    void messagesChanged();
    void draftSessionMaterialized(const QString &sessionId, const QString &title);
    void runtimeStateChanged();
    void runtimeStopFinished(bool stopped);

private:
    QString agentPrefsPath() const;
    void loadAgentPrefs();
    void saveAgentPrefs() const;
    void applyDefaultDiscoveredModelIfUnset();
    void applyAllAgentCliOverrides();
    void recalculateContextUsage();
    QString projectPathForId(const QString &projectId) const;

    QString m_dataDir;
    std::unique_ptr<ProjectStore> m_projectStore;
    std::unique_ptr<SessionStore> m_sessionStore;
    std::unique_ptr<AgentDiscovery> m_discovery;
    std::unique_ptr<AgentCliRegistry> m_cliRegistry;
    std::unique_ptr<DesktopSessionAdapter> m_runtime;

    QString m_approvalPolicy = QStringLiteral("on-request");
    bool m_hasPersistedApprovalPolicy = false;
    int m_contextUsedTokens = 0;
    int m_contextLimitTokens = 200000;
    double m_contextUsageRatio = 0.0;

    QString m_lastStreamingSessionId;
    bool m_wasStreaming = false;
    bool m_darkMode = false;
    bool m_runtimeConnected = false;
    int m_runtimePid = 0;
    QTimer m_contextRecalcTimer;

    std::atomic<bool> m_shuttingDown{false};
    std::atomic<bool> m_runtimeSpawnInFlight{false};
    std::atomic<bool> m_runtimeStopInFlight{false};
    std::thread m_runtimeSpawnThread;
    std::thread m_runtimeStopThread;
};
