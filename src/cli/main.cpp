#include "cli/cli_app.h"
#include "cli/cli_output.h"
#include "cli/skill_generator.h"
#include "cli/terminal_commands.h"
#include "platform/ipc/local_ipc.h"

#include <CLI/CLI.hpp>
#include <spdlog/fmt/fmt.h>

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace {

using castor::cli::GlobalOptions;
using castor::cli::RpcPlan;
using castor::cli::kExitError;
using castor::cli::kExitInvalidArgs;
using castor::cli::kExitOk;
using castor::cli::kExitTimeout;

} // namespace

int main(int argc, char *argv[])
{
    GlobalOptions opts;
    RpcPlan plan;

    CLI::App app{"Castor native orchestration and runtime CLI", "castor-cli"};
    app.require_subcommand(1);
    auto *jsonFlag = castor::cli::addGlobalOptions(app, opts);

    std::string spawnPrompt, spawnMode = "attached", spawnAgent = "codex", spawnCwd;
    auto *subSpawn = app.add_subcommand("spawn", "Spawn an orchestrated worker task")->fallthrough();
    subSpawn->add_option("--prompt", spawnPrompt, "Task prompt")->required()->check(castor::cli::kNonEmptyValidator)->type_name("str");
    subSpawn->add_option("--mode", spawnMode, "Execution mode")->default_val("attached")->type_name("mode")
        ->check(CLI::IsMember({"attached", "standalone"}));
    subSpawn->add_option("--agent", spawnAgent, "Agent type")->default_val("codex")->type_name("agent")
        ->check(CLI::IsMember({"codex", "claude"}));
    subSpawn->add_option("--cwd", spawnCwd, "Working directory")->type_name("dir");
    subSpawn->footer(R"(The result carries the task handle in `task.taskId`.

`--mode attached` binds the task to its parent: when the parent completes, fails, stops, or is killed, the runtime stops active `attached` children too. `--mode standalone` starts an independent task that keeps running after the parent terminates.

Tasks form a single parent-child level. Root sessions hold `depth = 0` and may spawn; spawned tasks hold `depth = 1` and cannot, so a spawn requested with a child token is rejected with `ERR_MAX_DEPTH_EXCEEDED`. Do not ask child tasks to spawn tasks of their own.)");
    subSpawn->callback([&]() {
        plan.command = "spawn";
        plan.method = "orch.spawn";
        plan.params = castor::json::JsonValue::object({{"prompt", spawnPrompt}, {"mode", spawnMode}, {"agentType", spawnAgent}});
        if (!spawnCwd.empty()) plan.params["cwd"] = spawnCwd;
    });

    // Every command that returns one task states the same result shape in its help and in the guide.
    constexpr const char *kTaskRecordResult =
        "Result: `task`, the task record (`taskId`, `state`, `mode`, `agentType`, `depth`, `resultSummary`, `errorMessage`).";

    std::string sendTaskId, sendMessage;
    auto *subSend = app.add_subcommand("send", "Send a follow-up message to a task")->fallthrough();
    subSend->add_option("task-id", sendTaskId, "Target task ID")->required()->check(castor::cli::kNonEmptyValidator);
    subSend->add_option("message", sendMessage, "Message text")->required()->check(castor::cli::kNonEmptyValidator);
    subSend->footer(kTaskRecordResult);
    subSend->callback([&]() {
        plan.command = "send";
        plan.method = "orch.send";
        plan.params = castor::json::JsonValue::object({{"taskId", sendTaskId}, {"message", sendMessage}});
    });

    constexpr std::uint32_t kMaxWaitSec = std::numeric_limits<std::uint32_t>::max() / 1000u - 10u;
    std::vector<std::string> waitTaskIds;
    std::uint32_t waitTimeoutSec = 0;
    auto *subWait = app.add_subcommand("wait", "Wait for one or more tasks to settle")->fallthrough();
    subWait->add_option("task-ids", waitTaskIds, "Task IDs to wait on")->required()->check(castor::cli::kNonEmptyValidator);
    auto *timeoutOpt = subWait->add_option("--timeout", waitTimeoutSec, "Timeout in seconds; 0 or an omitted flag waits without a deadline")
                           ->type_name("seconds")
                           ->check(CLI::Range(0u, kMaxWaitSec));
    subWait->footer(R"(Blocks on the runtime until every listed task reaches a terminal state (`completed`, `failed`, `stopped`, `killed`) or `waiting_input`, or until the deadline passes. Exits with code 124 when the deadline elapses first.

Result: `timedOut`, `wakeReason`, and `tasks`, the task records seen at wake-up.)");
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
    subStatus->footer("Result: `tasks`, every visible task record or the one selected by `task-id`.");
    subStatus->callback([&]() {
        plan.command = "status";
        plan.method = "orch.status";
        if (!statusTaskId.empty()) plan.params["taskId"] = statusTaskId;
    });

    std::string stopTaskId, killTaskId;
    auto *subStop = app.add_subcommand("stop", "Gracefully stop a task")->fallthrough();
    subStop->add_option("task-id", stopTaskId, "Target task ID")->required()->check(castor::cli::kNonEmptyValidator);
    subStop->footer(kTaskRecordResult);
    subStop->callback([&]() { plan.command = "stop"; plan.method = "orch.stop"; plan.params = castor::json::JsonValue::object({{"taskId", stopTaskId}}); });

    auto *subKill = app.add_subcommand("kill", "Forcefully terminate a task")->fallthrough();
    subKill->add_option("task-id", killTaskId, "Target task ID")->required()->check(castor::cli::kNonEmptyValidator);
    subKill->footer(kTaskRecordResult);
    subKill->callback([&]() { plan.command = "kill"; plan.method = "orch.kill"; plan.params = castor::json::JsonValue::object({{"taskId", killTaskId}}); });

    app.add_subcommand("runtime-status", "Query background runtime status")->fallthrough()
        ->footer("Result: `instance`, `pid`, `endpoint`, `uptimeMs`, `sessionCount`, and `connectionCount` of the runtime.")
        ->callback([&]() { plan.command = "runtime-status"; plan.method = "runtime.status"; });
    app.add_subcommand("runtime-stop", "Stop the background runtime daemon")->fallthrough()
        ->footer("Result: `stopping`, `true` once the runtime began to shut down.")
        ->callback([&]() { plan.command = "runtime-stop"; plan.method = "runtime.stop"; });

    castor::cli::addTerminalCommands(app, plan);
    castor::cli::skill::addSkillCommand(app, plan);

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

    if (plan.local) return plan.local(opts.jsonOutput);

    // Flags are the highest-precedence endpoint source. They are assigned by name so that a field added
    // to the struct can never shift them onto a neighbour.
    castor::ipc::PipeEndpointConfig overrides;
    overrides.instance = opts.instance;
    overrides.pipePath = opts.pipePath;
    overrides.token = opts.token;
    const auto cfg = castor::ipc::resolveEndpointConfig(overrides);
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
            castor::cli::printWaitTimeout(plan.command, plan.params.getString("sessionId"), opts.jsonOutput);
            return kExitTimeout;
        }
        castor::cli::printError(opts.jsonOutput, reply.errorCodeStr, reply.errorMessage, reply.errorCode);
        return kExitError;
    }

    castor::cli::printSuccessOutput(plan.command, opts.jsonOutput, reply.result);
    return (plan.isWait && reply.result.getBool("timedOut", false)) ? kExitTimeout : kExitOk;
}
