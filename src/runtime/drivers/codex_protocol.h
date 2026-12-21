#pragma once

#include "runtime/drivers/codex_event_router.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace castor::codex {

enum class IncomingKind {
    Invalid,
    Response,
    ReverseRequest,
    AgentMessageDelta,
    ReasoningDelta,
    ReasoningSummaryPartAdded,
    PlanDelta,
    ToolOutputDelta,
    FilePatchUpdated,
    TurnStarted,
    ItemStarted,
    ItemCompleted,
    TurnPlanUpdated,
    ThreadCompacted,
    ModelRerouted,
    TokenUsageUpdated,
    ThreadNameUpdated,
    TurnCompleted,
    ErrorNotification,
    WarningNotification,
    SuppressedNotification,
    OtherNotification,
};

struct TokenUsageSnapshot {
    std::int64_t inputTokens = 0;
    std::int64_t outputTokens = 0;
    std::int64_t cachedInputTokens = 0;
    std::int64_t reasoningOutputTokens = 0;
    std::int64_t totalTokens = 0;
    std::int64_t modelContextWindow = 0;
    bool hasModelContextWindow = false;
};

struct IncomingMessage {
    IncomingKind kind = IncomingKind::Invalid;
    CodexEventBucket bucket = CodexEventBucket::SuppressedBenign;
    int responseId = -1;
    std::string rawIdJson;
    std::string method;
    std::string resultJson;
    std::string errorJson;
    std::string turnId;
    std::string delta;
    std::string itemId;
    std::string itemType;
    std::string itemStatus;
    std::string itemCommand;
    std::string itemDetail;
    std::string itemText;
    std::string itemReasoningSummary;
    std::string itemReasoningContent;
    std::string itemOutput;
    int itemExitCode = 0;
    bool hasItemExitCode = false;
    std::int64_t itemDurationMs = 0;
    bool hasItemDurationMs = false;
    std::string turnStatus;
    std::string errorMessage;
    std::string warningSeverity; // "info" | "warning" | "error"
    bool willRetry = false;
    std::string fromModel;
    std::string toModel;
    std::string rerouteReason;
    std::string threadName;
    TokenUsageSnapshot tokenUsage;
};

struct ThreadOpenInfo {
    std::string threadId;
    std::string model;
};

std::string trimAscii(std::string_view sv);
std::string truncateBytes(std::string_view sv, std::size_t maxBytes);
bool hasErrorPayload(std::string_view errJson);
std::string extractErrorMessage(std::string_view rawErr);
ThreadOpenInfo parseThreadOpenResult(std::string_view resultJson);
std::string parseTurnStartId(std::string_view resultJson);
IncomingMessage parseIncomingLine(std::string_view line);

std::string encodeInitializeRequest(int id);
std::string encodeInitializedNotification();
std::string encodeThreadOpenRequest(int id, std::string_view cwd, std::string_view resumeThreadId);
std::string encodeTurnStartRequest(int id, std::string_view threadId, std::string_view text);
std::string encodeTurnInterruptRequest(int id, std::string_view threadId, std::string_view turnId);
std::string encodeReverseDeclineReply(std::string_view rawIdJson);
std::string encodeReverseAcceptReply(std::string_view rawIdJson);
std::string formatElapsedSeconds(std::int64_t ms);

} // namespace castor::codex
