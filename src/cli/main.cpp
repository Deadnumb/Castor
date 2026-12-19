#include "platform/ipc/win_pipe_client.h"

#include <nlohmann/json.hpp>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr int kExitOk = 0;
constexpr int kExitError = 1;
constexpr int kExitInvalidArgs = 2;
constexpr int kExitTimeout = 124;

struct GlobalOptions {
    bool jsonOutput = false;
    bool showHelp = false;
    std::string instance = "default";
    std::string pipePath;
    std::string token;
};

void printUsage(FILE *stream)
{
    std::fputs(
        "Usage: castor-cli [global flags] <command> [args]\n"
        "\n"
        "Global flags:\n"
        "  --json                 Emit machine-readable JSON output\n"
        "  --instance <name>      Runtime instance name (default: default)\n"
        "  --pipe <path>          Explicit named pipe path\n"
        "  --token <hex>          Explicit capability token\n"
        "  -h, --help             Show this help message\n"
        "\n"
        "Commands:\n"
        "  spawn --prompt <text> [--mode attached|standalone] [--agent codex|claude] [--cwd <dir>]\n"
        "  send <task-id> <message>\n"
        "  wait <task-id...> [--timeout <seconds>]\n"
        "  status [task-id]\n"
        "  stop <task-id>\n"
        "  kill <task-id>\n"
        "  runtime-status\n"
        "  runtime-stop\n",
        stream);
}

void printError(bool jsonOutput,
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
        if (rpcCode != 0) {
            obj["code"] = rpcCode;
        }
        std::fprintf(stderr, "%s\n", obj.dump().c_str());
    } else if (!errorCode.empty()) {
        std::fprintf(stderr, "error [%.*s]: %.*s\n",
                     static_cast<int>(errorCode.size()), errorCode.data(),
                     static_cast<int>(message.size()), message.data());
    } else {
        std::fprintf(stderr, "error: %.*s\n",
                     static_cast<int>(message.size()), message.data());
    }
}

void printTaskSummary(const nlohmann::json &task)
{
    const std::string taskId = task.value("taskId", "");
    const std::string state = task.value("state", "");
    const std::string mode = task.value("mode", "");
    const std::string agent = task.value("agentType", "");
    const int depth = task.value("depth", 0);
    const std::string summary = task.value("resultSummary", "");
    const std::string err = task.value("errorMessage", "");
    std::fprintf(stdout, "%s  state=%s  mode=%s  agent=%s  depth=%d",
                 taskId.c_str(), state.c_str(), mode.c_str(), agent.c_str(), depth);
    if (!summary.empty()) {
        std::fprintf(stdout, "  summary=%s", summary.c_str());
    } else if (!err.empty()) {
        std::fprintf(stdout, "  detail=%s", err.c_str());
    }
    std::fputc('\n', stdout);
}

bool parseNonNegativeUint32(const std::string &raw, std::uint32_t &out)
{
    if (raw.empty() || raw[0] == '-') return false;
    errno = 0;
    char *endPtr = nullptr;
    const unsigned long long val = std::strtoull(raw.c_str(), &endPtr, 10);
    if (errno != 0 || !endPtr || *endPtr != '\0' ||
        val > static_cast<unsigned long long>(std::numeric_limits<std::uint32_t>::max())) {
        return false;
    }
    out = static_cast<std::uint32_t>(val);
    return true;
}

bool consumeFlagValue(const std::vector<std::string> &args,
                      std::size_t &idx,
                      std::string &out,
                      std::string_view flagName,
                      std::string &errOut)
{
    if (idx + 1 >= args.size()) {
        errOut = std::string("Missing value for flag ") + std::string(flagName);
        return false;
    }
    out = args[++idx];
    return true;
}

bool extractGlobalFlags(int argc,
                        char *argv[],
                        GlobalOptions &opts,
                        std::string &command,
                        std::vector<std::string> &cmdArgs,
                        std::string &errOut)
{
    bool afterDoubleDash = false;
    std::vector<std::string> positionals;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (!afterDoubleDash) {
            if (arg == "--") {
                afterDoubleDash = true;
                continue;
            }
            if (arg == "--json") {
                opts.jsonOutput = true;
                continue;
            }
            if (arg == "-h" || arg == "--help") {
                opts.showHelp = true;
                continue;
            }
            if (arg == "--instance") {
                if (i + 1 >= argc) {
                    errOut = "Missing value for flag --instance";
                    return false;
                }
                opts.instance = argv[++i];
                continue;
            }
            if (arg == "--pipe") {
                if (i + 1 >= argc) {
                    errOut = "Missing value for flag --pipe";
                    return false;
                }
                opts.pipePath = argv[++i];
                continue;
            }
            if (arg == "--token") {
                if (i + 1 >= argc) {
                    errOut = "Missing value for flag --token";
                    return false;
                }
                opts.token = argv[++i];
                continue;
            }
        }
        positionals.push_back(arg);
    }

    if (opts.showHelp && positionals.empty()) {
        return true;
    }
    if (positionals.empty()) {
        errOut = "Missing command";
        return false;
    }
    command = positionals.front();
    cmdArgs.assign(positionals.begin() + 1, positionals.end());
    return true;
}

bool buildCommandRequest(const std::string &command,
                         const std::vector<std::string> &args,
                         std::string &methodOut,
                         nlohmann::json &paramsOut,
                         bool &isWaitOut,
                         std::uint32_t &rpcTimeoutMsOut,
                         std::string &errOut)
{
    isWaitOut = false;
    rpcTimeoutMsOut = 30000;
    paramsOut = nlohmann::json::object();

    if (command == "spawn") {
        std::string prompt;
        std::string mode = "attached";
        std::string agent = "codex";
        std::string cwd;
        for (std::size_t i = 0; i < args.size(); ++i) {
            const std::string &a = args[i];
            if (a == "--prompt") {
                if (!consumeFlagValue(args, i, prompt, "--prompt", errOut)) return false;
            } else if (a == "--mode") {
                if (!consumeFlagValue(args, i, mode, "--mode", errOut)) return false;
            } else if (a == "--agent") {
                if (!consumeFlagValue(args, i, agent, "--agent", errOut)) return false;
            } else if (a == "--cwd") {
                if (!consumeFlagValue(args, i, cwd, "--cwd", errOut)) return false;
            } else {
                errOut = "Unknown argument for spawn: " + a;
                return false;
            }
        }
        if (prompt.empty()) {
            errOut = "spawn requires --prompt <text>";
            return false;
        }
        if (mode != "attached" && mode != "standalone") {
            errOut = "Invalid --mode value; expected 'attached' or 'standalone'";
            return false;
        }
        if (agent != "codex" && agent != "claude") {
            errOut = "Invalid --agent value; expected 'codex' or 'claude'";
            return false;
        }
        methodOut = "orch.spawn";
        paramsOut = {
            {"prompt", prompt},
            {"mode", mode},
            {"agentType", agent},
        };
        if (!cwd.empty()) {
            paramsOut["cwd"] = cwd;
        }
        return true;
    }

    if (command == "send") {
        if (args.size() != 2 || args[0].empty() || args[1].empty()) {
            errOut = "send requires <task-id> <message>";
            return false;
        }
        methodOut = "orch.send";
        paramsOut = {{"taskId", args[0]}, {"message", args[1]}};
        return true;
    }

    if (command == "wait") {
        std::vector<std::string> taskIds;
        std::uint32_t timeoutSec = 0;
        bool hasTimeout = false;
        for (std::size_t i = 0; i < args.size(); ++i) {
            const std::string &a = args[i];
            if (a == "--timeout") {
                std::string raw;
                if (!consumeFlagValue(args, i, raw, "--timeout", errOut)) return false;
                if (!parseNonNegativeUint32(raw, timeoutSec)) {
                    errOut = "Invalid --timeout value; expected non-negative integer seconds";
                    return false;
                }
                hasTimeout = true;
            } else if (!a.empty() && a[0] == '-') {
                errOut = "Unknown flag for wait: " + a;
                return false;
            } else {
                taskIds.push_back(a);
            }
        }
        if (taskIds.empty()) {
            errOut = "wait requires at least one <task-id>";
            return false;
        }
        std::uint32_t waitMs = 0;
        if (hasTimeout && timeoutSec > 0) {
            constexpr std::uint32_t kMaxWaitSec = std::numeric_limits<std::uint32_t>::max() / 1000u - 10u;
            if (timeoutSec > kMaxWaitSec) {
                errOut = "Value for --timeout is out of range";
                return false;
            }
            waitMs = timeoutSec * 1000u;
            // Allow the runtime to return a structured timeout payload before the pipe deadline hits.
            rpcTimeoutMsOut = waitMs + 5000u;
        } else {
            rpcTimeoutMsOut = 0;
        }
        methodOut = "orch.wait";
        paramsOut = {{"taskIds", taskIds}, {"timeoutMs", waitMs}};
        isWaitOut = true;
        return true;
    }

    if (command == "status") {
        if (args.size() > 1) {
            errOut = "status accepts at most one [task-id]";
            return false;
        }
        methodOut = "orch.status";
        if (args.size() == 1) {
            paramsOut["taskId"] = args[0];
        }
        return true;
    }

    if (command == "stop") {
        if (args.size() != 1 || args[0].empty()) {
            errOut = "stop requires <task-id>";
            return false;
        }
        methodOut = "orch.stop";
        paramsOut = {{"taskId", args[0]}};
        return true;
    }

    if (command == "kill") {
        if (args.size() != 1 || args[0].empty()) {
            errOut = "kill requires <task-id>";
            return false;
        }
        methodOut = "orch.kill";
        paramsOut = {{"taskId", args[0]}};
        return true;
    }

    if (command == "runtime-status") {
        if (!args.empty()) {
            errOut = "runtime-status does not accept arguments";
            return false;
        }
        methodOut = "runtime.status";
        return true;
    }

    if (command == "runtime-stop") {
        if (!args.empty()) {
            errOut = "runtime-stop does not accept arguments";
            return false;
        }
        methodOut = "runtime.stop";
        return true;
    }

    errOut = "Unknown command: " + command;
    return false;
}

void printSuccessOutput(const std::string &command,
                        bool jsonOutput,
                        const nlohmann::json &result)
{
    if (jsonOutput) {
        std::fprintf(stdout, "%s\n", result.dump().c_str());
        return;
    }

    if (command == "spawn" || command == "send" || command == "stop" || command == "kill") {
        if (result.contains("task") && result["task"].is_object()) {
            printTaskSummary(result["task"]);
            return;
        }
    } else if (command == "status") {
        if (result.contains("tasks") && result["tasks"].is_array()) {
            if (result["tasks"].empty()) {
                std::fputs("No tasks found.\n", stdout);
                return;
            }
            for (const auto &t : result["tasks"]) {
                printTaskSummary(t);
            }
            return;
        }
    } else if (command == "wait") {
        const std::string reason = result.value("wakeReason", "");
        std::fprintf(stdout, "wakeReason=%s timedOut=%s\n",
                     reason.c_str(), result.value("timedOut", false) ? "true" : "false");
        if (result.contains("tasks") && result["tasks"].is_array()) {
            for (const auto &t : result["tasks"]) {
                printTaskSummary(t);
            }
        }
        return;
    }

    std::fprintf(stdout, "%s\n", result.dump().c_str());
}

} // namespace

int main(int argc, char *argv[])
{
    GlobalOptions opts;
    std::string command;
    std::vector<std::string> cmdArgs;
    std::string parseErr;

    if (!extractGlobalFlags(argc, argv, opts, command, cmdArgs, parseErr)) {
        printError(opts.jsonOutput, "ERR_INVALID_ARGS", parseErr);
        return kExitInvalidArgs;
    }
    if (opts.showHelp) {
        printUsage(stdout);
        return kExitOk;
    }

    std::string method;
    nlohmann::json params;
    bool isWait = false;
    std::uint32_t rpcTimeoutMs = 30000;
    if (!buildCommandRequest(command, cmdArgs, method, params, isWait, rpcTimeoutMs, parseErr)) {
        printError(opts.jsonOutput, "ERR_INVALID_ARGS", parseErr);
        return kExitInvalidArgs;
    }

    castor::ipc::PipeEndpointConfig overrides;
    overrides.instance = opts.instance;
    overrides.pipePath = opts.pipePath;
    overrides.token = opts.token;
    const auto cfg = castor::ipc::resolveEndpointConfig(overrides);

    castor::ipc::WinPipeClient client(cfg);
    std::string connErr;
    if (!client.connect(connErr)) {
        printError(opts.jsonOutput, "ERR_CONNECT_FAILED", connErr);
        return kExitError;
    }
    if (!client.hello("castor-cli", connErr)) {
        printError(opts.jsonOutput, "ERR_HANDSHAKE_FAILED", connErr);
        return kExitError;
    }

    const auto reply = client.rpcCall(method, params, rpcTimeoutMs);
    if (!reply.ok) {
        if (isWait && reply.timedOut) {
            if (opts.jsonOutput) {
                const nlohmann::json timeoutPayload = {
                    {"timedOut", true},
                    {"wakeReason", "timeout"},
                    {"tasks", nlohmann::json::array()},
                };
                std::fprintf(stdout, "%s\n", timeoutPayload.dump().c_str());
            } else {
                std::fputs("wait timed out\n", stderr);
            }
            return kExitTimeout;
        }
        printError(opts.jsonOutput, reply.errorCodeStr, reply.errorMessage, reply.errorCode);
        return kExitError;
    }

    printSuccessOutput(command, opts.jsonOutput, reply.result);
    if (isWait && reply.result.value("timedOut", false)) {
        return kExitTimeout;
    }
    return kExitOk;
}
