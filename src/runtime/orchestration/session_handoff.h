#pragma once

#include "core/json/json_value.h"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Cross-agent session handoff and context compaction.
//
// A session ledger is an ordered list of JSON event records. When work moves to an agent that
// cannot resume the native thread (Codex to Claude Code, Claude Code to an ACP agent, or a fresh
// thread of the same agent) the target starts with an empty context. This module rebuilds the
// working state from the ledger: it ingests the records, compacts them under a deterministic
// character budget, and renders a handoff prompt or a continuation summary from the result.
// The code is pure C++ with no Qt, OS, clock, or random dependency, so one ledger always yields
// byte-identical output.
//
// Recognized record shapes:
// - Runtime registry envelope: {"seq", "type", "payload"} with the agent.* and orch.* types that
//   AgentSessionPool and the orchestrator append (RuntimeStore::loadSessionEvents).
// - Canonical session log: flat records with a "kind" from schema/session-event.schema.json
//   (<dataDir>/sessions/<id>.jsonl).
// - Journal items: flat records whose "kind" is a journal kind and that carry "toolCalls" and
//   "notices" arrays.

namespace castor::handoff {

// Agents that can hand work off or receive it. Values are the persisted JSON tokens.
enum class HandoffTargetAgent { Codex, Claude, Acp, Generic };

// "codex" | "claude" | "acp" | "generic".
inline std::string_view toString(HandoffTargetAgent agent) noexcept
{
    switch (agent) {
    case HandoffTargetAgent::Codex: return "codex";
    case HandoffTargetAgent::Claude: return "claude";
    case HandoffTargetAgent::Acp: return "acp";
    default: return "generic";
    }
}

// Anything but the three exact tokens reads as a generic agent, so a malformed packet never
// names the wrong one.
inline HandoffTargetAgent parseHandoffAgent(std::string_view token) noexcept
{
    if (token == "codex") return HandoffTargetAgent::Codex;
    if (token == "claude") return HandoffTargetAgent::Claude;
    if (token == "acp") return HandoffTargetAgent::Acp;
    return HandoffTargetAgent::Generic;
}

// The agent behind a vendor token as the desktop and the runtime record them ("codex", "openai",
// "anthropic", "opencode", ...). An unknown token stays generic rather than being guessed into the
// wrong agent.
inline HandoffTargetAgent agentForProvider(std::string_view provider)
{
    std::string token(provider);
    for (char &ch : token) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    const auto has = [&](std::string_view needle) { return token.find(needle) != std::string::npos; };
    if (has("acp") || has("antigravity") || has("gemini") || has("opencode") || has("cursor")) {
        return HandoffTargetAgent::Acp;
    }
    if (has("claude") || has("anthropic")) return HandoffTargetAgent::Claude;
    return has("codex") || has("openai") ? HandoffTargetAgent::Codex : HandoffTargetAgent::Generic;
}

// Lengths in this module count UTF-8 code points, never bytes, so one budget means the same for
// ASCII and for CJK text and no cut ever splits a character. An invalid byte counts as one code
// point, so non-empty text never measures zero.
inline std::size_t countChars(std::string_view text) noexcept
{
    std::size_t count = 0;
    for (const char ch : text) count += (static_cast<unsigned char>(ch) & 0xC0u) != 0x80u;
    return count;
}

// Byte offset of the code point boundary `chars` code points into `text`.
inline std::size_t charBoundary(std::string_view text, std::size_t chars) noexcept
{
    std::size_t offset = 0;
    for (std::size_t seen = 0; offset < text.size() && seen < chars; ++seen) {
        ++offset;
        while (offset < text.size() && (static_cast<unsigned char>(text[offset]) & 0xC0u) == 0x80u) ++offset;
    }
    return offset;
}

// Shortens text to at most `maxChars` code points by keeping its head and its tail and marking
// the cut, so the opening request and the closing conclusion of a long message both survive.
inline std::string excerpt(std::string_view text, std::size_t maxChars)
{
    const std::size_t total = countChars(text);
    if (total <= maxChars) return std::string(text);
    if (maxChars < 24) {  // too small for the marker: keep the head and end it with an ellipsis
        const std::string head(text.substr(0, charBoundary(text, maxChars >= 3 ? maxChars - 3 : maxChars)));
        return maxChars >= 3 ? head + "..." : head;
    }
    std::string marker;
    std::size_t kept = maxChars;
    // The marker names the exact number of code points dropped, so its width depends on the cut.
    for (;;) {
        marker = " [..." + std::to_string(total - kept) + " chars elided...] ";
        if (countChars(marker) + kept <= maxChars) break;
        --kept;
    }
    const std::size_t headChars = kept * 3 / 5;
    return std::string(text.substr(0, charBoundary(text, headChars))) + marker
           + std::string(text.substr(charBoundary(text, total - (kept - headChars))));
}

// Collapses whitespace to single spaces and keeps the head, within `maxChars` code points; for
// titles, errors, and digests. A cut text ends in an ellipsis that counts toward the cap.
inline std::string oneLine(std::string_view text, std::size_t maxChars)
{
    std::string out;
    bool pendingSpace = false;
    const auto isSpace = [](char ch) { return std::isspace(static_cast<unsigned char>(ch)) != 0; };
    for (const char ch : text) {
        if (isSpace(ch)) {
            pendingSpace = !out.empty();
            continue;
        }
        if (pendingSpace) out += ' ';
        pendingSpace = false;
        out += ch;
    }
    if (countChars(out) <= maxChars) return out;
    const std::string head(out.substr(0, charBoundary(out, maxChars >= 3 ? maxChars - 3 : maxChars)));
    return maxChars >= 3 ? head + "..." : head;  // a cap narrower than the ellipsis keeps the head alone
}

// JSON list helpers of the codecs below. The decoders never throw: a missing or mistyped
// member yields the default of its field.
template <class T, class Encode>
castor::json::JsonValue encodeList(const std::vector<T> &items, Encode encode)
{
    castor::json::JsonValue array = castor::json::JsonValue::array();
    for (const T &item : items) array.append(encode(item));
    return array;
}

template <class T, class Decode>
void decodeList(const castor::json::JsonValue &json, std::vector<T> &out, Decode decode)
{
    out.clear();
    for (const castor::json::JsonValue &item : json.asArray()) out.push_back(decode(item));
}

inline std::vector<std::string> decodeStrings(const castor::json::JsonValue &json)
{
    std::vector<std::string> out;
    for (const castor::json::JsonValue &item : json.asArray()) {
        if (item.isString()) out.push_back(item.asString());
    }
    return out;
}

// Reads a member that must be a non-negative size; anything else yields `fallback`.
inline std::size_t sizeMember(const castor::json::JsonValue &json, std::string_view key, std::size_t fallback)
{
    const std::int64_t value = json.getInt64(key, -1);
    return value < 0 ? fallback : static_cast<std::size_t>(value);
}

// Version of the persisted packet shape. Every record below carries its own JSON codec, so the
// shape is declared next to the fields it is built from.
inline constexpr std::int64_t kHandoffPacketVersion = 1;

// One ledger message. The containing field names the speaker. `seq` is the ledger ordinal of
// the record the text came from; 0 when the source shape carries none.
struct HandoffMessage {
    std::string text;
    std::int64_t seq = 0;

    castor::json::JsonValue toJson() const
    {
        return castor::json::JsonValue::object({{"text", text}, {"seq", seq}});
    }

    static HandoffMessage fromJson(const castor::json::JsonValue &json)
    {
        return {json.getString("text"), json.getInt64("seq")};
    }
};

// One tool invocation, merged from every ledger record that carried its id. `output` keeps the
// end of the real output when that output exceeded the tool output budget.
struct HandoffToolAction {
    std::string id;
    std::string kind;      // "command" | "file" | "search" | "web" | "mcp" | "plan" | "agent" | "tool"
    std::string toolName;  // agent-side tool name when the ledger records one (e.g. "Edit", "Bash")
    std::string title;
    std::string detail;
    std::string output;
    std::string status;  // "running" | "completed" | "failed"
    std::optional<int> exitCode;
    bool outputTruncated = false;

    castor::json::JsonValue toJson() const
    {
        using castor::json::JsonValue;
        return JsonValue::object({
            {"id", id},
            {"kind", kind},
            {"toolName", toolName},
            {"title", title},
            {"detail", detail},
            {"output", output},
            {"status", status},
            {"exitCode", exitCode ? JsonValue(*exitCode) : JsonValue()},
            {"outputTruncated", outputTruncated},
        });
    }

    static HandoffToolAction fromJson(const castor::json::JsonValue &json)
    {
        const castor::json::JsonValue &exit = json["exitCode"];
        return {json.getString("id"),          json.getString("kind"), json.getString("toolName"),
                json.getString("title"),       json.getString("detail"), json.getString("output"),
                json.getString("status"),      exit.isInt() ? std::optional<int>(exit.asInt()) : std::optional<int>(),
                json.getBool("outputTruncated")};
    }
};

// One agent binding observed in a ledger: which agent ran a stretch of the session and the
// native handle that resumes that stretch on the same agent.
struct HandoffSource {
    HandoffTargetAgent agent = HandoffTargetAgent::Generic;
    std::string provider;  // vendor token as recorded ("codex", "claude", "acp", "openai", ...)
    std::string model;
    std::string threadId;

    castor::json::JsonValue toJson() const
    {
        using castor::json::JsonValue;
        return JsonValue::object({
            {"agent", toString(agent)},
            {"provider", provider},
            {"model", model},
            {"threadId", threadId},
        });
    }

    static HandoffSource fromJson(const castor::json::JsonValue &json)
    {
        return {parseHandoffAgent(json.getString("agent")), json.getString("provider"), json.getString("model"),
                json.getString("threadId")};
    }
};

// Name for prompts and timelines, e.g. "Codex" or "ACP agent (opencode)". A provider token that
// differs from the agent's own token is appended, because it tells which product answered.
inline std::string describeSource(const HandoffSource &source)
{
    const char *name = "agent";
    switch (source.agent) {
    case HandoffTargetAgent::Codex: name = "Codex"; break;
    case HandoffTargetAgent::Claude: name = "Claude Code"; break;
    case HandoffTargetAgent::Acp: name = "ACP agent"; break;
    default: break;
    }
    if (source.provider.empty() || source.provider == toString(source.agent)) return name;
    return name + std::string(" (") + source.provider + ")";
}

// One user request and the assistant work that answered it.
struct HandoffTurn {
    std::int64_t index = 0;                 // 1-based position among the turns of the ledger
    HandoffMessage user;                    // request; empty when the retained ledger lost it
    std::vector<HandoffMessage> assistant;  // prose paragraphs in speaking order
    std::string provider;                   // vendor token active for this turn
    std::string model;
    std::string reasoning;  // tail of the agent's reasoning; carried for receipts, never rendered
    std::string error;      // non-empty when the turn ended in an error
    bool summarized = false;  // older than the verbatim window: excerpts only
    bool unfinished = false;  // the session moved on before the agent completed the turn

    castor::json::JsonValue toJson() const
    {
        using castor::json::JsonValue;
        JsonValue replies = JsonValue::array();
        for (const HandoffMessage &message : assistant) replies.append(message.toJson());
        return JsonValue::object({
            {"index", index},
            {"user", user.toJson()},
            {"assistant", std::move(replies)},
            {"provider", provider},
            {"model", model},
            {"reasoning", reasoning},
            {"error", error},
            {"summarized", summarized},
            {"unfinished", unfinished},
        });
    }

    static HandoffTurn fromJson(const castor::json::JsonValue &json)
    {
        HandoffTurn turn{json.getInt64("index"), HandoffMessage::fromJson(json["user"]), {},
                         json.getString("provider"),    json.getString("model"),
                         json.getString("reasoning"),   json.getString("error"),
                         json.getBool("summarized"),    json.getBool("unfinished")};
        decodeList(json["assistant"], turn.assistant, HandoffMessage::fromJson);
        return turn;
    }
};

// A permission prompt the source agent was waiting on when the session ended.
struct HandoffApproval {
    std::string id;
    std::string title;
    std::string detail;

    castor::json::JsonValue toJson() const
    {
        using castor::json::JsonValue;
        return JsonValue::object({{"id", id}, {"title", title}, {"detail", detail}});
    }

    static HandoffApproval fromJson(const castor::json::JsonValue &json)
    {
        return {json.getString("id"), json.getString("title"), json.getString("detail")};
    }
};

// Budget knobs of compaction.
struct HandoffOptions {
    std::size_t maxPromptChars = 24000;    // ceiling of every rendered prompt; 0 removes it
    std::size_t preserveRecentTurns = 4;   // newest turns kept word for word
    std::size_t maxToolOutputChars = 800;  // output kept per tool action
    std::size_t maxRecentActions = 12;     // newest tool actions kept in the packet
};

struct HandoffStats {
    std::size_t eventsSeen = 0;     // ledger records examined
    std::size_t eventsSkipped = 0;  // records ignored because they were malformed
    std::size_t turnsTotal = 0;     // turns found in the ledger, including summarized ones
    std::size_t actionsTotal = 0;   // tool actions found, including dropped ones
};

struct HandoffDecodeResult;

// Working state distilled from one session ledger.
struct HandoffPacket {
    std::string sessionId;
    std::string cwd;
    std::string goal;  // first user request; empty when the ledger lost it
    std::vector<HandoffSource> sources;      // most recently active binding last
    std::vector<HandoffTurn> turns;          // oldest first; the newest are the verbatim window
    std::vector<HandoffToolAction> actions;  // newest last
    std::vector<std::string> modifiedFiles;  // deduplicated, in first-touch order
    std::vector<std::string> inspectedFiles;
    std::vector<std::string> openErrors;  // errors no later turn recovered from
    std::vector<HandoffApproval> pendingApprovals;
    HandoffOptions options;  // the budgets the packet was compacted and is rendered under
    HandoffStats stats;
    std::vector<std::string> diagnostics;  // malformed input, one line per record at most

    // Binding that produced the most recent turn.
    HandoffSource source() const { return sources.empty() ? HandoffSource{} : sources.back(); }

    castor::json::JsonValue toJson() const
    {
        using castor::json::JsonValue;
        return JsonValue::object({
            {"version", kHandoffPacketVersion},
            {"sessionId", sessionId},
            {"cwd", cwd},
            {"goal", goal},
            {"sources", encodeList(sources, [](const HandoffSource &s) { return s.toJson(); })},
            {"turns", encodeList(turns, [](const HandoffTurn &t) { return t.toJson(); })},
            {"actions", encodeList(actions, [](const HandoffToolAction &a) { return a.toJson(); })},
            {"modifiedFiles", JsonValue::arrayFrom(modifiedFiles)},
            {"inspectedFiles", JsonValue::arrayFrom(inspectedFiles)},
            {"openErrors", JsonValue::arrayFrom(openErrors)},
            {"pendingApprovals", encodeList(pendingApprovals, [](const HandoffApproval &a) { return a.toJson(); })},
            {"options", JsonValue::object({{"maxPromptChars", options.maxPromptChars},
                                           {"preserveRecentTurns", options.preserveRecentTurns},
                                           {"maxToolOutputChars", options.maxToolOutputChars},
                                           {"maxRecentActions", options.maxRecentActions}})},
            {"stats", JsonValue::object({{"eventsSeen", stats.eventsSeen},
                                         {"eventsSkipped", stats.eventsSkipped},
                                         {"turnsTotal", stats.turnsTotal},
                                         {"actionsTotal", stats.actionsTotal}})},
            {"diagnostics", JsonValue::arrayFrom(diagnostics)},
        });
    }

    // Reads what toJson() wrote; unknown members are ignored and nothing throws.
    static HandoffDecodeResult fromJson(const castor::json::JsonValue &json);
};

struct HandoffDecodeResult {
    HandoffPacket packet;
    std::string error;  // empty on success
    bool ok = false;

    explicit operator bool() const noexcept { return ok; }
};

inline HandoffDecodeResult HandoffPacket::fromJson(const castor::json::JsonValue &json)
{
    HandoffDecodeResult result;
    if (!json.isObject()) result.error = "handoff packet must be a JSON object";
    else if (json.getInt64("version", 0) != kHandoffPacketVersion) {
        result.error = "unsupported handoff packet version " + std::to_string(json.getInt64("version", 0));
    }
    if (!result.error.empty()) return result;

    HandoffPacket &packet = result.packet;
    packet.sessionId = json.getString("sessionId");
    packet.cwd = json.getString("cwd");
    packet.goal = json.getString("goal");
    decodeList(json["sources"], packet.sources, HandoffSource::fromJson);
    decodeList(json["turns"], packet.turns, HandoffTurn::fromJson);
    decodeList(json["actions"], packet.actions, HandoffToolAction::fromJson);
    decodeList(json["pendingApprovals"], packet.pendingApprovals, HandoffApproval::fromJson);
    packet.modifiedFiles = decodeStrings(json["modifiedFiles"]);
    packet.inspectedFiles = decodeStrings(json["inspectedFiles"]);
    packet.openErrors = decodeStrings(json["openErrors"]);
    packet.diagnostics = decodeStrings(json["diagnostics"]);

    const castor::json::JsonValue &budgets = json["options"];
    const HandoffOptions defaults;
    packet.options.maxPromptChars = sizeMember(budgets, "maxPromptChars", defaults.maxPromptChars);
    packet.options.preserveRecentTurns = sizeMember(budgets, "preserveRecentTurns", defaults.preserveRecentTurns);
    packet.options.maxToolOutputChars = sizeMember(budgets, "maxToolOutputChars", defaults.maxToolOutputChars);
    packet.options.maxRecentActions = sizeMember(budgets, "maxRecentActions", defaults.maxRecentActions);
    const castor::json::JsonValue &counts = json["stats"];
    packet.stats.eventsSeen = sizeMember(counts, "eventsSeen", 0);
    packet.stats.eventsSkipped = sizeMember(counts, "eventsSkipped", 0);
    packet.stats.turnsTotal = sizeMember(counts, "turnsTotal", 0);
    packet.stats.actionsTotal = sizeMember(counts, "actionsTotal", 0);
    result.ok = true;
    return result;
}

// Ingests a ledger and compacts it under `options`. `events` is a JSON array of records or one
// record object. Malformed records are skipped and reported in packet.diagnostics.
HandoffPacket buildHandoffPacket(const castor::json::JsonValue &events, const HandoffOptions &options = {});

// Same, from newline-delimited JSON text such as a session log file.
HandoffPacket buildHandoffPacketFromNdjson(std::string_view ndjson, const HandoffOptions &options = {});

// First prompt for `target` when it takes the session over from packet.source(). The prompt
// carries the goal, the touched files, the latest command outcomes, the open errors and
// approvals, and the newest turns; it never exceeds packet.options.maxPromptChars.
std::string renderHandoffPrompt(const HandoffPacket &packet, HandoffTargetAgent target);

// Opening message for a new thread of the same session that continues from a compacted state.
// Same facts and budget as a handoff prompt, without the cross-agent framing.
std::string buildCompactedSummary(const HandoffPacket &packet);
std::string buildCompactedSummary(const castor::json::JsonValue &events, const HandoffOptions &options = {});

} // namespace castor::handoff
