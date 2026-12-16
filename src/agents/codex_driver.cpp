#include "codex_driver.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <cstdio>

namespace {

constexpr int kMaxMergedDeltaChars = 64 * 1024;
constexpr int kMaxMergedDeltaRecords = 256;

bool isSafeShimRelativePath(const QString &rel)
{
    if (rel.isEmpty()) return false;
    // Reject drive letters, NTFS alternate data streams, and shell metacharacters (Orca security guard)
    if (rel.contains(QLatin1Char(':'))) return false;
    static const QRegularExpression badChars(QStringLiteral(R"re([&|<>^%!()"])re"));
    return !badChars.match(rel).hasMatch();
}

// Statically unpack standard npm .cmd shim to launch node.exe <script.js> directly (zero cmd.exe spawn)
bool unpackNpmCmdShim(const QString &cmdPath, QString &outProgram, QStringList &outPrefixArgs)
{
    QFile f(cmdPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    const QString text = QString::fromUtf8(f.read(8192));

    static const QRegularExpression shimRe(
        QStringLiteral(R"re("%_prog%"\s+"%dp0%\\([^"]+\.c?js)")re"));
    const QRegularExpressionMatch m = shimRe.match(text);
    if (!m.hasMatch()) return false;

    const QString rel = m.captured(1);
    if (!isSafeShimRelativePath(rel)) return false;

    const QDir baseDir = QFileInfo(cmdPath).absoluteDir();
    const QString scriptPath = QDir::cleanPath(baseDir.filePath(rel));
    if (!QFileInfo::exists(scriptPath)) return false;

    const QString bundledNode = baseDir.filePath(QStringLiteral("node.exe"));
    const QString nodeExe = QFileInfo::exists(bundledNode)
        ? bundledNode
        : QStandardPaths::findExecutable(QStringLiteral("node"));
    if (nodeExe.isEmpty()) return false;

    outProgram = QDir::toNativeSeparators(nodeExe);
    outPrefixArgs = {QDir::toNativeSeparators(scriptPath)};
    return true;
}

QProcessEnvironment buildCleanChildEnv()
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // Case-insensitive scrub of conflicting keys on Windows before setting explicit flags
    const QStringList keys = env.keys();
    for (const QString &k : keys) {
        if (k.compare(QStringLiteral("NO_COLOR"), Qt::CaseInsensitive) == 0) {
            env.remove(k);
        }
    }
    return env;
}

QString extractCodexErrorText(const QJsonObject &container)
{
    const QJsonValue errVal = container.value(QStringLiteral("error"));
    QString msg;
    QString detail;

    if (errVal.isObject()) {
        const QJsonObject errObj = errVal.toObject();
        msg = errObj.value(QStringLiteral("message")).toString().trimmed();
        detail = errObj.value(QStringLiteral("additionalDetails")).toString().trimmed();
    } else if (errVal.isString()) {
        msg = errVal.toString().trimmed();
    }

    if (msg.isEmpty()) {
        msg = container.value(QStringLiteral("message")).toString().trimmed();
    }
    if (detail.isEmpty()) {
        detail = container.value(QStringLiteral("additionalDetails")).toString().trimmed();
    }

    if (!detail.isEmpty() && !msg.contains(detail)) {
        return msg.isEmpty() ? detail : (msg + QStringLiteral("\n") + detail);
    }
    return msg;
}

QString extractAgentMessageText(const QJsonObject &item)
{
    const QString direct = item.value(QStringLiteral("text")).toString();
    if (!direct.isEmpty()) {
        return direct;
    }
    const QJsonArray content = item.value(QStringLiteral("content")).toArray();
    QString combined;
    for (const QJsonValue &v : content) {
        const QJsonObject part = v.toObject();
        const QString t = part.value(QStringLiteral("text")).toString();
        if (!t.isEmpty()) {
            combined.append(t);
        }
    }
    return combined;
}

} // namespace

bool CodexDriver::resolveCodexInvocation(QString &outProgram, QStringList &outPrefixArgs)
{
    outPrefixArgs.clear();

    QString found = QStandardPaths::findExecutable(QStringLiteral("codex.cmd"));
    if (found.isEmpty()) {
        found = QStandardPaths::findExecutable(QStringLiteral("codex.exe"));
    }
    if (found.isEmpty()) {
        found = QStandardPaths::findExecutable(QStringLiteral("codex"));
    }
    if (found.isEmpty()) {
        return false;
    }

#ifdef Q_OS_WIN
    if (found.endsWith(QStringLiteral(".cmd"), Qt::CaseInsensitive) ||
        found.endsWith(QStringLiteral(".bat"), Qt::CaseInsensitive)) {
        if (unpackNpmCmdShim(found, outProgram, outPrefixArgs)) {
            return true;
        }
        outProgram = QStringLiteral("cmd.exe");
        outPrefixArgs = {QStringLiteral("/d"), QStringLiteral("/c"), QDir::toNativeSeparators(found)};
        return true;
    }
#endif

    outProgram = QDir::toNativeSeparators(found);
    return true;
}

CodexDriver::CodexDriver(QObject *parent)
    : QObject(parent)
{
    m_proc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_proc, &QProcess::readyReadStandardOutput, this, &CodexDriver::onStdoutReady);
    connect(&m_proc, &QProcess::readyReadStandardError, this, &CodexDriver::onStderrReady);
    connect(&m_proc, &QProcess::finished, this, &CodexDriver::onProcessFinished);
    connect(&m_proc, &QProcess::errorOccurred, this, &CodexDriver::onProcessError);
}

CodexDriver::~CodexDriver()
{
    stop();
}

bool CodexDriver::isRunning() const
{
    return m_proc.state() != QProcess::NotRunning;
}

bool CodexDriver::ensureStarted(const QString &workingDir)
{
    if (isRunning()) {
        return true;
    }

    QString program;
    QStringList args;
    if (!resolveCodexInvocation(program, args)) {
        emit errorOccurred(QStringLiteral("未找到 codex CLI，请确认 PATH 中已安装 codex。"));
        return false;
    }

    // Strip interactive terminal flags and launch structured JSON-RPC app-server directly (Orca pattern)
    args << QStringLiteral("app-server");

    m_workingDir = workingDir.isEmpty() ? QDir::currentPath() : workingDir;
    m_initialized = false;
    m_openingThread = false;
    m_stopping = false;
    m_turnReceivedDelta = false;
    m_stdoutBuf.clear();
    m_stderrTail.clear();
    m_pendingReplies.clear();
    m_activeTurnId.clear();
    m_stoppedTurnId.clear();
    m_lastTurnError.clear();

    m_proc.setWorkingDirectory(m_workingDir);
    m_proc.setProcessEnvironment(buildCleanChildEnv());
    m_proc.start(program, args, QIODevice::ReadWrite);
    if (!m_proc.waitForStarted(4000)) {
        emit errorOccurred(QStringLiteral("启动 codex app-server 失败：%1").arg(m_proc.errorString()));
        return false;
    }

    emit traceUpdated(QStringLiteral("zap"), QStringLiteral("codex app-server · initialize"), QStringLiteral("0 ms"));
    sendInitialize();
    return true;
}

void CodexDriver::sendPrompt(const QString &workingDir, const QString &resumeThreadId, const QString &prompt)
{
    const QString clean = prompt.trimmed();
    if (clean.isEmpty()) return;

    m_pendingPrompt = clean;
    m_turnClock.restart();

    if (!workingDir.isEmpty() && workingDir != m_workingDir && isRunning()) {
        stop();
    }
    if (resumeThreadId != m_threadId) {
        m_resumeThreadId = resumeThreadId;
        m_threadId.clear();
    }

    if (!ensureStarted(workingDir)) {
        m_pendingPrompt.clear();
        return;
    }

    if (m_initialized) {
        if (m_threadId.isEmpty()) {
            openOrResumeThread();
        } else {
            dispatchPendingPrompt();
        }
    }
}

void CodexDriver::sendInitialize()
{
    QJsonObject clientInfo;
    clientInfo.insert(QStringLiteral("name"), QStringLiteral("castor_desktop"));
    clientInfo.insert(QStringLiteral("title"), QStringLiteral("Castor"));
    clientInfo.insert(QStringLiteral("version"), QStringLiteral("0.1.0"));

    QJsonObject caps;
    caps.insert(QStringLiteral("experimentalApi"), true);
    caps.insert(QStringLiteral("requestAttestation"), false);
    caps.insert(QStringLiteral("mcpServerOpenaiFormElicitation"), false);

    QJsonObject params;
    params.insert(QStringLiteral("clientInfo"), clientInfo);
    params.insert(QStringLiteral("capabilities"), caps);

    sendRequest(QStringLiteral("initialize"), params, [this](const QJsonObject &, const QJsonObject &err) {
        if (!err.isEmpty()) {
            emit errorOccurred(QStringLiteral("codex initialize 失败：%1")
                                   .arg(err.value(QStringLiteral("message")).toString()));
            return;
        }
        m_initialized = true;
        sendNotification(QStringLiteral("initialized"));
        emit traceUpdated(QStringLiteral("zap"),
                          QStringLiteral("codex app-server · handshake ready"),
                          QStringLiteral("%1 ms").arg(m_turnClock.elapsed()));
        openOrResumeThread();
    });
}

void CodexDriver::openOrResumeThread()
{
    if (m_openingThread) return;
    m_openingThread = true;

    const bool tryingResume = !m_resumeThreadId.isEmpty();
    QJsonObject params;
    params.insert(QStringLiteral("cwd"), m_workingDir);
    if (tryingResume) {
        params.insert(QStringLiteral("threadId"), m_resumeThreadId);
    }

    const QString method = tryingResume ? QStringLiteral("thread/resume") : QStringLiteral("thread/start");
    sendRequest(method, params, [this, tryingResume](const QJsonObject &result, const QJsonObject &err) {
        m_openingThread = false;
        if (!err.isEmpty()) {
            if (tryingResume) {
                // Saved rollout missing or archived: fall back cleanly to a fresh thread
                m_resumeThreadId.clear();
                openOrResumeThread();
                return;
            }
            emit errorOccurred(QStringLiteral("codex %1 失败：%2")
                                   .arg(QStringLiteral("thread/start"), err.value(QStringLiteral("message")).toString()));
            return;
        }

        const QJsonObject threadObj = result.value(QStringLiteral("thread")).toObject();
        QString tid = threadObj.value(QStringLiteral("id")).toString();
        if (tid.isEmpty()) {
            tid = result.value(QStringLiteral("threadId")).toString();
        }
        m_threadId = tid;
        m_reportedModel = result.value(QStringLiteral("model")).toString();

        emit traceUpdated(QStringLiteral("zap"),
                          QStringLiteral("codex · thread %1").arg(m_threadId.left(12)),
                          QStringLiteral("%1 ms").arg(m_turnClock.elapsed()));
        emit threadOpened(m_threadId, m_reportedModel);
        dispatchPendingPrompt();
    });
}

void CodexDriver::dispatchPendingPrompt()
{
    if (m_pendingPrompt.isEmpty() || m_threadId.isEmpty()) return;

    const QString text = m_pendingPrompt;
    m_pendingPrompt.clear();
    m_stoppedTurnId.clear();
    m_lastTurnError.clear();
    m_turnReceivedDelta = false;

    QJsonObject item;
    item.insert(QStringLiteral("type"), QStringLiteral("text"));
    item.insert(QStringLiteral("text"), text);

    QJsonArray inputArr;
    inputArr.append(item);

    QJsonObject params;
    params.insert(QStringLiteral("threadId"), m_threadId);
    params.insert(QStringLiteral("input"), inputArr);

    sendRequest(QStringLiteral("turn/start"), params, [this](const QJsonObject &result, const QJsonObject &err) {
        if (!err.isEmpty()) {
            emit errorOccurred(QStringLiteral("codex turn/start 失败：%1")
                                   .arg(err.value(QStringLiteral("message")).toString()));
            return;
        }
        const QString tid = result.value(QStringLiteral("turn")).toObject().value(QStringLiteral("id")).toString();
        if (!tid.isEmpty()) {
            m_activeTurnId = tid;
        }
    });
}

void CodexDriver::interruptTurn()
{
    if (!isRunning() || m_threadId.isEmpty() || m_activeTurnId.isEmpty()) {
        return;
    }
    // Orca stopped-tombstone guard: ignore late trailing deltas from this interrupted turn
    m_stoppedTurnId = m_activeTurnId;

    QJsonObject params;
    params.insert(QStringLiteral("threadId"), m_threadId);
    params.insert(QStringLiteral("turnId"), m_activeTurnId);
    sendRequest(QStringLiteral("turn/interrupt"), params, [](const QJsonObject &, const QJsonObject &) {});
}

void CodexDriver::stop()
{
    m_stopping = true;
    m_pendingReplies.clear();
    m_pendingPrompt.clear();
    m_initialized = false;
    m_openingThread = false;
    m_activeTurnId.clear();
    m_threadId.clear();
    m_resumeThreadId.clear();

    if (m_proc.state() != QProcess::NotRunning) {
        m_proc.closeWriteChannel();
        if (!m_proc.waitForFinished(1200)) {
            m_proc.kill();
            m_proc.waitForFinished(800);
        }
    }
    m_stopping = false;
}

int CodexDriver::sendRequest(const QString &method, const QJsonObject &params, ReplyHandler onReply)
{
    const int id = m_nextId++;
    m_pendingReplies.insert(id, std::move(onReply));

    QJsonObject frame;
    frame.insert(QStringLiteral("id"), id);
    frame.insert(QStringLiteral("method"), method);
    frame.insert(QStringLiteral("params"), params);
    sendJsonLine(frame);
    return id;
}

void CodexDriver::sendNotification(const QString &method, const QJsonObject &params)
{
    QJsonObject frame;
    frame.insert(QStringLiteral("method"), method);
    if (!params.isEmpty()) {
        frame.insert(QStringLiteral("params"), params);
    }
    sendJsonLine(frame);
}

void CodexDriver::sendJsonLine(const QJsonObject &obj)
{
    if (!isRunning()) return;
    QByteArray raw = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    raw.append('\n');
    m_proc.write(raw);
}

void CodexDriver::flushCoalescedDelta(QString &coalescedDelta, int &coalescedCount)
{
    if (!coalescedDelta.isEmpty()) {
        emit deltaReceived(coalescedDelta);
        coalescedDelta.clear();
        coalescedCount = 0;
    }
}

void CodexDriver::onStdoutReady()
{
    m_stdoutBuf.append(m_proc.readAllStandardOutput());

    QString coalescedDelta;
    int coalescedCount = 0;

    while (true) {
        const qsizetype nl = m_stdoutBuf.indexOf('\n');
        if (nl < 0) break;
        const QByteArray line = m_stdoutBuf.left(nl).trimmed();
        m_stdoutBuf.remove(0, nl + 1);
        if (!line.isEmpty()) {
            handleIncomingLine(line, coalescedDelta, coalescedCount);
        }
    }

    flushCoalescedDelta(coalescedDelta, coalescedCount);
}

void CodexDriver::handleIncomingLine(const QByteArray &line, QString &coalescedDelta, int &coalescedCount)
{
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return;
    }

    const QJsonObject obj = doc.object();
    const bool hasMethod = obj.contains(QStringLiteral("method"));
    const bool hasId = obj.contains(QStringLiteral("id"));

    // 1. Response to one of our JSON-RPC requests
    if (!hasMethod && hasId) {
        flushCoalescedDelta(coalescedDelta, coalescedCount);
        const int id = obj.value(QStringLiteral("id")).toInt(-1);
        auto it = m_pendingReplies.find(id);
        if (it != m_pendingReplies.end()) {
            ReplyHandler cb = std::move(it.value());
            m_pendingReplies.erase(it);
            if (cb) {
                cb(obj.value(QStringLiteral("result")).toObject(),
                   obj.value(QStringLiteral("error")).toObject());
            }
        }
        return;
    }

    const QString method = obj.value(QStringLiteral("method")).toString();
    const QJsonObject params = obj.value(QStringLiteral("params")).toObject();

    // 2. Server-initiated reverse request (e.g. tool approval): reply cleanly so server never hangs
    if (hasMethod && hasId) {
        flushCoalescedDelta(coalescedDelta, coalescedCount);
        emit traceUpdated(QStringLiteral("tools"),
                          QStringLiteral("codex request: %1 (safe decline)").arg(method),
                          QStringLiteral("%1 ms").arg(m_turnClock.elapsed()));
        QJsonObject reply;
        reply.insert(QStringLiteral("id"), obj.value(QStringLiteral("id")));
        QJsonObject res;
        res.insert(QStringLiteral("decision"), QStringLiteral("decline"));
        reply.insert(QStringLiteral("result"), res);
        sendJsonLine(reply);
        return;
    }

    // 3. Notifications (stream deltas batched up to 64KB / 256 records per Orca merging rules)
    if (method == QLatin1String("item/agentMessage/delta")) {
        const QString turnId = params.value(QStringLiteral("turnId")).toString();
        if (!m_stoppedTurnId.isEmpty() && turnId == m_stoppedTurnId) {
            return;
        }
        const QString delta = params.value(QStringLiteral("delta")).toString();
        if (!delta.isEmpty()) {
            m_turnReceivedDelta = true;
            coalescedDelta.append(delta);
            ++coalescedCount;
            if (coalescedDelta.size() >= kMaxMergedDeltaChars || coalescedCount >= kMaxMergedDeltaRecords) {
                flushCoalescedDelta(coalescedDelta, coalescedCount);
            }
        }
        return;
    }

    flushCoalescedDelta(coalescedDelta, coalescedCount);

    if (method == QLatin1String("turn/started")) {
        const QString tid = params.value(QStringLiteral("turn")).toObject().value(QStringLiteral("id")).toString();
        if (!tid.isEmpty()) m_activeTurnId = tid;
        m_lastTurnError.clear();
        m_turnReceivedDelta = false;
        return;
    }

    if (method == QLatin1String("item/started") || method == QLatin1String("item/completed")) {
        const QJsonObject item = params.value(QStringLiteral("item")).toObject();
        const QString itemType = item.value(QStringLiteral("type")).toString();
        if (method == QLatin1String("item/completed") &&
            itemType == QLatin1String("agentMessage") &&
            !m_turnReceivedDelta) {
            const QString turnId = params.value(QStringLiteral("turnId")).toString();
            if (m_stoppedTurnId.isEmpty() || turnId != m_stoppedTurnId) {
                const QString finalText = extractAgentMessageText(item);
                if (!finalText.isEmpty()) {
                    m_turnReceivedDelta = true;
                    emit deltaReceived(finalText);
                }
            }
        }
        if (itemType == QLatin1String("commandExecution") || itemType == QLatin1String("fileChange")) {
            const QString summary = item.value(QStringLiteral("command")).toString(itemType);
            emit traceUpdated(QStringLiteral("terminal"),
                              QStringLiteral("%1: %2").arg(itemType, summary.left(64)),
                              QStringLiteral("%1 ms").arg(m_turnClock.elapsed()));
        }
        return;
    }

    if (method == QLatin1String("turn/completed")) {
        const QJsonObject turnObj = params.value(QStringLiteral("turn")).toObject();
        const QString status = turnObj.value(QStringLiteral("status")).toString(QStringLiteral("completed"));
        QString errDetail = extractCodexErrorText(turnObj);
        if (errDetail.isEmpty()) {
            errDetail = extractCodexErrorText(params);
        }
        if (errDetail.isEmpty() && status == QLatin1String("failed")) {
            errDetail = m_lastTurnError.isEmpty()
                ? QStringLiteral("Codex turn failed (check provider auth / proxy / model config).")
                : m_lastTurnError;
        }
        m_activeTurnId.clear();
        m_lastTurnError.clear();
        emit traceUpdated(QStringLiteral("zap"),
                          QStringLiteral("codex · turn %1").arg(status),
                          QStringLiteral("%1 ms").arg(m_turnClock.elapsed()));
        emit turnCompleted(status, errDetail);
        return;
    }

    if (method == QLatin1String("error")) {
        const QString msg = extractCodexErrorText(params);
        const bool willRetry = params.value(QStringLiteral("willRetry")).toBool();
        if (!msg.isEmpty()) {
            if (willRetry) {
                emit traceUpdated(QStringLiteral("zap"),
                                  QStringLiteral("codex retry: %1").arg(msg.left(72)),
                                  QStringLiteral("%1 ms").arg(m_turnClock.elapsed()));
            } else if (!m_activeTurnId.isEmpty()) {
                m_lastTurnError = msg;
                emit traceUpdated(QStringLiteral("zap"),
                                  QStringLiteral("codex error: %1").arg(msg.left(72)),
                                  QStringLiteral("%1 ms").arg(m_turnClock.elapsed()));
            } else {
                emit errorOccurred(msg);
            }
        }
    }
}

void CodexDriver::onStderrReady()
{
    m_stderrTail.append(m_proc.readAllStandardError());
    if (m_stderrTail.size() > 4096) {
        m_stderrTail = m_stderrTail.right(4096);
    }
}

void CodexDriver::onProcessFinished(int exitCode, QProcess::ExitStatus)
{
    m_initialized = false;
    m_openingThread = false;
    m_activeTurnId.clear();
    if (!m_stopping && exitCode != 0 && !m_stderrTail.trimmed().isEmpty()) {
        emit errorOccurred(QStringLiteral("codex app-server 退出(%1)：%2")
                               .arg(exitCode)
                               .arg(QString::fromUtf8(m_stderrTail.trimmed()).left(200)));
    }
    emit processStopped();
}

void CodexDriver::onProcessError(QProcess::ProcessError)
{
    if (!m_stopping && m_proc.state() == QProcess::NotRunning) {
        emit errorOccurred(QStringLiteral("codex 进程异常：%1").arg(m_proc.errorString()));
    }
}

int CodexDriver::runHandshakeSelfTest(const QString &workingDir)
{
    QString program;
    QStringList prefixArgs;
    if (!resolveCodexInvocation(program, prefixArgs)) {
        std::fprintf(stderr, "FAIL: codex binary not found\n");
        return 1;
    }

    CodexDriver driver;
    QEventLoop loop;
    bool ok = false;
    QString tid;
    QString model;
    QString errMsg;

    QObject::connect(&driver, &CodexDriver::threadOpened, &loop, [&](const QString &t, const QString &m) {
        ok = !t.isEmpty();
        tid = t;
        model = m;
        loop.quit();
    });
    QObject::connect(&driver, &CodexDriver::errorOccurred, &loop, [&](const QString &e) {
        errMsg = e;
        loop.quit();
    });

    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, [&]() {
        errMsg = QStringLiteral("handshake timed out (12s)");
        loop.quit();
    });
    timeout.start(12000);

    if (driver.ensureStarted(workingDir)) {
        loop.exec();
    }
    driver.stop();

    QFile out(QDir::temp().filePath(QStringLiteral("castor_codex_handshake.txt")));
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QByteArray report;
        report += "OK=" + QByteArray(ok ? "true" : "false") + "\n";
        report += "PROGRAM=" + program.toUtf8() + "\n";
        report += "PREFIX_ARGS=" + prefixArgs.join(QLatin1Char(' ')).toUtf8() + "\n";
        report += "THREAD_ID=" + tid.toUtf8() + "\n";
        report += "MODEL=" + model.toUtf8() + "\n";
        report += "ERROR=" + errMsg.toUtf8() + "\n";
        out.write(report);
    }

    return ok ? 0 : 2;
}
