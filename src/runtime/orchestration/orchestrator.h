#pragma once

#include <asio.hpp>
#include "core/json/json_value.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace castor::orchestration {

// Canonical error codes returned by orchestration operations and JSON-RPC responses.
inline constexpr const char *kErrUnauthorized = "ERR_UNAUTHORIZED";
inline constexpr const char *kErrMaxDepthExceeded = "ERR_MAX_DEPTH_EXCEEDED";
inline constexpr const char *kErrInvalidParams = "ERR_INVALID_PARAMS";
inline constexpr const char *kErrTaskNotFound = "ERR_TASK_NOT_FOUND";
inline constexpr const char *kErrInvalidState = "ERR_INVALID_STATE";
inline constexpr const char *kErrBackendFailure = "ERR_BACKEND_FAILURE";

// JSON-RPC 2.0 numeric codes paired with the string codes above.
inline constexpr int kRpcErrUnauthorized = -32001;
inline constexpr int kRpcErrMaxDepthExceeded = -32002;
inline constexpr int kRpcErrTaskNotFound = -32004;
inline constexpr int kRpcErrInvalidState = -32005;
inline constexpr int kRpcErrBackendFailure = -32006;
inline constexpr int kRpcErrMethodNotFound = -32601;
inline constexpr int kRpcErrInvalidParams = -32602;

inline constexpr int kMaxSpawnDepth = 1;

enum class OrchestrationMode {
    Attached,
    Standalone,
};

enum class TaskState {
    Queued,
    Running,
    WaitingInput,
    Completed,
    Failed,
    Stopped,
    Killed,
};

std::string toString(OrchestrationMode mode);
std::optional<OrchestrationMode> parseOrchestrationMode(std::string_view value);

std::string toString(TaskState state);
std::optional<TaskState> parseTaskState(std::string_view value);
bool isTerminalState(TaskState state) noexcept;

// Scoped capability token issued per session/task to enforce 1-level topology at runtime.
struct OrchestrationToken {
    std::string token;
    std::string ownerTaskId;
    int depth = 0;
    bool canSpawn = false;
};

struct TaskRecord {
    std::string taskId;
    std::string sessionId;
    std::string parentTaskId;
    int depth = 0;
    OrchestrationMode mode = OrchestrationMode::Attached;
    std::string agentType;
    std::string cwd;
    std::string prompt;
    TaskState state = TaskState::Queued;
    std::string resultSummary;
    std::string errorMessage;
    std::int64_t createdAtMs = 0;
    std::int64_t updatedAtMs = 0;
    std::string scopedToken;

    castor::json::JsonValue toJson(bool includeToken = false) const;
};

struct SpawnRequest {
    std::string prompt;
    OrchestrationMode mode = OrchestrationMode::Attached;
    std::string agentType = "codex";
    std::string cwd;
};

struct SpawnResult {
    bool ok = false;
    int rpcCode = 0;
    std::string errorCode;
    std::string errorMessage;
    TaskRecord task;
};

struct OpResult {
    bool ok = false;
    int rpcCode = 0;
    std::string errorCode;
    std::string errorMessage;
    std::optional<TaskRecord> task;
};

struct StatusResult {
    bool ok = false;
    int rpcCode = 0;
    std::string errorCode;
    std::string errorMessage;
    std::vector<TaskRecord> tasks;
};

struct WaitResult {
    bool ok = false;
    bool timedOut = false;
    int rpcCode = 0;
    std::string errorCode;
    std::string errorMessage;
    std::string wakeReason; // "terminal", "waiting_input", "timeout", or "shutdown"
    std::vector<TaskRecord> tasks;
};

using WaitCallback = std::function<void(const WaitResult &)>;

// Runtime backend hooks invoked outside the orchestrator mutex to prevent lock inversion.
struct TaskBackend {
    std::function<bool(const TaskRecord &task, std::string &errorOut)> onSpawn;
    std::function<bool(const TaskRecord &task, std::string_view message, std::string &errorOut)> onSend;
    std::function<bool(const TaskRecord &task, std::string &errorOut)> onStop;
    std::function<bool(const TaskRecord &task, std::string &errorOut)> onKill;
    std::function<void(const TaskRecord &task)> onStateChanged;
};

// Thread-safe event-driven multi-agent orchestrator enforcing a 1-level parent-child tree.
class Orchestrator {
public:
    explicit Orchestrator(TaskBackend backend = {},
                          std::string rootToken = {},
                          std::optional<asio::any_io_executor> executor = std::nullopt);
    ~Orchestrator();

    Orchestrator(const Orchestrator &) = delete;
    Orchestrator &operator=(const Orchestrator &) = delete;

    // Returns the primary root capability token (depth=0, canSpawn=true).
    std::string rootToken() const;

    // Registers an additional root capability token (e.g., the IPC daemon manifest token).
    void registerRootToken(std::string token, std::string ownerTaskId = "root");

    // Constant-time check whether a capability token (root or scoped child) is recognized.
    bool hasToken(std::string_view token) const;

    // Spawns a child task under a root caller. Any caller with depth >= 1 or !canSpawn
    // is rejected with ERR_MAX_DEPTH_EXCEEDED regardless of prompt contents.
    SpawnResult spawn(std::string_view callerToken, const SpawnRequest &request);

    // Delivers a follow-up message to an active task.
    OpResult send(std::string_view callerToken, std::string_view taskId, std::string_view message);

    // Blocks until all requested tasks reach a terminal state (or WaitingInput when
    // wakeOnWaitingInput is true), timeoutMs elapses, or shutdown() runs.
    // Passing timeoutMs == 0 waits without a deadline.
    WaitResult waitForTasks(std::string_view callerToken,
                            const std::vector<std::string> &taskIds,
                            std::uint32_t timeoutMs,
                            bool wakeOnWaitingInput = true);

    // Non-blocking event-driven wait that invokes callback on satisfaction, timeout, or shutdown.
    // Associating ownerTag != 0 allows cancelWaitsForOwner() to drop pending waits on disconnect.
    void waitAsync(std::string_view callerToken,
                   const std::vector<std::string> &taskIds,
                   std::uint32_t timeoutMs,
                   bool wakeOnWaitingInput,
                   WaitCallback callback,
                   std::uint64_t ownerTag = 0);

    // Removes pending asynchronous waits registered by ownerTag (for example, a disconnected client).
    void cancelWaitsForOwner(std::uint64_t ownerTag);

    // Queries one task when taskId is non-empty, or all visible tasks when empty.
    StatusResult status(std::string_view callerToken, std::string_view taskId = {});

    // Requests graceful stop of a task and cascades stop to its attached children.
    OpResult stop(std::string_view callerToken, std::string_view taskId);

    // Forces immediate kill of a task and cascades stop to its attached children.
    OpResult kill(std::string_view callerToken, std::string_view taskId);

    // Backend lifecycle transitions driving event-driven waiters and attached cascades.
    OpResult completeTask(std::string_view taskId, std::string summary = {});
    OpResult failTask(std::string_view taskId, std::string errorMessage);
    OpResult markWaitingInput(std::string_view taskId);

    // Stops and tears down all active Attached children owned by parentTaskId.
    // Standalone children remain unaffected.
    std::vector<TaskRecord> onParentTerminated(std::string_view parentTaskId);

    // Wakes all pending synchronous and asynchronous waiters for clean runtime teardown.
    void shutdown();

    // JSON-RPC dispatcher for orch.spawn, orch.send, orch.wait, orch.status, orch.stop, orch.kill.
    // Returns a result payload object on success, or {"error": {"code", "message", "data": {"errorCode"}}}.
    castor::json::JsonValue handleRpc(std::string_view method,
                                      const castor::json::JsonValue &params,
                                      std::string_view callerToken);

private:
    struct FallbackIo;

    struct PendingWait {
        std::uint64_t id = 0;
        std::uint64_t ownerTag = 0;
        std::vector<std::string> taskIds;
        bool wakeOnWaitingInput = true;
        std::shared_ptr<asio::steady_timer> timer;
        WaitCallback callback;
    };

    struct AuthError {
        int rpcCode = 0;
        const char *errorCode = "";
        std::string message;
    };

    std::optional<OrchestrationToken> authenticateLocked(std::string_view callerToken) const;
    bool canAccessTaskLocked(const OrchestrationToken &auth, const TaskRecord &task) const;
    bool isWaitSatisfiedLocked(const std::vector<std::string> &taskIds,
                               bool wakeOnWaitingInput,
                               std::string &reasonOut) const;
    std::vector<TaskRecord> snapshotTasksLocked(const std::vector<std::string> &taskIds) const;
    void cascadeAttachedLocked(std::string_view parentTaskId,
                               std::vector<TaskRecord> &toStop,
                               std::vector<TaskRecord> &changedEvents);
    void collectSatisfiedWaitsLocked(std::vector<std::pair<WaitCallback, WaitResult>> &ready);
    void notifyWaitersAndCallbacks(std::vector<TaskRecord> &&changedEvents,
                                   std::vector<std::pair<WaitCallback, WaitResult>> &&ready);
    asio::any_io_executor ensureExecutorLocked();
    void onWaitTimeout(std::uint64_t waitId);
    void stopCascadedChildren(const std::vector<TaskRecord> &children) const;
    TaskRecord *findAuthorizedTaskLocked(std::string_view callerToken,
                                         std::string_view taskId,
                                         AuthError &errOut);
    OpResult finishTask(std::string_view taskId,
                        TaskState targetState,
                        std::string detail,
                        bool allowRootCascade);
    OpResult terminateTask(std::string_view callerToken,
                           std::string_view taskId,
                           TaskState targetState,
                           std::string_view reason);
    static std::int64_t nowEpochMs();

    TaskBackend m_backend;
    mutable std::mutex m_mutex;
    bool m_shuttingDown = false;
    std::string m_primaryRootToken;
    std::unordered_map<std::string, OrchestrationToken> m_tokens;
    std::unordered_map<std::string, TaskRecord> m_tasks;
    std::vector<std::string> m_taskOrder;
    std::uint64_t m_nextWaitId = 1;
    std::vector<PendingWait> m_pendingWaits;
    std::optional<asio::any_io_executor> m_executor;
    std::unique_ptr<FallbackIo> m_fallbackIo;
    std::shared_ptr<bool> m_alive;
};

} // namespace castor::orchestration
