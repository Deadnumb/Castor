#include "core/json/agent_wire.h"

#include <glaze/glaze.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace castor::json {

namespace detail {

constexpr glz::opts kCompactOpts{
    .skip_null_members = true,
    .prettify = false,
};

constexpr glz::opts kReadOpts{
    .null_terminated = false,
    .error_on_unknown_keys = false,
};

struct CodexClientInfo {
    std::string_view name;
    std::string_view title;
    std::string_view version;
};

struct CodexCapabilities {
    bool experimentalApi = true;
    bool requestAttestation = false;
    bool mcpServerOpenaiFormElicitation = false;
};

struct CodexInitializeParams {
    CodexClientInfo clientInfo;
    CodexCapabilities capabilities;
};

struct CodexThreadParams {
    std::string_view cwd;
    std::optional<std::string_view> threadId;
};

struct CodexTextInputItem {
    std::string_view type = "text";
    std::string_view text;
};

struct CodexTurnStartParams {
    std::string_view threadId;
    std::vector<CodexTextInputItem> input;
};

struct CodexTurnInterruptParams {
    std::string_view threadId;
    std::string_view turnId;
};

template <typename ParamsT>
struct CodexRequestEnvelope {
    int id = 0;
    std::string_view method;
    ParamsT params;
};

struct CodexNotificationEnvelope {
    std::string_view method;
};

struct CodexDeclineResult {
    std::string_view decision = "decline";
};

struct CodexDeclineEnvelope {
    glz::raw_json id;
    CodexDeclineResult result;
};

struct CodexErrorWire {
    std::optional<std::string> message;
    std::optional<std::string> additionalDetails;
};

struct CodexThreadRefWire {
    std::optional<std::string> id;
};

struct CodexTurnRefWire {
    std::optional<std::string> id;
    std::optional<std::string> status;
    std::optional<std::string> message;
    std::optional<std::string> additionalDetails;
    glz::raw_json error;
};

struct CodexContentPartWire {
    std::optional<std::string> text;
};

struct CodexItemWire {
    std::optional<std::string> type;
    std::optional<std::string> text;
    std::optional<std::string> command;
    std::optional<std::vector<CodexContentPartWire>> content;
};

struct CodexResultWire {
    std::optional<CodexThreadRefWire> thread;
    std::optional<std::string> threadId;
    std::optional<std::string> model;
    std::optional<CodexTurnRefWire> turn;
    std::optional<std::string> turnId;
    std::optional<std::string> id;
};

struct CodexParamsWire {
    std::optional<std::string> delta;
    std::optional<std::string> turnId;
    std::optional<std::string> id;
    std::optional<std::string> message;
    std::optional<std::string> additionalDetails;
    std::optional<bool> willRetry;
    std::optional<CodexTurnRefWire> turn;
    std::optional<CodexItemWire> item;
    glz::raw_json error;
};

struct CodexIncomingEnvelope {
    glz::raw_json id;
    std::optional<std::string> method;
    glz::raw_json result;
    glz::raw_json error;
    glz::raw_json params;
};

struct ClaudeDeltaWire {
    std::optional<std::string> type;
    std::optional<std::string> text;
    std::optional<std::string> partial_json;
};

struct ClaudeContentBlockWire {
    std::optional<std::string> type;
    std::optional<std::string> text;
    std::optional<std::string> id;
    std::optional<std::string> name;
    std::optional<glz::raw_json> input;
};

struct ClaudeMessageWire {
    std::optional<std::string> id;
    std::optional<std::string> model;
    std::optional<glz::raw_json> content;
};

struct ClaudeStreamEnvelope {
    std::optional<std::string> type;
    std::optional<std::string> subtype;
    std::optional<std::string> session_id;
    std::optional<std::string> model;
    std::optional<std::string> cwd;
    std::optional<int> index;
    std::optional<bool> is_error;
    std::optional<std::string> result;
    std::optional<std::int64_t> duration_ms;
    std::optional<int> num_turns;
    std::optional<double> total_cost_usd;
    std::optional<std::string> id;
    std::optional<std::string> name;
    std::optional<glz::raw_json> input;
    std::optional<ClaudeDeltaWire> delta;
    std::optional<ClaudeMessageWire> message;
};

template <typename T>
std::string writeJson(const T &obj)
{
    std::string out;
    if (glz::write<kCompactOpts>(obj, out)) {
        return {};
    }
    return out;
}

void parseErrorField(std::string_view rawErr, std::string &msgOut, std::string &detailOut)
{
    if (rawErr.empty() || rawErr == "null") {
        return;
    }
    if (rawErr.front() == '"') {
        std::string strErr;
        if (!glz::read<kReadOpts>(strErr, rawErr)) {
            if (msgOut.empty()) {
                msgOut = std::move(strErr);
            }
        }
        return;
    }
    if (rawErr.front() == '{') {
        CodexErrorWire errObj;
        if (!glz::read<kReadOpts>(errObj, rawErr)) {
            if (msgOut.empty() && errObj.message.has_value()) {
                msgOut = std::move(*errObj.message);
            }
            if (detailOut.empty() && errObj.additionalDetails.has_value()) {
                detailOut = std::move(*errObj.additionalDetails);
            }
        }
    }
}

std::string joinAgentText(const CodexItemWire &item)
{
    if (item.text.has_value() && !item.text->empty()) {
        return *item.text;
    }
    std::string combined;
    if (item.content.has_value()) {
        for (const auto &part : *item.content) {
            if (part.text.has_value() && !part.text->empty()) {
                combined.append(*part.text);
            }
        }
    }
    return combined;
}

std::string extractTurnIdFromParams(const CodexParamsWire &params, bool allowTopLevelId)
{
    if (params.turn.has_value() && params.turn->id.has_value() && !params.turn->id->empty()) {
        return *params.turn->id;
    }
    if (params.turnId.has_value() && !params.turnId->empty()) {
        return *params.turnId;
    }
    if (allowTopLevelId && params.id.has_value() && !params.id->empty()) {
        return *params.id;
    }
    return {};
}

int parseIntId(std::string_view rawId)
{
    int val = -1;
    if (rawId.empty() || rawId == "null") {
        return -1;
    }
    if (glz::read<kReadOpts>(val, rawId)) {
        return -1;
    }
    return val;
}

} // namespace detail

std::string encodeCodexInitializeRequest(int id,
                                         std::string_view clientName,
                                         std::string_view clientTitle,
                                         std::string_view clientVersion)
{
    detail::CodexRequestEnvelope<detail::CodexInitializeParams> env{
        id,
        "initialize",
        detail::CodexInitializeParams{
            detail::CodexClientInfo{clientName, clientTitle, clientVersion},
            detail::CodexCapabilities{},
        },
    };
    return detail::writeJson(env);
}

std::string encodeCodexInitializedNotification()
{
    detail::CodexNotificationEnvelope env{"initialized"};
    return detail::writeJson(env);
}

std::string encodeCodexThreadStartRequest(int id, std::string_view cwd)
{
    detail::CodexRequestEnvelope<detail::CodexThreadParams> env{
        id,
        "thread/start",
        detail::CodexThreadParams{cwd, std::nullopt},
    };
    return detail::writeJson(env);
}

std::string encodeCodexThreadResumeRequest(int id, std::string_view cwd, std::string_view threadId)
{
    detail::CodexRequestEnvelope<detail::CodexThreadParams> env{
        id,
        "thread/resume",
        detail::CodexThreadParams{cwd, threadId},
    };
    return detail::writeJson(env);
}

std::string encodeCodexTurnStartRequest(int id, std::string_view threadId, std::string_view text)
{
    detail::CodexRequestEnvelope<detail::CodexTurnStartParams> env{
        id,
        "turn/start",
        detail::CodexTurnStartParams{
            threadId,
            {detail::CodexTextInputItem{"text", text}},
        },
    };
    return detail::writeJson(env);
}

std::string encodeCodexTurnInterruptRequest(int id, std::string_view threadId, std::string_view turnId)
{
    detail::CodexRequestEnvelope<detail::CodexTurnInterruptParams> env{
        id,
        "turn/interrupt",
        detail::CodexTurnInterruptParams{threadId, turnId},
    };
    return detail::writeJson(env);
}

std::string encodeCodexDeclineResponse(std::string_view rawIdJson)
{
    detail::CodexDeclineEnvelope env;
    env.id.str = rawIdJson.empty() ? "null" : std::string(rawIdJson);
    return detail::writeJson(env);
}

JsonDecodeResult decodeCodexIncomingLine(std::string_view line, CodexIncomingFrame &out)
{
    JsonDecodeResult res;
    out = CodexIncomingFrame{};

    detail::CodexIncomingEnvelope env;
    const glz::error_ctx ec = glz::read<detail::kReadOpts>(env, line);
    if (ec) {
        res.ok = false;
        res.error = glz::format_error(ec, line);
        return res;
    }

    const bool hasMethod = env.method.has_value() && !env.method->empty();
    const bool hasId = !env.id.str.empty();
    if (hasId) {
        out.rawIdJson = env.id.str;
        out.id = detail::parseIntId(env.id.str);
    }

    if (!hasMethod && hasId) {
        out.kind = CodexFrameKind::Response;
        out.rawResultJson = env.result.str;
        if (!env.error.str.empty() && env.error.str != "null") {
            out.hasError = true;
            detail::parseErrorField(env.error.str, out.errorMessage, out.errorAdditionalDetails);
        }
        if (!env.result.str.empty() && env.result.str.front() == '{') {
            detail::CodexResultWire resultWire;
            if (!glz::read<detail::kReadOpts>(resultWire, env.result.str)) {
                if (resultWire.thread.has_value() && resultWire.thread->id.has_value()) {
                    out.threadId = *resultWire.thread->id;
                } else if (resultWire.threadId.has_value()) {
                    out.threadId = *resultWire.threadId;
                }
                if (resultWire.model.has_value()) {
                    out.model = *resultWire.model;
                }
                if (resultWire.turn.has_value() && resultWire.turn->id.has_value()) {
                    out.turnId = *resultWire.turn->id;
                } else if (resultWire.turnId.has_value()) {
                    out.turnId = *resultWire.turnId;
                } else if (resultWire.id.has_value()) {
                    out.turnId = *resultWire.id;
                }
            }
        }
        res.ok = true;
        return res;
    }

    if (hasMethod && hasId) {
        out.kind = CodexFrameKind::ReverseRequest;
        out.method = std::move(*env.method);
        res.ok = true;
        return res;
    }

    if (!hasMethod) {
        res.ok = true;
        return res;
    }

    out.method = std::move(*env.method);
    detail::CodexParamsWire params;
    if (!env.params.str.empty() && env.params.str.front() == '{') {
        const auto paramsErr = glz::read<detail::kReadOpts>(params, env.params.str);
        (void)paramsErr;
    }

    if (out.method == "item/agentMessage/delta") {
        out.kind = CodexFrameKind::AgentMessageDelta;
        out.turnId = detail::extractTurnIdFromParams(params, false);
        if (params.delta.has_value()) {
            out.delta = std::move(*params.delta);
        }
    } else if (out.method == "turn/started") {
        out.kind = CodexFrameKind::TurnStarted;
        out.turnId = detail::extractTurnIdFromParams(params, true);
    } else if (out.method == "item/started" || out.method == "item/completed") {
        out.kind = (out.method == "item/started") ? CodexFrameKind::ItemStarted : CodexFrameKind::ItemCompleted;
        out.turnId = detail::extractTurnIdFromParams(params, false);
        if (params.item.has_value()) {
            if (params.item->type.has_value()) {
                out.itemType = *params.item->type;
            }
            if (params.item->command.has_value()) {
                out.commandSummary = *params.item->command;
            }
            if (out.kind == CodexFrameKind::ItemCompleted && out.itemType == "agentMessage") {
                out.agentText = detail::joinAgentText(*params.item);
            }
        }
    } else if (out.method == "turn/completed") {
        out.kind = CodexFrameKind::TurnCompleted;
        out.turnId = detail::extractTurnIdFromParams(params, true);
        out.status = (params.turn.has_value() && params.turn->status.has_value())
            ? *params.turn->status
            : "completed";
        if (params.turn.has_value()) {
            detail::parseErrorField(params.turn->error.str, out.errorMessage, out.errorAdditionalDetails);
            if (out.errorMessage.empty() && params.turn->message.has_value()) {
                out.errorMessage = *params.turn->message;
            }
            if (out.errorAdditionalDetails.empty() && params.turn->additionalDetails.has_value()) {
                out.errorAdditionalDetails = *params.turn->additionalDetails;
            }
        }
        detail::parseErrorField(params.error.str, out.errorMessage, out.errorAdditionalDetails);
        if (out.errorMessage.empty() && params.message.has_value()) {
            out.errorMessage = *params.message;
        }
    } else if (out.method == "error") {
        out.kind = CodexFrameKind::Error;
        out.turnId = detail::extractTurnIdFromParams(params, false);
        out.willRetry = params.willRetry.value_or(false);
        detail::parseErrorField(params.error.str, out.errorMessage, out.errorAdditionalDetails);
        if (out.errorMessage.empty() && params.message.has_value()) {
            out.errorMessage = *params.message;
        }
        if (out.errorAdditionalDetails.empty() && params.additionalDetails.has_value()) {
            out.errorAdditionalDetails = *params.additionalDetails;
        }
    }

    res.ok = true;
    return res;
}

JsonDecodeResult decodeClaudeStreamLine(std::string_view line, ClaudeStreamFrame &out)
{
    JsonDecodeResult res;
    out = ClaudeStreamFrame{};

    detail::ClaudeStreamEnvelope env;
    const glz::error_ctx ec = glz::read<detail::kReadOpts>(env, line);
    if (ec) {
        res.ok = false;
        res.error = glz::format_error(ec, line);
        return res;
    }

    out.type = env.type.value_or("");
    out.subtype = env.subtype.value_or("");
    out.sessionId = env.session_id.value_or("");
    out.model = env.model.value_or("");
    out.cwd = env.cwd.value_or("");
    out.blockIndex = env.index.value_or(-1);
    out.isError = env.is_error.value_or(false);
    out.resultText = env.result.value_or("");
    out.durationMs = env.duration_ms.value_or(0);
    out.numTurns = env.num_turns.value_or(0);
    out.totalCostUsd = env.total_cost_usd.value_or(0.0);

    if (out.type == "system") {
        out.kind = ClaudeFrameKind::System;
    } else if (out.type == "assistant") {
        out.kind = ClaudeFrameKind::Assistant;
        if (env.message.has_value()) {
            out.messageId = env.message->id.value_or("");
            if (env.message->model.has_value()) {
                out.model = *env.message->model;
            }
            if (env.message->content.has_value() && !env.message->content->str.empty()
                && env.message->content->str.front() == '[') {
                std::vector<glz::raw_json> rawBlocks;
                if (!glz::read<detail::kReadOpts>(rawBlocks, env.message->content->str)) {
                    for (const auto &rb : rawBlocks) {
                        detail::ClaudeContentBlockWire block;
                        if (glz::read<detail::kReadOpts>(block, rb.str)) {
                            continue;
                        }
                        const std::string btype = block.type.value_or("");
                        if (btype == "text" && block.text.has_value()) {
                            out.text.append(*block.text);
                        } else if (btype == "tool_use") {
                            out.toolUseId = block.id.value_or("");
                            out.toolName = block.name.value_or("");
                            if (block.input.has_value()) {
                                out.toolInputRaw = block.input->str;
                            }
                        }
                    }
                }
            }
        }
    } else if (out.type == "content_block_delta") {
        out.kind = ClaudeFrameKind::ContentBlockDelta;
        if (env.delta.has_value()) {
            out.deltaType = env.delta->type.value_or("");
            out.text = env.delta->text.value_or("");
            out.partialJson = env.delta->partial_json.value_or("");
        }
    } else if (out.type == "tool_use") {
        out.kind = ClaudeFrameKind::ToolUse;
        out.toolUseId = env.id.value_or("");
        out.toolName = env.name.value_or("");
        if (env.input.has_value()) {
            out.toolInputRaw = env.input->str;
        }
    } else if (out.type == "result") {
        out.kind = ClaudeFrameKind::Result;
    }

    res.ok = true;
    return res;
}

} // namespace castor::json
