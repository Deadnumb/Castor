#pragma once

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

class CodexDriver;

class AgentBridge : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString workspaceName READ workspaceName WRITE setWorkspaceName NOTIFY workspaceChanged)
    Q_PROPERTY(QString workspacePath READ workspacePath WRITE setWorkspacePath NOTIFY workspaceChanged)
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

public:
    explicit AgentBridge(const QString &dataDir = QString(), QObject *parent = nullptr);
    ~AgentBridge() override;

    QString workspaceName() const { return m_workspaceName; }
    void setWorkspaceName(const QString &name);

    QString workspacePath() const { return m_workspacePath; }
    void setWorkspacePath(const QString &path);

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

    Q_INVOKABLE void selectProject(const QString &projectId);
    Q_INVOKABLE void selectSession(const QString &sessionId);
    Q_INVOKABLE void loadMarkdownFile(const QString &filePath);
    Q_INVOKABLE void sendUserMessage(const QString &prompt);
    Q_INVOKABLE void startNewTask();
    Q_INVOKABLE void stopStreaming();

signals:
    void workspaceChanged();
    void docChanged();
    void modelChanged();
    void sessionChanged();
    void projectsChanged();
    void darkModeChanged();
    void streamingChanged();
    void messagesChanged();

private:
    QString sessionsDirPath() const;
    QString sessionFilePath(const QString &sessionId) const;
    void seedOrLoadSessions();
    void loadSessionTranscript(const QString &sessionId);
    void appendSessionEvent(const QString &sessionId, const QVariantMap &event);
    void updateSessionLiveFlag(const QString &sessionId, bool live, const QString &timeLabel = QString());
    void renderMarkdownToHtml(const QString &title, const QString &markdown);
    void advanceFallbackStream();

    QString m_dataDir;
    QString m_workspaceName = QStringLiteral("Castor");
    QString m_workspacePath;
    QString m_activeDocTitle = QStringLiteral("README.md");
    QString m_activeDocMarkdown;
    QString m_activeDocHtml;
    QString m_activeModel = QStringLiteral("codex app-server");
    QString m_activeProvider = QStringLiteral("codex");
    QString m_activeSessionId = QStringLiteral("s-conpty");
    QString m_activeSessionTitle = QStringLiteral("ConPTY 退出死锁修复");
    bool m_sessionLive = false;
    bool m_darkMode = false;
    bool m_streaming = false;

    QVariantList m_projects;
    QVariantList m_messages;
    int m_nextSessionNum = 1;

    QTimer m_streamTimer;
    QString m_pendingStreamText;
    int m_streamCursor = 0;
};
