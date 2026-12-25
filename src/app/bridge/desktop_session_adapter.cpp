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
#include <string>
#include <vector>

namespace {
using namespace castor::desktop_session;

constexpr int kStreamFlushIntervalMs = 85;
constexpr int kHeavyTailReflowIntervalMs = 220;
constexpr int kLiveElapsedTickMs = 500;
constexpr QLatin1String kProviderCodex("codex");
constexpr QLatin1String kProviderClaude("claude");

template <typename ToolEvent>
QVariantMap testToolEventToMap(const ToolEvent &ev)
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
QVariantMap testNoticeEventToMap(const NoticeEvent &ev)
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
    , m_draftModel(this)
{
    m_streamFlushTimer.setSingleShot(true);
    m_streamFlushTimer.setInterval(kStreamFlushIntervalMs);
    connect(&m_streamFlushTimer, &QTimer::timeout, this, [this]() { flushPendingStream(false); });
    m_tailCatchupTimer.setSingleShot(true);
    m_tailCatchupTimer.setInterval(kHeavyTailReflowIntervalMs);
    connect(&m_tailCatchupTimer, &QTimer::timeout, this, [this]() {
        if (!isActiveStreamingTurn()) return;
        if (ChatMessageModel *model = streamingMessageModel()) {
            model->flushDeferredTail();
            m_heavyTailTimer.restart();
        }
    });
    m_elapsedTicker.setSingleShot(false);
    m_elapsedTicker.setInterval(kLiveElapsedTickMs);
    connect(&m_elapsedTicker, &QTimer::timeout, this, [this]() {
        if (m_streaming && m_turnTimer.isValid()) {
            if (ChatMessageModel *model = streamingMessageModel()) {
                model->updateLiveDuration(formatLiveWholeSeconds(m_turnTimer.elapsed()));
            }
        }
    });
    wireCodexDriver();
    wireClaudeDriver();
}

DesktopSessionAdapter::~DesktopSessionAdapter()
{
    stopLiveElapsedTicker();
    m_streamFlushTimer.stop();
    m_tailCatchupTimer.stop();
    if (m_codex) m_codex->stop();
    if (m_claude) m_claude->stop();
}

bool DesktopSessionAdapter::isSessionStreaming(const QString &sessionId) const
{
    if (!m_streaming) return false;
    if (sessionId.isEmpty()) return m_streamingSessionId.isEmpty();
    return m_streamingSessionId == sessionId;
}

ChatMessageModel *DesktopSessionAdapter::sessionMessageModel(const QString &sessionId)
{
    const QString key = sessionId.trimmed();
    if (key.isEmpty()) return &m_draftModel;
    auto it = m_sessionModels.find(key);
    if (it != m_sessionModels.end() && it.value()) {
        return it.value();
    }
    auto *model = new ChatMessageModel(this);
    model->setRenderContext(m_darkMode, workingDirForSession(key));
    if (m_sessionStore) {
        const SessionTranscript transcript = m_sessionStore->loadTranscript(key);
        model->resetFromMessages(transcript.messages);
        if (!transcript.threadId.isEmpty()) m_sessionThreads.insert(key, transcript.threadId);
        if (!transcript.provider.isEmpty()) m_sessionProviders.insert(key, normalizeProviderName(transcript.provider));
    }
    m_sessionModels.insert(key, model);
    return model;
}

ChatMessageModel *DesktopSessionAdapter::activeMessageModel()
{
    return m_activeSessionId.isEmpty() ? &m_draftModel : sessionMessageModel(m_activeSessionId);
}

ChatMessageModel *DesktopSessionAdapter::streamingMessageModel()
{
    return m_streamingSessionId.isEmpty() ? &m_draftModel : sessionMessageModel(m_streamingSessionId);
}

QVariantList DesktopSessionAdapter::messages() const
{
    if (!m_activeSessionId.isEmpty()) {
        auto it = m_sessionModels.constFind(m_activeSessionId);
        if (it != m_sessionModels.constEnd() && it.value()) return it.value()->toVariantList();
    }
    return m_draftModel.toVariantList();
}

QString DesktopSessionAdapter::messageTextAt(int row) const
{
    return sessionMessageTextAt(m_activeSessionId, row);
}

QString DesktopSessionAdapter::sessionMessageTextAt(const QString &sessionId, int row) const
{
    if (!sessionId.isEmpty()) {
        auto it = m_sessionModels.constFind(sessionId);
        if (it != m_sessionModels.constEnd() && it.value()) {
            return it.value()->messageAt(row).value(QStringLiteral("text")).toString();
        }
    }
    return m_draftModel.messageAt(row).value(QStringLiteral("text")).toString();
}

QString DesktopSessionAdapter::sessionProvider(const QString &sessionId) const
{
    if (sessionId.isEmpty()) return m_activeProvider;
    const QString cached = m_sessionProviders.value(sessionId);
    if (!cached.isEmpty()) return cached;
    if (m_projectStore) {
        const ProjectSessionInfo info = m_projectStore->findSession(sessionId);
        if (info.found && !info.vendor.isEmpty()) return normalizeProviderName(info.vendor);
    }
    return m_activeProvider;
}

void DesktopSessionAdapter::evictSessionModel(const QString &sessionId)
{
    const QString key = sessionId.trimmed();
    if (key.isEmpty()) return;
    if (m_streaming && m_streamingSessionId == key) stopStreaming();
    if (ChatMessageModel *old = m_sessionModels.take(key)) {
        old->deleteLater();
    }
    m_sessionThreads.remove(key);
    m_sessionProviders.remove(key);
}

void DesktopSessionAdapter::setRenderContext(bool darkMode, const QString &baseDir)
{
    m_darkMode = darkMode;
    m_baseDir = baseDir;
    m_draftModel.setRenderContext(darkMode, baseDir);
    for (auto it = m_sessionModels.begin(); it != m_sessionModels.end(); ++it) {
        if (it.value()) it.value()->setRenderContext(darkMode, workingDirForSession(it.key()));
    }
}

void DesktopSessionAdapter::refreshMarkdownStyle()
{
    m_draftModel.refreshMarkdownStyle();
    for (auto it = m_sessionModels.begin(); it != m_sessionModels.end(); ++it) {
        if (it.value()) it.value()->refreshMarkdownStyle();
    }
}

void DesktopSessionAdapter::setApprovalPolicy(const QString &policy)
{
    const std::string utf8 = toStdUtf8(policy);
    if (m_codex) m_codex->setApprovalPolicy(utf8);
    if (m_claude) m_claude->setApprovalPolicy(utf8);
}

void DesktopSessionAdapter::setAgentCommandOverride(const QString &agentId,
                                                    const QString &program,
                                                    const QStringList &extraArgs)
{
    const QString key = agentId.trimmed().toLower();
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(extraArgs.size()));
    for (const QString &a : extraArgs) args.push_back(toStdUtf8(a));
    if (key == kProviderCodex && m_codex) {
        m_codex->setCustomCommand(toStdUtf8(program), std::move(args));
    } else if (key == kProviderClaude && m_claude) {
        m_claude->setCustomCommand(toStdUtf8(program), std::move(args));
    }
}

void DesktopSessionAdapter::restoreActiveSession()
{
    if (m_projectStore && !m_projectStore->activeSessionId().isEmpty())
        selectSession(m_projectStore->activeSessionId());
}

bool DesktopSessionAdapter::isProviderActive(QLatin1String provider) const { return m_activeProvider == provider; }
bool DesktopSessionAdapter::isStreamingProvider(QLatin1String provider) const
{
    return m_streaming ? (m_streamingProvider == provider) : (m_activeProvider == provider);
}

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
    if (m_streaming) return;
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
    if (!m_activeSessionId.isEmpty()) {
        m_sessionProviders.insert(m_activeSessionId, m_activeProvider);
        if (m_projectStore) m_projectStore->setSessionVendor(m_activeSessionId, m_activeProvider);
    }
    if (providerChanged) emit sessionChanged();
    if (modelMutated) emit modelChanged();
}

bool DesktopSessionAdapter::selectSession(const QString &sessionId)
{
    if (sessionId.isEmpty() || !m_projectStore) return false;
    const ProjectSessionInfo info = m_projectStore->findSession(sessionId);
    if (!info.found) return false;

    m_activeSessionId = info.sessionId;
    m_activeSessionTitle = info.title;
    m_activeWorktreePath = info.worktreePath;
    m_sessionLive = info.live || isSessionStreaming(sessionId);
    if (m_projectStore->activeProjectId() != info.projectId) m_projectStore->selectProject(info.projectId);
    m_projectStore->setActiveSessionId(sessionId, true);

    // Ensure this session's dedicated model is loaded without disturbing any sibling split pane.
    (void)sessionMessageModel(sessionId);
    m_activeThreadId = m_sessionThreads.value(sessionId);
    resetTokenUsage();

    QString resolvedProvider = m_sessionProviders.value(sessionId);
    if (resolvedProvider.isEmpty()) resolvedProvider = normalizeProviderName(info.vendor);
    m_sessionProviders.insert(sessionId, resolvedProvider);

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
    const QString normProvider = provider.trimmed().isEmpty() ? m_activeProvider : normalizeProviderName(provider);
    const ProjectSessionInfo info = m_projectStore->createSession(projectId, normProvider, worktreeName, worktreePath);
    if (!info.found) return QString();

    m_activeSessionId = info.sessionId;
    m_activeSessionTitle = info.title;
    m_activeWorktreePath = info.worktreePath;
    m_activeThreadId.clear();
    resetTokenUsage();
    m_sessionProviders.insert(info.sessionId, normProvider);
    auto *freshModel = new ChatMessageModel(this);
    freshModel->setRenderContext(m_darkMode, workingDirForSession(info.sessionId));
    if (ChatMessageModel *prev = m_sessionModels.take(info.sessionId)) prev->deleteLater();
    m_sessionModels.insert(info.sessionId, freshModel);

    const bool keepModel = (normProvider == m_activeProvider) && !isGenericModelName(m_activeModel);
    m_activeProvider = normProvider;
    if (!keepModel) {
        m_activeModel = defaultModelForProvider(normProvider);
        m_activeModelDisplayName = m_activeModel;
    }
    m_sessionLive = false;
    emit modelChanged();
    emit sessionChanged();
    emit messagesChanged();
    return info.sessionId;
}

void DesktopSessionAdapter::prepareDraftChat(const QString &projectId, const QString &provider)
{
    m_draftProjectId = projectId.trimmed();
    m_activeSessionId.clear();
    m_activeSessionTitle.clear();
    m_activeThreadId.clear();
    m_sessionLive = false;
    resetTokenUsage();
    m_draftModel.clear();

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
    ChatMessageModel *model = activeMessageModel();
    QVariantMap userMsg{
        {QStringLiteral("kind"), QStringLiteral("turn.user")},
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("text"), prompt},
        {QStringLiteral("projectPath"), cwd},
        {QStringLiteral("provider"), provider},
    };
    if (persistUser && !m_activeThreadId.isEmpty()) userMsg.insert(QStringLiteral("threadId"), m_activeThreadId);
    model->appendMessage(userMsg, false);
    if (persistUser) persistEvent(m_activeSessionId, userMsg);

    model->appendMessage(QVariantMap{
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
    m_streamingProvider = provider;
    m_streamingGeneration = m_turnGeneration;
    m_streaming = true;
    startLiveElapsedTicker();
    emit streamingChanged();
}

void DesktopSessionAdapter::sendUserMessageToSession(const QString &sessionId, const QString &prompt)
{
    const QString target = sessionId.trimmed();
    if (!target.isEmpty() && target != m_activeSessionId) {
        selectSession(target);
    }
    sendUserMessage(prompt);
}

void DesktopSessionAdapter::sendUserMessage(const QString &prompt)
{
    const QString clean = prompt.trimmed();
    if (clean.isEmpty()) return;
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
            m_sessionProviders.insert(m_activeSessionId, m_activeProvider);
            (void)sessionMessageModel(m_activeSessionId);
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
        ChatMessageModel *model = activeMessageModel();
        QVariantMap userMsg{
            {QStringLiteral("kind"), QStringLiteral("turn.user")}, {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("text"), clean}, {QStringLiteral("projectPath"), cwd},
            {QStringLiteral("provider"), m_activeProvider},
        };
        if (!m_activeThreadId.isEmpty()) userMsg.insert(QStringLiteral("threadId"), m_activeThreadId);
        model->appendMessage(userMsg, false);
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
             QStringLiteral("%1 驱动正在接入中。当前可切换 Codex 或 Claude Code 代理会话，或在终端页签直接运行 CLI。")
                 .arg(providerDisplayName(m_activeProvider))},
        };
        model->appendMessage(noticeMsg, false);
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

void DesktopSessionAdapter::stopStreamingForSession(const QString &sessionId)
{
    if (!m_streaming) return;
    if (!sessionId.isEmpty() && sessionId != m_streamingSessionId) return;
    stopStreaming();
}

void DesktopSessionAdapter::stopStreaming()
{
    ++m_turnGeneration;
    stopLiveElapsedTicker();
    m_streamFlushTimer.stop();
    m_tailCatchupTimer.stop();
    if (!m_streaming) { clearPendingStream(); m_streamingSessionId.clear(); m_streamingProvider.clear(); return; }
    flushPendingStream(true);
    if (m_streamingProvider == kProviderClaude) { if (m_claude) m_claude->cancelTurn(); }
    else if (m_codex) { m_codex->interruptTurn(); }
    finalizeAssistantTurn(QString(), false, QString(), QString(), true);
    m_streaming = false;
    m_streamingSessionId.clear();
    m_streamingProvider.clear();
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
            if (self) self->onDriverToolMap(testToolEventToMap(ev));
        };
        cbs.onNotice = [self](const ClaudeDriver::NoticeEvent &ev) {
            if (self && !ev.text.empty()) self->onDriverNoticeMap(testNoticeEventToMap(ev));
        };
        cbs.onTokenUsage = [self](std::int64_t a, std::int64_t b, std::int64_t c,
                                  std::int64_t d, std::int64_t e, std::int64_t f) {
            if (self) self->onDriverTokenUsage(kProviderClaude, a, b, c, d, e, f);
        };
        cbs.onTurnCompleted = [self](const std::string &, const std::string &err) {
            if (self && self->isStreamingProvider(kProviderClaude))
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

QString DesktopSessionAdapter::workingDirForSession(const QString &sessionId) const
{
    if (!sessionId.isEmpty() && m_projectStore) {
        const ProjectSessionInfo info = m_projectStore->findSession(sessionId);
        if (info.found) {
            if (!info.worktreePath.isEmpty() && QDir(info.worktreePath).exists()) return info.worktreePath;
        }
    }
    if (!m_baseDir.isEmpty() && QDir(m_baseDir).exists()) return m_baseDir;
    return activeWorkingDir();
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
    return m_streaming && m_streamingGeneration == m_turnGeneration;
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
    ChatMessageModel *model = streamingMessageModel();
    if (!model) return;
    bool mutated = false;
    if (hasTrace) {
        const QString lower = tText.toLower();
        if (lower.startsWith(QLatin1String("codex app-server")) || lower.startsWith(QLatin1String("claude code")))
            tText = activeModelDisplayName();
        model->updateTrace(tIcon, tText, tDur);
        mutated = true;
    }
    if (!reasoning.isEmpty()) { model->appendReasoningDelta(reasoning); mutated = true; }
    for (const QVariant &tv : tools) { model->upsertToolCall(tv.toMap()); mutated = true; }
    for (const QVariant &nv : notices) { model->appendNotice(nv.toMap()); mutated = true; }
    if (!delta.isEmpty()) {
        const bool allowHeavy = forceAll || !m_heavyTailTimer.isValid()
            || m_heavyTailTimer.elapsed() >= kHeavyTailReflowIntervalMs;
        if (allowHeavy) m_heavyTailTimer.restart();
        const bool deferred = model->appendAssistantDelta(delta, allowHeavy);
        if (deferred) {
            if (!m_tailCatchupTimer.isActive()) m_tailCatchupTimer.start();
        } else {
            m_tailCatchupTimer.stop();
        }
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
    m_tailCatchupTimer.stop();
    ChatMessageModel *model = streamingMessageModel();
    if (!model || model->count() == 0) return;
    const QString targetSid = m_streamingSessionId;
    QVariantMap last = model->messageAt(model->count() - 1);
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
        model->removeLastMessage();
        emit messagesChanged();
        return;
    }
    const bool isError = forceErrorKind || !errorMessage.isEmpty();
    const QString prov = m_streamingProvider.isEmpty() ? m_activeProvider : m_streamingProvider;
    const QString tid = !targetSid.isEmpty() ? m_sessionThreads.value(targetSid) : m_activeThreadId;
    last.insert(QStringLiteral("kind"), isError ? QStringLiteral("turn.error") : QStringLiteral("turn.assistant.completed"));
    last.insert(QStringLiteral("projectPath"), workingDirForSession(targetSid));
    last.insert(QStringLiteral("provider"), prov);
    if (!tid.isEmpty()) last.insert(QStringLiteral("threadId"), tid);
    if (m_turnTimer.isValid()) {
        const qint64 elapsedMs = m_turnTimer.elapsed();
        const QString durText = ChatMessageModel::formatDurationSeconds(elapsedMs);
        last.insert(QStringLiteral("durationMs"), elapsedMs);
        last.insert(QStringLiteral("traceDuration"), durText);
        last.insert(QStringLiteral("traceMs"), durText);
    }
    model->finalizeStreamingRow(last);
    emit messagesChanged();
    persistEvent(targetSid, last);
}

void DesktopSessionAdapter::finishStreamingTurn(const QString &errorDetail, bool forceErrorKind,
                                                const QString &traceIcon, const QString &traceText)
{
    if (!isActiveStreamingTurn()) return;
    flushPendingStream(true);
    finalizeAssistantTurn(errorDetail, forceErrorKind, traceIcon, traceText);
    m_streaming = false;
    m_streamingSessionId.clear();
    m_streamingProvider.clear();
    emit streamingChanged();
}
