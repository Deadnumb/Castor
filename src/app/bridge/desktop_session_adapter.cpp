#include "app/bridge/desktop_session_adapter.h"

#include "core/storage/project_store.h"
#include "core/storage/session_store.h"
#include "runtime/drivers/codex_driver.h"

#include <QDir>
#include <QMetaObject>
#include <QPointer>
#include <string>

namespace {

QString normalizeProviderName(const QString &raw)
{
    const QString s = raw.trimmed().toLower();
    if (s.contains(QLatin1String("claude")) || s.contains(QLatin1String("anthropic"))) {
        return QStringLiteral("claude");
    }
    if (s.contains(QLatin1String("antigravity")) || s.contains(QLatin1String("agy"))
        || s.contains(QLatin1String("gemini")) || s.contains(QLatin1String("google"))) {
        return QStringLiteral("antigravity");
    }
    return QStringLiteral("codex");
}

QString defaultModelForProvider(const QString &provider)
{
    if (provider == QLatin1String("claude")) {
        return QStringLiteral("claude code");
    }
    if (provider == QLatin1String("antigravity")) {
        return QStringLiteral("antigravity");
    }
    return QStringLiteral("codex app-server");
}

QString fromStdUtf8(const std::string &s)
{
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

std::string toStdUtf8(const QString &s)
{
    const QByteArray bytes = s.toUtf8();
    return std::string(bytes.constData(), static_cast<std::size_t>(bytes.size()));
}

} // namespace

DesktopSessionAdapter::DesktopSessionAdapter(ProjectStore *projectStore,
                                             SessionStore *sessionStore,
                                             QObject *parent)
    : QObject(parent)
    , m_projectStore(projectStore)
    , m_sessionStore(sessionStore)
    , m_codex(std::make_unique<CodexDriver>())
{
    wireCodexDriver();
}

DesktopSessionAdapter::~DesktopSessionAdapter()
{
    if (m_codex) {
        m_codex->stop();
    }
}

void DesktopSessionAdapter::restoreActiveSession()
{
    if (!m_projectStore) return;
    const QString savedSessionId = m_projectStore->activeSessionId();
    if (!savedSessionId.isEmpty()) {
        selectSession(savedSessionId);
    }
}

void DesktopSessionAdapter::setActiveModel(const QString &model)
{
    if (m_activeModel == model) return;
    m_activeModel = model;
    emit modelChanged();
}

bool DesktopSessionAdapter::selectSession(const QString &sessionId)
{
    if (sessionId.isEmpty() || !m_projectStore) return false;
    if (!m_projectStore->findSession(sessionId).found) return false;

    const QString prevSessionId = m_activeSessionId;
    const bool wasStreaming = m_streaming;
    stopStreaming();
    if (wasStreaming && !prevSessionId.isEmpty()) {
        m_projectStore->updateSessionMetadata(prevSessionId, false);
    }

    const ProjectSessionInfo info = m_projectStore->findSession(sessionId);
    if (!info.found) return false;

    ++m_turnGeneration;
    m_activeSessionId = info.sessionId;
    m_activeSessionTitle = info.title;
    m_sessionLive = info.live;

    if (m_projectStore->activeProjectId() != info.projectId) {
        m_projectStore->selectProject(info.projectId);
    }
    m_projectStore->setActiveSessionId(sessionId, true);

    // Clear the bound provider thread before replaying so a blank session
    // never inherits the thread ID of another conversation.
    m_activeThreadId.clear();
    m_messages.clear();
    QString resolvedProvider = normalizeProviderName(info.vendor);
    if (m_sessionStore) {
        const SessionTranscript transcript = m_sessionStore->loadTranscript(sessionId);
        m_messages = transcript.messages;
        m_activeThreadId = transcript.threadId;
        if (!transcript.provider.isEmpty()) {
            resolvedProvider = normalizeProviderName(transcript.provider);
        }
    }

    const QString nextModel = defaultModelForProvider(resolvedProvider);
    const bool modelMutated = (m_activeModel != nextModel);
    m_activeProvider = resolvedProvider;
    m_activeModel = nextModel;

    if (modelMutated) {
        emit modelChanged();
    }
    emit messagesChanged();
    emit sessionChanged();
    return true;
}

QString DesktopSessionAdapter::startNewTask(const QString &projectId, const QString &provider)
{
    if (!m_projectStore) return QString();

    const QString prevSessionId = m_activeSessionId;
    const bool wasStreaming = m_streaming;
    stopStreaming();
    if (wasStreaming && !prevSessionId.isEmpty()) {
        m_projectStore->updateSessionMetadata(prevSessionId, false);
    }

    ++m_turnGeneration;
    m_activeThreadId.clear();

    const QString normProvider = normalizeProviderName(provider);
    const ProjectSessionInfo info = m_projectStore->createSession(projectId, normProvider);
    if (!info.found) {
        if (wasStreaming && m_sessionLive) {
            m_sessionLive = false;
            emit sessionChanged();
        }
        return QString();
    }

    m_activeSessionId = info.sessionId;
    m_activeSessionTitle = info.title;
    m_activeProvider = normProvider;
    m_activeModel = defaultModelForProvider(normProvider);
    m_sessionLive = false;
    m_messages.clear();

    emit modelChanged();
    emit sessionChanged();
    emit messagesChanged();
    return info.sessionId;
}

void DesktopSessionAdapter::sendUserMessage(const QString &prompt)
{
    const QString clean = prompt.trimmed();
    if (clean.isEmpty()) return;

    if (m_activeSessionId.isEmpty() && m_projectStore && !m_projectStore->projects().isEmpty()) {
        startNewTask(m_projectStore->activeProjectId());
    }

    stopStreaming();

    m_sessionLive = true;
    if (m_projectStore && !m_activeSessionId.isEmpty()) {
        const QString updatedTitle = m_projectStore->updateSessionMetadata(m_activeSessionId, true, clean);
        if (!updatedTitle.isEmpty()) {
            m_activeSessionTitle = updatedTitle;
        }
    }
    emit sessionChanged();

    const QString cwd = activeWorkingDir();
    QVariantMap userMsg{
        {QStringLiteral("kind"), QStringLiteral("turn.user")},
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("text"), clean},
        {QStringLiteral("projectPath"), cwd},
        {QStringLiteral("provider"), m_activeProvider},
    };
    if (!m_activeThreadId.isEmpty()) {
        userMsg.insert(QStringLiteral("threadId"), m_activeThreadId);
    }
    m_messages.append(userMsg);
    persistEvent(m_activeSessionId, userMsg);

    if (m_activeProvider != QLatin1String("codex")) {
        const QString displayName = (m_activeProvider == QLatin1String("claude"))
            ? QStringLiteral("Claude Code")
            : QStringLiteral("Antigravity");
        const QVariantMap noticeMsg{
            {QStringLiteral("kind"), QStringLiteral("turn.assistant.completed")},
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("traceIcon"), QStringLiteral("zap")},
            {QStringLiteral("traceText"), defaultModelForProvider(m_activeProvider)},
            {QStringLiteral("traceMs"), QStringLiteral("0 ms")},
            {QStringLiteral("projectPath"), cwd},
            {QStringLiteral("provider"), m_activeProvider},
            {QStringLiteral("text"),
             QStringLiteral("%1 驱动正在接入中。当前可切换 OpenAI Codex 会话，或在终端页签直接运行 CLI。")
                 .arg(displayName)},
        };
        m_messages.append(noticeMsg);
        persistEvent(m_activeSessionId, noticeMsg);
        m_sessionLive = false;
        if (m_projectStore && !m_activeSessionId.isEmpty()) {
            m_projectStore->updateSessionMetadata(m_activeSessionId, false);
        }
        emit sessionChanged();
        emit messagesChanged();
        return;
    }

    const QVariantMap replyMsg{
        {QStringLiteral("kind"), QStringLiteral("turn.assistant.completed")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("traceIcon"), QStringLiteral("zap")},
        {QStringLiteral("traceText"), QStringLiteral("codex app-server")},
        {QStringLiteral("traceMs"), QStringLiteral("0 ms")},
        {QStringLiteral("text"), QString()},
    };
    m_messages.append(replyMsg);
    emit messagesChanged();

    m_turnTimer.restart();
    ++m_turnGeneration;
    m_streamingSessionId = m_activeSessionId;
    m_streamingGeneration = m_turnGeneration;
    m_streaming = true;
    emit streamingChanged();
    m_codex->sendPrompt(toStdUtf8(cwd), toStdUtf8(m_activeThreadId), toStdUtf8(clean));
}

void DesktopSessionAdapter::stopStreaming()
{
    ++m_turnGeneration;
    if (!m_streaming) {
        m_streamingSessionId.clear();
        return;
    }

    if (m_codex) {
        m_codex->interruptTurn();
    }
    finalizeAssistantTurn(QString(), false, QString(), QString(), true);
    m_streaming = false;
    m_streamingSessionId.clear();
    emit streamingChanged();
}

QString DesktopSessionAdapter::activeWorkingDir() const
{
    if (m_projectStore && !m_projectStore->activeProjectPath().isEmpty()) {
        return m_projectStore->activeProjectPath();
    }
    return QDir::currentPath();
}

void DesktopSessionAdapter::persistEvent(const QString &sessionId, const QVariantMap &event)
{
    if (sessionId.isEmpty() || !m_sessionStore) return;
    m_sessionStore->appendEvent(sessionId, event);
}

bool DesktopSessionAdapter::isActiveStreamingTurn() const
{
    return m_streaming
        && m_streamingSessionId == m_activeSessionId
        && m_streamingGeneration == m_turnGeneration;
}

void DesktopSessionAdapter::finalizeAssistantTurn(const QString &errorMessage,
                                                  bool forceErrorKind,
                                                  const QString &traceIcon,
                                                  const QString &traceText,
                                                  bool pruneIfEmpty)
{
    if (m_messages.isEmpty()) {
        return;
    }

    QVariantMap last = m_messages.last().toMap();
    if (last.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) {
        return;
    }

    bool uiMutated = false;
    if (!errorMessage.isEmpty()) {
        const QString existing = last.value(QStringLiteral("text")).toString();
        if (!existing.contains(errorMessage)) {
            last.insert(QStringLiteral("text"),
                        existing.isEmpty() ? errorMessage
                                           : (existing + QStringLiteral("\n\n") + errorMessage));
            uiMutated = true;
        }
    }

    if (!traceIcon.isEmpty()) {
        last.insert(QStringLiteral("traceIcon"), traceIcon);
        uiMutated = true;
    }
    if (!traceText.isEmpty()) {
        last.insert(QStringLiteral("traceText"), traceText);
        uiMutated = true;
    }

    const QString finalText = last.value(QStringLiteral("text")).toString();
    if (pruneIfEmpty && finalText.trimmed().isEmpty()) {
        m_messages.removeLast();
        emit messagesChanged();
        return;
    }

    const bool isError = forceErrorKind || !errorMessage.isEmpty();
    last.insert(QStringLiteral("kind"),
                isError ? QStringLiteral("turn.error")
                        : QStringLiteral("turn.assistant.completed"));
    last.insert(QStringLiteral("projectPath"), activeWorkingDir());
    last.insert(QStringLiteral("provider"), m_activeProvider);
    if (!m_activeThreadId.isEmpty()) {
        last.insert(QStringLiteral("threadId"), m_activeThreadId);
    }
    if (m_turnTimer.isValid()) {
        last.insert(QStringLiteral("durationMs"), m_turnTimer.elapsed());
    }

    m_messages[m_messages.size() - 1] = last;
    if (uiMutated) {
        emit messagesChanged();
    }
    persistEvent(m_activeSessionId, last);
}

void DesktopSessionAdapter::wireCodexDriver()
{
    QPointer<DesktopSessionAdapter> self(this);

    m_codex->onTraceUpdated = [self](const std::string &icon,
                                     const std::string &text,
                                     const std::string &ms) {
        if (!self) return;
        const QString qIcon = fromStdUtf8(icon);
        const QString qText = fromStdUtf8(text);
        const QString qMs = fromStdUtf8(ms);
        QMetaObject::invokeMethod(self, [self, qIcon, qText, qMs]() {
            if (!self || !self->isActiveStreamingTurn()) return;
            if (self->m_messages.isEmpty()) return;
            QVariantMap last = self->m_messages.last().toMap();
            if (last.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;
            last.insert(QStringLiteral("traceIcon"), qIcon);
            last.insert(QStringLiteral("traceText"), qText);
            last.insert(QStringLiteral("traceMs"), qMs);
            self->m_messages[self->m_messages.size() - 1] = last;
            emit self->messagesChanged();
        }, Qt::QueuedConnection);
    };

    m_codex->onThreadOpened = [self](const std::string &threadId, const std::string &modelName) {
        if (!self) return;
        const QString qTid = fromStdUtf8(threadId);
        const QString qModel = fromStdUtf8(modelName);
        QMetaObject::invokeMethod(self, [self, qTid, qModel]() {
            if (!self || !self->isActiveStreamingTurn()) return;
            self->m_activeThreadId = qTid;
            if (!qModel.isEmpty()) {
                self->setActiveModel(QStringLiteral("codex · %1").arg(qModel));
            }
            self->persistEvent(self->m_activeSessionId, QVariantMap{
                {QStringLiteral("kind"), QStringLiteral("session.created")},
                {QStringLiteral("role"), QStringLiteral("system")},
                {QStringLiteral("text"), QString()},
                {QStringLiteral("projectPath"), self->activeWorkingDir()},
                {QStringLiteral("provider"), self->m_activeProvider},
                {QStringLiteral("threadId"), qTid},
            });
        }, Qt::QueuedConnection);
    };

    m_codex->onDeltaReceived = [self](const std::string &delta) {
        if (!self) return;
        const QString qDelta = fromStdUtf8(delta);
        QMetaObject::invokeMethod(self, [self, qDelta]() {
            if (!self || !self->isActiveStreamingTurn()) return;
            if (self->m_messages.isEmpty()) return;
            QVariantMap last = self->m_messages.last().toMap();
            if (last.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;
            last.insert(QStringLiteral("text"), last.value(QStringLiteral("text")).toString() + qDelta);
            self->m_messages[self->m_messages.size() - 1] = last;
            emit self->messagesChanged();
        }, Qt::QueuedConnection);
    };

    m_codex->onTurnCompleted = [self](const std::string &, const std::string &errorDetail) {
        if (!self) return;
        const QString qErr = fromStdUtf8(errorDetail);
        QMetaObject::invokeMethod(self, [self, qErr]() {
            if (!self || !self->isActiveStreamingTurn()) return;
            self->finalizeAssistantTurn(qErr, !qErr.isEmpty());
            self->m_streaming = false;
            self->m_streamingSessionId.clear();
            emit self->streamingChanged();
        }, Qt::QueuedConnection);
    };

    m_codex->onErrorOccurred = [self](const std::string &msg) {
        if (!self) return;
        const QString qMsg = fromStdUtf8(msg);
        QMetaObject::invokeMethod(self, [self, qMsg]() {
            if (!self || !self->isActiveStreamingTurn()) return;
            self->finalizeAssistantTurn(qMsg,
                                        true,
                                        QStringLiteral("zap"),
                                        QStringLiteral("codex app-server error"));
            self->m_streaming = false;
            self->m_streamingSessionId.clear();
            emit self->streamingChanged();
        }, Qt::QueuedConnection);
    };

    m_codex->onProcessStopped = [self]() {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self]() {
            if (!self) return;
            const QString prevSessionId = !self->m_streamingSessionId.isEmpty()
                ? self->m_streamingSessionId
                : self->m_activeSessionId;
            const bool wasStreaming = self->m_streaming;
            if (wasStreaming) {
                if (self->isActiveStreamingTurn()) {
                    self->finalizeAssistantTurn(QString(), false, QString(), QString(), true);
                }
                self->m_streaming = false;
                self->m_streamingSessionId.clear();
                emit self->streamingChanged();
            }

            const bool wasLive = self->m_sessionLive;
            if (wasStreaming || wasLive) {
                self->m_sessionLive = false;
                if (self->m_projectStore && !prevSessionId.isEmpty()) {
                    self->m_projectStore->updateSessionMetadata(prevSessionId, false);
                }
                if (wasLive) {
                    emit self->sessionChanged();
                }
            }
        }, Qt::QueuedConnection);
    };
}
