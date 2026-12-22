#include "cli/cli_output.h"
#include "platform/ipc/local_ipc.h"

#include <CLI/CLI.hpp>
#include <spdlog/fmt/fmt.h>

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace {

constexpr int kExitOk = 0;
constexpr int kExitError = 1;
constexpr int kExitInvalidArgs = 2;
constexpr int kExitTimeout = 124;

struct GlobalOptions {
    bool jsonOutput = false;
    std::string instance = "default";
    std::string pipePath;
    std::string token;
};

struct RpcPlan {
    std::string command;
    std::string method;
    castor::json::JsonValue params = castor::json::JsonValue::object();
    bool isWait = false;
    std::uint32_t rpcTimeoutMs = 30000;
};

} // namespace

int main(int argc, char *argv[])
{
    GlobalOptions opts;
    RpcPlan plan;

    CLI::App app{"Castor native orchestration and runtime CLI", "castor-cli"};
    app.require_subcommand(1);
    auto *jsonFlag = app.add_flag("--json", opts.jsonOutput, "Emit machine-readable JSON output");
    app.add_option("--instance", opts.instance, "Runtime instance name")->default_val("default");
    app.add_option("--pipe", opts.pipePath, "Explicit named pipe path");
    app.add_option("--token", opts.token, "Explicit capability token");

    const auto nonEmpty = CLI::Validator(
        [](std::string &s) { return s.empty() ? "value must not be empty" : ""; }, "NONEMPTY");

    std::string spawnPrompt, spawnMode = "attached", spawnAgent = "codex", spawnCwd;
    auto *subSpawn = app.add_subcommand("spawn", "Spawn an orchestrated worker task")->fallthrough();
    subSpawn->add_option("--prompt", spawnPrompt, "Task prompt")->required()->check(nonEmpty);
    subSpawn->add_option("--mode", spawnMode, "Execution mode")->default_val("attached")
        ->check(CLI::IsMember({"attached", "standalone"}));
    subSpawn->add_option("--agent", spawnAgent, "Agent type")->default_val("codex")
        ->check(CLI::IsMember({"codex", "claude"}));
    subSpawn->add_option("--cwd", spawnCwd, "Working directory");
    subSpawn->callback([&]() {
        plan.command = "spawn";
        plan.method = "orch.spawn";
        plan.params = castor::json::JsonValue::object({{"prompt", spawnPrompt}, {"mode", spawnMode}, {"agentType", spawnAgent}});
        if (!spawnCwd.empty()) plan.params["cwd"] = spawnCwd;
    });

    std::string sendTaskId, sendMessage;
    auto *subSend = app.add_subcommand("send", "Send a follow-up message to a task")->fallthrough();
    subSend->add_option("task-id", sendTaskId, "Target task ID")->required()->check(nonEmpty);
    subSend->add_option("message", sendMessage, "Message text")->required()->check(nonEmpty);
    subSend->callback([&]() {
        plan.command = "send";
        plan.method = "orch.send";
        plan.params = castor::json::JsonValue::object({{"taskId", sendTaskId}, {"message", sendMessage}});
    });

    constexpr std::uint32_t kMaxWaitSec = std::numeric_limits<std::uint32_t>::max() / 1000u - 10u;
    std::vector<std::string> waitTaskIds;
    std::uint32_t waitTimeoutSec = 0;
    auto *subWait = app.add_subcommand("wait", "Wait for one or more tasks to settle")->fallthrough();
    subWait->add_option("task-ids", waitTaskIds, "Task IDs to wait on")->required()->check(nonEmpty);
    auto *timeoutOpt = subWait->add_option("--timeout", waitTimeoutSec, "Timeout in seconds")
        ->check(CLI::Range(0u, kMaxWaitSec));
    subWait->callback([&]() {
        const std::uint32_t waitMs = (timeoutOpt->count() > 0 && waitTimeoutSec > 0) ? waitTimeoutSec * 1000u : 0u;
        plan.command = "wait";
        plan.method = "orch.wait";
        plan.params = castor::json::JsonValue::object(
            {{"taskIds", castor::json::JsonValue::arrayFrom(waitTaskIds)}, {"timeoutMs", waitMs}});
        plan.isWait = true;
        plan.rpcTimeoutMs = (waitMs > 0) ? (waitMs + 5000u) : 0u;
    });

    std::string statusTaskId;
    auto *subStatus = app.add_subcommand("status", "Query task status")->fallthrough();
    subStatus->add_option("task-id", statusTaskId, "Optional task ID");
    subStatus->callback([&]() {
        plan.command = "status";
        plan.method = "orch.status";
        if (!statusTaskId.empty()) plan.params["taskId"] = statusTaskId;
    });

    std::string stopTaskId, killTaskId;
    auto *subStop = app.add_subcommand("stop", "Gracefully stop a task")->fallthrough();
    subStop->add_option("task-id", stopTaskId, "Target task ID")->required()->check(nonEmpty);
    subStop->callback([&]() { plan.command = "stop"; plan.method = "orch.stop"; plan.params = castor::json::JsonValue::object({{"taskId", stopTaskId}}); });

    auto *subKill = app.add_subcommand("kill", "Forcefully terminate a task")->fallthrough();
    subKill->add_option("task-id", killTaskId, "Target task ID")->required()->check(nonEmpty);
    subKill->callback([&]() { plan.command = "kill"; plan.method = "orch.kill"; plan.params = castor::json::JsonValue::object({{"taskId", killTaskId}}); });

    app.add_subcommand("runtime-status", "Query background runtime status")->fallthrough()
        ->callback([&]() { plan.command = "runtime-status"; plan.method = "runtime.status"; });
    app.add_subcommand("runtime-stop", "Stop the background runtime daemon")->fallthrough()
        ->callback([&]() { plan.command = "runtime-stop"; plan.method = "runtime.stop"; });

    try {
        app.parse(argc, argv);
    } catch (const CLI::CallForHelp &e) {
        return app.exit(e);
    } catch (const CLI::CallForAllHelp &e) {
        return app.exit(e);
    } catch (const CLI::ParseError &e) {
        castor::cli::printError(opts.jsonOutput || jsonFlag->count() > 0, "ERR_INVALID_ARGS", e.what());
        return kExitInvalidArgs;
    }

    const auto cfg = castor::ipc::resolveEndpointConfig({opts.instance, opts.pipePath, opts.token});
    auto client = castor::ipc::createLocalIpcClient(cfg);
    std::string connErr;
    if (!client->connect(connErr)) {
        castor::cli::printError(opts.jsonOutput, "ERR_CONNECT_FAILED", connErr);
        return kExitError;
    }
    if (!client->hello("castor-cli", connErr)) {
        castor::cli::printError(opts.jsonOutput, "ERR_HANDSHAKE_FAILED", connErr);
        return kExitError;
    }

    const auto reply = client->rpcCall(plan.method, plan.params, plan.rpcTimeoutMs);
    if (!reply.ok) {
        if (plan.isWait && reply.timedOut) {
            if (opts.jsonOutput) {
                fmt::print(stdout, "{}\n", castor::json::JsonValue::object({
                    {"timedOut", true}, {"wakeReason", "timeout"}, {"tasks", castor::json::JsonValue::array()}}).dump());
            } else {
                fmt::print(stderr, "wait timed out\n");
            }
            return kExitTimeout;
        }
        castor::cli::printError(opts.jsonOutput, reply.errorCodeStr, reply.errorMessage, reply.errorCode);
        return kExitError;
    }

    castor::cli::printSuccessOutput(plan.command, opts.jsonOutput, reply.result);
    return (plan.isWait && reply.result.getBool("timedOut", false)) ? kExitTimeout : kExitOk;
}
