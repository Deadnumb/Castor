#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QProcess>
#include <QSet>
#include <QString>
#include <QStringList>
#include <functional>

/**
 * Stdio JSON-RPC client driving the local `codex app-server` child process.
 *
 * Manages process lifecycle, handshake (`initialize` / `initialized`), thread
 * creation and resumption, turn streaming with bounded delta coalescing, and
 * clean interruption using QtCore exclusively.
 */
class CodexDriver : public QObject {
    Q_OBJECT

public:
    explicit CodexDriver(QObject *parent = nullptr);
    ~CodexDriver() override;

    bool isRunning() const;
    bool isReady() const { return m_initialized; }
    QString threadId() const { return m_threadId; }
    QString reportedModel() const { return m_reportedModel; }

    /**
     * Dispatches @p prompt in @p workingDir, starting the app-server process
     * and opening or resuming @p resumeThreadId on demand. Passing an empty
     * @p resumeThreadId opens a fresh thread.
     */
    void sendPrompt(const QString &workingDir, const QString &resumeThreadId, const QString &prompt);

    /**
     * Requests server-side interruption of the active turn and drops any
     * in-flight trailing deltas belonging to that turn.
     */
    void interruptTurn();

    /**
     * Gracefully terminates the child process without emitting spurious crash
     * errors for the intentional shutdown.
     */
    void stop();

    /**
     * Resolves the local `codex` executable. On Windows, npm `.cmd` shims are
     * statically parsed to invoke `node.exe <script.js>` directly without an
     * intermediate `cmd.exe` wrapper.
     */
    static bool resolveCodexInvocation(QString &outProgram, QStringList &outPrefixArgs);

    /**
     * Runs a synchronous `initialize` + `thread/start` probe for automated CLI
     * health checks without consuming LLM tokens.
     */
    static int runHandshakeSelfTest(const QString &workingDir);

signals:
    void traceUpdated(const QString &icon, const QString &text, const QString &elapsedMs);
    void threadOpened(const QString &threadId, const QString &modelName);
    void deltaReceived(const QString &deltaText);
    void turnCompleted(const QString &finalStatus, const QString &errorDetail);
    void errorOccurred(const QString &message);
    void processStopped();

private slots:
    void onStdoutReady();
    void onStderrReady();
    void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onProcessError(QProcess::ProcessError error);

private:
    using ReplyHandler = std::function<void(const QJsonObject &result, const QJsonObject &error)>;

    bool ensureStarted(const QString &workingDir);
    void sendInitialize();
    void openOrResumeThread(const QString &workDir, const QString &resumeThreadId);
    void dispatchPendingPrompt();
    void recordStoppedTurn(const QString &turnId);
    bool isIgnoredTurnId(const QString &turnId) const;
    void sendTurnInterrupt(const QString &threadId, const QString &turnId);
    int sendRequest(const QString &method, const QJsonObject &params, ReplyHandler onReply);
    void sendNotification(const QString &method, const QJsonObject &params = QJsonObject());
    void sendJsonLine(const QJsonObject &obj);
    void handleIncomingLine(const QByteArray &line, QString &coalescedDelta, int &coalescedCount);
    void flushCoalescedDelta(QString &coalescedDelta, int &coalescedCount);

    QProcess m_proc;
    QByteArray m_stdoutBuf;
    QByteArray m_stderrTail;
    QHash<int, ReplyHandler> m_pendingReplies;
    int m_nextId = 1;

    bool m_initialized = false;
    bool m_openingThread = false;
    bool m_stopping = false;
    bool m_startingProcess = false;
    bool m_interruptPending = false;
    bool m_turnExpected = false;
    bool m_turnReceivedDelta = false;
    bool m_pendingThreadOpen = false;
    quint64 m_turnEpoch = 0;
    QList<quint64> m_unidentifiedTurnEpochs;
    QString m_workingDir;
    QString m_threadId;
    QString m_resumeThreadId;
    QString m_requestedWorkingDir;
    QString m_requestedResumeThreadId;
    QString m_pendingWorkingDir;
    QString m_pendingResumeThreadId;
    QString m_activeTurnId;
    QSet<QString> m_stoppedTurnIds;
    QStringList m_stoppedTurnOrder;
    QString m_lastTurnError;
    QString m_reportedModel;
    QString m_pendingPrompt;
    QElapsedTimer m_turnClock;
};
