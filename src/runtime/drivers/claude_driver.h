#pragma once

#include "platform/process/child_process.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace castor::claude {
struct IncomingMessage;
}

/**
 * Pure C++20 stdio NDJSON driver for the local Claude Code (`claude`) CLI.
 *
 * Uses `-p --output-format stream-json --verbose --include-partial-messages
 * --input-format stream-json --permission-prompt-tool stdio` over `ChildProcess`
 * pipes with 5-bucket event routing and policy-driven bidirectional approvals.
 */
class ClaudeDriver {
public:
    using LineWriter = std::function<bool(std::string_view lineWithNewline)>;

    struct ToolCallEvent {
        std::string id;
        std::string kind;   // "command" | "file" | "search" | "web" | "mcp" | "agent" | "tool"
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

    struct TurnRequest {
        std::string workingDir;
        std::string resumeSessionId;
        std::string prompt;
        std::string model;
        std::string effort;
    };

    struct Callbacks {
        std::function<void(const std::string &sessionId, const std::string &modelName)> onThreadReady;
        std::function<void()> onTurnStarted;
        std::function<void(const std::string &deltaText)> onDelta;
        std::function<void(const std::string &reasoningDelta)> onReasoningDelta;
        std::function<void(const ToolCallEvent &event)> onToolEvent;
        std::function<void(const NoticeEvent &event)> onNotice;
        std::function<void(std::int64_t inputTokens,
                           std::int64_t outputTokens,
                           std::int64_t cachedInputTokens,
                           std::int64_t reasoningOutputTokens,
                           std::int64_t totalTokens,
                           std::int64_t modelContextWindow)>
            onTokenUsage;
        std::function<void(const std::string &icon,
                           const std::string &text,
                           const std::string &elapsedMs)>
            onTrace;
        std::function<void(const std::string &finalStatus, const std::string &errorDetail)>
            onTurnCompleted;
        std::function<void(const std::string &errorDetail)> onTurnFailed;
        std::function<void(const std::string &message)> onError;
        std::function<void()> onProcessExited;
    };

    ClaudeDriver();
    explicit ClaudeDriver(LineWriter customWriter);
    ~ClaudeDriver();

    ClaudeDriver(const ClaudeDriver &) = delete;
    ClaudeDriver &operator=(const ClaudeDriver &) = delete;

    void setCallbacks(Callbacks callbacks);
    bool isRunning() const noexcept;
    std::string sessionId() const;
    std::string reportedModel() const;

    void setCustomCommand(std::string program, std::vector<std::string> args);
    void setApprovalPolicy(std::string policy);

    bool startTurn(const TurnRequest &req);
    void cancelTurn();
    void stop();
    void injectSyntheticNdjsonForTesting(const std::string &ndjsonLines);

    static bool resolveClaudeInvocation(std::string &outProgram,
                                        std::vector<std::string> &outPrefixArgs);

private:
    struct OutboundBatch {
        std::vector<std::string> lines;
        std::vector<std::function<void()>> events;
    };

    struct PendingUsage {
        std::int64_t inputTokens = 0;
        std::int64_t outputTokens = 0;
        std::int64_t cachedInputTokens = 0;
        std::int64_t cacheCreationInputTokens = 0;
        std::int64_t modelContextWindow = 0;
        bool hasAny = false;
    };

    bool isRunningLocked() const noexcept;
    std::string elapsedMsLocked() const;
    void resetTurnStateLocked();
    void queueTraceLocked(OutboundBatch &batch, std::string icon, std::string text);
    void queueNoticeLocked(OutboundBatch &batch,
                           std::string severity,
                           std::string text,
                           bool willRetry = false);
    void queueErrorLocked(OutboundBatch &batch, std::string message);
    void queueTokenUsageLocked(OutboundBatch &batch, std::int64_t explicitContextWindow);
    void flushCoalescedDeltaLocked(std::string &coalescedDelta,
                                   int &coalescedCount,
                                   OutboundBatch &batch);
    void flushOutbound(OutboundBatch &batch);

    bool spawnProcessLocked(const std::string &workDir,
                            const std::string &resumeId,
                            const std::string &model,
                            const std::string &effort,
                            castor::platform::ChildProcessOptions &outOpts,
                            OutboundBatch &errBatch);

    void handleStdoutChunk(std::string_view chunk);
    void handleStderrChunk(std::string_view chunk);
    void handleProcessExit(int exitCode);
    void handleParsedMessageLocked(const castor::claude::IncomingMessage &msg,
                                   std::string &coalescedDelta,
                                   int &coalescedCount,
                                   OutboundBatch &batch);

    castor::platform::ChildProcess m_proc;
    LineWriter m_customWriter;
    bool m_useCustomWriter = false;
    bool m_customRunning = false;
    std::string m_customProgram;
    std::vector<std::string> m_customArgs;

    mutable std::mutex m_mutex;
    Callbacks m_callbacks;
    std::string m_stdoutBuf;
    std::string m_stderrTail;
    std::string m_approvalPolicy = "on-request";

    bool m_stopping = false;
    bool m_turnActive = false;
    bool m_turnReceivedTextDelta = false;
    bool m_turnReceivedThinkingDelta = false;
    bool m_turnEmittedAssistantText = false;
    bool m_thinkingWithOutput = false;
    std::unordered_set<int> m_streamedThinkingIndices;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> m_toolStartTimes;
    std::unordered_map<std::string, std::string> m_toolKinds;
    std::unordered_map<std::string, std::string> m_toolTitles;
    std::unordered_map<std::string, std::string> m_toolDetails;
    PendingUsage m_pendingUsage;

    std::uint64_t m_turnEpoch = 0;
    std::string m_workingDir;
    std::string m_activeModel;
    std::string m_activeEffort;
    std::string m_sessionId;
    std::string m_reportedModel;
    std::chrono::steady_clock::time_point m_turnStartTime;
};
