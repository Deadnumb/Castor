#include "runtime/ipc_server.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace castor::runtime {

namespace {

std::uint32_t currentPid() noexcept
{
#ifdef _WIN32
    return static_cast<std::uint32_t>(GetCurrentProcessId());
#else
    return static_cast<std::uint32_t>(getpid());
#endif
}

std::string jsonString(const nlohmann::json &obj, const char *key, const std::string &def = {})
{
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return def;
    return it->get<std::string>();
}

bool jsonBool(const nlohmann::json &obj, const char *key, bool def = false)
{
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_boolean()) return def;
    return it->get<bool>();
}

std::uint64_t jsonUInt64(const nlohmann::json &obj, const char *key, std::uint64_t def = 0)
{
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end()) return def;
    if (it->is_number_unsigned()) return it->get<std::uint64_t>();
    if (it->is_number_integer()) {
        const auto v = it->get<std::int64_t>();
        return v >= 0 ? static_cast<std::uint64_t>(v) : def;
    }
    return def;
}

std::uint32_t jsonUInt32(const nlohmann::json &obj, const char *key, std::uint32_t def = 0)
{
    const std::uint64_t v = jsonUInt64(obj, key, static_cast<std::uint64_t>(def));
    if (v > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
        return def;
    }
    return static_cast<std::uint32_t>(v);
}

int jsonInt(const nlohmann::json &obj, const char *key, int def = 0)
{
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end()) return def;
    if (it->is_number_integer()) {
        const auto v = it->get<std::int64_t>();
        if (v < std::numeric_limits<int>::min() || v > std::numeric_limits<int>::max()) {
            return def;
        }
        return static_cast<int>(v);
    }
    if (it->is_number_unsigned()) {
        const auto v = it->get<std::uint64_t>();
        if (v > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
            return def;
        }
        return static_cast<int>(v);
    }
    return def;
}

std::string resolveCallerToken(const nlohmann::json &req,
                               const nlohmann::json &params,
                               const std::string &defaultToken,
                               bool isRootToken)
{
    if (!isRootToken) {
        return defaultToken;
    }
    const std::string overrideTok = jsonString(req, "token");
    if (!overrideTok.empty()) {
        return overrideTok;
    }
    const std::string paramTok = jsonString(params, "callerToken");
    if (!paramTok.empty()) {
        return paramTok;
    }
    return defaultToken;
}

nlohmann::json formatCustomRpcEnvelope(const nlohmann::json &id, nlohmann::json res)
{
    if (res.is_object() && res.size() == 1 && res.contains("error") && res["error"].is_object()) {
        return {{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(res["error"])}};
    }
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(res)}};
}

nlohmann::json makeRpcErrorEnvelope(const nlohmann::json &id,
                                    const std::string &code,
                                    const std::string &message)
{
    return {
        {"id", id},
        {"error", {
            {"code", code},
            {"message", message},
        }},
    };
}

} // namespace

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
}

IpcServer::~IpcServer()
{
    stop();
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

bool IpcServer::constantTimeEquals(std::string_view a, std::string_view b) noexcept
{
    if (a.empty() || b.empty()) return false;
    const std::size_t maxLen = std::max(a.size(), b.size());
    unsigned char diff = static_cast<unsigned char>(a.size() ^ b.size());
    for (std::size_t i = 0; i < maxLen; ++i) {
        const unsigned char ca = (i < a.size()) ? static_cast<unsigned char>(a[i]) : 0u;
        const unsigned char cb = (i < b.size()) ? static_cast<unsigned char>(b[i]) : 0u;
        diff |= static_cast<unsigned char>(ca ^ cb);
    }
    return diff == 0;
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
                    ec == asio::error::access_denied
#ifdef _WIN32
                    || ec.value() == ERROR_ACCESS_DENIED
#endif
                ) {
                    if (ec && ec != asio::error::operation_aborted && !m_stopping.load(std::memory_order_acquire)) {
                        std::fprintf(stderr, "castor-runtime acceptLoop exiting: %s\n", ec.message().c_str());
                        std::fflush(stderr);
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
            auto state = std::make_shared<ConnectionState>(m_scheduler.ioContext(), connId, std::move(conn));
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_connections[connId] = state;
            }
            m_connectionCount.fetch_add(1, std::memory_order_relaxed);

            asio::co_spawn(m_scheduler.ioContext(), handleConnection(state), asio::detached);
        } catch (const std::exception &ex) {
            std::fprintf(stderr, "castor-runtime acceptLoop exception: %s\n", ex.what());
            std::fflush(stderr);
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
    asio::post(m_scheduler.ioContext(), [this, state, wire = std::move(wire), closeAfter, stopServerAfter]() mutable {
        if (state->closed.load(std::memory_order_acquire)) {
            return;
        }
        if (!closeAfter && !stopServerAfter && state->writeQueue.size() >= kMaxPendingWriteFrames) {
            closeConnection(state);
            return;
        }
        state->writeQueue.push_back(PendingWrite{std::move(wire), closeAfter, stopServerAfter});
        state->writeSignal.cancel();
    });
}

void IpcServer::closeConnection(const std::shared_ptr<ConnectionState> &state)
{
    if (!state || state->closed.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    m_sessions.unsubscribeAllForOwner(state->id);
    m_sessions.unregisterTerminalSinksForOwner(state->id);
    state->writeSignal.cancel();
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
            if (state->writeQueue.empty()) {
                asio::error_code timerEc;
                co_await state->writeSignal.async_wait(asio::redirect_error(asio::use_awaitable, timerEc));
                continue;
            }

            PendingWrite item = std::move(state->writeQueue.front());
            state->writeQueue.pop_front();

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
                                 const nlohmann::json &id,
                                 const nlohmann::json &params,
                                 const std::string &callerToken,
                                 const AsyncRpcHandler &handler)
{
    auto weakState = std::weak_ptr<ConnectionState>(state);
    auto replied = std::make_shared<std::atomic<bool>>(false);
    auto done = [this, weakState, id, replied](nlohmann::json res) {
        if (replied->exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        auto s = weakState.lock();
        if (!s || s->closed.load(std::memory_order_acquire)) {
            return;
        }
        try {
            const nlohmann::json envelope = formatCustomRpcEnvelope(id, std::move(res));
            enqueueFrame(s, castor::protocol::encodeJsonFrame(
                                castor::protocol::FrameType::RpcResponse, envelope.dump()));
        } catch (const std::exception &ex) {
            const nlohmann::json err = makeRpcErrorEnvelope(id, "ERR_FRAME_TOO_LARGE", ex.what());
            enqueueFrame(s, castor::protocol::encodeJsonFrame(
                                castor::protocol::FrameType::RpcResponse, err.dump()));
        }
    };

    try {
        handler(params, callerToken, state->id, std::move(done));
    } catch (const std::exception &ex) {
        if (!replied->exchange(true, std::memory_order_acq_rel)) {
            const nlohmann::json err = makeRpcErrorEnvelope(id, "ERR_INTERNAL", ex.what());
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

        while (!state->closed.load(std::memory_order_acquire) && !m_stopping.load(std::memory_order_acquire)) {
            asio::error_code readEc;
            const std::size_t n = co_await state->conn->asyncReadSome(readBuf.data(), readBuf.size(), readEc);
            if (readEc || n == 0) {
                break;
            }

            decoder.feed(readBuf.data(), n);
            if (decoder.hasError()) {
                const nlohmann::json err = {
                    {"code", "ERR_BAD_FRAME"},
                    {"message", decoder.errorMessage()},
                };
                enqueueFrame(state, castor::protocol::encodeJsonFrame(castor::protocol::FrameType::Error, err.dump()), true);
                co_return;
            }

            while (auto frameOpt = decoder.popFrame()) {
                const castor::protocol::Frame &frame = *frameOpt;

                if (!state->authenticated) {
                    if (frame.type != castor::protocol::FrameType::Hello) {
                        const nlohmann::json err = {
                            {"code", "ERR_UNAUTHORIZED"},
                            {"message", "First frame must be Hello"},
                        };
                        enqueueFrame(state, castor::protocol::encodeJsonFrame(castor::protocol::FrameType::Error, err.dump()), true);
                        co_return;
                    }
                    const nlohmann::json hello = nlohmann::json::parse(frame.payloadAsString(), nullptr, false);
                    if (hello.is_discarded() || !hello.is_object()) {
                        const nlohmann::json err = {
                            {"code", "ERR_UNAUTHORIZED"},
                            {"message", "Invalid Hello JSON payload"},
                        };
                        enqueueFrame(state, castor::protocol::encodeJsonFrame(castor::protocol::FrameType::Error, err.dump()), true);
                        co_return;
                    }
                    const int version = jsonInt(hello, "version", 0);
                    const std::string token = jsonString(hello, "token");
                    const bool isRoot = constantTimeEquals(token, m_config.token);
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
                        const nlohmann::json err = {
                            {"code", "ERR_UNAUTHORIZED"},
                            {"message", "Unsupported protocol version or invalid capability token"},
                        };
                        enqueueFrame(state, castor::protocol::encodeJsonFrame(castor::protocol::FrameType::Error, err.dump()), true);
                        co_return;
                    }
                    state->authenticated = true;
                    state->isRootToken = isRoot;
                    state->authToken = token;
                    const nlohmann::json ack = {
                        {"version", castor::protocol::kProtocolVersion},
                        {"instance", m_config.instanceName},
                        {"pid", currentPid()},
                        {"server", "castor-runtime"},
                    };
                    enqueueFrame(state, castor::protocol::encodeJsonFrame(castor::protocol::FrameType::HelloAck, ack.dump()));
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
                    const nlohmann::json req = nlohmann::json::parse(frame.payloadAsString(), nullptr, false);
                    if (req.is_discarded() || !req.is_object()) {
                        const nlohmann::json resp = makeRpcErrorEnvelope(nullptr, "ERR_PARSE", "Invalid RPC JSON");
                        enqueueFrame(state, castor::protocol::encodeJsonFrame(castor::protocol::FrameType::RpcResponse, resp.dump()));
                        break;
                    }
                    const nlohmann::json id = req.contains("id") ? req["id"] : nlohmann::json(nullptr);
                    const std::string method = jsonString(req, "method");
                    const nlohmann::json params = req.contains("params") && req["params"].is_object()
                                                      ? req["params"]
                                                      : nlohmann::json::object();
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
                    const RpcOutcome outcome = co_await dispatchRpc(req, state->authToken, state->isRootToken);
                    try {
                        enqueueFrame(state,
                                     castor::protocol::encodeJsonFrame(castor::protocol::FrameType::RpcResponse, outcome.envelope.dump()),
                                     false,
                                     outcome.triggerStop);
                    } catch (const std::exception &ex) {
                        const nlohmann::json err = makeRpcErrorEnvelope(id, "ERR_FRAME_TOO_LARGE", ex.what());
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
                        const nlohmann::json err = {
                            {"code", "ERR_UNAUTHORIZED"},
                            {"message", "Scoped child tokens cannot access session streams or terminals"},
                        };
                        enqueueFrame(state, castor::protocol::encodeJsonFrame(
                                                castor::protocol::FrameType::Error, err.dump()));
                        break;
                    }

                    if (frame.type == castor::protocol::FrameType::Subscribe) {
                        const nlohmann::json sub = nlohmann::json::parse(frame.payloadAsString(), nullptr, false);
                        if (sub.is_discarded() || !sub.is_object()) break;
                        const std::string sessionId = jsonString(sub, "sessionId");
                        const std::uint64_t afterSeq = jsonUInt64(sub, "afterSeq", 0);
                        std::uint32_t streamId = jsonUInt32(sub, "streamId", frame.streamId);
                        const bool wantTerminal = jsonBool(sub, "subscribeTerminal", streamId > 0);
                        std::weak_ptr<ConnectionState> weakState = state;

                        if (!sessionId.empty()) {
                            if (state->subscribedSessions.insert(sessionId).second) {
                                m_sessions.subscribe(sessionId, afterSeq, state->id,
                                                     [this, weakState](const SessionEvent &ev) {
                                                         if (auto s = weakState.lock()) {
                                                             try {
                                                                 enqueueFrame(s, castor::protocol::encodeJsonFrame(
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
                                [this, weakState](std::uint32_t sid, const std::uint8_t *data, std::size_t len) {
                                    if (auto s = weakState.lock()) {
                                        try {
                                            enqueueFrame(s, castor::protocol::encodeRawFrame(
                                                                castor::protocol::FrameType::TerminalOutput,
                                                                data, len, sid, castor::protocol::kFlagRawBinary));
                                        } catch (const std::exception &) {
                                        }
                                    }
                                });
                        }
                    } else if (frame.type == castor::protocol::FrameType::Unsubscribe) {
                        const nlohmann::json unsub = nlohmann::json::parse(frame.payloadAsString(), nullptr, false);
                        if (!unsub.is_discarded() && unsub.is_object()) {
                            const std::uint32_t streamId = jsonUInt32(unsub, "streamId", frame.streamId);
                            if (streamId > 0) {
                                m_sessions.unregisterTerminalSink(streamId, state->id);
                            }
                            if (jsonBool(unsub, "all", false)) {
                                state->subscribedSessions.clear();
                                m_sessions.unsubscribeAllForOwner(state->id);
                                m_sessions.unregisterTerminalSinksForOwner(state->id);
                            }
                        }
                    } else if (frame.type == castor::protocol::FrameType::TerminalInput) {
                        if (frame.streamId > 0 && !frame.payload.empty()) {
                            m_sessions.writeTerminalInput(frame.streamId, frame.payload.data(), frame.payload.size());
                        }
                    } else if (frame.type == castor::protocol::FrameType::TerminalResize) {
                        const nlohmann::json sz = nlohmann::json::parse(frame.payloadAsString(), nullptr, false);
                        if (!sz.is_discarded() && sz.is_object() && frame.streamId > 0) {
                            m_sessions.resizeTerminal(frame.streamId, jsonInt(sz, "cols", 120), jsonInt(sz, "rows", 30));
                        }
                    } else if (frame.type == castor::protocol::FrameType::FlowCredit) {
                        const nlohmann::json fc = nlohmann::json::parse(frame.payloadAsString(), nullptr, false);
                        if (!fc.is_discarded() && fc.is_object()) {
                            const std::uint32_t streamId = jsonUInt32(fc, "streamId", frame.streamId);
                            const std::uint64_t rawBytes =
                                jsonUInt64(fc, "bytes", jsonUInt64(fc, "credits", 0));
                            if (streamId > 0 && rawBytes > 0) {
                                m_sessions.grantFlowCredit(
                                    streamId, state->id, static_cast<std::size_t>(std::min<std::uint64_t>(rawBytes, 16u * 1024u * 1024u)));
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

asio::awaitable<IpcServer::RpcOutcome> IpcServer::dispatchRpc(const nlohmann::json &req,
                                                              const std::string &defaultToken,
                                                              bool isRootToken)
{
    RpcOutcome outcome;
    const nlohmann::json id = req.contains("id") ? req["id"] : nlohmann::json(nullptr);
    const std::string method = jsonString(req, "method");
    const nlohmann::json params = req.contains("params") && req["params"].is_object()
                                      ? req["params"]
                                      : nlohmann::json::object();
    if (method.empty()) {
        outcome.envelope = makeRpcErrorEnvelope(id, "ERR_INVALID_REQUEST", "RPC method is required");
        co_return outcome;
    }

    const std::string callerToken = resolveCallerToken(req, params, defaultToken, isRootToken);

    RpcHandler custom;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_customHandlers.find(method);
        if (it != m_customHandlers.end()) {
            custom = it->second;
        }
    }

    if (custom) {
        try {
            nlohmann::json res = co_await m_scheduler.runBlocking([custom, params, callerToken]() {
                return custom(params, callerToken);
            });
            outcome.envelope = formatCustomRpcEnvelope(id, std::move(res));
        } catch (const std::exception &ex) {
            outcome.envelope = makeRpcErrorEnvelope(id, "ERR_INTERNAL", ex.what());
        }
        co_return outcome;
    }

    // Default-deny built-in RPCs for non-root scoped child tokens.
    if (!isRootToken && method != "runtime.ping") {
        outcome.envelope = makeRpcErrorEnvelope(
            id, "ERR_UNAUTHORIZED", "Scoped child tokens are only permitted to call runtime.ping");
        co_return outcome;
    }

    try {
        nlohmann::json res = co_await dispatchBuiltinRpc(method, params, outcome.triggerStop);
        if (res.is_object() && res.contains("__castorError")) {
            const auto &errObj = res["__castorError"];
            outcome.envelope = makeRpcErrorEnvelope(
                id,
                jsonString(errObj, "code", "ERR_RPC"),
                jsonString(errObj, "message", "RPC failed"));
        } else {
            outcome.envelope = {{"id", id}, {"result", std::move(res)}};
        }
    } catch (const std::exception &ex) {
        outcome.envelope = makeRpcErrorEnvelope(id, "ERR_INTERNAL", ex.what());
    }
    co_return outcome;
}

asio::awaitable<nlohmann::json> IpcServer::dispatchBuiltinRpc(const std::string &method,
                                                              const nlohmann::json &params,
                                                              bool &outTriggerStop)
{
    auto rpcErr = [](std::string code, std::string msg) -> nlohmann::json {
        return {{"__castorError", {{"code", std::move(code)}, {"message", std::move(msg)}}}};
    };

    if (method == "runtime.ping") {
        co_return nlohmann::json{
            {"ok", true},
            {"pong", true},
            {"uptimeMs", uptimeMs()},
            {"pid", currentPid()},
            {"instance", m_config.instanceName},
        };
    }

    if (method == "runtime.status") {
        co_return nlohmann::json{
            {"ok", true},
            {"version", castor::protocol::kProtocolVersion},
            {"instance", m_config.instanceName},
            {"pid", currentPid()},
            {"endpoint", m_config.endpoint},
            {"uptimeMs", uptimeMs()},
            {"sessionCount", m_sessions.sessionCount()},
            {"connectionCount", connectionCount()},
        };
    }

    if (method == "runtime.stop") {
        outTriggerStop = true;
        co_return nlohmann::json{
            {"ok", true},
            {"stopping", true},
        };
    }

    if (method == "session.create") {
        const std::string title = jsonString(params, "title", "Chat");
        const std::string projectPath = jsonString(params, "projectPath");
        const std::string cwd = jsonString(params, "cwd");
        const std::string vendor = jsonString(params, "vendor", "openai");
        const std::string customId = jsonString(params, "id");
        co_return co_await m_scheduler.runBlocking(
            [this, title, projectPath, cwd, vendor, customId]() -> nlohmann::json {
                const SessionRecord rec =
                    m_sessions.createChatSession(title, projectPath, cwd, vendor, customId);
                return rec.toJson();
            });
    }

    if (method == "session.list") {
        nlohmann::json list = nlohmann::json::array();
        for (const auto &s : m_sessions.listSessions()) {
            list.push_back(s.toJson());
        }
        co_return nlohmann::json{{"sessions", std::move(list)}};
    }

    if (method == "session.get") {
        const std::string sessionId = jsonString(params, "sessionId");
        const auto rec = m_sessions.getSession(sessionId);
        if (!rec.has_value()) {
            co_return rpcErr("ERR_NOT_FOUND", "Session not found");
        }
        co_return rec->toJson();
    }

    if (method == "session.send") {
        const std::string sessionId = jsonString(params, "sessionId");
        const std::string eventType = jsonString(params, "type", "user.message");
        nlohmann::json payload =
            (params.contains("payload") && params["payload"].is_object())
                ? params["payload"]
                : nlohmann::json::object();
        if (params.contains("text") && !payload.contains("text")) {
            payload["text"] = params["text"];
        }
        const std::uint64_t seq = m_sessions.appendEvent(sessionId, eventType, std::move(payload));
        if (seq == 0) {
            co_return rpcErr("ERR_NOT_FOUND", "Session not found");
        }
        co_return nlohmann::json{{"ok", true}, {"sessionId", sessionId}, {"seq", seq}};
    }

    if (method == "session.stop") {
        const std::string sessionId = jsonString(params, "sessionId");
        co_return co_await m_scheduler.runBlocking([this, sessionId, rpcErr]() -> nlohmann::json {
            if (!m_sessions.stopSession(sessionId)) {
                return rpcErr("ERR_NOT_FOUND", "Session not found");
            }
            return nlohmann::json{{"ok", true}, {"sessionId", sessionId}};
        });
    }

    if (method == "session.kill") {
        const std::string sessionId = jsonString(params, "sessionId");
        co_return co_await m_scheduler.runBlocking([this, sessionId, rpcErr]() -> nlohmann::json {
            if (!m_sessions.killSession(sessionId)) {
                return rpcErr("ERR_NOT_FOUND", "Session not found");
            }
            return nlohmann::json{{"ok", true}, {"sessionId", sessionId}};
        });
    }

    if (method == "terminal.create") {
        const std::string title = jsonString(params, "title", "Terminal");
        const std::string cwd = jsonString(params, "cwd");
        const int cols = jsonInt(params, "cols", 120);
        const int rows = jsonInt(params, "rows", 30);
        const std::string cmd = jsonString(params, "command");
        const bool spawnPty = jsonBool(params, "spawnPty", true);
        const std::string customId = jsonString(params, "id");
        co_return co_await m_scheduler.runBlocking(
            [this, title, cwd, cols, rows, cmd, spawnPty, customId, rpcErr]() -> nlohmann::json {
                std::string err;
                const SessionRecord rec = m_sessions.createTerminalSession(
                    title, cwd, cols, rows, cmd, spawnPty, err, customId);
                if (!err.empty() || rec.id.empty()) {
                    return rpcErr("ERR_TERMINAL_SPAWN", err.empty() ? "Failed to start terminal" : err);
                }
                return rec.toJson();
            });
    }

    if (method == "terminal.resize") {
        std::uint32_t streamId = jsonUInt32(params, "streamId", 0u);
        if (streamId == 0) {
            const std::string sessionId = jsonString(params, "sessionId");
            if (auto sid = m_sessions.streamIdForSession(sessionId)) {
                streamId = *sid;
            }
        }
        const int cols = jsonInt(params, "cols", 120);
        const int rows = jsonInt(params, "rows", 30);
        if (streamId == 0 || !m_sessions.resizeTerminal(streamId, cols, rows)) {
            co_return rpcErr("ERR_NOT_FOUND", "Terminal stream not found");
        }
        co_return nlohmann::json{{"ok", true}, {"streamId", streamId}, {"cols", cols}, {"rows", rows}};
    }

    if (method == "git.status") {
        const std::string repoPath = jsonString(params, "repoPath");
        co_return co_await m_scheduler.runBlocking([this, repoPath, rpcErr]() -> nlohmann::json {
            const auto st = m_git.status(repoPath);
            if (!st.ok) return rpcErr("ERR_GIT", st.error);
            const auto br = m_git.currentBranch(repoPath);
            nlohmann::json entries = nlohmann::json::array();
            for (const auto &e : st.value) entries.push_back(e.toJson());
            return {
                {"branch", br.ok ? br.value : std::string()},
                {"entries", std::move(entries)},
            };
        });
    }

    if (method == "git.diff") {
        const std::string repoPath = jsonString(params, "repoPath");
        const bool staged = jsonBool(params, "staged", false);
        const std::string filter = jsonString(params, "path");
        co_return co_await m_scheduler.runBlocking([this, repoPath, staged, filter, rpcErr]() -> nlohmann::json {
            const auto d = m_git.diff(repoPath, staged, filter);
            if (!d.ok) return rpcErr("ERR_GIT", d.error);
            return {{"patch", d.value}, {"staged", staged}};
        });
    }

    if (method == "git.log") {
        const std::string repoPath = jsonString(params, "repoPath");
        const std::size_t maxCount = static_cast<std::size_t>(
            std::min<std::uint64_t>(jsonUInt64(params, "maxCount", 30), 1000));
        co_return co_await m_scheduler.runBlocking([this, repoPath, maxCount, rpcErr]() -> nlohmann::json {
            const auto l = m_git.log(repoPath, maxCount);
            if (!l.ok) return rpcErr("ERR_GIT", l.error);
            nlohmann::json commits = nlohmann::json::array();
            for (const auto &c : l.value) commits.push_back(c.toJson());
            return {{"commits", std::move(commits)}};
        });
    }

    if (method == "git.branches") {
        const std::string repoPath = jsonString(params, "repoPath");
        const bool includeRemote = jsonBool(params, "includeRemote", true);
        co_return co_await m_scheduler.runBlocking([this, repoPath, includeRemote, rpcErr]() -> nlohmann::json {
            const auto b = m_git.branches(repoPath, includeRemote);
            if (!b.ok) return rpcErr("ERR_GIT", b.error);
            nlohmann::json list = nlohmann::json::array();
            for (const auto &item : b.value) list.push_back(item.toJson());
            return {{"branches", std::move(list)}};
        });
    }

    if (method == "git.worktrees") {
        const std::string repoPath = jsonString(params, "repoPath");
        const std::string action = jsonString(params, "action", "list");
        const std::string name = jsonString(params, "name");
        const std::string wtPath = jsonString(params, "path");
        const std::string branch = jsonString(params, "branch");
        const bool force = jsonBool(params, "force", false);
        co_return co_await m_scheduler.runBlocking(
            [this, repoPath, action, name, wtPath, branch, force, rpcErr]() -> nlohmann::json {
                if (action == "add") {
                    const auto res = m_git.addWorktree(repoPath, name, wtPath, branch);
                    if (!res.ok) return rpcErr("ERR_GIT", res.error);
                    return {{"ok", true}, {"path", res.value}};
                }
                if (action == "remove") {
                    const auto res = m_git.removeWorktree(repoPath, name, force);
                    if (!res.ok) return rpcErr("ERR_GIT", res.error);
                    return {{"ok", true}};
                }
                const auto res = m_git.worktrees(repoPath);
                if (!res.ok) return rpcErr("ERR_GIT", res.error);
                nlohmann::json list = nlohmann::json::array();
                for (const auto &wt : res.value) list.push_back(wt.toJson());
                return {{"worktrees", std::move(list)}};
            });
    }

    if (method == "git.stage") {
        const std::string repoPath = jsonString(params, "repoPath");
        const std::string path = jsonString(params, "path");
        co_return co_await m_scheduler.runBlocking([this, repoPath, path, rpcErr]() -> nlohmann::json {
            const auto res = m_git.stageFile(repoPath, path);
            if (!res.ok) return rpcErr("ERR_GIT", res.error);
            return {{"ok", true}, {"path", path}};
        });
    }

    if (method == "git.unstage") {
        const std::string repoPath = jsonString(params, "repoPath");
        const std::string path = jsonString(params, "path");
        co_return co_await m_scheduler.runBlocking([this, repoPath, path, rpcErr]() -> nlohmann::json {
            const auto res = m_git.unstageFile(repoPath, path);
            if (!res.ok) return rpcErr("ERR_GIT", res.error);
            return {{"ok", true}, {"path", path}};
        });
    }

    if (method == "git.commit") {
        const std::string repoPath = jsonString(params, "repoPath");
        const std::string msg = jsonString(params, "message");
        const std::string authorName = jsonString(params, "authorName");
        const std::string authorEmail = jsonString(params, "authorEmail");
        co_return co_await m_scheduler.runBlocking(
            [this, repoPath, msg, authorName, authorEmail, rpcErr]() -> nlohmann::json {
                const auto res = m_git.commit(repoPath, msg, authorName, authorEmail);
                if (!res.ok) return rpcErr("ERR_GIT", res.error);
                return {{"ok", true}, {"oid", res.value}};
            });
    }

    co_return rpcErr("ERR_METHOD_NOT_FOUND", "Unknown RPC method: " + method);
}

} // namespace castor::runtime
