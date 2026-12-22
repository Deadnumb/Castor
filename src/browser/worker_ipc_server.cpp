#include "browser/worker_ipc_server.h"

#include <spdlog/spdlog.h>

#include <chrono>
#include <exception>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace castor::browser {
namespace {

/// Messages one writer may have queued; beyond it the shell stopped reading.
constexpr std::size_t kWriteQueueSlots = 64;
/// Pixel bytes one writer may have queued. Frames beyond it are dropped, because the newest one
/// supersedes them anyway, while messages always wait for their turn.
constexpr std::size_t kMaxQueuedBytes = 64u * 1024u * 1024u;
constexpr std::size_t kReadChunkBytes = 16384;
constexpr auto kAcceptRetryDelay = std::chrono::milliseconds(100);
/// Wait of the dispatcher while nothing is pending; a wake cancels it long before.
constexpr auto kIdleWakeHorizon = std::chrono::hours(24 * 365);
constexpr auto kCdpPollInterval = std::chrono::milliseconds(250);
/// Polls of the DevTools endpoint before the worker stops waiting: half a minute.
constexpr int kCdpPollAttempts = 120;
constexpr auto kParentPollInterval = std::chrono::seconds(1);
/// Time a refused shell gets to read its error frame before the worker closes the connection.
constexpr auto kRejectLinger = std::chrono::milliseconds(500);
constexpr auto kRejectLingerStep = std::chrono::milliseconds(50);
constexpr std::uint64_t kDropLogStride = 300;

using WireBuffer = std::vector<std::uint8_t>;

std::shared_ptr<WireBuffer> share(WireBuffer bytes)
{
    return std::make_shared<WireBuffer>(std::move(bytes));
}

/// Names an error code by category and value. The message of a system code comes in the codepage
/// of the operating system, which turns into garbage in a UTF-8 log.
std::string describe(const std::error_code &ec)
{
    return std::string(ec.category().name()) + ":" + std::to_string(ec.value());
}

} // namespace

struct WorkerIpcServer::PendingWrite {
    std::shared_ptr<WireBuffer> bytes;
};

struct WorkerIpcServer::ConnectionState {
    ConnectionState(asio::io_context &io, std::shared_ptr<castor::platform::IpcConnection> connection)
        : conn(std::move(connection)), writes(io, kWriteQueueSlots)
    {
    }

    const std::shared_ptr<castor::platform::IpcConnection> conn;
    WriteChannel writes;
    WireFrameDecoder decoder;
    std::string peer;
    /// Bytes handed to the writer and not taken by it yet.
    std::size_t queuedBytes = 0;
    /// The writer is inside a write, so the message it took last is still on the wire.
    bool writing = false;
    bool greeted = false;
    bool dead = false;
};

WorkerIpcServer::WorkerIpcServer(WorkerController &controller,
                                 IpcTransportFactory transport,
                                 WorkerIpcSettings settings)
    : m_controller(controller)
    , m_transport(std::move(transport))
    , m_settings(std::move(settings))
{
}

WorkerIpcServer::~WorkerIpcServer()
{
    requestStop();
    join();
}

bool WorkerIpcServer::start(std::string &errorOut)
{
    errorOut.clear();
    if (m_running.load(std::memory_order_acquire)) {
        return true;
    }
    m_acceptor = m_transport(m_io, m_settings.endpoint, errorOut);
    if (m_acceptor == nullptr) {
        errorOut = "cannot listen on " + m_settings.endpoint + ": " + errorOut;
        return false;
    }
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread([this] { runThread(); });
    spdlog::info("browser worker: control channel listening on {}", m_settings.endpoint);
    return true;
}

void WorkerIpcServer::startCdpDiscovery(std::uint16_t port)
{
    m_cdpPort = port;
}

void WorkerIpcServer::startParentWatch(std::function<bool()> exited)
{
    m_parentExited = std::move(exited);
}

void WorkerIpcServer::requestStop()
{
    if (!m_running.load(std::memory_order_acquire)) {
        return;
    }
    if (std::this_thread::get_id() == m_thread.get_id()) {
        beginStop();
        return;
    }
    asio::post(m_io, [this] { beginStop(); });
}

void WorkerIpcServer::join()
{
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void WorkerIpcServer::runThread()
{
    asio::co_spawn(m_io, acceptLoop(), asio::detached);
    asio::co_spawn(m_io, dispatcher(), asio::detached);
    if (m_cdpPort != 0) {
        asio::co_spawn(m_io, cdpDiscovery(),
                       asio::bind_cancellation_slot(m_cdpStop.slot(), asio::detached));
    }
    if (m_parentExited) {
        asio::co_spawn(m_io, parentWatch(),
                       asio::bind_cancellation_slot(m_parentStop.slot(), asio::detached));
    }
    m_io.run();
    // Every coroutine returned, so nothing refers to the listener or the connection table.
    m_acceptor.reset();
    m_connections.clear();
    m_running.store(false, std::memory_order_release);
}

void WorkerIpcServer::beginStop()
{
    if (m_stopStarted) {
        return;
    }
    m_stopStarted = true;
    spdlog::info("browser worker: control channel closing");
    m_acceptor->close();
    // Cancelling ends a watcher wherever it waits, inside a probe included.
    m_cdpStop.emit(asio::cancellation_type::terminal);
    m_parentStop.emit(asio::cancellation_type::terminal);
    m_idleTimer.cancel();
    // A shell reads its last messages and closes. One that stays connected loses its connection
    // when the window elapsed, so a silent shell cannot keep the worker process alive.
    m_stopTimer.expires_after(std::chrono::milliseconds(m_settings.stopGraceMs));
    m_stopTimer.async_wait([this](asio::error_code ec) {
        if (ec) {
            return;
        }
        const std::size_t open = openShells();
        if (open != 0) {
            spdlog::warn("browser worker: closing {} shell(s) that stayed connected for the whole "
                         "grace window",
                         open);
            closeConnections();
        }
    });
    // The dispatcher delivers what is pending and hands the connections over to their writers.
    m_wakeTimer.cancel();
}

std::size_t WorkerIpcServer::openShells() const
{
    std::size_t open = 0;
    for (const auto &weak : m_connections) {
        if (const auto state = weak.lock(); state && !state->dead) {
            ++open;
        }
    }
    return open;
}

void WorkerIpcServer::settleStop()
{
    // Without a shell the grace window has nothing to wait for, and its timer would hold the
    // thread back; the message loop runs dry by itself afterwards.
    if (m_stopStarted && openShells() == 0) {
        m_stopTimer.cancel();
    }
}

void WorkerIpcServer::closeConnections()
{
    for (const auto &weak : m_connections) {
        if (const auto state = weak.lock()) {
            finishConnection(state);
        }
    }
}

void WorkerIpcServer::wake()
{
    if (std::this_thread::get_id() == m_thread.get_id()) {
        m_wakeTimer.cancel();
        return;
    }
    // The timer belongs to the server thread, so the cancel runs there.
    asio::post(m_io, [this] { m_wakeTimer.cancel(); });
}

bool WorkerIpcServer::send(const std::shared_ptr<ConnectionState> &state,
                           std::shared_ptr<WireBuffer> bytes,
                           bool reliable)
{
    if (state->dead) {
        return false;
    }
    const std::size_t size = bytes->size();
    const bool overSize = size - castor::protocol::kFrameHeaderBytes > castor::protocol::kMaxFramePayloadBytes;
    if (overSize || (!reliable && state->queuedBytes + size > kMaxQueuedBytes)) {
        ++m_droppedFrames;
        if (m_droppedFrames == 1 || m_droppedFrames % kDropLogStride == 0) {
            spdlog::warn("browser worker: frame of {} bytes not sent (occurrence {})", size, m_droppedFrames);
        }
        // A dropped frame loses nothing, the next one supersedes it. A message that cannot
        // travel at all leaves the shell without an answer it waits for.
        return !reliable;
    }
    state->queuedBytes += size;
    if (!state->writes.try_send(asio::error_code{}, PendingWrite{std::move(bytes)})) {
        state->queuedBytes -= size;
        return !reliable;
    }
    return true;
}

void WorkerIpcServer::reject(const std::shared_ptr<ConnectionState> &state,
                             std::string_view code,
                             std::string message)
{
    spdlog::warn("browser worker: session of {} rejected: {} ({})", state->peer, message, code);
    const std::string body = makeSessionError(code, std::move(message)).dump();
    send(state, share(encodeBytesFrame(castor::protocol::FrameType::Error, body)), true);
}

void WorkerIpcServer::finishConnection(const std::shared_ptr<ConnectionState> &state)
{
    if (state->dead) {
        return;
    }
    state->dead = true;
    state->writes.close();
    state->conn->close();
    if (state->greeted) {
        if (state->queuedBytes != 0) {
            spdlog::debug("browser worker: shell {} disconnected with {} queued byte(s) unsent",
                          state->peer,
                          state->queuedBytes);
        }
        spdlog::info("browser worker: shell disconnected ({})", state->peer);
    }
    settleStop();
}

void WorkerIpcServer::distribute()
{
    const WorkerOutgoing outgoing = m_controller.takeOutgoing();
    if (outgoing.events.empty() && outgoing.frames.empty()) {
        return;
    }
    spdlog::debug("browser worker: delivering {} event(s) and {} frame(s)",
                  outgoing.events.size(),
                  outgoing.frames.size());

    std::vector<std::shared_ptr<WireBuffer>> events;
    events.reserve(outgoing.events.size());
    for (const auto &event : outgoing.events) {
        events.push_back(share(encodeWireFrame(kEventFrameType, event)));
    }
    std::vector<std::shared_ptr<WireBuffer>> frames;
    for (const auto &frame : outgoing.frames) {
        pb::BrowserEnvelope envelope = makeEnvelope();
        *envelope.mutable_frame_ready()->mutable_frame() =
            toProto(frame.surface, frame.pixels.empty() ? nullptr : frame.pixels.data(), frame.pixels.size());
        frames.push_back(share(encodeWireFrame(kEventFrameType, envelope)));
    }

    std::vector<std::shared_ptr<ConnectionState>> shells;
    for (auto it = m_connections.begin(); it != m_connections.end();) {
        const auto state = it->lock();
        if (!state || state->dead) {
            it = m_connections.erase(it);
            continue;
        }
        if (state->greeted) {
            shells.push_back(state);
        }
        ++it;
    }
    for (const auto &state : shells) {
        // A worker that is leaving delivers its messages; frames would only delay them.
        for (const auto &bytes : events) {
            if (!send(state, bytes, true)) {
                finishConnection(state);
                break;
            }
        }
        if (state->dead || m_stopStarted) {
            continue;
        }
        for (const auto &bytes : frames) {
            send(state, bytes, false);
        }
    }
}

void WorkerIpcServer::armIdleTimer()
{
    const auto deadline = m_controller.idleExitDeadline();
    if (!deadline) {
        m_idleTimer.cancel();
        return;
    }
    if (m_idleArmed == deadline) {
        return;
    }
    m_idleArmed = deadline;
    m_idleTimer.expires_at(*deadline);
    const std::uint64_t generation = ++m_idleGeneration;
    m_idleTimer.async_wait([this, generation](asio::error_code ec) {
        // Re-arming cancels the wait that was pending; only the current one may act.
        if (ec || generation != m_idleGeneration || m_stopStarted) {
            return;
        }
        m_idleArmed.reset();
        m_controller.onIdleDeadlineReached();
    });
}

asio::awaitable<void> WorkerIpcServer::acceptLoop()
{
    asio::steady_timer pace(m_io);
    try {
        for (;;) {
            asio::error_code ec;
            std::shared_ptr<castor::platform::IpcConnection> conn = co_await m_acceptor->accept(ec);
            if (conn != nullptr && !ec) {
                auto state = std::make_shared<ConnectionState>(m_io, std::move(conn));
                m_connections.push_back(state);
                asio::co_spawn(m_io, session(state), asio::detached);
                continue;
            }
            if (m_stopStarted || ec == asio::error::operation_aborted) {
                co_return;
            }
            spdlog::warn("browser worker: control channel accept failed: {}", describe(ec));
            pace.expires_after(kAcceptRetryDelay);
            co_await pace.async_wait(asio::as_tuple(asio::use_awaitable));
        }
    } catch (const std::exception &exc) {
        spdlog::error("browser worker: control channel accept loop ended: {}", exc.what());
    }
}

bool WorkerIpcServer::handleFrame(const std::shared_ptr<ConnectionState> &state,
                                  const castor::protocol::Frame &frame)
{
    using castor::protocol::FrameType;
    if (!state->greeted) {
        if (frame.type != FrameType::Hello) {
            reject(state, "ERR_UNAUTHORIZED", "First frame must be Hello");
            return false;
        }
        const castor::json::JsonParseResult hello = castor::json::parseJson(frame.payloadAsString());
        if (!hello.ok || !hello.value.isObject()) {
            reject(state, "ERR_UNAUTHORIZED", "Invalid Hello JSON payload");
            return false;
        }
        if (hello.value.getInt("version", 0) != castor::protocol::kProtocolVersion) {
            reject(state, "ERR_UNAUTHORIZED", "Unsupported protocol version");
            return false;
        }
        const auto ack = share(encodeBytesFrame(
            FrameType::HelloAck, makeHelloAck(m_settings.instance, m_settings.processId).dump()));
        const auto snapshot = share(encodeWireFrame(kEventFrameType, m_controller.makeHello()));
        const bool sent = send(state, ack, true) && send(state, snapshot, true);
        if (!sent) {
            finishConnection(state);
            return false;
        }
        // Set before the dispatcher can run again, so no event overtakes the snapshot.
        state->greeted = true;
        spdlog::info("browser worker: shell connected ({})", state->peer);
        return true;
    }

    switch (frame.type) {
    case FrameType::Ping: {
        const std::string_view payload(reinterpret_cast<const char *>(frame.payload.data()),
                                       frame.payload.size());
        const bool sent =
            send(state, share(encodeBytesFrame(FrameType::Pong, payload, frame.flags, frame.streamId)), true);
        if (!sent) {
            finishConnection(state);
            return false;
        }
        return true;
    }
    case FrameType::RpcRequest: {
        pb::BrowserEnvelope request;
        if (!decodeEnvelope(frame, request)) {
            reject(state, "ERR_BAD_FRAME",
                   "The frame does not carry a browser contract envelope of the supported version");
            return false;
        }
        const auto response = m_controller.handleRequest(request);
        if (response) {
            if (!send(state, share(encodeWireFrame(kResponseFrameType, *response)), true)) {
                finishConnection(state);
                return false;
            }
        }
        return true;
    }
    default:
        reject(state, "ERR_BAD_FRAME", "Only RpcRequest and Ping frames follow Hello");
        return false;
    }
}

asio::awaitable<void> WorkerIpcServer::session(std::shared_ptr<ConnectionState> state)
{
    asio::co_spawn(m_io, writerLoop(state), asio::detached);
    state->peer = state->conn->peerInfo().description;
    // Whether the session ends with an error frame the shell still has to read.
    bool refused = false;
    try {
        std::uint8_t chunk[kReadChunkBytes];
        for (;;) {
            asio::error_code ec;
            const std::size_t bytes = co_await state->conn->asyncReadSome(chunk, sizeof(chunk), ec);
            if (ec || bytes == 0) {
                spdlog::debug("browser worker: shell {} stopped sending ({})",
                              state->peer,
                              bytes == 0 ? "end of stream" : describe(ec));
                break;
            }
            state->decoder.feed(chunk, bytes);
            if (state->decoder.hasError()) {
                reject(state, "ERR_BAD_FRAME", state->decoder.errorMessage());
                refused = true;
                break;
            }
            bool open = true;
            while (open) {
                const auto frame = state->decoder.popFrame();
                if (!frame) {
                    break;
                }
                open = handleFrame(state, *frame);
            }
            // The frames popped above moved the buffer on to a header that feed() has not seen yet.
            if (state->decoder.hasError()) {
                reject(state, "ERR_BAD_FRAME", state->decoder.errorMessage());
                refused = true;
                break;
            }
            if (!open) {
                // handleFrame() rejected the session and sent its error frame.
                refused = true;
                break;
            }
        }
    } catch (const std::exception &exc) {
        spdlog::warn("browser worker: session of {} ended: {}", state->peer, exc.what());
    }
    state->writes.close();

    // The writer hands the error frame to the transport at once, but a local pipe drops whatever
    // the shell has not read once its server end closes. A refused shell therefore gets a moment
    // to read it; a shell that left by itself is closed without a wait.
    if (refused && !state->dead) {
        // The worker closing every connection ends the wait early.
        asio::steady_timer linger(m_io);
        const auto until = std::chrono::steady_clock::now() + kRejectLinger;
        while (!state->dead && std::chrono::steady_clock::now() < until) {
            linger.expires_after(kRejectLingerStep);
            co_await linger.async_wait(asio::as_tuple(asio::use_awaitable));
        }
    }
    finishConnection(state);
}

asio::awaitable<void> WorkerIpcServer::writerLoop(std::shared_ptr<ConnectionState> state)
{
    asio::error_code failure;
    try {
        for (;;) {
            const auto [ec, item] = co_await state->writes.async_receive(asio::as_tuple(asio::use_awaitable));
            if (ec) {
                // The queue ended because the connection is being closed.
                break;
            }
            state->queuedBytes -= item.bytes->size();
            state->writing = true;
            asio::error_code writeEc;
            co_await state->conn->asyncWriteAll(item.bytes->data(), item.bytes->size(), writeEc);
            state->writing = false;
            if (writeEc) {
                failure = writeEc;
                break;
            }
        }
    } catch (const std::exception &exc) {
        spdlog::warn("browser worker: writer of {} ended: {}", state->peer, exc.what());
        failure = asio::error::operation_aborted;
    }
    if (failure) {
        // The shell stopped reading, so nothing it should read follows.
        spdlog::debug("browser worker: writer of {} stopped: {}", state->peer, describe(failure));
        finishConnection(state);
    }
    // Otherwise the write queue was closed by finishConnection(), which owns what happens next.
}

asio::awaitable<void> WorkerIpcServer::dispatcher()
{
    try {
        for (;;) {
            distribute();
            // The sessions stay: a shell may still send a request while the worker leaves, and
            // every shell has to read what it was sent before its connection may close.
            if (m_stopStarted) {
                co_return;
            }
            armIdleTimer();
            m_wakeTimer.expires_after(kIdleWakeHorizon);
            co_await m_wakeTimer.async_wait(asio::as_tuple(asio::use_awaitable));
        }
    } catch (const std::exception &exc) {
        // Without the dispatcher no message leaves the worker, so it cannot serve a shell.
        spdlog::error("browser worker: control channel dispatcher ended: {}", exc.what());
        m_controller.requestExit(ExitReason::EngineFailure);
    }
}

asio::awaitable<void> WorkerIpcServer::cdpDiscovery()
{
    try {
        for (int attempt = 0; attempt < kCdpPollAttempts && !m_stopStarted; ++attempt) {
            if (const auto info = co_await probeCdpEndpoint(m_cdpPort)) {
                if (!m_stopStarted) {
                    m_controller.onCdpEndpointReady(*info);
                }
                co_return;
            }
            m_cdpTimer.expires_after(kCdpPollInterval);
            const auto [ec] = co_await m_cdpTimer.async_wait(asio::as_tuple(asio::use_awaitable));
            // A cancelled wait belongs to a worker that is leaving.
            if (ec || m_stopStarted) {
                co_return;
            }
        }
    } catch (const asio::system_error &exc) {
        // Stopping the worker aborts the probe wherever it waits.
        if (exc.code() != asio::error::operation_aborted || !m_stopStarted) {
            spdlog::warn("browser worker: DevTools endpoint discovery ended: {}", describe(exc.code()));
        }
        co_return;
    } catch (const std::exception &exc) {
        spdlog::warn("browser worker: DevTools endpoint discovery ended: {}", exc.what());
        co_return;
    }
    if (!m_stopStarted) {
        spdlog::warn("browser worker: the DevTools endpoint did not answer on port {}", m_cdpPort);
    }
}

asio::awaitable<void> WorkerIpcServer::parentWatch()
{
    try {
        for (;;) {
            m_parentTimer.expires_after(kParentPollInterval);
            const auto [ec] = co_await m_parentTimer.async_wait(asio::as_tuple(asio::use_awaitable));
            // A cancelled wait belongs to a worker that is leaving.
            if (ec || m_stopStarted) {
                co_return;
            }
            if (m_parentExited()) {
                spdlog::warn("browser worker: the parent process went away; shutting down");
                m_controller.requestExit(ExitReason::ParentExited);
                co_return;
            }
        }
    } catch (const std::exception &exc) {
        spdlog::warn("browser worker: parent watch ended: {}", exc.what());
    }
}

} // namespace castor::browser
