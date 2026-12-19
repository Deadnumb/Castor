#include "runtime/orchestration/orchestrator.h"

#include "core/protocol/protocol_v2.h"

#include <algorithm>
#include <chrono>
#include <future>
#include <thread>
#include <utility>

namespace castor::orchestration {

namespace {

constexpr const char *kNestedSpawnRejectedMsg =
    "Nested grandchild spawn is forbidden by runtime topology policy";

bool isValidAgentType(std::string_view agentType) noexcept
{
    return agentType == "codex" || agentType == "claude";
}

template <typename ResultT>
ResultT failResult(int rpcCode, const char *errorCode, std::string message)
{
    ResultT res;
    res.ok = false;
    res.rpcCode = rpcCode;
    res.errorCode = errorCode;
    res.errorMessage = std::move(message);
    return res;
}

} // namespace

struct Orchestrator::FallbackIo {
    asio::io_context io;
    asio::executor_work_guard<asio::io_context::executor_type> guard;
    std::thread thread;

    FallbackIo()
        : guard(asio::make_work_guard(io.get_executor()))
        , thread([this]() { io.run(); })
    {
    }

    ~FallbackIo()
    {
        guard.reset();
        io.stop();
        if (thread.joinable()) {
            thread.join();
        }
    }
};

bool isTerminalState(TaskState state) noexcept
{
    return state == TaskState::Completed || state == TaskState::Failed ||
           state == TaskState::Stopped || state == TaskState::Killed;
}

Orchestrator::Orchestrator(TaskBackend backend,
                           std::string rootToken,
                           std::optional<asio::any_io_executor> executor)
    : m_backend(std::move(backend))
    , m_executor(std::move(executor))
    , m_alive(std::make_shared<bool>(true))
{
    if (rootToken.empty()) {
        rootToken = castor::protocol::generateCapabilityToken(24);
    }
    m_primaryRootToken = rootToken;
    m_tokens.emplace(rootToken, OrchestrationToken{
                                    .token = rootToken,
                                    .ownerTaskId = "root",
                                    .depth = 0,
                                    .canSpawn = true,
                                });
}

Orchestrator::~Orchestrator()
{
    shutdown();
    m_alive.reset();
    m_fallbackIo.reset();
}

std::string Orchestrator::rootToken() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_primaryRootToken;
}

void Orchestrator::registerRootToken(std::string token, std::string ownerTaskId)
{
    if (token.empty()) return;
    if (ownerTaskId.empty()) ownerTaskId = "root";
    std::lock_guard<std::mutex> lock(m_mutex);
    m_tokens[token] = OrchestrationToken{
        .token = token,
        .ownerTaskId = std::move(ownerTaskId),
        .depth = 0,
        .canSpawn = true,
    };
}

bool Orchestrator::hasToken(std::string_view token) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return authenticateLocked(token).has_value();
}

std::int64_t Orchestrator::nowEpochMs()
{
    const auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
}

std::optional<OrchestrationToken> Orchestrator::authenticateLocked(std::string_view callerToken) const
{
    if (callerToken.empty()) return std::nullopt;
    std::optional<OrchestrationToken> matched;
    for (const auto &[stored, info] : m_tokens) {
        if (castor::protocol::constantTimeEquals(stored, callerToken)) {
            matched = info;
        }
    }
    return matched;
}

bool Orchestrator::canAccessTaskLocked(const OrchestrationToken &auth, const TaskRecord &task) const
{
    if (auth.depth == 0 && auth.canSpawn) {
        return true;
    }
    return auth.ownerTaskId == task.taskId;
}

bool Orchestrator::isWaitSatisfiedLocked(const std::vector<std::string> &taskIds,
                                         bool wakeOnWaitingInput,
                                         std::string &reasonOut) const
{
    if (m_shuttingDown) {
        reasonOut = "shutdown";
        return true;
    }
    bool sawWaitingInput = false;
    for (const auto &id : taskIds) {
        const auto it = m_tasks.find(id);
        if (it == m_tasks.end()) continue;
        const TaskState st = it->second.state;
        if (isTerminalState(st)) continue;
        if (wakeOnWaitingInput && st == TaskState::WaitingInput) {
            sawWaitingInput = true;
            continue;
        }
        return false;
    }
    reasonOut = sawWaitingInput ? "waiting_input" : "terminal";
    return true;
}

std::vector<TaskRecord> Orchestrator::snapshotTasksLocked(const std::vector<std::string> &taskIds) const
{
    std::vector<TaskRecord> out;
    out.reserve(taskIds.size());
    for (const auto &id : taskIds) {
        const auto it = m_tasks.find(id);
        if (it != m_tasks.end()) {
            out.push_back(it->second);
        }
    }
    return out;
}

void Orchestrator::cascadeAttachedLocked(std::string_view parentTaskId,
                                         std::vector<TaskRecord> &toStop,
                                         std::vector<TaskRecord> &changedEvents)
{
    const std::int64_t now = nowEpochMs();
    for (const auto &id : m_taskOrder) {
        auto it = m_tasks.find(id);
        if (it == m_tasks.end()) continue;
        TaskRecord &child = it->second;
        if (child.parentTaskId != parentTaskId) continue;
        if (child.mode != OrchestrationMode::Attached) continue;
        if (isTerminalState(child.state)) continue;
        child.state = TaskState::Stopped;
        child.errorMessage = "Parent task terminated";
        child.updatedAtMs = now;
        toStop.push_back(child);
        changedEvents.push_back(child);
    }
}

void Orchestrator::collectSatisfiedWaitsLocked(std::vector<std::pair<WaitCallback, WaitResult>> &ready)
{
    std::size_t idx = 0;
    while (idx < m_pendingWaits.size()) {
        PendingWait &pw = m_pendingWaits[idx];
        std::string reason;
        if (isWaitSatisfiedLocked(pw.taskIds, pw.wakeOnWaitingInput, reason)) {
            if (pw.timer) {
                pw.timer->cancel();
            }
            WaitResult res;
            res.ok = true;
            res.timedOut = false;
            res.wakeReason = std::move(reason);
            res.tasks = snapshotTasksLocked(pw.taskIds);
            ready.emplace_back(std::move(pw.callback), std::move(res));
            m_pendingWaits.erase(m_pendingWaits.begin() + static_cast<std::ptrdiff_t>(idx));
        } else {
            ++idx;
        }
    }
}

void Orchestrator::stopCascadedChildren(const std::vector<TaskRecord> &children) const
{
    if (!m_backend.onStop) return;
    for (const auto &child : children) {
        std::string err;
        (void)m_backend.onStop(child, err);
    }
}

void Orchestrator::notifyWaitersAndCallbacks(std::vector<TaskRecord> &&changedEvents,
                                             std::vector<std::pair<WaitCallback, WaitResult>> &&ready)
{
    if (m_backend.onStateChanged) {
        for (const auto &rec : changedEvents) {
            m_backend.onStateChanged(rec);
        }
    }
    for (auto &[cb, res] : ready) {
        if (cb) cb(res);
    }
}

asio::any_io_executor Orchestrator::ensureExecutorLocked()
{
    if (m_executor.has_value()) {
        return *m_executor;
    }
    if (!m_fallbackIo) {
        m_fallbackIo = std::make_unique<FallbackIo>();
    }
    return m_fallbackIo->io.get_executor();
}

void Orchestrator::onWaitTimeout(std::uint64_t waitId)
{
    WaitCallback cb;
    WaitResult res;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = std::find_if(m_pendingWaits.begin(), m_pendingWaits.end(),
                               [waitId](const PendingWait &pw) { return pw.id == waitId; });
        if (it == m_pendingWaits.end()) {
            return;
        }
        std::string reason;
        const bool satisfied = isWaitSatisfiedLocked(it->taskIds, it->wakeOnWaitingInput, reason);
        res.ok = true;
        res.timedOut = !satisfied;
        res.wakeReason = satisfied ? std::move(reason) : "timeout";
        res.tasks = snapshotTasksLocked(it->taskIds);
        cb = std::move(it->callback);
        m_pendingWaits.erase(it);
    }
    if (cb) {
        cb(res);
    }
}

SpawnResult Orchestrator::spawn(std::string_view callerToken, const SpawnRequest &request)
{
    if (request.prompt.empty()) {
        return failResult<SpawnResult>(kRpcErrInvalidParams, kErrInvalidParams,
                                       "Spawn prompt must not be empty");
    }
    const std::string agentType = request.agentType.empty() ? "codex" : request.agentType;
    if (!isValidAgentType(agentType)) {
        return failResult<SpawnResult>(kRpcErrInvalidParams, kErrInvalidParams,
                                       "Unsupported agentType; expected 'codex' or 'claude'");
    }

    TaskRecord created;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto authOpt = authenticateLocked(callerToken);
        if (!authOpt.has_value()) {
            return failResult<SpawnResult>(kRpcErrUnauthorized, kErrUnauthorized,
                                           "Invalid or missing capability token");
        }
        const OrchestrationToken &auth = *authOpt;
        // Enforce 1-level parent-child topology strictly via capability token depth.
        if (auth.depth >= kMaxSpawnDepth || !auth.canSpawn) {
            return failResult<SpawnResult>(kRpcErrMaxDepthExceeded, kErrMaxDepthExceeded,
                                           kNestedSpawnRejectedMsg);
        }

        const std::int64_t now = nowEpochMs();
        const std::string suffix = castor::protocol::generateCapabilityToken(6);
        const std::string childToken = castor::protocol::generateCapabilityToken(24);
        created.taskId = "task-" + suffix;
        created.sessionId = "sess-" + suffix;
        created.parentTaskId = auth.ownerTaskId;
        created.depth = auth.depth + 1;
        created.mode = request.mode;
        created.agentType = agentType;
        created.cwd = request.cwd;
        created.prompt = request.prompt;
        created.state = TaskState::Queued;
        created.createdAtMs = now;
        created.updatedAtMs = now;
        created.scopedToken = childToken;

        m_tasks.emplace(created.taskId, created);
        m_taskOrder.push_back(created.taskId);
        m_tokens.emplace(childToken, OrchestrationToken{
                                         .token = childToken,
                                         .ownerTaskId = created.taskId,
                                         .depth = created.depth,
                                         .canSpawn = false,
                                     });
    }

    std::string backendErr;
    bool launched = true;
    if (m_backend.onSpawn) {
        launched = m_backend.onSpawn(created, backendErr);
    }

    std::vector<TaskRecord> events;
    std::vector<std::pair<WaitCallback, WaitResult>> ready;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_tasks.find(created.taskId);
        if (it != m_tasks.end()) {
            if (!launched) {
                if (!isTerminalState(it->second.state)) {
                    it->second.state = TaskState::Failed;
                    it->second.errorMessage = backendErr.empty() ? "Backend spawn failed" : backendErr;
                    it->second.updatedAtMs = nowEpochMs();
                    events.push_back(it->second);
                }
                created = it->second;
                collectSatisfiedWaitsLocked(ready);
            } else {
                if (it->second.state == TaskState::Queued) {
                    it->second.state = TaskState::Running;
                    it->second.updatedAtMs = nowEpochMs();
                    events.push_back(it->second);
                }
                created = it->second;
            }
        }
    }

    notifyWaitersAndCallbacks(std::move(events), std::move(ready));

    if (!launched) {
        SpawnResult res = failResult<SpawnResult>(kRpcErrBackendFailure, kErrBackendFailure,
                                                  created.errorMessage);
        res.task = std::move(created);
        return res;
    }

    SpawnResult res;
    res.ok = true;
    res.task = std::move(created);
    return res;
}

TaskRecord *Orchestrator::findAuthorizedTaskLocked(std::string_view callerToken,
                                                   std::string_view taskId,
                                                   AuthError &errOut)
{
    const auto authOpt = authenticateLocked(callerToken);
    if (!authOpt.has_value()) {
        errOut = {kRpcErrUnauthorized, kErrUnauthorized, "Invalid or missing capability token"};
        return nullptr;
    }
    auto it = m_tasks.find(std::string(taskId));
    if (it == m_tasks.end()) {
        errOut = {kRpcErrTaskNotFound, kErrTaskNotFound, "Task not found: " + std::string(taskId)};
        return nullptr;
    }
    if (!canAccessTaskLocked(*authOpt, it->second)) {
        errOut = {kRpcErrUnauthorized, kErrUnauthorized, "Caller token does not own target task"};
        return nullptr;
    }
    return &it->second;
}

OpResult Orchestrator::send(std::string_view callerToken,
                            std::string_view taskId,
                            std::string_view message)
{
    if (taskId.empty() || message.empty()) {
        return failResult<OpResult>(kRpcErrInvalidParams, kErrInvalidParams,
                                    "taskId and message must not be empty");
    }

    TaskRecord snapshot;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        AuthError err;
        TaskRecord *task = findAuthorizedTaskLocked(callerToken, taskId, err);
        if (!task) {
            return failResult<OpResult>(err.rpcCode, err.errorCode, std::move(err.message));
        }
        if (isTerminalState(task->state)) {
            return failResult<OpResult>(kRpcErrInvalidState, kErrInvalidState,
                                        "Cannot send message to a terminal task");
        }
        snapshot = *task;
    }

    std::string backendErr;
    if (m_backend.onSend && !m_backend.onSend(snapshot, message, backendErr)) {
        return failResult<OpResult>(kRpcErrBackendFailure, kErrBackendFailure,
                                    backendErr.empty() ? "Backend send failed" : backendErr);
    }

    OpResult res;
    std::vector<TaskRecord> events;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_tasks.find(snapshot.taskId);
        if (it != m_tasks.end()) {
            if (it->second.state == TaskState::WaitingInput) {
                it->second.state = TaskState::Running;
                events.push_back(it->second);
            }
            it->second.updatedAtMs = nowEpochMs();
            if (!events.empty()) {
                events.back().updatedAtMs = it->second.updatedAtMs;
            }
            res.task = it->second;
        }
    }

    if (!events.empty()) {
        notifyWaitersAndCallbacks(std::move(events), {});
    }
    res.ok = true;
    return res;
}

WaitResult Orchestrator::waitForTasks(std::string_view callerToken,
                                      const std::vector<std::string> &taskIds,
                                      std::uint32_t timeoutMs,
                                      bool wakeOnWaitingInput)
{
    auto promise = std::make_shared<std::promise<WaitResult>>();
    auto future = promise->get_future();
    waitAsync(callerToken, taskIds, timeoutMs, wakeOnWaitingInput,
              [promise](const WaitResult &res) { promise->set_value(res); });
    return future.get();
}

void Orchestrator::waitAsync(std::string_view callerToken,
                             const std::vector<std::string> &taskIds,
                             std::uint32_t timeoutMs,
                             bool wakeOnWaitingInput,
                             WaitCallback callback,
                             std::uint64_t ownerTag)
{
    if (!callback) return;

    std::optional<WaitResult> immediate;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto authOpt = authenticateLocked(callerToken);
        if (!authOpt.has_value()) {
            immediate = failResult<WaitResult>(kRpcErrUnauthorized, kErrUnauthorized,
                                               "Invalid or missing capability token");
        } else if (taskIds.empty()) {
            immediate = failResult<WaitResult>(kRpcErrInvalidParams, kErrInvalidParams,
                                               "At least one taskId is required");
        } else {
            for (const auto &id : taskIds) {
                const auto it = m_tasks.find(id);
                if (it == m_tasks.end()) {
                    immediate = failResult<WaitResult>(kRpcErrTaskNotFound, kErrTaskNotFound,
                                                       "Task not found: " + id);
                    break;
                }
                if (!canAccessTaskLocked(*authOpt, it->second)) {
                    immediate = failResult<WaitResult>(kRpcErrUnauthorized, kErrUnauthorized,
                                                       "Caller token does not own target task: " + id);
                    break;
                }
            }
        }

        if (!immediate.has_value()) {
            std::string reason;
            if (isWaitSatisfiedLocked(taskIds, wakeOnWaitingInput, reason)) {
                immediate = WaitResult{
                    .ok = true,
                    .timedOut = false,
                    .wakeReason = std::move(reason),
                    .tasks = snapshotTasksLocked(taskIds),
                };
            } else {
                PendingWait pw;
                pw.id = m_nextWaitId++;
                pw.ownerTag = ownerTag;
                pw.taskIds = taskIds;
                pw.wakeOnWaitingInput = wakeOnWaitingInput;
                pw.callback = std::move(callback);
                const std::uint64_t waitId = pw.id;
                std::shared_ptr<asio::steady_timer> timer;
                if (timeoutMs > 0) {
                    timer = std::make_shared<asio::steady_timer>(
                        ensureExecutorLocked(), std::chrono::milliseconds(timeoutMs));
                    pw.timer = timer;
                }
                m_pendingWaits.push_back(std::move(pw));
                if (timer) {
                    std::weak_ptr<bool> alive = m_alive;
                    timer->async_wait([this, waitId, alive](const asio::error_code &ec) {
                        if (ec || alive.expired()) {
                            return;
                        }
                        onWaitTimeout(waitId);
                    });
                }
                return;
            }
        }
    }

    if (immediate.has_value()) {
        callback(*immediate);
    }
}

void Orchestrator::cancelWaitsForOwner(std::uint64_t ownerTag)
{
    if (ownerTag == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = std::remove_if(m_pendingWaits.begin(), m_pendingWaits.end(),
                             [ownerTag](PendingWait &pw) {
                                 if (pw.ownerTag == ownerTag) {
                                     if (pw.timer) {
                                         pw.timer->cancel();
                                     }
                                     return true;
                                 }
                                 return false;
                             });
    m_pendingWaits.erase(it, m_pendingWaits.end());
}

StatusResult Orchestrator::status(std::string_view callerToken, std::string_view taskId)
{
    StatusResult res;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!taskId.empty()) {
        AuthError err;
        TaskRecord *task = findAuthorizedTaskLocked(callerToken, taskId, err);
        if (!task) {
            return failResult<StatusResult>(err.rpcCode, err.errorCode, std::move(err.message));
        }
        res.tasks.push_back(*task);
    } else {
        const auto authOpt = authenticateLocked(callerToken);
        if (!authOpt.has_value()) {
            return failResult<StatusResult>(kRpcErrUnauthorized, kErrUnauthorized,
                                            "Invalid or missing capability token");
        }
        for (const auto &id : m_taskOrder) {
            const auto it = m_tasks.find(id);
            if (it != m_tasks.end() && canAccessTaskLocked(*authOpt, it->second)) {
                res.tasks.push_back(it->second);
            }
        }
    }
    res.ok = true;
    return res;
}

OpResult Orchestrator::terminateTask(std::string_view callerToken,
                                     std::string_view taskId,
                                     TaskState targetState,
                                     std::string_view reason)
{
    if (taskId.empty()) {
        return failResult<OpResult>(kRpcErrInvalidParams, kErrInvalidParams,
                                    "taskId must not be empty");
    }

    TaskRecord target;
    std::vector<TaskRecord> toStop;
    std::vector<TaskRecord> events;
    std::vector<std::pair<WaitCallback, WaitResult>> ready;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        AuthError err;
        TaskRecord *task = findAuthorizedTaskLocked(callerToken, taskId, err);
        if (!task) {
            return failResult<OpResult>(err.rpcCode, err.errorCode, std::move(err.message));
        }

        if (!isTerminalState(task->state)) {
            task->state = targetState;
            if (!reason.empty()) {
                task->errorMessage = std::string(reason);
            }
            task->updatedAtMs = nowEpochMs();
            events.push_back(*task);
        }
        target = *task;
        cascadeAttachedLocked(target.taskId, toStop, events);
        collectSatisfiedWaitsLocked(ready);
    }

    std::string backendErr;
    bool backendOk = true;
    if (targetState == TaskState::Killed) {
        if (m_backend.onKill) {
            backendOk = m_backend.onKill(target, backendErr);
        }
    } else if (m_backend.onStop) {
        backendOk = m_backend.onStop(target, backendErr);
    }
    stopCascadedChildren(toStop);
    notifyWaitersAndCallbacks(std::move(events), std::move(ready));

    if (!backendOk) {
        OpResult res = failResult<OpResult>(kRpcErrBackendFailure, kErrBackendFailure,
                                            backendErr.empty() ? "Backend termination failed"
                                                               : backendErr);
        res.task = std::move(target);
        return res;
    }

    OpResult res;
    res.ok = true;
    res.task = std::move(target);
    return res;
}

OpResult Orchestrator::stop(std::string_view callerToken, std::string_view taskId)
{
    return terminateTask(callerToken, taskId, TaskState::Stopped, "Stopped by caller");
}

OpResult Orchestrator::kill(std::string_view callerToken, std::string_view taskId)
{
    return terminateTask(callerToken, taskId, TaskState::Killed, "Killed by caller");
}

OpResult Orchestrator::finishTask(std::string_view taskId,
                                  TaskState targetState,
                                  std::string detail,
                                  bool allowRootCascade)
{
    OpResult res;
    std::vector<TaskRecord> toStop;
    std::vector<TaskRecord> events;
    std::vector<std::pair<WaitCallback, WaitResult>> ready;
    bool foundTask = false;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_tasks.find(std::string(taskId));
        if (it != m_tasks.end()) {
            foundTask = true;
            if (!isTerminalState(it->second.state)) {
                it->second.state = targetState;
                if (targetState == TaskState::Completed) {
                    it->second.resultSummary = std::move(detail);
                } else {
                    it->second.errorMessage = std::move(detail);
                }
                it->second.updatedAtMs = nowEpochMs();
                events.push_back(it->second);
            }
            res.task = it->second;
        }
        if (foundTask || allowRootCascade) {
            cascadeAttachedLocked(taskId, toStop, events);
            collectSatisfiedWaitsLocked(ready);
        }
    }

    if (!foundTask && (!allowRootCascade || toStop.empty())) {
        return failResult<OpResult>(kRpcErrTaskNotFound, kErrTaskNotFound,
                                    "Task not found: " + std::string(taskId));
    }

    stopCascadedChildren(toStop);
    notifyWaitersAndCallbacks(std::move(events), std::move(ready));
    res.ok = true;
    return res;
}

OpResult Orchestrator::completeTask(std::string_view taskId, std::string summary)
{
    return finishTask(taskId, TaskState::Completed, std::move(summary), true);
}

OpResult Orchestrator::failTask(std::string_view taskId, std::string errorMessage)
{
    return finishTask(taskId, TaskState::Failed, std::move(errorMessage), false);
}

OpResult Orchestrator::markWaitingInput(std::string_view taskId)
{
    OpResult res;
    std::vector<TaskRecord> events;
    std::vector<std::pair<WaitCallback, WaitResult>> ready;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_tasks.find(std::string(taskId));
        if (it == m_tasks.end()) {
            return failResult<OpResult>(kRpcErrTaskNotFound, kErrTaskNotFound,
                                        "Task not found: " + std::string(taskId));
        }
        if (isTerminalState(it->second.state)) {
            return failResult<OpResult>(kRpcErrInvalidState, kErrInvalidState,
                                        "Cannot mark terminal task as waiting_input");
        }
        it->second.state = TaskState::WaitingInput;
        it->second.updatedAtMs = nowEpochMs();
        events.push_back(it->second);
        res.task = it->second;
        collectSatisfiedWaitsLocked(ready);
    }

    notifyWaitersAndCallbacks(std::move(events), std::move(ready));
    res.ok = true;
    return res;
}

std::vector<TaskRecord> Orchestrator::onParentTerminated(std::string_view parentTaskId)
{
    std::vector<TaskRecord> toStop;
    std::vector<TaskRecord> events;
    std::vector<std::pair<WaitCallback, WaitResult>> ready;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        cascadeAttachedLocked(parentTaskId, toStop, events);
        collectSatisfiedWaitsLocked(ready);
    }

    stopCascadedChildren(toStop);
    notifyWaitersAndCallbacks(std::move(events), std::move(ready));
    return toStop;
}

void Orchestrator::shutdown()
{
    std::vector<std::pair<WaitCallback, WaitResult>> ready;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_shuttingDown) return;
        m_shuttingDown = true;
        collectSatisfiedWaitsLocked(ready);
    }
    notifyWaitersAndCallbacks({}, std::move(ready));
}

} // namespace castor::orchestration
