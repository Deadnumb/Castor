#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>
#include <functional>

class CodexDriver : public QObject {
    Q_OBJECT

public:
    explicit CodexDriver(QObject *parent = nullptr);
    ~CodexDriver() override;

    bool isRunning() const;
    bool isReady() const { return m_initialized; }
    QString threadId() const { return m_threadId; }
    QString reportedModel() const { return m_reportedModel; }

    void sendPrompt(const QString &workingDir, const QString &resumeThreadId, const QString &prompt);
    void interruptTurn();
    void stop();

    // Resolves codex binary (unpacking npm .cmd shim on Windows to launch node directly without cmd.exe)
    static bool resolveCodexInvocation(QString &outProgram, QStringList &outPrefixArgs);

    // Synchronous handshake + thread/start probe for automated CLI verification (consumes 0 LLM tokens)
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
    void openOrResumeThread();
    void dispatchPendingPrompt();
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
    bool m_turnReceivedDelta = false;
    QString m_workingDir;
    QString m_threadId;
    QString m_resumeThreadId;
    QString m_activeTurnId;
    QString m_stoppedTurnId;
    QString m_lastTurnError;
    QString m_reportedModel;
    QString m_pendingPrompt;
    QElapsedTimer m_turnClock;
};
