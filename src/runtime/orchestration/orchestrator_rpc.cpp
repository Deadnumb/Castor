#include "runtime/orchestration/orchestrator_rpc.h"

#include "platform/win_utf8.h"

#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace castor::orchestration {

namespace {

nlohmann::json makeOrchRpcError(int rpcCode, std::string_view errorCode, std::string_view message)
{
    return {
        {"error",
         {
             {"code", rpcCode},
             {"message", std::string(message)},
             {"data", {{"errorCode", std::string(errorCode)}}},
         }},
    };
}

} // namespace

TaskBackend makeRuntimeTaskBackend(castor::runtime::SessionRegistry &sessions,
                                   ChildWorkerRegistry &childWorkers,
                                   std::string pipeEndpoint)
{
    TaskBackend backend;
    backend.onSpawn = [&sessions, &childWorkers, pipeEndpoint = std::move(pipeEndpoint)](
                          const TaskRecord &task, std::string &errorOut) {
        const std::string vendor = (task.agentType == "claude") ? "anthropic" : "openai";
        const std::string title = task.prompt.size() > 64 ? task.prompt.substr(0, 64) : task.prompt;
        sessions.createChatSession(title.empty() ? task.taskId : title, task.cwd, task.cwd, vendor, task.sessionId);
        sessions.updateStatus(task.sessionId, "running");
        sessions.appendEvent(task.sessionId, "orch.spawn", {
            {"taskId", task.taskId},
            {"mode", toString(task.mode)},
            {"agentType", task.agentType},
            {"prompt", task.prompt},
        });
        const std::string workerCmd = castor::platform::getEnvUtf8("CASTOR_ORCH_WORKER_CMD");
        if (!workerCmd.empty()) {
            if (!childWorkers.spawnWorker(pipeEndpoint, task, workerCmd, errorOut)) {
                return false;
            }
        }
        return true;
    };
    backend.onSend = [&sessions](const TaskRecord &task, std::string_view message, std::string & /*errorOut*/) {
        sessions.appendEvent(task.sessionId, "orch.message", {
            {"taskId", task.taskId},
            {"message", std::string(message)},
        });
        return true;
    };
    backend.onStop = [&sessions, &childWorkers](const TaskRecord &task, std::string & /*errorOut*/) {
        childWorkers.stopWorker(task.taskId);
        sessions.stopSession(task.sessionId);
        return true;
    };
    backend.onKill = [&sessions, &childWorkers](const TaskRecord &task, std::string & /*errorOut*/) {
        childWorkers.stopWorker(task.taskId);
        sessions.killSession(task.sessionId);
        return true;
    };
    backend.onStateChanged = [&sessions](const TaskRecord &task) {
        sessions.updateStatus(task.sessionId, toString(task.state));
        sessions.appendEvent(task.sessionId, "orch.state", {
            {"taskId", task.taskId},
            {"state", toString(task.state)},
            {"resultSummary", task.resultSummary},
            {"errorMessage", task.errorMessage},
        });
    };
    return backend;
}

void registerOrchestratorRpc(castor::runtime::IpcServer &server,
                             Orchestrator &orchestrator,
                             const std::string &rootToken)
{
    server.setExtraTokenValidator([&orchestrator](std::string_view tok) {
        return orchestrator.hasToken(tok);
    });
    server.setConnectionClosedHook([&orchestrator](std::uint64_t connectionId) {
        orchestrator.cancelWaitsForOwner(connectionId);
    });

    for (const char *method : {"orch.spawn", "orch.send", "orch.status", "orch.stop", "orch.kill"}) {
        const std::string m(method);
        server.registerRpcHandler(m, [&orchestrator, m](const nlohmann::json &params, const std::string &callerToken) {
            return orchestrator.handleRpc(m, params, callerToken);
        });
    }

    server.registerAsyncRpcHandler(
        "orch.wait",
        [&orchestrator](const nlohmann::json &params,
                        const std::string &callerToken,
                        std::uint64_t connectionId,
                        castor::runtime::IpcServer::AsyncRpcCallback done) {
            if (!params.is_object() || !params.contains("taskIds") || !params["taskIds"].is_array()) {
                done(makeOrchRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Missing array field 'taskIds'"));
                return;
            }
            std::vector<std::string> taskIds;
            taskIds.reserve(params["taskIds"].size());
            for (const auto &entry : params["taskIds"]) {
                if (!entry.is_string() || entry.get<std::string>().empty()) {
                    done(makeOrchRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                          "Each entry in 'taskIds' must be a non-empty string"));
                    return;
                }
                taskIds.push_back(entry.get<std::string>());
            }

            std::uint32_t timeoutMs = 0;
            if (params.contains("timeoutMs")) {
                const auto &tVal = params["timeoutMs"];
                if (tVal.is_number_unsigned()) {
                    const auto u = tVal.get<std::uint64_t>();
                    if (u > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
                        done(makeOrchRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                              "Field 'timeoutMs' is out of range"));
                        return;
                    }
                    timeoutMs = static_cast<std::uint32_t>(u);
                } else if (tVal.is_number_integer()) {
                    const auto s = tVal.get<std::int64_t>();
                    if (s < 0 || static_cast<std::uint64_t>(s) > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
                        done(makeOrchRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                              "Field 'timeoutMs' must be a non-negative uint32"));
                        return;
                    }
                    timeoutMs = static_cast<std::uint32_t>(s);
                } else {
                    done(makeOrchRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                          "Field 'timeoutMs' must be a non-negative integer"));
                    return;
                }
            }

            bool wakeOnWaitingInput = true;
            if (params.contains("wakeOnWaitingInput")) {
                if (!params["wakeOnWaitingInput"].is_boolean()) {
                    done(makeOrchRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                          "Field 'wakeOnWaitingInput' must be a boolean"));
                    return;
                }
                wakeOnWaitingInput = params["wakeOnWaitingInput"].get<bool>();
            }

            orchestrator.waitAsync(
                callerToken,
                taskIds,
                timeoutMs,
                wakeOnWaitingInput,
                [done](const WaitResult &res) {
                    if (!res.ok) {
                        done(makeOrchRpcError(res.rpcCode, res.errorCode, res.errorMessage));
                        return;
                    }
                    nlohmann::json tasks = nlohmann::json::array();
                    for (const auto &t : res.tasks) {
                        tasks.push_back(t.toJson(false));
                    }
                    done({
                        {"timedOut", res.timedOut},
                        {"wakeReason", res.wakeReason},
                        {"tasks", std::move(tasks)},
                    });
                },
                connectionId);
        });

    server.registerRpcHandler(
        "orch.complete",
        [&orchestrator, rootToken](const nlohmann::json &params, const std::string &callerToken) {
            if (!castor::runtime::IpcServer::constantTimeEquals(callerToken, rootToken)) {
                return makeOrchRpcError(kRpcErrUnauthorized, kErrUnauthorized,
                                        "Only root callers may complete orchestration tasks");
            }
            if (!params.is_object() || !params.contains("taskId") || !params["taskId"].is_string()) {
                return makeOrchRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Missing string field 'taskId'");
            }
            const std::string taskId = params["taskId"].get<std::string>();
            const std::string summary =
                (params.contains("summary") && params["summary"].is_string())
                    ? params["summary"].get<std::string>()
                    : std::string();
            const auto res = orchestrator.completeTask(taskId, summary);
            if (!res.ok) {
                return makeOrchRpcError(res.rpcCode, res.errorCode, res.errorMessage);
            }
            return nlohmann::json{
                {"task", res.task.has_value() ? res.task->toJson(false) : nlohmann::json(nullptr)},
            };
        });
}

} // namespace castor::orchestration
