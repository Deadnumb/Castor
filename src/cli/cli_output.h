#pragma once

#include <nlohmann/json.hpp>
#include <spdlog/fmt/fmt.h>
#include <spdlog/fmt/bundled/color.h>

#include <cstdio>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace castor::cli {

inline bool isTty(FILE *stream) noexcept
{
#ifdef _WIN32
    return _isatty(_fileno(stream)) != 0;
#else
    return isatty(fileno(stream)) != 0;
#endif
}

inline void printError(bool jsonOutput,
                       std::string_view errorCode,
                       std::string_view message,
                       int rpcCode = 0)
{
    if (jsonOutput) {
        nlohmann::json obj = {
            {"ok", false},
            {"errorCode", std::string(errorCode)},
            {"message", std::string(message)},
        };
        if (rpcCode != 0) obj["code"] = rpcCode;
        fmt::print(stderr, "{}\n", obj.dump());
        return;
    }
    const std::string tag = errorCode.empty() ? "error" : fmt::format("error [{}]", errorCode);
    if (isTty(stderr)) {
        fmt::print(stderr, "{}: {}\n", fmt::styled(tag, fmt::fg(fmt::color::indian_red)), message);
    } else {
        fmt::print(stderr, "{}: {}\n", tag, message);
    }
}

inline void printTaskSummary(const nlohmann::json &task)
{
    const std::string taskId = task.value("taskId", "");
    const std::string state = task.value("state", "");
    const std::string mode = task.value("mode", "");
    const std::string agent = task.value("agentType", "");
    const int depth = task.value("depth", 0);
    const std::string summary = task.value("resultSummary", "");
    const std::string err = task.value("errorMessage", "");

    std::string stateText = state;
    if (isTty(stdout)) {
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

inline void printSuccessOutput(const std::string &command, bool jsonOutput, const nlohmann::json &result)
{
    if (jsonOutput) {
        fmt::print(stdout, "{}\n", result.dump());
        return;
    }
    if ((command == "spawn" || command == "send" || command == "stop" || command == "kill") &&
        result.contains("task") && result["task"].is_object()) {
        printTaskSummary(result["task"]);
        return;
    }
    if (command == "status" && result.contains("tasks") && result["tasks"].is_array()) {
        if (result["tasks"].empty()) {
            fmt::print(stdout, "No tasks found.\n");
            return;
        }
        for (const auto &t : result["tasks"]) printTaskSummary(t);
        return;
    }
    if (command == "wait") {
        fmt::print(stdout, "wakeReason={} timedOut={}\n",
                   result.value("wakeReason", ""), result.value("timedOut", false) ? "true" : "false");
        if (result.contains("tasks") && result["tasks"].is_array()) {
            for (const auto &t : result["tasks"]) printTaskSummary(t);
        }
        return;
    }
    fmt::print(stdout, "{}\n", result.dump());
}

} // namespace castor::cli
