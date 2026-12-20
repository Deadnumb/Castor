#include "app/bridge/desktop_session_adapter.h"
#include "app/bridge/desktop_session_helpers.h"

#include "core/storage/project_store.h"
#include "core/storage/session_store.h"
#include "runtime/drivers/codex_driver.h"

#include <QDir>
#include <QMetaObject>
#include <QPointer>
#include <algorithm>
#include <limits>
#include <string>

namespace {

using namespace castor::desktop_session;

constexpr int kStreamFlushIntervalMs = 60;
constexpr int kHeavyTailReflowIntervalMs = 200;
constexpr int kLiveElapsedTickMs = 500;

} // namespace

DesktopSessionAdapter::DesktopSessionAdapter(ProjectStore *projectStore,
                                             SessionStore *sessionStore,
                                             QObject *parent)
    : QObject(parent)
    , m_projectStore(projectStore)
    , m_sessionStore(sessionStore)
    , m_codex(std::make_unique<CodexDriver>())
    , m_messageModel(this)
{
    m_streamFlushTimer.setSingleShot(true);
    m_streamFlushTimer.setInterval(kStreamFlushIntervalMs);
    connect(&m_streamFlushTimer, &QTimer::timeout, this, [this]() {
        flushPendingStream(false);
    });

    m_elapsedTicker.setSingleShot(false);
    m_elapsedTicker.setInterval(kLiveElapsedTickMs);
    connect(&m_elapsedTicker, &QTimer::timeout, this, [this]() {
        if (!m_streaming || !m_turnTimer.isValid()) return;
        m_messageModel.updateLiveDuration(formatLiveWholeSeconds(m_turnTimer.elapsed()));
    });

    wireCodexDriver();
}

DesktopSessionAdapter::~DesktopSessionAdapter()
{
    stopLiveElapsedTicker();
    m_streamFlushTimer.stop();
    if (m_codex) {
        m_codex->stop();
    }
}

QString DesktopSessionAdapter::messageTextAt(int row) const
{
    return m_messageModel.messageAt(row).value(QStringLiteral("text")).toString();
}

void DesktopSessionAdapter::setRenderContext(bool darkMode, const QString &baseDir)
{
    m_messageModel.setRenderContext(darkMode, baseDir);
}

void DesktopSessionAdapter::setApprovalPolicy(const QString &policy)
{
    if (m_codex) {
        m_codex->setApprovalPolicy(toStdUtf8(policy));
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
    if (m_activeModelDisplayName.isEmpty() || m_activeModelDisplayName == QLatin1String("codex app-server")) {
        m_activeModelDisplayName = model;
    }
    emit modelChanged();
}

void DesktopSessionAdapter::setActiveEffort(const QString &effort)
{
    const QString norm = effort.trimmed().toLower();
    if (norm.isEmpty() || m_activeEffort == norm) return;
    if (!m_activeModelEfforts.isEmpty() && !m_activeModelEfforts.contains(norm)) return;
    m_activeEffort = norm;
    emit modelChanged();
}

void DesktopSessionAdapter::applyModelConfig(const QString &providerId,
                                             const QString &modelId,
                                             const QString &modelLabel,
                                             const QString &effort,
                                             const QStringList &efforts,
                                             int contextLimitTokens)
{
    const QString nextProvider = normalizeProviderName(providerId.isEmpty() ? modelId : providerId);
    const QString nextModel = modelId.trimmed().isEmpty() ? defaultModelForProvider(nextProvider) : modelId.trimmed();
    const QString nextLabel = modelLabel.trimmed().isEmpty() ? nextModel : modelLabel.trimmed();
    const QStringList nextEfforts = efforts;
    QString nextEffort = effort.trimmed().toLower();
    if (!nextEfforts.isEmpty() && !nextEfforts.contains(nextEffort)) {
        nextEffort = nextEfforts.contains(QStringLiteral("high"))
            ? QStringLiteral("high")
            : nextEfforts.first();
    } else if (nextEfforts.isEmpty()) {
        nextEffort.clear();
    }
    const int nextCtx = contextLimitTokens > 0 ? contextLimitTokens : 200000;

    const bool providerChanged = (m_activeProvider != nextProvider);
    const bool modelMutated = providerChanged
        || m_activeModel != nextModel
        || m_activeModelDisplayName != nextLabel
        || m_activeEffort != nextEffort
        || m_activeModelEfforts != nextEfforts
        || m_activeContextLimitTokens != nextCtx;

    m_activeProvider = nextProvider;
    m_activeModel = nextModel;
    m_activeModelDisplayName = nextLabel;
    m_activeEffort = nextEffort;
    m_activeModelEfforts = nextEfforts;
    m_activeContextLimitTokens = nextCtx;

    if (m_projectStore && !m_activeSessionId.isEmpty()) {
        m_projectStore->setSessionVendor(m_activeSessionId, m_activeProvider);
    }
    if (providerChanged) emit sessionChanged();
    if (modelMutated) emit modelChanged();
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
    m_activeWorktreePath = info.worktreePath;
    m_sessionLive = info.live;

    if (m_projectStore->activeProjectId() != info.projectId) {
        m_projectStore->selectProject(info.projectId);
    }
    m_projectStore->setActiveSessionId(sessionId, true);

    m_activeThreadId.clear();
    resetTokenUsage();
    QVariantList loadedMsgs;
    QString resolvedProvider = normalizeProviderName(info.vendor);
    if (m_sessionStore) {
        const SessionTranscript transcript = m_sessionStore->loadTranscript(sessionId);
        loadedMsgs = transcript.messages;
        m_activeThreadId = transcript.threadId;
        if (!transcript.provider.isEmpty()) {
            resolvedProvider = normalizeProviderName(transcript.provider);
        }
    }
    m_messageModel.resetFromMessages(loadedMsgs);

    const bool keepSelectedModel = (resolvedProvider == m_activeProvider)
        && !m_activeModel.isEmpty()
        && m_activeModel != QLatin1String("codex app-server");
    const QString nextModel = keepSelectedModel ? m_activeModel : defaultModelForProvider(resolvedProvider);
    const bool modelMutated = (m_activeModel != nextModel) || (m_activeProvider != resolvedProvider);
    m_activeProvider = resolvedProvider;
    m_activeModel = nextModel;
    if (!keepSelectedModel) {
        m_activeModelDisplayName = nextModel;
    }

    if (modelMutated) emit modelChanged();
    emit messagesChanged();
    emit sessionChanged();
    return true;
}

QString DesktopSessionAdapter::startNewTask(const QString &projectId,
                                            const QString &provider,
                                            const QString &worktreeName,
                                            const QString &worktreePath)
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
    resetTokenUsage();

    const QString normProvider = provider.trimmed().isEmpty()
        ? m_activeProvider
        : normalizeProviderName(provider);
    const ProjectSessionInfo info = m_projectStore->createSession(projectId, normProvider, worktreeName, worktreePath);
    if (!info.found) {
        if (wasStreaming && m_sessionLive) {
            m_sessionLive = false;
            emit sessionChanged();
        }
        return QString();
    }

    m_activeSessionId = info.sessionId;
    m_activeSessionTitle = info.title;
    m_activeWorktreePath = info.worktreePath;
    const bool keepSelectedModel = (normProvider == m_activeProvider)
        && !m_activeModel.isEmpty()
        && m_activeModel != QLatin1String("codex app-server");
    m_activeProvider = normProvider;
    if (!keepSelectedModel) {
        m_activeModel = defaultModelForProvider(normProvider);
        m_activeModelDisplayName = m_activeModel;
    }
    m_sessionLive = false;
    m_messageModel.clear();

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
    m_messageModel.appendMessage(userMsg, false);
    persistEvent(m_activeSessionId, userMsg);

    if (m_activeProvider != QLatin1String("codex")) {
        const QString displayName = providerDisplayName(m_activeProvider);
        const QVariantMap noticeMsg{
            {QStringLiteral("kind"), QStringLiteral("turn.assistant.completed")},
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("traceIcon"), QStringLiteral("zap")},
            {QStringLiteral("traceText"), activeModelDisplayName()},
            {QStringLiteral("traceDuration"), QString()},
            {QStringLiteral("projectPath"), cwd},
            {QStringLiteral("provider"), m_activeProvider},
            {QStringLiteral("text"),
             QStringLiteral("%1 驱动正在接入中。当前可切换 OpenAI Codex 会话，或在终端页签直接运行 CLI。")
                 .arg(displayName)},
        };
        m_messageModel.appendMessage(noticeMsg, false);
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
        {QStringLiteral("traceIcon"), QStringLiteral("brain")},
        {QStringLiteral("traceText"), QStringLiteral("codex app-server")},
        {QStringLiteral("traceDuration"), QStringLiteral("0s")},
        {QStringLiteral("text"), QString()},
    };
    m_messageModel.appendMessage(replyMsg, true);
    emit messagesChanged();

    clearPendingStream();
    m_turnTimer.restart();
    m_heavyTailTimer.restart();
    ++m_turnGeneration;
    m_streamingSessionId = m_activeSessionId;
    m_streamingGeneration = m_turnGeneration;
    m_streaming = true;
    startLiveElapsedTicker();
    emit streamingChanged();
    m_codex->sendPrompt(toStdUtf8(cwd), toStdUtf8(m_activeThreadId), toStdUtf8(clean));
}

void DesktopSessionAdapter::stopStreaming()
{
    ++m_turnGeneration;
    stopLiveElapsedTicker();
    m_streamFlushTimer.stop();
    if (!m_streaming) {
        clearPendingStream();
        m_streamingSessionId.clear();
        return;
    }

    flushPendingStream(true);
    if (m_codex) {
        m_codex->interruptTurn();
    }
    finalizeAssistantTurn(QString(), false, QString(), QString(), true);
    m_streaming = false;
    m_streamingSessionId.clear();
    emit streamingChanged();
}

void DesktopSessionAdapter::injectSyntheticStreamTurnForTesting(const QString &prompt,
                                                                const QString &ndjsonLines)
{
    stopStreaming();
    const QString cwd = activeWorkingDir();
    QVariantMap userMsg{
        {QStringLiteral("kind"), QStringLiteral("turn.user")},
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("text"), prompt},
        {QStringLiteral("projectPath"), cwd},
        {QStringLiteral("provider"), QStringLiteral("codex")},
    };
    m_messageModel.appendMessage(userMsg, false);

    QVariantMap replyMsg{
        {QStringLiteral("kind"), QStringLiteral("turn.assistant.completed")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("traceIcon"), QStringLiteral("brain")},
        {QStringLiteral("traceText"), QStringLiteral("codex app-server")},
        {QStringLiteral("traceDuration"), QStringLiteral("0s")},
        {QStringLiteral("text"), QString()},
    };
    m_messageModel.appendMessage(replyMsg, true);

    clearPendingStream();
    m_turnTimer.restart();
    m_heavyTailTimer.restart();
    ++m_turnGeneration;
    m_streamingSessionId = m_activeSessionId;
    m_streamingGeneration = m_turnGeneration;
    m_streaming = true;
    startLiveElapsedTicker();
    emit streamingChanged();

    // Feed through the real CodexDriver parser using a synthetic mock turn.
    auto testDriver = std::make_unique<CodexDriver>([](std::string_view) { return true; });
    testDriver->onTraceUpdated = m_codex->onTraceUpdated;
    testDriver->onDeltaReceived = m_codex->onDeltaReceived;
    testDriver->onReasoningDelta = m_codex->onReasoningDelta;
    testDriver->onToolCallUpdated = m_codex->onToolCallUpdated;
    testDriver->onNoticeEmitted = m_codex->onNoticeEmitted;
    testDriver->onTokenUsageUpdated = m_codex->onTokenUsageUpdated;
    testDriver->onTurnCompleted = m_codex->onTurnCompleted;
    testDriver->sendPrompt(toStdUtf8(cwd), "", toStdUtf8(prompt));
    testDriver->feedOutputForTesting(
        "{\"id\":1,\"result\":{}}\n"
        "{\"id\":2,\"result\":{\"thread\":{\"id\":\"thr-stress\"},\"model\":\"glm-5.3-flash\"}}\n"
        "{\"id\":3,\"result\":{\"turn\":{\"id\":\"turn-stress\"}}}\n"
        "{\"method\":\"turn/started\",\"params\":{\"turn\":{\"id\":\"turn-stress\"}}}\n");
    const std::string utf8 = toStdUtf8(ndjsonLines);
    testDriver->feedOutputForTesting(utf8);
    flushPendingStream(true);
}

QString DesktopSessionAdapter::activeWorkingDir() const
{
    if (!m_activeWorktreePath.isEmpty() && QDir(m_activeWorktreePath).exists()) {
        return m_activeWorktreePath;
    }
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

void DesktopSessionAdapter::clearPendingStream()
{
    std::lock_guard<std::mutex> lock(m_pendingMutex);
    m_pendingDelta.clear();
    m_pendingReasoning.clear();
    m_pendingTools.clear();
    m_pendingNotices.clear();
    m_pendingTraceIcon.clear();
    m_pendingTraceText.clear();
    m_pendingTraceDuration.clear();
    m_hasPendingTrace = false;
    m_flushWakePosted.store(false, std::memory_order_release);
}

void DesktopSessionAdapter::resetTokenUsage()
{
    m_contextUsedTokens = 0;
    m_contextWindowTokens = 0;
    m_hasExactTokenUsage = false;
    m_lastInputTokens = 0;
    m_lastOutputTokens = 0;
    m_lastCachedInputTokens = 0;
    m_lastReasoningOutputTokens = 0;
    m_lastTotalTokens = 0;
}

void DesktopSessionAdapter::startLiveElapsedTicker()
{
    if (!m_elapsedTicker.isActive()) {
        m_elapsedTicker.start();
    }
}

void DesktopSessionAdapter::stopLiveElapsedTicker()
{
    if (m_elapsedTicker.isActive()) {
        m_elapsedTicker.stop();
    }
}

void DesktopSessionAdapter::scheduleStreamFlushFromWorker()
{
    if (m_flushWakePosted.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    QPointer<DesktopSessionAdapter> self(this);
    QMetaObject::invokeMethod(this, [self]() {
        if (self) self->armStreamFlushTimer();
    }, Qt::QueuedConnection);
}

void DesktopSessionAdapter::armStreamFlushTimer()
{
    m_flushWakePosted.store(false, std::memory_order_release);
    if (!isActiveStreamingTurn()) return;
    if (!m_streamFlushTimer.isActive()) {
        m_streamFlushTimer.start();
    }
}

void DesktopSessionAdapter::flushPendingStream(bool forceAll)
{
    QString delta;
    QString reasoning;
    QVariantList tools;
    QVariantList notices;
    QString tIcon;
    QString tText;
    QString tDur;
    bool hasTrace = false;
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        delta.swap(m_pendingDelta);
        reasoning.swap(m_pendingReasoning);
        tools.swap(m_pendingTools);
        notices.swap(m_pendingNotices);
        if (m_hasPendingTrace) {
            tIcon.swap(m_pendingTraceIcon);
            tText.swap(m_pendingTraceText);
            tDur.swap(m_pendingTraceDuration);
            m_hasPendingTrace = false;
            hasTrace = true;
        }
    }

    if (!isActiveStreamingTurn()) return;

    bool mutated = false;
    if (hasTrace) {
        m_messageModel.updateTrace(tIcon, tText, tDur);
        mutated = true;
    }
    if (!reasoning.isEmpty()) {
        m_messageModel.appendReasoningDelta(reasoning);
        mutated = true;
    }
    for (const QVariant &tv : tools) {
        m_messageModel.upsertToolCall(tv.toMap());
        mutated = true;
    }
    for (const QVariant &nv : notices) {
        m_messageModel.appendNotice(nv.toMap());
        mutated = true;
    }
    if (!delta.isEmpty()) {
        const bool allowHeavy = forceAll || !m_heavyTailTimer.isValid()
            || m_heavyTailTimer.elapsed() >= kHeavyTailReflowIntervalMs;
        if (allowHeavy) {
            m_heavyTailTimer.restart();
        }
        m_messageModel.appendAssistantDelta(delta, allowHeavy);
        mutated = true;
    }
    if (mutated) {
        emit streamMetricsChanged();
    }
}

void DesktopSessionAdapter::finalizeAssistantTurn(const QString &errorMessage,
                                                  bool forceErrorKind,
                                                  const QString &traceIcon,
                                                  const QString &traceText,
                                                  bool pruneIfEmpty)
{
    stopLiveElapsedTicker();
    m_streamFlushTimer.stop();
    if (m_messageModel.count() == 0) return;

    QVariantMap last = m_messageModel.messageAt(m_messageModel.count() - 1);
    if (last.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;

    if (!errorMessage.isEmpty()) {
        const QString existing = last.value(QStringLiteral("text")).toString();
        if (!existing.contains(errorMessage)) {
            last.insert(QStringLiteral("text"),
                        existing.isEmpty() ? errorMessage
                                           : (existing + QStringLiteral("\n\n") + errorMessage));
        }
    }
    if (!traceIcon.isEmpty()) last.insert(QStringLiteral("traceIcon"), traceIcon);
    if (!traceText.isEmpty()) last.insert(QStringLiteral("traceText"), traceText);

    const QString finalText = last.value(QStringLiteral("text")).toString();
    const QVariantList finalTools = last.value(QStringLiteral("toolCalls")).toList();
    const QVariantList finalNotices = last.value(QStringLiteral("notices")).toList();
    if (pruneIfEmpty && finalText.trimmed().isEmpty() && finalTools.isEmpty() && finalNotices.isEmpty()) {
        m_messageModel.removeLastMessage();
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
        const qint64 elapsedMs = m_turnTimer.elapsed();
        const QString durText = ChatMessageModel::formatDurationSeconds(elapsedMs);
        last.insert(QStringLiteral("durationMs"), elapsedMs);
        last.insert(QStringLiteral("traceDuration"), durText);
        last.insert(QStringLiteral("traceMs"), durText);
    }

    m_messageModel.finalizeStreamingRow(last);
    emit messagesChanged();
    persistEvent(m_activeSessionId, last);
}

void DesktopSessionAdapter::wireCodexDriver()
{
    QPointer<DesktopSessionAdapter> self(this);

    m_codex->onTraceUpdated = [self](const std::string &icon,
                                     const std::string &text,
                                     const std::string &dur) {
        if (!self) return;
        {
            std::lock_guard<std::mutex> lock(self->m_pendingMutex);
            self->m_pendingTraceIcon = fromStdUtf8(icon);
            self->m_pendingTraceText = fromStdUtf8(text);
            self->m_pendingTraceDuration = fromStdUtf8(dur);
            self->m_hasPendingTrace = true;
        }
        self->scheduleStreamFlushFromWorker();
    };

    m_codex->onThreadOpened = [self](const std::string &threadId, const std::string &modelName) {
        if (!self) return;
        const QString qTid = fromStdUtf8(threadId);
        const QString qModel = fromStdUtf8(modelName);
        QMetaObject::invokeMethod(self, [self, qTid, qModel]() {
            if (!self || !self->isActiveStreamingTurn()) return;
            self->m_activeThreadId = qTid;
            if (!qModel.isEmpty()
                && (self->m_activeModel.isEmpty()
                    || self->m_activeModel == QLatin1String("codex app-server"))) {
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
        if (!self || delta.empty()) return;
        {
            std::lock_guard<std::mutex> lock(self->m_pendingMutex);
            self->m_pendingDelta.append(fromStdUtf8(delta));
        }
        self->scheduleStreamFlushFromWorker();
    };

    m_codex->onReasoningDelta = [self](const std::string &delta) {
        if (!self || delta.empty()) return;
        {
            std::lock_guard<std::mutex> lock(self->m_pendingMutex);
            self->m_pendingReasoning.append(fromStdUtf8(delta));
        }
        self->scheduleStreamFlushFromWorker();
    };

    m_codex->onToolCallUpdated = [self](const CodexDriver::ToolCallEvent &ev) {
        if (!self) return;
        {
            std::lock_guard<std::mutex> lock(self->m_pendingMutex);
            const QVariantMap vm = toolEventToVariantMap(ev);
            // Coalesce consecutive output deltas for the same tool call in-place.
            if (vm.contains(QStringLiteral("outputDelta")) && !self->m_pendingTools.isEmpty()) {
                QVariantMap last = self->m_pendingTools.last().toMap();
                if (last.value(QStringLiteral("id")) == vm.value(QStringLiteral("id"))
                    && last.contains(QStringLiteral("outputDelta"))) {
                    QString merged = last.value(QStringLiteral("outputDelta")).toString()
                        + vm.value(QStringLiteral("outputDelta")).toString();
                    if (merged.size() > 16384) merged = merged.right(16384);
                    last.insert(QStringLiteral("outputDelta"), merged);
                    self->m_pendingTools[self->m_pendingTools.size() - 1] = last;
                } else {
                    self->m_pendingTools.append(vm);
                }
            } else {
                self->m_pendingTools.append(vm);
            }
        }
        self->scheduleStreamFlushFromWorker();
    };

    m_codex->onNoticeEmitted = [self](const CodexDriver::NoticeEvent &ev) {
        if (!self || ev.text.empty()) return;
        {
            std::lock_guard<std::mutex> lock(self->m_pendingMutex);
            self->m_pendingNotices.append(noticeEventToVariantMap(ev));
        }
        self->scheduleStreamFlushFromWorker();
    };

    m_codex->onTokenUsageUpdated = [self](std::int64_t inputTokens,
                                          std::int64_t outputTokens,
                                          std::int64_t cachedInputTokens,
                                          std::int64_t reasoningOutputTokens,
                                          std::int64_t totalTokens,
                                          std::int64_t modelContextWindow) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, inputTokens, outputTokens, cachedInputTokens,
                                         reasoningOutputTokens, totalTokens, modelContextWindow]() {
            if (!self) return;
            self->m_lastInputTokens = inputTokens;
            self->m_lastOutputTokens = outputTokens;
            self->m_lastCachedInputTokens = cachedInputTokens;
            self->m_lastReasoningOutputTokens = reasoningOutputTokens;
            const qint64 effectiveTotal = totalTokens > 0 ? totalTokens : (inputTokens + outputTokens);
            self->m_lastTotalTokens = effectiveTotal;
            self->m_hasExactTokenUsage = (effectiveTotal > 0 || modelContextWindow > 0);
            self->m_contextUsedTokens = static_cast<int>(
                std::clamp<qint64>(effectiveTotal, 0, std::numeric_limits<int>::max()));
            if (modelContextWindow > 0) {
                const int clampedWin = static_cast<int>(
                    std::clamp<qint64>(modelContextWindow, 1, std::numeric_limits<int>::max()));
                self->m_contextWindowTokens = clampedWin;
                self->m_activeContextLimitTokens = clampedWin;
            }
            emit self->tokenUsageUpdated(inputTokens, outputTokens, cachedInputTokens,
                                         reasoningOutputTokens, effectiveTotal, modelContextWindow);
            emit self->streamMetricsChanged();
        }, Qt::QueuedConnection);
    };

    m_codex->onTurnCompleted = [self](const std::string &, const std::string &errorDetail) {
        if (!self) return;
        const QString qErr = fromStdUtf8(errorDetail);
        QMetaObject::invokeMethod(self, [self, qErr]() {
            if (!self || !self->isActiveStreamingTurn()) return;
            self->flushPendingStream(true);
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
            self->flushPendingStream(true);
            self->finalizeAssistantTurn(qMsg, true, QStringLiteral("zap"), QStringLiteral("codex app-server error"));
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
                    self->flushPendingStream(true);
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
                if (wasLive) emit self->sessionChanged();
            }
        }, Qt::QueuedConnection);
    };
}
