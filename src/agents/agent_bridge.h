#pragma once

#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <QVariantList>

class AgentBridge : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString workspaceName READ workspaceName WRITE setWorkspaceName NOTIFY workspaceChanged)
    Q_PROPERTY(QString workspacePath READ workspacePath WRITE setWorkspacePath NOTIFY workspaceChanged)
    Q_PROPERTY(QString activeDocTitle READ activeDocTitle NOTIFY docChanged)
    Q_PROPERTY(QString activeDocHtml READ activeDocHtml NOTIFY docChanged)
    Q_PROPERTY(QString activeModel READ activeModel WRITE setActiveModel NOTIFY modelChanged)
    Q_PROPERTY(bool darkMode READ darkMode WRITE setDarkMode NOTIFY darkModeChanged)
    Q_PROPERTY(bool streaming READ streaming NOTIFY streamingChanged)
    Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)

public:
    explicit AgentBridge(QObject *parent = nullptr);
    ~AgentBridge() override;

    QString workspaceName() const { return m_workspaceName; }
    void setWorkspaceName(const QString &name);

    QString workspacePath() const { return m_workspacePath; }
    void setWorkspacePath(const QString &path);

    QString activeDocTitle() const { return m_activeDocTitle; }
    QString activeDocHtml() const { return m_activeDocHtml; }

    QString activeModel() const { return m_activeModel; }
    void setActiveModel(const QString &model);

    bool darkMode() const { return m_darkMode; }
    void setDarkMode(bool dark);

    bool streaming() const { return m_streaming; }
    QVariantList messages() const { return m_messages; }

    Q_INVOKABLE void selectProject(const QString &name);
    Q_INVOKABLE void loadMarkdownFile(const QString &filePath);
    Q_INVOKABLE void sendUserMessage(const QString &prompt);
    Q_INVOKABLE void startNewTask();
    Q_INVOKABLE void stopStreaming();

signals:
    void workspaceChanged();
    void docChanged();
    void modelChanged();
    void darkModeChanged();
    void streamingChanged();
    void messagesChanged();

private:
    void seedInitialState();
    void renderMarkdownToHtml(const QString &title, const QString &markdown);
    void advanceDemoStream();

    QString m_workspaceName = QStringLiteral("ai-coding-agent");
    QString m_workspacePath;
    QString m_activeDocTitle = QStringLiteral("README.md");
    QString m_activeDocMarkdown;
    QString m_activeDocHtml;
    QString m_activeModel = QStringLiteral("Claude Sonnet");
    bool m_darkMode = false;
    bool m_streaming = false;
    QVariantList m_messages;

    QTimer m_streamTimer;
    QString m_pendingStreamText;
    int m_streamCursor = 0;
};
