#pragma once

#include "codex_driver.h"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <memory>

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

public:
    explicit AgentBridge(const QString &dataDir = QString(), QObject *parent = nullptr);
    ~AgentBridge() override;

    QString workspaceName() const { return m_workspaceName; }
    void setWorkspaceName(const QString &name);

    QString workspacePath() const { return m_workspacePath; }
    void setWorkspacePath(const QString &path);

    QString activeProjectId() const { return m_activeProjectId; }
    QString activeDocTitle() const { return m_activeDocTitle; }
    QString activeDocHtml() const { return m_activeDocHtml; }

    QString activeModel() const { return m_activeModel; }
    void setActiveModel(const QString &model);

    QString activeProvider() const { return m_activeProvider; }
    QString activeSessionId() const { return m_activeSessionId; }
    QString activeSessionTitle() const { return m_activeSessionTitle; }
    bool sessionLive() const { return m_sessionLive; }

    bool darkMode() const { return m_darkMode; }
    void setDarkMode(bool dark);

    bool streaming() const { return m_streaming; }
    QVariantList projects() const { return m_projects; }
    QVariantList messages() const { return m_messages; }
    QVariantList projectFiles() const { return m_projectFiles; }
    QString fileBrowserRelPath() const { return m_fileBrowserRelPath; }

    // Real project & folder operations (zero mock data)
    Q_INVOKABLE QString openProjectFolder(const QString &folderPath);
    Q_INVOKABLE void removeProject(const QString &projectId);
    Q_INVOKABLE void setProjectAppearance(const QString &projectId, const QString &iconName, int colorIndex);
    Q_INVOKABLE void selectProject(const QString &projectId);
    Q_INVOKABLE void selectSession(const QString &sessionId);
    Q_INVOKABLE QString startNewTask(const QString &projectId = QString());

    // Real file tree & Markdown/source rendering
    Q_INVOKABLE void browseProjectSubdir(const QString &relPath);
    Q_INVOKABLE void browseProjectUp();
    Q_INVOKABLE void refreshProjectFiles();
    Q_INVOKABLE QVariantMap readFileDocument(const QString &absFilePath) const;
    Q_INVOKABLE QVariantList renderMarkdownBlocks(const QString &markdown) const;
    Q_INVOKABLE void copyToClipboard(const QString &text) const;

    // Real Codex messaging
    Q_INVOKABLE void sendUserMessage(const QString &prompt);
    Q_INVOKABLE void stopStreaming();

signals:
    void workspaceChanged();
    void docChanged();
    void modelChanged();
    void sessionChanged();
    void projectsChanged();
    void projectFilesChanged();
    void darkModeChanged();
    void streamingChanged();
    void messagesChanged();

private:
    QString baseDataDir() const;
    QString projectsStorePath() const;
    QString sessionsDirPath() const;
    QString sessionFilePath(const QString &sessionId) const;
    void loadProjects();
    void saveProjects() const;
    void refreshGitMetadata(QVariantMap &proj) const;
    void loadSessionTranscript(const QString &sessionId);
    void appendSessionEvent(const QString &sessionId, const QVariantMap &event);
    void updateSessionMeta(const QString &sessionId, bool live, const QString &titleIfEmpty = QString());
    void wireCodexDriver();

    QString m_dataDir;
    QString m_activeProjectId;
    QString m_workspaceName;
    QString m_workspacePath;
    QString m_activeDocTitle;
    QString m_activeDocHtml;
    QString m_activeModel = QStringLiteral("codex app-server");
    QString m_activeProvider = QStringLiteral("codex");
    QString m_activeSessionId;
    QString m_activeSessionTitle;
    QString m_activeThreadId;
    bool m_sessionLive = false;
    bool m_darkMode = true;
    bool m_streaming = false;

    QVariantList m_projects;
    QVariantList m_messages;
    QVariantList m_projectFiles;
    QString m_fileBrowserRelPath;
    int m_nextSessionNum = 1;
    std::unique_ptr<CodexDriver> m_codex;
};
