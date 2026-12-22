#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

/**
 * Metadata resolved for a session entry belonging to a registered project.
 */
struct ProjectSessionInfo {
    bool found = false;
    QString projectId;
    QString projectName;
    QString projectPath;
    QString sessionId;
    QString title;
    QString vendor = QStringLiteral("openai");
    QString status = QStringLiteral("idle");
    QString worktree;
    QString worktreePath;
    bool live = false;
};

/**
 * Local project registry, workspace file browser, document loader, and
 * lightweight native Git repository inspector.
 *
 * Persists registered workspaces to `<dataDir>/projects.json` (schema v2, migrating v1)
 * via AsyncFileWriter, inspects Git status/worktrees/commits in-process via
 * libgit2, and exposes file-tree browsing and Markdown/source document loading.
 */
class ProjectStore : public QObject {
    Q_OBJECT

public:
    explicit ProjectStore(const QString &dataDir = QString(), QObject *parent = nullptr);
    ~ProjectStore() override;

    QString baseDataDir() const;
    QString projectsStorePath() const;

    QString activeProjectId() const { return m_activeProjectId; }
    QString activeProjectName() const { return m_activeProjectName; }
    QString activeProjectPath() const { return m_activeProjectPath; }
    QString activeWorkspaceId() const { return m_activeWorkspaceId; }
    QString activeSessionId() const { return m_activeSessionId; }
    QVariantList projects() const { return m_projects; }
    QVariantList activeProjectWorkspaces() const;
    QVariantList projectFiles() const { return m_projectFiles; }
    QString fileBrowserRelPath() const { return m_fileBrowserRelPath; }

    int gitDirtyCount() const { return m_gitDirtyCount; }
    QString gitBranch() const { return m_gitBranch; }
    QVariantList gitChangedFiles() const { return m_gitChangedFiles; }
    QVariantList gitCommits() const { return m_gitCommits; }

    void load();
    void save() const;

    void setActiveProjectName(const QString &name);
    void setActiveProjectPath(const QString &path);
    void setActiveSessionId(const QString &sessionId, bool persist = true);

    /**
     * Registers (or focuses if already registered) a local directory, refreshes
     * its Git branch/worktree metadata, and persists the updated registry.
     */
    QString openProjectFolder(const QString &folderPath);
    void removeProject(const QString &projectId);
    void setProjectAppearance(const QString &projectId, const QString &iconName, int colorIndex);
    bool selectProject(const QString &projectId);

    // Per-project workspace registry helpers
    static QString defaultWorkspaceId(const QString &projectId);
    QVariantList projectWorkspaces(const QString &projectId) const;
    QVariantMap findWorkspace(const QString &workspaceId) const;
    bool setActiveWorkspace(const QString &workspaceId, bool persist = true);
    QString createWorkspace(const QString &projectId,
                            const QString &name,
                            const QString &worktreePath = QString(),
                            const QString &branch = QString());
    bool removeWorkspace(const QString &workspaceId, bool deleteSessions = false);
    bool renameWorkspace(const QString &workspaceId, const QString &newName);
    bool updateWorkspaceSettings(const QString &workspaceId, const QString &newName, const QString &iconName);

    // Per-project session metadata helpers
    QVariantList projectWorktrees(const QString &projectId) const;
    ProjectSessionInfo findSession(const QString &sessionId) const;
    ProjectSessionInfo createSession(const QString &projectId = QString(),
                                     const QString &vendorOrProvider = QString(),
                                     const QString &worktreeName = QString(),
                                     const QString &worktreePath = QString());
    QString updateSessionMetadata(const QString &sessionId,
                                  bool live,
                                  const QString &titleIfDefault = QString());
    void setSessionStatus(const QString &sessionId, const QString &status);
    void setSessionVendor(const QString &sessionId, const QString &vendorOrProvider);
    bool renameSession(const QString &sessionId, const QString &newTitle);
    bool moveSessionToWorkspace(const QString &sessionId, const QString &targetWorkspaceId);
    bool deleteSession(const QString &sessionId);

    // Lightweight native Git inspection and commit for the active project
    void refreshGitStatus();
    QString commitAllChanges(const QString &message);

    // Workspace file browsing and document loading
    void browseSubdir(const QString &relPath);
    void browseUp();
    void refreshFiles();

    /**
     * Reads a local Markdown or source file into structured render blocks.
     * Markdown documents pass the file's parent directory as `baseDir` so
     * relative image paths resolve cleanly.
     */
    QVariantMap readFileDocument(const QString &absFilePath, bool dark) const;

signals:
    void projectsChanged();
    void workspaceChanged();
    void activeWorkspaceChanged();
    void workspacesChanged();
    void projectFilesChanged();
    void gitChanged();

private:
    bool selectProjectInternal(const QString &projectId, bool persist);
    void ensureDefaultWorkspace(QVariantMap &proj) const;
    void refreshGitMetadata(QVariantMap &proj) const;
    void scheduleGitRefresh();
    void clearGitState();
    QString preferredWorkspaceId(const QVariantMap &proj) const;
    void adoptSessionWorkspaceOwnership(QVariantMap &proj) const;
    bool applyWorkspaceMutation(const QString &workspaceId, const QString &newName,
                                const QString &iconName, bool withIcon);
    bool locateSession(const QString &sessionId, int *projIndex, QVariantList *sessions,
                       int *sessIndex, QString *projectId = nullptr) const;
    void writeBackProjectSessions(int projIndex, const QVariantList &sessions);

    QString m_dataDir;
    QString m_activeProjectId;
    QString m_activeProjectName;
    QString m_activeProjectPath;
    QString m_activeWorkspaceId;
    QString m_activeSessionId;
    QVariantList m_projects;
    QVariantList m_projectFiles;
    QString m_fileBrowserRelPath;
    int m_gitDirtyCount = 0;
    QString m_gitBranch;
    QVariantList m_gitChangedFiles;
    QVariantList m_gitCommits;
    bool m_gitRefreshScheduled = false;
    int m_nextSessionNum = 1;
};
