#pragma once

#include "core/git/libgit2_service.h"
#include "core/protocol/protocol_v2.h"
#include "platform/ipc/local_ipc.h"
#include "runtime/scheduler.h"
#include "runtime/session_registry.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace castor::runtime {

struct IpcServerConfig {
    std::string endpoint;
    std::string token;
    std::string instanceName = "default";
    std::uint32_t maxConnections = 64;
};

// Asio co_await Protocol v2 binary IPC server supporting capability-token auth,
// JSON-RPC dispatch, monotonic session event replay/push, and multiplexed terminal I/O.
class IpcServer {
public:
    using RpcHandler = std::function<nlohmann::json(const nlohmann::json &params, const std::string &callerToken)>;
    using AsyncRpcCallback = std::function<void(nlohmann::json)>;
    using AsyncRpcHandler = std::function<void(const nlohmann::json &params,
                                               const std::string &callerToken,
                                               std::uint64_t connectionId,
                                               AsyncRpcCallback done)>;
    using ConnectionClosedHook = std::function<void(std::uint64_t connectionId)>;
    using StopHandler = std::function<void()>;
    using TokenValidator = std::function<bool(std::string_view token)>;

    static constexpr std::size_t kMaxPendingWriteFrames = 4096;

    IpcServer(Scheduler &scheduler,
              SessionRegistry &sessions,
              castor::core::Libgit2Service &git,
              IpcServerConfig config);
    ~IpcServer();

    IpcServer(const IpcServer &) = delete;
    IpcServer &operator=(const IpcServer &) = delete;

    // Registers a custom JSON-RPC method handler (for example, orchestration orch.* endpoints).
    void registerRpcHandler(std::string method, RpcHandler handler);

    // Registers a non-blocking async JSON-RPC handler that runs without occupying worker-pool threads.
    void registerAsyncRpcHandler(std::string method, AsyncRpcHandler handler);

    // Invoked once when an accepted IPC connection finishes closing.
    void setConnectionClosedHook(ConnectionClosedHook hook);

    // Invoked after a `runtime.stop` RPC response has finished writing over the pipe.
    void setStopHandler(StopHandler handler);

    // Optional validator admitting scoped non-root tokens (e.g., depth-1 child orchestration tokens).
    void setExtraTokenValidator(TokenValidator validator);

    bool start(std::string &errorOut);
    void stop();

    bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    const std::string &endpoint() const noexcept { return m_config.endpoint; }
    std::size_t connectionCount() const noexcept { return m_connectionCount.load(std::memory_order_acquire); }

    static bool constantTimeEquals(std::string_view a, std::string_view b) noexcept;

private:
    struct PendingWrite {
        std::vector<std::uint8_t> bytes;
        bool closeAfter = false;
        bool stopServerAfter = false;
    };

    struct ConnectionState : public std::enable_shared_from_this<ConnectionState> {
        std::uint64_t id = 0;
        std::shared_ptr<castor::platform::IpcConnection> conn;
        asio::steady_timer writeSignal;
        std::deque<PendingWrite> writeQueue;
        std::set<std::string> subscribedSessions;
        bool authenticated = false;
        bool isRootToken = false;
        std::string authToken;
        std::atomic<bool> closed{false};

        ConnectionState(asio::io_context &io, std::uint64_t connId, std::shared_ptr<castor::platform::IpcConnection> c)
            : id(connId)
            , conn(std::move(c))
            , writeSignal(io)
        {
            writeSignal.expires_at(asio::steady_timer::time_point::max());
        }
    };

    struct RpcOutcome {
        nlohmann::json envelope;
        bool triggerStop = false;
    };

    asio::awaitable<void> acceptLoop();
    asio::awaitable<void> handleConnection(std::shared_ptr<ConnectionState> state);
    asio::awaitable<void> writerLoop(std::shared_ptr<ConnectionState> state);
    void enqueueFrame(const std::shared_ptr<ConnectionState> &state,
                      std::vector<std::uint8_t> wire,
                      bool closeAfter = false,
                      bool stopServerAfter = false);
    void closeConnection(const std::shared_ptr<ConnectionState> &state);

    void dispatchAsyncRpc(const std::shared_ptr<ConnectionState> &state,
                          const nlohmann::json &id,
                          const nlohmann::json &params,
                          const std::string &callerToken,
                          const AsyncRpcHandler &handler);
    asio::awaitable<RpcOutcome> dispatchRpc(const nlohmann::json &req,
                                            const std::string &defaultToken,
                                            bool isRootToken);
    asio::awaitable<nlohmann::json> dispatchBuiltinRpc(const std::string &method,
                                                       const nlohmann::json &params,
                                                       bool &outTriggerStop);

    std::int64_t uptimeMs() const noexcept;
    void triggerStopCallback();

    Scheduler &m_scheduler;
    SessionRegistry &m_sessions;
    castor::core::Libgit2Service &m_git;
    IpcServerConfig m_config;
    std::chrono::steady_clock::time_point m_startTime;

    std::unique_ptr<castor::platform::IpcServerTransport> m_transport;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopping{false};
    std::atomic<std::uint64_t> m_nextConnId{1};
    std::atomic<std::size_t> m_connectionCount{0};

    mutable std::mutex m_mutex;
    std::map<std::string, RpcHandler> m_customHandlers;
    std::map<std::string, AsyncRpcHandler> m_asyncHandlers;
    std::map<std::uint64_t, std::shared_ptr<ConnectionState>> m_connections;
    ConnectionClosedHook m_connectionClosedHook;
    StopHandler m_stopHandler;
    TokenValidator m_extraTokenValidator;
};

} // namespace castor::runtime
