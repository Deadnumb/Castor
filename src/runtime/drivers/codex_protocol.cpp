#include "runtime/drivers/codex_protocol.h"

#include <glaze/glaze.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <vector>

namespace castor::codex {

// Glaze reflection uses external-linkage template objects on MSVC, so wire structs
// live in a named namespace rather than an anonymous namespace.
namespace wire {

constexpr glz::opts kReadOpts{.error_on_unknown_keys = false};

struct ClientInfo {
    std::string name = "castor_desktop";
    std::string title = "Castor";
    std::string version = "0.1.0";
};

struct ClientCapabilities {
    bool experimentalApi = true;
    bool requestAttestation = false;
    bool mcpServerOpenaiFormElicitation = false;
};

struct InitializeParams {
    ClientInfo clientInfo;
    ClientCapabilities capabilities;
};

struct ThreadStartParams {
    std::string cwd;
};

struct ThreadResumeParams {
    std::string cwd;
    std::string threadId;
};

struct TurnInputItem {
    std::string type = "text";
    std::string text;
};

struct TurnStartParams {
    std::string threadId;
    std::vector<TurnInputItem> input;
};

struct TurnInterruptParams {
    std::string threadId;
    std::string turnId;
};

struct RpcEnvelope {
    std::optional<glz::raw_json> id;
    std::optional<std::string> method;
    glz::raw_json params;
    glz::raw_json result;
    glz::raw_json error;
};

struct TurnRef {
    std::string id;
    std::string status;
    glz::raw_json error;
    std::string message;
    std::string additionalDetails;
};

struct DeltaParams {
    std::optional<TurnRef> turn;
    std::string turnId;
    std::string itemId;
    std::string delta;
};

struct ThreadRef {
    std::string id;
};

struct ThreadOpenResult {
    std::optional<ThreadRef> thread;
    std::string threadId;
    std::string model;
};

struct ContentPart {
    std::string text;
};

struct FileChangeEntry {
    std::string path;
    std::string kind;
};

struct ItemPayload {
    std::string id;
    std::string type;
    std::string status;
    std::string text;
    std::string command;
    std::string aggregatedOutput;
    std::string output;
    std::string server;
    std::string tool;
    std::string query;
    std::string prompt;
    std::string agentPath;
    std::string kind;
    std::optional<int> exitCode;
    std::optional<std::int64_t> durationMs;
    // Raw JSON fields tolerate string, string[] (v2 reasoning), and {text}[] (legacy agentMessage).
    glz::raw_json content;
    glz::raw_json summary;
    std::vector<FileChangeEntry> changes;
};

struct ItemNotificationParams {
    std::optional<TurnRef> turn;
    std::string turnId;
    std::optional<ItemPayload> item;
};

struct FilePatchParams {
    std::optional<TurnRef> turn;
    std::string turnId;
    std::string itemId;
    std::vector<FileChangeEntry> changes;
};

struct TurnPlanStep {
    std::string step;
    std::string status;
};

struct TurnPlanParams {
    std::optional<TurnRef> turn;
    std::string turnId;
    std::optional<std::string> explanation;
    std::vector<TurnPlanStep> plan;
};

struct ModelReroutedParams {
    std::optional<TurnRef> turn;
    std::string turnId;
    std::string fromModel;
    std::string toModel;
    glz::raw_json reason;
};

struct TokenUsageBreakdown {
    std::int64_t inputTokens = 0;
    std::int64_t outputTokens = 0;
    std::int64_t cachedInputTokens = 0;
    std::int64_t reasoningOutputTokens = 0;
    std::int64_t totalTokens = 0;
};

struct ThreadTokenUsagePayload {
    std::optional<TokenUsageBreakdown> last;
    std::optional<TokenUsageBreakdown> total;
    std::optional<std::int64_t> modelContextWindow;
};

struct TokenUsageParams {
    std::optional<TurnRef> turn;
    std::string turnId;
    std::optional<ThreadTokenUsagePayload> tokenUsage;
};

struct ThreadNameParams {
    std::string threadName;
    std::string name;
};

struct NoticeParams {
    std::optional<TurnRef> turn;
    std::string turnId;
    std::string message;
    std::string summary;
    std::optional<std::string> details;
    std::optional<std::string> path;
    std::vector<std::string> samplePaths;
    std::uint64_t extraCount = 0;
    bool failedScan = false;
};

struct TurnOrErrorParams {
    std::optional<TurnRef> turn;
    std::string turnId;
    std::string id;
    glz::raw_json error;
    std::string message;
    std::string additionalDetails;
    bool willRetry = false;
};

struct ErrorObject {
    std::string message;
    std::string additionalDetails;
};

struct TurnStartResult {
    std::optional<TurnRef> turn;
    std::string turnId;
    std::string id;
};

struct DeclineDecision {
    std::string decision = "decline";
};

struct AcceptDecision {
    std::string decision = "accept";
};

struct ReverseDeclineReply {
    glz::raw_json id;
    DeclineDecision result;
};

struct ReverseAcceptReply {
    glz::raw_json id;
    AcceptDecision result;
};

template <typename T>
std::string toJsonCompact(const T &value)
{
    std::string out;
    if (glz::write_json(value, out)) {
        spdlog::warn("Codex protocol failed to serialize JSON payload");
        return "{}";
    }
    return out;
}

std::string buildRequestLine(int id, std::string_view method, std::string_view paramsJson)
{
    std::string escapedMethod;
    (void)glz::write_json(method, escapedMethod);
    std::string line;
    line.reserve(paramsJson.size() + escapedMethod.size() + 40);
    line += "{\"id\":";
    line += std::to_string(id);
    line += ",\"method\":";
    line += escapedMethod;
    line += ",\"params\":";
    line += paramsJson.empty() ? "{}" : paramsJson;
    line += "}\n";
    return line;
}

std::string extractErrorDetails(std::string_view rawErr,
                                std::string_view fallbackMsg,
                                std::string_view fallbackDetail)
{
    std::string msg = trimAscii(fallbackMsg);
    std::string detail = trimAscii(fallbackDetail);
    const std::string trimmed = trimAscii(rawErr);

    if (!trimmed.empty() && trimmed != "null") {
        if (trimmed.front() == '{') {
            ErrorObject obj;
            if (!glz::read<kReadOpts>(obj, trimmed)) {
                if (!trimAscii(obj.message).empty()) msg = trimAscii(obj.message);
                if (!trimAscii(obj.additionalDetails).empty()) detail = trimAscii(obj.additionalDetails);
            }
        } else if (trimmed.front() == '"') {
            std::string strVal;
            if (!glz::read_json(strVal, trimmed) && !trimAscii(strVal).empty()) {
                msg = trimAscii(strVal);
            }
        }
    }

    if (!detail.empty() && msg.find(detail) == std::string::npos) {
        return msg.empty() ? detail : (msg + "\n" + detail);
    }
    return msg;
}

std::string pickTurnId(const std::optional<TurnRef> &turn,
                       const std::string &turnId,
                       const std::string &topLevelId = {})
{
    if (turn.has_value() && !turn->id.empty()) return turn->id;
    if (!turnId.empty()) return turnId;
    return topLevelId;
}

std::string joinStrings(const std::vector<std::string> &parts, std::string_view sep)
{
    std::string out;
    for (const auto &part : parts) {
        if (trimAscii(part).empty()) continue;
        if (!out.empty()) out += sep;
        out += part;
    }
    return out;
}

std::string extractRawTextArray(const glz::raw_json &rawField, bool separateWithNewline)
{
    const std::string trimmed = trimAscii(rawField.str);
    if (trimmed.empty() || trimmed == "null") return {};
    if (trimmed.front() == '"') {
        std::string single;
        return (!glz::read_json(single, trimmed)) ? single : std::string{};
    }
    if (trimmed.front() != '[') return {};
    std::vector<std::string> strings;
    if (!glz::read<kReadOpts>(strings, trimmed)) {
        return joinStrings(strings, separateWithNewline ? "\n" : "");
    }
    std::vector<ContentPart> parts;
    if (!glz::read<kReadOpts>(parts, trimmed)) {
        std::string out;
        for (const auto &part : parts) {
            if (part.text.empty()) continue;
            if (separateWithNewline && !out.empty()) out += "\n";
            out += part.text;
        }
        return out;
    }
    return {};
}

std::string extractItemText(const ItemPayload &item)
{
    if (item.type == "reasoning") {
        const std::string summary = extractRawTextArray(item.summary, true);
        const std::string content = extractRawTextArray(item.content, true);
        if (summary.empty()) return content;
        if (content.empty() || content == summary) return summary;
        return summary + "\n\n" + content;
    }
    if (!item.text.empty()) return item.text;
    const std::string content = extractRawTextArray(item.content, false);
    if (!content.empty()) return content;
    return extractRawTextArray(item.summary, true);
}

std::string joinFileChangePaths(const std::vector<FileChangeEntry> &changes)
{
    std::string joined;
    const std::size_t cap = std::min<std::size_t>(changes.size(), 4);
    for (std::size_t i = 0; i < cap; ++i) {
        if (i > 0) joined += ", ";
        joined += changes[i].path;
    }
    if (changes.size() > cap) {
        joined += " (+" + std::to_string(changes.size() - cap) + ")";
    }
    return joined;
}

std::string extractItemDetail(const ItemPayload &item)
{
    if (!item.command.empty()) return item.command;
    if (!item.changes.empty()) return joinFileChangePaths(item.changes);
    if (!item.tool.empty()) return item.server.empty() ? item.tool : (item.server + "/" + item.tool);
    if (!item.query.empty()) return item.query;
    if (!item.agentPath.empty()) return item.kind.empty() ? item.agentPath : (item.agentPath + " · " + item.kind);
    if (!item.prompt.empty()) return truncateBytes(item.prompt, 96);
    if (item.type == "sleep" && item.durationMs.has_value()) return formatElapsedSeconds(*item.durationMs);
    return {};
}

std::string formatTurnPlanOutput(const TurnPlanParams &p)
{
    std::string out;
    if (p.explanation.has_value() && !trimAscii(*p.explanation).empty()) {
        out = trimAscii(*p.explanation);
    }
    for (const auto &step : p.plan) {
        if (trimAscii(step.step).empty()) continue;
        if (!out.empty()) out += "\n";
        const std::string marker = (step.status == "completed") ? "[x] "
            : (step.status == "inProgress") ? "[~] " : "[ ] ";
        out += marker + step.step;
    }
    return out;
}

std::string formatSurfaceWarning(std::string_view method, const NoticeParams &p)
{
    if (method == "warning" || method == "guardianWarning") {
        return trimAscii(p.message);
    }
    if (method == "configWarning" || method == "deprecationNotice") {
        std::string text = trimAscii(p.summary);
        if (p.details.has_value() && !trimAscii(*p.details).empty()) {
            const std::string detail = trimAscii(*p.details);
            text = text.empty() ? detail : (text + "\n" + detail);
        }
        if (p.path.has_value() && !trimAscii(*p.path).empty()) {
            const std::string path = trimAscii(*p.path);
            text = text.empty() ? path : (text + " (" + path + ")");
        }
        return text;
    }
    if (method == "windows/worldWritableWarning") {
        if (p.failedScan) return "Windows 目录权限扫描失败";
        std::string paths;
        const std::size_t cap = std::min<std::size_t>(p.samplePaths.size(), 3);
        for (std::size_t i = 0; i < cap; ++i) {
            if (i > 0) paths += ", ";
            paths += p.samplePaths[i];
        }
        if (p.extraCount > 0) {
            paths += " (+" + std::to_string(p.extraCount) + ")";
        }
        return paths.empty()
            ? "Windows 目录存在全局可写权限风险"
            : ("Windows 目录全局可写警告: " + paths);
    }
    return trimAscii(p.message);
}

TokenUsageSnapshot extractTokenUsage(const ThreadTokenUsagePayload &payload)
{
    TokenUsageSnapshot snap;
    const auto hasTokens = [](const TokenUsageBreakdown &b) {
        return b.totalTokens > 0 || b.inputTokens > 0 || b.outputTokens > 0;
    };
    const TokenUsageBreakdown *src = nullptr;
    if (payload.last.has_value() && hasTokens(*payload.last)) {
        src = &(*payload.last);
    } else if (payload.total.has_value()) {
        src = &(*payload.total);
    }
    if (src != nullptr) {
        snap.inputTokens = src->inputTokens;
        snap.outputTokens = src->outputTokens;
        snap.cachedInputTokens = src->cachedInputTokens;
        snap.reasoningOutputTokens = src->reasoningOutputTokens;
        snap.totalTokens = (src->totalTokens > 0) ? src->totalTokens : (src->inputTokens + src->outputTokens);
    }
    if (payload.modelContextWindow.has_value() && *payload.modelContextWindow > 0) {
        snap.modelContextWindow = *payload.modelContextWindow;
        snap.hasModelContextWindow = true;
    }
    return snap;
}

} // namespace wire

using namespace wire;

std::string trimAscii(std::string_view sv)
{
    return trimAsciiInline(sv);
}

std::string truncateBytes(std::string_view sv, std::size_t maxBytes)
{
    return (sv.size() <= maxBytes) ? std::string(sv) : std::string(sv.substr(0, maxBytes));
}

bool hasErrorPayload(std::string_view errJson)
{
    const std::string trimmed = trimAscii(errJson);
    return !trimmed.empty() && trimmed != "null" && trimmed != "{}";
}

std::string extractErrorMessage(std::string_view rawErr)
{
    return extractErrorDetails(rawErr, {}, {});
}

ThreadOpenInfo parseThreadOpenResult(std::string_view resultJson)
{
    ThreadOpenResult parsed;
    (void)glz::read<kReadOpts>(parsed, resultJson);
    ThreadOpenInfo out;
    out.threadId = (parsed.thread.has_value() && !parsed.thread->id.empty())
        ? parsed.thread->id
        : parsed.threadId;
    out.model = parsed.model;
    return out;
}

std::string parseTurnStartId(std::string_view resultJson)
{
    TurnStartResult parsed;
    (void)glz::read<kReadOpts>(parsed, resultJson);
    return pickTurnId(parsed.turn, parsed.turnId, parsed.id);
}

IncomingMessage parseIncomingLine(std::string_view line)
{
    IncomingMessage msg;
    RpcEnvelope env;
    if (glz::read<kReadOpts>(env, line)) return msg;

    const bool hasMethod = env.method.has_value();
    const bool hasId = env.id.has_value() && !env.id->str.empty() && env.id->str != "null";
    if (!hasMethod && hasId) {
        msg.kind = IncomingKind::Response;
        std::int64_t val = -1;
        if (!glz::read_json(val, env.id->str)) msg.responseId = static_cast<int>(val);
        msg.resultJson = std::move(env.result.str);
        msg.errorJson = std::move(env.error.str);
        return msg;
    }
    if (!hasMethod) return msg;

    msg.method = std::move(*env.method);
    if (hasId) {
        msg.kind = IncomingKind::ReverseRequest;
        msg.rawIdJson = std::move(env.id->str);
        return msg;
    }

    msg.bucket = classifyCodexNotification(msg.method);
    if (msg.bucket == CodexEventBucket::SuppressedBenign) {
        msg.kind = IncomingKind::SuppressedNotification;
        return msg;
    }

    if (msg.method == "item/agentMessage/delta"
        || msg.method == "item/reasoning/summaryTextDelta"
        || msg.method == "item/reasoning/summaryDelta"
        || msg.method == "item/reasoning/textDelta"
        || msg.method == "item/reasoning/rawContentDelta"
        || msg.method == "item/plan/delta"
        || msg.method == "item/commandExecution/outputDelta"
        || msg.method == "item/fileChange/outputDelta") {
        DeltaParams p;
        if (!glz::read<kReadOpts>(p, env.params.str)) {
            if (msg.method == "item/agentMessage/delta") msg.kind = IncomingKind::AgentMessageDelta;
            else if (msg.method == "item/plan/delta") msg.kind = IncomingKind::PlanDelta;
            else if (msg.method.starts_with("item/reasoning/")) msg.kind = IncomingKind::ReasoningDelta;
            else msg.kind = IncomingKind::ToolOutputDelta;
            msg.turnId = pickTurnId(p.turn, p.turnId);
            msg.itemId = std::move(p.itemId);
            msg.delta = std::move(p.delta);
        }
        return msg;
    }

    if (msg.method == "item/reasoning/summaryPartAdded") {
        DeltaParams p;
        (void)glz::read<kReadOpts>(p, env.params.str);
        msg.kind = IncomingKind::ReasoningSummaryPartAdded;
        msg.turnId = pickTurnId(p.turn, p.turnId);
        msg.itemId = std::move(p.itemId);
        return msg;
    }

    if (msg.method == "item/fileChange/patchUpdated") {
        FilePatchParams p;
        if (!glz::read<kReadOpts>(p, env.params.str)) {
            msg.kind = IncomingKind::FilePatchUpdated;
            msg.turnId = pickTurnId(p.turn, p.turnId);
            msg.itemId = std::move(p.itemId);
            msg.itemDetail = joinFileChangePaths(p.changes);
        }
        return msg;
    }

    if (msg.method == "turn/started") {
        TurnOrErrorParams p;
        (void)glz::read<kReadOpts>(p, env.params.str);
        msg.kind = IncomingKind::TurnStarted;
        msg.turnId = pickTurnId(p.turn, p.turnId, p.id);
        return msg;
    }

    if (msg.method == "item/started" || msg.method == "item/completed") {
        ItemNotificationParams p;
        if (!glz::read<kReadOpts>(p, env.params.str)) {
            msg.kind = (msg.method == "item/completed")
                ? IncomingKind::ItemCompleted
                : IncomingKind::ItemStarted;
            msg.turnId = pickTurnId(p.turn, p.turnId);
            if (p.item.has_value()) {
                msg.itemDetail = extractItemDetail(*p.item);
                msg.itemText = extractItemText(*p.item);
                if (p.item->type == "reasoning") {
                    msg.itemReasoningSummary = extractRawTextArray(p.item->summary, true);
                    msg.itemReasoningContent = extractRawTextArray(p.item->content, true);
                }
                msg.itemId = std::move(p.item->id);
                msg.itemType = std::move(p.item->type);
                msg.itemStatus = std::move(p.item->status);
                msg.itemCommand = std::move(p.item->command);
                msg.itemOutput = !p.item->aggregatedOutput.empty()
                    ? std::move(p.item->aggregatedOutput)
                    : std::move(p.item->output);
                if (p.item->exitCode.has_value()) {
                    msg.itemExitCode = *p.item->exitCode;
                    msg.hasItemExitCode = true;
                }
                if (p.item->durationMs.has_value()) {
                    msg.itemDurationMs = *p.item->durationMs;
                    msg.hasItemDurationMs = true;
                }
            }
        }
        return msg;
    }

    if (msg.method == "turn/plan/updated") {
        TurnPlanParams p;
        if (!glz::read<kReadOpts>(p, env.params.str)) {
            msg.kind = IncomingKind::TurnPlanUpdated;
            msg.turnId = pickTurnId(p.turn, p.turnId);
            msg.itemText = formatTurnPlanOutput(p);
        }
        return msg;
    }

    if (msg.method == "thread/compacted") {
        TurnOrErrorParams p;
        (void)glz::read<kReadOpts>(p, env.params.str);
        msg.kind = IncomingKind::ThreadCompacted;
        msg.turnId = pickTurnId(p.turn, p.turnId);
        msg.warningSeverity = "info";
        msg.errorMessage = "上下文已压缩";
        return msg;
    }

    if (msg.method == "model/rerouted") {
        ModelReroutedParams p;
        if (!glz::read<kReadOpts>(p, env.params.str)) {
            msg.kind = IncomingKind::ModelRerouted;
            msg.turnId = pickTurnId(p.turn, p.turnId);
            msg.fromModel = std::move(p.fromModel);
            msg.toModel = std::move(p.toModel);
            msg.rerouteReason = trimAscii(p.reason.str);
            msg.warningSeverity = "info";
            msg.errorMessage = formatModelReroutedNotice(msg.fromModel, msg.toModel);
        }
        return msg;
    }

    if (msg.method == "thread/tokenUsage/updated") {
        TokenUsageParams p;
        if (!glz::read<kReadOpts>(p, env.params.str) && p.tokenUsage.has_value()) {
            msg.kind = IncomingKind::TokenUsageUpdated;
            msg.turnId = pickTurnId(p.turn, p.turnId);
            msg.tokenUsage = extractTokenUsage(*p.tokenUsage);
        }
        return msg;
    }

    if (msg.method == "thread/name/updated") {
        ThreadNameParams p;
        if (!glz::read<kReadOpts>(p, env.params.str)) {
            msg.kind = IncomingKind::ThreadNameUpdated;
            msg.threadName = !p.threadName.empty() ? std::move(p.threadName) : std::move(p.name);
        }
        return msg;
    }

    if (msg.method == "turn/completed") {
        TurnOrErrorParams p;
        (void)glz::read<kReadOpts>(p, env.params.str);
        msg.kind = IncomingKind::TurnCompleted;
        msg.turnId = pickTurnId(p.turn, p.turnId, p.id);
        msg.turnStatus = (p.turn.has_value() && !p.turn->status.empty())
            ? p.turn->status
            : "completed";
        if (p.turn.has_value()) {
            msg.errorMessage = extractErrorDetails(
                p.turn->error.str, p.turn->message, p.turn->additionalDetails);
        }
        if (msg.errorMessage.empty()) {
            msg.errorMessage = extractErrorDetails(p.error.str, p.message, p.additionalDetails);
        }
        return msg;
    }

    if (msg.method == "error") {
        TurnOrErrorParams p;
        if (!glz::read<kReadOpts>(p, env.params.str)) {
            msg.kind = IncomingKind::ErrorNotification;
            msg.turnId = pickTurnId(p.turn, p.turnId);
            msg.willRetry = p.willRetry;
            msg.warningSeverity = p.willRetry ? "warning" : "error";
            msg.errorMessage = extractErrorDetails(p.error.str, p.message, p.additionalDetails);
        }
        return msg;
    }

    if (msg.bucket == CodexEventBucket::ErrorSurface) {
        NoticeParams p;
        if (!glz::read<kReadOpts>(p, env.params.str)) {
            msg.kind = IncomingKind::WarningNotification;
            msg.turnId = pickTurnId(p.turn, p.turnId);
            msg.warningSeverity = "warning";
            msg.errorMessage = formatSurfaceWarning(msg.method, p);
        }
        return msg;
    }

    msg.kind = IncomingKind::OtherNotification;
    return msg;
}

std::string encodeInitializeRequest(int id)
{
    InitializeParams params;
    return buildRequestLine(id, "initialize", toJsonCompact(params));
}

std::string encodeInitializedNotification()
{
    return "{\"method\":\"initialized\"}\n";
}

std::string encodeThreadOpenRequest(int id, std::string_view cwd, std::string_view resumeThreadId)
{
    if (!resumeThreadId.empty()) {
        return buildRequestLine(
            id, "thread/resume", toJsonCompact(ThreadResumeParams{std::string(cwd), std::string(resumeThreadId)}));
    }
    return buildRequestLine(id, "thread/start", toJsonCompact(ThreadStartParams{std::string(cwd)}));
}

std::string encodeTurnStartRequest(int id, std::string_view threadId, std::string_view text)
{
    TurnStartParams params;
    params.threadId = std::string(threadId);
    params.input.push_back(TurnInputItem{"text", std::string(text)});
    return buildRequestLine(id, "turn/start", toJsonCompact(params));
}

std::string encodeTurnInterruptRequest(int id, std::string_view threadId, std::string_view turnId)
{
    return buildRequestLine(
        id, "turn/interrupt", toJsonCompact(TurnInterruptParams{std::string(threadId), std::string(turnId)}));
}

std::string encodeReverseDeclineReply(std::string_view rawIdJson)
{
    ReverseDeclineReply reply;
    reply.id.str = std::string(rawIdJson);
    return toJsonCompact(reply) + "\n";
}

std::string encodeReverseAcceptReply(std::string_view rawIdJson)
{
    ReverseAcceptReply reply;
    reply.id.str = std::string(rawIdJson);
    return toJsonCompact(reply) + "\n";
}

std::string formatElapsedSeconds(std::int64_t ms)
{
    if (ms <= 0) return {};
    if (ms < 60000) {
        const std::int64_t tenths = std::max<std::int64_t>(1, (ms + 50) / 100);
        return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + "s";
    }
    const std::int64_t totalSec = ms / 1000;
    return std::to_string(totalSec / 60) + "m " + std::to_string(totalSec % 60) + "s";
}

} // namespace castor::codex
