#include "core/json/json_value.h"
#include "platform/fs/platform_paths.h"
#include "runtime/drivers/acp_driver.h"
#include "runtime/drivers/session_scanner.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#define ACP_CHECK(cond)                                                        \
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

// Captures every JSON object line the driver writes to the agent's stdin.
auto makeSentCollector(std::vector<JsonValue> &sent)
{
    return [&sent](std::string_view line) {
        auto parsed = castor::json::parseJson(line);
        if (!parsed.ok || !parsed.value.isObject()) return false;
        sent.push_back(std::move(parsed.value));
        return true;
    };
}

std::string updateLine(const JsonValue &update)
{
    return jobj({
        {"method", "session/update"},
        {"params", jobj({{"sessionId", "ses-1"}, {"update", update}})},
    }).dump() + "\n";
}

int testAcpNewSessionStreamingToolsAndPermission()
{
    std::vector<JsonValue> sent;
    AcpDriver driver(makeSentCollector(sent));

    std::string sessionId;
    std::string model;
    std::vector<std::string> deltas;
    std::string reasoning;
    std::vector<AcpDriver::ToolCallEvent> tools;
    std::vector<AcpDriver::NoticeEvent> notices;
    std::string stopReason;
    std::string stopErr;
    int errors = 0;

    AcpDriver::Callbacks cbs;
    cbs.onSessionReady = [&](const std::string &sid, const std::string &m) {
        sessionId = sid;
        model = m;
    };
    cbs.onDelta = [&](const std::string &d) { deltas.push_back(d); };
    cbs.onReasoningDelta = [&](const std::string &d) { reasoning += d; };
    cbs.onToolCall = [&](const AcpDriver::ToolCallEvent &ev) { tools.push_back(ev); };
    cbs.onNotice = [&](const AcpDriver::NoticeEvent &ev) { notices.push_back(ev); };
    cbs.onTurnCompleted = [&](const std::string &s, const std::string &e) {
        stopReason = s;
        stopErr = e;
    };
    cbs.onError = [&](const std::string &) { ++errors; };
    driver.setCallbacks(std::move(cbs));

    driver.setApprovalPolicy("never");
    driver.sendPrompt(".", "", "Build the widget");
    ACP_CHECK(sent.size() == 1);
    ACP_CHECK(sent[0]["method"] == "initialize");
    ACP_CHECK(sent[0]["params"]["protocolVersion"] == 1);
    ACP_CHECK(sent[0]["params"]["clientInfo"]["name"] == "Castor");
    ACP_CHECK(sent[0]["params"]["clientCapabilities"]["fs"]["readTextFile"] == false);
    ACP_CHECK(sent[0].contains("id"));
    const int initId = sent[0]["id"].asInt();

    driver.feedOutputForTesting(jobj({
        {"id", initId},
        {"result", jobj({
            {"protocolVersion", 1},
            {"agentCapabilities", jobj({{"loadSession", true}})},
            {"models", jobj({{"currentModelId", "gemini-3-pro"}})},
        })},
    }).dump() + "\n");
    ACP_CHECK(sent.size() == 2);
    ACP_CHECK(sent[1]["method"] == "session/new");
    ACP_CHECK(sent[1]["params"]["cwd"] == ".");
    ACP_CHECK(sent[1]["params"]["mcpServers"].size() == 0);
    const int newId = sent[1]["id"].asInt();

    driver.feedOutputForTesting(jobj({
        {"id", newId},
        {"result", jobj({
            {"sessionId", "ses-1"},
            {"models", jobj({{"currentModelId", "gemini-3-pro"}})},
        })},
    }).dump() + "\n");
    ACP_CHECK(sessionId == "ses-1");
    ACP_CHECK(model == "gemini-3-pro");
    ACP_CHECK(driver.isSessionReady());
    ACP_CHECK(driver.nativeSessionId() == "ses-1");
    ACP_CHECK(sent.size() == 3);
    ACP_CHECK(sent[2]["method"] == "session/prompt");
    ACP_CHECK(sent[2]["params"]["sessionId"] == "ses-1");
    ACP_CHECK(sent[2]["params"]["prompt"][0]["type"] == "text");
    ACP_CHECK(sent[2]["params"]["prompt"][0]["text"] == "Build the widget");
    const int promptId = sent[2]["id"].asInt();

    std::string stream;
    stream += updateLine(jobj({
        {"sessionUpdate", "agent_thought_chunk"},
        {"content", jobj({{"type", "text"}, {"text", "thinking hard"}})},
    }));
    stream += updateLine(jobj({
        {"sessionUpdate", "agent_message_chunk"},
        {"content", jobj({{"type", "text"}, {"text", "Hello, "}})},
    }));
    stream += updateLine(jobj({
        {"sessionUpdate", "agent_message_chunk"},
        {"content", jobj({{"type", "text"}, {"text", "world!"}})},
    }));
    stream += updateLine(jobj({
        {"sessionUpdate", "tool_call"},
        {"toolCallId", "t1"},
        {"title", "Read config"},
        {"kind", "read"},
        {"status", "in_progress"},
        {"rawInput", jobj({{"path", "cfg.json"}})},
    }));
    stream += updateLine(jobj({
        {"sessionUpdate", "tool_call_update"},
        {"toolCallId", "t1"},
        {"status", "completed"},
        {"content", jarr({jobj({{"type", "text"}, {"text", "file body"}})})},
    }));
    stream += jobj({
        {"id", 77},
        {"method", "session/request_permission"},
        {"params", jobj({
            {"sessionId", "ses-1"},
            {"options", jarr({
                jobj({{"optionId", "opt-1"}, {"name", "Allow once"}, {"kind", "allow_once"}}),
                jobj({{"optionId", "opt-2"}, {"name", "Always allow"}, {"kind", "allow_always"}}),
            })},
            {"toolCall", jobj({{"toolCallId", "t1"}, {"title", "Read config"}})},
        })},
    }).dump() + "\n";
    stream += updateLine(jobj({
        {"sessionUpdate", "plan"},
        {"entries", jarr({
            jobj({{"content", "Step one"}, {"priority", "high"}, {"status", "completed"}}),
            jobj({{"content", "Step two"}, {"priority", "high"}, {"status", "in_progress"}}),
        })},
    }));
    stream += jobj({
        {"method", "current_mode_update"},
        {"params", jobj({{"sessionId", "ses-1"}, {"currentModeId", "code"}})},
    }).dump() + "\n";
    stream += jobj({
        {"id", promptId},
        {"result", jobj({{"stopReason", "end_turn"}})},
    }).dump() + "\n";
    driver.feedOutputForTesting(stream);

    ACP_CHECK(errors == 0);
    ACP_CHECK(notices.empty());
    ACP_CHECK(reasoning == "thinking hard");
    ACP_CHECK(deltas.size() == 1);
    ACP_CHECK(deltas[0] == "Hello, world!");
    ACP_CHECK(tools.size() == 3);
    ACP_CHECK(tools[0].id == "t1");
    ACP_CHECK(tools[0].kind == "file");
    ACP_CHECK(tools[0].status == "running");
    ACP_CHECK(tools[0].detail.find("cfg.json") != std::string::npos);
    ACP_CHECK(tools[1].id == "t1");
    ACP_CHECK(tools[1].status == "completed");
    ACP_CHECK(tools[1].output == "file body");
    ACP_CHECK(tools[2].kind == "plan");
    ACP_CHECK(tools[2].output.find("[x] Step one") != std::string::npos);
    ACP_CHECK(tools[2].output.find("[>] Step two") != std::string::npos);
    ACP_CHECK(stopReason == "end_turn");
    ACP_CHECK(stopErr.empty());

    // The reverse permission request was auto-approved with the first allow_always option.
    ACP_CHECK(sent.size() == 4);
    ACP_CHECK(sent[3]["id"] == 77);
    ACP_CHECK(sent[3]["result"]["outcome"]["outcome"] == "selected");
    ACP_CHECK(sent[3]["result"]["outcome"]["optionId"] == "opt-2");
    return 0;
}

int testAcpResumeLoadFallbackAndCapabilityGating()
{
    // Successful resume: session/load carries the exact native id and no session/new follows.
    {
        std::vector<JsonValue> sent;
        AcpDriver driver(makeSentCollector(sent));
        std::string sessionId;
        std::string stopReason;
        std::vector<std::string> noticeTexts;
        AcpDriver::Callbacks cbs;
        cbs.onSessionReady = [&](const std::string &sid, const std::string &) { sessionId = sid; };
        cbs.onNotice = [&](const AcpDriver::NoticeEvent &ev) { noticeTexts.push_back(ev.text); };
        cbs.onTurnCompleted = [&](const std::string &s, const std::string &) { stopReason = s; };
        driver.setCallbacks(std::move(cbs));

        driver.sendPrompt(".", "ses-old", "continue the work");
        const int initId = sent.back()["id"].asInt();
        driver.feedOutputForTesting(jobj({
            {"id", initId},
            {"result", jobj({{"agentCapabilities", jobj({{"loadSession", true}})}})},
        }).dump() + "\n");
        ACP_CHECK(sent.back()["method"] == "session/load");
        ACP_CHECK(sent.back()["params"]["sessionId"] == "ses-old");
        ACP_CHECK(sent.back()["params"]["cwd"] == ".");
        const int loadId = sent.back()["id"].asInt();

        driver.feedOutputForTesting(
            jobj({{"id", loadId}, {"result", JsonValue::object()}}).dump() + "\n");
        ACP_CHECK(sessionId == "ses-old");
        ACP_CHECK(driver.nativeSessionId() == "ses-old");
        ACP_CHECK(sent.back()["method"] == "session/prompt");
        ACP_CHECK(sent.back()["params"]["sessionId"] == "ses-old");
        const int promptId = sent.back()["id"].asInt();
        driver.feedOutputForTesting(
            jobj({{"id", promptId}, {"result", jobj({{"stopReason", "end_turn"}})}}).dump() + "\n");
        ACP_CHECK(stopReason == "end_turn");
        ACP_CHECK(noticeTexts.empty());
    }

    // Resume against an agent that lost the session: clean fallback to session/new
    // with a non-fatal warning notice.
    {
        std::vector<JsonValue> sent;
        AcpDriver driver(makeSentCollector(sent));
        std::string sessionId;
        std::vector<AcpDriver::NoticeEvent> notices;
        AcpDriver::Callbacks cbs;
        cbs.onSessionReady = [&](const std::string &sid, const std::string &) { sessionId = sid; };
        cbs.onNotice = [&](const AcpDriver::NoticeEvent &ev) { notices.push_back(ev); };
        driver.setCallbacks(std::move(cbs));

        driver.sendPrompt(".", "ses-gone", "resume again");
        const int initId = sent.back()["id"].asInt();
        driver.feedOutputForTesting(jobj({
            {"id", initId},
            {"result", jobj({{"agentCapabilities", jobj({{"loadSession", true}})}})},
        }).dump() + "\n");
        const int loadId = sent.back()["id"].asInt();
        driver.feedOutputForTesting(jobj({
            {"id", loadId},
            {"error", jobj({{"code", -32000}, {"message", "session not found"}})},
        }).dump() + "\n");

        ACP_CHECK(notices.size() == 1);
        ACP_CHECK(notices[0].severity == "warning");
        ACP_CHECK(notices[0].text.find("session not found") != std::string::npos);
        ACP_CHECK(sent.back()["method"] == "session/new");
        const int newId = sent.back()["id"].asInt();
        driver.feedOutputForTesting(jobj({
            {"id", newId},
            {"result", jobj({{"sessionId", "ses-fresh"}})},
        }).dump() + "\n");
        ACP_CHECK(sessionId == "ses-fresh");
        ACP_CHECK(sent.back()["method"] == "session/prompt");
        ACP_CHECK(sent.back()["params"]["sessionId"] == "ses-fresh");
    }

    // An agent without loadSession capability goes straight to session/new.
    {
        std::vector<JsonValue> sent;
        AcpDriver driver(makeSentCollector(sent));
        driver.sendPrompt(".", "ses-x", "plain new");
        const int initId = sent.back()["id"].asInt();
        driver.feedOutputForTesting(jobj({
            {"id", initId},
            {"result", jobj({{"agentCapabilities", jobj({{"loadSession", false}})}})},
        }).dump() + "\n");
        ACP_CHECK(sent.back()["method"] == "session/new");
        const int newId = sent.back()["id"].asInt();
        driver.feedOutputForTesting(jobj({
            {"id", newId},
            {"result", jobj({{"sessionId", "ses-y"}})},
        }).dump() + "\n");
        ACP_CHECK(sent.back()["method"] == "session/prompt");
    }
    return 0;
}

int testAcpCancelTurnNotification()
{
    std::vector<JsonValue> sent;
    AcpDriver driver(makeSentCollector(sent));
    std::string stopReason;
    AcpDriver::Callbacks cbs;
    cbs.onTurnCompleted = [&](const std::string &s, const std::string &) { stopReason = s; };
    driver.setCallbacks(std::move(cbs));

    driver.sendPrompt(".", "", "long running task");
    const int initId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(
        jobj({{"id", initId}, {"result", jobj({{"agentCapabilities", jobj({{"loadSession", true}})}})}}).dump() + "\n");
    const int openId = sent.back()["id"].asInt();
    driver.feedOutputForTesting(jobj({
        {"id", openId},
        {"result", jobj({{"sessionId", "ses-1"}})},
    }).dump() + "\n");
    ACP_CHECK(sent.back()["method"] == "session/prompt");
    const int promptId = sent.back()["id"].asInt();

    driver.cancelTurn();
    ACP_CHECK(sent.back()["method"] == "session/cancel");
    ACP_CHECK(!sent.back().contains("id"));
    ACP_CHECK(sent.back()["params"]["sessionId"] == "ses-1");

    // The agent acknowledges the cancellation through the prompt reply.
    driver.feedOutputForTesting(
        jobj({{"id", promptId}, {"result", jobj({{"stopReason", "cancelled"}})}}).dump() + "\n");
    ACP_CHECK(stopReason == "cancelled");

    // Cancelling without an active turn stays silent.
    const std::size_t sentBefore = sent.size();
    driver.cancelTurn();
    ACP_CHECK(sent.size() == sentBefore);
    return 0;
}

void writeLines(const std::filesystem::path &file, const std::vector<std::string> &lines)
{
    std::ofstream out(file, std::ios::binary);
    for (const auto &line : lines) {
        out << line << "\n";
    }
}

int testSessionScannerDiscoveryFilterAndResilience()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path base = fs::temp_directory_path(ec);
    ACP_CHECK(!ec);
    const fs::path root = base /
        ("castor_scanner_" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    struct TempGuard {
        fs::path root;
        ~TempGuard() { std::error_code c; fs::remove_all(root, c); }
    } guard{root};

    const fs::path codexDirA = root / "codex/sessions/2026/12/20";
    const fs::path claudeDir = root / "claude/projects/D--work--alpha";
    const fs::path codexDirB = root / "codex/sessions/2026/12/21";
    const fs::path codexDirC = root / "codex/sessions/2026/12/22";
    fs::create_directories(codexDirA, ec);
    fs::create_directories(claudeDir, ec);
    fs::create_directories(codexDirB, ec);
    fs::create_directories(codexDirC, ec);
    ACP_CHECK(!ec);

    writeLines(codexDirA / "rollout-a.jsonl", {
        jobj({
            {"type", "session_meta"},
            {"payload", jobj({
                {"id", "thr-aaa"},
                {"cwd", "D:\\work\\alpha"},
                {"model_provider", jobj({{"id", "openai"}, {"model", "gpt-5"}})},
            })},
        }).dump(),
        jobj({
            {"type", "event_msg"},
            {"payload", jobj({{"type", "user_message"}, {"message", "Fix the login bug\nright away"}})},
        }).dump(),
        jobj({
            {"type", "event_msg"},
            {"payload", jobj({{"type", "agent_message"}, {"message", "On it"}})},
        }).dump(),
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    writeLines(claudeDir / "11111111-2222-3333-4444-555555555555.jsonl", {
        jobj({
            {"type", "user"},
            {"sessionId", "sess-111"},
            {"cwd", "D:\\work\\alpha"},
            {"message", jobj({{"role", "user"}, {"content", "Explain the build"}})},
        }).dump(),
        jobj({
            {"type", "assistant"},
            {"sessionId", "sess-111"},
            {"message", jobj({
                {"role", "assistant"},
                {"model", "claude-opus-5"},
                {"content", jarr({jobj({{"type", "text"}, {"text", "Sure"}})})},
            })},
        }).dump(),
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    writeLines(codexDirB / "rollout-b.jsonl", {
        jobj({
            {"type", "session_meta"},
            {"payload", jobj({{"id", "thr-bbb"}, {"cwd", "D:/work/beta"}, {"model_provider", "openai-gpt5"}})},
        }).dump(),
        jobj({
            {"type", "response_item"},
            {"payload", jobj({
                {"role", "user"},
                {"content", jarr({jobj({{"type", "input_text"}, {"text", "Refactor the scanner"}})})},
            })},
        }).dump(),
        "not json at all",
        "{\"broken\": tru",
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    writeLines(codexDirC / "rollout-c.jsonl", {
        jobj({
            {"type", "session_meta"},
            {"payload", jobj({{"id", "thr-ccc"}, {"cwd", "D:\\work\\gamma"}})},
        }).dump(),
        "garbage bytes \x01\x02 here",
    });

    castor::runtime::ScanOptions opts;
    opts.codexRoot = root / "codex/sessions";
    opts.claudeRoot = root / "claude/projects";
    const auto sessions = castor::runtime::scanExternalSessions(opts);
    ACP_CHECK(sessions.size() == 4);
    ACP_CHECK(sessions[0].nativeId == "thr-ccc");
    ACP_CHECK(sessions[1].nativeId == "thr-bbb");
    ACP_CHECK(sessions[2].nativeId == "sess-111");
    ACP_CHECK(sessions[3].nativeId == "thr-aaa");
    ACP_CHECK(sessions[0].provider == "codex");
    ACP_CHECK(sessions[2].provider == "claude");
    ACP_CHECK(sessions[1].model == "openai-gpt5");
    ACP_CHECK(sessions[3].model == "gpt-5");
    ACP_CHECK(sessions[2].model == "claude-opus-5");
    ACP_CHECK(sessions[3].title == "Fix the login bug right away");
    ACP_CHECK(sessions[1].title == "Refactor the scanner");
    ACP_CHECK(sessions[2].title == "Explain the build");
    ACP_CHECK(sessions[0].title.empty());
    ACP_CHECK(sessions[0].messageCount >= 1);
    ACP_CHECK(sessions[3].cwd == "D:\\work\\alpha");
    ACP_CHECK(sessions[2].cwd == "D:\\work\\alpha");
    ACP_CHECK(sessions[0].updatedAtMs >= sessions[1].updatedAtMs);
    ACP_CHECK(sessions[1].updatedAtMs >= sessions[2].updatedAtMs);
    ACP_CHECK(sessions[2].updatedAtMs >= sessions[3].updatedAtMs);
    ACP_CHECK(!sessions[0].sourcePath.empty());

    // Project filter matches normalized paths regardless of separator style.
    opts.filterProjectPath = "D:/work/alpha";
    const auto filtered = castor::runtime::scanExternalSessions(opts);
    ACP_CHECK(filtered.size() == 2);
    ACP_CHECK(filtered[0].nativeId == "sess-111");
    ACP_CHECK(filtered[1].nativeId == "thr-aaa");
    if (!castor::platform::isPathCaseSensitive()) {
        opts.filterProjectPath = "d:\\WORK\\Alpha";
        const auto caseInsensitive = castor::runtime::scanExternalSessions(opts);
        ACP_CHECK(caseInsensitive.size() == 2);
    }

    opts.filterProjectPath.clear();
    opts.maxSessions = 1;
    const auto capped = castor::runtime::scanExternalSessions(opts);
    ACP_CHECK(capped.size() == 1);
    ACP_CHECK(capped[0].nativeId == "thr-ccc");

    castor::runtime::ScanOptions missing;
    missing.codexRoot = root / "does/not/exist";
    missing.claudeRoot = root / "also/missing";
    ACP_CHECK(castor::runtime::scanExternalSessions(missing).empty());
    return 0;
}

} // namespace

void runAcpAndScannerTests()
{
    if (testAcpNewSessionStreamingToolsAndPermission() != 0) return;
    if (testAcpResumeLoadFallbackAndCapabilityGating() != 0) return;
    if (testAcpCancelTurnNotification() != 0) return;
    if (testSessionScannerDiscoveryFilterAndResilience() != 0) return;
    std::fprintf(stdout,
                 "PASS test_acp_and_scanner (acp handshake + streaming + tools + permission + resume/load fallback + cancel + session scanner)\n");
}
