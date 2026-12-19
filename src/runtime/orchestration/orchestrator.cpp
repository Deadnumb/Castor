#include "runtime/orchestration/orchestrator.h"

#include "core/protocol/protocol_v2.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace castor::orchestration {

namespace {

constexpr const char *kNestedSpawnRejectedMsg =
    "Nested grandchild spawn is forbidden by runtime topology policy";

bool isValidAgentType(std::string_view agentType) noexcept
{
    return agentType == "codex" || agentType == "claude";
}

} // namespace

std::string toString(OrchestrationMode mode)
{
    switch (mode) {
    case OrchestrationMode::Attached:
        return "attached";
    case OrchestrationMode::Standalone:
        return "standalone";
    }
    return "attached";
}

std::optional<OrchestrationMode> parseOrchestrationMode(std::string_view value)
{
    if (value == "attached") return OrchestrationMode::Attached;
    if (value == "standalone") return OrchestrationMode::Standalone;
    return std::nullopt;
}

std::string toString(TaskState state)
{
    switch (state) {
    case TaskState::Queued:
        return "queued";
    case TaskState::Running:
        return "running";
    case TaskState::WaitingInput:
        return "waiting_input";
    case TaskState::Completed:
        return "completed";
    case TaskState::Failed:
        return "failed";
    case TaskState::Stopped:
        return "stopped";
    case TaskState::Killed:
        return "killed";
    }
    return "queued";
}

std::optional<TaskState> parseTaskState(std::string_view value)
{
    if (value == "queued") return TaskState::Queued;
    if (value == "running") return TaskState::Running;
    if (value == "waiting_input") return TaskState::WaitingInput;
    if (value == "completed") return TaskState::Completed;
    if (value == "failed") return TaskState::Failed;
    if (value == "stopped") return TaskState::Stopped;
    if (value == "killed") return TaskState::Killed;
    return std::nullopt;
}

bool isTerminalState(TaskState state) noexcept
{
    return state == TaskState::Completed ||
           state == TaskState::Failed ||
           state == TaskState::Stopped ||
           state == TaskState::Killed;
}

nlohmann::json TaskRecord::toJson(bool includeToken) const
{
    nlohmann::json obj = {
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
    };
    if (includeToken && !scopedToken.empty()) {
        obj["scopedToken"] = scopedToken;
    }
    return obj;
}

Orchestrator::Orchestrator(TaskBackend backend, std::string rootToken)
    : m_backend(std::move(backend))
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
    stopTimerThread();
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

bool Orchestrator::constantTimeEquals(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size()) return false;
    std::uint8_t diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<std::uint8_t>(a[i] ^ b[i]);
    }
    return diff == 0;
}

std::int64_t Orchestrator::nowEpochMs()
{
    const auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
}

nlohmann::json Orchestrator::makeRpcError(int rpcCode,
                                          std::string_view errorCode,
                                          std::string_view message)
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

std::optional<OrchestrationToken> Orchestrator::authenticateLocked(std::string_view callerToken) const
{
    if (callerToken.empty()) return std::nullopt;
    std::optional<OrchestrationToken> matched;
    for (const auto &[stored, info] : m_tokens) {
        if (constantTimeEquals(stored, callerToken)) {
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
        if (it == m_tasks.end()) {
            continue;
        }
        const TaskState st = it->second.state;
        if (isTerminalState(st)) {
            continue;
        }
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
    const auto now = std::chrono::steady_clock::now();
    std::size_t idx = 0;
    while (idx < m_pendingWaits.size()) {
        PendingWait &pw = m_pendingWaits[idx];
        std::string reason;
        const bool satisfied = isWaitSatisfiedLocked(pw.taskIds, pw.wakeOnWaitingInput, reason);
        const bool timedOut = !satisfied && pw.hasDeadline && now >= pw.deadline;
        if (satisfied || timedOut) {
            WaitResult res;
            res.ok = true;
            res.timedOut = timedOut;
            res.wakeReason = timedOut ? "timeout" : reason;
            res.tasks = snapshotTasksLocked(pw.taskIds);
            ready.emplace_back(std::move(pw.callback), std::move(res));
            m_pendingWaits.erase(m_pendingWaits.begin() + static_cast<std::ptrdiff_t>(idx));
        } else {
            ++idx;
        }
    }
}

void Orchestrator::dispatchStateEvents(const std::vector<TaskRecord> &events) const
{
    if (!m_backend.onStateChanged) return;
    for (const auto &rec : events) {
        m_backend.onStateChanged(rec);
    }
}

void Orchestrator::notifyWaitersAndCallbacks(std::vector<TaskRecord> &&changedEvents,
                                             std::vector<std::pair<WaitCallback, WaitResult>> &&ready)
{
    m_cv.notify_all();
    wakeTimerThread();
    dispatchStateEvents(changedEvents);
    for (auto &[cb, res] : ready) {
        if (cb) cb(res);
    }
}

SpawnResult Orchestrator::spawn(std::string_view callerToken, const SpawnRequest &request)
{
    SpawnResult res;
    if (request.prompt.empty()) {
        res.rpcCode = kRpcErrInvalidParams;
        res.errorCode = kErrInvalidParams;
        res.errorMessage = "Spawn prompt must not be empty";
        return res;
    }
    const std::string agentType = request.agentType.empty() ? "codex" : request.agentType;
    if (!isValidAgentType(agentType)) {
        res.rpcCode = kRpcErrInvalidParams;
        res.errorCode = kErrInvalidParams;
        res.errorMessage = "Unsupported agentType; expected 'codex' or 'claude'";
        return res;
    }

    TaskRecord created;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto authOpt = authenticateLocked(callerToken);
        if (!authOpt.has_value()) {
            res.rpcCode = kRpcErrUnauthorized;
            res.errorCode = kErrUnauthorized;
            res.errorMessage = "Invalid or missing capability token";
            return res;
        }
        const OrchestrationToken &auth = *authOpt;
        // Enforce 1-level parent-child topology strictly via capability token depth.
        if (auth.depth >= kMaxSpawnDepth || !auth.canSpawn) {
            res.rpcCode = kRpcErrMaxDepthExceeded;
            res.errorCode = kErrMaxDepthExceeded;
            res.errorMessage = kNestedSpawnRejectedMsg;
            return res;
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
        res.ok = false;
        res.rpcCode = kRpcErrBackendFailure;
        res.errorCode = kErrBackendFailure;
        res.errorMessage = created.errorMessage;
        res.task = created;
        return res;
    }

    res.ok = true;
    res.task = std::move(created);
    return res;
}

OpResult Orchestrator::send(std::string_view callerToken,
                            std::string_view taskId,
                            std::string_view message)
{
    OpResult res;
    if (taskId.empty() || message.empty()) {
        res.rpcCode = kRpcErrInvalidParams;
        res.errorCode = kErrInvalidParams;
        res.errorMessage = "taskId and message must not be empty";
        return res;
    }

    TaskRecord snapshot;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto authOpt = authenticateLocked(callerToken);
        if (!authOpt.has_value()) {
            res.rpcCode = kRpcErrUnauthorized;
            res.errorCode = kErrUnauthorized;
            res.errorMessage = "Invalid or missing capability token";
            return res;
        }
        const auto it = m_tasks.find(std::string(taskId));
        if (it == m_tasks.end()) {
            res.rpcCode = kRpcErrTaskNotFound;
            res.errorCode = kErrTaskNotFound;
            res.errorMessage = "Task not found: " + std::string(taskId);
            return res;
        }
        if (!canAccessTaskLocked(*authOpt, it->second)) {
            res.rpcCode = kRpcErrUnauthorized;
            res.errorCode = kErrUnauthorized;
            res.errorMessage = "Caller token does not own target task";
            return res;
        }
        if (isTerminalState(it->second.state)) {
            res.rpcCode = kRpcErrInvalidState;
            res.errorCode = kErrInvalidState;
            res.errorMessage = "Cannot send message to a terminal task";
            return res;
        }
        snapshot = it->second;
    }

    std::string backendErr;
    if (m_backend.onSend && !m_backend.onSend(snapshot, message, backendErr)) {
        res.rpcCode = kRpcErrBackendFailure;
        res.errorCode = kErrBackendFailure;
        res.errorMessage = backendErr.empty() ? "Backend send failed" : backendErr;
        return res;
    }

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
    WaitResult res;
    if (taskIds.empty()) {
        res.rpcCode = kRpcErrInvalidParams;
        res.errorCode = kErrInvalidParams;
        res.errorMessage = "At least one taskId is required";
        return res;
    }

    std::unique_lock<std::mutex> lock(m_mutex);
    const auto authOpt = authenticateLocked(callerToken);
    if (!authOpt.has_value()) {
        res.rpcCode = kRpcErrUnauthorized;
        res.errorCode = kErrUnauthorized;
        res.errorMessage = "Invalid or missing capability token";
        return res;
    }
    for (const auto &id : taskIds) {
        const auto it = m_tasks.find(id);
        if (it == m_tasks.end()) {
            res.rpcCode = kRpcErrTaskNotFound;
            res.errorCode = kErrTaskNotFound;
            res.errorMessage = "Task not found: " + id;
            return res;
        }
        if (!canAccessTaskLocked(*authOpt, it->second)) {
            res.rpcCode = kRpcErrUnauthorized;
            res.errorCode = kErrUnauthorized;
            res.errorMessage = "Caller token does not own target task: " + id;
            return res;
        }
    }

    std::string reason;
    auto pred = [&]() { return isWaitSatisfiedLocked(taskIds, wakeOnWaitingInput, reason); };
    bool satisfied = false;
    if (timeoutMs == 0) {
        m_cv.wait(lock, pred);
        satisfied = true;
    } else {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        satisfied = m_cv.wait_until(lock, deadline, pred);
    }

    res.ok = true;
    res.timedOut = !satisfied;
    res.wakeReason = satisfied ? reason : "timeout";
    res.tasks = snapshotTasksLocked(taskIds);
    return res;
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
            immediate = WaitResult{
                .ok = false,
                .rpcCode = kRpcErrUnauthorized,
                .errorCode = kErrUnauthorized,
                .errorMessage = "Invalid or missing capability token",
            };
        } else if (taskIds.empty()) {
            immediate = WaitResult{
                .ok = false,
                .rpcCode = kRpcErrInvalidParams,
                .errorCode = kErrInvalidParams,
                .errorMessage = "At least one taskId is required",
            };
        } else {
            for (const auto &id : taskIds) {
                const auto it = m_tasks.find(id);
                if (it == m_tasks.end()) {
                    immediate = WaitResult{
                        .ok = false,
                        .rpcCode = kRpcErrTaskNotFound,
                        .errorCode = kErrTaskNotFound,
                        .errorMessage = "Task not found: " + id,
                    };
                    break;
                }
                if (!canAccessTaskLocked(*authOpt, it->second)) {
                    immediate = WaitResult{
                        .ok = false,
                        .rpcCode = kRpcErrUnauthorized,
                        .errorCode = kErrUnauthorized,
                        .errorMessage = "Caller token does not own target task: " + id,
                    };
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
                    .wakeReason = reason,
                    .tasks = snapshotTasksLocked(taskIds),
                };
            } else {
                PendingWait pw;
                pw.id = m_nextWaitId++;
                pw.ownerTag = ownerTag;
                pw.taskIds = taskIds;
                pw.wakeOnWaitingInput = wakeOnWaitingInput;
                if (timeoutMs > 0) {
                    pw.hasDeadline = true;
                    pw.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
                }
                pw.callback = std::move(callback);
                const bool needsTimer = pw.hasDeadline;
                m_pendingWaits.push_back(std::move(pw));
                if (needsTimer) {
                    ensureTimerThreadLocked();
                    wakeTimerThread();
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
    bool removedDeadline = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = std::remove_if(m_pendingWaits.begin(), m_pendingWaits.end(),
                                 [ownerTag, &removedDeadline](const PendingWait &pw) {
                                     if (pw.ownerTag == ownerTag) {
                                         if (pw.hasDeadline) removedDeadline = true;
                                         return true;
                                     }
                                     return false;
                                 });
        m_pendingWaits.erase(it, m_pendingWaits.end());
    }
    if (removedDeadline) {
        wakeTimerThread();
    }
}

void Orchestrator::ensureTimerThreadLocked()
{
    std::lock_guard<std::mutex> tlock(m_timerMutex);
    if (m_timerRunning) return;
    m_timerStop = false;
    m_timerRunning = true;
    m_timerThread = std::thread([this]() { timerThreadLoop(); });
}

void Orchestrator::wakeTimerThread()
{
    {
        std::lock_guard<std::mutex> tlock(m_timerMutex);
        ++m_timerEpoch;
    }
    m_timerCv.notify_all();
}

void Orchestrator::timerThreadLoop()
{
    for (;;) {
        std::uint64_t seenEpoch = 0;
        {
            std::lock_guard<std::mutex> tlock(m_timerMutex);
            seenEpoch = m_timerEpoch;
        }

        std::optional<std::chrono::steady_clock::time_point> nextDeadline;
        std::vector<std::pair<WaitCallback, WaitResult>> ready;

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            collectSatisfiedWaitsLocked(ready);
            for (const auto &pw : m_pendingWaits) {
                if (!pw.hasDeadline) continue;
                if (!nextDeadline.has_value() || pw.deadline < *nextDeadline) {
                    nextDeadline = pw.deadline;
                }
            }
        }

        for (auto &[cb, res] : ready) {
            if (cb) cb(res);
        }

        std::unique_lock<std::mutex> tlock(m_timerMutex);
        auto wakePred = [&]() { return m_timerStop || m_timerEpoch != seenEpoch; };
        if (wakePred()) {
            if (m_timerStop) return;
            continue;
        }
        if (nextDeadline.has_value()) {
            m_timerCv.wait_until(tlock, *nextDeadline, wakePred);
        } else {
            m_timerCv.wait(tlock, wakePred);
        }
        if (m_timerStop) return;
    }
}

void Orchestrator::stopTimerThread()
{
    {
        std::lock_guard<std::mutex> tlock(m_timerMutex);
        if (!m_timerRunning) return;
        m_timerStop = true;
        ++m_timerEpoch;
    }
    m_timerCv.notify_all();
    if (m_timerThread.joinable()) {
        m_timerThread.join();
    }
    std::lock_guard<std::mutex> tlock(m_timerMutex);
    m_timerRunning = false;
}

StatusResult Orchestrator::status(std::string_view callerToken, std::string_view taskId)
{
    StatusResult res;
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto authOpt = authenticateLocked(callerToken);
    if (!authOpt.has_value()) {
        res.rpcCode = kRpcErrUnauthorized;
        res.errorCode = kErrUnauthorized;
        res.errorMessage = "Invalid or missing capability token";
        return res;
    }

    if (!taskId.empty()) {
        const auto it = m_tasks.find(std::string(taskId));
        if (it == m_tasks.end()) {
            res.rpcCode = kRpcErrTaskNotFound;
            res.errorCode = kErrTaskNotFound;
            res.errorMessage = "Task not found: " + std::string(taskId);
            return res;
        }
        if (!canAccessTaskLocked(*authOpt, it->second)) {
            res.rpcCode = kRpcErrUnauthorized;
            res.errorCode = kErrUnauthorized;
            res.errorMessage = "Caller token does not own target task";
            return res;
        }
        res.tasks.push_back(it->second);
    } else {
        for (const auto &id : m_taskOrder) {
            const auto it = m_tasks.find(id);
            if (it == m_tasks.end()) continue;
            if (canAccessTaskLocked(*authOpt, it->second)) {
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
    OpResult res;
    if (taskId.empty()) {
        res.rpcCode = kRpcErrInvalidParams;
        res.errorCode = kErrInvalidParams;
        res.errorMessage = "taskId must not be empty";
        return res;
    }

    TaskRecord target;
    std::vector<TaskRecord> toStop;
    std::vector<TaskRecord> events;
    std::vector<std::pair<WaitCallback, WaitResult>> ready;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto authOpt = authenticateLocked(callerToken);
        if (!authOpt.has_value()) {
            res.rpcCode = kRpcErrUnauthorized;
            res.errorCode = kErrUnauthorized;
            res.errorMessage = "Invalid or missing capability token";
            return res;
        }
        const auto it = m_tasks.find(std::string(taskId));
        if (it == m_tasks.end()) {
            res.rpcCode = kRpcErrTaskNotFound;
            res.errorCode = kErrTaskNotFound;
            res.errorMessage = "Task not found: " + std::string(taskId);
            return res;
        }
        if (!canAccessTaskLocked(*authOpt, it->second)) {
            res.rpcCode = kRpcErrUnauthorized;
            res.errorCode = kErrUnauthorized;
            res.errorMessage = "Caller token does not own target task";
            return res;
        }

        if (!isTerminalState(it->second.state)) {
            it->second.state = targetState;
            if (!reason.empty()) {
                it->second.errorMessage = std::string(reason);
            }
            it->second.updatedAtMs = nowEpochMs();
            events.push_back(it->second);
        }
        target = it->second;
        cascadeAttachedLocked(target.taskId, toStop, events);
        collectSatisfiedWaitsLocked(ready);
    }

    std::string backendErr;
    bool backendOk = true;
    if (targetState == TaskState::Killed) {
        if (m_backend.onKill) {
            backendOk = m_backend.onKill(target, backendErr);
        }
    } else {
        if (m_backend.onStop) {
            backendOk = m_backend.onStop(target, backendErr);
        }
    }
    if (m_backend.onStop) {
        for (const auto &child : toStop) {
            std::string childErr;
            (void)m_backend.onStop(child, childErr);
        }
    }

    notifyWaitersAndCallbacks(std::move(events), std::move(ready));

    if (!backendOk) {
        res.rpcCode = kRpcErrBackendFailure;
        res.errorCode = kErrBackendFailure;
        res.errorMessage = backendErr.empty() ? "Backend termination failed" : backendErr;
        res.task = target;
        return res;
    }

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

OpResult Orchestrator::completeTask(std::string_view taskId, std::string summary)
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
                it->second.state = TaskState::Completed;
                it->second.resultSummary = std::move(summary);
                it->second.updatedAtMs = nowEpochMs();
                events.push_back(it->second);
            }
            res.task = it->second;
        }
        // Cascade attached children even when taskId is a root owner with no TaskRecord entry.
        cascadeAttachedLocked(taskId, toStop, events);
        collectSatisfiedWaitsLocked(ready);
    }

    if (!foundTask && toStop.empty()) {
        res.rpcCode = kRpcErrTaskNotFound;
        res.errorCode = kErrTaskNotFound;
        res.errorMessage = "Task not found: " + std::string(taskId);
        return res;
    }

    if (m_backend.onStop) {
        for (const auto &child : toStop) {
            std::string err;
            (void)m_backend.onStop(child, err);
        }
    }

    notifyWaitersAndCallbacks(std::move(events), std::move(ready));
    res.ok = true;
    return res;
}

OpResult Orchestrator::failTask(std::string_view taskId, std::string errorMessage)
{
    OpResult res;
    std::vector<TaskRecord> toStop;
    std::vector<TaskRecord> events;
    std::vector<std::pair<WaitCallback, WaitResult>> ready;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_tasks.find(std::string(taskId));
        if (it == m_tasks.end()) {
            res.rpcCode = kRpcErrTaskNotFound;
            res.errorCode = kErrTaskNotFound;
            res.errorMessage = "Task not found: " + std::string(taskId);
            return res;
        }
        if (!isTerminalState(it->second.state)) {
            it->second.state = TaskState::Failed;
            it->second.errorMessage = std::move(errorMessage);
            it->second.updatedAtMs = nowEpochMs();
            events.push_back(it->second);
        }
        res.task = it->second;
        cascadeAttachedLocked(taskId, toStop, events);
        collectSatisfiedWaitsLocked(ready);
    }

    if (m_backend.onStop) {
        for (const auto &child : toStop) {
            std::string err;
            (void)m_backend.onStop(child, err);
        }
    }

    notifyWaitersAndCallbacks(std::move(events), std::move(ready));
    res.ok = true;
    return res;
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
            res.rpcCode = kRpcErrTaskNotFound;
            res.errorCode = kErrTaskNotFound;
            res.errorMessage = "Task not found: " + std::string(taskId);
            return res;
        }
        if (isTerminalState(it->second.state)) {
            res.rpcCode = kRpcErrInvalidState;
            res.errorCode = kErrInvalidState;
            res.errorMessage = "Cannot mark terminal task as waiting_input";
            return res;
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

    if (m_backend.onStop) {
        for (const auto &child : toStop) {
            std::string err;
            (void)m_backend.onStop(child, err);
        }
    }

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

nlohmann::json Orchestrator::handleRpc(std::string_view method,
                                       const nlohmann::json &params,
                                       std::string_view callerToken)
{
    if (!params.is_object() && !params.is_null()) {
        return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "params must be a JSON object");
    }
    const nlohmann::json obj = params.is_object() ? params : nlohmann::json::object();

    if (method == "orch.spawn") {
        if (!obj.contains("prompt") || !obj["prompt"].is_string()) {
            return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Missing string field 'prompt'");
        }
        SpawnRequest req;
        req.prompt = obj["prompt"].get<std::string>();
        if (obj.contains("mode")) {
            if (!obj["mode"].is_string()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Field 'mode' must be a string");
            }
            const auto modeOpt = parseOrchestrationMode(obj["mode"].get<std::string>());
            if (!modeOpt.has_value()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Invalid mode; expected 'attached' or 'standalone'");
            }
            req.mode = *modeOpt;
        }
        if (obj.contains("agentType")) {
            if (!obj["agentType"].is_string()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Field 'agentType' must be a string");
            }
            req.agentType = obj["agentType"].get<std::string>();
        }
        if (obj.contains("cwd")) {
            if (!obj["cwd"].is_string()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Field 'cwd' must be a string");
            }
            req.cwd = obj["cwd"].get<std::string>();
        }
        const SpawnResult res = spawn(callerToken, req);
        if (!res.ok) {
            return makeRpcError(res.rpcCode, res.errorCode, res.errorMessage);
        }
        // Return scopedToken strictly at top level of the root spawn response, never on taskRecord.
        nlohmann::json out = {{"task", res.task.toJson(false)}};
        if (!res.task.scopedToken.empty()) {
            out["scopedToken"] = res.task.scopedToken;
        }
        return out;
    }

    if (method == "orch.send") {
        if (!obj.contains("taskId") || !obj["taskId"].is_string() ||
            !obj.contains("message") || !obj["message"].is_string()) {
            return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Missing string fields 'taskId' and 'message'");
        }
        const OpResult res = send(callerToken,
                                  obj["taskId"].get<std::string>(),
                                  obj["message"].get<std::string>());
        if (!res.ok) {
            return makeRpcError(res.rpcCode, res.errorCode, res.errorMessage);
        }
        return {{"task", res.task.has_value() ? res.task->toJson(false) : nlohmann::json(nullptr)}};
    }

    if (method == "orch.wait") {
        if (!obj.contains("taskIds") || !obj["taskIds"].is_array()) {
            return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Missing array field 'taskIds'");
        }
        std::vector<std::string> taskIds;
        taskIds.reserve(obj["taskIds"].size());
        for (const auto &entry : obj["taskIds"]) {
            if (!entry.is_string() || entry.get<std::string>().empty()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Each entry in 'taskIds' must be a non-empty string");
            }
            taskIds.push_back(entry.get<std::string>());
        }
        std::uint32_t timeoutMs = 0;
        if (obj.contains("timeoutMs")) {
            const auto &tVal = obj["timeoutMs"];
            if (tVal.is_number_unsigned()) {
                const auto u = tVal.get<std::uint64_t>();
                if (u > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
                    return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Field 'timeoutMs' is out of range");
                }
                timeoutMs = static_cast<std::uint32_t>(u);
            } else if (tVal.is_number_integer()) {
                const auto s = tVal.get<std::int64_t>();
                if (s < 0 || static_cast<std::uint64_t>(s) > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
                    return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Field 'timeoutMs' must be a non-negative uint32");
                }
                timeoutMs = static_cast<std::uint32_t>(s);
            } else {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Field 'timeoutMs' must be a non-negative integer");
            }
        }
        bool wakeOnWaitingInput = true;
        if (obj.contains("wakeOnWaitingInput")) {
            if (!obj["wakeOnWaitingInput"].is_boolean()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Field 'wakeOnWaitingInput' must be a boolean");
            }
            wakeOnWaitingInput = obj["wakeOnWaitingInput"].get<bool>();
        }
        const WaitResult res = waitForTasks(callerToken, taskIds, timeoutMs, wakeOnWaitingInput);
        if (!res.ok) {
            return makeRpcError(res.rpcCode, res.errorCode, res.errorMessage);
        }
        nlohmann::json tasks = nlohmann::json::array();
        for (const auto &t : res.tasks) {
            tasks.push_back(t.toJson(false));
        }
        return {
            {"timedOut", res.timedOut},
            {"wakeReason", res.wakeReason},
            {"tasks", std::move(tasks)},
        };
    }

    if (method == "orch.status") {
        std::string taskId;
        if (obj.contains("taskId") && !obj["taskId"].is_null()) {
            if (!obj["taskId"].is_string()) {
                return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Field 'taskId' must be a string");
            }
            taskId = obj["taskId"].get<std::string>();
        }
        const StatusResult res = status(callerToken, taskId);
        if (!res.ok) {
            return makeRpcError(res.rpcCode, res.errorCode, res.errorMessage);
        }
        nlohmann::json tasks = nlohmann::json::array();
        for (const auto &t : res.tasks) {
            tasks.push_back(t.toJson(false));
        }
        return {{"tasks", std::move(tasks)}};
    }

    if (method == "orch.stop") {
        if (!obj.contains("taskId") || !obj["taskId"].is_string()) {
            return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Missing string field 'taskId'");
        }
        const OpResult res = stop(callerToken, obj["taskId"].get<std::string>());
        if (!res.ok) {
            return makeRpcError(res.rpcCode, res.errorCode, res.errorMessage);
        }
        return {{"task", res.task.has_value() ? res.task->toJson(false) : nlohmann::json(nullptr)}};
    }

    if (method == "orch.kill") {
        if (!obj.contains("taskId") || !obj["taskId"].is_string()) {
            return makeRpcError(kRpcErrInvalidParams, kErrInvalidParams, "Missing string field 'taskId'");
        }
        const OpResult res = kill(callerToken, obj["taskId"].get<std::string>());
        if (!res.ok) {
            return makeRpcError(res.rpcCode, res.errorCode, res.errorMessage);
        }
        return {{"task", res.task.has_value() ? res.task->toJson(false) : nlohmann::json(nullptr)}};
    }

    return makeRpcError(kRpcErrMethodNotFound, kErrInvalidParams, "Unknown orchestration method: " + std::string(method));
}

} // namespace castor::orchestration
