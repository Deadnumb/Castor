#include "runtime/orchestration/orchestrator_rpc.h"

#include "core/protocol/protocol_v2.h"
#include "platform/fs/platform_paths.h"

#include <array>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace castor::orchestration {

using castor::json::JsonValue;

namespace {

constexpr std::array<std::pair<TaskState, const char *>, 7> kTaskStateNames = {{
    {TaskState::Queued, "queued"},
    {TaskState::Running, "running"},
    {TaskState::WaitingInput, "waiting_input"},
    {TaskState::Completed, "completed"},
    {TaskState::Failed, "failed"},
    {TaskState::Stopped, "stopped"},
    {TaskState::Killed, "killed"},
}};

struct WaitRpcParams {
    std::vector<std::string> taskIds;
    std::uint32_t timeoutMs = 0;
    bool wakeOnWaitingInput = true;
};

JsonValue makeRpcError(int rpcCode, std::string_view errorCode, std::string_view message)
{
    return JsonValue::object({
        {"error",
         JsonValue::object({
             {"code", rpcCode},
             {"message", std::string(message)},
             {"data", JsonValue::object({{"errorCode", std::string(errorCode)}})},
         })},
    });
}

bool parseWaitRpcParams(const JsonValue &obj, WaitRpcParams &out, JsonValue &errorOut)
{
    if (!obj.isObject() || !obj.contains("taskIds") || !obj["taskIds"].isArray()) {
        errorOut = makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                "Missing array field 'taskIds'");
        return false;
    }
    out.taskIds.clear();
    out.taskIds.reserve(obj["taskIds"].size());
    for (const auto &entry : obj["taskIds"].asArray()) {
        if (!entry.isString() || entry.stringView().empty()) {
            errorOut = makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                    "Each entry in 'taskIds' must be a non-empty string");
            return false;
        }
        out.taskIds.push_back(entry.asString());
    }

    out.timeoutMs = 0;
    if (obj.contains("timeoutMs")) {
        const auto &tVal = obj["timeoutMs"];
        if (tVal.isInt() && tVal.asInt64() >= 0) {
            const auto u = tVal.asUInt64();
            if (u > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
                errorOut = makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                        "Field 'timeoutMs' is out of range");
                return false;
            }
            out.timeoutMs = static_cast<std::uint32_t>(u);
        } else if (tVal.isInt()) {
            errorOut = makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                    "Field 'timeoutMs' must be a non-negative uint32");
            return false;
        } else {
            errorOut = makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                    "Field 'timeoutMs' must be a non-negative integer");
            return false;
        }
    }

    out.wakeOnWaitingInput = true;
    if (obj.contains("wakeOnWaitingInput")) {
        if (!obj["wakeOnWaitingInput"].isBool()) {
            errorOut = makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                    "Field 'wakeOnWaitingInput' must be a boolean");
            return false;
        }
        out.wakeOnWaitingInput = obj["wakeOnWaitingInput"].asBool();
    }
    return true;
}

JsonValue formatWaitRpcResult(const WaitResult &res)
{
    if (!res.ok) {
        return makeRpcError(res.rpcCode, res.errorCode, res.errorMessage);
    }
    JsonValue tasks = JsonValue::array();
    for (const auto &t : res.tasks) {
        tasks.append(t.toJson(false));
    }
    return JsonValue::object({
        {"timedOut", res.timedOut},
        {"wakeReason", res.wakeReason},
        {"tasks", std::move(tasks)},
    });
}

JsonValue formatTaskOpResult(const OpResult &res)
{
    if (!res.ok) {
        return makeRpcError(res.rpcCode, res.errorCode, res.errorMessage);
    }
    return JsonValue::object({
        {"task", res.task.has_value() ? res.task->toJson(false) : JsonValue(nullptr)},
    });
}

} // namespace

std::string toString(OrchestrationMode mode)
{
    return mode == OrchestrationMode::Standalone ? "standalone" : "attached";
}

std::optional<OrchestrationMode> parseOrchestrationMode(std::string_view value)
{
    if (value == "attached") return OrchestrationMode::Attached;
    if (value == "standalone") return OrchestrationMode::Standalone;
    return std::nullopt;
}

std::string toString(TaskState state)
{
    for (const auto &[s, name] : kTaskStateNames) {
        if (s == state) return name;
    }
    return "queued";
}

std::optional<TaskState> parseTaskState(std::string_view value)
{
    for (const auto &[s, name] : kTaskStateNames) {
        if (value == name) return s;
    }
    return std::nullopt;
}

JsonValue TaskRecord::toJson(bool includeToken) const
{
    JsonValue obj = JsonValue::object({
        {"taskId", taskId},
        {"sessionId", sessionId},
        {"parentTaskId", parentTaskId},
        {"depth", depth},
        {"mode", toString(mode)},
        {"agentType", agentType},
        {"cwd", cwd},
        {"prompt", prompt},
        {"state", toString(state)},
        {"resultSummary", resultSummary},
        {"errorMessage", errorMessage},
        {"createdAtMs", createdAtMs},
        {"updatedAtMs", updatedAtMs},
    });
    if (includeToken && !scopedToken.empty()) {
        obj["scopedToken"] = scopedToken;
    }
    return obj;
}

JsonValue Orchestrator::handleRpc(std::string_view method,
                                  const JsonValue &params,
                                  std::string_view callerToken)
{
    if (!params.isObject() && !params.isNull()) {
        return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "params must be a JSON object");
    }
    const JsonValue obj = params.isObject() ? params : JsonValue::object();

    if (method == "orch.spawn") {
        if (!obj.contains("prompt") || !obj["prompt"].isString()) {
            return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                "Missing string field 'prompt'");
        }
        SpawnRequest req;
        req.prompt = obj["prompt"].asString();
        if (obj.contains("mode")) {
            if (!obj["mode"].isString()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                    "Field 'mode' must be a string");
            }
            const auto modeOpt = parseOrchestrationMode(obj["mode"].asString());
            if (!modeOpt.has_value()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                    "Invalid mode; expected 'attached' or 'standalone'");
            }
            req.mode = *modeOpt;
        }
        if (obj.contains("agentType")) {
            if (!obj["agentType"].isString()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                    "Field 'agentType' must be a string");
            }
            req.agentType = obj["agentType"].asString();
        }
        if (obj.contains("cwd")) {
            if (!obj["cwd"].isString()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                    "Field 'cwd' must be a string");
            }
            req.cwd = obj["cwd"].asString();
        }
        const SpawnResult res = spawn(callerToken, req);
        if (!res.ok) {
            return makeRpcError(res.rpcCode, res.errorCode, res.errorMessage);
        }
        // Return scopedToken strictly at top level of the root spawn response, never on taskRecord.
        JsonValue out = JsonValue::object({{"task", res.task.toJson(false)}});
        if (!res.task.scopedToken.empty()) {
            out["scopedToken"] = res.task.scopedToken;
        }
        return out;
    }

    if (method == "orch.send") {
        if (!obj.contains("taskId") || !obj["taskId"].isString() ||
            !obj.contains("message") || !obj["message"].isString()) {
            return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                "Missing string fields 'taskId' and 'message'");
        }
        return formatTaskOpResult(
            send(callerToken, obj["taskId"].asString(), obj["message"].asString()));
    }

    if (method == "orch.wait") {
        WaitRpcParams parsed;
        JsonValue parseErr;
        if (!parseWaitRpcParams(obj, parsed, parseErr)) {
            return parseErr;
        }
        return formatWaitRpcResult(
            waitForTasks(callerToken, parsed.taskIds, parsed.timeoutMs, parsed.wakeOnWaitingInput));
    }

    if (method == "orch.status") {
        std::string taskId;
        if (obj.contains("taskId") && !obj["taskId"].isNull()) {
            if (!obj["taskId"].isString()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                    "Field 'taskId' must be a string");
            }
            taskId = obj["taskId"].asString();
        }
        const StatusResult res = status(callerToken, taskId);
        if (!res.ok) {
            return makeRpcError(res.rpcCode, res.errorCode, res.errorMessage);
        }
        JsonValue tasks = JsonValue::array();
        for (const auto &t : res.tasks) {
            tasks.append(t.toJson(false));
        }
        return JsonValue::object({{"tasks", std::move(tasks)}});
    }

    if (method == "orch.stop") {
        if (!obj.contains("taskId") || !obj["taskId"].isString()) {
            return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                "Missing string field 'taskId'");
        }
        return formatTaskOpResult(stop(callerToken, obj["taskId"].asString()));
    }

    if (method == "orch.kill") {
        if (!obj.contains("taskId") || !obj["taskId"].isString()) {
            return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                "Missing string field 'taskId'");
        }
        return formatTaskOpResult(kill(callerToken, obj["taskId"].asString()));
    }

    return makeRpcError(kRpcErrMethodNotFound, kErrInvalidParams,
                        "Unknown orchestration method: " + std::string(method));
}

TaskBackend makeRuntimeTaskBackend(castor::runtime::SessionRegistry &sessions,
                                   ChildWorkerRegistry &childWorkers,
                                   std::string pipeEndpoint)
{
    TaskBackend backend;
    backend.onSpawn = [&sessions, &childWorkers, pipeEndpoint = std::move(pipeEndpoint)](
                          const TaskRecord &task, std::string &errorOut) {
        const std::string vendor = (task.agentType == "claude") ? "anthropic" : "openai";
        const std::string title = task.prompt.size() > 64 ? task.prompt.substr(0, 64) : task.prompt;
        sessions.createChatSession(title.empty() ? task.taskId : title, task.cwd, task.cwd, vendor,
                                   task.sessionId);
        sessions.updateStatus(task.sessionId, "running");
        sessions.appendEvent(task.sessionId, "orch.spawn", JsonValue::object({
            {"taskId", task.taskId},
            {"mode", toString(task.mode)},
            {"agentType", task.agentType},
            {"prompt", task.prompt},
        }));
        const std::string workerCmd = castor::platform::getEnvUtf8("CASTOR_ORCH_WORKER_CMD");
        if (!workerCmd.empty()) {
            if (!childWorkers.spawnWorker(pipeEndpoint, task, workerCmd, errorOut)) {
                return false;
            }
        }
        return true;
    };
    backend.onSend = [&sessions](const TaskRecord &task, std::string_view message,
                                 std::string & /*errorOut*/) {
        sessions.appendEvent(task.sessionId, "orch.message", JsonValue::object({
            {"taskId", task.taskId},
            {"message", std::string(message)},
        }));
        return true;
    };
    backend.onStop = [&sessions, &childWorkers](const TaskRecord &task,
                                                std::string & /*errorOut*/) {
        childWorkers.stopWorker(task.taskId);
        sessions.stopSession(task.sessionId);
        return true;
    };
    backend.onKill = [&sessions, &childWorkers](const TaskRecord &task,
                                                std::string & /*errorOut*/) {
        childWorkers.stopWorker(task.taskId);
        sessions.killSession(task.sessionId);
        return true;
    };
    backend.onStateChanged = [&sessions](const TaskRecord &task) {
        sessions.updateStatus(task.sessionId, toString(task.state));
        sessions.appendEvent(task.sessionId, "orch.state", JsonValue::object({
            {"taskId", task.taskId},
            {"state", toString(task.state)},
            {"resultSummary", task.resultSummary},
            {"errorMessage", task.errorMessage},
        }));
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
        server.registerRpcHandler(
            m, [&orchestrator, m](const JsonValue &params, const std::string &callerToken) {
                return orchestrator.handleRpc(m, params, callerToken);
            });
    }

    server.registerAsyncRpcHandler(
        "orch.wait",
        [&orchestrator](const JsonValue &params,
                        const std::string &callerToken,
                        std::uint64_t connectionId,
                        castor::runtime::IpcServer::AsyncRpcCallback done) {
            WaitRpcParams parsed;
            JsonValue parseErr;
            if (!parseWaitRpcParams(params, parsed, parseErr)) {
                done(std::move(parseErr));
                return;
            }
            orchestrator.waitAsync(
                callerToken, parsed.taskIds, parsed.timeoutMs, parsed.wakeOnWaitingInput,
                [done](const WaitResult &res) { done(formatWaitRpcResult(res)); }, connectionId);
        });

    server.registerRpcHandler(
        "orch.complete",
        [&orchestrator, rootToken](const JsonValue &params, const std::string &callerToken) {
            if (callerToken.empty() ||
                !castor::protocol::constantTimeEquals(callerToken, rootToken)) {
                return makeRpcError(kRpcErrUnauthorized, kErrUnauthorized,
                                    "Only root callers may complete orchestration tasks");
            }
            if (!params.isObject() || !params.contains("taskId") || !params["taskId"].isString()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams,
                                    "Missing string field 'taskId'");
            }
            const std::string taskId = params["taskId"].asString();
            const std::string summary =
                (params.contains("summary") && params["summary"].isString())
                    ? params["summary"].asString()
                    : std::string();
            return formatTaskOpResult(orchestrator.completeTask(taskId, summary));
        });
}

} // namespace castor::orchestration
