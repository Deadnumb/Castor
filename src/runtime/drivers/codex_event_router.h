#pragma once

#include <array>
#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace castor::codex {

enum class CodexEventBucket {
    StreamIntoItem,
    TimelineSubstantive,
    StatusChrome,
    ErrorSurface,
    SuppressedBenign,
};

struct BucketRule {
    std::string_view pattern;
    bool isPrefix;
    CodexEventBucket bucket;
};

// Declarative 5-bucket notification router aligned with Orca's Codex V2 mapping.
inline constexpr std::array<BucketRule, 35> kBucketRules = {{
    // StreamIntoItem
    {"item/agentMessage/delta", false, CodexEventBucket::StreamIntoItem},
    {"item/reasoning/summaryTextDelta", false, CodexEventBucket::StreamIntoItem},
    {"item/reasoning/summaryPartAdded", false, CodexEventBucket::StreamIntoItem},
    {"item/reasoning/textDelta", false, CodexEventBucket::StreamIntoItem},
    {"item/plan/delta", false, CodexEventBucket::StreamIntoItem},
    {"item/commandExecution/outputDelta", false, CodexEventBucket::StreamIntoItem},
    {"item/fileChange/outputDelta", false, CodexEventBucket::StreamIntoItem},
    {"item/fileChange/patchUpdated", false, CodexEventBucket::StreamIntoItem},
    // TimelineSubstantive
    {"item/started", false, CodexEventBucket::TimelineSubstantive},
    {"item/completed", false, CodexEventBucket::TimelineSubstantive},
    {"turn/plan/updated", false, CodexEventBucket::TimelineSubstantive},
    {"thread/compacted", false, CodexEventBucket::TimelineSubstantive},
    {"model/rerouted", false, CodexEventBucket::TimelineSubstantive},
    // StatusChrome
    {"thread/tokenUsage/updated", false, CodexEventBucket::StatusChrome},
    {"thread/name/updated", false, CodexEventBucket::StatusChrome},
    {"turn/started", false, CodexEventBucket::StatusChrome},
    {"turn/completed", false, CodexEventBucket::StatusChrome},
    {"item/mcpToolCall/progress", false, CodexEventBucket::StatusChrome},
    {"item/autoApprovalReview/", true, CodexEventBucket::StatusChrome},
    {"modelProvider/authRecovery", true, CodexEventBucket::StatusChrome},
    // ErrorSurface
    {"error", false, CodexEventBucket::ErrorSurface},
    {"warning", false, CodexEventBucket::ErrorSurface},
    {"guardianWarning", false, CodexEventBucket::ErrorSurface},
    {"configWarning", false, CodexEventBucket::ErrorSurface},
    {"deprecationNotice", false, CodexEventBucket::ErrorSurface},
    {"windows/worldWritableWarning", false, CodexEventBucket::ErrorSurface},
    // SuppressedBenign
    {"fs/changed", false, CodexEventBucket::SuppressedBenign},
    {"hook/started", false, CodexEventBucket::SuppressedBenign},
    {"hook/completed", false, CodexEventBucket::SuppressedBenign},
    {"account/rateLimits/updated", false, CodexEventBucket::SuppressedBenign},
    {"rawResponse/completed", false, CodexEventBucket::SuppressedBenign},
    {"rawResponseItem/completed", false, CodexEventBucket::SuppressedBenign},
    {"turn/moderationMetadata", false, CodexEventBucket::SuppressedBenign},
    {"serverRequest/resolved", false, CodexEventBucket::SuppressedBenign},
    {"fuzzyFileSearch/", true, CodexEventBucket::SuppressedBenign},
}};

inline CodexEventBucket classifyCodexNotification(std::string_view method) noexcept
{
    for (const auto &rule : kBucketRules) {
        if (rule.isPrefix) {
            if (method.starts_with(rule.pattern)) return rule.bucket;
        } else if (method == rule.pattern) {
            return rule.bucket;
        }
    }
    return CodexEventBucket::SuppressedBenign;
}

inline std::string codexToolKindForItemType(std::string_view itemType)
{
    if (itemType == "commandExecution") return "command";
    if (itemType == "fileChange") return "file";
    if (itemType == "webSearch") return "search";
    if (itemType == "plan") return "plan";
    if (itemType == "mcpToolCall" || itemType == "dynamicToolCall") return "mcp";
    if (itemType == "collabAgentToolCall" || itemType == "subAgentActivity") return "agent";
    if (itemType == "sleep") return "sleep";
    return "tool";
}

inline bool isCodexTimelineToolItem(std::string_view itemType) noexcept
{
    return itemType == "commandExecution" || itemType == "fileChange"
        || itemType == "mcpToolCall" || itemType == "webSearch"
        || itemType == "dynamicToolCall" || itemType == "collabAgentToolCall"
        || itemType == "subAgentActivity" || itemType == "sleep"
        || itemType == "plan";
}

inline std::string trimAsciiInline(std::string_view sv)
{
    std::size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) ++start;
    std::size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) --end;
    return std::string(sv.substr(start, end - start));
}

inline std::string formatModelReroutedNotice(std::string_view fromModel, std::string_view toModel)
{
    const std::string from = trimAsciiInline(fromModel);
    const std::string to = trimAsciiInline(toModel);
    if (!from.empty() && !to.empty()) return "模型已切换: " + from + " -> " + to;
    if (!to.empty()) return "模型已切换: " + to;
    return "模型已切换";
}

inline std::string truncateBytesInline(std::string_view sv, std::size_t maxBytes)
{
    return (sv.size() <= maxBytes) ? std::string(sv) : std::string(sv.substr(0, maxBytes));
}

template <typename ToolEvent, typename Msg>
inline void populateTimelineToolEvent(ToolEvent &ev, const Msg &msg, bool completed, std::string durationText)
{
    ev.id = msg.itemId.empty()
        ? (msg.itemType + ":" + truncateBytesInline(msg.itemDetail, 40))
        : msg.itemId;
    ev.kind = codexToolKindForItemType(msg.itemType);
    ev.detail = !msg.itemDetail.empty() ? msg.itemDetail : msg.itemCommand;
    ev.title = ev.detail.empty() ? msg.itemType : truncateBytesInline(ev.detail, 96);
    ev.output = truncateBytesInline(
        (msg.itemType == "plan" && msg.itemOutput.empty()) ? msg.itemText : msg.itemOutput, 16384);
    ev.hasExitCode = msg.hasItemExitCode;
    ev.exitCode = msg.itemExitCode;
    if (!completed) {
        ev.status = "running";
    } else {
        const bool failed = (msg.itemStatus == "failed" || msg.itemStatus == "declined")
            || (msg.hasItemExitCode && msg.itemExitCode != 0);
        ev.status = failed ? "failed" : "completed";
        ev.durationText = std::move(durationText);
    }
}

} // namespace castor::codex
