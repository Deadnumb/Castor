#pragma once

#include "core/json/json_value.h"
#include "platform/process/child_process.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// ACP wire helpers: pure functions shared by the driver and embedders that need
// to synthesize or inspect ACP JSON-RPC envelopes. Inline so a protocol-only
// consumer can use them without linking the driver implementation.
namespace castor::acp {

std::string inline trimAscii(std::string_view sv)
{
    const auto isSpace = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
    };
    std::size_t begin = 0;
    while (begin < sv.size() && isSpace(static_cast<unsigned char>(sv[begin]))) ++begin;
    std::size_t end = sv.size();
    while (end > begin && isSpace(static_cast<unsigned char>(sv[end - 1]))) --end;
    return std::string(sv.substr(begin, end - begin));
}

std::string inline truncateBytes(std::string_view sv, std::size_t maxBytes)
{
    return (sv.size() <= maxBytes) ? std::string(sv) : std::string(sv.substr(0, maxBytes));
}

std::string inline formatElapsedSeconds(std::int64_t ms)
{
    if (ms <= 0) return {};
    if (ms < 60000) {
        const std::int64_t tenths = ms < 50 ? 1 : (ms + 50) / 100;
        return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + "s";
    }
    const std::int64_t totalSec = ms / 1000;
    return std::to_string(totalSec / 60) + "m " + std::to_string(totalSec % 60) + "s";
}

// Concatenates the text carried by an ACP ContentBlock value or ContentBlock[] array.
std::string inline extractContentText(const castor::json::JsonValue &content)
{
    std::string out;
    if (content.isString()) return content.asString();
    if (content.isObject()) return content.getString("text");
    for (const auto &block : content.asArray()) {
        const std::string text = block.getString("text");
        if (!text.empty()) {
            if (!out.empty()) out += "\n";
            out += text;
        }
    }
    return out;
}

// Maps ACP tool kinds onto the Castor timeline kinds shared by the other drivers.
std::string inline acpKindToCastorKind(std::string_view kind)
{
    if (kind == "read" || kind == "edit" || kind == "delete" || kind == "move") return "file";
    if (kind == "search") return "search";
    if (kind == "fetch") return "web";
    if (kind == "execute") return "command";
    if (kind == "think") return "plan";
    if (kind == "mcp") return "mcp";
    if (kind == "agent") return "agent";
    return "tool";
}

// Returns "" for absent or unrecognized statuses so callers keep the previous value.
std::string inline acpStatusToCastorStatus(std::string_view status)
{
    if (status == "pending" || status == "in_progress") return "running";
    if (status == "completed") return "completed";
    if (status == "failed") return "failed";
    return {};
}

bool inline hasRpcError(const castor::json::JsonValue &msg)
{
    const castor::json::JsonValue *err = msg.find("error");
    return err != nullptr && !err->isNull() && err->isObject();
}

std::string inline rpcErrorText(const castor::json::JsonValue &msg)
{
    if (!hasRpcError(msg)) return {};
    const castor::json::JsonValue &err = msg["error"];
    std::string text = err.getString("message");
    if (text.empty()) text = err.dump();
    return truncateBytes(text, 300);
}

std::string inline encodeRequest(int id, std::string_view method, const castor::json::JsonValue &params)
{
    return castor::json::JsonValue::object({
        {"jsonrpc", "2.0"},
        {"id", id},
        {"method", std::string(method)},
        {"params", params},
    }).dump() + "\n";
}

std::string inline encodeNotification(std::string_view method, const castor::json::JsonValue &params)
{
    return castor::json::JsonValue::object({
        {"jsonrpc", "2.0"},
        {"method", std::string(method)},
        {"params", params},
    }).dump() + "\n";
}

std::string inline encodeSuccessResponse(const castor::json::JsonValue &id,
                                         const castor::json::JsonValue &result)
{
    return castor::json::JsonValue::object({
        {"jsonrpc", "2.0"},
        {"id", id},
        {"result", result},
    }).dump() + "\n";
}

std::string inline encodeErrorResponse(const castor::json::JsonValue &id,
                                       int code,
                                       std::string_view message)
{
    return castor::json::JsonValue::object({
        {"jsonrpc", "2.0"},
        {"id", id},
        {"error", castor::json::JsonValue::object({{"code", code}, {"message", std::string(message)}})},
    }).dump() + "\n";
}

castor::json::JsonValue inline selectedOutcome(const std::string &optionId)
{
    return castor::json::JsonValue::object({
        {"outcome",
         castor::json::JsonValue::object({{"outcome", "selected"}, {"optionId", optionId}})},
    });
}

castor::json::JsonValue inline cancelledOutcome()
{
    return castor::json::JsonValue::object({
        {"outcome", castor::json::JsonValue::object({{"outcome", "cancelled"}})},
    });
}

} // namespace castor::acp

/**
 * Pure C++20 stdio JSON-RPC 2.0 client for the Agent Client Protocol (ACP).
 *
 * Speaks newline-delimited JSON-RPC with any ACP-compliant agent binary, covering
 * the `initialize` handshake, `session/new` plus `session/load` (conversation
 * resume), streaming `session/update` notifications (prose, reasoning, tool
 * calls, plans), reverse `session/request_permission` requests, and
 * `session/cancel` interruption. Process lifecycle rides on `ChildProcess`; an
 * injectable `LineWriter` keeps unit tests deterministic without real binaries.
 */
class AcpDriver {
public:
    using LineWriter = std::function<bool(std::string_view lineWithNewline)>;

    struct ToolCallEvent {
        std::string id;
        std::string kind;   // "command" | "file" | "search" | "web" | "mcp" | "plan" | "agent" | "tool"
        std::string title;
        std::string detail;
        std::string output;
        std::string outputDelta;
        std::string status; // "running" | "completed" | "failed"
        std::string durationText;
        int exitCode = 0;
        bool hasExitCode = false;
    };

    struct NoticeEvent {
        std::string severity; // "info" | "warning" | "error"
        std::string text;
        bool willRetry = false;
    };

    struct LaunchConfig {
        std::string agentId;           // e.g. "opencode", "antigravity", "gemini"
        std::string program;           // explicit executable; resolved from agentId when empty
        std::vector<std::string> args; // e.g. {"acp"} or {"--acp"}
        std::string workingDir;
    };

    struct PermissionOption {
        std::string optionId;
        std::string name;
        std::string kind; // "allow_once" | "allow_always" | "reject_once" | "reject_always"
    };

    struct PermissionRequestEvent {
        std::string sessionId;
        std::string toolCallId;
        std::string title;
        std::vector<PermissionOption> options;
    };

    struct Callbacks {
        std::function<void(const std::string &icon,
                           const std::string &text,
                           const std::string &elapsedMs)>
            onTrace;
        std::function<void(const std::string &nativeSessionId, const std::string &modelName)>
            onSessionReady;
        std::function<void(const std::string &deltaText)> onDelta;
        std::function<void(const std::string &reasoningDelta)> onReasoningDelta;
        std::function<void(const ToolCallEvent &event)> onToolCall;
        std::function<void(const NoticeEvent &event)> onNotice;
        std::function<void(const std::string &stopReason, const std::string &errorDetail)>
            onTurnCompleted;
        std::function<void(const std::string &message)> onError;
        std::function<void()> onProcessStopped;
        // Returns the chosen optionId, or an empty string to cancel the request.
        // Unused while the approval policy resolves permissions without a prompt.
        std::function<std::string(const PermissionRequestEvent &request)> onPermissionRequest;
    };

    AcpDriver();
    explicit AcpDriver(LineWriter customWriter);
    ~AcpDriver();

    AcpDriver(const AcpDriver &) = delete;
    AcpDriver &operator=(const AcpDriver &) = delete;

    // Callbacks run without holding internal locks; configure before starting.
    void setCallbacks(Callbacks callbacks);
    void setLaunchConfig(LaunchConfig config);
    void setApprovalPolicy(std::string policy);

    bool isRunning() const noexcept;
    bool isSessionReady() const;
    std::string nativeSessionId() const;
    std::string reportedModel() const;

    bool ensureStarted(const std::string &workingDir);
    void sendPrompt(const std::string &workingDir,
                    const std::string &resumeNativeSessionId,
                    const std::string &prompt);
    void cancelTurn();
    void stop();
    void feedOutputForTesting(std::string_view chunk);

private:
    using ReplyHandler = std::function<void(const castor::json::JsonValue &message)>;

    struct OutboundBatch {
        std::vector<std::string> lines;
        std::vector<std::function<void()>> events;
    };

    bool isRunningLocked() const noexcept;
    std::string elapsedMsLocked() const;
    void queueTraceLocked(OutboundBatch &batch, std::string icon, std::string text);
    void queueNoticeLocked(OutboundBatch &batch,
                           std::string severity,
                           std::string text,
                           bool willRetry = false);
    void queueErrorLocked(OutboundBatch &batch, std::string message);
    void flushDeltaCoalescedLocked(std::string &coalescedDelta, int &coalescedCount, OutboundBatch &batch);
    void flushOutbound(OutboundBatch &batch);

    void resetSessionStateLocked();
    void sendRequestLocked(OutboundBatch &batch,
                           std::string method,
                           const castor::json::JsonValue &params,
                           ReplyHandler onReply);
    void sendInitializeLocked(OutboundBatch &batch);
    void sendSessionLoadLocked(OutboundBatch &batch);
    void sendSessionNewLocked(OutboundBatch &batch);
    void dispatchPendingPromptLocked(OutboundBatch &batch);
    void failPendingPromptLocked(OutboundBatch &batch, std::string errorDetail);
    int nextRequestIdLocked(ReplyHandler onReply);

    void handleStdoutChunk(std::string_view chunk);
    void handleStderrChunk(std::string_view chunk);
    void handleProcessExit(int exitCode);
    void handleParsedMessageLocked(const castor::json::JsonValue &msg,
                                   std::string &coalescedDelta,
                                   int &coalescedCount,
                                   OutboundBatch &batch);
    void handleInitializeReplyLocked(const castor::json::JsonValue &msg, OutboundBatch &batch);
    void handleSessionOpenReplyLocked(const castor::json::JsonValue &msg, OutboundBatch &batch);
    void handlePromptReplyLocked(const castor::json::JsonValue &msg, OutboundBatch &batch);
    void handleServerRequestLocked(const castor::json::JsonValue &msg, OutboundBatch &batch);
    void handlePermissionRequestLocked(const castor::json::JsonValue &params,
                                       const castor::json::JsonValue &id,
                                       OutboundBatch &batch);
    void handleSessionUpdateLocked(const castor::json::JsonValue &params,
                                   std::string &coalescedDelta,
                                   int &coalescedCount,
                                   OutboundBatch &batch);
    void applyToolCallLocked(const castor::json::JsonValue &update,
                             bool isUpdate,
                             OutboundBatch &batch);
    void applyPlanLocked(const castor::json::JsonValue &update, OutboundBatch &batch);
    void emitToolCallLocked(const ToolCallEvent &event, OutboundBatch &batch);
    void writeResponseLine(const std::string &line);

    castor::platform::ChildProcess m_proc;
    LineWriter m_customWriter;
    bool m_useCustomWriter = false;
    bool m_customRunning = false;
    LaunchConfig m_launch;

    mutable std::mutex m_mutex;
    Callbacks m_callbacks;
    std::string m_stdoutBuf;
    std::string m_stderrTail;
    std::unordered_map<int, ReplyHandler> m_pendingReplies;
    std::unordered_map<std::string, ToolCallEvent> m_toolCalls;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> m_toolStartTimes;
    std::string m_approvalPolicy = "on-request";
    int m_nextId = 1;

    bool m_initialized = false;
    bool m_sessionReady = false;
    bool m_sessionOpening = false;
    bool m_agentSupportsLoad = true;
    bool m_stopping = false;
    bool m_turnActive = false;
    std::string m_sessionId;
    std::string m_reportedModel;
    std::string m_workingDir;
    std::string m_pendingPrompt;
    std::string m_resumeSessionId;
    std::chrono::steady_clock::time_point m_turnStartTime;
};
