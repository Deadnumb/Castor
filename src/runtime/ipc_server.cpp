#include "runtime/ipc_server.h"

#include <algorithm>
#include <array>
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
        asio::error_code ec;
        auto conn = co_await m_transport->accept(ec);
        if (ec || !conn) {
            if (m_stopping.load(std::memory_order_acquire)) {
                break;
            }
            asio::steady_timer backoff(m_scheduler.ioContext(), std::chrono::milliseconds(10));
            asio::error_code timerEc;
            co_await backoff.async_wait(asio::redirect_error(asio::use_awaitable, timerEc));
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
    asio::post(m_scheduler.ioContext(), [state, wire = std::move(wire), closeAfter, stopServerAfter]() mutable {
        if (state->closed.load(std::memory_order_acquire)) {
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
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_connections.erase(state->id);
    }
    m_connectionCount.fetch_sub(1, std::memory_order_relaxed);
}

asio::awaitable<void> IpcServer::writerLoop(std::shared_ptr<ConnectionState> state)
{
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
}

asio::awaitable<void> IpcServer::handleConnection(std::shared_ptr<ConnectionState> state)
{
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
            break;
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
                const int version = hello.value("version", 0);
                const std::string token = hello.value("token", std::string());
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
                const RpcOutcome outcome = co_await dispatchRpc(req, state->authToken, state->isRootToken);
                enqueueFrame(state,
                             castor::protocol::encodeJsonFrame(castor::protocol::FrameType::RpcResponse, outcome.envelope.dump()),
                             false,
                             outcome.triggerStop);
                break;
            }

            case castor::protocol::FrameType::Subscribe: {
                const nlohmann::json sub = nlohmann::json::parse(frame.payloadAsString(), nullptr, false);
                if (sub.is_discarded() || !sub.is_object()) break;
                const std::string sessionId = sub.value("sessionId", std::string());
                const std::uint64_t afterSeq = sub.value("afterSeq", static_cast<std::uint64_t>(0));
                std::uint32_t streamId = sub.value("streamId", frame.streamId);
                const bool wantTerminal = sub.value("subscribeTerminal", streamId > 0);
                std::weak_ptr<ConnectionState> weakState = state;

                if (!sessionId.empty()) {
                    m_sessions.subscribe(sessionId, afterSeq, state->id,
                                         [this, weakState](const SessionEvent &ev) {
                                             if (auto s = weakState.lock()) {
                                                 enqueueFrame(s, castor::protocol::encodeJsonFrame(
                                                                     castor::protocol::FrameType::EventPush,
                                                                     ev.toJson().dump()));
                                             }
                                         });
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
                                enqueueFrame(s, castor::protocol::encodeRawFrame(
                                                    castor::protocol::FrameType::TerminalOutput,
                                                    data, len, sid, castor::protocol::kFlagRawBinary));
                            }
                        });
                }
                break;
            }

            case castor::protocol::FrameType::Unsubscribe: {
                const nlohmann::json unsub = nlohmann::json::parse(frame.payloadAsString(), nullptr, false);
                if (!unsub.is_discarded() && unsub.is_object()) {
                    const std::uint32_t streamId = unsub.value("streamId", frame.streamId);
                    if (streamId > 0) {
                        m_sessions.unregisterTerminalSink(streamId, state->id);
                    }
                    if (unsub.value("all", false)) {
                        m_sessions.unsubscribeAllForOwner(state->id);
                        m_sessions.unregisterTerminalSinksForOwner(state->id);
                    }
                }
                break;
            }

            case castor::protocol::FrameType::TerminalInput:
                if (frame.streamId > 0 && !frame.payload.empty()) {
                    m_sessions.writeTerminalInput(frame.streamId, frame.payload.data(), frame.payload.size());
                }
                break;

            case castor::protocol::FrameType::TerminalResize: {
                const nlohmann::json sz = nlohmann::json::parse(frame.payloadAsString(), nullptr, false);
                if (!sz.is_discarded() && sz.is_object() && frame.streamId > 0) {
                    m_sessions.resizeTerminal(frame.streamId, sz.value("cols", 120), sz.value("rows", 30));
                }
                break;
            }

            case castor::protocol::FrameType::FlowCredit: {
                const nlohmann::json fc = nlohmann::json::parse(frame.payloadAsString(), nullptr, false);
                if (!fc.is_discarded() && fc.is_object()) {
                    const std::uint32_t streamId = fc.value("streamId", frame.streamId);
                    const std::size_t bytes = fc.value("bytes", fc.value("credits", static_cast<std::size_t>(0)));
                    if (streamId > 0 && bytes > 0) {
                        m_sessions.grantFlowCredit(streamId, state->id, bytes);
                    }
                }
                break;
            }

            default:
                break;
            }
        }
    }

    closeConnection(state);
}

asio::awaitable<IpcServer::RpcOutcome> IpcServer::dispatchRpc(const nlohmann::json &req,
                                                              const std::string &defaultToken,
                                                              bool isRootToken)
{
    RpcOutcome outcome;
    const nlohmann::json id = req.contains("id") ? req["id"] : nlohmann::json(nullptr);
    const std::string method = req.value("method", std::string());
    const nlohmann::json params = req.contains("params") && req["params"].is_object()
                                      ? req["params"]
                                      : nlohmann::json::object();
    if (method.empty()) {
        outcome.envelope = makeRpcErrorEnvelope(id, "ERR_INVALID_REQUEST", "RPC method is required");
        co_return outcome;
    }

    std::string callerToken = req.value("token", std::string());
    if (callerToken.empty()) {
        callerToken = params.value("callerToken", defaultToken);
    }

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
            if (res.is_object() && res.size() == 1 && res.contains("error") && res["error"].is_object()) {
                outcome.envelope = {{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(res["error"])}};
            } else {
                outcome.envelope = {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(res)}};
            }
        } catch (const std::exception &ex) {
            outcome.envelope = makeRpcErrorEnvelope(id, "ERR_INTERNAL", ex.what());
        }
        co_return outcome;
    }

    if (method == "runtime.stop" && !isRootToken) {
        outcome.envelope = makeRpcErrorEnvelope(id, "ERR_UNAUTHORIZED", "Scoped child tokens cannot stop runtime");
        co_return outcome;
    }

    try {
        nlohmann::json res = co_await dispatchBuiltinRpc(method, params, outcome.triggerStop);
        if (res.is_object() && res.contains("__castorError")) {
            outcome.envelope = makeRpcErrorEnvelope(
                id,
                res["__castorError"].value("code", std::string("ERR_RPC")),
                res["__castorError"].value("message", std::string("RPC failed")));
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
        const SessionRecord rec = m_sessions.createChatSession(
            params.value("title", std::string("Chat")),
            params.value("projectPath", std::string()),
            params.value("cwd", std::string()),
            params.value("vendor", std::string("openai")),
            params.value("id", std::string()));
        co_return rec.toJson();
    }

    if (method == "session.list") {
        nlohmann::json list = nlohmann::json::array();
        for (const auto &s : m_sessions.listSessions()) {
            list.push_back(s.toJson());
        }
        co_return nlohmann::json{{"sessions", std::move(list)}};
    }

    if (method == "session.get") {
        const std::string sessionId = params.value("sessionId", std::string());
        const auto rec = m_sessions.getSession(sessionId);
        if (!rec.has_value()) {
            co_return rpcErr("ERR_NOT_FOUND", "Session not found");
        }
        co_return rec->toJson();
    }

    if (method == "session.send") {
        const std::string sessionId = params.value("sessionId", std::string());
        const std::string eventType = params.value("type", std::string("user.message"));
        nlohmann::json payload = params.contains("payload") ? params["payload"] : nlohmann::json::object();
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
        const std::string sessionId = params.value("sessionId", std::string());
        if (!m_sessions.stopSession(sessionId)) {
            co_return rpcErr("ERR_NOT_FOUND", "Session not found");
        }
        co_return nlohmann::json{{"ok", true}, {"sessionId", sessionId}};
    }

    if (method == "session.kill") {
        const std::string sessionId = params.value("sessionId", std::string());
        if (!m_sessions.killSession(sessionId)) {
            co_return rpcErr("ERR_NOT_FOUND", "Session not found");
        }
        co_return nlohmann::json{{"ok", true}, {"sessionId", sessionId}};
    }

    if (method == "terminal.create") {
        const std::string title = params.value("title", std::string("Terminal"));
        const std::string cwd = params.value("cwd", std::string());
        const int cols = params.value("cols", 120);
        const int rows = params.value("rows", 30);
        const std::string cmd = params.value("command", std::string());
        const bool spawnPty = params.value("spawnPty", true);
        const std::string customId = params.value("id", std::string());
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
        std::uint32_t streamId = params.value("streamId", 0u);
        if (streamId == 0) {
            const std::string sessionId = params.value("sessionId", std::string());
            if (auto sid = m_sessions.streamIdForSession(sessionId)) {
                streamId = *sid;
            }
        }
        const int cols = params.value("cols", 120);
        const int rows = params.value("rows", 30);
        if (streamId == 0 || !m_sessions.resizeTerminal(streamId, cols, rows)) {
            co_return rpcErr("ERR_NOT_FOUND", "Terminal stream not found");
        }
        co_return nlohmann::json{{"ok", true}, {"streamId", streamId}, {"cols", cols}, {"rows", rows}};
    }

    if (method == "git.status") {
        const std::string repoPath = params.value("repoPath", std::string());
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
        const std::string repoPath = params.value("repoPath", std::string());
        const bool staged = params.value("staged", false);
        const std::string filter = params.value("path", std::string());
        co_return co_await m_scheduler.runBlocking([this, repoPath, staged, filter, rpcErr]() -> nlohmann::json {
            const auto d = m_git.diff(repoPath, staged, filter);
            if (!d.ok) return rpcErr("ERR_GIT", d.error);
            return {{"patch", d.value}, {"staged", staged}};
        });
    }

    if (method == "git.log") {
        const std::string repoPath = params.value("repoPath", std::string());
        const std::size_t maxCount = params.value("maxCount", static_cast<std::size_t>(30));
        co_return co_await m_scheduler.runBlocking([this, repoPath, maxCount, rpcErr]() -> nlohmann::json {
            const auto l = m_git.log(repoPath, maxCount);
            if (!l.ok) return rpcErr("ERR_GIT", l.error);
            nlohmann::json commits = nlohmann::json::array();
            for (const auto &c : l.value) commits.push_back(c.toJson());
            return {{"commits", std::move(commits)}};
        });
    }

    if (method == "git.branches") {
        const std::string repoPath = params.value("repoPath", std::string());
        const bool includeRemote = params.value("includeRemote", true);
        co_return co_await m_scheduler.runBlocking([this, repoPath, includeRemote, rpcErr]() -> nlohmann::json {
            const auto b = m_git.branches(repoPath, includeRemote);
            if (!b.ok) return rpcErr("ERR_GIT", b.error);
            nlohmann::json list = nlohmann::json::array();
            for (const auto &item : b.value) list.push_back(item.toJson());
            return {{"branches", std::move(list)}};
        });
    }

    if (method == "git.worktrees") {
        const std::string repoPath = params.value("repoPath", std::string());
        const std::string action = params.value("action", std::string("list"));
        const std::string name = params.value("name", std::string());
        const std::string wtPath = params.value("path", std::string());
        const std::string branch = params.value("branch", std::string());
        const bool force = params.value("force", false);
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
        const std::string repoPath = params.value("repoPath", std::string());
        const std::string path = params.value("path", std::string());
        co_return co_await m_scheduler.runBlocking([this, repoPath, path, rpcErr]() -> nlohmann::json {
            const auto res = m_git.stageFile(repoPath, path);
            if (!res.ok) return rpcErr("ERR_GIT", res.error);
            return {{"ok", true}, {"path", path}};
        });
    }

    if (method == "git.unstage") {
        const std::string repoPath = params.value("repoPath", std::string());
        const std::string path = params.value("path", std::string());
        co_return co_await m_scheduler.runBlocking([this, repoPath, path, rpcErr]() -> nlohmann::json {
            const auto res = m_git.unstageFile(repoPath, path);
            if (!res.ok) return rpcErr("ERR_GIT", res.error);
            return {{"ok", true}, {"path", path}};
        });
    }

    if (method == "git.commit") {
        const std::string repoPath = params.value("repoPath", std::string());
        const std::string msg = params.value("message", std::string());
        const std::string authorName = params.value("authorName", std::string());
        const std::string authorEmail = params.value("authorEmail", std::string());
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
