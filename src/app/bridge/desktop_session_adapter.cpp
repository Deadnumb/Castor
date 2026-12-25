#include "app/bridge/desktop_session_adapter.h"
#include "app/bridge/desktop_session_helpers.h"

#include "core/storage/project_store.h"
#include "core/storage/session_store.h"
#include "runtime/drivers/claude_driver.h"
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
constexpr QLatin1String kProviderCodex("codex");
constexpr QLatin1String kProviderClaude("claude");

template <typename ToolEvent>
QVariantMap genericToolEventToMap(const ToolEvent &ev)
{
    QVariantMap m{{QStringLiteral("id"), fromStdUtf8(ev.id)}};
    if (!ev.kind.empty()) m.insert(QStringLiteral("kind"), fromStdUtf8(ev.kind));
    if (!ev.title.empty()) m.insert(QStringLiteral("title"), fromStdUtf8(ev.title));
    if (!ev.detail.empty()) m.insert(QStringLiteral("detail"), fromStdUtf8(ev.detail));
    if (!ev.output.empty()) m.insert(QStringLiteral("output"), fromStdUtf8(ev.output));
    if (!ev.outputDelta.empty()) m.insert(QStringLiteral("outputDelta"), fromStdUtf8(ev.outputDelta));
    if (!ev.status.empty()) m.insert(QStringLiteral("status"), fromStdUtf8(ev.status));
    if (!ev.durationText.empty()) m.insert(QStringLiteral("durationText"), fromStdUtf8(ev.durationText));
    if (ev.hasExitCode) m.insert(QStringLiteral("exitCode"), ev.exitCode);
    return m;
}

template <typename NoticeEvent>
QVariantMap genericNoticeEventToMap(const NoticeEvent &ev)
{
    QVariantMap m{
        {QStringLiteral("severity"), fromStdUtf8(ev.severity.empty() ? std::string("info") : ev.severity)},
        {QStringLiteral("text"), fromStdUtf8(ev.text)},
    };
    if (ev.willRetry) m.insert(QStringLiteral("willRetry"), true);
    return m;
}
} // namespace

DesktopSessionAdapter::DesktopSessionAdapter(ProjectStore *projectStore,
                                             SessionStore *sessionStore,
                                             QObject *parent)
    : QObject(parent), m_projectStore(projectStore), m_sessionStore(sessionStore)
    , m_codex(std::make_unique<CodexDriver>()), m_claude(std::make_unique<ClaudeDriver>())
    , m_messageModel(this)
{
    m_streamFlushTimer.setSingleShot(true);
    m_streamFlushTimer.setInterval(kStreamFlushIntervalMs);
    connect(&m_streamFlushTimer, &QTimer::timeout, this, [this]() { flushPendingStream(false); });
    m_elapsedTicker.setSingleShot(false);
    m_elapsedTicker.setInterval(kLiveElapsedTickMs);
    connect(&m_elapsedTicker, &QTimer::timeout, this, [this]() {
        if (m_streaming && m_turnTimer.isValid())
            m_messageModel.updateLiveDuration(formatLiveWholeSeconds(m_turnTimer.elapsed()));
    });
    wireCodexDriver();
    wireClaudeDriver();
}

DesktopSessionAdapter::~DesktopSessionAdapter()
{
    stopLiveElapsedTicker();
    m_streamFlushTimer.stop();
    if (m_codex) m_codex->stop();
    if (m_claude) m_claude->stop();
}

QString DesktopSessionAdapter::messageTextAt(int row) const
{
    return m_messageModel.messageAt(row).value(QStringLiteral("text")).toString();
}
void DesktopSessionAdapter::setRenderContext(bool darkMode, const QString &baseDir)
{
    m_messageModel.setRenderContext(darkMode, baseDir);
}
void DesktopSessionAdapter::refreshMarkdownStyle() { m_messageModel.refreshMarkdownStyle(); }
void DesktopSessionAdapter::setApprovalPolicy(const QString &policy)
{
    const std::string utf8 = toStdUtf8(policy);
    if (m_codex) m_codex->setApprovalPolicy(utf8);
    if (m_claude) m_claude->setApprovalPolicy(utf8);
}
void DesktopSessionAdapter::restoreActiveSession()
{
    if (m_projectStore && !m_projectStore->activeSessionId().isEmpty())
        selectSession(m_projectStore->activeSessionId());
}
bool DesktopSessionAdapter::isProviderActive(QLatin1String provider) const { return m_activeProvider == provider; }
bool DesktopSessionAdapter::isGenericModelName(const QString &model) const
{
    const QString s = model.trimmed();
    if (s.isEmpty()) return true;
    const QString lower = s.toLower();
    if (lower == QLatin1String("codex app-server") || lower == QLatin1String("claude code")) return true;
    return s == providerDisplayName(normalizeProviderName(s));
}
void DesktopSessionAdapter::stopInactiveDriver(const QString &nextProvider)
{
    if (nextProvider != kProviderCodex && m_codex && m_codex->isRunning()) m_codex->stop();
    if (nextProvider != kProviderClaude && m_claude && m_claude->isRunning()) m_claude->stop();
}
QString DesktopSessionAdapter::activeModelDisplayName() const
{
    return isGenericModelName(m_activeModelDisplayName)
        ? providerDisplayName(m_activeProvider)
        : m_activeModelDisplayName;
}
void DesktopSessionAdapter::setActiveModel(const QString &model)
{
    if (m_activeModel == model) return;
    m_activeModel = model;
    if (isGenericModelName(m_activeModelDisplayName)) m_activeModelDisplayName = model;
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

void DesktopSessionAdapter::applyModelConfig(const QString &providerId, const QString &modelId,
                                             const QString &modelLabel, const QString &effort,
                                             const QStringList &efforts, int contextLimitTokens)
{
    const QString nextProvider = normalizeProviderName(providerId.isEmpty() ? modelId : providerId);
    const QString nextModel = modelId.trimmed().isEmpty() ? defaultModelForProvider(nextProvider) : modelId.trimmed();
    const QString nextLabel = modelLabel.trimmed().isEmpty() ? nextModel : modelLabel.trimmed();
    QString nextEffort = effort.trimmed().toLower();
    if (!efforts.isEmpty() && !efforts.contains(nextEffort))
        nextEffort = efforts.contains(QStringLiteral("high")) ? QStringLiteral("high") : efforts.first();
    else if (efforts.isEmpty()) nextEffort.clear();
    const int nextCtx = contextLimitTokens > 0 ? contextLimitTokens : 200000;
    const bool providerChanged = (m_activeProvider != nextProvider);
    const bool modelMutated = providerChanged || m_activeModel != nextModel
        || m_activeModelDisplayName != nextLabel || m_activeEffort != nextEffort
        || m_activeModelEfforts != efforts || m_activeContextLimitTokens != nextCtx;
    if (providerChanged) stopInactiveDriver(nextProvider);
    m_activeProvider = nextProvider;
    m_activeModel = nextModel;
    m_activeModelDisplayName = nextLabel;
    m_activeEffort = nextEffort;
    m_activeModelEfforts = efforts;
    m_activeContextLimitTokens = nextCtx;
    if (m_projectStore && !m_activeSessionId.isEmpty()) m_projectStore->setSessionVendor(m_activeSessionId, m_activeProvider);
    if (providerChanged) emit sessionChanged();
    if (modelMutated) emit modelChanged();
}

bool DesktopSessionAdapter::selectSession(const QString &sessionId)
{
    if (sessionId.isEmpty() || !m_projectStore || !m_projectStore->findSession(sessionId).found) return false;
    const QString prevSessionId = m_activeSessionId;
    const bool wasStreaming = m_streaming;
    stopStreaming();
    if (wasStreaming && !prevSessionId.isEmpty()) m_projectStore->updateSessionMetadata(prevSessionId, false);
    if (prevSessionId != sessionId && m_claude && m_claude->isRunning()) m_claude->stop();

    const ProjectSessionInfo info = m_projectStore->findSession(sessionId);
    if (!info.found) return false;
    ++m_turnGeneration;
    m_activeSessionId = info.sessionId;
    m_activeSessionTitle = info.title;
    m_activeWorktreePath = info.worktreePath;
    m_sessionLive = info.live;
    if (m_projectStore->activeProjectId() != info.projectId) m_projectStore->selectProject(info.projectId);
    m_projectStore->setActiveSessionId(sessionId, true);

    m_activeThreadId.clear();
    resetTokenUsage();
    QVariantList loadedMsgs;
    QString resolvedProvider = normalizeProviderName(info.vendor);
    if (m_sessionStore) {
        const SessionTranscript transcript = m_sessionStore->loadTranscript(sessionId);
        loadedMsgs = transcript.messages;
        m_activeThreadId = transcript.threadId;
        if (!transcript.provider.isEmpty()) resolvedProvider = normalizeProviderName(transcript.provider);
    }
    stopInactiveDriver(resolvedProvider);
    m_messageModel.resetFromMessages(loadedMsgs);

    const bool keepModel = (resolvedProvider == m_activeProvider) && !isGenericModelName(m_activeModel);
    const QString nextModel = keepModel ? m_activeModel : defaultModelForProvider(resolvedProvider);
    const bool modelMutated = (m_activeModel != nextModel) || (m_activeProvider != resolvedProvider);
    m_activeProvider = resolvedProvider;
    m_activeModel = nextModel;
    if (!keepModel) m_activeModelDisplayName = nextModel;
    if (modelMutated) emit modelChanged();
    emit messagesChanged();
    emit sessionChanged();
    return true;
}

QString DesktopSessionAdapter::startNewTask(const QString &projectId, const QString &provider,
                                            const QString &worktreeName, const QString &worktreePath)
{
    if (!m_projectStore) return QString();
    const QString prevSessionId = m_activeSessionId;
    const bool wasStreaming = m_streaming;
    stopStreaming();
    if (wasStreaming && !prevSessionId.isEmpty()) m_projectStore->updateSessionMetadata(prevSessionId, false);
    if (m_claude && m_claude->isRunning()) m_claude->stop();

    ++m_turnGeneration;
    m_activeThreadId.clear();
    resetTokenUsage();
    const QString normProvider = provider.trimmed().isEmpty() ? m_activeProvider : normalizeProviderName(provider);
    stopInactiveDriver(normProvider);
    const ProjectSessionInfo info = m_projectStore->createSession(projectId, normProvider, worktreeName, worktreePath);
    if (!info.found) {
        if (wasStreaming && m_sessionLive) { m_sessionLive = false; emit sessionChanged(); }
        return QString();
    }
    m_activeSessionId = info.sessionId;
    m_activeSessionTitle = info.title;
    m_activeWorktreePath = info.worktreePath;
    const bool keepModel = (normProvider == m_activeProvider) && !isGenericModelName(m_activeModel);
    m_activeProvider = normProvider;
    if (!keepModel) {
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

void DesktopSessionAdapter::prepareDraftChat(const QString &projectId, const QString &provider)
{
    stopStreaming();
    ++m_turnGeneration;
    m_draftProjectId = projectId.trimmed();
    m_activeSessionId.clear();
    m_activeSessionTitle.clear();
    m_activeThreadId.clear();
    m_sessionLive = false;
    resetTokenUsage();
    m_messageModel.clear();

    const QString normProvider = provider.trimmed().isEmpty() ? m_activeProvider : normalizeProviderName(provider);
    if (normProvider != m_activeProvider) {
        stopInactiveDriver(normProvider);
        m_activeProvider = normProvider;
        m_activeModel.clear();
        m_activeModelDisplayName.clear();
        emit modelChanged();
        emit sessionChanged();
    }
    emit messagesChanged();
}

void DesktopSessionAdapter::beginAssistantTurn(const QString &prompt, const QString &cwd,
                                               const QString &provider, const QString &traceLabel,
                                               bool persistUser)
{
    QVariantMap userMsg{
        {QStringLiteral("kind"), QStringLiteral("turn.user")},
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("text"), prompt},
        {QStringLiteral("projectPath"), cwd},
        {QStringLiteral("provider"), provider},
    };
    if (persistUser && !m_activeThreadId.isEmpty()) userMsg.insert(QStringLiteral("threadId"), m_activeThreadId);
    m_messageModel.appendMessage(userMsg, false);
    if (persistUser) persistEvent(m_activeSessionId, userMsg);

    m_messageModel.appendMessage(QVariantMap{
        {QStringLiteral("kind"), QStringLiteral("turn.assistant.completed")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("traceIcon"), QStringLiteral("brain")},
        {QStringLiteral("traceText"), traceLabel},
        {QStringLiteral("traceDuration"), QStringLiteral("0s")},
        {QStringLiteral("text"), QString()},
    }, true);
    if (persistUser) emit messagesChanged();

    clearPendingStream();
    m_turnTimer.restart();
    m_heavyTailTimer.restart();
    ++m_turnGeneration;
    m_streamingSessionId = m_activeSessionId;
    m_streamingGeneration = m_turnGeneration;
    m_streaming = true;
    startLiveElapsedTicker();
    emit streamingChanged();
}

void DesktopSessionAdapter::sendUserMessage(const QString &prompt)
{
    const QString clean = prompt.trimmed();
    if (clean.isEmpty()) return;
    // A draft chat materializes its registry session lazily on the first prompt,
    // adopting that prompt (trimmed) as the session title instead of a placeholder.
    bool materializedDraft = false;
    if (m_activeSessionId.isEmpty() && m_projectStore && !m_projectStore->projects().isEmpty()) {
        const QString targetProjectId = m_draftProjectId.isEmpty() ? m_projectStore->activeProjectId() : m_draftProjectId;
        const ProjectSessionInfo info = m_projectStore->createSession(targetProjectId, m_activeProvider);
        if (info.found) {
            m_activeSessionId = info.sessionId;
            m_activeSessionTitle = info.title;
            m_activeWorktreePath = info.worktreePath;
            m_draftProjectId.clear();
            m_sessionLive = false;
            materializedDraft = true;
        }
    }
    stopStreaming();

    m_sessionLive = true;
    if (m_projectStore && !m_activeSessionId.isEmpty()) {
        const QString updatedTitle = m_projectStore->updateSessionMetadata(m_activeSessionId, true, clean);
        if (!updatedTitle.isEmpty()) m_activeSessionTitle = updatedTitle;
    }
    if (materializedDraft) emit draftSessionMaterialized(m_activeSessionId, m_activeSessionTitle);
    emit sessionChanged();

    const QString cwd = activeWorkingDir();
    const bool useCodex = (m_activeProvider == kProviderCodex);
    const bool useClaude = (m_activeProvider == kProviderClaude);
    if (!useCodex && !useClaude) {
        QVariantMap userMsg{
            {QStringLiteral("kind"), QStringLiteral("turn.user")}, {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("text"), clean}, {QStringLiteral("projectPath"), cwd},
            {QStringLiteral("provider"), m_activeProvider},
        };
        if (!m_activeThreadId.isEmpty()) userMsg.insert(QStringLiteral("threadId"), m_activeThreadId);
        m_messageModel.appendMessage(userMsg, false);
        persistEvent(m_activeSessionId, userMsg);
        const QVariantMap noticeMsg{
            {QStringLiteral("kind"), QStringLiteral("turn.assistant.completed")},
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("traceIcon"), QStringLiteral("zap")},
            {QStringLiteral("traceText"), activeModelDisplayName()},
            {QStringLiteral("traceDuration"), QString()},
            {QStringLiteral("projectPath"), cwd},
            {QStringLiteral("provider"), m_activeProvider},
            {QStringLiteral("text"),
             QStringLiteral("%1 驱动正在接入中。当前可切换 OpenAI Codex 或 Claude Code 会话，或在终端页签直接运行 CLI。")
                 .arg(providerDisplayName(m_activeProvider))},
        };
        m_messageModel.appendMessage(noticeMsg, false);
        persistEvent(m_activeSessionId, noticeMsg);
        m_sessionLive = false;
        if (m_projectStore && !m_activeSessionId.isEmpty()) m_projectStore->updateSessionMetadata(m_activeSessionId, false);
        emit sessionChanged();
        emit messagesChanged();
        return;
    }

    beginAssistantTurn(clean, cwd, m_activeProvider, activeModelDisplayName(), true);
    if (useClaude) {
        ClaudeDriver::TurnRequest req;
        req.workingDir = toStdUtf8(cwd);
        req.resumeSessionId = toStdUtf8(m_activeThreadId);
        req.prompt = toStdUtf8(clean);
        req.model = isGenericModelName(m_activeModel) ? std::string{} : toStdUtf8(m_activeModel);
        req.effort = toStdUtf8(m_activeEffort);
        m_claude->startTurn(req);
    } else {
        m_codex->sendPrompt(toStdUtf8(cwd), toStdUtf8(m_activeThreadId), toStdUtf8(clean));
    }
}

void DesktopSessionAdapter::stopStreaming()
{
    ++m_turnGeneration;
    stopLiveElapsedTicker();
    m_streamFlushTimer.stop();
    if (!m_streaming) { clearPendingStream(); m_streamingSessionId.clear(); return; }
    flushPendingStream(true);
    if (m_activeProvider == kProviderClaude) { if (m_claude) m_claude->cancelTurn(); }
    else if (m_codex) { m_codex->interruptTurn(); }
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
    const bool useClaude = (m_activeProvider == kProviderClaude);
    beginAssistantTurn(prompt, cwd,
                       useClaude ? QStringLiteral("claude") : QStringLiteral("codex"),
                       activeModelDisplayName(), false);

    const std::string utf8 = toStdUtf8(ndjsonLines);
    if (useClaude) {
        QPointer<DesktopSessionAdapter> self(this);
        auto testDriver = std::make_unique<ClaudeDriver>([](std::string_view) { return true; });
        ClaudeDriver::Callbacks cbs;
        cbs.onTrace = [self](const std::string &i, const std::string &t, const std::string &d) {
            if (self) self->onDriverTrace(i, t, d);
        };
        cbs.onThreadReady = [self](const std::string &sid, const std::string &m) {
            if (self) self->onDriverThreadReady(kProviderClaude, sid, m);
        };
        cbs.onDelta = [self](const std::string &d) { if (self) self->onDriverDelta(d); };
        cbs.onReasoningDelta = [self](const std::string &d) { if (self) self->onDriverReasoning(d); };
        cbs.onToolEvent = [self](const ClaudeDriver::ToolCallEvent &ev) {
            if (self) self->onDriverToolMap(genericToolEventToMap(ev));
        };
        cbs.onNotice = [self](const ClaudeDriver::NoticeEvent &ev) {
            if (self && !ev.text.empty()) self->onDriverNoticeMap(genericNoticeEventToMap(ev));
        };
        cbs.onTokenUsage = [self](std::int64_t a, std::int64_t b, std::int64_t c,
                                  std::int64_t d, std::int64_t e, std::int64_t f) {
            if (self) self->onDriverTokenUsage(kProviderClaude, a, b, c, d, e, f);
        };
        cbs.onTurnCompleted = [self](const std::string &, const std::string &err) {
            if (self && self->isProviderActive(kProviderClaude))
                self->finishStreamingTurn(fromStdUtf8(err), !err.empty());
        };
        testDriver->setCallbacks(std::move(cbs));
        testDriver->injectSyntheticNdjsonForTesting(utf8);
    } else {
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
        testDriver->feedOutputForTesting(utf8);
    }
    flushPendingStream(true);
}

QString DesktopSessionAdapter::activeWorkingDir() const
{
    if (!m_activeWorktreePath.isEmpty() && QDir(m_activeWorktreePath).exists()) return m_activeWorktreePath;
    if (m_projectStore && !m_projectStore->activeProjectPath().isEmpty()) return m_projectStore->activeProjectPath();
    return QDir::currentPath();
}
void DesktopSessionAdapter::persistEvent(const QString &sessionId, const QVariantMap &event)
{
    if (!sessionId.isEmpty() && m_sessionStore) m_sessionStore->appendEvent(sessionId, event);
}
bool DesktopSessionAdapter::isActiveStreamingTurn() const
{
    return m_streaming && m_streamingSessionId == m_activeSessionId && m_streamingGeneration == m_turnGeneration;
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
    m_lastInputTokens = m_lastOutputTokens = m_lastCachedInputTokens = 0;
    m_lastReasoningOutputTokens = m_lastTotalTokens = 0;
}
void DesktopSessionAdapter::startLiveElapsedTicker() { if (!m_elapsedTicker.isActive()) m_elapsedTicker.start(); }
void DesktopSessionAdapter::stopLiveElapsedTicker() { if (m_elapsedTicker.isActive()) m_elapsedTicker.stop(); }

void DesktopSessionAdapter::scheduleStreamFlushFromWorker()
{
    if (m_flushWakePosted.exchange(true, std::memory_order_acq_rel)) return;
    QPointer<DesktopSessionAdapter> self(this);
    QMetaObject::invokeMethod(this, [self]() { if (self) self->armStreamFlushTimer(); }, Qt::QueuedConnection);
}
void DesktopSessionAdapter::armStreamFlushTimer()
{
    m_flushWakePosted.store(false, std::memory_order_release);
    if (isActiveStreamingTurn() && !m_streamFlushTimer.isActive()) m_streamFlushTimer.start();
}

void DesktopSessionAdapter::flushPendingStream(bool forceAll)
{
    QString delta, reasoning, tIcon, tText, tDur;
    QVariantList tools, notices;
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
        // Driver-side labels name the backing process; the trace pill always
        // shows the user-facing model or provider name instead.
        const QString lower = tText.toLower();
        if (lower.startsWith(QLatin1String("codex app-server")) || lower.startsWith(QLatin1String("claude code")))
            tText = activeModelDisplayName();
        m_messageModel.updateTrace(tIcon, tText, tDur);
        mutated = true;
    }
    if (!reasoning.isEmpty()) { m_messageModel.appendReasoningDelta(reasoning); mutated = true; }
    for (const QVariant &tv : tools) { m_messageModel.upsertToolCall(tv.toMap()); mutated = true; }
    for (const QVariant &nv : notices) { m_messageModel.appendNotice(nv.toMap()); mutated = true; }
    if (!delta.isEmpty()) {
        const bool allowHeavy = forceAll || !m_heavyTailTimer.isValid()
            || m_heavyTailTimer.elapsed() >= kHeavyTailReflowIntervalMs;
        if (allowHeavy) m_heavyTailTimer.restart();
        m_messageModel.appendAssistantDelta(delta, allowHeavy);
        mutated = true;
    }
    if (mutated) emit streamMetricsChanged();
}

void DesktopSessionAdapter::finalizeAssistantTurn(const QString &errorMessage, bool forceErrorKind,
                                                  const QString &traceIcon, const QString &traceText,
                                                  bool pruneIfEmpty)
{
    stopLiveElapsedTicker();
    m_streamFlushTimer.stop();
    if (m_messageModel.count() == 0) return;
    QVariantMap last = m_messageModel.messageAt(m_messageModel.count() - 1);
    if (last.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;
    if (!errorMessage.isEmpty()) {
        const QString existing = last.value(QStringLiteral("text")).toString();
        if (!existing.contains(errorMessage))
            last.insert(QStringLiteral("text"), existing.isEmpty() ? errorMessage : (existing + QStringLiteral("\n\n") + errorMessage));
    }
    if (!traceIcon.isEmpty()) last.insert(QStringLiteral("traceIcon"), traceIcon);
    if (!traceText.isEmpty()) last.insert(QStringLiteral("traceText"), traceText);
    if (pruneIfEmpty && last.value(QStringLiteral("text")).toString().trimmed().isEmpty()
        && last.value(QStringLiteral("toolCalls")).toList().isEmpty()
        && last.value(QStringLiteral("notices")).toList().isEmpty()) {
        m_messageModel.removeLastMessage();
        emit messagesChanged();
        return;
    }
    const bool isError = forceErrorKind || !errorMessage.isEmpty();
    last.insert(QStringLiteral("kind"), isError ? QStringLiteral("turn.error") : QStringLiteral("turn.assistant.completed"));
    last.insert(QStringLiteral("projectPath"), activeWorkingDir());
    last.insert(QStringLiteral("provider"), m_activeProvider);
    if (!m_activeThreadId.isEmpty()) last.insert(QStringLiteral("threadId"), m_activeThreadId);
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

void DesktopSessionAdapter::finishStreamingTurn(const QString &errorDetail, bool forceErrorKind,
                                                const QString &traceIcon, const QString &traceText)
{
    if (!isActiveStreamingTurn()) return;
    flushPendingStream(true);
    finalizeAssistantTurn(errorDetail, forceErrorKind, traceIcon, traceText);
    m_streaming = false;
    m_streamingSessionId.clear();
    emit streamingChanged();
}

void DesktopSessionAdapter::onDriverTrace(const std::string &icon, const std::string &text, const std::string &dur)
{
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        m_pendingTraceIcon = fromStdUtf8(icon);
        m_pendingTraceText = fromStdUtf8(text);
        m_pendingTraceDuration = fromStdUtf8(dur);
        m_hasPendingTrace = true;
    }
    scheduleStreamFlushFromWorker();
}
void DesktopSessionAdapter::onDriverThreadReady(QLatin1String provider, const std::string &threadId, const std::string &modelName)
{
    QPointer<DesktopSessionAdapter> self(this);
    const QString qTid = fromStdUtf8(threadId), qModel = fromStdUtf8(modelName);
    QMetaObject::invokeMethod(self, [self, provider, qTid, qModel]() {
        if (!self || !self->isProviderActive(provider) || !self->isActiveStreamingTurn()) return;
        self->m_activeThreadId = qTid;
        if (!qModel.isEmpty() && self->isGenericModelName(self->m_activeModel))
            self->setActiveModel(qModel);
        self->persistEvent(self->m_activeSessionId, QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("session.created")}, {QStringLiteral("role"), QStringLiteral("system")},
            {QStringLiteral("text"), QString()}, {QStringLiteral("projectPath"), self->activeWorkingDir()},
            {QStringLiteral("provider"), self->m_activeProvider}, {QStringLiteral("threadId"), qTid},
        });
    }, Qt::QueuedConnection);
}
void DesktopSessionAdapter::onDriverDelta(const std::string &delta)
{
    if (delta.empty()) return;
    { std::lock_guard<std::mutex> lock(m_pendingMutex); m_pendingDelta.append(fromStdUtf8(delta)); }
    scheduleStreamFlushFromWorker();
}
void DesktopSessionAdapter::onDriverReasoning(const std::string &delta)
{
    if (delta.empty()) return;
    { std::lock_guard<std::mutex> lock(m_pendingMutex); m_pendingReasoning.append(fromStdUtf8(delta)); }
    scheduleStreamFlushFromWorker();
}
void DesktopSessionAdapter::onDriverToolMap(const QVariantMap &toolMap)
{
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        if (toolMap.contains(QStringLiteral("outputDelta")) && !m_pendingTools.isEmpty()) {
            QVariantMap last = m_pendingTools.last().toMap();
            if (last.value(QStringLiteral("id")) == toolMap.value(QStringLiteral("id"))
                && last.contains(QStringLiteral("outputDelta"))) {
                QString merged = last.value(QStringLiteral("outputDelta")).toString()
                    + toolMap.value(QStringLiteral("outputDelta")).toString();
                if (merged.size() > 16384) merged = merged.right(16384);
                last.insert(QStringLiteral("outputDelta"), merged);
                m_pendingTools[m_pendingTools.size() - 1] = last;
            } else m_pendingTools.append(toolMap);
        } else m_pendingTools.append(toolMap);
    }
    scheduleStreamFlushFromWorker();
}
void DesktopSessionAdapter::onDriverNoticeMap(const QVariantMap &noticeMap)
{
    { std::lock_guard<std::mutex> lock(m_pendingMutex); m_pendingNotices.append(noticeMap); }
    scheduleStreamFlushFromWorker();
}
void DesktopSessionAdapter::onDriverTokenUsage(QLatin1String provider, std::int64_t inTok, std::int64_t outTok,
                                               std::int64_t cachedTok, std::int64_t reasonTok,
                                               std::int64_t totalTok, std::int64_t winTok)
{
    QPointer<DesktopSessionAdapter> self(this);
    QMetaObject::invokeMethod(self, [self, provider, inTok, outTok, cachedTok, reasonTok, totalTok, winTok]() {
        if (!self || !self->isProviderActive(provider)) return;
        self->m_lastInputTokens = inTok;
        self->m_lastOutputTokens = outTok;
        self->m_lastCachedInputTokens = cachedTok;
        self->m_lastReasoningOutputTokens = reasonTok;
        const qint64 effectiveTotal = totalTok > 0 ? totalTok : (inTok + outTok);
        self->m_lastTotalTokens = effectiveTotal;
        self->m_hasExactTokenUsage = (effectiveTotal > 0 || winTok > 0);
        self->m_contextUsedTokens = static_cast<int>(std::clamp<qint64>(effectiveTotal, 0, std::numeric_limits<int>::max()));
        if (winTok > 0) {
            const int clampedWin = static_cast<int>(std::clamp<qint64>(winTok, 1, std::numeric_limits<int>::max()));
            self->m_contextWindowTokens = clampedWin;
            self->m_activeContextLimitTokens = clampedWin;
        }
        emit self->tokenUsageUpdated(inTok, outTok, cachedTok, reasonTok, effectiveTotal, winTok);
        emit self->streamMetricsChanged();
    }, Qt::QueuedConnection);
}
void DesktopSessionAdapter::onDriverProcessStopped(QLatin1String provider)
{
    QPointer<DesktopSessionAdapter> self(this);
    QMetaObject::invokeMethod(self, [self, provider]() {
        if (!self || !self->isProviderActive(provider)) return;
        const QString prevSessionId = !self->m_streamingSessionId.isEmpty() ? self->m_streamingSessionId : self->m_activeSessionId;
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
            if (self->m_projectStore && !prevSessionId.isEmpty()) self->m_projectStore->updateSessionMetadata(prevSessionId, false);
            if (wasLive) emit self->sessionChanged();
        }
    }, Qt::QueuedConnection);
}

void DesktopSessionAdapter::wireCodexDriver()
{
    QPointer<DesktopSessionAdapter> self(this);
    m_codex->onTraceUpdated = [self](const std::string &i, const std::string &t, const std::string &d) {
        if (self && self->isProviderActive(kProviderCodex)) self->onDriverTrace(i, t, d);
    };
    m_codex->onThreadOpened = [self](const std::string &tid, const std::string &m) {
        if (self) self->onDriverThreadReady(kProviderCodex, tid, m);
    };
    m_codex->onDeltaReceived = [self](const std::string &d) {
        if (self && self->isProviderActive(kProviderCodex)) self->onDriverDelta(d);
    };
    m_codex->onReasoningDelta = [self](const std::string &d) {
        if (self && self->isProviderActive(kProviderCodex)) self->onDriverReasoning(d);
    };
    m_codex->onToolCallUpdated = [self](const CodexDriver::ToolCallEvent &ev) {
        if (self && self->isProviderActive(kProviderCodex)) self->onDriverToolMap(genericToolEventToMap(ev));
    };
    m_codex->onNoticeEmitted = [self](const CodexDriver::NoticeEvent &ev) {
        if (self && self->isProviderActive(kProviderCodex) && !ev.text.empty())
            self->onDriverNoticeMap(genericNoticeEventToMap(ev));
    };
    m_codex->onTokenUsageUpdated = [self](std::int64_t a, std::int64_t b, std::int64_t c,
                                          std::int64_t d, std::int64_t e, std::int64_t f) {
        if (self) self->onDriverTokenUsage(kProviderCodex, a, b, c, d, e, f);
    };
    m_codex->onTurnCompleted = [self](const std::string &, const std::string &err) {
        if (!self) return;
        const QString qErr = fromStdUtf8(err);
        QMetaObject::invokeMethod(self, [self, qErr]() {
            if (self && self->isProviderActive(kProviderCodex)) self->finishStreamingTurn(qErr, !qErr.isEmpty());
        }, Qt::QueuedConnection);
    };
    m_codex->onErrorOccurred = [self](const std::string &msg) {
        if (!self) return;
        const QString qMsg = fromStdUtf8(msg);
        QMetaObject::invokeMethod(self, [self, qMsg]() {
            if (self && self->isProviderActive(kProviderCodex))
                self->finishStreamingTurn(qMsg, true, QStringLiteral("zap"), self->activeModelDisplayName());
        }, Qt::QueuedConnection);
    };
    m_codex->onProcessStopped = [self]() { if (self) self->onDriverProcessStopped(kProviderCodex); };
}

void DesktopSessionAdapter::wireClaudeDriver()
{
    QPointer<DesktopSessionAdapter> self(this);
    ClaudeDriver::Callbacks cbs;
    cbs.onTrace = [self](const std::string &i, const std::string &t, const std::string &d) {
        if (self && self->isProviderActive(kProviderClaude)) self->onDriverTrace(i, t, d);
    };
    cbs.onThreadReady = [self](const std::string &sid, const std::string &m) {
        if (self) self->onDriverThreadReady(kProviderClaude, sid, m);
    };
    cbs.onDelta = [self](const std::string &d) {
        if (self && self->isProviderActive(kProviderClaude)) self->onDriverDelta(d);
    };
    cbs.onReasoningDelta = [self](const std::string &d) {
        if (self && self->isProviderActive(kProviderClaude)) self->onDriverReasoning(d);
    };
    cbs.onToolEvent = [self](const ClaudeDriver::ToolCallEvent &ev) {
        if (self && self->isProviderActive(kProviderClaude)) self->onDriverToolMap(genericToolEventToMap(ev));
    };
    cbs.onNotice = [self](const ClaudeDriver::NoticeEvent &ev) {
        if (self && self->isProviderActive(kProviderClaude) && !ev.text.empty())
            self->onDriverNoticeMap(genericNoticeEventToMap(ev));
    };
    cbs.onTokenUsage = [self](std::int64_t a, std::int64_t b, std::int64_t c,
                              std::int64_t d, std::int64_t e, std::int64_t f) {
        if (self) self->onDriverTokenUsage(kProviderClaude, a, b, c, d, e, f);
    };
    cbs.onTurnCompleted = [self](const std::string &, const std::string &err) {
        if (!self) return;
        const QString qErr = fromStdUtf8(err);
        QMetaObject::invokeMethod(self, [self, qErr]() {
            if (self && self->isProviderActive(kProviderClaude)) self->finishStreamingTurn(qErr, !qErr.isEmpty());
        }, Qt::QueuedConnection);
    };
    cbs.onError = [self](const std::string &msg) {
        if (!self) return;
        const QString qMsg = fromStdUtf8(msg);
        QMetaObject::invokeMethod(self, [self, qMsg]() {
            if (self && self->isProviderActive(kProviderClaude))
                self->finishStreamingTurn(qMsg, true, QStringLiteral("zap"), self->activeModelDisplayName());
        }, Qt::QueuedConnection);
    };
    cbs.onProcessExited = [self]() { if (self) self->onDriverProcessStopped(kProviderClaude); };
    m_claude->setCallbacks(std::move(cbs));
}
