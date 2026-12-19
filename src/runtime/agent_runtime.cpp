#include "agent_runtime.h"

#include "runtime/drivers/codex_driver.h"
#include "core/storage/project_store.h"
#include "core/storage/session_store.h"

#include <QDir>

namespace {

QString normalizeProviderName(const QString &raw)
{
    const QString s = raw.trimmed().toLower();
    if (s.contains(QLatin1String("claude")) || s.contains(QLatin1String("anthropic"))) {
        return QStringLiteral("claude");
    }
    if (s.contains(QLatin1String("gemini")) || s.contains(QLatin1String("google"))) {
        return QStringLiteral("gemini");
    }
    return QStringLiteral("codex");
}

QString defaultModelForProvider(const QString &provider)
{
    if (provider == QLatin1String("claude")) {
        return QStringLiteral("claude code");
    }
    if (provider == QLatin1String("gemini")) {
        return QStringLiteral("gemini cli");
    }
    return QStringLiteral("codex app-server");
}

} // namespace

AgentRuntime::AgentRuntime(ProjectStore *projectStore,
                           SessionStore *sessionStore,
                           QObject *parent)
    : QObject(parent)
    , m_projectStore(projectStore)
    , m_sessionStore(sessionStore)
    , m_codex(std::make_unique<CodexDriver>())
{
    wireCodexDriver();
}

AgentRuntime::~AgentRuntime()
{
    if (m_codex) {
        m_codex->stop();
    }
}

QVariantMap AgentRuntime::statusSnapshot() const
{
    return QVariantMap{
        {QStringLiteral("activeProjectId"), m_projectStore ? m_projectStore->activeProjectId() : QString()},
        {QStringLiteral("activeProjectPath"), activeWorkingDir()},
        {QStringLiteral("activeSessionId"), m_activeSessionId},
        {QStringLiteral("activeSessionTitle"), m_activeSessionTitle},
        {QStringLiteral("activeThreadId"), m_activeThreadId},
        {QStringLiteral("activeProvider"), m_activeProvider},
        {QStringLiteral("activeModel"), m_activeModel},
        {QStringLiteral("sessionLive"), m_sessionLive},
        {QStringLiteral("streaming"), m_streaming},
        {QStringLiteral("messageCount"), static_cast<int>(m_messages.size())},
    };
}

void AgentRuntime::restoreActiveSession()
{
    if (!m_projectStore) return;
    const QString savedSessionId = m_projectStore->activeSessionId();
    if (!savedSessionId.isEmpty()) {
        selectSession(savedSessionId);
    }
}

void AgentRuntime::setActiveModel(const QString &model)
{
    if (m_activeModel == model) return;
    m_activeModel = model;
    emit modelChanged();
}

bool AgentRuntime::selectSession(const QString &sessionId)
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

QString AgentRuntime::startNewTask(const QString &projectId, const QString &provider)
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

void AgentRuntime::sendUserMessage(const QString &prompt)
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
            : QStringLiteral("Gemini CLI");
        const QVariantMap noticeMsg{
            {QStringLiteral("kind"), QStringLiteral("turn.assistant.completed")},
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("traceIcon"), QStringLiteral("zap")},
            {QStringLiteral("traceText"), defaultModelForProvider(m_activeProvider)},
            {QStringLiteral("traceMs"), QStringLiteral("0 ms")},
            {QStringLiteral("projectPath"), cwd},
            {QStringLiteral("provider"), m_activeProvider},
            {QStringLiteral("text"),
             QStringLiteral("%1 驱动正在接入中。当前可切换 OpenAI Codex 会话，或在终端页签直接运行 CLI。").arg(displayName)},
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
    m_codex->sendPrompt(cwd, m_activeThreadId, clean);
}

void AgentRuntime::stopStreaming()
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

QString AgentRuntime::activeWorkingDir() const
{
    if (m_projectStore && !m_projectStore->activeProjectPath().isEmpty()) {
        return m_projectStore->activeProjectPath();
    }
    return QDir::currentPath();
}

void AgentRuntime::persistEvent(const QString &sessionId, const QVariantMap &event)
{
    if (sessionId.isEmpty()) return;
    if (m_sessionStore) {
        m_sessionStore->appendEvent(sessionId, event);
    }
    emit eventEmitted(sessionId, event);
}

bool AgentRuntime::isActiveStreamingTurn() const
{
    return m_streaming
        && m_streamingSessionId == m_activeSessionId
        && m_streamingGeneration == m_turnGeneration;
}

void AgentRuntime::finalizeAssistantTurn(const QString &errorMessage,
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

void AgentRuntime::wireCodexDriver()
{
    connect(m_codex.get(), &CodexDriver::traceUpdated, this,
            [this](const QString &icon, const QString &text, const QString &ms) {
                if (!isActiveStreamingTurn()) return;
                if (!m_messages.isEmpty()) {
                    QVariantMap last = m_messages.last().toMap();
                    if (last.value(QStringLiteral("role")).toString() == QLatin1String("assistant")) {
                        last.insert(QStringLiteral("traceIcon"), icon);
                        last.insert(QStringLiteral("traceText"), text);
                        last.insert(QStringLiteral("traceMs"), ms);
                        m_messages[m_messages.size() - 1] = last;
                        emit messagesChanged();
                    }
                }
                emit traceEmitted(m_activeSessionId, icon, text, ms);
            });

    connect(m_codex.get(), &CodexDriver::threadOpened, this,
            [this](const QString &threadId, const QString &modelName) {
                if (!isActiveStreamingTurn()) return;
                m_activeThreadId = threadId;
                if (!modelName.isEmpty()) {
                    setActiveModel(QStringLiteral("codex · %1").arg(modelName));
                }
                persistEvent(m_activeSessionId, QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("session.created")},
                    {QStringLiteral("role"), QStringLiteral("system")},
                    {QStringLiteral("text"), QString()},
                    {QStringLiteral("projectPath"), activeWorkingDir()},
                    {QStringLiteral("provider"), m_activeProvider},
                    {QStringLiteral("threadId"), threadId},
                });
            });

    connect(m_codex.get(), &CodexDriver::deltaReceived, this, [this](const QString &delta) {
        if (!isActiveStreamingTurn()) return;
        if (m_messages.isEmpty()) return;
        QVariantMap last = m_messages.last().toMap();
        if (last.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;
        last.insert(QStringLiteral("text"), last.value(QStringLiteral("text")).toString() + delta);
        m_messages[m_messages.size() - 1] = last;
        emit messagesChanged();
        emit deltaEmitted(m_activeSessionId, delta);
    });

    connect(m_codex.get(), &CodexDriver::turnCompleted, this,
            [this](const QString &, const QString &errorDetail) {
                if (!isActiveStreamingTurn()) return;
                finalizeAssistantTurn(errorDetail, !errorDetail.isEmpty());
                m_streaming = false;
                m_streamingSessionId.clear();
                emit streamingChanged();
            });

    connect(m_codex.get(), &CodexDriver::errorOccurred, this, [this](const QString &msg) {
        if (!isActiveStreamingTurn()) return;
        finalizeAssistantTurn(msg,
                              true,
                              QStringLiteral("zap"),
                              QStringLiteral("codex app-server error"));
        m_streaming = false;
        m_streamingSessionId.clear();
        emit streamingChanged();
    });

    connect(m_codex.get(), &CodexDriver::processStopped, this, [this]() {
        const QString prevSessionId = !m_streamingSessionId.isEmpty() ? m_streamingSessionId : m_activeSessionId;
        const bool wasStreaming = m_streaming;
        if (wasStreaming) {
            if (isActiveStreamingTurn()) {
                finalizeAssistantTurn(QString(), false, QString(), QString(), true);
            }
            m_streaming = false;
            m_streamingSessionId.clear();
            emit streamingChanged();
        }

        const bool wasLive = m_sessionLive;
        if (wasStreaming || wasLive) {
            m_sessionLive = false;
            if (m_projectStore && !prevSessionId.isEmpty()) {
                m_projectStore->updateSessionMetadata(prevSessionId, false);
            }
            if (wasLive) {
                emit sessionChanged();
            }
        }
    });
}
