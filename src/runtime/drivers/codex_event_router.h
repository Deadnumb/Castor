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
inline constexpr std::array<BucketRule, 37> kBucketRules = {{
    // StreamIntoItem
    {"item/agentMessage/delta", false, CodexEventBucket::StreamIntoItem},
    {"item/reasoning/summaryTextDelta", false, CodexEventBucket::StreamIntoItem},
    {"item/reasoning/summaryDelta", false, CodexEventBucket::StreamIntoItem},
    {"item/reasoning/summaryPartAdded", false, CodexEventBucket::StreamIntoItem},
    {"item/reasoning/textDelta", false, CodexEventBucket::StreamIntoItem},
    {"item/reasoning/rawContentDelta", false, CodexEventBucket::StreamIntoItem},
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
    if (sv.size() <= maxBytes) return std::string(sv);
    std::size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(sv[cut]) & 0xC0u) == 0x80u) --cut;
    return std::string(sv.substr(0, cut));
}

inline std::string toLowerAsciiInline(std::string_view sv)
{
    std::string out(sv);
    for (char &ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

inline std::string stripShellWrapperCommand(std::string_view raw)
{
    std::string s = trimAsciiInline(raw);
    if (s.empty()) return s;

    // Extract the leading executable token (optionally quoted).
    std::size_t pos = 0;
    std::string exe;
    if (s[0] == '"' || s[0] == '\'') {
        const char quote = s[0];
        const std::size_t close = s.find(quote, 1);
        if (close != std::string::npos) {
            exe = s.substr(1, close - 1);
            pos = close + 1;
        }
    } else {
        const std::size_t sp = s.find_first_of(" \t\r\n");
        exe = (sp == std::string::npos) ? s : s.substr(0, sp);
        pos = (sp == std::string::npos) ? s.size() : sp;
    }

    const std::size_t slash = exe.find_last_of("\\/");
    const std::string base = toLowerAsciiInline(slash == std::string::npos ? exe : exe.substr(slash + 1));
    const bool isPowerShell = (base == "pwsh" || base == "pwsh.exe" || base == "powershell" || base == "powershell.exe");
    const bool isCmd = (base == "cmd" || base == "cmd.exe");
    const bool isPosixShell = (base == "bash" || base == "sh" || base == "zsh" || base == "bash.exe");

    if (isPowerShell || isCmd || isPosixShell) {
        std::string_view rest = std::string_view(s).substr(pos);
        auto skipSpaces = [](std::string_view &v) {
            while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front()))) v.remove_prefix(1);
        };
        auto nextToken = [&](std::string_view &v) -> std::string_view {
            skipSpaces(v);
            if (v.empty()) return {};
            std::size_t end = 0;
            while (end < v.size() && !std::isspace(static_cast<unsigned char>(v[end]))) ++end;
            std::string_view tok = v.substr(0, end);
            v.remove_prefix(end);
            return tok;
        };

        std::string_view scan = rest;
        bool stripped = false;
        while (!scan.empty()) {
            const std::string_view tok = nextToken(scan);
            if (tok.empty()) break;
            const std::string low = toLowerAsciiInline(tok);
            if (isPowerShell && (low == "-command" || low == "-c" || low == "/command")) {
                stripped = true;
                break;
            }
            if (isCmd && (low == "/c" || low == "/k")) {
                stripped = true;
                break;
            }
            if (isPosixShell && (low == "-c" || low == "-lc" || low == "-cl")) {
                stripped = true;
                break;
            }
            if (isPowerShell && (low == "-executionpolicy" || low == "-ep" || low == "-windowstyle")) {
                (void)nextToken(scan);
                continue;
            }
            if (tok.front() != '-' && tok.front() != '/') {
                break;
            }
        }
        if (stripped) {
            std::string inner = trimAsciiInline(scan);
            if (inner.size() >= 2 && ((inner.front() == '"' && inner.back() == '"')
                                      || (inner.front() == '\'' && inner.back() == '\''))) {
                inner = trimAsciiInline(std::string_view(inner).substr(1, inner.size() - 2));
            }
            if (!inner.empty()) {
                s = std::move(inner);
            }
        }
    }

    // Collapse multiline commands into a single calm line for compact row titles.
    std::string singleLine;
    singleLine.reserve(s.size());
    bool prevSpace = false;
    for (const char ch : s) {
        if (ch == '\r' || ch == '\n' || ch == '\t') {
            if (!prevSpace && !singleLine.empty()) {
                singleLine.push_back(' ');
                prevSpace = true;
            }
        } else {
            singleLine.push_back(ch);
            prevSpace = (ch == ' ');
        }
    }
    return trimAsciiInline(singleLine);
}

inline std::string paragraphSeparatorBetween(bool prevEndedNewline,
                                             bool prevEndedDoubleNewline,
                                             std::string_view nextText)
{
    if (prevEndedDoubleNewline || nextText.starts_with("\n\n")) return {};
    return (prevEndedNewline || nextText.starts_with("\n")) ? "\n" : "\n\n";
}

inline std::string formatTurnFailureFallback(std::string_view errDetail,
                                             std::string_view turnStatus,
                                             std::string_view lastTurnError)
{
    if (!errDetail.empty() || turnStatus != "failed") return std::string(errDetail);
    return lastTurnError.empty()
        ? std::string("Codex turn failed (check provider auth / proxy / model config).")
        : std::string(lastTurnError);
}

template <typename ToolEvent, typename Msg>
inline void populateTimelineToolEvent(ToolEvent &ev, const Msg &msg, bool completed, std::string durationText)
{
    ev.id = msg.itemId.empty()
        ? (msg.itemType + ":" + truncateBytesInline(msg.itemDetail, 40))
        : msg.itemId;
    ev.kind = codexToolKindForItemType(msg.itemType);
    ev.detail = !msg.itemDetail.empty() ? msg.itemDetail : msg.itemCommand;
    const std::string displayTitle = (ev.kind == "command" && !ev.detail.empty())
        ? stripShellWrapperCommand(ev.detail)
        : ev.detail;
    ev.title = displayTitle.empty() ? msg.itemType : truncateBytesInline(displayTitle, 96);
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
