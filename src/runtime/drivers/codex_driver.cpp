#include "runtime/drivers/codex_driver.h"
#include "runtime/drivers/codex_protocol.h"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <filesystem>
#include <utility>

namespace {
using namespace castor::codex;
constexpr std::size_t kMaxMergedDeltaChars = 64 * 1024;
constexpr int kMaxMergedDeltaRecords = 256;
constexpr std::size_t kMaxStoppedTurnIds = 16;
constexpr std::size_t kMaxStderrTailBytes = 4096;
} // namespace

bool CodexDriver::resolveCodexInvocation(std::string &outProgram, std::vector<std::string> &outPrefixArgs)
{
    return castor::platform::resolveAgentExecutable("codex", outProgram, outPrefixArgs);
}

CodexDriver::CodexDriver() : m_turnStartTime(std::chrono::steady_clock::now()) {}
CodexDriver::CodexDriver(LineWriter customWriter)
    : m_customWriter(std::move(customWriter)), m_useCustomWriter(true), m_turnStartTime(std::chrono::steady_clock::now()) {}
CodexDriver::~CodexDriver() { stop(); }

bool CodexDriver::isRunning() const noexcept
{
    if (m_useCustomWriter) { std::lock_guard<std::mutex> lock(m_mutex); return m_customRunning; }
    return m_proc.isRunning();
}
bool CodexDriver::isRunningLocked() const noexcept { return m_useCustomWriter ? m_customRunning : m_proc.isRunning(); }
bool CodexDriver::isReady() const { std::lock_guard<std::mutex> lock(m_mutex); return m_initialized; }
std::string CodexDriver::threadId() const { std::lock_guard<std::mutex> lock(m_mutex); return m_threadId; }
std::string CodexDriver::reportedModel() const { std::lock_guard<std::mutex> lock(m_mutex); return m_reportedModel; }
void CodexDriver::setCustomCommand(std::string program, std::vector<std::string> args)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_customProgram = std::move(program);
    m_customArgs = std::move(args);
}
void CodexDriver::setApprovalPolicy(std::string policy)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_approvalPolicy = std::move(policy);
}
std::string CodexDriver::elapsedMsLocked() const
{
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - m_turnStartTime).count();
    return formatElapsedSeconds(std::max<std::int64_t>(0, ms));
}
void CodexDriver::queueTraceLocked(OutboundBatch &batch, std::string icon, std::string text)
{
    auto cb = onTraceUpdated;
    if (!cb) return;
    std::string elapsed = elapsedMsLocked();
    batch.events.push_back([cb = std::move(cb), icon = std::move(icon), text = std::move(text), elapsed = std::move(elapsed)]() {
        cb(icon, text, elapsed);
    });
}
void CodexDriver::queueNoticeLocked(OutboundBatch &batch, std::string severity, std::string text, bool willRetry)
{
    if (text.empty()) return;
    auto cb = onNoticeEmitted;
    if (!cb) return;
    NoticeEvent ev{std::move(severity), std::move(text), willRetry};
    batch.events.push_back([cb = std::move(cb), ev = std::move(ev)]() { cb(ev); });
}
void CodexDriver::queueErrorLocked(OutboundBatch &batch, std::string message)
{
    auto cb = onErrorOccurred;
    if (!cb) return;
    batch.events.push_back([cb = std::move(cb), message = std::move(message)]() { cb(message); });
}
void CodexDriver::flushOutbound(OutboundBatch &batch)
{
    for (const auto &line : batch.lines) {
        if (m_useCustomWriter) { if (m_customWriter) (void)m_customWriter(line); }
        else { (void)m_proc.writeStdin(line); }
    }
    for (const auto &ev : batch.events) ev();
    batch.lines.clear();
    batch.events.clear();
}

void CodexDriver::resetTurnItemTrackingLocked()
{
    m_turnReceivedDelta = m_turnReceivedReasoningDelta = m_hadToolSinceLastAgentDelta = false;
    m_lastDeltaEndedWithNewline = m_lastDeltaEndedWithDoubleNewline = false;
    m_lastAgentMessageItemId.clear(); m_lastReasoningItemId.clear();
    m_streamedAgentMessageItems.clear(); m_streamedReasoningItems.clear();
    m_reasoningItemsWithOutput.clear(); m_streamedReasoningByItem.clear();
}

void CodexDriver::resetSessionStateLocked(bool clearTurnTracking)
{
    m_initialized = m_openingThread = m_pendingThreadOpen = m_interruptPending = m_turnExpected = false;
    resetTurnItemTrackingLocked();
    m_unidentifiedTurnEpochs.clear(); m_activeTurnId.clear();
    m_requestedWorkingDir.clear(); m_requestedResumeThreadId.clear();
    m_pendingWorkingDir.clear(); m_pendingResumeThreadId.clear();
    m_pendingReplies.clear(); m_toolStartTimes.clear();
    if (clearTurnTracking) {
        m_stoppedTurnIds.clear(); m_stoppedTurnOrder.clear();
        m_lastTurnError.clear(); m_stdoutBuf.clear(); m_stderrTail.clear();
    }
}

int CodexDriver::nextRequestIdLocked(ReplyHandler onReply)
{
    const int id = m_nextId++;
    m_pendingReplies.emplace(id, std::move(onReply));
    return id;
}

bool CodexDriver::ensureStarted(const std::string &workingDir)
{
    if (m_useCustomWriter) {
        OutboundBatch batch;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_customRunning) return true;
            m_workingDir = workingDir.empty() ? std::filesystem::current_path().string() : workingDir;
            resetSessionStateLocked(true);
            m_stopping = false;
            m_customRunning = true;
            m_turnStartTime = std::chrono::steady_clock::now();
            queueTraceLocked(batch, "zap", "codex app-server · initialize");
            sendInitializeLocked(batch);
        }
        flushOutbound(batch);
        return true;
    }

    if (m_proc.isRunning()) {
        return true;
    }

    castor::platform::ChildProcessOptions options;
    bool missingBinary = false;
    OutboundBatch errBatch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_customProgram.empty()) {
            options.program = m_customProgram;
            options.args = m_customArgs;
        } else if (!resolveCodexInvocation(options.program, options.args)) {
            missingBinary = true;
            queueErrorLocked(errBatch, "未找到 codex CLI，请确认 PATH 中已安装 codex。");
        } else {
            options.args.emplace_back("app-server");
        }
        if (!missingBinary) {
            m_workingDir = workingDir.empty() ? std::filesystem::current_path().string() : workingDir;
            options.workingDir = std::filesystem::path(m_workingDir);
            options.scrubNoColor = true;
            resetSessionStateLocked(true);
            m_stopping = false;
            m_turnStartTime = std::chrono::steady_clock::now();
        }
    }
    if (missingBinary) {
        flushOutbound(errBatch);
        return false;
    }

    castor::platform::ChildProcessCallbacks cbs;
    cbs.onStdout = [this](std::string_view chunk) { handleStdoutChunk(chunk); };
    cbs.onStderr = [this](std::string_view chunk) { handleStderrChunk(chunk); };
    cbs.onExit = [this](int exitCode) { handleProcessExit(exitCode); };

    std::string startErr;
    if (!m_proc.start(options, std::move(cbs), startErr)) {
        spdlog::warn("Failed to start codex app-server: {}", startErr);
        OutboundBatch batch;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            queueErrorLocked(batch, "启动 codex app-server 失败：" + startErr);
        }
        flushOutbound(batch);
        return false;
    }

    OutboundBatch batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        queueTraceLocked(batch, "zap", "codex app-server · initialize");
        sendInitializeLocked(batch);
    }
    flushOutbound(batch);
    return true;
}

void CodexDriver::sendPrompt(const std::string &workingDir,
                             const std::string &resumeThreadId,
                             const std::string &prompt)
{
    const std::string clean = trimAscii(prompt);
    if (clean.empty()) return;

    bool needRestart = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        needRestart = !workingDir.empty() && !m_workingDir.empty() &&
                      workingDir != m_workingDir && isRunningLocked();
    }
    if (needRestart) {
        stop();
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingPrompt = clean;
        m_turnStartTime = std::chrono::steady_clock::now();
        if (m_unidentifiedTurnEpochs.empty()) {
            m_interruptPending = false;
        }
        if (resumeThreadId != m_threadId) {
            m_resumeThreadId = resumeThreadId;
            m_threadId.clear();
        } else if (resumeThreadId.empty()) {
            m_resumeThreadId.clear();
        }
    }

    if (!ensureStarted(workingDir)) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingPrompt.clear();
        return;
    }

    OutboundBatch batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_initialized) {
            if (m_threadId.empty()) {
                openOrResumeThreadLocked(m_workingDir, m_resumeThreadId, batch);
            } else {
                dispatchPendingPromptLocked(batch);
            }
        }
    }
    flushOutbound(batch);
}

void CodexDriver::sendInitializeLocked(OutboundBatch &batch)
{
    const int id = nextRequestIdLocked([this](std::string_view, std::string_view errJson) {
        OutboundBatch next;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (hasErrorPayload(errJson)) {
                queueErrorLocked(next, "codex initialize 失败：" + extractErrorMessage(errJson));
            } else {
                m_initialized = true;
                next.lines.push_back(encodeInitializedNotification());
                queueTraceLocked(next, "zap", "codex app-server · handshake ready");
                openOrResumeThreadLocked(m_workingDir, m_resumeThreadId, next);
            }
        }
        flushOutbound(next);
    });
    batch.lines.push_back(encodeInitializeRequest(id));
}

void CodexDriver::openOrResumeThreadLocked(const std::string &workDir,
                                           const std::string &resumeThreadId,
                                           OutboundBatch &batch)
{
    const std::string targetDir = workDir.empty() ? m_workingDir : workDir;
    if (m_openingThread) {
        if (resumeThreadId != m_requestedResumeThreadId || targetDir != m_requestedWorkingDir) {
            m_pendingThreadOpen = true;
            m_pendingWorkingDir = targetDir;
            m_pendingResumeThreadId = resumeThreadId;
        } else {
            m_pendingThreadOpen = false;
            m_pendingWorkingDir.clear();
            m_pendingResumeThreadId.clear();
        }
        return;
    }

    m_openingThread = true;
    m_pendingThreadOpen = false;
    m_requestedWorkingDir = targetDir;
    m_requestedResumeThreadId = resumeThreadId;
    m_resumeThreadId = resumeThreadId;
    const bool tryingResume = !resumeThreadId.empty();

    const int id = nextRequestIdLocked(
        [this, tryingResume, targetDir](std::string_view resultJson, std::string_view errJson) {
            OutboundBatch next;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_openingThread = false;

                if (m_pendingThreadOpen) {
                    const std::string nextDir = m_pendingWorkingDir;
                    const std::string nextResume = m_pendingResumeThreadId;
                    m_pendingThreadOpen = false;
                    m_pendingWorkingDir.clear();
                    m_pendingResumeThreadId.clear();
                    m_threadId.clear();
                    openOrResumeThreadLocked(nextDir, nextResume, next);
                } else if (hasErrorPayload(errJson)) {
                    if (tryingResume) {
                        m_resumeThreadId.clear();
                        openOrResumeThreadLocked(targetDir, {}, next);
                    } else {
                        queueErrorLocked(next, "codex thread/start 失败：" + extractErrorMessage(errJson));
                    }
                } else {
                    const ThreadOpenInfo info = parseThreadOpenResult(resultJson);
                    m_threadId = info.threadId;
                    m_reportedModel = info.model;
                    queueTraceLocked(next, "zap", "codex · thread " + truncateBytes(m_threadId, 12));
                    if (auto cb = onThreadOpened) {
                        next.events.push_back([cb = std::move(cb), tid = m_threadId, model = m_reportedModel]() {
                            cb(tid, model);
                        });
                    }
                    dispatchPendingPromptLocked(next);
                }
            }
            flushOutbound(next);
        });
    batch.lines.push_back(encodeThreadOpenRequest(id, targetDir, resumeThreadId));
}

void CodexDriver::recordStoppedTurnLocked(const std::string &turnId)
{
    if (turnId.empty() || m_stoppedTurnIds.contains(turnId)) return;
    while (m_stoppedTurnOrder.size() >= kMaxStoppedTurnIds) {
        m_stoppedTurnIds.erase(m_stoppedTurnOrder.front());
        m_stoppedTurnOrder.pop_front();
    }
    m_stoppedTurnOrder.push_back(turnId);
    m_stoppedTurnIds.insert(turnId);
}

bool CodexDriver::isIgnoredTurnIdLocked(const std::string &turnId) const
{
    if (!turnId.empty() && m_stoppedTurnIds.contains(turnId)) return true;
    return !m_activeTurnId.empty() && !turnId.empty() && turnId != m_activeTurnId;
}

void CodexDriver::refreshPendingInterruptLocked()
{
    m_interruptPending =
        !m_unidentifiedTurnEpochs.empty() && m_unidentifiedTurnEpochs.front() != m_turnEpoch;
}

void CodexDriver::sendTurnInterruptLocked(const std::string &threadId,
                                          const std::string &turnId,
                                          OutboundBatch &batch)
{
    if (turnId.empty()) return;
    const bool alreadyStopped = m_stoppedTurnIds.contains(turnId);
    recordStoppedTurnLocked(turnId);
    if (alreadyStopped || !isRunningLocked() || threadId.empty()) return;
    const int id = nextRequestIdLocked([](std::string_view, std::string_view) {});
    batch.lines.push_back(encodeTurnInterruptRequest(id, threadId, turnId));
}

void CodexDriver::dispatchPendingPromptLocked(OutboundBatch &batch)
{
    if (m_pendingPrompt.empty() || m_threadId.empty()) return;

    const std::string text = std::move(m_pendingPrompt);
    const std::string targetThreadId = m_threadId;
    m_pendingPrompt.clear();
    m_lastTurnError.clear();
    resetTurnItemTrackingLocked();
    if (m_unidentifiedTurnEpochs.empty()) {
        m_interruptPending = false;
    }

    const std::uint64_t reqEpoch = ++m_turnEpoch;
    m_turnExpected = true;
    m_unidentifiedTurnEpochs.push_back(reqEpoch);

    const int id = nextRequestIdLocked(
        [this, reqEpoch, targetThreadId](std::string_view resultJson, std::string_view errJson) {
            OutboundBatch next;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                auto it = std::find(m_unidentifiedTurnEpochs.begin(), m_unidentifiedTurnEpochs.end(), reqEpoch);
                if (it != m_unidentifiedTurnEpochs.end()) m_unidentifiedTurnEpochs.erase(it);
                const bool superseded = (reqEpoch != m_turnEpoch);

                if (hasErrorPayload(errJson)) {
                    if (superseded || m_interruptPending) {
                        refreshPendingInterruptLocked();
                    } else {
                        m_turnExpected = false;
                        queueErrorLocked(next, "codex turn/start 失败：" + extractErrorMessage(errJson));
                    }
                } else {
                    const std::string tid = parseTurnStartId(resultJson);
                    if (superseded || m_interruptPending) {
                        if (!tid.empty()) {
                            sendTurnInterruptLocked(targetThreadId, tid, next);
                            if (m_activeTurnId == tid) m_activeTurnId.clear();
                        }
                        refreshPendingInterruptLocked();
                    } else if (!tid.empty() && !m_stoppedTurnIds.contains(tid)) {
                        m_activeTurnId = tid;
                    }
                }
            }
            flushOutbound(next);
        });
    batch.lines.push_back(encodeTurnStartRequest(id, targetThreadId, text));
}

void CodexDriver::interruptTurn()
{
    OutboundBatch batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingPrompt.clear();
        ++m_turnEpoch;
        m_turnExpected = false;

        if (!isRunningLocked()) {
            m_interruptPending = false;
            m_unidentifiedTurnEpochs.clear();
            m_activeTurnId.clear();
            return;
        }
        if (!m_activeTurnId.empty() && !m_threadId.empty()) {
            const std::string turnId = std::move(m_activeTurnId);
            m_activeTurnId.clear();
            sendTurnInterruptLocked(m_threadId, turnId, batch);
            refreshPendingInterruptLocked();
        } else {
            m_interruptPending = true;
        }
    }
    flushOutbound(batch);
}

void CodexDriver::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = true;
        m_pendingPrompt.clear();
        m_threadId.clear();
        m_resumeThreadId.clear();
        resetSessionStateLocked(true);
        if (m_useCustomWriter) m_customRunning = false;
    }
    if (!m_useCustomWriter) {
        m_proc.stop(1200, 800);
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stopping = false;
}

void CodexDriver::feedOutputForTesting(std::string_view chunk)
{
    handleStdoutChunk(chunk);
}

void CodexDriver::flushCoalescedDeltaLocked(std::string &coalescedDelta,
                                            int &coalescedCount,
                                            OutboundBatch &batch)
{
    if (coalescedDelta.empty()) return;
    if (auto cb = onDeltaReceived) {
        batch.events.push_back([cb = std::move(cb), text = std::move(coalescedDelta)]() { cb(text); });
    }
    coalescedDelta.clear();
    coalescedCount = 0;
}

void CodexDriver::handleStdoutChunk(std::string_view chunk)
{
    for (;;) {
        OutboundBatch batch;
        ReplyHandler replyCb;
        std::string replyResult;
        std::string replyError;
        bool hasMoreLines = false;

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!chunk.empty()) {
                m_stdoutBuf.append(chunk);
                chunk = {};
            }

            std::string coalescedDelta;
            int coalescedCount = 0;

            for (;;) {
                const std::size_t nl = m_stdoutBuf.find('\n');
                if (nl == std::string::npos) break;
                const std::string line = trimAscii(std::string_view(m_stdoutBuf.data(), nl));
                m_stdoutBuf.erase(0, nl + 1);
                if (line.empty()) continue;

                IncomingMessage msg = parseIncomingLine(line);
                if (msg.kind == IncomingKind::Invalid) continue;

                if (msg.kind == IncomingKind::Response) {
                    flushCoalescedDeltaLocked(coalescedDelta, coalescedCount, batch);
                    auto it = m_pendingReplies.find(msg.responseId);
                    if (it != m_pendingReplies.end()) {
                        replyCb = std::move(it->second);
                        m_pendingReplies.erase(it);
                        replyResult = std::move(msg.resultJson);
                        replyError = std::move(msg.errorJson);
                    }
                    hasMoreLines = (m_stdoutBuf.find('\n') != std::string::npos);
                    break;
                }

                handleParsedMessageLocked(msg, coalescedDelta, coalescedCount, batch);
            }

            flushCoalescedDeltaLocked(coalescedDelta, coalescedCount, batch);
        }

        flushOutbound(batch);
        if (replyCb) {
            replyCb(replyResult, replyError);
        }
        if (!hasMoreLines) {
            break;
        }
    }
}

void CodexDriver::handleParsedMessageLocked(const IncomingMessage &msg,
                                            std::string &coalescedDelta,
                                            int &coalescedCount,
                                            OutboundBatch &batch)
{
    if (msg.kind == IncomingKind::SuppressedNotification) return;
    if (msg.kind == IncomingKind::ReverseRequest) {
        flushCoalescedDeltaLocked(coalescedDelta, coalescedCount, batch);
        const bool autoApprove = (m_approvalPolicy == "never")
            || (m_approvalPolicy == "auto-edit" && msg.method.find("fileChange") != std::string::npos);
        queueTraceLocked(batch, "tools",
                         "codex request: " + msg.method + (autoApprove ? " (auto-approved)" : " (safe decline)"));
        batch.lines.push_back(autoApprove ? encodeReverseAcceptReply(msg.rawIdJson)
                                          : encodeReverseDeclineReply(msg.rawIdJson));
        return;
    }
    if (msg.kind == IncomingKind::ReasoningSummaryPartAdded) {
        if (isIgnoredTurnIdLocked(msg.turnId)) return;
        const std::string key = msg.itemId.empty() ? std::string("_default") : msg.itemId;
        if (m_reasoningItemsWithOutput.contains(key)) {
            if (auto cb = onReasoningDelta) {
                batch.events.push_back([cb = std::move(cb)]() { cb("\n\n"); });
            }
        }
        return;
    }
    if (msg.kind == IncomingKind::ReasoningDelta) {
        if (isIgnoredTurnIdLocked(msg.turnId) || msg.delta.empty()) return;
        const std::string key = msg.itemId.empty() ? std::string("_default") : msg.itemId;
        const bool switchedItem = m_turnReceivedReasoningDelta && !msg.itemId.empty()
            && !m_lastReasoningItemId.empty() && msg.itemId != m_lastReasoningItemId;
        m_turnReceivedReasoningDelta = true;
        m_lastReasoningItemId = msg.itemId;
        m_streamedReasoningItems.insert(key);
        m_reasoningItemsWithOutput.insert(key);
        m_streamedReasoningByItem[key] += msg.delta;
        if (auto cb = onReasoningDelta) {
            std::string out = switchedItem ? ("\n\n" + msg.delta) : msg.delta;
            batch.events.push_back([cb = std::move(cb), text = std::move(out)]() { cb(text); });
        }
        return;
    }
    if (msg.kind == IncomingKind::ToolOutputDelta || msg.kind == IncomingKind::PlanDelta
        || msg.kind == IncomingKind::FilePatchUpdated) {
        if (isIgnoredTurnIdLocked(msg.turnId) || msg.itemId.empty()) return;
        ToolCallEvent ev;
        ev.id = msg.itemId;
        ev.status = "running";
        if (msg.kind == IncomingKind::PlanDelta) {
            if (msg.delta.empty()) return;
            ev.kind = "plan"; ev.title = "Plan"; ev.outputDelta = msg.delta;
        } else if (msg.kind == IncomingKind::FilePatchUpdated) {
            ev.kind = "file"; ev.detail = msg.itemDetail;
            ev.title = ev.detail.empty() ? "fileChange" : truncateBytes(ev.detail, 96);
        } else {
            if (msg.delta.empty()) return;
            ev.outputDelta = msg.delta;
        }
        if (auto cb = onToolCallUpdated) {
            batch.events.push_back([cb = std::move(cb), ev = std::move(ev)]() { cb(ev); });
        }
        return;
    }
    if (msg.kind == IncomingKind::AgentMessageDelta) {
        if (isIgnoredTurnIdLocked(msg.turnId)
            || (!m_turnExpected && m_activeTurnId.empty())
            || (m_interruptPending && m_activeTurnId.empty())) return;
        if (!msg.delta.empty()) {
            const std::string key = msg.itemId.empty() ? std::string("_default") : msg.itemId;
            const bool switchedItem = !msg.itemId.empty() && !m_lastAgentMessageItemId.empty()
                && msg.itemId != m_lastAgentMessageItemId;
            if (m_turnReceivedDelta && (switchedItem || m_hadToolSinceLastAgentDelta)) {
                coalescedDelta += paragraphSeparatorBetween(
                    m_lastDeltaEndedWithNewline, m_lastDeltaEndedWithDoubleNewline, msg.delta);
            }
            m_turnReceivedDelta = true;
            m_hadToolSinceLastAgentDelta = false;
            if (!msg.itemId.empty()) m_lastAgentMessageItemId = msg.itemId;
            m_streamedAgentMessageItems.insert(key);
            coalescedDelta += msg.delta;
            m_lastDeltaEndedWithNewline = coalescedDelta.ends_with('\n');
            m_lastDeltaEndedWithDoubleNewline = coalescedDelta.ends_with("\n\n");
            ++coalescedCount;
            if (coalescedDelta.size() >= kMaxMergedDeltaChars || coalescedCount >= kMaxMergedDeltaRecords) {
                flushCoalescedDeltaLocked(coalescedDelta, coalescedCount, batch);
            }
        }
        return;
    }
    flushCoalescedDeltaLocked(coalescedDelta, coalescedCount, batch);
    if (msg.kind == IncomingKind::TokenUsageUpdated) {
        if (!msg.turnId.empty() && m_stoppedTurnIds.contains(msg.turnId)) return;
        if (auto cb = onTokenUsageUpdated) {
            const auto &u = msg.tokenUsage;
            batch.events.push_back([cb = std::move(cb), u]() {
                cb(u.inputTokens, u.outputTokens, u.cachedInputTokens, u.reasoningOutputTokens, u.totalTokens, u.modelContextWindow);
            });
        }
        return;
    }
    if (msg.kind == IncomingKind::ThreadCompacted) {
        queueNoticeLocked(batch, "info", msg.errorMessage.empty() ? "上下文已压缩" : msg.errorMessage);
        return;
    }
    if (msg.kind == IncomingKind::ModelRerouted) {
        if (!msg.toModel.empty()) m_reportedModel = msg.toModel;
        queueNoticeLocked(batch, "info", msg.errorMessage.empty() ? formatModelReroutedNotice(msg.fromModel, msg.toModel) : msg.errorMessage);
        return;
    }
    if (msg.kind == IncomingKind::TurnPlanUpdated) {
        if (isIgnoredTurnIdLocked(msg.turnId) || msg.itemText.empty()) return;
        if (auto cb = onToolCallUpdated) {
            ToolCallEvent ev;
            ev.id = msg.turnId.empty() ? "turn-plan" : ("turn-plan:" + msg.turnId);
            ev.kind = "plan"; ev.title = "Plan"; ev.status = "completed";
            ev.output = truncateBytes(msg.itemText, 16384);
            batch.events.push_back([cb = std::move(cb), ev = std::move(ev)]() { cb(ev); });
        }
        return;
    }
    if (msg.kind == IncomingKind::TurnStarted) {
        if (!msg.turnId.empty() && m_stoppedTurnIds.contains(msg.turnId)) return;
        std::uint64_t startedEpoch = 0;
        if (!m_unidentifiedTurnEpochs.empty()) { startedEpoch = m_unidentifiedTurnEpochs.front(); m_unidentifiedTurnEpochs.pop_front(); }
        if ((startedEpoch != 0 && startedEpoch != m_turnEpoch) || m_interruptPending || !m_turnExpected) {
            if (!msg.turnId.empty()) { sendTurnInterruptLocked(m_threadId, msg.turnId, batch); if (m_activeTurnId == msg.turnId) m_activeTurnId.clear(); }
            refreshPendingInterruptLocked();
            return;
        }
        if (!msg.turnId.empty()) m_activeTurnId = msg.turnId;
        m_lastTurnError.clear();
        resetTurnItemTrackingLocked();
        return;
    }
    if (msg.kind == IncomingKind::ItemStarted || msg.kind == IncomingKind::ItemCompleted) {
        if (isIgnoredTurnIdLocked(msg.turnId)
            || (!m_turnExpected && m_activeTurnId.empty())
            || (m_interruptPending && m_activeTurnId.empty())) return;
        const bool completed = (msg.kind == IncomingKind::ItemCompleted);
        if (completed && msg.itemType == "agentMessage" && !msg.itemText.empty()) {
            const std::string key = msg.itemId.empty() ? std::string("_default") : msg.itemId;
            if (!m_streamedAgentMessageItems.contains(key) && !(msg.itemId.empty() && m_turnReceivedDelta)) {
                std::string text = m_turnReceivedDelta
                    ? (paragraphSeparatorBetween(m_lastDeltaEndedWithNewline, m_lastDeltaEndedWithDoubleNewline, msg.itemText) + msg.itemText)
                    : msg.itemText;
                m_turnReceivedDelta = true;
                m_hadToolSinceLastAgentDelta = false;
                if (!msg.itemId.empty()) m_lastAgentMessageItemId = msg.itemId;
                m_streamedAgentMessageItems.insert(key);
                m_lastDeltaEndedWithNewline = text.ends_with('\n');
                m_lastDeltaEndedWithDoubleNewline = text.ends_with("\n\n");
                if (auto cb = onDeltaReceived) {
                    batch.events.push_back([cb = std::move(cb), text = std::move(text)]() { cb(text); });
                }
            }
        } else if (completed && msg.itemType == "reasoning" && !msg.itemText.empty()) {
            const std::string key = msg.itemId.empty() ? std::string("_default") : msg.itemId;
            const bool alreadyStreamed = m_streamedReasoningItems.contains(key)
                || (msg.itemId.empty() && m_turnReceivedReasoningDelta);
            if (!alreadyStreamed) {
                const bool hadPrior = !m_reasoningItemsWithOutput.empty();
                m_turnReceivedReasoningDelta = true;
                m_lastReasoningItemId = msg.itemId;
                m_reasoningItemsWithOutput.insert(key);
                if (auto cb = onReasoningDelta) {
                    std::string text = hadPrior ? ("\n\n" + msg.itemText) : msg.itemText;
                    batch.events.push_back([cb = std::move(cb), text = std::move(text)]() { cb(text); });
                }
            } else if (!msg.itemReasoningContent.empty()
                       && m_streamedReasoningByItem[key].find(msg.itemReasoningContent) == std::string::npos) {
                m_streamedReasoningByItem[key] += "\n\n" + msg.itemReasoningContent;
                if (auto cb = onReasoningDelta) {
                    batch.events.push_back([cb = std::move(cb), text = "\n\n" + msg.itemReasoningContent]() { cb(text); });
                }
            }
        } else if (completed && msg.itemType == "contextCompaction") {
            queueNoticeLocked(batch, "info", "上下文已压缩");
        } else if (isCodexTimelineToolItem(msg.itemType)) {
            if (m_turnReceivedDelta) m_hadToolSinceLastAgentDelta = true;
            std::string dur;
            const std::string itemKey = msg.itemId.empty()
                ? (msg.itemType + ":" + truncateBytes(msg.itemDetail, 40)) : msg.itemId;
            if (!completed) {
                m_toolStartTimes[itemKey] = std::chrono::steady_clock::now();
            } else if (msg.hasItemDurationMs && msg.itemDurationMs > 0) {
                dur = formatElapsedSeconds(msg.itemDurationMs);
                m_toolStartTimes.erase(itemKey);
            } else if (auto it = m_toolStartTimes.find(itemKey); it != m_toolStartTimes.end()) {
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - it->second).count();
                dur = formatElapsedSeconds(std::max<std::int64_t>(0, ms));
                m_toolStartTimes.erase(it);
            }
            ToolCallEvent ev;
            populateTimelineToolEvent(ev, msg, completed, std::move(dur));
            if (auto cb = onToolCallUpdated) batch.events.push_back([cb = std::move(cb), ev = std::move(ev)]() { cb(ev); });
        }
        return;
    }
    if (msg.kind == IncomingKind::TurnCompleted) {
        if (!msg.turnId.empty() && m_stoppedTurnIds.contains(msg.turnId)) return;
        if (!m_activeTurnId.empty() && !msg.turnId.empty() && msg.turnId != m_activeTurnId) return;
        if (m_activeTurnId.empty() && !m_turnExpected) return;
        if (m_interruptPending && m_activeTurnId.empty()) {
            if (!msg.turnId.empty()) recordStoppedTurnLocked(msg.turnId);
            if (!m_unidentifiedTurnEpochs.empty() && m_unidentifiedTurnEpochs.front() != m_turnEpoch) {
                m_unidentifiedTurnEpochs.pop_front();
            }
            refreshPendingInterruptLocked();
            return;
        }
        std::string errDetail = formatTurnFailureFallback(msg.errorMessage, msg.turnStatus, m_lastTurnError);
        m_activeTurnId.clear(); m_turnExpected = false; m_lastTurnError.clear();
        queueTraceLocked(batch, "zap", "codex · turn " + msg.turnStatus);
        if (auto cb = onTurnCompleted) {
            batch.events.push_back([cb = std::move(cb), status = msg.turnStatus, errDetail = std::move(errDetail)]() {
                cb(status, errDetail);
            });
        }
        return;
    }
    if (msg.kind == IncomingKind::WarningNotification) {
        if (!msg.turnId.empty() && isIgnoredTurnIdLocked(msg.turnId)) return;
        queueNoticeLocked(batch, msg.warningSeverity.empty() ? "warning" : msg.warningSeverity, msg.errorMessage);
        return;
    }
    if (msg.kind == IncomingKind::ErrorNotification) {
        if (isIgnoredTurnIdLocked(msg.turnId) || msg.errorMessage.empty()) return;
        queueNoticeLocked(batch, msg.willRetry ? "warning" : "error", msg.errorMessage, msg.willRetry);
        if (msg.willRetry) queueTraceLocked(batch, "zap", "codex retry: " + truncateBytes(msg.errorMessage, 72));
        else if (!m_activeTurnId.empty() || m_turnExpected) {
            m_lastTurnError = msg.errorMessage;
            queueTraceLocked(batch, "zap", "codex error: " + truncateBytes(msg.errorMessage, 72));
        } else queueErrorLocked(batch, msg.errorMessage);
    }
}

void CodexDriver::handleStderrChunk(std::string_view chunk)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stderrTail.append(chunk);
    if (m_stderrTail.size() > kMaxStderrTailBytes) m_stderrTail.erase(0, m_stderrTail.size() - kMaxStderrTailBytes);
}

void CodexDriver::handleProcessExit(int exitCode)
{
    OutboundBatch batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const bool stopping = m_stopping;
        const std::string stderrText = trimAscii(m_stderrTail);
        m_threadId.clear();
        resetSessionStateLocked(false);
        if (stopping) return;
        if (exitCode != 0 && !stderrText.empty()) {
            queueErrorLocked(batch, "codex app-server 退出(" + std::to_string(exitCode) + ")：" + truncateBytes(stderrText, 200));
        }
        if (auto cb = onProcessStopped) batch.events.push_back(std::move(cb));
    }
    flushOutbound(batch);
}
