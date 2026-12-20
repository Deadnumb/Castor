#include "platform/process/child_process.h"
#include "runtime/drivers/codex_driver.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#define CODEX_CHECK(cond)                                                      \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                          \
        }                                                                      \
    } while (0)

namespace {

int testCodexHandshakeCoalescingAndReverseDecline()
{
    std::vector<nlohmann::json> sent;
    CodexDriver driver([&](std::string_view line) {
        auto doc = nlohmann::json::parse(line, nullptr, false);
        if (!doc.is_object()) return false;
        sent.push_back(std::move(doc));
        return true;
    });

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
    const int initId = sent[0]["id"].get<int>();

    driver.feedOutputForTesting(
        nlohmann::json{{"id", initId}, {"result", nlohmann::json::object()}}.dump() + "\n");
    CODEX_CHECK(driver.isReady());
    CODEX_CHECK(sent.size() == 3);
    CODEX_CHECK(sent[1]["method"] == "initialized");
    CODEX_CHECK(sent[2]["method"] == "thread/start");
    const int threadIdReq = sent[2]["id"].get<int>();

    driver.feedOutputForTesting(
        nlohmann::json{
            {"id", threadIdReq},
            {"result", {{"thread", {{"id", "thr-abc123"}}}, {"model", "gpt-5-codex"}}},
        }.dump() + "\n");
    CODEX_CHECK(openedThread == "thr-abc123");
    CODEX_CHECK(openedModel == "gpt-5-codex");
    CODEX_CHECK(sent.size() == 4);
    CODEX_CHECK(sent[3]["method"] == "turn/start");
    const int turnReqId = sent[3]["id"].get<int>();

    // Deliver turn/start reply, turn/started, three consecutive deltas in one chunk,
    // a server-initiated approval request, and turn/completed.
    std::string stream;
    stream += nlohmann::json{{"id", turnReqId}, {"result", {{"turn", {{"id", "turn-1"}}}}}}.dump() + "\n";
    stream += nlohmann::json{{"method", "turn/started"}, {"params", {{"turn", {{"id", "turn-1"}}}}}}.dump() + "\n";
    stream += nlohmann::json{{"method", "item/agentMessage/delta"}, {"params", {{"turnId", "turn-1"}, {"delta", "Hello, "}}}}.dump() + "\n";
    stream += nlohmann::json{{"method", "item/agentMessage/delta"}, {"params", {{"turnId", "turn-1"}, {"delta", "Castor "}}}}.dump() + "\n";
    stream += nlohmann::json{{"method", "item/agentMessage/delta"}, {"params", {{"turnId", "turn-1"}, {"delta", "C++20!"}}}}.dump() + "\n";
    stream += nlohmann::json{{"id", 99}, {"method", "item/commandExecution/requestApproval"}, {"params", {{"command", "rm -rf /"}}}}.dump() + "\n";
    stream += nlohmann::json{{"method", "turn/completed"}, {"params", {{"turn", {{"id", "turn-1"}, {"status", "completed"}}}}}}.dump() + "\n";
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
    std::vector<nlohmann::json> sent;
    CodexDriver driver([&](std::string_view line) {
        auto doc = nlohmann::json::parse(line, nullptr, false);
        if (!doc.is_object()) return false;
        sent.push_back(std::move(doc));
        return true;
    });

    std::vector<std::string> deltas;
    int completions = 0;
    driver.onDeltaReceived = [&](const std::string &d) { deltas.push_back(d); };
    driver.onTurnCompleted = [&](const std::string &, const std::string &) { ++completions; };

    driver.sendPrompt(".", "", "First prompt");
    const int initId = sent.back()["id"].get<int>();
    driver.feedOutputForTesting(
        nlohmann::json{{"id", initId}, {"result", nlohmann::json::object()}}.dump() + "\n");
    const int threadReqId = sent.back()["id"].get<int>();
    driver.feedOutputForTesting(
        nlohmann::json{{"id", threadReqId}, {"result", {{"thread", {{"id", "thr-int"}}}}}}.dump() + "\n");
    const int turn1ReqId = sent.back()["id"].get<int>();

    driver.feedOutputForTesting(
        nlohmann::json{{"id", turn1ReqId}, {"result", {{"turn", {{"id", "turn-1"}}}}}}.dump() + "\n");

    driver.interruptTurn();
    CODEX_CHECK(sent.back()["method"] == "turn/interrupt");
    CODEX_CHECK(sent.back()["params"]["threadId"] == "thr-int");
    CODEX_CHECK(sent.back()["params"]["turnId"] == "turn-1");

    // Trailing frames belonging to interrupted turn-1 must be dropped.
    driver.feedOutputForTesting(
        nlohmann::json{{"method", "item/agentMessage/delta"}, {"params", {{"turnId", "turn-1"}, {"delta", "stale"}}}}.dump() + "\n" +
        nlohmann::json{{"method", "turn/completed"}, {"params", {{"turn", {{"id", "turn-1"}, {"status", "interrupted"}}}}}}.dump() + "\n");
    CODEX_CHECK(deltas.empty());
    CODEX_CHECK(completions == 0);

    // Deferred interrupt: interrupt before turn/start reply arrives.
    driver.sendPrompt(".", "thr-int", "Second prompt");
    CODEX_CHECK(sent.back()["method"] == "turn/start");
    const int turn2ReqId = sent.back()["id"].get<int>();
    driver.interruptTurn();
    driver.feedOutputForTesting(
        nlohmann::json{{"id", turn2ReqId}, {"result", {{"turn", {{"id", "turn-2"}}}}}}.dump() + "\n");
    CODEX_CHECK(sent.back()["method"] == "turn/interrupt");
    CODEX_CHECK(sent.back()["params"]["turnId"] == "turn-2");

    // Third turn runs cleanly after prior cancellations.
    driver.sendPrompt(".", "thr-int", "Third prompt");
    const int turn3ReqId = sent.back()["id"].get<int>();
    driver.feedOutputForTesting(
        nlohmann::json{{"id", turn3ReqId}, {"result", {{"turn", {{"id", "turn-3"}}}}}}.dump() + "\n" +
        nlohmann::json{{"method", "item/agentMessage/delta"}, {"params", {{"turnId", "turn-3"}, {"delta", "fresh"}}}}.dump() + "\n" +
        nlohmann::json{{"method", "turn/completed"}, {"params", {{"turn", {{"id", "turn-3"}, {"status", "completed"}}}}}}.dump() + "\n");
    CODEX_CHECK(deltas.size() == 1 && deltas[0] == "fresh");
    CODEX_CHECK(completions == 1);
    return 0;
}

int testCodexResumeFallbackAndItemCompletedText()
{
    std::vector<nlohmann::json> sent;
    CodexDriver driver([&](std::string_view line) {
        auto doc = nlohmann::json::parse(line, nullptr, false);
        if (!doc.is_object()) return false;
        sent.push_back(std::move(doc));
        return true;
    });

    std::string finalDelta;
    std::string failedStatus;
    std::string failedErr;
    driver.onDeltaReceived = [&](const std::string &d) { finalDelta += d; };
    driver.onTurnCompleted = [&](const std::string &s, const std::string &e) {
        failedStatus = s;
        failedErr = e;
    };

    driver.sendPrompt(".", "missing-thread", "Resume test");
    const int initId = sent.back()["id"].get<int>();
    driver.feedOutputForTesting(
        nlohmann::json{{"id", initId}, {"result", nlohmann::json::object()}}.dump() + "\n");
    CODEX_CHECK(sent.back()["method"] == "thread/resume");
    const int resumeReqId = sent.back()["id"].get<int>();

    // Resume fails -> falls back to thread/start.
    driver.feedOutputForTesting(
        nlohmann::json{{"id", resumeReqId}, {"error", {{"message", "rollout missing"}}}}.dump() + "\n");
    CODEX_CHECK(sent.back()["method"] == "thread/start");
    const int startReqId = sent.back()["id"].get<int>();
    driver.feedOutputForTesting(
        nlohmann::json{{"id", startReqId}, {"result", {{"thread", {{"id", "thr-fresh"}}}}}}.dump() + "\n");
    CODEX_CHECK(sent.back()["method"] == "turn/start");

    driver.feedOutputForTesting(
        nlohmann::json{
            {"method", "item/completed"},
            {"params", {
                {"turnId", "turn-f"},
                {"item", {{"type", "agentMessage"}, {"content", nlohmann::json::array({{{"text", "Final answer"}}})}}}
            }}
        }.dump() + "\n" +
        nlohmann::json{
            {"method", "turn/completed"},
            {"params", {{"turn", {{"id", "turn-f"}, {"status", "failed"}, {"error", {{"message", "rate limited"}}}}}}}
        }.dump() + "\n");

    CODEX_CHECK(finalDelta == "Final answer");
    CODEX_CHECK(failedStatus == "failed");
    CODEX_CHECK(failedErr == "rate limited");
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
    if (testChildProcessPipeRoundTrip() != 0) return 1;
    std::fprintf(stdout, "PASS test_codex_driver (handshake + coalescing + reverse decline + interrupt + resume fallback + child_process pipes)\n");
    return 0;
}
