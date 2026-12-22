#include "runtime_terminal_transport.h"

#include "core/json/json_value.h"
#include "core/protocol/protocol_v2.h"
#include "terminal_item.h"

#include <utility>

// ---------------------------------------------------------------------------
// TerminalItem runtime-backend glue.
//
// Lives beside the transport (instead of in terminal_item.cpp) so the item's
// translation unit stays inside its line budget. Everything here runs on the
// GUI thread except the output callback, which arrives on the transport worker
// thread and only touches the thread-safe terminal buffer plus the atomic
// frame-dirty coalescer.
// ---------------------------------------------------------------------------

void TerminalItem::ensureRuntimeTransport()
{
    if (m_transport) return;
    m_transport = std::make_unique<RuntimeTerminalTransport>(this);
    m_transport->setOutputCallback([this](const std::uint8_t *data, std::size_t len) {
        m_buffer->feed(reinterpret_cast<const char *>(data), len);
        scheduleFrameFlush();
    });
    connect(m_transport.get(), &RuntimeTerminalTransport::attached,
            this, &TerminalItem::runtimeAttachSucceeded);
    connect(m_transport.get(), &RuntimeTerminalTransport::attachFailed,
            this, &TerminalItem::runtimeAttachFailed);
}

bool TerminalItem::startRuntimeShell(int ptyCols, int ptyRows)
{
    ensureRuntimeTransport();
    if (!m_transport) return false;
    m_transport->attachOrCreate(m_runtimeSessionId.toStdString(),
                                m_title.toStdString(),
                                m_workingDir.toStdString(),
                                ptyCols,
                                ptyRows,
                                m_shellCommand.toStdString());
    return true;
}

void TerminalItem::detachSession()
{
    m_runtimeBackendDown = false;
    if (!runtimeActive()) return;
    m_runtimeAttached = false;
    m_transport->detach();
}

bool TerminalItem::stopRuntimeSession()
{
    if (!runtimeActive()) return false;
    m_runtimeAttached = false;
    m_runtimeBackendDown = false;
    m_transport->stopAndKill();
    return true;
}

void TerminalItem::setRuntimeSessionId(const QString &id)
{
    if (m_runtimeSessionId == id) return;
    m_runtimeSessionId = id;
    if (!id.isEmpty() && !m_useRuntimeBackend) {
        m_useRuntimeBackend = true;
        emit useRuntimeBackendChanged();
    }
    emit runtimeSessionIdChanged();
}

void TerminalItem::setUseRuntimeBackend(bool on)
{
    if (m_useRuntimeBackend == on) return;
    m_useRuntimeBackend = on;
    if (on) m_runtimeBackendDown = false;
    emit useRuntimeBackendChanged();
}

void TerminalItem::runtimeAttachSucceeded(const QString &runtimeId, int streamId, int cols, int rows)
{
    Q_UNUSED(streamId);
    Q_UNUSED(cols);
    Q_UNUSED(rows);
    const bool localShellWon = m_runtimeBackendDown;
    if (m_runtimeSessionId != runtimeId) {
        m_runtimeSessionId = runtimeId;
        emit runtimeSessionIdChanged();
    }
    m_runtimeBackendDown = false;
    if (localShellWon) {
        // The seamless local fallback already started a shell; release the late link.
        detachSession();
        return;
    }
    m_runtimeAttached = true;
    if (!m_running) {
        m_running = true;
        emit runningChanged();
    }
    update();
}

void TerminalItem::runtimeAttachFailed(const QString &reason)
{
    Q_UNUSED(reason);
    if (m_runtimeAttached || m_runtimeBackendDown || !m_useRuntimeBackend) return;
    // Runtime unreachable: degrade to the local ConPTY so standalone usage and
    // --self-test flows keep working without a daemon.
    m_runtimeBackendDown = true;
    m_transport.reset();
    startShell(m_workingDir, m_shellCommand);
}

namespace {

constexpr std::uint32_t kFrameTimeoutMs = 250;
constexpr std::uint32_t kRpcTimeoutMs = 3000;
constexpr std::uint32_t kKillRpcTimeoutMs = 3000;
constexpr std::uint32_t kSendTimeoutMs = 2000;
constexpr std::size_t kCreditBatchBytes = 16u * 1024u;

castor::protocol::Frame jsonFrame(castor::protocol::FrameType type, const castor::json::JsonValue &body)
{
    castor::protocol::Frame frame;
    frame.type = type;
    const std::string dump = body.dump();
    frame.payload.assign(dump.begin(), dump.end());
    return frame;
}

castor::protocol::Frame rawFrame(castor::protocol::FrameType type,
                                 const char *data,
                                 std::size_t len,
                                 std::uint32_t streamId)
{
    castor::protocol::Frame frame;
    frame.type = type;
    frame.streamId = streamId;
    frame.flags = castor::protocol::kFlagRawBinary;
    frame.payload.assign(reinterpret_cast<const std::uint8_t *>(data),
                         reinterpret_cast<const std::uint8_t *>(data) + len);
    return frame;
}

} // namespace

RuntimeTerminalTransport::RuntimeTerminalTransport(QObject *parent)
    : QObject(parent)
{
}

RuntimeTerminalTransport::~RuntimeTerminalTransport()
{
    // Detach is the safe teardown default: never kills the remote shell by accident.
    detach();
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void RuntimeTerminalTransport::setOutputCallback(OutputCallback callback)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_output = std::move(callback);
}

void RuntimeTerminalTransport::attachOrCreate(const std::string &sessionId,
                                              const std::string &title,
                                              const std::string &cwd,
                                              int cols,
                                              int rows,
                                              const std::string &command)
{
    if (m_worker.joinable()) {
        m_quitRequested.store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_queue.clear();
            m_queue.push_back(WorkerTask{WorkerCommand::Quit});
        }
        m_worker.join();
    }
    m_linkReady.store(false, std::memory_order_release);
    m_active.store(false, std::memory_order_release);
    m_quitRequested.store(false, std::memory_order_release);
    m_streamId.store(0, std::memory_order_release);
    m_boundSessionId.clear();
    m_worker = std::thread(&RuntimeTerminalTransport::runWorker, this,
                           sessionId, title, cwd, cols, rows, command);
}

void RuntimeTerminalTransport::pushTask(WorkerTask task)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_queue.push_back(task);
}

void RuntimeTerminalTransport::writeInput(const QByteArray &bytes)
{
    if (bytes.isEmpty() || !m_linkReady.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(m_sendMutex);
    if (!m_client) return;
    std::string err;
    // Caller-thread write path keeps keystroke latency off the worker queue;
    // the pipe is full-duplex so a concurrent write while the worker reads is safe.
    (void)m_client->sendFrame(
        rawFrame(castor::protocol::FrameType::TerminalInput,
                 bytes.constData(), static_cast<std::size_t>(bytes.size()), m_streamId.load(std::memory_order_acquire)),
        err, kSendTimeoutMs);
}

void RuntimeTerminalTransport::resize(int cols, int rows)
{
    if (!m_linkReady.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(m_sendMutex);
    if (!m_client) return;
    std::string err;
    (void)m_client->sendFrame(
        jsonFrame(castor::protocol::FrameType::TerminalResize,
                  castor::json::JsonValue::object({{"cols", cols}, {"rows", rows}})),
        err, kSendTimeoutMs);
}

void RuntimeTerminalTransport::detach()
{
    if (!m_active.exchange(false, std::memory_order_acq_rel)) return;
    m_linkReady.store(false, std::memory_order_release);
    m_quitRequested.store(true, std::memory_order_release);
    pushTask(WorkerTask{WorkerCommand::Detach});
}

void RuntimeTerminalTransport::stopAndKill()
{
    if (!m_active.exchange(false, std::memory_order_acq_rel)) return;
    m_linkReady.store(false, std::memory_order_release);
    m_quitRequested.store(true, std::memory_order_release);
    pushTask(WorkerTask{WorkerCommand::KillAndQuit});
}

void RuntimeTerminalTransport::runWorker(std::string sessionId, std::string title,
                                         std::string cwd, int cols, int rows,
                                         std::string command)
{
    m_active.store(true, std::memory_order_release);

    auto client = castor::ipc::createLocalIpcClient(castor::ipc::resolveEndpointConfig({}));
    if (!client) {
        emit attachFailed(QStringLiteral("runtime IPC client unavailable"));
        m_active.store(false, std::memory_order_release);
        return;
    }

    std::string err;
    if (!client->connect(err) || !client->hello("castor-terminal", err)) {
        emit attachFailed(QString::fromStdString(err.empty() ? "runtime not reachable" : err));
        m_active.store(false, std::memory_order_release);
        return;
    }

    std::uint32_t streamId = 0;
    int remoteCols = cols;
    int remoteRows = rows;
    if (!handshakeAttachOrAttachOrCreate(*client, sessionId, title, cwd, cols, rows,
                                         command, streamId, remoteCols, remoteRows, err)) {
        emit attachFailed(QString::fromStdString(err));
        m_active.store(false, std::memory_order_release);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_sendMutex);
        m_client = std::move(client);
    }
    m_streamId.store(streamId, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_boundSessionId = sessionId;
    }
    m_active.store(true, std::memory_order_release);
    m_linkReady.store(true, std::memory_order_release);
    emit attached(QString::fromStdString(sessionId), static_cast<int>(streamId), remoteCols, remoteRows);

    // Reader loop: deliver TerminalOutput to the pane, return flow credit for
    // consumed bytes, and service detach/kill/quit tasks between frames.
    std::size_t uncreditedBytes = 0;
    while (!m_quitRequested.load(std::memory_order_acquire)) {
        WorkerTask task;
        bool hasTask = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_queue.empty()) {
                task = m_queue.front();
                m_queue.pop_front();
                hasTask = true;
            }
        }
        if (hasTask) {
            if (task.kind == WorkerCommand::Detach) {
                std::lock_guard<std::mutex> sendLock(m_sendMutex);
                (void)m_client->rpcCall("terminal.detach",
                                        castor::json::JsonValue::object({{"sessionId", sessionId}}),
                                        kRpcTimeoutMs);
                break;
            }
            if (task.kind == WorkerCommand::KillAndQuit) {
                std::lock_guard<std::mutex> sendLock(m_sendMutex);
                (void)m_client->rpcCall("session.kill",
                                        castor::json::JsonValue::object({{"sessionId", sessionId}}),
                                        kKillRpcTimeoutMs);
                break;
            }
            break; // WorkerCommand::Quit
        }

        bool timedOut = false;
        auto frame = m_client->recvFrame(kFrameTimeoutMs, timedOut, err);
        if (frame.has_value()) {
            OutputCallback cb;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                cb = m_output;
            }
            if (frame->type == castor::protocol::FrameType::TerminalOutput && cb) {
                cb(frame->payload.data(), frame->payload.size());
                uncreditedBytes += frame->payload.size();
                if (uncreditedBytes >= kCreditBatchBytes) {
                    std::lock_guard<std::mutex> sendLock(m_sendMutex);
                    (void)m_client->sendFrame(
                        jsonFrame(castor::protocol::FrameType::FlowCredit,
                                  castor::json::JsonValue::object({
                                      {"streamId", streamId},
                                      {"bytes", static_cast<std::uint64_t>(uncreditedBytes)},
                                  })),
                        err, kSendTimeoutMs);
                    uncreditedBytes = 0;
                }
            }
        } else if (!timedOut) {
            // Runtime closed the pipe; surface the loss so the pane can adapt.
            m_linkReady.store(false, std::memory_order_release);
            m_quitRequested.store(true, std::memory_order_release);
            emit attachFailed(QStringLiteral("runtime connection lost"));
        }
    }

    m_linkReady.store(false, std::memory_order_release);
    m_active.store(false, std::memory_order_release);
}

bool RuntimeTerminalTransport::handshakeAttachOrAttachOrCreate(
    castor::ipc::LocalIpcClient &client,
    std::string &sessionId,
    const std::string &title,
    const std::string &cwd,
    int cols,
    int rows,
    const std::string &command,
    std::uint32_t &streamIdOut,
    int &colsOut,
    int &rowsOut,
    std::string &errorOut)
{
    auto attach = [&](const std::string &targetSession) -> bool {
        const auto res = client.rpcCall(
            "terminal.attach",
            castor::json::JsonValue::object({{"sessionId", targetSession}}),
            kRpcTimeoutMs);
        if (!res.ok) {
            errorOut = res.errorMessage.empty() ? res.errorCodeStr : res.errorMessage;
            return false;
        }
        sessionId = res.result.getString("sessionId", targetSession);
        streamIdOut = static_cast<std::uint32_t>(res.result.getUInt64("streamId", 0));
        colsOut = res.result.getInt("cols", cols);
        rowsOut = res.result.getInt("rows", rows);
        return streamIdOut > 0;
    };

    if (!sessionId.empty() && attach(sessionId)) {
        return true;
    }

    const auto created = client.rpcCall(
        "terminal.create",
        castor::json::JsonValue::object({
            {"title", title},
            {"cwd", cwd},
            {"cols", cols},
            {"rows", rows},
            {"command", command},
            {"spawnPty", true},
        }),
        kRpcTimeoutMs);
    if (!created.ok) {
        errorOut = created.errorMessage.empty() ? created.errorCodeStr : created.errorMessage;
        return false;
    }
    const std::string newId = created.result.getString("id");
    if (newId.empty()) {
        errorOut = "terminal.create returned no session id";
        return false;
    }
    if (!attach(newId)) {
        // Orphaned record without a pane; clean it up quietly.
        (void)client.rpcCall("session.kill",
                             castor::json::JsonValue::object({{"sessionId", newId}}),
                             kKillRpcTimeoutMs);
        return false;
    }
    return true;
}
