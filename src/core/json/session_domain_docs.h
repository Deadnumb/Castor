#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Plain domain documents for the SQLite session store. Struct field names are
// the JSON payload keys, so payload text stays stable across rebuilds.
// Serialization lives in core/json/session_domain_codec.cpp (castor_json only);
// these structs carry no JSON library dependency themselves.
namespace castor::session_domain {

// One provider binding in a session's resume handle chain (Orca-aligned
// native tokens for Codex, Claude Code, and ACP agents).
struct ProviderHandleDoc {
    std::string provider;   // "codex" | "claude" | "acp" | "opencode" | "antigravity"
    std::string transport;  // "codex-app-server" | "claude-stream-json" | "acp"
    std::string agent;      // Optional ACP agent id (e.g. "opencode", "antigravity")
    std::string threadId;   // Codex native resume token
    std::string sessionId;  // Claude native resume token
    std::string leafUuid;   // Claude leaf pointer for exact-position resume
    std::string nativeId;   // ACP native session id
    std::string resumeCursor;
    std::int64_t boundAtMs = 0;

    // First non-empty of nativeId, sessionId, threadId: the token a driver
    // needs to resume this binding.
    std::string resumeToken() const;
};

// Persisted session header record (session_records.record_json).
struct SessionRecordDoc {
    int schemaVersion = 1;
    std::string sessionId;
    std::string projectId;
    std::string workspaceId;
    std::string launchDirectory;
    std::string provider;  // "codex" | "claude" | "acp" | "opencode" | "antigravity"
    std::string model;
    std::string effort;
    std::string permissionMode;
    std::string title;
    std::string titleSource;  // "prompt" | "user" | "provider" | "imported"
    std::string status;       // "idle" | "running" | "completed" | "waiting" | "failed"
    std::int64_t createdAtMs = 0;
    std::int64_t updatedAtMs = 0;
    std::vector<ProviderHandleDoc> providerHandleChain;
};

// One structured tool invocation inside a journal item.
struct ToolCallRecordDoc {
    std::string id;
    std::string kind;  // "command" | "file" | "mcp" | "search" | "plan" | "agent" | "tool"
    std::string title;
    std::string detail;
    std::string output;
    std::string status;  // "running" | "completed" | "failed"
    std::string durationText;
    std::optional<int> exitCode;
};

// Inline system notice attached to a journal item.
struct NoticeRecordDoc {
    std::string severity;  // "info" | "warning" | "error"
    std::string text;
    bool willRetry = false;
};

// One conversation journal entry (journal_items.payload_json): prose,
// reasoning, tool calls, notices, and token usage in a single document.
struct JournalItemDoc {
    std::string sessionId;
    std::string itemId;
    std::int64_t ordinal = 0;
    std::int64_t revision = 1;
    std::string kind;  // "turn.user" | "turn.assistant" | "turn.error" | "provider.switch" | "system.notice"
    std::string role;  // "user" | "assistant" | "system"
    std::string provider;
    std::string model;
    std::string text;
    std::string reasoning;
    std::string traceIcon;
    std::string traceText;
    std::string traceDuration;
    std::int64_t durationMs = 0;
    std::int64_t inputTokens = 0;
    std::int64_t outputTokens = 0;
    std::int64_t cachedInputTokens = 0;
    std::int64_t contextWindow = 0;
    std::vector<ToolCallRecordDoc> toolCalls;
    std::vector<NoticeRecordDoc> notices;
    std::int64_t createdAtMs = 0;
    std::int64_t updatedAtMs = 0;
};

// Compact JSON codecs (implemented strictly inside session_domain_codec.cpp).
// Encoders return an empty string on serialization failure; decoders reset
// `out` to a default document before parsing and return false on malformed
// input, leaving `out` defaulted.
std::string encodeSessionRecordJson(const SessionRecordDoc &doc);
bool decodeSessionRecordJson(std::string_view json, SessionRecordDoc &out);

std::string encodeJournalItemPayloadJson(const JournalItemDoc &doc);
bool decodeJournalItemPayloadJson(std::string_view json, JournalItemDoc &out);

std::string encodeProviderHandleChainJson(const std::vector<ProviderHandleDoc> &chain);
bool decodeProviderHandleChainJson(std::string_view json, std::vector<ProviderHandleDoc> &out);

} // namespace castor::session_domain
