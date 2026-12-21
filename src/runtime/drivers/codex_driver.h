#pragma once

#include "platform/process/child_process.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace castor::codex {
struct IncomingMessage;
}

/**
 * Pure C++20 stdio JSON-RPC client driving the local `codex app-server` process.
 *
 * Manages process lifecycle via `ChildProcess`, handshake (`initialize` / `initialized`),
 * thread creation and resumption, streaming with bounded delta coalescing, and
 * clean turn interruption without depending on Qt or OS headers.
 */
class CodexDriver {
public:
    using LineWriter = std::function<bool(std::string_view lineWithNewline)>;

    struct ToolCallEvent {
        std::string id;
        std::string kind;   // "command" | "file" | "mcp" | "search" | "plan" | "agent" | "sleep" | "tool"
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

    CodexDriver();
    explicit CodexDriver(LineWriter customWriter);
    ~CodexDriver();

    CodexDriver(const CodexDriver &) = delete;
    CodexDriver &operator=(const CodexDriver &) = delete;

    // Callbacks run without holding internal locks; configure before starting.
    std::function<void(const std::string &icon,
                       const std::string &text,
                       const std::string &elapsedMs)>
        onTraceUpdated;
    std::function<void(const std::string &threadId, const std::string &modelName)> onThreadOpened;
    std::function<void(const std::string &deltaText)> onDeltaReceived;
    std::function<void(const std::string &reasoningDelta)> onReasoningDelta;
    std::function<void(const ToolCallEvent &event)> onToolCallUpdated;
    std::function<void(const std::string &finalStatus, const std::string &errorDetail)>
        onTurnCompleted;
    std::function<void(const NoticeEvent &event)> onNoticeEmitted;
    std::function<void(std::int64_t inputTokens,
                       std::int64_t outputTokens,
                       std::int64_t cachedInputTokens,
                       std::int64_t reasoningOutputTokens,
                       std::int64_t totalTokens,
                       std::int64_t modelContextWindow)>
        onTokenUsageUpdated;
    std::function<void(const std::string &message)> onErrorOccurred;
    std::function<void()> onProcessStopped;

    bool isRunning() const noexcept;
    bool isReady() const;
    std::string threadId() const;
    std::string reportedModel() const;

    void setCustomCommand(std::string program, std::vector<std::string> args);
    void setApprovalPolicy(std::string policy);
    bool ensureStarted(const std::string &workingDir);
    void sendPrompt(const std::string &workingDir,
                    const std::string &resumeThreadId,
                    const std::string &prompt);
    void interruptTurn();
    void stop();
    void feedOutputForTesting(std::string_view chunk);

    static bool resolveCodexInvocation(std::string &outProgram,
                                       std::vector<std::string> &outPrefixArgs);

private:
    using ReplyHandler = std::function<void(std::string_view resultJson, std::string_view errorJson)>;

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
    void flushOutbound(OutboundBatch &batch);

    void resetSessionStateLocked(bool clearTurnTracking);
    void resetTurnItemTrackingLocked();
    void sendInitializeLocked(OutboundBatch &batch);
    void openOrResumeThreadLocked(const std::string &workDir,
                                  const std::string &resumeThreadId,
                                  OutboundBatch &batch);
    void dispatchPendingPromptLocked(OutboundBatch &batch);
    void recordStoppedTurnLocked(const std::string &turnId);
    bool isIgnoredTurnIdLocked(const std::string &turnId) const;
    void sendTurnInterruptLocked(const std::string &threadId,
                                 const std::string &turnId,
                                 OutboundBatch &batch);
    void refreshPendingInterruptLocked();
    int nextRequestIdLocked(ReplyHandler onReply);

    void handleStdoutChunk(std::string_view chunk);
    void handleStderrChunk(std::string_view chunk);
    void handleProcessExit(int exitCode);
    void handleParsedMessageLocked(const castor::codex::IncomingMessage &msg,
                                   std::string &coalescedDelta,
                                   int &coalescedCount,
                                   OutboundBatch &batch);
    void flushCoalescedDeltaLocked(std::string &coalescedDelta,
                                   int &coalescedCount,
                                   OutboundBatch &batch);

    castor::platform::ChildProcess m_proc;
    LineWriter m_customWriter;
    bool m_useCustomWriter = false;
    bool m_customRunning = false;
    std::string m_customProgram;
    std::vector<std::string> m_customArgs;

    mutable std::mutex m_mutex;
    std::string m_stdoutBuf;
    std::string m_stderrTail;
    std::unordered_map<int, ReplyHandler> m_pendingReplies;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> m_toolStartTimes;
    std::string m_approvalPolicy = "on-request";
    int m_nextId = 1;

    bool m_initialized = false;
    bool m_openingThread = false;
    bool m_stopping = false;
    bool m_interruptPending = false;
    bool m_turnExpected = false;
    bool m_turnReceivedDelta = false;
    bool m_turnReceivedReasoningDelta = false;
    bool m_hadToolSinceLastAgentDelta = false;
    bool m_lastDeltaEndedWithNewline = false;
    bool m_lastDeltaEndedWithDoubleNewline = false;
    bool m_pendingThreadOpen = false;
    std::string m_lastAgentMessageItemId;
    std::string m_lastReasoningItemId;
    std::unordered_set<std::string> m_streamedAgentMessageItems;
    std::unordered_set<std::string> m_streamedReasoningItems;
    std::unordered_set<std::string> m_reasoningItemsWithOutput;
    std::unordered_map<std::string, std::string> m_streamedReasoningByItem;
    std::uint64_t m_turnEpoch = 0;
    std::deque<std::uint64_t> m_unidentifiedTurnEpochs;
    std::string m_workingDir;
    std::string m_threadId;
    std::string m_resumeThreadId;
    std::string m_requestedWorkingDir;
    std::string m_requestedResumeThreadId;
    std::string m_pendingWorkingDir;
    std::string m_pendingResumeThreadId;
    std::string m_activeTurnId;
    std::unordered_set<std::string> m_stoppedTurnIds;
    std::deque<std::string> m_stoppedTurnOrder;
    std::string m_lastTurnError;
    std::string m_reportedModel;
    std::string m_pendingPrompt;
    std::chrono::steady_clock::time_point m_turnStartTime;
};
