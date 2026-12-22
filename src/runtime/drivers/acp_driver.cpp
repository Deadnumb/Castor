#include "runtime/drivers/acp_driver.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <filesystem>
#include <utility>

namespace {

using namespace castor::acp;
using JsonValue = castor::json::JsonValue;

constexpr std::size_t kMaxMergedDeltaChars = 64 * 1024;
constexpr int kMaxMergedDeltaRecords = 256;
constexpr std::size_t kMaxStderrTailBytes = 4096;
constexpr std::size_t kMaxToolDetailChars = 200;

} // namespace

AcpDriver::AcpDriver() : m_turnStartTime(std::chrono::steady_clock::now()) {}
AcpDriver::AcpDriver(LineWriter customWriter)
    : m_customWriter(std::move(customWriter)), m_useCustomWriter(true), m_turnStartTime(std::chrono::steady_clock::now()) {}
AcpDriver::~AcpDriver() { stop(); }

void AcpDriver::setCallbacks(Callbacks callbacks)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callbacks = std::move(callbacks);
}
void AcpDriver::setLaunchConfig(LaunchConfig config)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_launch = std::move(config);
}
void AcpDriver::setApprovalPolicy(std::string policy)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_approvalPolicy = std::move(policy);
}

bool AcpDriver::isRunning() const noexcept
{
    if (m_useCustomWriter) { std::lock_guard<std::mutex> lock(m_mutex); return m_customRunning; }
    return m_proc.isRunning();
}
bool AcpDriver::isRunningLocked() const noexcept
{
    return m_useCustomWriter ? m_customRunning : m_proc.isRunning();
}
bool AcpDriver::isSessionReady() const { std::lock_guard<std::mutex> lock(m_mutex); return m_sessionReady; }
std::string AcpDriver::nativeSessionId() const { std::lock_guard<std::mutex> lock(m_mutex); return m_sessionId; }
std::string AcpDriver::reportedModel() const { std::lock_guard<std::mutex> lock(m_mutex); return m_reportedModel; }

std::string AcpDriver::elapsedMsLocked() const
{
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - m_turnStartTime).count();
    return formatElapsedSeconds(std::max<std::int64_t>(0, ms));
}

void AcpDriver::queueTraceLocked(OutboundBatch &batch, std::string icon, std::string text)
{
    auto cb = m_callbacks.onTrace;
    if (!cb) return;
    std::string elapsed = elapsedMsLocked();
    batch.events.push_back([cb = std::move(cb), icon = std::move(icon), text = std::move(text), elapsed = std::move(elapsed)]() {
        cb(icon, text, elapsed);
    });
}
void AcpDriver::queueNoticeLocked(OutboundBatch &batch, std::string severity, std::string text, bool willRetry)
{
    if (text.empty()) return;
    auto cb = m_callbacks.onNotice;
    if (!cb) return;
    NoticeEvent ev{std::move(severity), std::move(text), willRetry};
    batch.events.push_back([cb = std::move(cb), ev = std::move(ev)]() { cb(ev); });
}
void AcpDriver::queueErrorLocked(OutboundBatch &batch, std::string message)
{
    auto cb = m_callbacks.onError;
    if (!cb) return;
    batch.events.push_back([cb = std::move(cb), message = std::move(message)]() { cb(message); });
}
void AcpDriver::flushDeltaCoalescedLocked(std::string &coalescedDelta, int &coalescedCount, OutboundBatch &batch)
{
    if (coalescedDelta.empty()) return;
    if (auto cb = m_callbacks.onDelta) {
        batch.events.push_back([cb = std::move(cb), text = std::move(coalescedDelta)]() { cb(text); });
    }
    coalescedDelta.clear();
    coalescedCount = 0;
}

void AcpDriver::writeResponseLine(const std::string &line)
{
    // Also invoked from queued events outside the lock; the writer choice and
    // writer object are fixed at construction, so reading them here is race-free.
    if (m_useCustomWriter) {
        if (m_customWriter) (void)m_customWriter(line);
    } else {
        (void)m_proc.writeStdin(line);
    }
}

void AcpDriver::flushOutbound(OutboundBatch &batch)
{
    for (const auto &line : batch.lines) writeResponseLine(line);
    for (const auto &ev : batch.events) ev();
    batch.lines.clear();
    batch.events.clear();
}

void AcpDriver::resetSessionStateLocked()
{
    // Deliberately keeps m_pendingPrompt and m_resumeSessionId: callers set them
    // right before triggering (re-)initialization through ensureStarted.
    m_initialized = false;
    m_sessionReady = false;
    m_sessionOpening = false;
    m_turnActive = false;
    m_sessionId.clear();
    m_pendingReplies.clear();
    m_toolCalls.clear();
    m_toolStartTimes.clear();
    m_stdoutBuf.clear();
    m_stderrTail.clear();
}

int AcpDriver::nextRequestIdLocked(ReplyHandler onReply)
{
    const int id = m_nextId++;
    m_pendingReplies.emplace(id, std::move(onReply));
    return id;
}

void AcpDriver::sendRequestLocked(OutboundBatch &batch,
                                  std::string method,
                                  const JsonValue &params,
                                  ReplyHandler onReply)
{
    const int id = nextRequestIdLocked(std::move(onReply));
    batch.lines.push_back(encodeRequest(id, method, params));
}

void AcpDriver::sendInitializeLocked(OutboundBatch &batch)
{
    const JsonValue params = JsonValue::object({
        {"protocolVersion", 1},
        {"clientInfo", JsonValue::object({{"name", "Castor"}, {"version", "0.1.0"}})},
        {"clientCapabilities",
         JsonValue::object({
             {"fs", JsonValue::object({{"readTextFile", false}, {"writeTextFile", false}})},
         })},
    });
    sendRequestLocked(batch, "initialize", params, [this](const JsonValue &msg) {
        OutboundBatch next;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            handleInitializeReplyLocked(msg, next);
        }
        flushOutbound(next);
    });
    queueTraceLocked(batch, "zap", "acp · initialize");
}

void AcpDriver::handleInitializeReplyLocked(const JsonValue &msg, OutboundBatch &batch)
{
    if (hasRpcError(msg)) {
        queueErrorLocked(batch, "acp initialize 失败：" + rpcErrorText(msg));
        return;
    }
    m_initialized = true;
    const JsonValue &result = msg["result"];
    const JsonValue *caps = result.find("agentCapabilities");
    if (caps != nullptr && caps->isObject()) {
        // Missing advertisement keeps the optimistic default so resume still gets a chance.
        m_agentSupportsLoad = caps->getBool("loadSession", m_agentSupportsLoad);
    }
    const std::string model = result["models"].getString("currentModelId");
    if (!model.empty()) m_reportedModel = model;
    queueTraceLocked(batch, "zap", "acp · handshake ready");
    if (!m_resumeSessionId.empty() && m_agentSupportsLoad) {
        sendSessionLoadLocked(batch);
    } else {
        sendSessionNewLocked(batch);
    }
}

void AcpDriver::sendSessionLoadLocked(OutboundBatch &batch)
{
    if (m_sessionOpening) return;
    m_sessionOpening = true;
    const std::string resumeId = m_resumeSessionId;
    const JsonValue params = JsonValue::object({
        {"sessionId", resumeId},
        {"cwd", m_workingDir},
        {"mcpServers", JsonValue::array()},
    });
    sendRequestLocked(batch, "session/load", params, [this, resumeId](const JsonValue &msg) {
        OutboundBatch next;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_sessionOpening = false;
            if (hasRpcError(msg)) {
                // Resume is best-effort: warn non-fatally and start a fresh session.
                queueNoticeLocked(next,
                                  "warning",
                                  "会话恢复失败（" + truncateBytes(rpcErrorText(msg), 120)
                                      + "），已转新建会话。");
                sendSessionNewLocked(next);
            } else {
                m_sessionId = resumeId;
                handleSessionOpenReplyLocked(msg, next);
            }
        }
        flushOutbound(next);
    });
    queueTraceLocked(batch, "zap", "acp · session/load " + truncateBytes(resumeId, 12));
}

void AcpDriver::sendSessionNewLocked(OutboundBatch &batch)
{
    if (m_sessionOpening) return;
    m_sessionOpening = true;
    const JsonValue params = JsonValue::object({
        {"cwd", m_workingDir},
        {"mcpServers", JsonValue::array()},
    });
    sendRequestLocked(batch, "session/new", params, [this](const JsonValue &msg) {
        OutboundBatch next;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_sessionOpening = false;
            if (hasRpcError(msg)) {
                queueErrorLocked(next, "acp session/new 失败：" + rpcErrorText(msg));
                failPendingPromptLocked(next, rpcErrorText(msg));
            } else {
                handleSessionOpenReplyLocked(msg, next);
            }
        }
        flushOutbound(next);
    });
    queueTraceLocked(batch, "zap", "acp · session/new");
}

void AcpDriver::handleSessionOpenReplyLocked(const JsonValue &msg, OutboundBatch &batch)
{
    const JsonValue &result = msg["result"];
    // session/load echoes no sessionId; the requested resume id already rules there.
    std::string sessionId = result.getString("sessionId");
    if (sessionId.empty()) sessionId = m_sessionId;
    if (sessionId.empty()) {
        queueErrorLocked(batch, "acp 会话响应缺少 sessionId");
        failPendingPromptLocked(batch, "session response missing sessionId");
        return;
    }
    if (m_sessionId.empty()) m_sessionId = sessionId;
    m_sessionReady = true;
    m_resumeSessionId.clear();
    const std::string model = result["models"].getString("currentModelId");
    if (!model.empty()) m_reportedModel = model;
    queueTraceLocked(batch, "zap", "acp · session " + truncateBytes(m_sessionId, 12));
    if (auto cb = m_callbacks.onSessionReady) {
        batch.events.push_back([cb = std::move(cb), sid = m_sessionId, model = m_reportedModel]() {
            cb(sid, model);
        });
    }
    dispatchPendingPromptLocked(batch);
}

void AcpDriver::dispatchPendingPromptLocked(OutboundBatch &batch)
{
    if (m_pendingPrompt.empty() || m_sessionId.empty()) return;

    const std::string text = std::move(m_pendingPrompt);
    m_pendingPrompt.clear();
    m_turnActive = true;
    m_turnStartTime = std::chrono::steady_clock::now();
    const JsonValue params = JsonValue::object({
        {"sessionId", m_sessionId},
        {"prompt", JsonValue::array({JsonValue::object({{"type", "text"}, {"text", text}})})},
    });
    sendRequestLocked(batch, "session/prompt", params, [this](const JsonValue &msg) {
        OutboundBatch next;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            handlePromptReplyLocked(msg, next);
        }
        flushOutbound(next);
    });
}

void AcpDriver::failPendingPromptLocked(OutboundBatch &batch, std::string errorDetail)
{
    const bool wasActive = m_turnActive || !m_pendingPrompt.empty();
    m_pendingPrompt.clear();
    m_turnActive = false;
    if (!wasActive) return;
    if (auto cb = m_callbacks.onTurnCompleted) {
        batch.events.push_back(
            [cb = std::move(cb), detail = std::move(errorDetail)]() { cb("failed", detail); });
    }
}

void AcpDriver::handlePromptReplyLocked(const JsonValue &msg, OutboundBatch &batch)
{
    const bool wasActive = m_turnActive;
    m_turnActive = false;
    if (!wasActive) return;
    if (hasRpcError(msg)) {
        const std::string err = rpcErrorText(msg);
        queueNoticeLocked(batch, "error", err);
        if (auto cb = m_callbacks.onTurnCompleted) {
            batch.events.push_back([cb = std::move(cb), err]() { cb("failed", err); });
        }
        return;
    }
    std::string stopReason = msg["result"].getString("stopReason");
    if (stopReason.empty()) stopReason = "end_turn";
    queueTraceLocked(batch, "zap", "acp · turn completed (" + stopReason + ")");
    if (auto cb = m_callbacks.onTurnCompleted) {
        batch.events.push_back([cb = std::move(cb), stopReason]() { cb(stopReason, std::string{}); });
    }
}

bool AcpDriver::ensureStarted(const std::string &workingDir)
{
    if (m_useCustomWriter) {
        OutboundBatch batch;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_customRunning) return true;
            m_workingDir = workingDir.empty() ? std::filesystem::current_path().string() : workingDir;
            resetSessionStateLocked();
            m_stopping = false;
            m_customRunning = true;
            m_turnStartTime = std::chrono::steady_clock::now();
            sendInitializeLocked(batch);
        }
        flushOutbound(batch);
        return true;
    }

    if (m_proc.isRunning()) return true;

    castor::platform::ChildProcessOptions options;
    bool missingBinary = false;
    OutboundBatch errBatch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_launch.program.empty()) {
            options.program = m_launch.program;
            options.args = m_launch.args;
        } else {
            const std::string tool = m_launch.agentId.empty() ? "acp" : m_launch.agentId;
            std::vector<std::string> prefixArgs;
            if (!castor::platform::resolveAgentExecutable(tool, options.program, prefixArgs)) {
                missingBinary = true;
                queueErrorLocked(errBatch,
                                 "未找到 ACP agent 可执行文件（" + tool + "），请确认其已安装并在 PATH 中。");
            } else {
                options.args = std::move(prefixArgs);
                options.args.insert(options.args.end(), m_launch.args.begin(), m_launch.args.end());
            }
        }
        if (!missingBinary) {
            m_workingDir = workingDir.empty() ? std::filesystem::current_path().string() : workingDir;
            options.workingDir = std::filesystem::path(m_workingDir);
            options.scrubNoColor = true;
            resetSessionStateLocked();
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
        spdlog::warn("Failed to start ACP agent: {}", startErr);
        OutboundBatch batch;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            queueErrorLocked(batch, "启动 ACP agent 失败：" + startErr);
        }
        flushOutbound(batch);
        return false;
    }

    OutboundBatch batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        sendInitializeLocked(batch);
    }
    flushOutbound(batch);
    return true;
}

void AcpDriver::sendPrompt(const std::string &workingDir,
                           const std::string &resumeNativeSessionId,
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
        if (m_sessionReady && !resumeNativeSessionId.empty() && resumeNativeSessionId != m_sessionId) {
            // Switch sessions on the live connection without repeating the handshake.
            m_sessionReady = false;
            m_sessionOpening = false;
            m_sessionId.clear();
            m_resumeSessionId = resumeNativeSessionId;
        } else if (!m_sessionReady) {
            m_resumeSessionId = resumeNativeSessionId;
            m_sessionId.clear();
        } else if (resumeNativeSessionId.empty()) {
            m_resumeSessionId.clear();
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
        if (m_initialized && !m_sessionReady && !m_sessionOpening) {
            if (!m_resumeSessionId.empty() && m_agentSupportsLoad) {
                sendSessionLoadLocked(batch);
            } else {
                sendSessionNewLocked(batch);
            }
        } else {
            dispatchPendingPromptLocked(batch);
        }
    }
    flushOutbound(batch);
}

void AcpDriver::cancelTurn()
{
    OutboundBatch batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_turnActive || m_sessionId.empty()) return;
        batch.lines.push_back(
            encodeNotification("session/cancel", JsonValue::object({{"sessionId", m_sessionId}})));
        queueTraceLocked(batch, "zap", "acp · cancel requested");
    }
    flushOutbound(batch);
}

void AcpDriver::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = true;
        m_pendingPrompt.clear();
        m_resumeSessionId.clear();
        resetSessionStateLocked();
        if (m_useCustomWriter) m_customRunning = false;
    }
    if (!m_useCustomWriter) {
        m_proc.stop(1200, 800);
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stopping = false;
}

void AcpDriver::feedOutputForTesting(std::string_view chunk)
{
    handleStdoutChunk(chunk);
}

void AcpDriver::handleStderrChunk(std::string_view chunk)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stderrTail.append(chunk);
    if (m_stderrTail.size() > kMaxStderrTailBytes) {
        m_stderrTail.erase(0, m_stderrTail.size() - kMaxStderrTailBytes);
    }
}

void AcpDriver::handleProcessExit(int exitCode)
{
    OutboundBatch batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const bool stopping = m_stopping;
        const std::string stderrText = trimAscii(m_stderrTail);
        m_initialized = false;
        m_sessionReady = false;
        m_sessionOpening = false;
        m_turnActive = false;
        m_pendingPrompt.clear();
        m_pendingReplies.clear();
        if (stopping) return;
        if (exitCode != 0 && !stderrText.empty()) {
            queueErrorLocked(batch,
                             "ACP agent 退出(" + std::to_string(exitCode) + ")："
                                 + truncateBytes(stderrText, 200));
        }
        if (auto cb = m_callbacks.onProcessStopped) {
            batch.events.push_back(std::move(cb));
        }
    }
    flushOutbound(batch);
}

void AcpDriver::handleStdoutChunk(std::string_view chunk)
{
    for (;;) {
        OutboundBatch batch;
        ReplyHandler replyCb;
        JsonValue replyMsg;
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

                const auto parsed = castor::json::parseJson(line);
                if (!parsed.ok || !parsed.value.isObject()) continue;

                const bool hasId = parsed.value.contains("id");
                const bool hasMethod =
                    parsed.value.contains("method") && parsed.value["method"].isString();
                if (hasId && !hasMethod) {
                    // Responses complete under the lock, but the handler runs after
                    // flushOutbound so callbacks never execute while holding the mutex.
                    auto it = m_pendingReplies.find(parsed.value.getInt("id", -1));
                    if (it != m_pendingReplies.end()) {
                        replyCb = std::move(it->second);
                        m_pendingReplies.erase(it);
                        replyMsg = std::move(parsed.value);
                    }
                    hasMoreLines = (m_stdoutBuf.find('\n') != std::string::npos);
                    break;
                }
                handleParsedMessageLocked(parsed.value, coalescedDelta, coalescedCount, batch);
            }

            flushDeltaCoalescedLocked(coalescedDelta, coalescedCount, batch);
        }

        flushOutbound(batch);
        if (replyCb) {
            replyCb(replyMsg);
        }
        if (!hasMoreLines) {
            break;
        }
    }
}

void AcpDriver::handleParsedMessageLocked(const JsonValue &msg,
                                          std::string &coalescedDelta,
                                          int &coalescedCount,
                                          OutboundBatch &batch)
{
    const bool hasId = msg.contains("id");
    const std::string method = msg.getString("method");

    if (hasId && !method.empty()) {
        flushDeltaCoalescedLocked(coalescedDelta, coalescedCount, batch);
        handleServerRequestLocked(msg, batch);
        return;
    }
    if (!method.empty() && method == "session/update") {
        handleSessionUpdateLocked(msg["params"], coalescedDelta, coalescedCount, batch);
    }
}

void AcpDriver::handleServerRequestLocked(const JsonValue &msg, OutboundBatch &batch)
{
    const JsonValue id = msg["id"];
    const std::string method = msg.getString("method");
    if (method == "session/request_permission") {
        handlePermissionRequestLocked(msg["params"], id, batch);
        return;
    }
    // Filesystem and terminal reverse calls stay refused while the matching
    // client capability is off; an error reply keeps the agent's loop moving.
    batch.lines.push_back(encodeErrorResponse(id, -32601, "Castor does not support " + method));
    queueTraceLocked(batch, "tools", "acp request declined: " + method);
}

void AcpDriver::handlePermissionRequestLocked(const JsonValue &params,
                                              const JsonValue &id,
                                              OutboundBatch &batch)
{
    PermissionRequestEvent request;
    request.sessionId = params.getString("sessionId");
    request.toolCallId = params.getString("toolCallId");
    if (request.toolCallId.empty()) request.toolCallId = params["toolCall"].getString("toolCallId");
    request.title = params.getString("title");
    if (request.title.empty()) request.title = params["toolCall"].getString("title");
    for (const auto &opt : params["options"].asArray()) {
        request.options.push_back(
            PermissionOption{opt.getString("optionId"), opt.getString("name"), opt.getString("kind")});
    }

    if (m_approvalPolicy == "never") {
        std::string chosen;
        for (const std::string_view wanted : {"allow_always", "allow_once"}) {
            const auto it = std::find_if(request.options.begin(), request.options.end(),
                                         [wanted](const PermissionOption &opt) { return opt.kind == wanted; });
            if (it != request.options.end()) {
                chosen = it->optionId;
                break;
            }
        }
        if (chosen.empty()) {
            batch.lines.push_back(encodeSuccessResponse(id, cancelledOutcome()));
            queueTraceLocked(batch, "tools", "acp permission cancelled (no allow option)");
            return;
        }
        batch.lines.push_back(encodeSuccessResponse(id, selectedOutcome(chosen)));
        queueTraceLocked(batch, "tools", "acp permission auto-approved: " + truncateBytes(request.title, 48));
        return;
    }

    auto cb = m_callbacks.onPermissionRequest;
    if (!cb) {
        batch.lines.push_back(encodeSuccessResponse(id, cancelledOutcome()));
        return;
    }
    queueTraceLocked(batch, "tools", "acp permission requested: " + truncateBytes(request.title, 48));
    batch.events.push_back([this, cb = std::move(cb), request, id]() {
        const std::string optionId = cb(request);
        writeResponseLine(encodeSuccessResponse(id, optionId.empty() ? cancelledOutcome()
                                                                     : selectedOutcome(optionId)));
    });
}

void AcpDriver::handleSessionUpdateLocked(const JsonValue &params,
                                          std::string &coalescedDelta,
                                          int &coalescedCount,
                                          OutboundBatch &batch)
{
    const JsonValue &update = params["update"];
    const std::string kind = update.getString("sessionUpdate");

    if (kind == "agent_message_chunk") {
        if (!m_turnActive) return;
        const std::string text = extractContentText(update["content"]);
        if (text.empty()) return;
        coalescedDelta += text;
        ++coalescedCount;
        if (coalescedDelta.size() >= kMaxMergedDeltaChars || coalescedCount >= kMaxMergedDeltaRecords) {
            flushDeltaCoalescedLocked(coalescedDelta, coalescedCount, batch);
        }
        return;
    }
    if (kind == "agent_thought_chunk") {
        if (!m_turnActive) return;
        const std::string text = extractContentText(update["content"]);
        if (text.empty()) return;
        if (auto cb = m_callbacks.onReasoningDelta) {
            batch.events.push_back([cb = std::move(cb), text]() { cb(text); });
        }
        return;
    }

    flushDeltaCoalescedLocked(coalescedDelta, coalescedCount, batch);

    if (kind == "tool_call") {
        applyToolCallLocked(update, false, batch);
    } else if (kind == "tool_call_update") {
        applyToolCallLocked(update, true, batch);
    } else if (kind == "plan") {
        applyPlanLocked(update, batch);
    } else if (kind == "current_mode_update") {
        queueTraceLocked(batch, "zap", "acp mode: " + truncateBytes(update.getString("currentModeId"), 48));
    }
    // available_commands_update and unrecognized session updates are benign.
}

void AcpDriver::applyToolCallLocked(const JsonValue &update, bool isUpdate, OutboundBatch &batch)
{
    std::string toolCallId = update.getString("toolCallId");
    if (toolCallId.empty()) toolCallId = "_tool";

    ToolCallEvent &slot = m_toolCalls[toolCallId];
    if (!isUpdate) {
        slot = ToolCallEvent{};
        slot.status = "running";
        m_toolStartTimes[toolCallId] = std::chrono::steady_clock::now();
    }
    slot.id = toolCallId;

    const std::string kind = update.getString("kind");
    if (!kind.empty()) slot.kind = acpKindToCastorKind(kind);
    const JsonValue *title = update.find("title");
    if (title != nullptr && title->isString() && !title->stringView().empty()) {
        slot.title = title->asString();
    }
    const JsonValue *rawInput = update.find("rawInput");
    if (rawInput != nullptr && rawInput->isObject() && !rawInput->empty()) {
        slot.detail = truncateBytes(rawInput->dump(), kMaxToolDetailChars);
    }
    const std::string contentText = extractContentText(update["content"]);
    if (!contentText.empty()) slot.output = contentText;
    const JsonValue *rawOutput = update.find("rawOutput");
    if (rawOutput != nullptr) {
        std::string outputText;
        if (rawOutput->isString()) outputText = rawOutput->asString();
        else if (rawOutput->isObject()) outputText = rawOutput->getString("output");
        if (!outputText.empty()) slot.output = outputText;
    }
    const std::string status = acpStatusToCastorStatus(update.getString("status"));
    if (!status.empty()) slot.status = status;
    if (slot.status.empty()) slot.status = "running";

    ToolCallEvent out = slot;
    if (out.status == "completed" || out.status == "failed") {
        if (auto it = m_toolStartTimes.find(toolCallId); it != m_toolStartTimes.end()) {
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - it->second).count();
            out.durationText = formatElapsedSeconds(std::max<std::int64_t>(0, ms));
            m_toolStartTimes.erase(it);
        }
        m_toolCalls.erase(toolCallId);
    }
    emitToolCallLocked(out, batch);
}

void AcpDriver::applyPlanLocked(const JsonValue &update, OutboundBatch &batch)
{
    const JsonValue &entries = update["entries"];
    std::string body;
    bool allDone = !entries.asArray().empty();
    for (const auto &entry : entries.asArray()) {
        const std::string status = entry.getString("status");
        const std::string content = entry.getString("content");
        char mark = ' ';
        if (status == "completed") {
            mark = 'x';
        } else if (status == "in_progress") {
            mark = '>';
        }
        if (status != "completed") allDone = false;
        if (!body.empty()) body += "\n";
        body += std::string("[") + mark + "] " + content;
    }
    if (body.empty()) return;

    ToolCallEvent ev;
    ev.id = "plan";
    ev.kind = "plan";
    ev.title = "Plan";
    ev.output = std::move(body);
    ev.status = allDone ? "completed" : "running";
    emitToolCallLocked(ev, batch);
}

void AcpDriver::emitToolCallLocked(const ToolCallEvent &event, OutboundBatch &batch)
{
    if (auto cb = m_callbacks.onToolCall) {
        batch.events.push_back([cb = std::move(cb), event]() { cb(event); });
    }
}
