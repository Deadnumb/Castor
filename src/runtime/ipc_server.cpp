#include "runtime/ipc_server.h"

#include "platform/process/process_info.h"
#include "runtime/builtin_rpc.h"

#include <asio/experimental/channel.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <utility>

namespace castor::runtime {

using castor::json::JsonValue;

namespace {

using rpc_json::getBool;
using rpc_json::getInt;
using rpc_json::getString;
using rpc_json::getUInt32;
using rpc_json::getUInt64;

} // namespace

struct IpcServer::PendingWrite {
    std::vector<std::uint8_t> bytes;
    bool closeAfter = false;
    bool stopServerAfter = false;
};

struct IpcServer::ConnectionState : public std::enable_shared_from_this<ConnectionState> {
    using WriteChannel = asio::experimental::channel<void(asio::error_code, PendingWrite)>;

    std::uint64_t id = 0;
    std::shared_ptr<castor::platform::IpcConnection> conn;
    WriteChannel writeChannel;
    std::set<std::string> subscribedSessions;
    bool authenticated = false;
    bool isRootToken = false;
    std::string authToken;
    std::atomic<bool> closed{false};

    ConnectionState(asio::io_context &io,
                    std::uint64_t connId,
                    std::shared_ptr<castor::platform::IpcConnection> c)
        : id(connId)
        , conn(std::move(c))
        , writeChannel(io, kMaxPendingWriteFrames)
    {
    }
};

IpcServer::IpcServer(Scheduler &scheduler,
                     SessionRegistry &sessions,
                     castor::core::Libgit2Service &git,
                     IpcServerConfig config)
    : m_scheduler(scheduler)
    , m_sessions(sessions)
    , m_git(git)
    , m_config(std::move(config))
    , m_startTime(std::chrono::steady_clock::now())
{
    registerBuiltinRpc(
        *this,
        BuiltinRpcContext{
            .scheduler = m_scheduler,
            .sessions = m_sessions,
            .git = m_git,
            .instanceName = m_config.instanceName,
            .endpoint = m_config.endpoint,
            .uptimeMs = [this]() { return uptimeMs(); },
            .connectionCount = [this]() { return connectionCount(); },
        });
}

IpcServer::~IpcServer()
{
    stop();
}

void IpcServer::registerBuiltinRpcHandler(std::string method,
                                          BuiltinRpcHandler handler,
                                          bool allowScoped)
{
    if (method.empty() || !handler) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_builtinHandlers[std::move(method)] = BuiltinMethodEntry{std::move(handler), allowScoped};
}

void IpcServer::registerRpcHandler(std::string method, RpcHandler handler)
{
    if (method.empty() || !handler) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_customHandlers[std::move(method)] = std::move(handler);
}

void IpcServer::registerAsyncRpcHandler(std::string method, AsyncRpcHandler handler)
{
    if (method.empty() || !handler) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_asyncHandlers[std::move(method)] = std::move(handler);
}

void IpcServer::setConnectionClosedHook(ConnectionClosedHook hook)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_connectionClosedHook = std::move(hook);
}

void IpcServer::setStopHandler(StopHandler handler)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stopHandler = std::move(handler);
}

void IpcServer::setExtraTokenValidator(TokenValidator validator)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_extraTokenValidator = std::move(validator);
}

std::int64_t IpcServer::uptimeMs() const noexcept
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - m_startTime)
        .count();
}

void IpcServer::triggerStopCallback()
{
    StopHandler cb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        cb = m_stopHandler;
    }
    if (cb) {
        cb();
    }
}

bool IpcServer::start(std::string &errorOut)
{
    errorOut.clear();
    if (m_running.load(std::memory_order_acquire)) {
        return true;
    }
    if (m_config.endpoint.empty()) {
        errorOut = "IPC endpoint is empty";
        return false;
    }
    if (m_config.token.empty()) {
        errorOut = "IPC capability token is empty";
        return false;
    }

    m_transport = castor::platform::createLocalIpcServer(
        m_scheduler.ioContext(), m_config.endpoint, errorOut);
    if (!m_transport) {
        return false;
    }

    m_stopping.store(false, std::memory_order_release);
    m_running.store(true, std::memory_order_release);
    m_startTime = std::chrono::steady_clock::now();

    asio::co_spawn(m_scheduler.ioContext(), acceptLoop(), asio::detached);
    return true;
}

void IpcServer::stop()
{
    if (m_stopping.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    m_running.store(false, std::memory_order_release);

    if (m_transport) {
        m_transport->close();
    }

    std::vector<std::shared_ptr<ConnectionState>> conns;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        conns.reserve(m_connections.size());
        for (auto &kv : m_connections) {
            conns.push_back(kv.second);
        }
        m_connections.clear();
    }
    for (auto &c : conns) {
        closeConnection(c);
    }
}

asio::awaitable<void> IpcServer::acceptLoop()
{
    while (!m_stopping.load(std::memory_order_acquire) && m_transport && m_transport->isOpen()) {
        try {
            asio::error_code ec;
            auto conn = co_await m_transport->accept(ec);
            if (ec || !conn) {
                if (m_stopping.load(std::memory_order_acquire) ||
                    ec == asio::error::operation_aborted ||
                    ec == asio::error::access_denied) {
                    if (ec && ec != asio::error::operation_aborted &&
                        !m_stopping.load(std::memory_order_acquire)) {
                        spdlog::error("castor-runtime acceptLoop exiting: {}", ec.message());
                    }
                    break;
                }
                asio::steady_timer backoff(m_scheduler.ioContext(), std::chrono::milliseconds(10));
                asio::error_code timerEc;
                co_await backoff.async_wait(asio::redirect_error(asio::use_awaitable, timerEc));
                continue;
            }

            if (m_config.maxConnections > 0 &&
                m_connectionCount.load(std::memory_order_acquire) >= m_config.maxConnections) {
                conn->close();
                continue;
            }

            const std::uint64_t connId = m_nextConnId.fetch_add(1, std::memory_order_relaxed);
            auto state = std::make_shared<ConnectionState>(
                m_scheduler.ioContext(), connId, std::move(conn));
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_connections[connId] = state;
            }
            m_connectionCount.fetch_add(1, std::memory_order_relaxed);

            asio::co_spawn(m_scheduler.ioContext(), handleConnection(state), asio::detached);
        } catch (const std::exception &ex) {
            spdlog::error("castor-runtime acceptLoop exception: {}", ex.what());
            if (m_stopping.load(std::memory_order_acquire)) {
                break;
            }
        } catch (...) {
            if (m_stopping.load(std::memory_order_acquire)) {
                break;
            }
        }
    }
    m_running.store(false, std::memory_order_release);
}

void IpcServer::enqueueFrame(const std::shared_ptr<ConnectionState> &state,
                             std::vector<std::uint8_t> wire,
                             bool closeAfter,
                             bool stopServerAfter)
{
    if (!state || state->closed.load(std::memory_order_acquire)) {
        return;
    }
    asio::post(m_scheduler.ioContext(),
               [this, state, wire = std::move(wire), closeAfter, stopServerAfter]() mutable {
                   if (state->closed.load(std::memory_order_acquire)) {
                       return;
                   }
                   const bool sent = state->writeChannel.try_send(
                       asio::error_code{},
                       PendingWrite{std::move(wire), closeAfter, stopServerAfter});
                   if (!sent) {
                       if (stopServerAfter) {
                           triggerStopCallback();
                       }
                       closeConnection(state);
                   }
               });
}

void IpcServer::closeConnection(const std::shared_ptr<ConnectionState> &state)
{
    if (!state || state->closed.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    m_sessions.unsubscribeAllForOwner(state->id);
    m_sessions.unregisterTerminalSinksForOwner(state->id);
    asio::post(m_scheduler.ioContext(), [state]() { state->writeChannel.close(); });
    if (state->conn) {
        state->conn->close();
    }
    ConnectionClosedHook closedHook;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_connections.erase(state->id);
        closedHook = m_connectionClosedHook;
    }
    m_connectionCount.fetch_sub(1, std::memory_order_relaxed);
    if (closedHook) {
        try {
            closedHook(state->id);
        } catch (...) {
        }
    }
}

asio::awaitable<void> IpcServer::writerLoop(std::shared_ptr<ConnectionState> state)
{
    try {
        while (!state->closed.load(std::memory_order_acquire)) {
            auto [recvEc, item] =
                co_await state->writeChannel.async_receive(asio::as_tuple(asio::use_awaitable));
            if (recvEc || state->closed.load(std::memory_order_acquire)) {
                break;
            }

            asio::error_code writeEc;
            co_await state->conn->asyncWriteAll(item.bytes.data(), item.bytes.size(), writeEc);
            if (writeEc) {
                closeConnection(state);
                break;
            }
            if (item.stopServerAfter) {
                triggerStopCallback();
            }
            if (item.closeAfter) {
                closeConnection(state);
                break;
            }
        }
    } catch (const std::exception &) {
        closeConnection(state);
    } catch (...) {
        closeConnection(state);
    }
}

void IpcServer::dispatchAsyncRpc(const std::shared_ptr<ConnectionState> &state,
                                 const JsonValue &id,
                                 const JsonValue &params,
                                 const std::string &callerToken,
                                 const AsyncRpcHandler &handler)
{
    auto weakState = std::weak_ptr<ConnectionState>(state);
    auto replied = std::make_shared<std::atomic<bool>>(false);
    auto done = [this, weakState, id, replied](JsonValue res) {
        if (replied->exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        auto s = weakState.lock();
        if (!s || s->closed.load(std::memory_order_acquire)) {
            return;
        }
        try {
            const JsonValue envelope = formatCustomRpcEnvelope(id, std::move(res));
            enqueueFrame(s, castor::protocol::encodeJsonFrame(
                                castor::protocol::FrameType::RpcResponse, envelope.dump()));
        } catch (const std::exception &ex) {
            const JsonValue err = makeRpcErrorEnvelope(id, "ERR_FRAME_TOO_LARGE", ex.what());
            enqueueFrame(s, castor::protocol::encodeJsonFrame(
                                castor::protocol::FrameType::RpcResponse, err.dump()));
        }
    };

    try {
        handler(params, callerToken, state->id, std::move(done));
    } catch (const std::exception &ex) {
        if (!replied->exchange(true, std::memory_order_acq_rel)) {
            const JsonValue err = makeRpcErrorEnvelope(id, "ERR_INTERNAL", ex.what());
            enqueueFrame(state, castor::protocol::encodeJsonFrame(
                                    castor::protocol::FrameType::RpcResponse, err.dump()));
        }
    }
}

asio::awaitable<void> IpcServer::handleConnection(std::shared_ptr<ConnectionState> state)
{
    try {
        asio::co_spawn(m_scheduler.ioContext(), writerLoop(state), asio::detached);

        castor::protocol::FrameStreamDecoder decoder;
        std::array<std::uint8_t, 65536> readBuf{};

        while (!state->closed.load(std::memory_order_acquire) &&
               !m_stopping.load(std::memory_order_acquire)) {
            asio::error_code readEc;
            const std::size_t n =
                co_await state->conn->asyncReadSome(readBuf.data(), readBuf.size(), readEc);
            if (readEc || n == 0) {
                break;
            }

            decoder.feed(readBuf.data(), n);
            if (decoder.hasError()) {
                const JsonValue err = JsonValue::object({
                    {"code", "ERR_BAD_FRAME"},
                    {"message", decoder.errorMessage()},
                });
                enqueueFrame(
                    state,
                    castor::protocol::encodeJsonFrame(castor::protocol::FrameType::Error, err.dump()),
                    true);
                co_return;
            }

            while (auto frameOpt = decoder.popFrame()) {
                const castor::protocol::Frame &frame = *frameOpt;

                if (!state->authenticated) {
                    if (frame.type != castor::protocol::FrameType::Hello) {
                        const JsonValue err = JsonValue::object({
                            {"code", "ERR_UNAUTHORIZED"},
                            {"message", "First frame must be Hello"},
                        });
                        enqueueFrame(state,
                                     castor::protocol::encodeJsonFrame(
                                         castor::protocol::FrameType::Error, err.dump()),
                                     true);
                        co_return;
                    }
                    const JsonValue hello =
                        castor::json::parseJson(frame.payloadAsString()).value;
                    if (!hello.isObject()) {
                        const JsonValue err = JsonValue::object({
                            {"code", "ERR_UNAUTHORIZED"},
                            {"message", "Invalid Hello JSON payload"},
                        });
                        enqueueFrame(state,
                                     castor::protocol::encodeJsonFrame(
                                         castor::protocol::FrameType::Error, err.dump()),
                                     true);
                        co_return;
                    }
                    const int version = getInt(hello, "version", 0);
                    const std::string token = getString(hello, "token");
                    const bool isRoot = !token.empty() && !m_config.token.empty() &&
                                        castor::protocol::constantTimeEquals(token, m_config.token);
                    bool isExtraValid = false;
                    if (!isRoot && !token.empty()) {
                        TokenValidator validator;
                        {
                            std::lock_guard<std::mutex> lock(m_mutex);
                            validator = m_extraTokenValidator;
                        }
                        if (validator) {
                            isExtraValid = validator(token);
                        }
                    }
                    if (version != static_cast<int>(castor::protocol::kProtocolVersion) ||
                        (!isRoot && !isExtraValid)) {
                        const JsonValue err = JsonValue::object({
                            {"code", "ERR_UNAUTHORIZED"},
                            {"message", "Unsupported protocol version or invalid capability token"},
                        });
                        enqueueFrame(state,
                                     castor::protocol::encodeJsonFrame(
                                         castor::protocol::FrameType::Error, err.dump()),
                                     true);
                        co_return;
                    }
                    state->authenticated = true;
                    state->isRootToken = isRoot;
                    state->authToken = token;
                    const JsonValue ack = JsonValue::object({
                        {"version", castor::protocol::kProtocolVersion},
                        {"instance", m_config.instanceName},
                        {"pid", castor::platform::currentPid()},
                        {"server", "castor-runtime"},
                    });
                    enqueueFrame(state, castor::protocol::encodeJsonFrame(
                                            castor::protocol::FrameType::HelloAck, ack.dump()));
                    continue;
                }

                switch (frame.type) {
                case castor::protocol::FrameType::Ping:
                    enqueueFrame(state, castor::protocol::encodeRawFrame(
                                            castor::protocol::FrameType::Pong,
                                            frame.payload.data(),
                                            frame.payload.size(),
                                            frame.streamId,
                                            frame.flags));
                    break;

                case castor::protocol::FrameType::RpcRequest: {
                    const JsonValue req =
                        castor::json::parseJson(frame.payloadAsString()).value;
                    if (!req.isObject()) {
                        const JsonValue resp =
                            makeRpcErrorEnvelope(nullptr, "ERR_PARSE", "Invalid RPC JSON");
                        enqueueFrame(state, castor::protocol::encodeJsonFrame(
                                                castor::protocol::FrameType::RpcResponse, resp.dump()));
                        break;
                    }
                    const JsonValue id = req.contains("id") ? req["id"] : JsonValue(nullptr);
                    const std::string method = getString(req, "method");
                    const JsonValue params = req.contains("params") && req["params"].isObject()
                                                      ? req["params"]
                                                      : JsonValue::object();

                    // Attach/detach run inline because they bind the calling
                    // connection's sink identity, which generic RPC dispatch lacks.
                    if (method == "terminal.attach" || method == "terminal.detach") {
                        if (!state->isRootToken) {
                            const JsonValue err = makeRpcErrorEnvelope(
                                id, "ERR_UNAUTHORIZED",
                                "Scoped child tokens cannot attach terminal streams");
                            enqueueFrame(state, castor::protocol::encodeJsonFrame(
                                                castor::protocol::FrameType::RpcResponse, err.dump()));
                            break;
                        }

                        if (method == "terminal.detach") {
                            const BuiltinRpcResult termRes =
                                detachTerminalConnection(state->id, m_sessions, params);
                            const JsonValue envelope = termRes.ok()
                                ? JsonValue::object({{"id", id}, {"result", termRes.result}})
                                : makeRpcErrorEnvelope(id, termRes.errorCode, termRes.errorMessage);
                            enqueueFrame(state, castor::protocol::encodeJsonFrame(
                                                castor::protocol::FrameType::RpcResponse, envelope.dump()));
                            break;
                        }

                        // terminal.attach: a single posted task sends the RPC reply
                        // before the sink binds, so rolling replay frames always
                        // follow the response on the wire and never land inside the
                        // rpcCall exchange where generic clients discard them.
                        std::uint32_t attachStreamId = 0;
                        const BuiltinRpcResult termRes =
                            attachTerminalInfo(m_sessions, params, attachStreamId);
                        if (!termRes.ok()) {
                            const JsonValue err = makeRpcErrorEnvelope(
                                id, termRes.errorCode, termRes.errorMessage);
                            enqueueFrame(state, castor::protocol::encodeJsonFrame(
                                                castor::protocol::FrameType::RpcResponse, err.dump()));
                            break;
                        }
                        const JsonValue envelope = JsonValue::object(
                            {{"id", id}, {"result", termRes.result}});
                        auto replyWire = castor::protocol::encodeJsonFrame(
                            castor::protocol::FrameType::RpcResponse, envelope.dump());
                        asio::post(m_scheduler.ioContext(),
                                   [this, state, weakState = std::weak_ptr(state), attachStreamId,
                                    replyWire = std::move(replyWire)]() mutable {
                                       if (state->closed.load(std::memory_order_acquire)) return;
                                       if (!state->writeChannel.try_send(
                                               asio::error_code{},
                                               PendingWrite{std::move(replyWire), false, false})) {
                                           closeConnection(state);
                                           return;
                                       }
                                       m_sessions.registerTerminalSink(
                                           attachStreamId,
                                           state->id,
                                           makeIpcTerminalSinkCallback(
                                               [this, weakState](std::vector<std::uint8_t> wire) {
                                                   if (auto s = weakState.lock()) {
                                                       enqueueFrame(s, std::move(wire));
                                                   }
                                               }),
                                           SessionRegistry::kDefaultTerminalCreditBytes);
                                   });
                        break;
                    }

                    AsyncRpcHandler asyncHandler;
                    if (!method.empty()) {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        auto it = m_asyncHandlers.find(method);
                        if (it != m_asyncHandlers.end()) {
                            asyncHandler = it->second;
                        }
                    }
                    if (asyncHandler) {
                        const std::string callerToken =
                            resolveCallerToken(req, params, state->authToken, state->isRootToken);
                        dispatchAsyncRpc(state, id, params, callerToken, asyncHandler);
                        break;
                    }
                    const RpcOutcome outcome =
                        co_await dispatchRpc(req, state->authToken, state->isRootToken);
                    try {
                        enqueueFrame(state,
                                     castor::protocol::encodeJsonFrame(
                                         castor::protocol::FrameType::RpcResponse,
                                         outcome.envelope.dump()),
                                     false,
                                     outcome.triggerStop);
                    } catch (const std::exception &ex) {
                        const JsonValue err =
                            makeRpcErrorEnvelope(id, "ERR_FRAME_TOO_LARGE", ex.what());
                        enqueueFrame(state, castor::protocol::encodeJsonFrame(
                                                castor::protocol::FrameType::RpcResponse, err.dump()));
                    }
                    break;
                }

                case castor::protocol::FrameType::Subscribe:
                case castor::protocol::FrameType::Unsubscribe:
                case castor::protocol::FrameType::TerminalInput:
                case castor::protocol::FrameType::TerminalResize:
                case castor::protocol::FrameType::FlowCredit: {
                    if (!state->isRootToken) {
                        const JsonValue err = JsonValue::object({
                            {"code", "ERR_UNAUTHORIZED"},
                            {"message", "Scoped child tokens cannot access session streams or terminals"},
                        });
                        enqueueFrame(state, castor::protocol::encodeJsonFrame(
                                                castor::protocol::FrameType::Error, err.dump()));
                        break;
                    }

                    if (frame.type == castor::protocol::FrameType::Subscribe) {
                        const JsonValue sub =
                            castor::json::parseJson(frame.payloadAsString()).value;
                        if (!sub.isObject()) break;
                        const std::string sessionId = getString(sub, "sessionId");
                        const std::uint64_t afterSeq = getUInt64(sub, "afterSeq", 0);
                        std::uint32_t streamId = getUInt32(sub, "streamId", frame.streamId);
                        const bool wantTerminal = getBool(sub, "subscribeTerminal", streamId > 0);
                        std::weak_ptr<ConnectionState> weakState = state;

                        if (!sessionId.empty()) {
                            if (state->subscribedSessions.insert(sessionId).second) {
                                m_sessions.subscribe(
                                    sessionId, afterSeq, state->id,
                                    [this, weakState](const SessionEvent &ev) {
                                        if (auto s = weakState.lock()) {
                                            try {
                                                enqueueFrame(
                                                    s,
                                                    castor::protocol::encodeJsonFrame(
                                                        castor::protocol::FrameType::EventPush,
                                                        ev.toJson().dump()));
                                            } catch (const std::exception &) {
                                            }
                                        }
                                    });
                            }
                            if (streamId == 0 && wantTerminal) {
                                if (auto sid = m_sessions.streamIdForSession(sessionId)) {
                                    streamId = *sid;
                                }
                            }
                        }
                        if (streamId > 0) {
                            m_sessions.registerTerminalSink(
                                streamId,
                                state->id,
                                [this, weakState](std::uint32_t sid,
                                                  const std::uint8_t *data,
                                                  std::size_t len) {
                                    if (auto s = weakState.lock()) {
                                        try {
                                            enqueueFrame(
                                                s,
                                                castor::protocol::encodeRawFrame(
                                                    castor::protocol::FrameType::TerminalOutput,
                                                    data,
                                                    len,
                                                    sid,
                                                    castor::protocol::kFlagRawBinary));
                                        } catch (const std::exception &) {
                                        }
                                    }
                                });
                        }
                    } else if (frame.type == castor::protocol::FrameType::Unsubscribe) {
                        const JsonValue unsub =
                            castor::json::parseJson(frame.payloadAsString()).value;
                        if (unsub.isObject()) {
                            const std::uint32_t streamId = getUInt32(unsub, "streamId", frame.streamId);
                            if (streamId > 0) {
                                m_sessions.unregisterTerminalSink(streamId, state->id);
                            }
                            if (getBool(unsub, "all", false)) {
                                state->subscribedSessions.clear();
                                m_sessions.unsubscribeAllForOwner(state->id);
                                m_sessions.unregisterTerminalSinksForOwner(state->id);
                            }
                        }
                    } else if (frame.type == castor::protocol::FrameType::TerminalInput) {
                        if (frame.streamId > 0 && !frame.payload.empty()) {
                            m_sessions.writeTerminalInput(
                                frame.streamId, frame.payload.data(), frame.payload.size());
                        }
                    } else if (frame.type == castor::protocol::FrameType::TerminalResize) {
                        const JsonValue sz =
                            castor::json::parseJson(frame.payloadAsString()).value;
                        if (sz.isObject() && frame.streamId > 0) {
                            m_sessions.resizeTerminal(
                                frame.streamId, getInt(sz, "cols", 120), getInt(sz, "rows", 30));
                        }
                    } else if (frame.type == castor::protocol::FrameType::FlowCredit) {
                        const JsonValue fc =
                            castor::json::parseJson(frame.payloadAsString()).value;
                        if (fc.isObject()) {
                            const std::uint32_t streamId = getUInt32(fc, "streamId", frame.streamId);
                            const std::uint64_t rawBytes =
                                getUInt64(fc, "bytes", getUInt64(fc, "credits", 0));
                            if (streamId > 0 && rawBytes > 0) {
                                m_sessions.grantFlowCredit(
                                    streamId,
                                    state->id,
                                    static_cast<std::size_t>(
                                        std::min<std::uint64_t>(rawBytes, 16u * 1024u * 1024u)));
                            }
                        }
                    }
                    break;
                }

                default:
                    break;
                }
            }
        }
    } catch (const std::exception &) {
        closeConnection(state);
        co_return;
    } catch (...) {
        closeConnection(state);
        co_return;
    }

    closeConnection(state);
}

asio::awaitable<IpcServer::RpcOutcome> IpcServer::dispatchRpc(const JsonValue &req,
                                                              const std::string &defaultToken,
                                                              bool isRootToken)
{
    RpcOutcome outcome;
    const JsonValue id = req.contains("id") ? req["id"] : JsonValue(nullptr);
    const std::string method = getString(req, "method");
    const JsonValue params = req.contains("params") && req["params"].isObject()
                                      ? req["params"]
                                      : JsonValue::object();
    if (method.empty()) {
        outcome.envelope = makeRpcErrorEnvelope(id, "ERR_INVALID_REQUEST", "RPC method is required");
        co_return outcome;
    }

    const std::string callerToken = resolveCallerToken(req, params, defaultToken, isRootToken);

    RpcHandler custom;
    BuiltinMethodEntry builtin;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (auto it = m_customHandlers.find(method); it != m_customHandlers.end()) {
            custom = it->second;
        } else if (auto bit = m_builtinHandlers.find(method); bit != m_builtinHandlers.end()) {
            builtin = bit->second;
        }
    }

    if (custom) {
        try {
            JsonValue res = co_await m_scheduler.runBlocking([custom, params, callerToken]() {
                return custom(params, callerToken);
            });
            outcome.envelope = formatCustomRpcEnvelope(id, std::move(res));
        } catch (const std::exception &ex) {
            outcome.envelope = makeRpcErrorEnvelope(id, "ERR_INTERNAL", ex.what());
        }
        co_return outcome;
    }

    // Default-deny built-in RPCs for non-root scoped child tokens unless explicitly allowed.
    if (!isRootToken && !builtin.allowScoped) {
        outcome.envelope = makeRpcErrorEnvelope(
            id, "ERR_UNAUTHORIZED", "Scoped child tokens are only permitted to call runtime.ping");
        co_return outcome;
    }

    if (!builtin.handler) {
        outcome.envelope = makeRpcErrorEnvelope(id, "ERR_METHOD_NOT_FOUND", "Unknown RPC method: " + method);
        co_return outcome;
    }

    try {
        BuiltinRpcResult res = co_await builtin.handler(params);
        if (!res.ok()) {
            outcome.envelope = makeRpcErrorEnvelope(id, res.errorCode, res.errorMessage);
        } else {
            outcome.envelope = JsonValue::object({{"id", id}, {"result", std::move(res.result)}});
            outcome.triggerStop = res.triggerStop;
        }
    } catch (const std::exception &ex) {
        outcome.envelope = makeRpcErrorEnvelope(id, "ERR_INTERNAL", ex.what());
    }
    co_return outcome;
}

} // namespace castor::runtime
