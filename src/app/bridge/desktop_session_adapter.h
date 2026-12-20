#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <memory>

class CodexDriver;
class ProjectStore;
class SessionStore;

/**
 * Desktop view adapter bridging the pure C++20 `CodexDriver` background
 * callbacks onto the Qt GUI thread while managing active session state,
 * streaming turn generations, and transcript persistence.
 */
class DesktopSessionAdapter : public QObject {
    Q_OBJECT

public:
    explicit DesktopSessionAdapter(ProjectStore *projectStore,
                                   SessionStore *sessionStore,
                                   QObject *parent = nullptr);
    ~DesktopSessionAdapter() override;

    QString activeModel() const { return m_activeModel; }
    QString activeProvider() const { return m_activeProvider; }
    QString activeSessionId() const { return m_activeSessionId; }
    QString activeSessionTitle() const { return m_activeSessionTitle; }
    QString activeThreadId() const { return m_activeThreadId; }
    bool sessionLive() const { return m_sessionLive; }
    bool streaming() const { return m_streaming; }
    QVariantList messages() const { return m_messages; }

    void restoreActiveSession();
    void setActiveModel(const QString &model);
    bool selectSession(const QString &sessionId);
    QString startNewTask(const QString &projectId = QString(), const QString &provider = QString());
    void sendUserMessage(const QString &prompt);
    void stopStreaming();

signals:
    void modelChanged();
    void sessionChanged();
    void streamingChanged();
    void messagesChanged();

private:
    void wireCodexDriver();
    QString activeWorkingDir() const;
    void persistEvent(const QString &sessionId, const QVariantMap &event);
    bool isActiveStreamingTurn() const;
    void finalizeAssistantTurn(const QString &errorMessage,
                               bool forceErrorKind = false,
                               const QString &traceIcon = QString(),
                               const QString &traceText = QString(),
                               bool pruneIfEmpty = false);

    ProjectStore *m_projectStore = nullptr;
    SessionStore *m_sessionStore = nullptr;
    std::unique_ptr<CodexDriver> m_codex;

    QString m_activeModel = QStringLiteral("codex app-server");
    QString m_activeProvider = QStringLiteral("codex");
    QString m_activeSessionId;
    QString m_activeSessionTitle;
    QString m_activeThreadId;
    QString m_streamingSessionId;
    quint64 m_turnGeneration = 0;
    quint64 m_streamingGeneration = 0;
    bool m_sessionLive = false;
    bool m_streaming = false;
    QVariantList m_messages;
    QElapsedTimer m_turnTimer;
};
