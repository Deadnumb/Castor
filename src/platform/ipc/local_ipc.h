#pragma once

#include "core/json/json_value.h"
#include "core/protocol/protocol_v2.h"

#include <asio.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace castor::platform {

struct IpcPeerInfo {
    std::uint32_t processId = 0;
    std::string description;
};

// Cross-platform asynchronous byte-stream IPC connection driven by Asio coroutines.
class IpcConnection {
public:
    virtual ~IpcConnection() = default;

    virtual asio::awaitable<std::size_t> asyncReadSome(std::uint8_t *buf,
                                                       std::size_t maxLen,
                                                       asio::error_code &ec) = 0;
    virtual asio::awaitable<std::size_t> asyncWriteAll(const std::uint8_t *data,
                                                       std::size_t len,
                                                       asio::error_code &ec) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const noexcept = 0;
    virtual IpcPeerInfo peerInfo() const = 0;
};

// Cross-platform asynchronous local IPC server listener (Named Pipe on Windows, Unix socket on POSIX).
class IpcServerTransport {
public:
    virtual ~IpcServerTransport() = default;

    virtual const std::string &endpoint() const noexcept = 0;
    virtual asio::awaitable<std::shared_ptr<IpcConnection>> accept(asio::error_code &ec) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const noexcept = 0;
};

std::unique_ptr<IpcServerTransport> createLocalIpcServer(asio::io_context &io,
                                                         std::string endpoint,
                                                         std::string &errorOut);

} // namespace castor::platform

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
    castor::json::JsonValue result;
    std::vector<castor::json::JsonValue> events;
};

// Resolves local IPC endpoint and capability token with precedence:
// 1. Explicit fields in overrides
// 2. CASTOR_IPC_PIPE / CASTOR_IPC_TOKEN (and CASTOR_INSTANCE) env vars
// 3. Persistent runtime-<instance>.json manifest in the platform data directory
// 4. Default user-scoped local IPC path fallback
PipeEndpointConfig resolveEndpointConfig(const PipeEndpointConfig &overrides = {});

// Platform-neutral local IPC client speaking Castor Protocol v2 binary framing.
class LocalIpcClient {
public:
    using EventPushCallback = std::function<void(const castor::json::JsonValue &)>;

    virtual ~LocalIpcClient() = default;

    virtual const PipeEndpointConfig &config() const noexcept = 0;
    virtual void setEventCallback(EventPushCallback callback) = 0;

    virtual bool connect(std::string &errorOut) = 0;
    virtual void disconnect() noexcept = 0;
    virtual bool isConnected() const noexcept = 0;

    virtual bool hello(std::string_view clientName, std::string &errorOut, std::uint32_t timeoutMs = 5000) = 0;

    virtual RpcCallResult rpcCall(std::string_view method,
                                  const castor::json::JsonValue &params,
                                  std::uint32_t timeoutMs = 30000) = 0;

    virtual bool readEventPush(castor::json::JsonValue &eventOut,
                               std::uint32_t timeoutMs,
                               bool &timedOut,
                               std::string &errorOut) = 0;

    virtual bool sendFrame(const castor::protocol::Frame &frame,
                           std::string &errorOut,
                           std::uint32_t timeoutMs = 5000) = 0;
    virtual std::optional<castor::protocol::Frame> recvFrame(std::uint32_t timeoutMs,
                                                             bool &timedOut,
                                                             std::string &errorOut) = 0;
};

std::unique_ptr<LocalIpcClient> createLocalIpcClient(PipeEndpointConfig config);

} // namespace castor::ipc
