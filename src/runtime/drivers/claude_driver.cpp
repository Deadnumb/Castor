#include "runtime/drivers/claude_driver.h"
#include "runtime/drivers/claude_protocol.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <filesystem>
#include <utility>

namespace {

using namespace castor::claude;

constexpr std::size_t kMaxMergedDeltaChars = 64 * 1024;
constexpr int kMaxMergedDeltaRecords = 256;
constexpr std::size_t kMaxStderrTailBytes = 4096;

} // namespace

bool ClaudeDriver::resolveClaudeInvocation(std::string &outProgram,
                                           std::vector<std::string> &outPrefixArgs)
{
    return castor::platform::resolveAgentExecutable("claude", outProgram, outPrefixArgs);
}

ClaudeDriver::ClaudeDriver()
    : m_turnStartTime(std::chrono::steady_clock::now())
{
}

ClaudeDriver::ClaudeDriver(LineWriter customWriter)
    : m_customWriter(std::move(customWriter))
    , m_useCustomWriter(true)
    , m_turnStartTime(std::chrono::steady_clock::now())
{
}

ClaudeDriver::~ClaudeDriver()
{
    stop();
}

void ClaudeDriver::setCallbacks(Callbacks callbacks)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callbacks = std::move(callbacks);
}

bool ClaudeDriver::isRunning() const noexcept
{
    if (m_useCustomWriter) {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_customRunning;
    }
    return m_proc.isRunning();
}

bool ClaudeDriver::isRunningLocked() const noexcept
{
    return m_useCustomWriter ? m_customRunning : m_proc.isRunning();
}

std::string ClaudeDriver::sessionId() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sessionId;
}

std::string ClaudeDriver::reportedModel() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_reportedModel;
}

void ClaudeDriver::setCustomCommand(std::string program, std::vector<std::string> args)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_customProgram = std::move(program);
    m_customArgs = std::move(args);
}

void ClaudeDriver::setApprovalPolicy(std::string policy)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_approvalPolicy = std::move(policy);
}

std::string ClaudeDriver::elapsedMsLocked() const
{
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - m_turnStartTime).count();
    return formatElapsedSeconds(std::max<std::int64_t>(0, ms));
}

void ClaudeDriver::resetTurnStateLocked()
{
    m_turnReceivedTextDelta = false;
    m_turnReceivedThinkingDelta = false;
    m_turnEmittedAssistantText = false;
    m_thinkingWithOutput = false;
    m_streamedThinkingIndices.clear();
    m_toolStartTimes.clear();
    m_toolKinds.clear();
    m_toolTitles.clear();
    m_toolDetails.clear();
    m_pendingUsage = {};
}

void ClaudeDriver::queueTraceLocked(OutboundBatch &batch, std::string icon, std::string text)
{
    auto cb = m_callbacks.onTrace;
    if (!cb) return;
    std::string elapsed = elapsedMsLocked();
    batch.events.push_back(
        [cb = std::move(cb), icon = std::move(icon), text = std::move(text), elapsed = std::move(elapsed)]() {
            cb(icon, text, elapsed);
        });
}

void ClaudeDriver::queueNoticeLocked(OutboundBatch &batch,
                                     std::string severity,
                                     std::string text,
                                     bool willRetry)
{
    if (text.empty()) return;
    auto cb = m_callbacks.onNotice;
    if (!cb) return;
    NoticeEvent ev{std::move(severity), std::move(text), willRetry};
    batch.events.push_back([cb = std::move(cb), ev = std::move(ev)]() { cb(ev); });
}

void ClaudeDriver::queueErrorLocked(OutboundBatch &batch, std::string message)
{
    auto cb = m_callbacks.onError;
    if (!cb) return;
    batch.events.push_back([cb = std::move(cb), message = std::move(message)]() { cb(message); });
}

void ClaudeDriver::queueTokenUsageLocked(OutboundBatch &batch, std::int64_t explicitContextWindow)
{
    if (!m_pendingUsage.hasAny && explicitContextWindow <= 0) return;
    auto cb = m_callbacks.onTokenUsage;
    if (!cb) return;
    const std::int64_t inputTok = m_pendingUsage.inputTokens;
    const std::int64_t outputTok = m_pendingUsage.outputTokens;
    const std::int64_t cachedTok = m_pendingUsage.cachedInputTokens;
    const std::int64_t cacheCreateTok = m_pendingUsage.cacheCreationInputTokens;
    const std::int64_t totalTok = inputTok + outputTok + cachedTok + cacheCreateTok;
    const std::int64_t win = explicitContextWindow > 0 ? explicitContextWindow : m_pendingUsage.modelContextWindow;
    if (explicitContextWindow > 0) m_pendingUsage.modelContextWindow = explicitContextWindow;
    batch.events.push_back([cb = std::move(cb), inputTok, outputTok, cachedTok, totalTok, win]() {
        cb(inputTok, outputTok, cachedTok, 0, totalTok, win);
    });
}

void ClaudeDriver::flushCoalescedDeltaLocked(std::string &coalescedDelta,
                                             int &coalescedCount,
                                             OutboundBatch &batch)
{
    if (coalescedDelta.empty()) return;
    if (auto cb = m_callbacks.onDelta) {
        batch.events.push_back([cb = std::move(cb), text = std::move(coalescedDelta)]() { cb(text); });
    }
    coalescedDelta.clear();
    coalescedCount = 0;
}

void ClaudeDriver::flushOutbound(OutboundBatch &batch)
{
    for (const auto &line : batch.lines) {
        if (m_useCustomWriter) {
            if (m_customWriter) (void)m_customWriter(line);
        } else {
            (void)m_proc.writeStdin(line);
        }
    }
    for (const auto &ev : batch.events) {
        ev();
    }
    batch.lines.clear();
    batch.events.clear();
}

bool ClaudeDriver::spawnProcessLocked(const std::string &workDir,
                                      const std::string &resumeId,
                                      const std::string &model,
                                      const std::string &effort,
                                      castor::platform::ChildProcessOptions &outOpts,
                                      OutboundBatch &errBatch)
{
    if (!m_customProgram.empty()) {
        outOpts.program = m_customProgram;
        outOpts.args = m_customArgs;
    } else if (!resolveClaudeInvocation(outOpts.program, outOpts.args)) {
        queueErrorLocked(errBatch, "未找到 claude CLI，请确认 PATH 中已安装 claude。");
        return false;
    } else {
        const auto flags = buildLaunchArgs(LaunchOptions{resumeId, model, effort});
        outOpts.args.insert(outOpts.args.end(), flags.begin(), flags.end());
    }

    outOpts.workingDir = std::filesystem::path(workDir);
    outOpts.scrubNoColor = true;
    return true;
}

bool ClaudeDriver::startTurn(const TurnRequest &req)
{
    const std::string cleanPrompt = trimAscii(req.prompt);
    if (cleanPrompt.empty()) return false;

    const std::string targetDir = req.workingDir.empty()
        ? std::filesystem::current_path().string()
        : req.workingDir;
    const std::string cleanResume = trimAscii(req.resumeSessionId);
    const std::string cleanModel = trimAscii(req.model);
    const std::string cleanEffort = trimAscii(req.effort);

    bool needRestart = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (isRunningLocked()) {
            const bool dirChanged = !m_workingDir.empty() && targetDir != m_workingDir;
            const bool modelChanged = cleanModel != m_activeModel;
            const bool effortChanged = cleanEffort != m_activeEffort;
            const bool sessionMismatch = !cleanResume.empty() && cleanResume != m_sessionId;
            needRestart = dirChanged || modelChanged || effortChanged || sessionMismatch;
        }
    }
    if (needRestart) {
        stop();
    }

    if (m_useCustomWriter) {
        OutboundBatch batch;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = false;
            m_customRunning = true;
            m_workingDir = targetDir;
            m_activeModel = cleanModel;
            m_activeEffort = cleanEffort;
            if (!cleanResume.empty()) m_sessionId = cleanResume;
            resetTurnStateLocked();
            m_turnActive = true;
            m_turnStartTime = std::chrono::steady_clock::now();
            ++m_turnEpoch;
            queueTraceLocked(batch, "zap", "claude code · turn start");
            if (auto cb = m_callbacks.onTurnStarted) {
                batch.events.push_back(std::move(cb));
            }
            batch.lines.push_back(encodeUserMessage(cleanPrompt));
        }
        flushOutbound(batch);
        return true;
    }

    bool spawned = false;
    if (!m_proc.isRunning()) {
        castor::platform::ChildProcessOptions options;
        OutboundBatch errBatch;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!spawnProcessLocked(targetDir, cleanResume, cleanModel, cleanEffort, options, errBatch)) {
                spawned = false;
            } else {
                m_workingDir = targetDir;
                m_activeModel = cleanModel;
                m_activeEffort = cleanEffort;
                m_sessionId = cleanResume;
                m_stdoutBuf.clear();
                m_stderrTail.clear();
                m_stopping = false;
                spawned = true;
            }
        }
        if (!spawned) {
            flushOutbound(errBatch);
            return false;
        }

        castor::platform::ChildProcessCallbacks cbs;
        cbs.onStdout = [this](std::string_view chunk) { handleStdoutChunk(chunk); };
        cbs.onStderr = [this](std::string_view chunk) { handleStderrChunk(chunk); };
        cbs.onExit = [this](int exitCode) { handleProcessExit(exitCode); };

        std::string startErr;
        if (!m_proc.start(options, std::move(cbs), startErr)) {
            spdlog::warn("Failed to start claude CLI: {}", startErr);
            OutboundBatch batch;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                queueErrorLocked(batch, "启动 claude CLI 失败：" + startErr);
            }
            flushOutbound(batch);
            return false;
        }
    }

    OutboundBatch batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        resetTurnStateLocked();
        m_turnActive = true;
        m_turnStartTime = std::chrono::steady_clock::now();
        ++m_turnEpoch;
        queueTraceLocked(batch, "zap", "claude code · turn start");
        if (auto cb = m_callbacks.onTurnStarted) {
            batch.events.push_back(std::move(cb));
        }
        batch.lines.push_back(encodeUserMessage(cleanPrompt));
    }
    flushOutbound(batch);
    return true;
}

void ClaudeDriver::cancelTurn()
{
    std::string preservedSessionId;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ++m_turnEpoch;
        m_turnActive = false;
        resetTurnStateLocked();
        preservedSessionId = m_sessionId;
        if (m_useCustomWriter) {
            return;
        }
        m_stopping = true;
    }
    m_proc.stop(800, 600);
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stopping = false;
    m_stdoutBuf.clear();
    m_stderrTail.clear();
    m_sessionId = std::move(preservedSessionId);
}

void ClaudeDriver::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = true;
        ++m_turnEpoch;
        m_turnActive = false;
        resetTurnStateLocked();
        m_stdoutBuf.clear();
        m_stderrTail.clear();
        m_sessionId.clear();
        m_workingDir.clear();
        if (m_useCustomWriter) m_customRunning = false;
    }
    if (!m_useCustomWriter) {
        m_proc.stop(1200, 800);
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stopping = false;
}

void ClaudeDriver::injectSyntheticNdjsonForTesting(const std::string &ndjsonLines)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_turnActive) {
            m_turnActive = true;
            m_turnStartTime = std::chrono::steady_clock::now();
            resetTurnStateLocked();
        }
    }
    std::string buffer = ndjsonLines;
    if (!buffer.empty() && buffer.back() != '\n') {
        buffer.push_back('\n');
    }
    handleStdoutChunk(buffer);
}

void ClaudeDriver::handleStdoutChunk(std::string_view chunk)
{
    OutboundBatch batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!chunk.empty()) {
            m_stdoutBuf.append(chunk);
        }

        std::string coalescedDelta;
        int coalescedCount = 0;

        for (;;) {
            const std::size_t nl = m_stdoutBuf.find('\n');
            if (nl == std::string::npos) break;
            const std::string line = trimAscii(std::string_view(m_stdoutBuf.data(), nl));
            m_stdoutBuf.erase(0, nl + 1);
            if (line.empty()) continue;

            const IncomingMessage msg = parseIncomingLine(line);
            if (msg.kind == IncomingKind::Invalid || msg.kind == IncomingKind::Suppressed) {
                continue;
            }
            handleParsedMessageLocked(msg, coalescedDelta, coalescedCount, batch);
        }

        flushCoalescedDeltaLocked(coalescedDelta, coalescedCount, batch);
    }
    flushOutbound(batch);
}

void ClaudeDriver::handleParsedMessageLocked(const IncomingMessage &msg,
                                             std::string &coalescedDelta,
                                             int &coalescedCount,
                                             OutboundBatch &batch)
{
    if (msg.kind == IncomingKind::TextDelta) {
        if (!m_turnActive || msg.delta.empty()) return;
        m_turnReceivedTextDelta = true;
        coalescedDelta += msg.delta;
        ++coalescedCount;
        if (coalescedDelta.size() >= kMaxMergedDeltaChars || coalescedCount >= kMaxMergedDeltaRecords) {
            flushCoalescedDeltaLocked(coalescedDelta, coalescedCount, batch);
        }
        return;
    }

    if (msg.kind == IncomingKind::ThinkingDelta) {
        if (!m_turnActive || msg.delta.empty()) return;
        m_turnReceivedThinkingDelta = true;
        m_thinkingWithOutput = true;
        if (msg.contentBlockIndex >= 0) {
            m_streamedThinkingIndices.insert(msg.contentBlockIndex);
        }
        if (auto cb = m_callbacks.onReasoningDelta) {
            batch.events.push_back([cb = std::move(cb), text = msg.delta]() { cb(text); });
        }
        return;
    }

    flushCoalescedDeltaLocked(coalescedDelta, coalescedCount, batch);

    if (msg.kind == IncomingKind::SystemInit) {
        if (!msg.sessionId.empty()) m_sessionId = msg.sessionId;
        if (!msg.model.empty()) m_reportedModel = msg.model;
        queueTraceLocked(batch, "zap",
                         "claude · session " + truncateBytes(m_sessionId, 12));
        if (auto cb = m_callbacks.onThreadReady) {
            batch.events.push_back([cb = std::move(cb), sid = m_sessionId, model = m_reportedModel]() {
                cb(sid, model);
            });
        }
        return;
    }

    if (msg.kind == IncomingKind::SystemNotice) {
        if (!msg.errorMessage.empty()) {
            queueNoticeLocked(batch,
                              msg.noticeSeverity.empty() ? "info" : msg.noticeSeverity,
                              msg.errorMessage,
                              msg.willRetry);
        }
        if (msg.willRetry) {
            queueTraceLocked(batch, "zap", "claude retry: " + truncateBytes(msg.errorMessage, 72));
        }
        return;
    }

    if (msg.kind == IncomingKind::MessageStart) {
        if (!msg.model.empty()) m_reportedModel = msg.model;
        if (msg.tokenUsage.hasUsage) {
            m_pendingUsage.inputTokens = msg.tokenUsage.inputTokens;
            m_pendingUsage.cachedInputTokens = msg.tokenUsage.cachedInputTokens;
            m_pendingUsage.cacheCreationInputTokens = msg.tokenUsage.cacheCreationInputTokens;
            m_pendingUsage.hasAny = true;
        }
        return;
    }

    if (msg.kind == IncomingKind::MessageDelta) {
        if (msg.tokenUsage.hasUsage) {
            if (msg.tokenUsage.outputTokens > 0) {
                m_pendingUsage.outputTokens = msg.tokenUsage.outputTokens;
            }
            if (msg.tokenUsage.inputTokens > 0) {
                m_pendingUsage.inputTokens = msg.tokenUsage.inputTokens;
            }
            m_pendingUsage.hasAny = true;
            queueTokenUsageLocked(batch, 0);
        }
        return;
    }

    if (msg.kind == IncomingKind::AssistantMessage) {
        if (!m_turnActive) return;
        if (!msg.model.empty()) m_reportedModel = msg.model;
        int thinkingOrdinal = 0;
        for (const auto &block : msg.blocks) {
            if (block.type == ContentBlock::Type::ToolUse) {
                const std::string key = block.id.empty()
                    ? (block.name + ":" + truncateBytes(block.detail, 40))
                    : block.id;
                m_toolStartTimes[key] = std::chrono::steady_clock::now();
                m_toolKinds[key] = block.toolKind;
                m_toolTitles[key] = block.title;
                m_toolDetails[key] = block.detail;
                if (auto cb = m_callbacks.onToolEvent) {
                    ToolCallEvent ev;
                    ev.id = key;
                    ev.kind = block.toolKind;
                    ev.title = block.title;
                    ev.detail = block.detail;
                    ev.status = "running";
                    batch.events.push_back([cb = std::move(cb), ev = std::move(ev)]() { cb(ev); });
                }
            } else if (block.type == ContentBlock::Type::Thinking) {
                const bool streamedThis = m_streamedThinkingIndices.contains(thinkingOrdinal)
                    || m_turnReceivedThinkingDelta;
                ++thinkingOrdinal;
                if (!streamedThis && !block.text.empty()) {
                    const std::string text = m_thinkingWithOutput ? ("\n\n" + block.text) : block.text;
                    m_thinkingWithOutput = true;
                    m_turnReceivedThinkingDelta = true;
                    if (auto cb = m_callbacks.onReasoningDelta) {
                        batch.events.push_back([cb = std::move(cb), text]() { cb(text); });
                    }
                }
            } else if (block.type == ContentBlock::Type::Text) {
                if (!m_turnReceivedTextDelta && !block.text.empty()) {
                    m_turnEmittedAssistantText = true;
                    if (auto cb = m_callbacks.onDelta) {
                        batch.events.push_back([cb = std::move(cb), text = block.text]() { cb(text); });
                    }
                }
            }
        }
        return;
    }

    if (msg.kind == IncomingKind::ToolResultMessage) {
        if (!m_turnActive) return;
        for (const auto &block : msg.blocks) {
            if (block.type != ContentBlock::Type::ToolResult) continue;
            const std::string &key = block.id;
            std::string dur;
            if (auto it = m_toolStartTimes.find(key); it != m_toolStartTimes.end()) {
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - it->second).count();
                dur = formatElapsedSeconds(std::max<std::int64_t>(0, ms));
                m_toolStartTimes.erase(it);
            }
            if (auto cb = m_callbacks.onToolEvent) {
                ToolCallEvent ev;
                ev.id = key;
                if (auto it = m_toolKinds.find(key); it != m_toolKinds.end()) ev.kind = it->second;
                if (auto it = m_toolTitles.find(key); it != m_toolTitles.end()) ev.title = it->second;
                if (auto it = m_toolDetails.find(key); it != m_toolDetails.end()) ev.detail = it->second;
                ev.output = block.text;
                ev.status = block.isError ? "failed" : "completed";
                ev.durationText = std::move(dur);
                batch.events.push_back([cb = std::move(cb), ev = std::move(ev)]() { cb(ev); });
            }
        }
        return;
    }

    if (msg.kind == IncomingKind::ControlRequest) {
        if (msg.requestId.empty()) return;
        if (msg.requestSubtype == "can_use_tool" || msg.requestSubtype.empty()) {
            const ApprovalDecision decision = evaluateToolApproval(
                m_approvalPolicy, msg.requestToolName, msg.requestInputJson);
            batch.lines.push_back(encodeControlResponse(
                msg.requestId,
                decision.allow,
                msg.requestInputJson,
                decision.allow ? std::string{} : decision.reason));
            queueTraceLocked(batch, "tools",
                             "claude approval: " + msg.requestToolName
                                 + (decision.allow ? " (allowed)" : " (denied)"));
            if (!decision.allow) {
                queueNoticeLocked(batch, "warning", decision.reason);
            }
        } else {
            batch.lines.push_back(encodeControlResponse(
                msg.requestId, false, "{}", "Unsupported control request: " + msg.requestSubtype));
        }
        return;
    }

    if (msg.kind == IncomingKind::Result) {
        if (!msg.sessionId.empty()) m_sessionId = msg.sessionId;
        if (msg.tokenUsage.hasUsage) {
            m_pendingUsage.inputTokens = msg.tokenUsage.inputTokens;
            m_pendingUsage.outputTokens = msg.tokenUsage.outputTokens;
            m_pendingUsage.cachedInputTokens = msg.tokenUsage.cachedInputTokens;
            m_pendingUsage.cacheCreationInputTokens = msg.tokenUsage.cacheCreationInputTokens;
            m_pendingUsage.hasAny = true;
        }
        queueTokenUsageLocked(batch, msg.tokenUsage.hasModelContextWindow ? msg.tokenUsage.modelContextWindow : 0);

        if (!msg.isError && !m_turnReceivedTextDelta && !m_turnEmittedAssistantText && !msg.resultText.empty()) {
            if (auto cb = m_callbacks.onDelta) {
                batch.events.push_back([cb = std::move(cb), text = msg.resultText]() { cb(text); });
            }
        }

        const bool wasActive = m_turnActive;
        m_turnActive = false;
        if (!wasActive) return;

        if (msg.isError) {
            const std::string err = msg.errorMessage.empty() ? "Claude turn failed" : msg.errorMessage;
            queueNoticeLocked(batch, "error", err);
            queueTraceLocked(batch, "zap", "claude · turn failed");
            if (auto cb = m_callbacks.onTurnFailed) {
                batch.events.push_back([cb = std::move(cb), err]() { cb(err); });
            }
            if (auto cb = m_callbacks.onTurnCompleted) {
                batch.events.push_back([cb = std::move(cb), err]() { cb("failed", err); });
            }
        } else {
            queueTraceLocked(batch, "zap", "claude · turn completed");
            if (auto cb = m_callbacks.onTurnCompleted) {
                batch.events.push_back([cb = std::move(cb)]() { cb("completed", std::string{}); });
            }
        }
        return;
    }

    if (msg.kind == IncomingKind::ToolUseSummary && !msg.resultText.empty()) {
        queueTraceLocked(batch, "tools", truncateBytes(msg.resultText, 96));
    } else if (msg.kind == IncomingKind::ToolProgress && !msg.resultText.empty()) {
        queueTraceLocked(batch, "tools", "claude tool: " + truncateBytes(msg.resultText, 72));
    }
}

void ClaudeDriver::handleStderrChunk(std::string_view chunk)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stderrTail.append(chunk);
    if (m_stderrTail.size() > kMaxStderrTailBytes) {
        m_stderrTail.erase(0, m_stderrTail.size() - kMaxStderrTailBytes);
    }
}

void ClaudeDriver::handleProcessExit(int exitCode)
{
    OutboundBatch batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const bool stopping = m_stopping;
        const std::string stderrText = trimAscii(m_stderrTail);
        m_turnActive = false;
        resetTurnStateLocked();

        if (stopping) return;
        if (exitCode != 0 && !stderrText.empty()) {
            queueErrorLocked(batch,
                             "claude CLI 退出(" + std::to_string(exitCode) + ")："
                                 + truncateBytes(stderrText, 200));
        }
        if (auto cb = m_callbacks.onProcessExited) {
            batch.events.push_back(std::move(cb));
        }
    }
    flushOutbound(batch);
}
