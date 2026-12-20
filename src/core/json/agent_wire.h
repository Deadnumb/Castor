#pragma once

#include "core/json/storage_docs.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace castor::json {

// Outbound Codex app-server JSON-RPC 2.0 frame encoders.
std::string encodeCodexInitializeRequest(int id,
                                         std::string_view clientName = "castor_desktop",
                                         std::string_view clientTitle = "Castor",
                                         std::string_view clientVersion = "0.1.0");
std::string encodeCodexInitializedNotification();
std::string encodeCodexThreadStartRequest(int id, std::string_view cwd);
std::string encodeCodexThreadResumeRequest(int id, std::string_view cwd, std::string_view threadId);
std::string encodeCodexTurnStartRequest(int id, std::string_view threadId, std::string_view text);
std::string encodeCodexTurnInterruptRequest(int id, std::string_view threadId, std::string_view turnId);
std::string encodeCodexDeclineResponse(std::string_view rawIdJson);

enum class CodexFrameKind {
    Unknown,
    Response,
    ReverseRequest,
    AgentMessageDelta,
    TurnStarted,
    TurnCompleted,
    ItemStarted,
    ItemCompleted,
    Error,
};

// Typed incoming Codex app-server NDJSON frame parsed without DOM allocation.
struct CodexIncomingFrame {
    CodexFrameKind kind = CodexFrameKind::Unknown;
    int id = -1;
    std::string rawIdJson;
    std::string method;
    std::string threadId;
    std::string turnId;
    std::string model;
    std::string delta;
    std::string status;
    std::string itemType;
    std::string commandSummary;
    std::string agentText;
    std::string errorMessage;
    std::string errorAdditionalDetails;
    bool hasError = false;
    bool willRetry = false;
    std::string rawResultJson;
};

JsonDecodeResult decodeCodexIncomingLine(std::string_view line, CodexIncomingFrame &out);

enum class ClaudeFrameKind {
    Unknown,
    System,
    Assistant,
    ContentBlockDelta,
    ToolUse,
    Result,
};

// Typed incoming Claude CLI `--output-format stream-json` NDJSON frame.
struct ClaudeStreamFrame {
    ClaudeFrameKind kind = ClaudeFrameKind::Unknown;
    std::string type;
    std::string subtype;
    std::string sessionId;
    std::string messageId;
    std::string model;
    std::string cwd;
    std::string text;
    std::string deltaType;
    std::string partialJson;
    std::string toolUseId;
    std::string toolName;
    std::string toolInputRaw;
    int blockIndex = -1;
    bool isError = false;
    std::string resultText;
    std::int64_t durationMs = 0;
    int numTurns = 0;
    double totalCostUsd = 0.0;
};

JsonDecodeResult decodeClaudeStreamLine(std::string_view line, ClaudeStreamFrame &out);

} // namespace castor::json
