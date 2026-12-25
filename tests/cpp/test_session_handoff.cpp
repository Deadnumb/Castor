#include "core/json/json_value.h"
#include "core/protocol/protocol_v2.h"
#include "platform/ipc/win_pipe_client.h"
#include "runtime/orchestration/session_handoff.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// Contract tests of the cross-agent session handoff engine (src/runtime/orchestration/) and of
// the RPC reply path of the pipe client, whose clean results the engine hands over. The ledgers
// mirror what the drivers write: registry envelopes follow AgentSessionPool, the newline-delimited
// fixtures follow the session log schema, and the tool records carry the titles and details that
// Codex, Claude Code, and ACP agents produce.

#define HANDOFF_CHECK(cond)                                                    \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);\
            return 1;                                                          \
        }                                                                      \
    } while (0)

namespace {

using namespace castor::handoff;
using castor::json::JsonValue;
using OptInt = std::optional<int>;

constexpr HandoffTargetAgent kCodex = HandoffTargetAgent::Codex;
constexpr HandoffTargetAgent kClaude = HandoffTargetAgent::Claude;
constexpr HandoffTargetAgent kAcp = HandoffTargetAgent::Acp;
constexpr HandoffTargetAgent kGeneric = HandoffTargetAgent::Generic;

bool has(std::string_view text, std::string_view needle)
{
    return text.find(needle) != std::string_view::npos;
}

std::string repeated(std::string_view piece, int times)
{
    std::string out;
    for (int i = 0; i < times; ++i) out += piece;
    return out;
}

// A 100 KB build log whose first and last lines name themselves.
std::string bigLog()
{
    std::string log = "[  1%]: scanning project ...\n";
    for (int line = 0; log.size() < 100u * 1024u; ++line) {
        log += "[ 50%]: compiling object " + std::to_string(line) + "\n";
    }
    return log + "build ok, 100 KB of output\n";
}

// Strict UTF-8 validation, so a budget cut that split a character cannot go unnoticed.
bool validUtf8(std::string_view text)
{
    int rest = 0;  // continuation bytes still expected
    for (const char ch : text) {
        const auto byte = static_cast<unsigned char>(ch);
        if (rest > 0 && (byte & 0xC0) == 0x80) {
            --rest;
        } else if (rest > 0 || byte >= 0xF8 || (byte >= 0x80 && byte < 0xC0)) {
            return false;
        } else {
            rest = byte >= 0xF0 ? 3 : byte >= 0xE0 ? 2 : byte >= 0xC0 ? 1 : 0;
        }
    }
    return rest == 0;
}

// Runtime registry envelope, the shape AgentSessionPool and the orchestrator append.
void appendEvent(JsonValue &events, std::int64_t seq, std::string_view type, JsonValue payload)
{
    events.append(JsonValue::object(
        {{"sessionId", "sess-1"}, {"seq", seq}, {"type", type}, {"payload", std::move(payload)}, {"timestampMs", 0}}));
}

// One agent.tool event. Empty optional fields are left out, as the drivers leave them out.
void appendTool(JsonValue &events, std::int64_t seq, std::string_view id, std::string_view kind, std::string_view title,
                std::string_view status, std::string_view detail = {}, std::string_view output = {},
                std::optional<int> exit = std::nullopt)
{
    JsonValue payload = JsonValue::object({{"id", id}, {"kind", kind}, {"title", title}, {"detail", detail}});
    payload["status"] = std::string(status);
    if (!output.empty()) payload["output"] = std::string(output);
    if (exit) payload["exitCode"] = *exit;
    appendEvent(events, seq, "agent.tool", std::move(payload));
}

// A user prompt as AgentSessionPool logs it.
JsonValue prompt(std::string_view text, std::string_view provider, std::string_view model = {})
{
    return JsonValue::object({{"text", text}, {"provider", provider}, {"cwd", "D:/repo"}, {"model", model}});
}

const char *kPipeClient = "src/platform/ipc/win_pipe_client.cpp";
const char *kGoal = "Fix the RPC reply path so that clean results reach callers untouched, then add a regression test.";
const char *kRateLimit = "stream disconnected before completion: 429 rate limited";
const char *kUnitTest = "python -m unittest discover -s tests -p test_cli_skill.py";
const char *kBuild = "xmake build castor-cli";
const char *kModel = "gpt-5.1-codex";
const char *kOpus = "opus-4-6";
const char *kPatchCommand = "{\"command\":\"xmake lint\"}";
const char *kFailure = "FAILED (failures=1)\nAssertionError";

// A Codex session as the runtime registry records it: streamed fragments, tool upserts keyed by
// id, reasoning, an error notice, and completion records. The build command returns a 100 KB log.
JsonValue codexLedger(const std::string &log)
{
    JsonValue events = JsonValue::array();
    appendEvent(events, 1, "agent.prompt", prompt(kGoal, "codex", kModel));
    appendEvent(events, 2, "agent.thread_ready", JsonValue::object({{"threadId", "thr-codex-1"}, {"model", kModel}}));
    appendEvent(events, 3, "agent.reasoning", JsonValue::object({{"text", "REASONING-MARKER: read the client."}}));
    appendTool(events, 4, "item-1", "file", kPipeClient, "running");
    appendTool(events, 5, "item-1", "file", kPipeClient, "completed");
    appendTool(events, 6, "item-2", "command", kBuild, "running", kBuild);
    appendTool(events, 7, "item-2", "command", kBuild, "running", kBuild, log.substr(0, 4096));
    appendTool(events, 8, "item-2", "command", kBuild, "completed", kBuild, log, 0);
    appendEvent(events, 9, "agent.delta", JsonValue::object({{"text", "The reply path now leaves "}}));
    appendEvent(events, 10, "agent.delta", JsonValue::object({{"text", "the result untouched."}}));
    appendEvent(events, 11, "agent.turn_completed", JsonValue::object({{"status", "completed"}, {"error", ""}}));
    appendEvent(events, 12, "agent.prompt", prompt("Also cover array results.", "codex", kModel));
    appendTool(events, 13, "item-3", "command", kUnitTest, "running", kUnitTest);
    appendTool(events, 14, "item-3", "command", kUnitTest, "failed", kUnitTest, kFailure, 1);
    appendEvent(events, 15, "agent.notice",
        JsonValue::object({{"severity", "error"}, {"text", kRateLimit}, {"willRetry", false}}));
    appendEvent(events, 16, "agent.turn_completed", JsonValue::object({{"status", "failed"}, {"error", kRateLimit}}));
    return events;
}

// A Claude Code session: the tool name leads the title, a failed command does not fail the turn,
// and the ledger ends while a permission prompt is open.
JsonValue claudeLedger()
{
    const std::string doc = "D:/repo/docs/handoff.md";
    const std::string read = "Read · " + doc;
    const std::string edit = "Edit · " + doc;
    JsonValue events = JsonValue::array();
    appendEvent(events, 1, "agent.prompt", prompt("整理会话交接的文档", "claude", kOpus));
    appendEvent(events, 2, "agent.thread_ready", JsonValue::object({{"threadId", "sess-claude-1"}, {"model", kOpus}}));
    appendTool(events, 3, "toolu_1", "file", read, "running", doc);
    appendTool(events, 4, "toolu_1", "file", read, "completed", doc, "# Handoff\n");
    appendTool(events, 5, "toolu_2", "file", edit, "running", doc);
    appendTool(events, 6, "toolu_2", "file", edit, "completed", doc, "Replaced 12 lines.");
    appendTool(events, 7, "toolu_3", "command", "python tests/lint_repo.py", "running", "python tests/lint_repo.py");
    appendTool(events, 8, "toolu_3", "command", "python tests/lint_repo.py", "failed", "python tests/lint_repo.py",
               "FAIL src/x.md:12 [no-tombstones]", 1);
    appendEvent(events, 9, "agent.reasoning", JsonValue::object({{"text", "REASONING-MARKER: check lint next."}}));
    appendEvent(events, 10, "agent.delta", JsonValue::object({{"text", "文档已整理，"}}));
    appendEvent(events, 11, "agent.delta", JsonValue::object({{"text", "还剩 lint 未过。"}}));
    appendEvent(events, 12, "agent.turn_completed", JsonValue::object({{"status", "completed"}, {"error", ""}}));
    appendEvent(events, 13, "agent.prompt", prompt("修掉 lint 问题", "claude", "sonnet-4-5"));
    appendEvent(events, 14, "agent.approval_requested",
        JsonValue::object({{"id", "perm-1"}, {"title", "Bash(xmake lint)"}, {"detail", kPatchCommand}}));
    appendEvent(events, 15, "agent.approval_requested",
        JsonValue::object({{"id", "perm-2"}, {"title", "Write(src/y.md)"}}));
    appendEvent(events, 16, "agent.approval_resolved", JsonValue::object({{"id", "perm-2"}}));
    return events;
}

// ---- engine tests ----

// 0 when `text` is valid UTF-8 inside the budget of `packet`, holds every `present` part, and
// none of the `absent` ones.
int checkText(const std::string &text, const HandoffPacket &packet, const std::vector<std::string> &present,
              const std::vector<std::string> &absent = {})
{
    if (!validUtf8(text)) return std::fprintf(stderr, "text is not valid UTF-8\n"), 1;
    if (packet.options.maxPromptChars != 0 && countChars(text) > packet.options.maxPromptChars) {
        return std::fprintf(stderr, "%zu chars exceed the budget\n", countChars(text)), 1;
    }
    for (const std::string &part : present) {
        if (!has(text, part)) return std::fprintf(stderr, "missing: %s\n", part.c_str()), 1;
    }
    for (const std::string &part : absent) {
        if (has(text, part)) return std::fprintf(stderr, "unexpected: %s\n", part.c_str()), 1;
    }
    return 0;
}

int testTextMeasures()
{
    // excerpt() keeps the head and the tail, never splits a character, and stays within its cap.
    HANDOFF_CHECK(excerpt("abcdef", 6) == "abcdef" && excerpt("abcdefgh", 6) == "abc...");
    HANDOFF_CHECK(excerpt("abcdef", 3) == "..." && excerpt("abcdef", 0).empty());
    const std::string cut = excerpt(repeated("0123456789", 50), 100);
    HANDOFF_CHECK(countChars(cut) <= 100 && cut.starts_with("0123456789") && cut.ends_with("0123456789"));
    const std::string cjkCut = excerpt(repeated("中文", 200), 61);
    HANDOFF_CHECK(countChars(cjkCut) <= 61 && cjkCut.ends_with("中文"));
    // oneLine() stays inside its cap, ellipsis included
    HANDOFF_CHECK(oneLine(" a  b\n c ", 100) == "a b c" && oneLine("a b c d", 5) == "a ..." && oneLine("x", 0).empty());
    HANDOFF_CHECK(parseHandoffAgent("Claude") == kGeneric && describeSource(HandoffSource{}) == "agent");
    HANDOFF_CHECK(agentForProvider("terminal") == kGeneric);
    return 0;
}

int testCodexToClaudeHandoff()
{
    const std::string log = bigLog();
    const HandoffPacket packet = buildHandoffPacket(codexLedger(log));

    // Ingestion: goal, binding, turns, merged actions, files, and the open error.
    HANDOFF_CHECK(packet.goal == kGoal && packet.sessionId == "sess-1" && packet.cwd == "D:/repo");
    HANDOFF_CHECK(packet.sources.size() == 1 && packet.source().agent == kCodex);
    HANDOFF_CHECK(packet.sources[0].threadId == "thr-codex-1" && packet.sources[0].model == "gpt-5.1-codex");
    HANDOFF_CHECK(packet.stats.eventsSeen == 16 && packet.stats.eventsSkipped == 0 && packet.diagnostics.empty());
    HANDOFF_CHECK(packet.stats.turnsTotal == 2 && packet.turns.size() == 2);
    // streamed fragments join into one paragraph; the request keeps its ledger ordinal
    HANDOFF_CHECK(packet.turns[0].user.text == kGoal && packet.turns[0].user.seq == 1);
    HANDOFF_CHECK(packet.turns[0].assistant.size() == 1);
    HANDOFF_CHECK(packet.turns[0].assistant[0].text == "The reply path now leaves the result untouched.");
    HANDOFF_CHECK(!packet.turns[0].summarized && !packet.turns[0].unfinished && packet.turns[0].error.empty());
    HANDOFF_CHECK(packet.turns[1].error == kRateLimit && packet.turns[1].provider == "codex");
    // reasoning is carried for receipts only
    HANDOFF_CHECK(has(packet.turns[0].reasoning, "REASONING-MARKER"));

    // every record of one tool id merges into a single action
    HANDOFF_CHECK(packet.stats.actionsTotal == 3 && packet.actions.size() == 3);
    HANDOFF_CHECK(packet.actions[0].kind == "file" && packet.actions[0].status == "completed");
    const auto &build = packet.actions[1];
    HANDOFF_CHECK(build.kind == "command" && build.title == kBuild && build.status == "completed");
    HANDOFF_CHECK(build.exitCode == OptInt(0) && !packet.actions[0].exitCode);
    // the 100 KB output is cut to its budget and keeps its end
    HANDOFF_CHECK(build.outputTruncated && countChars(build.output) <= packet.options.maxToolOutputChars);
    HANDOFF_CHECK(build.output.ends_with("build ok, 100 KB of output\n") && !has(build.output, "scanning project"));
    HANDOFF_CHECK(packet.actions[2].status == "failed" && packet.actions[2].exitCode == OptInt(1));
    HANDOFF_CHECK(packet.modifiedFiles == std::vector<std::string>{kPipeClient} && packet.inspectedFiles.empty());
    HANDOFF_CHECK(packet.openErrors == std::vector<std::string>{std::string("turn 2: ") + kRateLimit});

    // Rendering for Claude Code.
    const std::string files = "- Modified files: " + std::string(kPipeClient);
    HANDOFF_CHECK(checkText(renderHandoffPrompt(packet, kClaude), packet,
        {"another coding agent (Codex, model gpt-5.1-codex) did in this workspace", kGoal, files,
         "`" + std::string(kBuild) + "` -> exit 0",
         "`" + std::string(kUnitTest) + "` -> FAILED (exit 1): FAILED (failures=1) AssertionError",
         "- Unresolved error (turn 2: " + std::string(kRateLimit) + ")", "### Turn 2\nUser:\nAlso cover array results.",
         "### Turn 1\nUser:\n(the original goal stated above)", "The reply path now leaves the result untouched.",
         "with the Bash tool and Read", "Continue with the first open item."},
        {"REASONING-MARKER", "## Earlier turns"}) == 0);
    // one ledger, one prompt
    const HandoffPacket again = buildHandoffPacket(codexLedger(log));
    HANDOFF_CHECK(packet.toJson() == again.toJson());
    HANDOFF_CHECK(renderHandoffPrompt(packet, kClaude) == renderHandoffPrompt(again, kClaude));
    return 0;
}

int testClaudeToCodexHandoff()
{
    const HandoffPacket packet = buildHandoffPacket(claudeLedger());
    HANDOFF_CHECK(packet.source().agent == kClaude && packet.sources.size() == 1);
    HANDOFF_CHECK(packet.sources[0].threadId == "sess-claude-1" && packet.sources[0].model == "sonnet-4-5");
    HANDOFF_CHECK(packet.goal == "整理会话交接的文档");
    // UTF-8 fragments join byte for byte
    HANDOFF_CHECK(packet.turns[0].assistant.size() == 1);
    HANDOFF_CHECK(packet.turns[0].assistant[0].text == "文档已整理，还剩 lint 未过。");
    // a read and an edit of one file list it once, as modified
    HANDOFF_CHECK(packet.modifiedFiles == std::vector<std::string>{"docs/handoff.md"} && packet.inspectedFiles.empty());
    // a failed command alone is not an open error
    HANDOFF_CHECK(packet.openErrors.empty() && packet.turns[0].error.empty() && packet.actions[2].status == "failed");
    // the ledger ends mid-turn: the second prompt has no completion record
    HANDOFF_CHECK(packet.turns.size() == 2 && packet.turns[1].unfinished && !packet.turns[0].unfinished);
    // the resolved prompt leaves; the open one stays
    HANDOFF_CHECK(packet.pendingApprovals.size() == 1 && packet.pendingApprovals[0].title == "Bash(xmake lint)");
    for (const HandoffTargetAgent target : {kCodex, kAcp, kGeneric}) {
        HANDOFF_CHECK(checkText(renderHandoffPrompt(packet, target), packet,
            {"(Claude Code, model sonnet-4-5)", "整理会话交接的文档", "- Modified files: docs/handoff.md",
             "`python tests/lint_repo.py` -> FAILED (exit 1): FAIL src/x.md:12 [no-tombstones]",
             "Waiting for approval: Bash(xmake lint)", "Turn 2 ended before the agent finished.",
             "### Turn 2\nUser:\n修掉 lint 问题", "文档已整理，还剩 lint 未过。",
             "check the working tree (`git status`, `git diff`)"},
            {"Bash and Read", "REASONING-MARKER"}) == 0);
    }
    return 0;
}

int testCanonicalLogAndAcpLedgers()
{
    // The session log of the desktop, one record per line.
    const std::string logText =
        R"({"seq":1,"kind":"session.created","projectPath":"D:/repo","provider":"opencode","threadId":"acp-1"})" "\n"
        R"({"sessionId":"L","seq":2,"kind":"turn.user","role":"user","text":"帮我重构 storage 层"})" "\n"
        R"({"sessionId":"L","seq":3,"kind":"turn.assistant.delta","role":"assistant","text":"好的，我先读"})" "\n"
        R"({"sessionId":"L","seq":4,"kind":"turn.assistant.completed","role":"assistant","text":"完成重构"})" "\n"
        R"({"sessionId":"L","seq":5,"kind":"tool.started","toolName":"shell","codeTitle":"Run xmake"})" "\n"
        R"({"seq":6,"kind":"tool.completed","toolName":"shell","codeTitle":"Run xmake","codeBody":"ok"})" "\n"
        R"({"sessionId":"L","seq":7,"kind":"turn.error","role":"system","text":"driver crashed"})" "\n";
    const HandoffPacket log = buildHandoffPacketFromNdjson(logText);
    HANDOFF_CHECK(log.sessionId == "L" && log.cwd == "D:/repo" && log.goal == "帮我重构 storage 层");
    HANDOFF_CHECK(log.source().agent == kAcp && log.source().provider == "opencode");
    HANDOFF_CHECK(log.source().threadId == "acp-1" && log.stats.eventsSeen == 7 && log.stats.eventsSkipped == 0);
    HANDOFF_CHECK(log.turns.size() == 1 && log.turns[0].user.seq == 2 && log.turns[0].assistant.size() == 2);
    // a whole message that is not the prefix of the streamed draft is its own paragraph
    HANDOFF_CHECK(log.turns[0].assistant[0].text == "好的，我先读" && log.turns[0].assistant[1].text == "完成重构");
    // a canonical log carries no completion record, so nothing is marked unfinished
    HANDOFF_CHECK(!log.turns[0].unfinished);
    // the start and the completion of one canonical tool record pair up
    const auto &run = log.actions[0];
    HANDOFF_CHECK(log.stats.actionsTotal == 1 && run.kind == "command" && run.toolName == "shell");
    HANDOFF_CHECK(run.status == "completed" && run.title == "Run xmake" && run.output == "ok");
    HANDOFF_CHECK(run.exitCode == std::nullopt);
    HANDOFF_CHECK(log.openErrors == std::vector<std::string>{"turn 1: driver crashed"});
    HANDOFF_CHECK(checkText(renderHandoffPrompt(log, kCodex), log,
        {"ACP agent (opencode)", "`Run xmake` -> completed", "Unresolved error (turn 1: driver crashed)"}) == 0);

    // Journal items carry whole messages together with their tool calls and notices.
    const std::string journal =
        R"({"kind":"turn.user","role":"user","text":"Journal request","provider":"claude"})" "\n"
        R"({"kind":"turn.assistant","role":"assistant","provider":"claude","model":"opus","text":"Journal answer",)"
        R"("reasoning":"REASONING-MARKER: plan","toolCalls":[)"
        R"({"id":"j1","kind":"file","title":"Edit · a.cpp","detail":"src/a.cpp","status":"completed"},)"
        R"({"id":"j2","kind":"command","title":"cmake --version","output":"3.29","status":"failed","exitCode":127}],)"
        R"("notices":[{"severity":"info","text":"notice"},{"severity":"error","text":"lint failed"}]})" "\n";
    const HandoffPacket item = buildHandoffPacketFromNdjson(journal);
    HANDOFF_CHECK(item.turns.size() == 1 && item.turns[0].assistant[0].text == "Journal answer");
    HANDOFF_CHECK(item.turns[0].reasoning == "REASONING-MARKER: plan" && item.turns[0].model == "opus");
    HANDOFF_CHECK(item.stats.actionsTotal == 2 && item.actions[1].exitCode == OptInt(127));
    HANDOFF_CHECK(item.actions[1].status == "failed" && item.modifiedFiles == std::vector<std::string>{"src/a.cpp"});
    HANDOFF_CHECK(item.openErrors == std::vector<std::string>{"turn 1: lint failed"});

    // An ACP agent reports its raw input as JSON and names no tool: the title decides.
    JsonValue acp = JsonValue::array();
    appendEvent(acp, 1, "agent.prompt", prompt("Wire the ACP agent", "acp"));
    appendTool(acp, 2, "t1", "file", "Edit file", "running", "{\"path\":\"src/a.cpp\"}");
    appendTool(acp, 3, "t1", "file", "Edit file", "completed", "{\"path\":\"src/a.cpp\"}", "applied");
    appendTool(acp, 4, "t2", "file", "Read config", "completed", "{\"path\":\"src/config.toml\"}", "port = 8080");
    appendTool(acp, 5, "t3", "file", "List src", "completed", "{\"paths\":[\"src/b.cpp\",\"src/c.cpp\"]}");
    appendEvent(acp, 6, "agent.delta", JsonValue::object({{"text", "ACP answer"}}));
    const HandoffPacket agent = buildHandoffPacket(acp);
    HANDOFF_CHECK(agent.sources[0].provider == "acp" && agent.modifiedFiles == std::vector<std::string>{"src/a.cpp"});
    const std::vector<std::string> seen{"src/config.toml", "src/b.cpp", "src/c.cpp"};
    HANDOFF_CHECK(agent.inspectedFiles == seen);

    // A Codex change names several files in one comma-joined detail, with a count for the rest.
    JsonValue changes = JsonValue::array();
    appendEvent(changes, 1, "agent.prompt", prompt("Patch", "codex"));
    appendTool(changes, 2, "p1", "file", "D:/repo/src/a.cpp, src/b.h, src/c.md, src/d.py (+2)", "completed");
    appendTool(changes, 3, "p2", "file", "fileChange", "completed");
    appendTool(changes, 4, "p3", "file", "src/a.cpp", "completed");
    const std::vector<std::string> patched{"src/a.cpp", "src/b.h", "src/c.md", "src/d.py"};
    HANDOFF_CHECK(buildHandoffPacket(changes).modifiedFiles == patched);
    return 0;
}

int testVendorSwitchLineage()
{
    // One timeline that Codex started and Claude Code continued.
    JsonValue events = JsonValue::array();
    appendEvent(events, 1, "agent.prompt", prompt("Start with Codex", "openai"));
    appendEvent(events, 2, "agent.thread_ready", JsonValue::object({{"threadId", "thr-codex"}, {"model", "gpt-5.1"}}));
    appendEvent(events, 3, "agent.delta", JsonValue::object({{"text", "Codex answer"}}));
    appendEvent(events, 4, "agent.turn_completed", JsonValue::object({{"status", "completed"}}));
    appendEvent(events, 5, "agent.prompt", prompt("Continue with Claude", "anthropic", "opus-4-6"));
    appendEvent(events, 6, "agent.thread_ready", JsonValue::object({{"threadId", "sess-claude"}}));
    appendEvent(events, 7, "agent.delta", JsonValue::object({{"text", "Claude answer"}}));
    appendEvent(events, 8, "agent.turn_completed", JsonValue::object({{"status", "completed"}}));
    const HandoffPacket packet = buildHandoffPacket(events);
    // both native handles survive, the most recently active binding last
    HANDOFF_CHECK(packet.sources.size() == 2 && packet.sources[0].agent == kCodex);
    HANDOFF_CHECK(packet.sources[1].agent == kClaude && packet.turns[1].provider == "anthropic");
    HANDOFF_CHECK(packet.sources[0].threadId == "thr-codex" && packet.sources[1].threadId == "sess-claude");
    HANDOFF_CHECK(packet.sources[0].provider == "openai" && packet.sources[1].model == "opus-4-6");
    HANDOFF_CHECK(checkText(renderHandoffPrompt(packet, kAcp), packet, {"Claude Code (anthropic), model opus-4-6"},
                            {"Codex, model"}) == 0);

    // Prompts that arrive before any answer to the open turn belong to that turn, and a ledger
    // that ends before the completion record leaves that turn unfinished.
    appendEvent(events, 9, "agent.prompt", prompt("And once more", "anthropic"));
    appendEvent(events, 10, "agent.prompt", prompt("Plus this", "anthropic"));
    appendEvent(events, 11, "agent.delta", JsonValue::object({{"text", "Third answer"}}));
    const HandoffPacket again = buildHandoffPacket(events);
    HANDOFF_CHECK(again.turns.size() == 3 && again.turns[2].user.text == "And once more\n\nPlus this");
    HANDOFF_CHECK(again.turns[2].assistant[0].text == "Third answer" && again.turns[2].unfinished);
    return 0;
}

// ---- budget, resilience, and codec tests ----

// 0 when every prompt of `packet` and its summary are valid UTF-8 inside the packet budget.
int checkBudget(const HandoffPacket &packet)
{
    const std::string texts[] = {renderHandoffPrompt(packet, kCodex), renderHandoffPrompt(packet, kClaude),
                                 renderHandoffPrompt(packet, kAcp), renderHandoffPrompt(packet, kGeneric),
                                 buildCompactedSummary(packet)};
    for (const std::string &text : texts) {
        if (checkText(text, packet, {}) != 0) return 1;
    }
    return 0;
}

// Ten turns: a goal, eight short turns that become digests, and a last turn with a 100 KB tool
// output and a long answer. `goal` and `answer` set how much competes with the fixed sections.
JsonValue budgetLedger(const std::string &goal, const std::string &answer)
{
    JsonValue events = JsonValue::array();
    std::int64_t seq = 0;
    appendEvent(events, ++seq, "agent.prompt", prompt(goal, "codex"));
    appendEvent(events, ++seq, "agent.delta", JsonValue::object({{"text", "First turn done."}}));
    appendEvent(events, ++seq, "agent.turn_completed", JsonValue::object({{"status", "completed"}}));
    for (int turn = 2; turn <= 9; ++turn) {
        const std::string n = std::to_string(turn);
        appendEvent(events, ++seq, "agent.prompt", prompt("Filler request " + n, "codex"));
        appendEvent(events, ++seq, "agent.delta", JsonValue::object({{"text", "Filler answer " + n}}));
        appendEvent(events, ++seq, "agent.turn_completed", JsonValue::object({{"status", "completed"}}));
    }
    appendEvent(events, ++seq, "agent.prompt", prompt("Now finish the last item.", "codex"));
    appendTool(events, ++seq, "cmd-1", "command", kBuild, "completed", kBuild, bigLog(), 0);
    appendTool(events, ++seq, "patch-1", "file", kPipeClient, "completed");
    appendEvent(events, ++seq, "agent.delta", JsonValue::object({{"text", answer}}));
    appendEvent(events, ++seq, "agent.turn_completed", JsonValue::object({{"status", "completed"}}));
    return events;
}

int testBudgetEnforcement()
{
    const std::string goal = "GOAL-MARKER Make the RPC reply path leave results untouched.";
    const std::string answer = repeated("The fix is in place and covered. ", 80) + " END-OF-ANSWER";
    const JsonValue events = budgetLedger(goal, answer);
    const std::string modified = "- Modified files: " + std::string(kPipeClient);
    const std::string command = "`" + std::string(kBuild) + "` -> exit 0";

    // A roomy budget keeps everything: all six digests, the whole final answer, and the state.
    HandoffOptions roomy;
    const HandoffPacket whole = buildHandoffPacket(events, roomy);
    std::size_t digests = 0;
    for (const auto &turn : whole.turns) digests += turn.summarized;
    HANDOFF_CHECK(whole.turns.size() == 10 && digests == 6 && whole.stats.turnsTotal == 10);
    HANDOFF_CHECK(whole.goal == goal && whole.turns.back().assistant[0].text == answer);
    HANDOFF_CHECK(checkBudget(whole) == 0 && checkText(renderHandoffPrompt(whole, kClaude), whole,
        {goal, answer, "Filler request 2 -> Filler answer 2", modified, command}) == 0);

    // Under pressure the digests go first and the longest turn yields an excerpt; the rest stays.
    const HandoffOptions tight{.maxPromptChars = 3500};
    const HandoffPacket squeezed = buildHandoffPacket(events, tight);
    for (const std::string &text : {renderHandoffPrompt(squeezed, kClaude), buildCompactedSummary(squeezed)}) {
        HANDOFF_CHECK(checkText(text, squeezed,
            {goal, "END-OF-ANSWER", modified, command, "earlier turns not shown", "chars elided"}) == 0);
    }
    // An unbudgeted render is the same text as a budget nothing reaches.
    const HandoffOptions uncapped{.maxPromptChars = 0};
    const std::string full = renderHandoffPrompt(whole, kClaude);
    HANDOFF_CHECK(renderHandoffPrompt(buildHandoffPacket(events, uncapped), kClaude) == full);

    // A huge goal and a huge final answer never break the ceiling and never split a character.
    const std::string hugeGoal = "GOAL-MARKER " + repeated("Make the RPC reply path leave results untouched. ", 80);
    const std::string hugeAnswer = repeated("The fix is in place and covered. ", 200)
                                   + repeated("结论：修复完成。", 300) + " END-OF-ANSWER";
    const JsonValue huge = budgetLedger(hugeGoal, hugeAnswer);
    for (const std::size_t budget : {24000u, 5000u, 1500u, 400u, 60u, 0u}) {
        const HandoffOptions options{.maxPromptChars = budget};
        const HandoffPacket packet = buildHandoffPacket(huge, options);
        // the packet itself is never truncated
        HANDOFF_CHECK(packet.goal == hugeGoal && packet.turns.back().assistant[0].text == hugeAnswer);
        HANDOFF_CHECK(checkBudget(packet) == 0);
        const std::string text = renderHandoffPrompt(packet, kClaude);
        if (budget == 24000) {
            HANDOFF_CHECK(checkText(text, packet, {hugeGoal, hugeAnswer, "Filler request 2 -> Filler answer 2"}) == 0);
        } else if (budget >= 1500) {
            // digests go first, then the turn excerpts, then the command lines
            HANDOFF_CHECK(checkText(text, packet,
                {hugeGoal.substr(0, 100), "END-OF-ANSWER", "earlier turns not shown"}) == 0);
        }
    }
    const std::string intact = renderHandoffPrompt(buildHandoffPacket(huge, roomy), kClaude);
    HANDOFF_CHECK(renderHandoffPrompt(buildHandoffPacket(huge, uncapped), kClaude) == intact);
    return 0;
}

int testMalformedInput()
{
    // Not a ledger at all.
    const HandoffPacket none = buildHandoffPacket(JsonValue());
    HANDOFF_CHECK(none.stats.eventsSeen == 1 && none.stats.eventsSkipped == 1 && none.turns.empty());
    HANDOFF_CHECK(none.diagnostics.size() == 1 && has(none.diagnostics[0], "#0: ledger must be"));
    HANDOFF_CHECK(checkText(renderHandoffPrompt(none, kGeneric), none, {"(no request recorded in the ledger)"}) == 0);

    // Well-formed JSON that is not usable as a record, mixed with records that are.
    JsonValue events = JsonValue::array();
    events.append(42);
    events.append(JsonValue());
    events.append(JsonValue::array());
    events.append(JsonValue::object({{"type", ""}, {"kind", ""}}));
    events.append(JsonValue::object({{"type", "agent.delta"}, {"payload", "not an object"}}));
    events.append(JsonValue::object({{"type", "agent.prompt"}, {"payload", JsonValue::object({{"text", 5}})}}));
    const JsonValue listed = JsonValue::array();
    events.append(JsonValue::object({{"type", "agent.tool"}, {"payload", JsonValue::object({{"id", listed}})}}));
    appendEvent(events, 9, "agent.token_usage", JsonValue::object({{"totalTokens", 7}}));
    events.append(JsonValue::object({{"kind", "turn.user"}, {"role", "user"}, {"text", "STILL-USABLE"}, {"seq", -9}}));
    const HandoffPacket packet = buildHandoffPacket(events);
    HANDOFF_CHECK(packet.stats.eventsSeen == 9 && packet.stats.eventsSkipped == 5 && packet.diagnostics.size() == 5);
    HANDOFF_CHECK(has(packet.diagnostics[0], "#1: record is not a JSON object"));
    HANDOFF_CHECK(has(packet.diagnostics[3], "#4: record has neither a type nor a kind"));
    HANDOFF_CHECK(has(packet.diagnostics[4], "#5: agent.delta record has a payload that is not a JSON object"));
    HANDOFF_CHECK(packet.goal == "STILL-USABLE" && packet.turns.size() == 1 && packet.turns[0].user.seq == -9);
    // a tool record without any content describes nothing worth handing over
    HANDOFF_CHECK(packet.actions.empty() && packet.openErrors.empty() && checkBudget(packet) == 0);

    // A single record object is accepted as a one-record ledger.
    HANDOFF_CHECK(buildHandoffPacket(JsonValue::object({{"kind", "turn.user"}, {"text", "One"}})).goal == "One");

    // Newline-delimited text with blank lines, garbage, and truncated documents in between.
    const std::string ndjson =
        "\n"
        R"({"kind":"turn.user","role":"user","text":"first request","provider":"claude"})" "\n"
        "   \n"
        "{not json at all\n"
        R"({"kind":"turn.assistant.completed","text":"{unterminated})" "\n"
        "[]\n"
        R"({"type":"agent.delta","payload":{"text":"cut off)" "\n"
        R"({"type":"agent.delta","payload":{"text":" and more"}})" "\n"
        R"({"type":"agent.turn_completed","payload":{"status":"interrupted"}})" "\n";
    const HandoffPacket lines = buildHandoffPacketFromNdjson(ndjson);
    HANDOFF_CHECK(lines.stats.eventsSeen == 7 && lines.stats.eventsSkipped == 4 && lines.diagnostics.size() == 4);
    HANDOFF_CHECK(has(lines.diagnostics[0], "#4: malformed JSON") && has(lines.diagnostics[1], "#5: malformed JSON"));
    HANDOFF_CHECK(lines.diagnostics[2] == "#6: record is not a JSON object" && has(lines.diagnostics[3], "#7:"));
    HANDOFF_CHECK(lines.source().agent == kClaude && lines.goal == "first request");
    HANDOFF_CHECK(lines.turns.size() == 1 && lines.turns[0].assistant[0].text == " and more");
    // an interrupted turn did not finish
    HANDOFF_CHECK(lines.turns[0].unfinished);

    // An interrupted completion ahead of the first turn marks nothing; an answer after it opens a turn.
    const std::string interrupted = R"({"type":"agent.turn_completed","payload":{"status":"interrupted"}})";
    HANDOFF_CHECK(buildHandoffPacketFromNdjson(interrupted).turns.empty());
    const HandoffPacket late = buildHandoffPacketFromNdjson(interrupted + "\n"
        R"({"type":"turn.assistant.completed","payload":{"text":"Late answer","model":"m-1"}})" "\n");
    HANDOFF_CHECK(late.turns.size() == 1 && late.turns[0].assistant[0].text == "Late answer");
    HANDOFF_CHECK(late.turns[0].model == "m-1" && !late.turns[0].unfinished && checkBudget(late) == 0);
    const HandoffPacket empty = buildHandoffPacketFromNdjson("\n\n  \n");
    HANDOFF_CHECK(empty.stats.eventsSeen == 0 && empty.diagnostics.empty() && empty.turns.empty());
    return 0;
}

int testJsonRoundTrip()
{
    JsonValue events = codexLedger(bigLog());
    appendEvent(events, 17, "agent.approval_requested", JsonValue::object({{"id", "perm-9"}, {"title", "Patch"}}));
    appendEvent(events, 18, "agent.trace", JsonValue::object({{"icon", "x"}}));
    events.append("garbage");
    const HandoffOptions options{.maxPromptChars = 9000, .preserveRecentTurns = 1,
                                 .maxToolOutputChars = 300, .maxRecentActions = 2};
    const HandoffPacket packet = buildHandoffPacket(events, options);
    HANDOFF_CHECK(packet.turns.size() == 2 && packet.turns[0].summarized && !packet.turns[1].summarized);
    HANDOFF_CHECK(packet.actions.size() == 2 && packet.stats.actionsTotal == 3 && packet.pendingApprovals.size() == 1);
    HANDOFF_CHECK(packet.stats.eventsSeen == 19 && packet.stats.eventsSkipped == 1 && packet.diagnostics.size() == 1);

    // packet -> text -> JSON -> packet reproduces every field and every rendered prompt.
    const std::string text = packet.toJson().dump();
    const auto parsed = castor::json::parseJson(text);
    const auto decoded = parsed.ok ? HandoffPacket::fromJson(parsed.value) : HandoffDecodeResult{};
    HANDOFF_CHECK(decoded.ok && decoded.error.empty());
    const auto &copy = decoded.packet;
    HANDOFF_CHECK(copy.toJson() == packet.toJson());
    HANDOFF_CHECK(copy.source().threadId == "thr-codex-1" && copy.goal == kGoal);
    HANDOFF_CHECK(copy.turns[0].summarized && copy.turns[1].user.seq == 12);
    HANDOFF_CHECK(copy.turns[0].reasoning == packet.turns[0].reasoning);
    // the two newest actions survive, with and without an exit code
    HANDOFF_CHECK(copy.actions[0].exitCode == OptInt(0) && copy.actions[0].outputTruncated);
    HANDOFF_CHECK(copy.actions[1].exitCode == OptInt(1) && !copy.actions[1].outputTruncated);
    HANDOFF_CHECK(copy.modifiedFiles == packet.modifiedFiles && copy.openErrors == packet.openErrors);
    HANDOFF_CHECK(copy.pendingApprovals[0].title == "Patch" && copy.diagnostics == packet.diagnostics);
    HANDOFF_CHECK(copy.options.maxToolOutputChars == 300 && copy.options.maxPromptChars == 9000);
    HANDOFF_CHECK(copy.stats.actionsTotal == 3 && copy.stats.eventsSeen == 19);
    for (const HandoffTargetAgent target : {kCodex, kClaude, kAcp, kGeneric}) {
        HANDOFF_CHECK(renderHandoffPrompt(copy, target) == renderHandoffPrompt(packet, target));
    }
    HANDOFF_CHECK(buildCompactedSummary(copy) == buildCompactedSummary(packet));

    // Malformed packets are rejected; incomplete ones fall back to the model defaults.
    HANDOFF_CHECK(!HandoffPacket::fromJson(JsonValue::array()).ok && !HandoffPacket::fromJson(JsonValue()).ok);
    HANDOFF_CHECK(!HandoffPacket::fromJson(JsonValue::object({{"version", 99}})).ok);
    HANDOFF_CHECK(!HandoffPacket::fromJson(JsonValue::object({{"goal", "no version"}})).ok);
    const auto lenient = HandoffPacket::fromJson(JsonValue::object({
        {"version", 1},
        {"turns", 5},
        {"sources", "x"},
        {"modifiedFiles", JsonValue::array({"a.cpp", 7})},
        {"options", JsonValue::object({{"maxPromptChars", -3}, {"preserveRecentTurns", "many"}})},
        {"actions", JsonValue::array({JsonValue::object({{"title", "t"}, {"exitCode", "zero"}})})},
    }));
    HANDOFF_CHECK(lenient.ok);
    const HandoffOptions defaults;
    HANDOFF_CHECK(lenient.packet.options.maxPromptChars == defaults.maxPromptChars);
    HANDOFF_CHECK(lenient.packet.options.preserveRecentTurns == defaults.preserveRecentTurns);
    HANDOFF_CHECK(lenient.packet.turns.empty() && lenient.packet.sources.empty());
    HANDOFF_CHECK(lenient.packet.modifiedFiles == std::vector<std::string>{"a.cpp"});
    HANDOFF_CHECK(lenient.packet.actions.size() == 1 && lenient.packet.actions[0].title == "t");
    HANDOFF_CHECK(!lenient.packet.actions[0].exitCode && checkBudget(lenient.packet) == 0);
    return 0;
}

int testCompactedSummary()
{
    const std::string log = bigLog();
    const HandoffPacket packet = buildHandoffPacket(codexLedger(log));
    const std::string summary = buildCompactedSummary(packet);
    HANDOFF_CHECK(checkText(summary, packet,
        {"This thread continues work from an earlier session in this workspace.", kGoal, "Unresolved error (turn 2",
         "The reply path now leaves the result untouched.", "## Conversation"},
        {"another coding agent"}) == 0);
    // same facts as the handoff prompt, other framing
    const std::string promptText = renderHandoffPrompt(packet, kClaude);
    const auto stateOf = [](const std::string &text) {
        return text.substr(text.find("## Goal\n"), text.find("\n## Conversation") - text.find("## Goal\n"));
    };
    HANDOFF_CHECK(stateOf(summary) == stateOf(promptText));
    HANDOFF_CHECK(summary == buildCompactedSummary(codexLedger(log), HandoffOptions{}));
    return 0;
}

// ---- pipe client reply path ----

#ifdef _WIN32

// A method with the JSON-RPC documents that the test server answers it with, in order.
struct Reply {
    std::string method;
    std::vector<std::string> responses;
};

// A successful reply: the JSON-RPC envelope around a `result` document.
Reply reply(std::string method, int id, std::string result)
{
    return {std::move(method), {R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + ",\"result\":" + result + "}"}};
}

bool writeAll(HANDLE pipe, const std::vector<std::uint8_t> &bytes)
{
    for (std::size_t sent = 0; sent < bytes.size();) {
        DWORD written = 0;
        if (!WriteFile(pipe, bytes.data() + sent, static_cast<DWORD>(bytes.size() - sent), &written, nullptr)
            || written == 0) {
            return false;
        }
        sent += written;
    }
    return true;
}

std::optional<castor::protocol::Frame> readFrame(HANDLE pipe, castor::protocol::FrameStreamDecoder &decoder)
{
    std::uint8_t buffer[4096];
    for (;;) {
        if (auto frame = decoder.popFrame(); frame.has_value()) return frame;
        DWORD read = 0;
        if (!ReadFile(pipe, buffer, sizeof(buffer), &read, nullptr) || read == 0) return std::nullopt;
        decoder.feed(buffer, read);
    }
}

// Protocol v2 server on a real named pipe. It completes the handshake and then answers each
// request with every document queued for its method, so one answer can arrive in several frames.
void serveReplies(const std::string &pipeName, std::vector<Reply> *replies)
{
    const std::wstring wide(pipeName.begin(), pipeName.end());
    HANDLE pipe = CreateNamedPipeW(wide.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                                   1, 65536, 65536, 5000, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return;
    if (!ConnectNamedPipe(pipe, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) {
        CloseHandle(pipe);
        return;
    }
    castor::protocol::FrameStreamDecoder decoder;
    const auto send = [&](castor::protocol::FrameType type, const std::string &document) {
        return writeAll(pipe, castor::protocol::encodeJsonFrame(type, document));
    };
    while (const auto frame = readFrame(pipe, decoder)) {
        if (frame->type == castor::protocol::FrameType::Hello) {
            if (!send(castor::protocol::FrameType::HelloAck,
                      JsonValue::object({{"version", castor::protocol::kProtocolVersion}}).dump())) {
                break;
            }
        } else if (frame->type == castor::protocol::FrameType::RpcRequest) {
            const std::string method = castor::json::parseJson(frame->payloadAsString()).value.getString("method");
            const auto queued = std::find_if(replies->begin(), replies->end(),
                                             [&](const Reply &r) { return r.method == method; });
            if (queued == replies->end()) break;
            for (const std::string &document : queued->responses) {
                send(castor::protocol::FrameType::RpcResponse, document);
            }
            replies->erase(queued);
        }
    }
    FlushFileBuffers(pipe);
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
}

// The reply-path checks against a connected client; returns 1 at the first failed check.
int checkReplies(castor::ipc::WinPipeClient &client, std::vector<Reply> &replies)
{
    std::string error;
    HANDOFF_CHECK(client.hello("handoff-tests", error));
    const auto call = [&](std::string_view method) { return client.rpcCall(method, JsonValue::object(), 5000); };

    // A clean object result reaches the caller exactly as the runtime sent it.
    const auto object = call("clean.object");
    HANDOFF_CHECK(object.ok && !object.timedOut && object.errorMessage.empty());
    HANDOFF_CHECK(!object.result.contains("error"));
    HANDOFF_CHECK(object.result.dump() == R"({"ok":true,"seq":7,"sessionId":"sess-1"})");

    // Results that are not objects survive the lookup of a nested domain error.
    HANDOFF_CHECK(call("clean.array").result == JsonValue::array({1, "two", JsonValue::object({{"three", 3}})}));
    HANDOFF_CHECK(call("clean.string").result == JsonValue("plain text"));
    HANDOFF_CHECK(call("clean.number").result == JsonValue(42) && call("clean.null").result.isNull());
    // a null "error" member that the runtime itself sent is left alone
    HANDOFF_CHECK(call("clean.sentNull").result == JsonValue::object({{"error", JsonValue()}, {"value", 1}}));
    HANDOFF_CHECK(call("clean.none").result == JsonValue::object());

    // Failures still surface: a domain error nested in the result, and the error envelope.
    const auto domain = call("clean.domain");
    HANDOFF_CHECK(!domain.ok && domain.errorCode == 7 && domain.errorMessage == "domain failure");
    const auto envelope = call("clean.envelope");
    HANDOFF_CHECK(!envelope.ok && envelope.errorCode == -32000 && envelope.errorMessage == "RPC failure");

    // A response to another request is skipped, not taken.
    HANDOFF_CHECK(call("clean.mismatch").result == JsonValue::object({{"fresh", true}}));
    HANDOFF_CHECK(replies.empty());
    return 0;
}

int testPipeClientReplyPath()
{
    const std::string pipeName = R"(\\.\pipe\castor-handoff-tests-)" + castor::protocol::generateCapabilityToken(6);
    std::vector<Reply> replies{
        reply("clean.object", 1, R"({"ok":true,"seq":7,"sessionId":"sess-1"})"),
        reply("clean.array", 2, R"([1,"two",{"three":3}])"),
        reply("clean.string", 3, R"("plain text")"),
        reply("clean.number", 4, "42"),
        reply("clean.null", 5, "null"),
        reply("clean.sentNull", 6, R"({"error":null,"value":1})"),
        Reply{"clean.none", {R"({"jsonrpc":"2.0","id":7})"}},
        reply("clean.domain", 8, R"({"ok":false,"error":{"code":7,"message":"domain failure"}})"),
        Reply{"clean.envelope", {R"({"jsonrpc":"2.0","id":9,"error":{"code":-32000,"message":"RPC failure"}})"}},
        Reply{"clean.mismatch",
              {R"({"jsonrpc":"2.0","id":999,"result":{"stale":true}})",
               R"({"jsonrpc":"2.0","id":10,"result":{"fresh":true}})"}},
    };
    std::thread server(serveReplies, std::cref(pipeName), &replies);
    castor::ipc::PipeEndpointConfig config;
    config.pipePath = pipeName;
    config.token = castor::protocol::generateCapabilityToken(16);
    castor::ipc::WinPipeClient client(config);
    std::string error;
    for (int attempt = 0; attempt < 200 && !client.connect(error); ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (!client.isConnected()) {
        client.disconnect();
        server.detach();  // the server never got a client to unblock it
        return 1;
    }
    const int failures = checkReplies(client, replies);
    client.disconnect();
    server.join();
    return failures;
}

#endif // _WIN32

} // namespace

// Runs every test. A binary that links this file next to other suites calls it by name and
// builds this file with CASTOR_HANDOFF_TESTS_NO_MAIN.
int runSessionHandoffTests()
{
    int (*const suite[])(void) = {testTextMeasures, testCodexToClaudeHandoff, testClaudeToCodexHandoff,
                                  testCanonicalLogAndAcpLedgers, testVendorSwitchLineage, testBudgetEnforcement,
                                  testMalformedInput, testJsonRoundTrip, testCompactedSummary};
    for (int (*test)(void) : suite) {
        if (test() != 0) return 1;
    }
#ifdef _WIN32
    if (testPipeClientReplyPath() != 0) return 1;
#endif
    std::fprintf(stdout, "PASS test_session_handoff (handoff engine and pipe client reply path)\n");
    return 0;
}

#ifndef CASTOR_HANDOFF_TESTS_NO_MAIN
int main()
{
    return runSessionHandoffTests();
}
#endif
