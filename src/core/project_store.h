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
    bool live = false;
};

/**
 * Local project registry, workspace file browser, and document loader.
 *
 * Persists registered workspaces to `<dataDir>/projects.json` (schema v1),
 * inspects `.git/HEAD` and `.git/worktrees/` directly without spawning child
 * processes, and exposes file-tree browsing and Markdown/source document
 * loading using QtCore exclusively.
 */
class ProjectStore : public QObject {
    Q_OBJECT

public:
    explicit ProjectStore(const QString &dataDir = QString(), QObject *parent = nullptr);

    QString baseDataDir() const;
    QString projectsStorePath() const;

    QString activeProjectId() const { return m_activeProjectId; }
    QString activeProjectName() const { return m_activeProjectName; }
    QString activeProjectPath() const { return m_activeProjectPath; }
    QString activeSessionId() const { return m_activeSessionId; }
    QVariantList projects() const { return m_projects; }
    QVariantList projectFiles() const { return m_projectFiles; }
    QString fileBrowserRelPath() const { return m_fileBrowserRelPath; }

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

    // Per-project session metadata helpers
    ProjectSessionInfo findSession(const QString &sessionId) const;
    ProjectSessionInfo createSession(const QString &projectId = QString());
    QString updateSessionMetadata(const QString &sessionId,
                                  bool live,
                                  const QString &titleIfDefault = QString());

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
    void projectFilesChanged();

private:
    bool selectProjectInternal(const QString &projectId, bool persist);
    void refreshGitMetadata(QVariantMap &proj) const;

    QString m_dataDir;
    QString m_activeProjectId;
    QString m_activeProjectName;
    QString m_activeProjectPath;
    QString m_activeSessionId;
    QVariantList m_projects;
    QVariantList m_projectFiles;
    QString m_fileBrowserRelPath;
    int m_nextSessionNum = 1;
};
