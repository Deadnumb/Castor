#pragma once

#include "browser/worker_controller.h"
#include "platform/ipc/local_ipc.h"

#include <asio.hpp>
#include <asio/bind_cancellation_slot.hpp>
#include <asio/cancellation_signal.hpp>
#include <asio/experimental/channel.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace castor::browser {

/// Creates the listener of the control channel for |endpoint| on the I/O context.
using IpcTransportFactory = std::function<std::unique_ptr<castor::platform::IpcServerTransport>(
    asio::io_context &io, const std::string &endpoint, std::string &errorOut)>;

struct WorkerIpcSettings {
    std::string endpoint;
    std::string instance;
    std::uint32_t processId = 0;
    /// Time the shells get to read the exit events and to close their connections before the
    /// worker closes them.
    std::uint32_t stopGraceMs = 1500;
};

/// Control-channel endpoint of the worker: handshakes shells and moves contract messages
/// between them and the controller.
///
/// One private thread owns an io_context and with it every connection, timer, and queue below.
/// Other threads reach the thread through asio::post() only.
class WorkerIpcServer {
public:
    /// |controller| and |transport| must outlive the server.
    WorkerIpcServer(WorkerController &controller, IpcTransportFactory transport, WorkerIpcSettings settings);
    ~WorkerIpcServer();

    WorkerIpcServer(const WorkerIpcServer &) = delete;
    WorkerIpcServer &operator=(const WorkerIpcServer &) = delete;

    /// Binds the endpoint and starts the thread. Returns false with a reason in |errorOut|.
    bool start(std::string &errorOut);

    /// Polls GET /json/version until the DevTools endpoint answers and publishes it. Call it
    /// before start().
    void startCdpDiscovery(std::uint16_t port);
    /// Checks |exited| once a second and stops the worker with ExitReason::ParentExited once
    /// it returns true. Call it before start().
    void startParentWatch(std::function<bool()> exited);

    /// Delivers the pending messages to every connected shell, then waits for the shells to
    /// close and lets join() return. Safe from any thread, the server thread included; idempotent.
    void requestStop();
    /// Returns once the server thread ended. Call it before |controller| goes away.
    void join();
    /// Schedules a delivery pass for messages the controller queued. Safe from any thread.
    void wake();

private:
    /// One open connection and its write queue.
    struct ConnectionState;
    /// One message waiting for the writer of its connection.
    struct PendingWrite;

    using WriteChannel = asio::experimental::channel<void(asio::error_code, PendingWrite)>;
    using Clock = std::chrono::steady_clock;

    void runThread();
    /// Server thread. Starts the orderly shutdown: the last delivery pass, then a grace window
    /// in which the shells read what they were sent and close.
    void beginStop();
    std::size_t openShells() const;
    /// Server thread. Ends the grace wait once no shell is connected.
    void settleStop();
    /// Server thread. Closes every shell at once, whether its writer flushed or not.
    void closeConnections();
    /// Server thread. Returns false when the session must end.
    bool handleFrame(const std::shared_ptr<ConnectionState> &state, const castor::protocol::Frame &frame);
    bool send(const std::shared_ptr<ConnectionState> &state,
              std::shared_ptr<std::vector<std::uint8_t>> bytes,
              bool reliable);
    /// Ends the session with a Protocol v2 Error frame and closes the connection once the shell
    /// had a moment to read it.
    void reject(const std::shared_ptr<ConnectionState> &state, std::string_view code, std::string message);
    void finishConnection(const std::shared_ptr<ConnectionState> &state);
    /// Moves the messages and frames of the controller into the write queues.
    void distribute();
    void armIdleTimer();

    asio::awaitable<void> acceptLoop();
    asio::awaitable<void> session(std::shared_ptr<ConnectionState> state);
    asio::awaitable<void> writerLoop(std::shared_ptr<ConnectionState> state);
    asio::awaitable<void> dispatcher();
    asio::awaitable<void> cdpDiscovery();
    asio::awaitable<void> parentWatch();

    WorkerController &m_controller;
    const IpcTransportFactory m_transport;
    const WorkerIpcSettings m_settings;

    asio::io_context m_io;
    asio::steady_timer m_wakeTimer{m_io};
    asio::steady_timer m_idleTimer{m_io};
    asio::steady_timer m_stopTimer{m_io};
    asio::steady_timer m_cdpTimer{m_io};
    asio::steady_timer m_parentTimer{m_io};
    // One signal per watcher: a cancellation slot takes a single operation.
    asio::cancellation_signal m_cdpStop;
    asio::cancellation_signal m_parentStop;
    std::thread m_thread;
    std::unique_ptr<castor::platform::IpcServerTransport> m_acceptor;
    std::vector<std::weak_ptr<ConnectionState>> m_connections;

    std::function<bool()> m_parentExited;
    std::atomic<bool> m_running{false};
    // Server thread only, after the thread started.
    bool m_stopStarted = false;
    std::uint16_t m_cdpPort = 0;
    std::uint64_t m_droppedFrames = 0;
    std::uint64_t m_idleGeneration = 0;
    std::optional<Clock::time_point> m_idleArmed;
};

} // namespace castor::browser
