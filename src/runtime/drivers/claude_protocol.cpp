#include "runtime/drivers/claude_protocol.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>

namespace castor::claude {

namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaxToolDetailBytes = 160;
constexpr std::size_t kMaxToolOutputBytes = 16384;

std::string toLowerAscii(std::string_view sv)
{
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return out;
}

std::string jsonStringField(const Json &obj, std::string_view key)
{
    if (!obj.is_object()) return {};
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

std::int64_t jsonInt64Field(const Json &obj, std::string_view key)
{
    if (!obj.is_object()) return 0;
    const auto it = obj.find(key);
    if (it == obj.end()) return 0;
    if (it->is_number_integer()) return it->get<std::int64_t>();
    if (it->is_number_unsigned()) return static_cast<std::int64_t>(it->get<std::uint64_t>());
    if (it->is_number_float()) return static_cast<std::int64_t>(it->get<double>());
    return 0;
}

bool jsonBoolField(const Json &obj, std::string_view key)
{
    if (!obj.is_object()) return false;
    const auto it = obj.find(key);
    return it != obj.end() && it->is_boolean() && it->get<bool>();
}

void populateUsage(const Json &usageObj, TokenUsageSnapshot &out)
{
    if (!usageObj.is_object()) return;
    bool any = false;
    if (usageObj.contains("input_tokens")) {
        out.inputTokens = jsonInt64Field(usageObj, "input_tokens");
        any = true;
    }
    if (usageObj.contains("output_tokens")) {
        out.outputTokens = jsonInt64Field(usageObj, "output_tokens");
        any = true;
    }
    if (usageObj.contains("cache_read_input_tokens")) {
        out.cachedInputTokens = jsonInt64Field(usageObj, "cache_read_input_tokens");
        any = true;
    }
    if (usageObj.contains("cache_creation_input_tokens")) {
        out.cacheCreationInputTokens = jsonInt64Field(usageObj, "cache_creation_input_tokens");
        any = true;
    }
    if (any) {
        out.hasUsage = true;
        out.totalTokens = out.inputTokens + out.outputTokens
                        + out.cachedInputTokens + out.cacheCreationInputTokens;
    }
}

void populateModelContextWindow(const Json &root, std::string_view preferredModel, TokenUsageSnapshot &out)
{
    const auto it = root.find("modelUsage");
    if (it == root.end() || !it->is_object()) return;

    std::int64_t fallbackWindow = 0;
    for (const auto &[modelKey, entry] : it->items()) {
        if (!entry.is_object()) continue;
        const std::int64_t cw = jsonInt64Field(entry, "contextWindow");
        if (cw <= 0) continue;
        if (!preferredModel.empty() && modelKey == preferredModel) {
            out.modelContextWindow = cw;
            out.hasModelContextWindow = true;
            return;
        }
        if (fallbackWindow == 0) fallbackWindow = cw;
    }
    if (fallbackWindow > 0) {
        out.modelContextWindow = fallbackWindow;
        out.hasModelContextWindow = true;
    }
}

std::string formatToolInputSummary(std::string_view toolName, const Json &input)
{
    if (!input.is_object()) {
        return input.is_string() ? truncateBytes(input.get<std::string>(), kMaxToolDetailBytes) : std::string{};
    }

    const std::string lower = toLowerAscii(toolName);
    if (lower == "bash" || lower == "powershell" || lower == "shell" || lower == "terminal") {
        const std::string cmd = jsonStringField(input, "command");
        if (!cmd.empty()) return truncateBytes(cmd, kMaxToolDetailBytes);
    }
    if (lower == "read" || lower == "edit" || lower == "write" || lower == "multiedit"
        || lower == "notebookedit" || lower == "notebookread") {
        for (const std::string_view key : {"file_path", "notebook_path", "path"}) {
            const std::string p = jsonStringField(input, key);
            if (!p.empty()) return truncateBytes(p, kMaxToolDetailBytes);
        }
    }
    if (lower == "grep" || lower == "glob") {
        const std::string pattern = jsonStringField(input, "pattern");
        const std::string path = jsonStringField(input, "path");
        if (!pattern.empty()) {
            const std::string combined = path.empty() ? pattern : (pattern + " in " + path);
            return truncateBytes(combined, kMaxToolDetailBytes);
        }
    }
    if (lower == "ls") {
        const std::string path = jsonStringField(input, "path");
        if (!path.empty()) return truncateBytes(path, kMaxToolDetailBytes);
    }
    if (lower == "webfetch" || lower == "websearch") {
        for (const std::string_view key : {"url", "query"}) {
            const std::string v = jsonStringField(input, key);
            if (!v.empty()) return truncateBytes(v, kMaxToolDetailBytes);
        }
    }
    if (lower == "task" || lower == "agent") {
        for (const std::string_view key : {"description", "prompt"}) {
            const std::string v = jsonStringField(input, key);
            if (!v.empty()) return truncateBytes(v, kMaxToolDetailBytes);
        }
    }

    // Generic fallback: pick first non-empty string field or compact JSON preview.
    for (const std::string_view key : {"command", "file_path", "path", "pattern", "query", "url", "description"}) {
        const std::string v = jsonStringField(input, key);
        if (!v.empty()) return truncateBytes(v, kMaxToolDetailBytes);
    }
    return input.empty() ? std::string{} : truncateBytes(input.dump(), kMaxToolDetailBytes);
}

std::string extractToolResultText(const Json &block)
{
    const auto it = block.find("content");
    if (it == block.end() || it->is_null()) return {};
    if (it->is_string()) return truncateBytes(it->get<std::string>(), kMaxToolOutputBytes);
    if (it->is_array()) {
        std::string out;
        for (const auto &part : *it) {
            if (part.is_string()) {
                if (!out.empty()) out += '\n';
                out += part.get<std::string>();
            } else if (part.is_object()) {
                const std::string text = jsonStringField(part, "text");
                if (!text.empty()) {
                    if (!out.empty()) out += '\n';
                    out += text;
                }
            }
            if (out.size() >= kMaxToolOutputBytes) break;
        }
        return truncateBytes(out, kMaxToolOutputBytes);
    }
    if (it->is_object()) {
        return truncateBytes(it->dump(), kMaxToolOutputBytes);
    }
    return {};
}

std::string extractResultErrors(const Json &doc)
{
    std::string combined;
    const auto errIt = doc.find("errors");
    if (errIt != doc.end() && errIt->is_array()) {
        for (const auto &entry : *errIt) {
            std::string piece;
            if (entry.is_string()) {
                piece = trimAscii(entry.get<std::string>());
            } else if (entry.is_object()) {
                piece = trimAscii(jsonStringField(entry, "message"));
                if (piece.empty()) piece = trimAscii(jsonStringField(entry, "error"));
                if (piece.empty()) piece = entry.dump();
            }
            if (!piece.empty()) {
                if (!combined.empty()) combined += '\n';
                combined += piece;
            }
        }
    }
    if (combined.empty()) {
        combined = trimAscii(jsonStringField(doc, "result"));
    }
    if (combined.empty()) {
        combined = trimAscii(jsonStringField(doc, "error"));
    }
    return combined;
}

bool isReadOnlyTool(std::string_view lowerTool) noexcept
{
    constexpr std::array<std::string_view, 6> kReadOnly = {
        "read", "glob", "grep", "ls", "todoread", "notebookread",
    };
    return std::find(kReadOnly.begin(), kReadOnly.end(), lowerTool) != kReadOnly.end();
}

bool isAutoEditAllowedTool(std::string_view lowerTool) noexcept
{
    constexpr std::array<std::string_view, 12> kAllowed = {
        "read", "edit", "write", "multiedit", "notebookedit", "notebookread",
        "glob", "grep", "ls", "webfetch", "websearch", "todowrite",
    };
    return isReadOnlyTool(lowerTool)
        || std::find(kAllowed.begin(), kAllowed.end(), lowerTool) != kAllowed.end();
}

bool isShellTool(std::string_view lowerTool) noexcept
{
    return lowerTool == "bash" || lowerTool == "powershell" || lowerTool == "shell" || lowerTool == "terminal";
}

bool isDestructiveShellCommand(std::string_view cmd)
{
    const std::string lower = toLowerAscii(cmd);
    constexpr std::array<std::string_view, 22> kPatterns = {
        "rm -rf", "rm -fr", "rm -r /", "rm -r ~", "rmdir /s", "rd /s",
        "del /f /s /q", "remove-item -recurse -force", "format ",
        "mkfs", "dd if=", "shutdown", "reboot",
        "git push --force", "git push -f", "git reset --hard",
        "git clean -fd", "git clean -xdf", "drop table", "drop database",
        ":(){", "reg delete",
    };
    for (const std::string_view pat : kPatterns) {
        if (lower.find(pat) != std::string::npos) {
            return true;
        }
    }
    return false;
}

bool isGenericModelPlaceholder(std::string_view model) noexcept
{
    return model.empty() || model == "claude" || model == "claude code";
}

} // namespace

ClaudeEventBucket classifyClaudeEvent(std::string_view type,
                                      std::string_view subtype,
                                      bool isError) noexcept
{
    if (type == "stream_event") {
        if (subtype == "ping" || subtype == "content_block_start"
            || subtype == "content_block_stop" || subtype == "message_stop") {
            return ClaudeEventBucket::SuppressedBenign;
        }
        if (subtype == "content_block_delta" || subtype == "message_delta") {
            return ClaudeEventBucket::StreamIntoItem;
        }
        if (subtype == "message_start") {
            return ClaudeEventBucket::StatusChrome;
        }
        return ClaudeEventBucket::SuppressedBenign;
    }

    if (type == "assistant" || type == "user" || type == "tool_use_summary") {
        return ClaudeEventBucket::TimelineSubstantive;
    }

    if (type == "system") {
        if (subtype == "hook_started" || subtype == "hook_progress" || subtype == "hook_response") {
            return ClaudeEventBucket::SuppressedBenign;
        }
        if (subtype == "compact_boundary" || subtype == "local_command_output"
            || subtype == "memory_recall") {
            return ClaudeEventBucket::TimelineSubstantive;
        }
        if (subtype == "permission_denied" || subtype == "model_refusal_no_fallback"
            || subtype == "mirror_error") {
            return ClaudeEventBucket::ErrorSurface;
        }
        if (subtype == "init" || subtype == "status" || subtype == "api_retry"
            || subtype == "control_request_progress" || subtype == "model_refusal_fallback") {
            return ClaudeEventBucket::StatusChrome;
        }
        if (isError || subtype.find("error") != std::string_view::npos
            || subtype.find("denied") != std::string_view::npos) {
            return ClaudeEventBucket::ErrorSurface;
        }
        return ClaudeEventBucket::StatusChrome;
    }

    if (type == "result") {
        if (isError || subtype.starts_with("error_")) {
            return ClaudeEventBucket::ErrorSurface;
        }
        return ClaudeEventBucket::StatusChrome;
    }

    if (type == "tool_progress" || type == "rate_limit_event" || type == "control_request") {
        return ClaudeEventBucket::StatusChrome;
    }

    return ClaudeEventBucket::SuppressedBenign;
}

std::string trimAscii(std::string_view sv)
{
    std::size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) ++start;
    std::size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) --end;
    return std::string(sv.substr(start, end - start));
}

std::string truncateBytes(std::string_view sv, std::size_t maxBytes)
{
    return (sv.size() <= maxBytes) ? std::string(sv) : std::string(sv.substr(0, maxBytes));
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

std::string toolKindForClaudeTool(std::string_view toolName)
{
    const std::string lower = toLowerAscii(toolName);
    if (isShellTool(lower)) return "command";
    if (lower == "read" || lower == "edit" || lower == "write" || lower == "multiedit"
        || lower == "notebookedit" || lower == "notebookread" || lower == "ls") {
        return "file";
    }
    if (lower == "grep" || lower == "glob") return "search";
    if (lower == "webfetch" || lower == "websearch") return "web";
    if (lower.starts_with("mcp__")) return "mcp";
    if (lower == "task" || lower == "agent") return "agent";
    return "tool";
}

bool isValidEffortLevel(std::string_view effort) noexcept
{
    return effort == "low" || effort == "medium" || effort == "high"
        || effort == "xhigh" || effort == "max";
}

IncomingMessage parseIncomingLine(std::string_view line)
{
    IncomingMessage msg;
    const std::string trimmed = trimAscii(line);
    if (trimmed.empty() || trimmed.front() != '{') {
        return msg;
    }

    const Json doc = Json::parse(trimmed, nullptr, false);
    if (!doc.is_object()) {
        return msg;
    }

    msg.type = jsonStringField(doc, "type");
    if (msg.type.empty()) {
        return msg;
    }
    msg.subtype = jsonStringField(doc, "subtype");
    msg.sessionId = jsonStringField(doc, "session_id");
    msg.isError = jsonBoolField(doc, "is_error");

    if (msg.type == "system") {
        msg.bucket = classifyClaudeEvent(msg.type, msg.subtype, msg.isError);
        if (msg.bucket == ClaudeEventBucket::SuppressedBenign) {
            msg.kind = IncomingKind::Suppressed;
            return msg;
        }
        if (msg.subtype == "init") {
            msg.kind = IncomingKind::SystemInit;
            msg.model = jsonStringField(doc, "model");
            if (const auto toolsIt = doc.find("tools"); toolsIt != doc.end() && toolsIt->is_array()) {
                for (const auto &t : *toolsIt) {
                    if (t.is_string()) {
                        msg.tools.push_back(t.get<std::string>());
                    } else if (t.is_object()) {
                        const std::string name = jsonStringField(t, "name");
                        if (!name.empty()) msg.tools.push_back(name);
                    }
                }
            }
            return msg;
        }
        msg.kind = IncomingKind::SystemNotice;
        if (msg.subtype == "compact_boundary") {
            msg.noticeSeverity = "info";
            msg.errorMessage = "上下文已压缩";
        } else if (msg.subtype == "permission_denied" || msg.subtype == "model_refusal_no_fallback"
                   || msg.subtype == "mirror_error") {
            msg.noticeSeverity = "error";
            msg.errorMessage = jsonStringField(doc, "message");
            if (msg.errorMessage.empty()) msg.errorMessage = jsonStringField(doc, "error");
            if (msg.errorMessage.empty()) msg.errorMessage = msg.subtype;
        } else if (msg.subtype == "api_retry") {
            msg.noticeSeverity = "warning";
            msg.willRetry = true;
            msg.errorMessage = jsonStringField(doc, "message");
            if (msg.errorMessage.empty()) msg.errorMessage = jsonStringField(doc, "error");
        } else if (msg.subtype == "local_command_output" || msg.subtype == "memory_recall"
                   || msg.subtype == "model_refusal_fallback") {
            msg.noticeSeverity = "info";
            msg.errorMessage = jsonStringField(doc, "message");
            if (msg.errorMessage.empty()) msg.errorMessage = jsonStringField(doc, "content");
        } else {
            msg.noticeSeverity = (msg.bucket == ClaudeEventBucket::ErrorSurface) ? "error" : "warning";
            msg.errorMessage = jsonStringField(doc, "message");
            if (msg.errorMessage.empty()) msg.errorMessage = jsonStringField(doc, "error");
        }
        return msg;
    }

    if (msg.type == "stream_event") {
        const auto evIt = doc.find("event");
        if (evIt == doc.end() || !evIt->is_object()) {
            msg.kind = IncomingKind::Suppressed;
            msg.bucket = ClaudeEventBucket::SuppressedBenign;
            return msg;
        }
        const Json &ev = *evIt;
        const std::string evType = jsonStringField(ev, "type");
        msg.subtype = evType;
        msg.bucket = classifyClaudeEvent(msg.type, evType, false);
        if (evType == "content_block_delta") {
            if (ev.contains("index") && ev["index"].is_number_integer()) {
                msg.contentBlockIndex = ev["index"].get<int>();
            }
            const auto deltaIt = ev.find("delta");
            if (deltaIt != ev.end() && deltaIt->is_object()) {
                const std::string deltaType = jsonStringField(*deltaIt, "type");
                if (deltaType == "text_delta") {
                    msg.kind = IncomingKind::TextDelta;
                    msg.delta = jsonStringField(*deltaIt, "text");
                    return msg;
                }
                if (deltaType == "thinking_delta") {
                    msg.kind = IncomingKind::ThinkingDelta;
                    msg.delta = jsonStringField(*deltaIt, "thinking");
                    return msg;
                }
            }
            msg.kind = IncomingKind::Suppressed;
            msg.bucket = ClaudeEventBucket::SuppressedBenign;
            return msg;
        }
        if (evType == "message_start") {
            msg.kind = IncomingKind::MessageStart;
            if (const auto mIt = ev.find("message"); mIt != ev.end() && mIt->is_object()) {
                msg.model = jsonStringField(*mIt, "model");
                if (const auto uIt = mIt->find("usage"); uIt != mIt->end()) {
                    populateUsage(*uIt, msg.tokenUsage);
                }
            }
            return msg;
        }
        if (evType == "message_delta") {
            msg.kind = IncomingKind::MessageDelta;
            if (const auto uIt = ev.find("usage"); uIt != ev.end()) {
                populateUsage(*uIt, msg.tokenUsage);
            }
            return msg;
        }
        msg.kind = IncomingKind::Suppressed;
        return msg;
    }

    if (msg.type == "assistant") {
        msg.bucket = ClaudeEventBucket::TimelineSubstantive;
        msg.kind = IncomingKind::AssistantMessage;
        const auto mIt = doc.find("message");
        if (mIt != doc.end() && mIt->is_object()) {
            msg.model = jsonStringField(*mIt, "model");
            const auto cIt = mIt->find("content");
            if (cIt != mIt->end() && cIt->is_array()) {
                for (const auto &block : *cIt) {
                    if (!block.is_object()) continue;
                    const std::string btype = jsonStringField(block, "type");
                    ContentBlock cb;
                    if (btype == "tool_use") {
                        cb.type = ContentBlock::Type::ToolUse;
                        cb.id = jsonStringField(block, "id");
                        cb.name = jsonStringField(block, "name");
                        cb.toolKind = toolKindForClaudeTool(cb.name);
                        const auto inIt = block.find("input");
                        cb.detail = (inIt != block.end()) ? formatToolInputSummary(cb.name, *inIt) : std::string{};
                        cb.title = cb.detail.empty() ? cb.name : truncateBytes(cb.name + " · " + cb.detail, 96);
                        msg.blocks.push_back(std::move(cb));
                    } else if (btype == "thinking") {
                        cb.type = ContentBlock::Type::Thinking;
                        cb.text = jsonStringField(block, "thinking");
                        if (!cb.text.empty()) msg.blocks.push_back(std::move(cb));
                    } else if (btype == "text") {
                        cb.type = ContentBlock::Type::Text;
                        cb.text = jsonStringField(block, "text");
                        if (!cb.text.empty()) msg.blocks.push_back(std::move(cb));
                    }
                }
            }
        }
        return msg;
    }

    if (msg.type == "user") {
        msg.bucket = ClaudeEventBucket::TimelineSubstantive;
        msg.kind = IncomingKind::ToolResultMessage;
        const auto mIt = doc.find("message");
        if (mIt != doc.end() && mIt->is_object()) {
            const auto cIt = mIt->find("content");
            if (cIt != mIt->end() && cIt->is_array()) {
                for (const auto &block : *cIt) {
                    if (!block.is_object()) continue;
                    if (jsonStringField(block, "type") != "tool_result") continue;
                    ContentBlock cb;
                    cb.type = ContentBlock::Type::ToolResult;
                    cb.id = jsonStringField(block, "tool_use_id");
                    cb.isError = jsonBoolField(block, "is_error");
                    cb.text = extractToolResultText(block);
                    msg.blocks.push_back(std::move(cb));
                }
            }
        }
        return msg;
    }

    if (msg.type == "result") {
        msg.isError = msg.isError || msg.subtype.starts_with("error_");
        msg.bucket = classifyClaudeEvent(msg.type, msg.subtype, msg.isError);
        msg.kind = IncomingKind::Result;
        if (doc.contains("duration_ms")) {
            msg.durationMs = jsonInt64Field(doc, "duration_ms");
            msg.hasDurationMs = msg.durationMs > 0;
        }
        if (const auto uIt = doc.find("usage"); uIt != doc.end()) {
            populateUsage(*uIt, msg.tokenUsage);
        }
        populateModelContextWindow(doc, {}, msg.tokenUsage);
        if (msg.isError) {
            msg.noticeSeverity = "error";
            msg.errorMessage = extractResultErrors(doc);
            if (msg.errorMessage.empty()) {
                msg.errorMessage = msg.subtype.empty() ? "Claude turn failed" : msg.subtype;
            }
        } else {
            msg.resultText = jsonStringField(doc, "result");
        }
        return msg;
    }

    if (msg.type == "control_request") {
        msg.bucket = ClaudeEventBucket::StatusChrome;
        msg.kind = IncomingKind::ControlRequest;
        msg.requestId = jsonStringField(doc, "request_id");
        if (const auto reqIt = doc.find("request"); reqIt != doc.end() && reqIt->is_object()) {
            msg.requestSubtype = jsonStringField(*reqIt, "subtype");
            msg.requestToolName = jsonStringField(*reqIt, "tool_name");
            if (const auto inIt = reqIt->find("input"); inIt != reqIt->end()) {
                msg.requestInputJson = inIt->dump();
            } else {
                msg.requestInputJson = "{}";
            }
        }
        return msg;
    }

    msg.bucket = classifyClaudeEvent(msg.type, msg.subtype, msg.isError);
    if (msg.type == "tool_use_summary") {
        msg.kind = IncomingKind::ToolUseSummary;
        msg.resultText = jsonStringField(doc, "summary");
        return msg;
    }
    if (msg.type == "tool_progress") {
        msg.kind = IncomingKind::ToolProgress;
        msg.resultText = jsonStringField(doc, "tool_name");
        return msg;
    }
    if (msg.type == "rate_limit_event") {
        msg.kind = IncomingKind::RateLimitEvent;
        return msg;
    }

    msg.kind = (msg.bucket == ClaudeEventBucket::SuppressedBenign)
        ? IncomingKind::Suppressed
        : IncomingKind::Other;
    return msg;
}

std::vector<std::string> buildLaunchArgs(const LaunchOptions &options)
{
    std::vector<std::string> args = {
        "-p",
        "--output-format", "stream-json",
        "--verbose",
        "--include-partial-messages",
        "--input-format", "stream-json",
        "--permission-prompt-tool", "stdio",
    };

    const std::string resume = trimAscii(options.resumeSessionId);
    if (!resume.empty()) {
        args.emplace_back("--resume");
        args.push_back(resume);
    }

    const std::string model = trimAscii(options.model);
    if (!isGenericModelPlaceholder(toLowerAscii(model))) {
        args.emplace_back("--model");
        args.push_back(model);
    }

    const std::string effort = toLowerAscii(trimAscii(options.effort));
    if (isValidEffortLevel(effort)) {
        args.emplace_back("--effort");
        args.push_back(effort);
    }
    return args;
}

std::string encodeUserMessage(std::string_view text)
{
    Json doc = {
        {"type", "user"},
        {"message", {
            {"role", "user"},
            {"content", Json::array({{{"type", "text"}, {"text", std::string(text)}}})},
        }},
    };
    return doc.dump() + "\n";
}

std::string encodeControlResponse(std::string_view requestId,
                                  bool allow,
                                  std::string_view updatedInputJson,
                                  std::string_view denyMessage)
{
    Json decision;
    if (allow) {
        Json parsedInput = Json::object();
        if (!updatedInputJson.empty()) {
            Json candidate = Json::parse(updatedInputJson, nullptr, false);
            if (!candidate.is_discarded()) {
                parsedInput = std::move(candidate);
            }
        }
        decision = {
            {"behavior", "allow"},
            {"updatedInput", std::move(parsedInput)},
        };
    } else {
        decision = {
            {"behavior", "deny"},
            {"message", denyMessage.empty() ? std::string("Denied by Castor approval policy")
                                            : std::string(denyMessage)},
        };
    }

    Json doc = {
        {"type", "control_response"},
        {"response", {
            {"subtype", "success"},
            {"request_id", std::string(requestId)},
            {"response", std::move(decision)},
        }},
    };
    return doc.dump() + "\n";
}

ApprovalDecision evaluateToolApproval(std::string_view approvalPolicy,
                                      std::string_view toolName,
                                      std::string_view inputJson)
{
    const std::string policy = toLowerAscii(trimAscii(approvalPolicy));
    const std::string lowerTool = toLowerAscii(trimAscii(toolName));

    if (policy == "never") {
        return {true, "auto-approved (policy: never)"};
    }

    if (policy == "auto-edit") {
        if (isAutoEditAllowedTool(lowerTool)) {
            return {true, "auto-approved (policy: auto-edit)"};
        }
        if (isShellTool(lowerTool)) {
            const Json input = Json::parse(inputJson, nullptr, false);
            const std::string cmd = input.is_object() ? jsonStringField(input, "command") : std::string(inputJson);
            if (isDestructiveShellCommand(cmd)) {
                return {false, "Blocked potentially destructive command under auto-edit policy"};
            }
            return {true, "auto-approved safe command (policy: auto-edit)"};
        }
        return {false, "Tool '" + std::string(toolName) + "' requires manual approval under auto-edit policy"};
    }

    // Default / "on-request": allow read-only tools, deny mutating and shell tools
    // until interactive UI approval prompts are wired.
    if (isReadOnlyTool(lowerTool)) {
        return {true, "auto-approved read-only tool"};
    }
    return {false, "Tool '" + std::string(toolName) + "' denied under on-request policy (no interactive prompt attached)"};
}

} // namespace castor::claude
