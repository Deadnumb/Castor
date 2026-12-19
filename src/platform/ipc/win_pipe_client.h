#pragma once

#include "core/protocol/protocol_v2.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace castor::ipc {

struct PipeEndpointConfig {
    std::string instance = "default";
    std::string dataDir;
    std::string pipePath;
    std::string token;
    std::uint32_t connectTimeoutMs = 5000;
};

struct RpcCallResult {
    bool ok = false;
    bool timedOut = false;
    int errorCode = 0;
    std::string errorCodeStr;
    std::string errorMessage;
    nlohmann::json result;
    std::vector<nlohmann::json> events;
};

// Resolves pipe endpoint and capability token with precedence:
// 1. Explicit fields in overrides
// 2. CASTOR_IPC_PIPE / CASTOR_IPC_TOKEN (and CASTOR_INSTANCE) env vars
// 3. %LOCALAPPDATA%\Castor\runtime-<instance>.json
// 4. Default user-scoped local pipe path fallback
PipeEndpointConfig resolveEndpointConfig(const PipeEndpointConfig &overrides = {});

// Windows Named Pipe client speaking Castor Protocol v2 binary framing.
class WinPipeClient {
public:
    using EventPushCallback = std::function<void(const nlohmann::json &)>;

    explicit WinPipeClient(PipeEndpointConfig config);
    ~WinPipeClient();

    WinPipeClient(const WinPipeClient &) = delete;
    WinPipeClient &operator=(const WinPipeClient &) = delete;
    WinPipeClient(WinPipeClient &&other) noexcept;
    WinPipeClient &operator=(WinPipeClient &&other) noexcept;

    const PipeEndpointConfig &config() const noexcept { return m_config; }

    void setEventCallback(EventPushCallback callback) { m_eventCallback = std::move(callback); }

    bool connect(std::string &errorOut);
    void disconnect() noexcept;
    bool isConnected() const noexcept;

    // Performs Protocol v2 Hello / HelloAck handshake with the configured capability token.
    bool hello(std::string_view clientName, std::string &errorOut, std::uint32_t timeoutMs = 5000);

    // Sends a JSON-RPC 2.0 request frame and waits for the matching RpcResponse.
    // Pushed EventPush frames received while waiting are collected and delivered to m_eventCallback.
    // Passing timeoutMs == 0 disables the client-side deadline.
    RpcCallResult rpcCall(std::string_view method,
                          const nlohmann::json &params,
                          std::uint32_t timeoutMs = 30000);

    // Waits for the next EventPush frame (automatically replying to Ping frames).
    bool readEventPush(nlohmann::json &eventOut,
                       std::uint32_t timeoutMs,
                       bool &timedOut,
                       std::string &errorOut);

    bool sendFrame(const castor::protocol::Frame &frame,
                   std::string &errorOut,
                   std::uint32_t timeoutMs = 5000);
    std::optional<castor::protocol::Frame> recvFrame(std::uint32_t timeoutMs,
                                                     bool &timedOut,
                                                     std::string &errorOut);

private:
    bool writeAll(const std::uint8_t *data,
                  std::size_t len,
                  std::uint32_t timeoutMs,
                  std::string &errorOut);
    bool readChunk(std::uint8_t *dst,
                   std::size_t cap,
                   std::size_t &bytesRead,
                   std::uint32_t timeoutMs,
                   bool &timedOut,
                   std::string &errorOut);
    void handleServerPing(std::uint32_t streamId);
    void dispatchEventPush(const nlohmann::json &payload, std::vector<nlohmann::json> *collector);

    PipeEndpointConfig m_config;
    void *m_pipe = nullptr; // HANDLE on Windows (INVALID_HANDLE_VALUE stored as nullptr)
    void *m_readEvent = nullptr;
    void *m_writeEvent = nullptr;
    castor::protocol::FrameStreamDecoder m_decoder;
    std::uint64_t m_nextRequestId = 1;
    EventPushCallback m_eventCallback;
};

} // namespace castor::ipc
