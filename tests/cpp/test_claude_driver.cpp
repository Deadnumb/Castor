#include "core/json/json_value.h"
#include "runtime/drivers/claude_driver.h"
#include "runtime/drivers/claude_protocol.h"

#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define CLAUDE_CHECK(cond)                                                     \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                          \
        }                                                                      \
    } while (0)

namespace {

using namespace castor::claude;
using castor::json::JsonValue;

JsonValue jobj(std::initializer_list<std::pair<std::string_view, JsonValue>> members)
{
    return JsonValue::object(members);
}

JsonValue jarr(std::initializer_list<JsonValue> items)
{
    return JsonValue::array(items);
}

// Captures every JSON object line the driver writes to the CLI stdin.
auto makeSentCollector(std::vector<JsonValue> &sent)
{
    return [&sent](std::string_view line) {
        auto parsed = castor::json::parseJson(line);
        if (!parsed.ok || !parsed.value.isObject()) return false;
        sent.push_back(std::move(parsed.value));
        return true;
    };
}

int testFiveBucketClassificationAndLaunchArgs()
{
    CLAUDE_CHECK(classifyClaudeEvent("stream_event", "content_block_delta") == ClaudeEventBucket::StreamIntoItem);
    CLAUDE_CHECK(classifyClaudeEvent("stream_event", "message_delta") == ClaudeEventBucket::StreamIntoItem);
    CLAUDE_CHECK(classifyClaudeEvent("stream_event", "message_start") == ClaudeEventBucket::StatusChrome);
    CLAUDE_CHECK(classifyClaudeEvent("stream_event", "ping") == ClaudeEventBucket::SuppressedBenign);

    CLAUDE_CHECK(classifyClaudeEvent("assistant", "") == ClaudeEventBucket::TimelineSubstantive);
    CLAUDE_CHECK(classifyClaudeEvent("user", "") == ClaudeEventBucket::TimelineSubstantive);
    CLAUDE_CHECK(classifyClaudeEvent("system", "compact_boundary") == ClaudeEventBucket::TimelineSubstantive);
    CLAUDE_CHECK(classifyClaudeEvent("tool_use_summary", "") == ClaudeEventBucket::TimelineSubstantive);

    CLAUDE_CHECK(classifyClaudeEvent("system", "init") == ClaudeEventBucket::StatusChrome);
    CLAUDE_CHECK(classifyClaudeEvent("system", "api_retry") == ClaudeEventBucket::StatusChrome);
    CLAUDE_CHECK(classifyClaudeEvent("result", "success", false) == ClaudeEventBucket::StatusChrome);
    CLAUDE_CHECK(classifyClaudeEvent("rate_limit_event", "") == ClaudeEventBucket::StatusChrome);

    CLAUDE_CHECK(classifyClaudeEvent("system", "permission_denied") == ClaudeEventBucket::ErrorSurface);
    CLAUDE_CHECK(classifyClaudeEvent("system", "model_refusal_no_fallback") == ClaudeEventBucket::ErrorSurface);
    CLAUDE_CHECK(classifyClaudeEvent("result", "error_max_turns", false) == ClaudeEventBucket::ErrorSurface);
    CLAUDE_CHECK(classifyClaudeEvent("result", "success", true) == ClaudeEventBucket::ErrorSurface);

    CLAUDE_CHECK(classifyClaudeEvent("system", "hook_started") == ClaudeEventBucket::SuppressedBenign);
    CLAUDE_CHECK(classifyClaudeEvent("system", "hook_progress") == ClaudeEventBucket::SuppressedBenign);
    CLAUDE_CHECK(classifyClaudeEvent("system", "hook_response") == ClaudeEventBucket::SuppressedBenign);

    LaunchOptions opts;
    opts.resumeSessionId = "sess-123";
    opts.model = "claude-sonnet-4-5";
    opts.effort = "high";
    const auto args = buildLaunchArgs(opts);
    auto hasFlag = [&](const std::string &flag) {
        return std::find(args.begin(), args.end(), flag) != args.end();
    };
    CLAUDE_CHECK(hasFlag("-p"));
    CLAUDE_CHECK(hasFlag("--output-format"));
    CLAUDE_CHECK(hasFlag("--verbose"));
    CLAUDE_CHECK(hasFlag("--include-partial-messages"));
    CLAUDE_CHECK(hasFlag("--input-format"));
    CLAUDE_CHECK(hasFlag("--permission-prompt-tool"));
    CLAUDE_CHECK(hasFlag("stdio"));
    CLAUDE_CHECK(hasFlag("--resume"));
    CLAUDE_CHECK(hasFlag("sess-123"));
    CLAUDE_CHECK(hasFlag("--model"));
    CLAUDE_CHECK(hasFlag("claude-sonnet-4-5"));
    CLAUDE_CHECK(hasFlag("--effort"));
    CLAUDE_CHECK(hasFlag("high"));

    const auto userLine = encodeUserMessage("hello claude");
    const auto userParsed = castor::json::parseJson(userLine);
    CLAUDE_CHECK(userParsed.ok);
    const JsonValue &userDoc = userParsed.value;
    CLAUDE_CHECK(userDoc.isObject());
    CLAUDE_CHECK(userDoc["type"] == "user");
    CLAUDE_CHECK(userDoc["message"]["role"] == "user");
    CLAUDE_CHECK(userDoc["message"]["content"][0]["type"] == "text");
    CLAUDE_CHECK(userDoc["message"]["content"][0]["text"] == "hello claude");
    return 0;
}

int testSystemInitAndStreamingDeltas()
{
    std::vector<JsonValue> sent;
    ClaudeDriver driver(makeSentCollector(sent));

    std::string readySession;
    std::string readyModel;
    std::string text;
    std::string thinking;
    std::string finalStatus;
    std::string finalErr;
    int turnStartedCount = 0;

    ClaudeDriver::Callbacks cbs;
    cbs.onThreadReady = [&](const std::string &sid, const std::string &model) {
        readySession = sid;
        readyModel = model;
    };
    cbs.onTurnStarted = [&]() { ++turnStartedCount; };
    cbs.onDelta = [&](const std::string &d) { text += d; };
    cbs.onReasoningDelta = [&](const std::string &d) { thinking += d; };
    cbs.onTurnCompleted = [&](const std::string &status, const std::string &err) {
        finalStatus = status;
        finalErr = err;
    };
    driver.setCallbacks(std::move(cbs));

    ClaudeDriver::TurnRequest req;
    req.workingDir = ".";
    req.prompt = "Explain streaming";
    CLAUDE_CHECK(driver.startTurn(req));
    CLAUDE_CHECK(turnStartedCount == 1);
    CLAUDE_CHECK(sent.size() == 1);
    CLAUDE_CHECK(sent[0]["type"] == "user");

    std::string ndjson;
    ndjson += jobj({
        {"type", "system"},
        {"subtype", "init"},
        {"session_id", "claude-sess-42"},
        {"model", "claude-sonnet-4-5-20250929"},
        {"tools", jarr({"Read", "Edit", "Bash"})},
    }).dump() + "\n";
    ndjson += jobj({
        {"type", "stream_event"},
        {"event", jobj({{"type", "ping"}})},
    }).dump() + "\n";
    ndjson += jobj({
        {"type", "stream_event"},
        {"event", jobj({
            {"type", "content_block_delta"},
            {"index", 0},
            {"delta", jobj({{"type", "thinking_delta"}, {"thinking", "Plan step 1. "}})},
        })},
    }).dump() + "\n";
    ndjson += jobj({
        {"type", "stream_event"},
        {"event", jobj({
            {"type", "content_block_delta"},
            {"index", 0},
            {"delta", jobj({{"type", "thinking_delta"}, {"thinking", "Plan step 2."}})},
        })},
    }).dump() + "\n";
    ndjson += jobj({
        {"type", "stream_event"},
        {"event", jobj({
            {"type", "content_block_delta"},
            {"index", 1},
            {"delta", jobj({{"type", "text_delta"}, {"text", "Hello, "}})},
        })},
    }).dump() + "\n";
    ndjson += jobj({
        {"type", "stream_event"},
        {"event", jobj({
            {"type", "content_block_delta"},
            {"index", 1},
            {"delta", jobj({{"type", "text_delta"}, {"text", "Claude!"}})},
        })},
    }).dump() + "\n";
    // Duplicate assistant text & thinking blocks must NOT double-emit after deltas.
    ndjson += jobj({
        {"type", "assistant"},
        {"message", jobj({
            {"model", "claude-sonnet-4-5-20250929"},
            {"content", jarr({
                jobj({{"type", "thinking"}, {"thinking", "Plan step 1. Plan step 2."}}),
                jobj({{"type", "text"}, {"text", "Hello, Claude!"}}),
            })},
        })},
    }).dump() + "\n";
    ndjson += jobj({
        {"type", "result"},
        {"subtype", "success"},
        {"is_error", false},
        {"result", "Hello, Claude!"},
    }).dump() + "\n";

    driver.injectSyntheticNdjsonForTesting(ndjson);

    CLAUDE_CHECK(readySession == "claude-sess-42");
    CLAUDE_CHECK(readyModel == "claude-sonnet-4-5-20250929");
    CLAUDE_CHECK(driver.sessionId() == "claude-sess-42");
    CLAUDE_CHECK(thinking == "Plan step 1. Plan step 2.");
    CLAUDE_CHECK(text == "Hello, Claude!");
    CLAUDE_CHECK(finalStatus == "completed");
    CLAUDE_CHECK(finalErr.empty());
    return 0;
}

int testToolUseAndToolResultMatching()
{
    ClaudeDriver driver([](std::string_view) { return true; });
    std::vector<ClaudeDriver::ToolCallEvent> events;
    ClaudeDriver::Callbacks cbs;
    cbs.onToolEvent = [&](const ClaudeDriver::ToolCallEvent &ev) { events.push_back(ev); };
    driver.setCallbacks(std::move(cbs));

    std::string ndjson;
    ndjson += jobj({
        {"type", "assistant"},
        {"message", jobj({
            {"content", jarr({
                jobj({{"type", "tool_use"}, {"id", "tu-bash"}, {"name", "Bash"}, {"input", jobj({{"command", "git status"}})}}),
                jobj({{"type", "tool_use"}, {"id", "tu-read"}, {"name", "Read"}, {"input", jobj({{"file_path", "src/main.cpp"}})}}),
            })},
        })},
    }).dump() + "\n";
    ndjson += jobj({
        {"type", "user"},
        {"message", jobj({
            {"content", jarr({
                jobj({{"type", "tool_result"}, {"tool_use_id", "tu-bash"}, {"is_error", false}, {"content", "clean tree"}}),
                jobj({{"type", "tool_result"}, {"tool_use_id", "tu-read"}, {"is_error", true},
                      {"content", jarr({jobj({{"type", "text"}, {"text", "file not found"}})})}}),
            })},
        })},
    }).dump() + "\n";

    driver.injectSyntheticNdjsonForTesting(ndjson);

    CLAUDE_CHECK(events.size() == 4);
    CLAUDE_CHECK(events[0].id == "tu-bash" && events[0].kind == "command"
                 && events[0].status == "running" && events[0].detail == "git status");
    CLAUDE_CHECK(events[1].id == "tu-read" && events[1].kind == "file"
                 && events[1].status == "running" && events[1].detail == "src/main.cpp");
    CLAUDE_CHECK(events[2].id == "tu-bash" && events[2].status == "completed"
                 && events[2].output == "clean tree");
    CLAUDE_CHECK(events[3].id == "tu-read" && events[3].status == "failed"
                 && events[3].output == "file not found");
    return 0;
}

int testResultTokenUsageAndErrorHandling()
{
    ClaudeDriver driver([](std::string_view) { return true; });
    std::int64_t gotIn = 0, gotOut = 0, gotCached = 0, gotReason = 0, gotTotal = 0, gotWin = 0;
    std::vector<ClaudeDriver::NoticeEvent> notices;
    std::string failedErr;
    std::string completedStatus;
    std::string completedErr;

    ClaudeDriver::Callbacks cbs;
    cbs.onTokenUsage = [&](std::int64_t inT, std::int64_t outT, std::int64_t cachedT,
                           std::int64_t reasonT, std::int64_t totT, std::int64_t win) {
        gotIn = inT;
        gotOut = outT;
        gotCached = cachedT;
        gotReason = reasonT;
        gotTotal = totT;
        gotWin = win;
    };
    cbs.onNotice = [&](const ClaudeDriver::NoticeEvent &ev) { notices.push_back(ev); };
    cbs.onTurnFailed = [&](const std::string &err) { failedErr = err; };
    cbs.onTurnCompleted = [&](const std::string &status, const std::string &err) {
        completedStatus = status;
        completedErr = err;
    };
    driver.setCallbacks(std::move(cbs));

    std::string ndjson;
    ndjson += jobj({
        {"type", "stream_event"},
        {"event", jobj({
            {"type", "message_start"},
            {"message", jobj({
                {"model", "claude-opus-4-5"},
                {"usage", jobj({
                    {"input_tokens", 100},
                    {"cache_read_input_tokens", 500},
                    {"cache_creation_input_tokens", 50},
                })},
            })},
        })},
    }).dump() + "\n";
    ndjson += jobj({
        {"type", "system"},
        {"subtype", "compact_boundary"},
    }).dump() + "\n";
    ndjson += jobj({
        {"type", "result"},
        {"subtype", "error_max_turns"},
        {"is_error", true},
        {"errors", jarr({"Reached max turn limit"})},
        {"usage", jobj({
            {"input_tokens", 1200},
            {"output_tokens", 300},
            {"cache_read_input_tokens", 4000},
            {"cache_creation_input_tokens", 200},
        })},
        {"modelUsage", jobj({
            {"claude-opus-4-5", jobj({{"contextWindow", 200000}})},
        })},
    }).dump() + "\n";

    driver.injectSyntheticNdjsonForTesting(ndjson);

    CLAUDE_CHECK(gotIn == 1200);
    CLAUDE_CHECK(gotOut == 300);
    CLAUDE_CHECK(gotCached == 4000);
    CLAUDE_CHECK(gotReason == 0);
    CLAUDE_CHECK(gotTotal == 5700);
    CLAUDE_CHECK(gotWin == 200000);
    CLAUDE_CHECK(failedErr == "Reached max turn limit");
    CLAUDE_CHECK(completedStatus == "failed");
    CLAUDE_CHECK(completedErr == "Reached max turn limit");
    CLAUDE_CHECK(notices.size() == 2);
    CLAUDE_CHECK(notices[0].severity == "info" && notices[0].text == "上下文已压缩");
    CLAUDE_CHECK(notices[1].severity == "error" && notices[1].text == "Reached max turn limit");
    return 0;
}

int testBidirectionalApprovalPolicies()
{
    // Direct policy evaluation checks.
    CLAUDE_CHECK(evaluateToolApproval("never", "Bash", "{\"command\":\"rm -rf /\"}").allow);

    CLAUDE_CHECK(evaluateToolApproval("auto-edit", "Read", "{\"file_path\":\"a.cpp\"}").allow);
    CLAUDE_CHECK(evaluateToolApproval("auto-edit", "Edit", "{\"file_path\":\"a.cpp\"}").allow);
    CLAUDE_CHECK(evaluateToolApproval("auto-edit", "Bash", "{\"command\":\"git status\"}").allow);
    CLAUDE_CHECK(!evaluateToolApproval("auto-edit", "Bash", "{\"command\":\"rm -rf build\"}").allow);
    CLAUDE_CHECK(!evaluateToolApproval("auto-edit", "Bash", "{\"command\":\"git reset --hard HEAD~1\"}").allow);

    CLAUDE_CHECK(evaluateToolApproval("on-request", "Read", "{\"file_path\":\"a.cpp\"}").allow);
    CLAUDE_CHECK(evaluateToolApproval("on-request", "Grep", "{\"pattern\":\"foo\"}").allow);
    CLAUDE_CHECK(!evaluateToolApproval("on-request", "Edit", "{\"file_path\":\"a.cpp\"}").allow);
    CLAUDE_CHECK(!evaluateToolApproval("on-request", "Bash", "{\"command\":\"ls\"}").allow);

    // End-to-end control_request -> control_response via ClaudeDriver.
    std::vector<JsonValue> sent;
    ClaudeDriver driver(makeSentCollector(sent));

    std::vector<ClaudeDriver::NoticeEvent> notices;
    ClaudeDriver::Callbacks cbs;
    cbs.onNotice = [&](const ClaudeDriver::NoticeEvent &ev) { notices.push_back(ev); };
    driver.setCallbacks(std::move(cbs));

    driver.setApprovalPolicy("on-request");
    std::string reqs;
    reqs += jobj({
        {"type", "control_request"},
        {"request_id", "req-allow"},
        {"request", jobj({{"subtype", "can_use_tool"}, {"tool_name", "Read"}, {"input", jobj({{"file_path", "README.md"}})}})},
    }).dump() + "\n";
    reqs += jobj({
        {"type", "control_request"},
        {"request_id", "req-deny"},
        {"request", jobj({{"subtype", "can_use_tool"}, {"tool_name", "Write"}, {"input", jobj({{"file_path", "evil.txt"}})}})},
    }).dump() + "\n";
    driver.injectSyntheticNdjsonForTesting(reqs);

    CLAUDE_CHECK(sent.size() == 2);
    CLAUDE_CHECK(sent[0]["type"] == "control_response");
    CLAUDE_CHECK(sent[0]["response"]["subtype"] == "success");
    CLAUDE_CHECK(sent[0]["response"]["request_id"] == "req-allow");
    CLAUDE_CHECK(sent[0]["response"]["response"]["behavior"] == "allow");
    CLAUDE_CHECK(sent[0]["response"]["response"]["updatedInput"]["file_path"] == "README.md");

    CLAUDE_CHECK(sent[1]["type"] == "control_response");
    CLAUDE_CHECK(sent[1]["response"]["request_id"] == "req-deny");
    CLAUDE_CHECK(sent[1]["response"]["response"]["behavior"] == "deny");
    CLAUDE_CHECK(!sent[1]["response"]["response"]["message"].asString().empty());
    CLAUDE_CHECK(!notices.empty() && notices[0].severity == "warning");

    // Verify auto-edit blocks destructive Bash and allows safe Bash.
    sent.clear();
    driver.setApprovalPolicy("auto-edit");
    std::string autoReqs;
    autoReqs += jobj({
        {"type", "control_request"},
        {"request_id", "req-safe"},
        {"request", jobj({{"subtype", "can_use_tool"}, {"tool_name", "Bash"}, {"input", jobj({{"command", "xmake lint"}})}})},
    }).dump() + "\n";
    autoReqs += jobj({
        {"type", "control_request"},
        {"request_id", "req-bad"},
        {"request", jobj({{"subtype", "can_use_tool"}, {"tool_name", "Bash"}, {"input", jobj({{"command", "git push --force origin main"}})}})},
    }).dump() + "\n";
    driver.injectSyntheticNdjsonForTesting(autoReqs);

    CLAUDE_CHECK(sent.size() == 2);
    CLAUDE_CHECK(sent[0]["response"]["response"]["behavior"] == "allow");
    CLAUDE_CHECK(sent[1]["response"]["response"]["behavior"] == "deny");
    return 0;
}

} // namespace

int runClaudeDriverTests()
{
    if (testFiveBucketClassificationAndLaunchArgs() != 0) return 1;
    if (testSystemInitAndStreamingDeltas() != 0) return 1;
    if (testToolUseAndToolResultMatching() != 0) return 1;
    if (testResultTokenUsageAndErrorHandling() != 0) return 1;
    if (testBidirectionalApprovalPolicies() != 0) return 1;
    std::fprintf(stdout, "PASS test_claude_driver (5-bucket + launch args + system/init + deltas + tool matching + tokenUsage + error result + bidirectional approval)\n");
    return 0;
}
