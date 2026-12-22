#pragma once

#include "platform/ipc/local_ipc.h"

namespace castor::ipc {

// Windows Named Pipe client speaking Castor Protocol v2 binary framing.
class WinPipeClient final : public LocalIpcClient {
public:
    explicit WinPipeClient(PipeEndpointConfig config);
    ~WinPipeClient() override;

    WinPipeClient(const WinPipeClient &) = delete;
    WinPipeClient &operator=(const WinPipeClient &) = delete;
    WinPipeClient(WinPipeClient &&other) noexcept;
    WinPipeClient &operator=(WinPipeClient &&other) noexcept;

    const PipeEndpointConfig &config() const noexcept override { return m_config; }

    void setEventCallback(EventPushCallback callback) override { m_eventCallback = std::move(callback); }

    bool connect(std::string &errorOut) override;
    void disconnect() noexcept override;
    bool isConnected() const noexcept override;

    // Performs Protocol v2 Hello / HelloAck handshake with the configured capability token.
    bool hello(std::string_view clientName, std::string &errorOut, std::uint32_t timeoutMs = 5000) override;

    // Sends a JSON-RPC 2.0 request frame and waits for the matching RpcResponse.
    // Pushed EventPush frames received while waiting are collected and delivered to m_eventCallback.
    // Passing timeoutMs == 0 disables the client-side deadline.
    RpcCallResult rpcCall(std::string_view method,
                          const castor::json::JsonValue &params,
                          std::uint32_t timeoutMs = 30000) override;

    // Waits for the next EventPush frame (automatically replying to Ping frames).
    bool readEventPush(castor::json::JsonValue &eventOut,
                       std::uint32_t timeoutMs,
                       bool &timedOut,
                       std::string &errorOut) override;

    bool sendFrame(const castor::protocol::Frame &frame,
                   std::string &errorOut,
                   std::uint32_t timeoutMs = 5000) override;
    std::optional<castor::protocol::Frame> recvFrame(std::uint32_t timeoutMs,
                                                     bool &timedOut,
                                                     std::string &errorOut) override;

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
    void dispatchEventPush(const castor::json::JsonValue &payload, std::vector<castor::json::JsonValue> *collector);

    PipeEndpointConfig m_config;
    void *m_pipe = nullptr; // HANDLE on Windows (INVALID_HANDLE_VALUE stored as nullptr)
    void *m_readEvent = nullptr;
    void *m_writeEvent = nullptr;
    castor::protocol::FrameStreamDecoder m_decoder;
    std::uint64_t m_nextRequestId = 1;
    EventPushCallback m_eventCallback;
};

} // namespace castor::ipc
