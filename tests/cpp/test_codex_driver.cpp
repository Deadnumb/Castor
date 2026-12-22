#include "core/json/json_value.h"
#include "platform/process/child_process.h"
#include "runtime/drivers/codex_driver.h"
#include "runtime/drivers/codex_protocol.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <initializer_list>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define CODEX_CHECK(cond)                                                      \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                          \
        }                                                                      \
    } while (0)

namespace {

using castor::json::JsonValue;

JsonValue jobj(std::initializer_list<std::pair<std::string_view, JsonValue>> members)
{
    return JsonValue::object(members);
}

JsonValue jarr(std::initializer_list<JsonValue> items)
{
    return JsonValue::array(items);
}

// Captures every JSON object line the driver writes to the app-server stdin.
auto makeSentCollector(std::vector<JsonValue> &sent)
{
    return [&sent](std::string_view line) {
        auto parsed = castor::json::parseJson(line);
        if (!parsed.ok || !parsed.value.isObject()) return false;
        sent.push_back(std::move(parsed.value));
        return true;
    };
}

int testCodexHandshakeCoalescingAndReverseDecline()
{
    std::vector<JsonValue> sent;
    CodexDriver driver(makeSentCollector(sent));

    std::string openedThread;
    std::string openedModel;
    std::vector<std::string> deltas;
    std::string finalStatus;
    std::string finalErr;
    std::vector<std::string> errors;

    driver.onThreadOpened = [&](const std::string &tid, const std::string &model) {
        openedThread = tid;
        openedModel = model;
    };
    driver.onDeltaReceived = [&](const std::string &delta) {
        deltas.push_back(delta);
    };
    driver.onTurnCompleted = [&](const std::string &status, const std::string &err) {
        finalStatus = status;
        finalErr = err;
    };
    driver.onErrorOccurred = [&](const std::string &msg) {
        errors.push_back(msg);
    };

    driver.sendPrompt(".", "", "Summarize the architecture");
    CODEX_CHECK(sent.size() == 1);
    CODEX_CHECK(sent[0]["method"] == "initialize");
    const int initId = sent[0]["id"].asInt();

    driver.feedOutputForTesting(
        jobj({{"id", initId}, {"result", JsonValue::object()}}).dump() + "\n");
    CODEX_CHECK(driver.isReady());
    CODEX_CHECK(sent.size() == 3);
    CODEX_CHECK(sent[1]["method"] == "initialized");
    CODEX_CHECK(sent[2]["method"] == "thread/start");
    const int threadIdReq = sent[2]["id"].asInt();

    driver.feedOutputForTesting(
        jobj({
            {"id", threadIdReq},
            {"result", jobj({{"thread", jobj({{"id", "thr-abc123"}})}, {"model", "gpt-5-codex"}})},
        }).dump() + "\n");
    CODEX_CHECK(openedThread == "thr-abc123");
    CODEX_CHECK(openedModel == "gpt-5-codex");
    CODEX_CHECK(sent.size() == 4);
    CODEX_CHECK(sent[3]["method"] == "turn/start");
    const int turnReqId = sent[3]["id"].asInt();

    // Deliver turn/start reply, turn/started, three consecutive deltas in one chunk,
    // a server-initiated approval request, and turn/completed.
    std::string stream;
    stream += jobj({{"id", turnReqId}, {"result", jobj({{"turn", jobj({{"id", "turn-1"}})}})}}).dump() + "\n";
    stream += jobj({{"method", "turn/started"}, {"params", jobj({{"turn", jobj({{"id", "turn-1"}})}})}}).dump() + "\n";
    stream += jobj({{"method", "item/agentMessage/delta"}, {"params", jobj({{"turnId", "turn-1"}, {"delta", "Hello, "}})}}).dump() + "\n";
    stream += jobj({{"method", "item/agentMessage/delta"}, {"params", jobj({{"turnId", "turn-1"}, {"delta", "Castor "}})}}).dump() + "\n";
    stream += jobj({{"method", "item/agentMessage/delta"}, {"params", jobj({{"turnId", "turn-1"}, {"delta", "C++20!"}})}}).dump() + "\n";
    stream += jobj({{"id", 99}, {"method", "item/commandExecution/requestApproval"}, {"params", jobj({{"command", "rm -rf /"}})}}).dump() + "\n";
    stream += jobj({{"method", "turn/completed"}, {"params", jobj({{"turn", jobj({{"id", "turn-1"}, {"status", "completed"}})}})}}).dump() + "\n";
    driver.feedOutputForTesting(stream);

    CODEX_CHECK(errors.empty());
    CODEX_CHECK(deltas.size() == 1);
    CODEX_CHECK(deltas[0] == "Hello, Castor C++20!");
    CODEX_CHECK(finalStatus == "completed");
    CODEX_CHECK(finalErr.empty());

    // Confirm reverse approval request was declined immediately.
    CODEX_CHECK(sent.size() == 5);
    CODEX_CHECK(sent[4]["id"] == 99);
    CODEX_CHECK(sent[4]["result"]["decision"] == "decline");
    return 0;
}

int testCodexInterruptAndDeferredCancellation()
{
    std::vector<JsonValue> sent;
    CodexDriver driver(makeSentCollector(sent));

    std::vector<std::string> deltas;
    int completions = 0;
    driver.onDeltaReceived = [&](const std::string &d) { deltas.push_back(d); };
    driver.onTurnCompleted = [&](const std::string &, const std::string &) { ++completions; };

    driver.sendPrompt(".", "", "First prompt");
    const int initId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(
        jobj({{"id", initId}, {"result", JsonValue::object()}}).dump() + "\n");
    const int threadReqId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(
        jobj({{"id", threadReqId}, {"result", jobj({{"thread", jobj({{"id", "thr-int"}})}})}}).dump() + "\n");
    const int turn1ReqId = sent.back()["id"].asInt();

    driver.feedOutputForTesting(
        jobj({{"id", turn1ReqId}, {"result", jobj({{"turn", jobj({{"id", "turn-1"}})}})}}).dump() + "\n");

    driver.interruptTurn();
    CODEX_CHECK(sent.back()["method"] == "turn/interrupt");
    CODEX_CHECK(sent.back()["params"]["threadId"] == "thr-int");
    CODEX_CHECK(sent.back()["params"]["turnId"] == "turn-1");

    // Trailing frames belonging to interrupted turn-1 must be dropped.
    driver.feedOutputForTesting(
        jobj({{"method", "item/agentMessage/delta"}, {"params", jobj({{"turnId", "turn-1"}, {"delta", "stale"}})}}).dump() + "\n" +
        jobj({{"method", "turn/completed"}, {"params", jobj({{"turn", jobj({{"id", "turn-1"}, {"status", "interrupted"}})}})}}).dump() + "\n");
    CODEX_CHECK(deltas.empty());
    CODEX_CHECK(completions == 0);

    // Deferred interrupt: interrupt before turn/start reply arrives.
    driver.sendPrompt(".", "thr-int", "Second prompt");
    CODEX_CHECK(sent.back()["method"] == "turn/start");
    const int turn2ReqId = sent.back()["id"].asInt();
    driver.interruptTurn();
    driver.feedOutputForTesting(
        jobj({{"id", turn2ReqId}, {"result", jobj({{"turn", jobj({{"id", "turn-2"}})}})}}).dump() + "\n");
    CODEX_CHECK(sent.back()["method"] == "turn/interrupt");
    CODEX_CHECK(sent.back()["params"]["turnId"] == "turn-2");

    // Third turn runs cleanly after prior cancellations.
    driver.sendPrompt(".", "thr-int", "Third prompt");
    const int turn3ReqId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(
        jobj({{"id", turn3ReqId}, {"result", jobj({{"turn", jobj({{"id", "turn-3"}})}})}}).dump() + "\n" +
        jobj({{"method", "item/agentMessage/delta"}, {"params", jobj({{"turnId", "turn-3"}, {"delta", "fresh"}})}}).dump() + "\n" +
        jobj({{"method", "turn/completed"}, {"params", jobj({{"turn", jobj({{"id", "turn-3"}, {"status", "completed"}})}})}}).dump() + "\n");
    CODEX_CHECK(deltas.size() == 1 && deltas[0] == "fresh");
    CODEX_CHECK(completions == 1);
    return 0;
}

int testCodexResumeFallbackAndItemCompletedText()
{
    std::vector<JsonValue> sent;
    CodexDriver driver(makeSentCollector(sent));

    std::string finalDelta;
    std::string failedStatus;
    std::string failedErr;
    driver.onDeltaReceived = [&](const std::string &d) { finalDelta += d; };
    driver.onTurnCompleted = [&](const std::string &s, const std::string &e) {
        failedStatus = s;
        failedErr = e;
    };

    driver.sendPrompt(".", "missing-thread", "Resume test");
    const int initId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(
        jobj({{"id", initId}, {"result", JsonValue::object()}}).dump() + "\n");
    CODEX_CHECK(sent.back()["method"] == "thread/resume");
    const int resumeReqId = sent.back()["id"].asInt();

    // Resume fails -> falls back to thread/start.
    driver.feedOutputForTesting(
        jobj({{"id", resumeReqId}, {"error", jobj({{"message", "rollout missing"}})}}).dump() + "\n");
    CODEX_CHECK(sent.back()["method"] == "thread/start");
    const int startReqId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(
        jobj({{"id", startReqId}, {"result", jobj({{"thread", jobj({{"id", "thr-fresh"}})}})}}).dump() + "\n");
    CODEX_CHECK(sent.back()["method"] == "turn/start");

    driver.feedOutputForTesting(
        jobj({
            {"method", "item/completed"},
            {"params", jobj({
                {"turnId", "turn-f"},
                {"item", jobj({{"type", "agentMessage"}, {"content", jarr({jobj({{"text", "Final answer"}})})}})},
            })},
        }).dump() + "\n" +
        jobj({
            {"method", "turn/completed"},
            {"params", jobj({{"turn", jobj({{"id", "turn-f"}, {"status", "failed"}, {"error", jobj({{"message", "rate limited"}})}})}})},
        }).dump() + "\n");

    CODEX_CHECK(finalDelta == "Final answer");
    CODEX_CHECK(failedStatus == "failed");
    CODEX_CHECK(failedErr == "rate limited");
    return 0;
}

int testCodexFiveBucketClassification()
{
    using castor::codex::CodexEventBucket;
    using castor::codex::classifyCodexNotification;

    // StreamIntoItem
    CODEX_CHECK(classifyCodexNotification("item/agentMessage/delta") == CodexEventBucket::StreamIntoItem);
    CODEX_CHECK(classifyCodexNotification("item/reasoning/summaryTextDelta") == CodexEventBucket::StreamIntoItem);
    CODEX_CHECK(classifyCodexNotification("item/reasoning/summaryPartAdded") == CodexEventBucket::StreamIntoItem);
    CODEX_CHECK(classifyCodexNotification("item/reasoning/textDelta") == CodexEventBucket::StreamIntoItem);
    CODEX_CHECK(classifyCodexNotification("item/plan/delta") == CodexEventBucket::StreamIntoItem);
    CODEX_CHECK(classifyCodexNotification("item/commandExecution/outputDelta") == CodexEventBucket::StreamIntoItem);
    CODEX_CHECK(classifyCodexNotification("item/fileChange/outputDelta") == CodexEventBucket::StreamIntoItem);
    CODEX_CHECK(classifyCodexNotification("item/fileChange/patchUpdated") == CodexEventBucket::StreamIntoItem);

    // TimelineSubstantive
    CODEX_CHECK(classifyCodexNotification("item/started") == CodexEventBucket::TimelineSubstantive);
    CODEX_CHECK(classifyCodexNotification("item/completed") == CodexEventBucket::TimelineSubstantive);
    CODEX_CHECK(classifyCodexNotification("turn/plan/updated") == CodexEventBucket::TimelineSubstantive);
    CODEX_CHECK(classifyCodexNotification("thread/compacted") == CodexEventBucket::TimelineSubstantive);
    CODEX_CHECK(classifyCodexNotification("model/rerouted") == CodexEventBucket::TimelineSubstantive);

    // StatusChrome
    CODEX_CHECK(classifyCodexNotification("thread/tokenUsage/updated") == CodexEventBucket::StatusChrome);
    CODEX_CHECK(classifyCodexNotification("thread/name/updated") == CodexEventBucket::StatusChrome);
    CODEX_CHECK(classifyCodexNotification("turn/started") == CodexEventBucket::StatusChrome);
    CODEX_CHECK(classifyCodexNotification("turn/completed") == CodexEventBucket::StatusChrome);
    CODEX_CHECK(classifyCodexNotification("item/mcpToolCall/progress") == CodexEventBucket::StatusChrome);
    CODEX_CHECK(classifyCodexNotification("item/autoApprovalReview/started") == CodexEventBucket::StatusChrome);
    CODEX_CHECK(classifyCodexNotification("modelProvider/authRecoveryStarted") == CodexEventBucket::StatusChrome);

    // ErrorSurface
    CODEX_CHECK(classifyCodexNotification("error") == CodexEventBucket::ErrorSurface);
    CODEX_CHECK(classifyCodexNotification("warning") == CodexEventBucket::ErrorSurface);
    CODEX_CHECK(classifyCodexNotification("guardianWarning") == CodexEventBucket::ErrorSurface);
    CODEX_CHECK(classifyCodexNotification("configWarning") == CodexEventBucket::ErrorSurface);
    CODEX_CHECK(classifyCodexNotification("deprecationNotice") == CodexEventBucket::ErrorSurface);
    CODEX_CHECK(classifyCodexNotification("windows/worldWritableWarning") == CodexEventBucket::ErrorSurface);

    // SuppressedBenign (including prefix and unknown fallback)
    CODEX_CHECK(classifyCodexNotification("fs/changed") == CodexEventBucket::SuppressedBenign);
    CODEX_CHECK(classifyCodexNotification("hook/started") == CodexEventBucket::SuppressedBenign);
    CODEX_CHECK(classifyCodexNotification("hook/completed") == CodexEventBucket::SuppressedBenign);
    CODEX_CHECK(classifyCodexNotification("account/rateLimits/updated") == CodexEventBucket::SuppressedBenign);
    CODEX_CHECK(classifyCodexNotification("rawResponse/completed") == CodexEventBucket::SuppressedBenign);
    CODEX_CHECK(classifyCodexNotification("rawResponseItem/completed") == CodexEventBucket::SuppressedBenign);
    CODEX_CHECK(classifyCodexNotification("turn/moderationMetadata") == CodexEventBucket::SuppressedBenign);
    CODEX_CHECK(classifyCodexNotification("serverRequest/resolved") == CodexEventBucket::SuppressedBenign);
    CODEX_CHECK(classifyCodexNotification("fuzzyFileSearch/sessionUpdated") == CodexEventBucket::SuppressedBenign);
    CODEX_CHECK(classifyCodexNotification("vendor/unknownHeartbeat") == CodexEventBucket::SuppressedBenign);
    return 0;
}

int testCodexReasoningNoticesCompactionRerouteAndTokenUsage()
{
    std::vector<JsonValue> sent;
    CodexDriver driver(makeSentCollector(sent));

    std::string reasoning;
    std::vector<CodexDriver::NoticeEvent> notices;
    std::vector<CodexDriver::ToolCallEvent> tools;
    std::vector<std::string> traces;
    std::int64_t gotIn = 0, gotOut = 0, gotCached = 0, gotReason = 0, gotTotal = 0, gotWin = 0;

    driver.onReasoningDelta = [&](const std::string &d) { reasoning += d; };
    driver.onNoticeEmitted = [&](const CodexDriver::NoticeEvent &ev) { notices.push_back(ev); };
    driver.onToolCallUpdated = [&](const CodexDriver::ToolCallEvent &ev) { tools.push_back(ev); };
    driver.onTraceUpdated = [&](const std::string &, const std::string &t, const std::string &) {
        traces.push_back(t);
    };
    driver.onTokenUsageUpdated = [&](std::int64_t inTok, std::int64_t outTok, std::int64_t cachedTok,
                                     std::int64_t reasonTok, std::int64_t totalTok, std::int64_t win) {
        gotIn = inTok; gotOut = outTok; gotCached = cachedTok;
        gotReason = reasonTok; gotTotal = totalTok; gotWin = win;
    };

    driver.sendPrompt(".", "", "Inspect five-bucket routing");
    const int initId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(
        jobj({{"id", initId}, {"result", JsonValue::object()}}).dump() + "\n");
    const int threadReqId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(
        jobj({{"id", threadReqId}, {"result", jobj({{"thread", jobj({{"id", "thr-v2"}})}, {"model", "gpt-5"}})}}).dump() + "\n");
    const int turnReqId = sent.back()["id"].asInt();

    std::string stream;
    stream += jobj({{"id", turnReqId}, {"result", jobj({{"turn", jobj({{"id", "turn-v2"}})}})}}).dump() + "\n";
    stream += jobj({{"method", "turn/started"}, {"params", jobj({{"turn", jobj({{"id", "turn-v2"}})}})}}).dump() + "\n";

    // Benign heartbeats must be suppressed completely.
    const std::size_t tracesBeforeBenign = traces.size();
    stream += jobj({{"method", "fs/changed"}, {"params", jobj({{"paths", jarr({"a.cpp"})}})}}).dump() + "\n";
    stream += jobj({{"method", "hook/started"}, {"params", JsonValue::object()}}).dump() + "\n";
    stream += jobj({{"method", "account/rateLimits/updated"}, {"params", JsonValue::object()}}).dump() + "\n";
    stream += jobj({{"method", "fuzzyFileSearch/sessionUpdated"}, {"params", JsonValue::object()}}).dump() + "\n";

    // Streamed reasoning with summaryPartAdded separator + completed duplicate (must NOT duplicate).
    stream += jobj({{"method", "item/reasoning/summaryTextDelta"},
                    {"params", jobj({{"turnId", "turn-v2"}, {"itemId", "r-stream"}, {"delta", "Part 1"}})}}).dump() + "\n";
    stream += jobj({{"method", "item/reasoning/summaryPartAdded"},
                    {"params", jobj({{"turnId", "turn-v2"}, {"itemId", "r-stream"}, {"summaryIndex", 1}})}}).dump() + "\n";
    stream += jobj({{"method", "item/reasoning/summaryTextDelta"},
                    {"params", jobj({{"turnId", "turn-v2"}, {"itemId", "r-stream"}, {"delta", "Part 2"}})}}).dump() + "\n";
    stream += jobj({{"method", "item/completed"},
                    {"params", jobj({{"turnId", "turn-v2"},
                                     {"item", jobj({{"id", "r-stream"}, {"type", "reasoning"},
                                                    {"summary", jarr({"Part 1", "Part 2"})}, {"content", JsonValue::array()}})}})}}).dump() + "\n";

    // Completed-only reasoning with official V2 string[] content and summary[].
    stream += jobj({{"method", "item/completed"},
                    {"params", jobj({{"turnId", "turn-v2"},
                                     {"item", jobj({{"id", "r-final"}, {"type", "reasoning"},
                                                    {"summary", jarr({"Check schema"})},
                                                    {"content", jarr({"Verify string[] parsing"})}})}})}}).dump() + "\n";

    // Warnings, retryable error, fatal error, compaction, model reroute.
    stream += jobj({{"method", "warning"}, {"params", jobj({{"message", "Slow upstream"}})}}).dump() + "\n";
    stream += jobj({{"method", "configWarning"},
                    {"params", jobj({{"summary", "Deprecated key"}, {"details", "Use model_v2"}, {"path", "config.toml"}})}}).dump() + "\n";
    stream += jobj({{"method", "error"},
                    {"params", jobj({{"turnId", "turn-v2"}, {"willRetry", true}, {"error", jobj({{"message", "Transient 429"}})}})}}).dump() + "\n";
    stream += jobj({{"method", "error"},
                    {"params", jobj({{"turnId", "turn-v2"}, {"willRetry", false}, {"error", jobj({{"message", "Auth revoked"}})}})}}).dump() + "\n";
    stream += jobj({{"method", "thread/compacted"}, {"params", jobj({{"turnId", "turn-v2"}})}}).dump() + "\n";
    stream += jobj({{"method", "item/completed"},
                    {"params", jobj({{"turnId", "turn-v2"}, {"item", jobj({{"id", "cmp-1"}, {"type", "contextCompaction"}})}})}}).dump() + "\n";
    stream += jobj({{"method", "model/rerouted"},
                    {"params", jobj({{"turnId", "turn-v2"}, {"fromModel", "gpt-5"}, {"toModel", "gpt-5-mini"}})}}).dump() + "\n";

    // Token usage update (must prefer `last` breakdown over cumulative `total`).
    stream += jobj({{"method", "thread/tokenUsage/updated"},
                    {"params", jobj({{"turnId", "turn-v2"},
                                     {"tokenUsage", jobj({
                                         {"last", jobj({{"inputTokens", 1200}, {"outputTokens", 300},
                                                        {"cachedInputTokens", 400}, {"reasoningOutputTokens", 150},
                                                        {"totalTokens", 1500}})},
                                         {"total", jobj({{"inputTokens", 9000}, {"outputTokens", 2000}, {"totalTokens", 11000}})},
                                         {"modelContextWindow", 128000}})}})}}).dump() + "\n";

    // Timeline plan update.
    stream += jobj({{"method", "turn/plan/updated"},
                    {"params", jobj({{"turnId", "turn-v2"}, {"explanation", "Plan"},
                                     {"plan", jarr({jobj({{"step", "Parse"}, {"status", "completed"}})})}})}}).dump() + "\n";

    driver.feedOutputForTesting(stream);

    CODEX_CHECK(traces.size() >= tracesBeforeBenign);
    CODEX_CHECK(reasoning.find("Part 1\n\nPart 2") != std::string::npos);
    CODEX_CHECK(reasoning.find("Check schema\n\nVerify string[] parsing") != std::string::npos);
    // Streamed reasoning item must not be duplicated on item/completed.
    CODEX_CHECK(reasoning.find("Part 1\nPart 2") == std::string::npos);

    CODEX_CHECK(notices.size() == 7);
    CODEX_CHECK(notices[0].severity == "warning" && notices[0].text == "Slow upstream");
    CODEX_CHECK(notices[1].severity == "warning" && notices[1].text.find("Deprecated key") != std::string::npos
                && notices[1].text.find("config.toml") != std::string::npos);
    CODEX_CHECK(notices[2].severity == "warning" && notices[2].willRetry && notices[2].text == "Transient 429");
    CODEX_CHECK(notices[3].severity == "error" && !notices[3].willRetry && notices[3].text == "Auth revoked");
    CODEX_CHECK(notices[4].severity == "info" && notices[4].text == "上下文已压缩");
    CODEX_CHECK(notices[5].severity == "info" && notices[5].text == "上下文已压缩");
    CODEX_CHECK(notices[6].severity == "info" && notices[6].text == "模型已切换: gpt-5 -> gpt-5-mini");
    CODEX_CHECK(driver.reportedModel() == "gpt-5-mini");

    CODEX_CHECK(gotIn == 1200 && gotOut == 300 && gotCached == 400 && gotReason == 150);
    CODEX_CHECK(gotTotal == 1500 && gotWin == 128000);
    CODEX_CHECK(!tools.empty() && tools.back().kind == "plan" && tools.back().output.find("[x] Parse") != std::string::npos);
    return 0;
}

int testCodexMultiItemSeparationShellStripAndFullReasoning()
{
    std::vector<JsonValue> sent;
    CodexDriver driver(makeSentCollector(sent));

    std::string body;
    std::string reasoning;
    std::vector<CodexDriver::ToolCallEvent> tools;
    driver.onDeltaReceived = [&](const std::string &d) { body += d; };
    driver.onReasoningDelta = [&](const std::string &d) { reasoning += d; };
    driver.onToolCallUpdated = [&](const CodexDriver::ToolCallEvent &ev) { tools.push_back(ev); };

    driver.sendPrompt(".", "", "Analyze repo");
    const int initId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(
        jobj({{"id", initId}, {"result", JsonValue::object()}}).dump() + "\n");
    const int threadReqId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(
        jobj({{"id", threadReqId}, {"result", jobj({{"thread", jobj({{"id", "thr-sep"}})}})}}).dump() + "\n");
    const int turnReqId = sent.back()["id"].asInt();

    const std::string pwshCommand =
        "\"C:\\Users\\Conqu\\AppData\\Local\\Microsoft\\WindowsApps\\pwsh.exe\" -Command \"Get-ChildItem -Name\"";

    std::string stream;
    stream += jobj({{"id", turnReqId}, {"result", jobj({{"turn", jobj({{"id", "turn-sep"}})}})}}).dump() + "\n";
    stream += jobj({{"method", "turn/started"}, {"params", jobj({{"turn", jobj({{"id", "turn-sep"}})}})}}).dump() + "\n";
    // Streamed short summary followed by full content[] on item/completed.
    stream += jobj({{"method", "item/reasoning/summaryTextDelta"},
                    {"params", jobj({{"turnId", "turn-sep"}, {"itemId", "rs-1"}, {"delta", "Scanning repo"}})}}).dump() + "\n";
    stream += jobj({{"method", "item/completed"},
                    {"params", jobj({{"turnId", "turn-sep"},
                                     {"item", jobj({{"id", "rs-1"}, {"type", "reasoning"},
                                                    {"summary", jarr({"Scanning repo"})},
                                                    {"content", jarr({"Detailed step A", "Detailed step B"})}})}})}}).dump() + "\n";
    // First commentary agentMessage item, then pwsh-wrapped commandExecution, then second heading item.
    stream += jobj({{"method", "item/agentMessage/delta"},
                    {"params", jobj({{"turnId", "turn-sep"}, {"itemId", "msg-1"}, {"delta", "我先浏览仓库。"}})}}).dump() + "\n";
    stream += jobj({{"method", "item/started"},
                    {"params", jobj({{"turnId", "turn-sep"},
                                     {"item", jobj({{"id", "cmd-1"}, {"type", "commandExecution"},
                                                    {"command", pwshCommand}})}})}}).dump() + "\n";
    stream += jobj({{"method", "item/completed"},
                    {"params", jobj({{"turnId", "turn-sep"},
                                     {"item", jobj({{"id", "cmd-1"}, {"type", "commandExecution"},
                                                    {"command", pwshCommand},
                                                    {"exitCode", 0}, {"durationMs", 900}})}})}}).dump() + "\n";
    stream += jobj({{"method", "item/agentMessage/delta"},
                    {"params", jobj({{"turnId", "turn-sep"}, {"itemId", "msg-2"}, {"delta", "## Castor 项目概览\n\n- 定位：原生客户端"}})}}).dump() + "\n";
    stream += jobj({{"method", "turn/completed"},
                    {"params", jobj({{"turn", jobj({{"id", "turn-sep"}, {"status", "completed"}})}})}}).dump() + "\n";
    driver.feedOutputForTesting(stream);

    CODEX_CHECK(body == "我先浏览仓库。\n\n## Castor 项目概览\n\n- 定位：原生客户端");
    CODEX_CHECK(reasoning.find("Scanning repo") != std::string::npos);
    CODEX_CHECK(reasoning.find("Detailed step A\nDetailed step B") != std::string::npos);
    CODEX_CHECK(!tools.empty());
    CODEX_CHECK(tools.back().title == "Get-ChildItem -Name");
    CODEX_CHECK(tools.back().detail.find("pwsh.exe") != std::string::npos);
    return 0;
}

int testChildProcessPipeRoundTrip()
{
    castor::platform::ChildProcess proc;
    castor::platform::ChildProcessOptions opts;
#ifdef _WIN32
    opts.program = "findstr.exe";
    opts.args = {"/r", ".*"};
#else
    opts.program = "cat";
#endif

    std::mutex mu;
    std::condition_variable cv;
    std::string stdoutData;
    bool exited = false;
    int exitCode = -1;

    castor::platform::ChildProcessCallbacks cbs;
    cbs.onStdout = [&](std::string_view chunk) {
        std::lock_guard<std::mutex> lock(mu);
        stdoutData.append(chunk);
        cv.notify_all();
    };
    cbs.onExit = [&](int code) {
        std::lock_guard<std::mutex> lock(mu);
        exited = true;
        exitCode = code;
        cv.notify_all();
    };

    std::string err;
    CODEX_CHECK(proc.start(opts, std::move(cbs), err));
    CODEX_CHECK(proc.isRunning());
    CODEX_CHECK(proc.writeStdin("ping-from-castor\n"));
    proc.closeStdin();

    {
        std::unique_lock<std::mutex> lock(mu);
        const bool ok = cv.wait_for(lock, std::chrono::seconds(5), [&]() {
            return exited && stdoutData.find("ping-from-castor") != std::string::npos;
        });
        CODEX_CHECK(ok);
    }
    proc.stop();
    CODEX_CHECK(!proc.isRunning());
    CODEX_CHECK(exitCode == 0);
    return 0;
}

} // namespace

int runCodexDriverTests()
{
    if (testCodexHandshakeCoalescingAndReverseDecline() != 0) return 1;
    if (testCodexInterruptAndDeferredCancellation() != 0) return 1;
    if (testCodexResumeFallbackAndItemCompletedText() != 0) return 1;
    if (testCodexFiveBucketClassification() != 0) return 1;
    if (testCodexReasoningNoticesCompactionRerouteAndTokenUsage() != 0) return 1;
    if (testCodexMultiItemSeparationShellStripAndFullReasoning() != 0) return 1;
    if (testChildProcessPipeRoundTrip() != 0) return 1;
    std::fprintf(stdout, "PASS test_codex_driver (handshake + coalescing + reverse decline + interrupt + resume fallback + 5-bucket + reasoning + notices + tokenUsage + child_process pipes)\n");
    return 0;
}
