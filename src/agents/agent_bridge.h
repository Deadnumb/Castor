#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <memory>

class AgentRuntime;
class ProjectStore;
class SessionStore;

/**
 * Thin QML-facing facade over `ProjectStore`, `SessionStore`, and `AgentRuntime`.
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
    Q_PROPERTY(QString activeDocTitle READ activeDocTitle NOTIFY docChanged)
    Q_PROPERTY(QString activeDocHtml READ activeDocHtml NOTIFY docChanged)
    Q_PROPERTY(QString activeModel READ activeModel WRITE setActiveModel NOTIFY modelChanged)
    Q_PROPERTY(QString activeProvider READ activeProvider NOTIFY sessionChanged)
    Q_PROPERTY(QString activeSessionId READ activeSessionId NOTIFY sessionChanged)
    Q_PROPERTY(QString activeSessionTitle READ activeSessionTitle NOTIFY sessionChanged)
    Q_PROPERTY(bool sessionLive READ sessionLive NOTIFY sessionChanged)
    Q_PROPERTY(bool darkMode READ darkMode WRITE setDarkMode NOTIFY darkModeChanged)
    Q_PROPERTY(bool streaming READ streaming NOTIFY streamingChanged)
    Q_PROPERTY(QVariantList projects READ projects NOTIFY projectsChanged)
    Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)
    Q_PROPERTY(QVariantList projectFiles READ projectFiles NOTIFY projectFilesChanged)
    Q_PROPERTY(QString fileBrowserRelPath READ fileBrowserRelPath NOTIFY projectFilesChanged)
    Q_PROPERTY(int gitDirtyCount READ gitDirtyCount NOTIFY gitChanged)
    Q_PROPERTY(QString gitBranch READ gitBranch NOTIFY gitChanged)
    Q_PROPERTY(QVariantList gitChangedFiles READ gitChangedFiles NOTIFY gitChanged)
    Q_PROPERTY(QVariantList gitCommits READ gitCommits NOTIFY gitChanged)

public:
    explicit AgentBridge(const QString &dataDir = QString(), QObject *parent = nullptr);
    ~AgentBridge() override;

    QString workspaceName() const;
    void setWorkspaceName(const QString &name);

    QString workspacePath() const;
    void setWorkspacePath(const QString &path);

    QString activeProjectId() const;
    QString activeDocTitle() const { return m_activeDocTitle; }
    QString activeDocHtml() const { return m_activeDocHtml; }

    QString activeModel() const;
    void setActiveModel(const QString &model);

    QString activeProvider() const;
    QString activeSessionId() const;
    QString activeSessionTitle() const;
    bool sessionLive() const;

    bool darkMode() const { return m_darkMode; }
    void setDarkMode(bool dark);

    bool streaming() const;
    QVariantList projects() const;
    QVariantList messages() const;
    QVariantList projectFiles() const;
    QString fileBrowserRelPath() const;
    int gitDirtyCount() const;
    QString gitBranch() const;
    QVariantList gitChangedFiles() const;
    QVariantList gitCommits() const;

    // Workspace and session management
    Q_INVOKABLE QString openProjectFolder(const QString &folderPath);
    Q_INVOKABLE void removeProject(const QString &projectId);
    Q_INVOKABLE void setProjectAppearance(const QString &projectId, const QString &iconName, int colorIndex);
    Q_INVOKABLE void selectProject(const QString &projectId);
    Q_INVOKABLE void selectSession(const QString &sessionId);
    Q_INVOKABLE QString startNewTask(const QString &projectId = QString(), const QString &provider = QString());
    Q_INVOKABLE void setSessionStatus(const QString &sessionId, const QString &status);
    Q_INVOKABLE void setSessionVendor(const QString &sessionId, const QString &vendor);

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

    // Agent turn control
    Q_INVOKABLE void sendUserMessage(const QString &prompt);
    Q_INVOKABLE void stopStreaming();

signals:
    void workspaceChanged();
    void docChanged();
    void modelChanged();
    void sessionChanged();
    void projectsChanged();
    void projectFilesChanged();
    void gitChanged();
    void darkModeChanged();
    void streamingChanged();
    void messagesChanged();

private:
    std::unique_ptr<ProjectStore> m_projectStore;
    std::unique_ptr<SessionStore> m_sessionStore;
    std::unique_ptr<AgentRuntime> m_runtime;

    QString m_activeDocTitle;
    QString m_activeDocHtml;
    QString m_lastStreamingSessionId;
    bool m_wasStreaming = false;
    bool m_darkMode = false;
};
