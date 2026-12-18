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
 * Headless agent session orchestrator built exclusively on QtCore.
 *
 * Owns the active `CodexDriver` process, thread/session bindings, streaming
 * lifecycle, and transcript event emission while delegating workspace storage
 * to `ProjectStore` and JSONL persistence to `SessionStore`. Its command and
 * signal surface is transport-agnostic so a JSON-RPC socket server can expose
 * it directly without coupling to QtGui or QML.
 */
class AgentRuntime : public QObject {
    Q_OBJECT

public:
    explicit AgentRuntime(ProjectStore *projectStore,
                          SessionStore *sessionStore,
                          QObject *parent = nullptr);
    ~AgentRuntime() override;

    QString activeModel() const { return m_activeModel; }
    QString activeProvider() const { return m_activeProvider; }
    QString activeSessionId() const { return m_activeSessionId; }
    QString activeSessionTitle() const { return m_activeSessionTitle; }
    QString activeThreadId() const { return m_activeThreadId; }
    bool sessionLive() const { return m_sessionLive; }
    bool streaming() const { return m_streaming; }
    QVariantList messages() const { return m_messages; }

    /**
     * Returns a serializable runtime snapshot suitable for RPC status queries.
     */
    QVariantMap statusSnapshot() const;

    /**
     * Restores the active session recorded in `ProjectStore` after startup load.
     */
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

    // Fine-grained event stream for out-of-process RPC subscribers
    void eventEmitted(const QString &sessionId, const QVariantMap &event);
    void deltaEmitted(const QString &sessionId, const QString &delta);
    void traceEmitted(const QString &sessionId,
                      const QString &icon,
                      const QString &text,
                      const QString &elapsedMs);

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
