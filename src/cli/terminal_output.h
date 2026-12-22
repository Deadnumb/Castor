#pragma once

#include "core/json/json_value.h"

#include <spdlog/fmt/fmt.h>

#include <string>
#include <string_view>

namespace castor::cli::terminal_output {

// Terminal records carry `id`; operation results carry `sessionId`. Both name the CLI handle.
inline std::string handleOf(const castor::json::JsonValue &value)
{
    const std::string sessionId = value.getString("sessionId");
    return sessionId.empty() ? value.getString("id") : sessionId;
}

inline void appendField(std::string &line, std::string_view key, const std::string &value)
{
    if (value.empty()) return;
    line += "  ";
    line += key;
    line += "=";
    line += value;
}

// `terminal list` reports `terminals`; the session-record array of the runtime's session listing is
// accepted as well, so the text view stays usable against a runtime without workspace records.
inline const castor::json::JsonValue *terminalsOf(const castor::json::JsonValue &result)
{
    if (result["terminals"].isArray()) return &result["terminals"];
    if (result["sessions"].isArray()) return &result["sessions"];
    return nullptr;
}

// One terminal per line with the handle first, so a script can capture it with a whitespace split.
inline void printRecordLine(const castor::json::JsonValue &record)
{
    std::string line = handleOf(record);
    appendField(line, "outcome", record.getString("outcome"));
    appendField(line, "status", record.getString("status"));
    appendField(line, "workspace", record.getString("workspaceId"));
    appendField(line, "slot", record.getString("slot"));
    appendField(line, "title", record.getString("title"));
    appendField(line, "cwd", record.getString("cwd"));
    fmt::print(stdout, "{}\n", line);
}

inline void printTail(const castor::json::JsonValue &value)
{
    for (const auto &line : value["tail"].asArray()) {
        fmt::print(stdout, "{}\n", line.asString());
    }
}

// Text rendering of a successful terminal result; `--json` prints the result verbatim instead.
inline void printTerminalResult(const std::string &command, const castor::json::JsonValue &result)
{
    if (command == "terminal list") {
        const auto *terminals = terminalsOf(result);
        if (terminals == nullptr || terminals->empty()) {
            fmt::print(stdout, "No terminals found.\n");
            return;
        }
        for (const auto &terminal : terminals->asArray()) printRecordLine(terminal);
        return;
    }
    if (command == "terminal create" || command == "terminal split" || command == "terminal rename") {
        printRecordLine(result);
        return;
    }
    if (command == "terminal show") {
        printRecordLine(result);
        printTail(result);
        return;
    }
    if (command == "terminal read") {
        printTail(result);
        return;
    }
    if (command == "terminal close") {
        std::string handles;
        for (const auto &handle : result["closed"].asArray()) {
            if (!handles.empty()) handles += ",";
            handles += handle.asString();
        }
        fmt::print(stdout, "closedCount={}  closed={}\n", result.getInt("closedCount", 0), handles);
        return;
    }

    std::string line = handleOf(result);
    if (command == "terminal wait") {
        appendField(line, "wakeReason", result.getString("wakeReason"));
        line += result.getBool("timedOut", false) ? "  timedOut=true" : "  timedOut=false";
        appendField(line, "status", result.getString("status"));
        if (result["exitCode"].isInt()) appendField(line, "exitCode", std::to_string(result.getInt("exitCode")));
    } else if (command == "terminal send") {
        line += result.getBool("accepted", false) ? "  accepted=true" : "  accepted=false";
        line += result.getBool("submitObserved", false) ? "  submitObserved=true" : "  submitObserved=false";
    } else if (command == "terminal switch") {
        line += result.getBool("navigated", false) ? "  navigated=true" : "  navigated=false";
    }
    fmt::print(stdout, "{}\n", line);
}

} // namespace castor::cli::terminal_output
