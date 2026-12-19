#pragma once

#include <asio.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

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
