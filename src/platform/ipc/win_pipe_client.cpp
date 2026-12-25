#include "platform/ipc/win_pipe_client.h"
#include "platform/win_utf8.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace castor::ipc {

namespace {

#ifdef _WIN32

using castor::platform::formatWin32Error;
using castor::platform::getEnvUtf8;
using castor::platform::utf8ToWide;
using castor::platform::wideToUtf8;

DWORD remainingMillis(bool hasDeadline,
                      std::chrono::steady_clock::time_point deadline)
{
    if (!hasDeadline) return INFINITE;
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) return 0;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    return static_cast<DWORD>(ms > 0xFFFFFFFEll ? 0xFFFFFFFEll : ms);
}

#endif

std::string sanitizeInstance(std::string_view raw)
{
    std::string clean;
    clean.reserve(raw.size());
    for (char ch : raw) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_') {
            clean.push_back(ch);
        }
    }
    return clean.empty() ? "default" : clean;
}

void readManifestIfPresent(PipeEndpointConfig &cfg, bool allowTokenFallback)
{
    std::filesystem::path baseDir;
    if (!cfg.dataDir.empty()) {
        baseDir = castor::platform::utf8ToPath(cfg.dataDir);
    } else {
#ifdef _WIN32
        const std::string localAppData = getEnvUtf8(L"LOCALAPPDATA");
        if (localAppData.empty()) return;
        baseDir = std::filesystem::path(utf8ToWide(localAppData)) / L"Castor";
#else
        const std::string xdg = castor::platform::getEnvUtf8("XDG_CONFIG_HOME");
        if (!xdg.empty()) {
            baseDir = std::filesystem::path(xdg) / "Castor";
        } else {
            const std::string home = castor::platform::getEnvUtf8("HOME");
            if (home.empty()) return;
            baseDir = std::filesystem::path(home) / ".config" / "Castor";
        }
#endif
    }
    const std::filesystem::path manifestPath =
        baseDir / castor::platform::utf8ToPath("runtime-" + sanitizeInstance(cfg.instance) + ".json");
    std::ifstream ifs(manifestPath, std::ios::binary);
    if (!ifs.is_open()) return;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    auto parsed = castor::json::parseJson(oss.str());
    if (!parsed.ok || !parsed.value.isObject()) return;
    const castor::json::JsonValue &manifest = parsed.value;
    if (cfg.pipePath.empty() && manifest["pipe"].isString()) {
        cfg.pipePath = manifest["pipe"].asString();
    }
    if (allowTokenFallback && cfg.token.empty() && manifest["token"].isString()) {
        cfg.token = manifest["token"].asString();
    }
}

bool idsMatch(const castor::json::JsonValue &jsonId, std::uint64_t expectedId)
{
    if (jsonId.isInt()) {
        const auto v = jsonId.asInt64();
        return v >= 0 && static_cast<std::uint64_t>(v) == expectedId;
    }
    if (jsonId.isString()) {
        return jsonId.stringView() == std::to_string(expectedId);
    }
    return false;
}

void populateRpcError(RpcCallResult &out, const castor::json::JsonValue &errObj)
{
    out.ok = false;
    const castor::json::JsonValue &code = errObj["code"];
    if (code.isInt()) {
        out.errorCode = code.asInt();
    } else if (code.isString()) {
        out.errorCodeStr = code.asString();
    }
    out.errorMessage = errObj["message"].isString() ? errObj["message"].asString() : std::string("RPC error");
    const castor::json::JsonValue &dataCode = errObj["data"]["errorCode"];
    if (dataCode.isString()) {
        out.errorCodeStr = dataCode.asString();
    }
}

} // namespace

PipeEndpointConfig resolveEndpointConfig(const PipeEndpointConfig &overrides)
{
    PipeEndpointConfig cfg = overrides;
    if (cfg.instance.empty()) {
        cfg.instance = "default";
    }
    bool isScoped = false;
#ifdef _WIN32
    if (cfg.dataDir.empty()) {
        if (cfg.instance == "default") {
            const std::string envInstance = getEnvUtf8(L"CASTOR_INSTANCE");
            if (!envInstance.empty()) {
                cfg.instance = envInstance;
            }
        }
        if (cfg.pipePath.empty()) {
            cfg.pipePath = getEnvUtf8(L"CASTOR_IPC_PIPE");
        }
        if (cfg.token.empty()) {
            cfg.token = getEnvUtf8(L"CASTOR_IPC_TOKEN");
        }
    }
    const std::string scopedEnv = getEnvUtf8(L"CASTOR_ORCH_SCOPED");
    isScoped = (scopedEnv == "1" || scopedEnv == "true" || scopedEnv == "TRUE");
#endif
    if (cfg.pipePath.empty() || (!isScoped && cfg.token.empty())) {
        readManifestIfPresent(cfg, !isScoped);
    }
    if (cfg.pipePath.empty()) {
        cfg.pipePath = castor::protocol::defaultLocalIpcEndpoint(cfg.instance);
    }
    return cfg;
}

WinPipeClient::WinPipeClient(PipeEndpointConfig config)
    : m_config(std::move(config))
{
}

WinPipeClient::~WinPipeClient()
{
    disconnect();
}

WinPipeClient::WinPipeClient(WinPipeClient &&other) noexcept
    : m_config(std::move(other.m_config))
    , m_pipe(std::exchange(other.m_pipe, nullptr))
    , m_readEvent(std::exchange(other.m_readEvent, nullptr))
    , m_writeEvent(std::exchange(other.m_writeEvent, nullptr))
    , m_decoder(std::move(other.m_decoder))
    , m_nextRequestId(other.m_nextRequestId)
    , m_eventCallback(std::move(other.m_eventCallback))
{
}

WinPipeClient &WinPipeClient::operator=(WinPipeClient &&other) noexcept
{
    if (this != &other) {
        disconnect();
        m_config = std::move(other.m_config);
        m_pipe = std::exchange(other.m_pipe, nullptr);
        m_readEvent = std::exchange(other.m_readEvent, nullptr);
        m_writeEvent = std::exchange(other.m_writeEvent, nullptr);
        m_decoder = std::move(other.m_decoder);
        m_nextRequestId = other.m_nextRequestId;
        m_eventCallback = std::move(other.m_eventCallback);
    }
    return *this;
}

bool WinPipeClient::isConnected() const noexcept
{
    return m_pipe != nullptr;
}

bool WinPipeClient::connect(std::string &errorOut)
{
    disconnect();
#ifdef _WIN32
    if (m_config.pipePath.empty()) {
        errorOut = "IPC pipe path is empty";
        return false;
    }
    const std::wstring widePipe = utf8ToWide(m_config.pipePath);
    if (widePipe.empty()) {
        errorOut = "Failed to convert pipe path to UTF-16";
        return false;
    }

    const bool hasDeadline = m_config.connectTimeoutMs > 0;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(m_config.connectTimeoutMs);

    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (;;) {
        pipe = CreateFileW(
            widePipe.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED,
            nullptr);
        if (pipe != INVALID_HANDLE_VALUE) {
            break;
        }
        const DWORD err = GetLastError();
        if (err != ERROR_PIPE_BUSY) {
            errorOut = "Failed to connect to named pipe '" + m_config.pipePath + "': " + formatWin32Error(err);
            return false;
        }
        const DWORD waitMs = remainingMillis(hasDeadline, deadline);
        if (waitMs == 0 || !WaitNamedPipeW(widePipe.c_str(), waitMs)) {
            const DWORD waitErr = GetLastError();
            errorOut = "Timed out waiting for named pipe '" + m_config.pipePath + "': " + formatWin32Error(waitErr);
            return false;
        }
    }

    HANDLE readEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE writeEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!readEv || !writeEv) {
        if (readEv) CloseHandle(readEv);
        if (writeEv) CloseHandle(writeEv);
        CloseHandle(pipe);
        errorOut = "Failed to create overlapped I/O events";
        return false;
    }

    m_pipe = pipe;
    m_readEvent = readEv;
    m_writeEvent = writeEv;
    m_decoder.reset();
    return true;
#else
    errorOut = "Windows Named Pipe client is unavailable on this platform";
    return false;
#endif
}

void WinPipeClient::disconnect() noexcept
{
#ifdef _WIN32
    if (m_pipe) {
        CloseHandle(static_cast<HANDLE>(m_pipe));
        m_pipe = nullptr;
    }
    if (m_readEvent) {
        CloseHandle(static_cast<HANDLE>(m_readEvent));
        m_readEvent = nullptr;
    }
    if (m_writeEvent) {
        CloseHandle(static_cast<HANDLE>(m_writeEvent));
        m_writeEvent = nullptr;
    }
#endif
    m_decoder.reset();
}

bool WinPipeClient::writeAll(const std::uint8_t *data,
                             std::size_t len,
                             std::uint32_t timeoutMs,
                             std::string &errorOut)
{
#ifdef _WIN32
    if (!m_pipe || !m_writeEvent) {
        errorOut = "Pipe is not connected";
        return false;
    }
    const bool hasDeadline = timeoutMs > 0;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    HANDLE pipe = static_cast<HANDLE>(m_pipe);
    HANDLE ev = static_cast<HANDLE>(m_writeEvent);
    std::size_t sent = 0;

    while (sent < len) {
        ResetEvent(ev);
        OVERLAPPED ov{};
        ov.hEvent = ev;
        const std::size_t remaining = len - sent;
        const DWORD chunk = static_cast<DWORD>(remaining > 65536u ? 65536u : remaining);
        DWORD written = 0;
        const BOOL ok = WriteFile(pipe, data + sent, chunk, &written, &ov);
        if (!ok) {
            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                errorOut = "Named pipe write failed: " + formatWin32Error(err);
                return false;
            }
            const DWORD waitMs = remainingMillis(hasDeadline, deadline);
            const DWORD waitRes = WaitForSingleObject(ev, waitMs);
            if (waitRes == WAIT_TIMEOUT) {
                CancelIoEx(pipe, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(pipe, &ov, &dummy, TRUE);
                errorOut = "Named pipe write timed out";
                return false;
            }
            if (waitRes != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &ov);
                errorOut = "Named pipe write wait failed";
                return false;
            }
            if (!GetOverlappedResult(pipe, &ov, &written, FALSE)) {
                errorOut = "Named pipe write failed: " + formatWin32Error(GetLastError());
                return false;
            }
        }
        if (written == 0) {
            errorOut = "Named pipe write made no progress";
            return false;
        }
        sent += written;
    }
    return true;
#else
    (void)data;
    (void)len;
    (void)timeoutMs;
    errorOut = "Windows Named Pipe client is unavailable on this platform";
    return false;
#endif
}

bool WinPipeClient::readChunk(std::uint8_t *dst,
                              std::size_t cap,
                              std::size_t &bytesRead,
                              std::uint32_t timeoutMs,
                              bool &timedOut,
                              std::string &errorOut)
{
    bytesRead = 0;
    timedOut = false;
#ifdef _WIN32
    if (!m_pipe || !m_readEvent) {
        errorOut = "Pipe is not connected";
        return false;
    }
    HANDLE pipe = static_cast<HANDLE>(m_pipe);
    HANDLE ev = static_cast<HANDLE>(m_readEvent);
    ResetEvent(ev);
    OVERLAPPED ov{};
    ov.hEvent = ev;
    DWORD read = 0;
    const BOOL ok = ReadFile(pipe, dst, static_cast<DWORD>(cap), &read, &ov);
    if (!ok) {
        const DWORD err = GetLastError();
        if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) {
            errorOut = "Named pipe closed by server";
            return false;
        }
        if (err != ERROR_IO_PENDING) {
            errorOut = "Named pipe read failed: " + formatWin32Error(err);
            return false;
        }
        const DWORD waitMs = timeoutMs == 0 ? INFINITE : static_cast<DWORD>(timeoutMs);
        const DWORD waitRes = WaitForSingleObject(ev, waitMs);
        if (waitRes == WAIT_TIMEOUT) {
            CancelIoEx(pipe, &ov);
            DWORD dummy = 0;
            GetOverlappedResult(pipe, &ov, &dummy, TRUE);
            timedOut = true;
            errorOut = "Named pipe read timed out";
            return false;
        }
        if (waitRes != WAIT_OBJECT_0) {
            CancelIoEx(pipe, &ov);
            errorOut = "Named pipe read wait failed";
            return false;
        }
        if (!GetOverlappedResult(pipe, &ov, &read, FALSE)) {
            const DWORD resErr = GetLastError();
            if (resErr == ERROR_BROKEN_PIPE || resErr == ERROR_PIPE_NOT_CONNECTED) {
                errorOut = "Named pipe closed by server";
            } else {
                errorOut = "Named pipe read failed: " + formatWin32Error(resErr);
            }
            return false;
        }
    }
    if (read == 0) {
        errorOut = "Named pipe closed by server";
        return false;
    }
    bytesRead = read;
    return true;
#else
    (void)dst;
    (void)cap;
    (void)timeoutMs;
    errorOut = "Windows Named Pipe client is unavailable on this platform";
    return false;
#endif
}

bool WinPipeClient::sendFrame(const castor::protocol::Frame &frame,
                              std::string &errorOut,
                              std::uint32_t timeoutMs)
{
    const auto wire = castor::protocol::encodeFrame(frame);
    return writeAll(wire.data(), wire.size(), timeoutMs, errorOut);
}

std::optional<castor::protocol::Frame> WinPipeClient::recvFrame(std::uint32_t timeoutMs,
                                                                bool &timedOut,
                                                                std::string &errorOut)
{
    timedOut = false;
    const bool hasDeadline = timeoutMs > 0;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::uint8_t buffer[16384];

    for (;;) {
        if (auto frame = m_decoder.popFrame(); frame.has_value()) {
            return frame;
        }
        if (m_decoder.hasError()) {
            errorOut = m_decoder.errorMessage();
            return std::nullopt;
        }
        std::uint32_t sliceMs = 0;
        if (hasDeadline) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                timedOut = true;
                errorOut = "Timed out waiting for Protocol v2 frame";
                return std::nullopt;
            }
            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            sliceMs = static_cast<std::uint32_t>(rem <= 0 ? 1 : (rem > 0xFFFFFFFEll ? 0xFFFFFFFEll : rem));
        }
        std::size_t bytesRead = 0;
        if (!readChunk(buffer, sizeof(buffer), bytesRead, sliceMs, timedOut, errorOut)) {
            return std::nullopt;
        }
        m_decoder.feed(buffer, bytesRead);
    }
}

void WinPipeClient::handleServerPing(std::uint32_t streamId)
{
    castor::protocol::Frame pong;
    pong.type = castor::protocol::FrameType::Pong;
    pong.streamId = streamId;
    std::string ignored;
    (void)sendFrame(pong, ignored, 2000);
}

void WinPipeClient::dispatchEventPush(const castor::json::JsonValue &payload,
                                      std::vector<castor::json::JsonValue> *collector)
{
    if (collector) {
        collector->push_back(payload);
    }
    if (m_eventCallback) {
        m_eventCallback(payload);
    }
}

bool WinPipeClient::hello(std::string_view clientName,
                          std::string &errorOut,
                          std::uint32_t timeoutMs)
{
    const auto body = castor::json::JsonValue::object({
        {"version", castor::protocol::kProtocolVersion},
        {"token", m_config.token},
        {"client", clientName},
    });
    const auto wire = castor::protocol::encodeJsonFrame(
        castor::protocol::FrameType::Hello, body.dump(), 0);
    if (!writeAll(wire.data(), wire.size(), timeoutMs, errorOut)) {
        return false;
    }

    bool timedOut = false;
    const auto reply = recvFrame(timeoutMs, timedOut, errorOut);
    if (!reply.has_value()) {
        return false;
    }
    if (reply->type == castor::protocol::FrameType::HelloAck) {
        return true;
    }
    if (reply->type == castor::protocol::FrameType::Error) {
        const auto parsed = castor::json::parseJson(reply->payloadAsString());
        if (parsed.value["message"].isString()) {
            errorOut = parsed.value["message"].asString();
        } else if (parsed.value["error"].isString()) {
            errorOut = parsed.value["error"].asString();
        } else {
            errorOut = reply->payloadAsString().empty() ? "Handshake rejected by runtime" : reply->payloadAsString();
        }
        return false;
    }
    errorOut = "Unexpected frame type during Protocol v2 handshake";
    return false;
}

RpcCallResult WinPipeClient::rpcCall(std::string_view method,
                                     const castor::json::JsonValue &params,
                                     std::uint32_t timeoutMs)
{
    RpcCallResult res;
    const std::uint64_t reqId = m_nextRequestId++;
    const auto reqObj = castor::json::JsonValue::object({
        {"jsonrpc", "2.0"},
        {"id", reqId},
        {"method", method},
        {"params", params.isNull() ? castor::json::JsonValue::object() : params},
    });
    const auto wire = castor::protocol::encodeJsonFrame(
        castor::protocol::FrameType::RpcRequest, reqObj.dump(), 0);
    const std::uint32_t sendTimeoutMs = timeoutMs == 0 ? 5000 : timeoutMs;
    if (!writeAll(wire.data(), wire.size(), sendTimeoutMs, res.errorMessage)) {
        return res;
    }

    const bool hasDeadline = timeoutMs > 0;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    for (;;) {
        std::uint32_t waitMs = 0;
        if (hasDeadline) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                res.timedOut = true;
                res.errorMessage = "Timed out waiting for RPC response";
                return res;
            }
            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            waitMs = static_cast<std::uint32_t>(rem <= 0 ? 1 : (rem > 0xFFFFFFFEll ? 0xFFFFFFFEll : rem));
        }
        bool timedOut = false;
        std::string recvErr;
        const auto frame = recvFrame(waitMs, timedOut, recvErr);
        if (!frame.has_value()) {
            res.timedOut = timedOut;
            res.errorMessage = recvErr;
            return res;
        }
        if (frame->type == castor::protocol::FrameType::Ping) {
            handleServerPing(frame->streamId);
            continue;
        }
        if (frame->type == castor::protocol::FrameType::EventPush) {
            auto parsed = castor::json::parseJson(frame->payloadAsString());
            if (parsed.ok) {
                dispatchEventPush(parsed.value, &res.events);
            }
            continue;
        }
        if (frame->type == castor::protocol::FrameType::Error) {
            const auto parsed = castor::json::parseJson(frame->payloadAsString());
            if (parsed.value["error"].isObject()) {
                populateRpcError(res, parsed.value["error"]);
            } else if (parsed.value["message"].isString()) {
                res.errorMessage = parsed.value["message"].asString();
            } else {
                res.errorMessage = frame->payloadAsString();
            }
            return res;
        }
        if (frame->type == castor::protocol::FrameType::RpcResponse) {
            auto parsedDoc = castor::json::parseJson(frame->payloadAsString());
            castor::json::JsonValue &parsed = parsedDoc.value;
            // Reads go through a const reference: the mutable operator[] inserts a null member,
            // which would add "error": null to every clean reply and replace a result that is not
            // an object (an array, a scalar, null) with {"error": null}.
            const castor::json::JsonValue &doc = parsed;
            if (!doc.isObject()) {
                res.errorMessage = "Malformed JSON in RpcResponse frame";
                return res;
            }
            if (!doc["id"].isNull() && !idsMatch(doc["id"], reqId)) {
                continue;
            }
            if (doc["error"].isObject()) {
                populateRpcError(res, doc["error"]);
                return res;
            }
            if (castor::json::JsonValue *result = parsed.find("result")) {
                // Handle handlers that wrap domain errors in result.error. Only an object can
                // hold that member; any other result kind reaches the caller untouched.
                if (result->isObject()) {
                    const castor::json::JsonValue *nested = result->find("error");
                    if (nested && nested->isObject()) {
                        populateRpcError(res, *nested);
                        return res;
                    }
                }
                res.ok = true;
                res.result = std::move(*result);
                return res;
            }
            res.ok = true;
            res.result = castor::json::JsonValue::object();
            return res;
        }
    }
}

bool WinPipeClient::readEventPush(castor::json::JsonValue &eventOut,
                                  std::uint32_t timeoutMs,
                                  bool &timedOut,
                                  std::string &errorOut)
{
    timedOut = false;
    const bool hasDeadline = timeoutMs > 0;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    for (;;) {
        std::uint32_t waitMs = 0;
        if (hasDeadline) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                timedOut = true;
                errorOut = "Timed out waiting for EventPush frame";
                return false;
            }
            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            waitMs = static_cast<std::uint32_t>(rem <= 0 ? 1 : (rem > 0xFFFFFFFEll ? 0xFFFFFFFEll : rem));
        }
        const auto frame = recvFrame(waitMs, timedOut, errorOut);
        if (!frame.has_value()) {
            return false;
        }
        if (frame->type == castor::protocol::FrameType::Ping) {
            handleServerPing(frame->streamId);
            continue;
        }
        if (frame->type == castor::protocol::FrameType::EventPush) {
            auto parsed = castor::json::parseJson(frame->payloadAsString());
            if (!parsed.ok) {
                errorOut = "Malformed JSON in EventPush frame";
                return false;
            }
            eventOut = std::move(parsed.value);
            if (m_eventCallback) m_eventCallback(eventOut);
            return true;
        }
    }
}

std::unique_ptr<LocalIpcClient> createLocalIpcClient(PipeEndpointConfig config)
{
    return std::make_unique<WinPipeClient>(std::move(config));
}

} // namespace castor::ipc
