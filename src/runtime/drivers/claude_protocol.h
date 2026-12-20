#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace castor::claude {

enum class ClaudeEventBucket {
    StreamIntoItem,
    TimelineSubstantive,
    StatusChrome,
    ErrorSurface,
    SuppressedBenign,
};

enum class IncomingKind {
    Invalid,
    Suppressed,
    SystemInit,
    SystemNotice,
    TextDelta,
    ThinkingDelta,
    MessageStart,
    MessageDelta,
    AssistantMessage,
    ToolResultMessage,
    ToolUseSummary,
    ToolProgress,
    RateLimitEvent,
    Result,
    ControlRequest,
    Other,
};

struct TokenUsageSnapshot {
    std::int64_t inputTokens = 0;
    std::int64_t outputTokens = 0;
    std::int64_t cachedInputTokens = 0;
    std::int64_t cacheCreationInputTokens = 0;
    std::int64_t reasoningOutputTokens = 0;
    std::int64_t totalTokens = 0;
    std::int64_t modelContextWindow = 0;
    bool hasUsage = false;
    bool hasModelContextWindow = false;
};

struct ContentBlock {
    enum class Type {
        Text,
        Thinking,
        ToolUse,
        ToolResult,
    };

    Type type = Type::Text;
    std::string id;        // tool_use id or tool_result tool_use_id
    std::string name;      // tool_use name
    std::string toolKind;  // "command" | "file" | "search" | "web" | "mcp" | "agent" | "tool"
    std::string title;     // concise UI title
    std::string detail;    // concise summary of tool input
    std::string text;      // text / thinking / tool_result output
    bool isError = false;  // tool_result is_error
};

struct IncomingMessage {
    IncomingKind kind = IncomingKind::Invalid;
    ClaudeEventBucket bucket = ClaudeEventBucket::SuppressedBenign;
    std::string type;
    std::string subtype;
    std::string sessionId;
    std::string model;
    std::vector<std::string> tools;

    int contentBlockIndex = -1;
    std::string delta;
    std::vector<ContentBlock> blocks;

    std::string requestId;
    std::string requestSubtype;
    std::string requestToolName;
    std::string requestInputJson;

    std::string resultText;
    std::string errorMessage;
    std::string noticeSeverity; // "info" | "warning" | "error"
    bool willRetry = false;
    bool isError = false;
    std::int64_t durationMs = 0;
    bool hasDurationMs = false;
    TokenUsageSnapshot tokenUsage;
};

struct LaunchOptions {
    std::string resumeSessionId;
    std::string model;
    std::string effort;
};

struct ApprovalDecision {
    bool allow = false;
    std::string reason;
};

ClaudeEventBucket classifyClaudeEvent(std::string_view type,
                                      std::string_view subtype,
                                      bool isError = false) noexcept;

std::string trimAscii(std::string_view sv);
std::string truncateBytes(std::string_view sv, std::size_t maxBytes);
std::string formatElapsedSeconds(std::int64_t ms);
std::string toolKindForClaudeTool(std::string_view toolName);
bool isValidEffortLevel(std::string_view effort) noexcept;

IncomingMessage parseIncomingLine(std::string_view line);

std::vector<std::string> buildLaunchArgs(const LaunchOptions &options);
std::string encodeUserMessage(std::string_view text);
std::string encodeControlResponse(std::string_view requestId,
                                  bool allow,
                                  std::string_view updatedInputJson = "{}",
                                  std::string_view denyMessage = {});

ApprovalDecision evaluateToolApproval(std::string_view approvalPolicy,
                                      std::string_view toolName,
                                      std::string_view inputJson);

} // namespace castor::claude
