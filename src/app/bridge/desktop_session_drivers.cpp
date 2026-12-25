#include "app/bridge/desktop_session_adapter.h"
#include "app/bridge/desktop_session_helpers.h"

#include "core/storage/project_store.h"
#include "runtime/drivers/claude_driver.h"
#include "runtime/drivers/codex_driver.h"

#include <QMetaObject>
#include <QPointer>
#include <algorithm>
#include <limits>

namespace {
using namespace castor::desktop_session;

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
        if (!self || !self->isStreamingProvider(provider) || !self->isActiveStreamingTurn()) return;
        const QString targetSid = self->m_streamingSessionId;
        if (!targetSid.isEmpty()) self->m_sessionThreads.insert(targetSid, qTid);
        if (targetSid == self->m_activeSessionId) self->m_activeThreadId = qTid;
        if (!qModel.isEmpty() && self->isGenericModelName(self->m_activeModel))
            self->setActiveModel(qModel);
        self->persistEvent(targetSid, QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("session.created")}, {QStringLiteral("role"), QStringLiteral("system")},
            {QStringLiteral("text"), QString()}, {QStringLiteral("projectPath"), self->workingDirForSession(targetSid)},
            {QStringLiteral("provider"), QString(provider)}, {QStringLiteral("threadId"), qTid},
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
        if (!self || !self->isStreamingProvider(provider)) return;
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
        if (!self || !self->isStreamingProvider(provider)) return;
        const QString prevSessionId = !self->m_streamingSessionId.isEmpty() ? self->m_streamingSessionId : self->m_activeSessionId;
        const bool wasStreaming = self->m_streaming;
        if (wasStreaming) {
            if (self->isActiveStreamingTurn()) {
                self->flushPendingStream(true);
                self->finalizeAssistantTurn(QString(), false, QString(), QString(), true);
            }
            self->m_streaming = false;
            self->m_streamingSessionId.clear();
            self->m_streamingProvider.clear();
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
        if (self && self->isStreamingProvider(kProviderCodex)) self->onDriverTrace(i, t, d);
    };
    m_codex->onThreadOpened = [self](const std::string &tid, const std::string &m) {
        if (self) self->onDriverThreadReady(kProviderCodex, tid, m);
    };
    m_codex->onDeltaReceived = [self](const std::string &d) {
        if (self && self->isStreamingProvider(kProviderCodex)) self->onDriverDelta(d);
    };
    m_codex->onReasoningDelta = [self](const std::string &d) {
        if (self && self->isStreamingProvider(kProviderCodex)) self->onDriverReasoning(d);
    };
    m_codex->onToolCallUpdated = [self](const CodexDriver::ToolCallEvent &ev) {
        if (self && self->isStreamingProvider(kProviderCodex)) self->onDriverToolMap(genericToolEventToMap(ev));
    };
    m_codex->onNoticeEmitted = [self](const CodexDriver::NoticeEvent &ev) {
        if (self && self->isStreamingProvider(kProviderCodex) && !ev.text.empty())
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
            if (self && self->isStreamingProvider(kProviderCodex)) self->finishStreamingTurn(qErr, !qErr.isEmpty());
        }, Qt::QueuedConnection);
    };
    m_codex->onErrorOccurred = [self](const std::string &msg) {
        if (!self) return;
        const QString qMsg = fromStdUtf8(msg);
        QMetaObject::invokeMethod(self, [self, qMsg]() {
            if (self && self->isStreamingProvider(kProviderCodex))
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
        if (self && self->isStreamingProvider(kProviderClaude)) self->onDriverTrace(i, t, d);
    };
    cbs.onThreadReady = [self](const std::string &sid, const std::string &m) {
        if (self) self->onDriverThreadReady(kProviderClaude, sid, m);
    };
    cbs.onDelta = [self](const std::string &d) {
        if (self && self->isStreamingProvider(kProviderClaude)) self->onDriverDelta(d);
    };
    cbs.onReasoningDelta = [self](const std::string &d) {
        if (self && self->isStreamingProvider(kProviderClaude)) self->onDriverReasoning(d);
    };
    cbs.onToolEvent = [self](const ClaudeDriver::ToolCallEvent &ev) {
        if (self && self->isStreamingProvider(kProviderClaude)) self->onDriverToolMap(genericToolEventToMap(ev));
    };
    cbs.onNotice = [self](const ClaudeDriver::NoticeEvent &ev) {
        if (self && self->isStreamingProvider(kProviderClaude) && !ev.text.empty())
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
            if (self && self->isStreamingProvider(kProviderClaude)) self->finishStreamingTurn(qErr, !qErr.isEmpty());
        }, Qt::QueuedConnection);
    };
    cbs.onError = [self](const std::string &msg) {
        if (!self) return;
        const QString qMsg = fromStdUtf8(msg);
        QMetaObject::invokeMethod(self, [self, qMsg]() {
            if (self && self->isStreamingProvider(kProviderClaude))
                self->finishStreamingTurn(qMsg, true, QStringLiteral("zap"), self->activeModelDisplayName());
        }, Qt::QueuedConnection);
    };
    cbs.onProcessExited = [self]() { if (self) self->onDriverProcessStopped(kProviderClaude); };
    m_claude->setCallbacks(std::move(cbs));
}
