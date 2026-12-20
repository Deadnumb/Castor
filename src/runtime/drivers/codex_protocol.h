#pragma once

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
    ToolOutputDelta,
    TurnStarted,
    ItemStarted,
    ItemCompleted,
    TurnCompleted,
    ErrorNotification,
    OtherNotification,
};

struct IncomingMessage {
    IncomingKind kind = IncomingKind::Invalid;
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
    std::string itemOutput;
    int itemExitCode = 0;
    bool hasItemExitCode = false;
    std::string turnStatus;
    std::string errorMessage;
    bool willRetry = false;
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
