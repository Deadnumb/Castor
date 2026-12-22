#pragma once

#include "cli/terminal_output.h"
#include "core/json/json_value.h"
#include "platform/process/process_info.h"

#include <spdlog/fmt/fmt.h>
#include <spdlog/fmt/bundled/color.h>

#include <cstdio>
#include <string>
#include <string_view>

namespace castor::cli {

inline void printError(bool jsonOutput,
                       std::string_view errorCode,
                       std::string_view message,
                       int rpcCode = 0)
{
    if (jsonOutput) {
        auto obj = castor::json::JsonValue::object({
            {"ok", false},
            {"errorCode", errorCode},
            {"message", message},
        });
        if (rpcCode != 0) obj["code"] = rpcCode;
        fmt::print(stderr, "{}\n", obj.dump());
        return;
    }
    const std::string tag = errorCode.empty() ? "error" : fmt::format("error [{}]", errorCode);
    if (castor::platform::isStreamTty(true)) {
        fmt::print(stderr, "{}: {}\n", fmt::styled(tag, fmt::fg(fmt::color::indian_red)), message);
    } else {
        fmt::print(stderr, "{}: {}\n", tag, message);
    }
}

inline void printTaskSummary(const castor::json::JsonValue &task)
{
    const std::string taskId = task.getString("taskId");
    const std::string state = task.getString("state");
    const std::string mode = task.getString("mode");
    const std::string agent = task.getString("agentType");
    const int depth = task.getInt("depth", 0);
    const std::string summary = task.getString("resultSummary");
    const std::string err = task.getString("errorMessage");

    std::string stateText = state;
    if (castor::platform::isStreamTty(false)) {
        fmt::color c = fmt::color::silver;
        if (state == "completed") c = fmt::color::medium_sea_green;
        else if (state == "failed") c = fmt::color::indian_red;
        else if (state == "waiting_input") c = fmt::color::gold;
        else if (state == "running") c = fmt::color::cornflower_blue;
        stateText = fmt::format("{}", fmt::styled(state, fmt::fg(c)));
    }
    fmt::print(stdout, "{}  state={}  mode={}  agent={}  depth={}", taskId, stateText, mode, agent, depth);
    if (!summary.empty()) {
        fmt::print(stdout, "  summary={}", summary);
    } else if (!err.empty()) {
        fmt::print(stdout, "  detail={}", err);
    }
    fmt::print(stdout, "\n");
}

inline void printSuccessOutput(const std::string &command, bool jsonOutput, const castor::json::JsonValue &result)
{
    if (jsonOutput) {
        fmt::print(stdout, "{}\n", result.dump());
        return;
    }
    if (command.rfind("terminal ", 0) == 0) {
        terminal_output::printTerminalResult(command, result);
        return;
    }
    if ((command == "spawn" || command == "send" || command == "stop" || command == "kill") &&
        result["task"].isObject()) {
        printTaskSummary(result["task"]);
        return;
    }
    if (command == "status" && result["tasks"].isArray()) {
        if (result["tasks"].empty()) {
            fmt::print(stdout, "No tasks found.\n");
            return;
        }
        for (const auto &t : result["tasks"].asArray()) printTaskSummary(t);
        return;
    }
    if (command == "wait") {
        fmt::print(stdout, "wakeReason={} timedOut={}\n",
                   result.getString("wakeReason"), result.getBool("timedOut", false) ? "true" : "false");
        for (const auto &t : result["tasks"].asArray()) printTaskSummary(t);
        return;
    }
    fmt::print(stdout, "{}\n", result.dump());
}

// Reports a deadline that elapsed before the runtime answered a wait. The JSON shape mirrors the
// result of a runtime-reported timeout, with only the members the CLI can vouch for.
inline void printWaitTimeout(const std::string &command, const std::string &handle, bool jsonOutput)
{
    if (!jsonOutput) {
        fmt::print(stderr, "wait timed out\n");
        return;
    }
    auto obj = castor::json::JsonValue::object({{"timedOut", true}, {"wakeReason", "timeout"}});
    if (command == "wait") obj["tasks"] = castor::json::JsonValue::array();
    if (!handle.empty()) obj["sessionId"] = handle;
    fmt::print(stdout, "{}\n", obj.dump());
}

} // namespace castor::cli
