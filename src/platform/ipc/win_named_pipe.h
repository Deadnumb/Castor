#pragma once

#include "platform/ipc/local_ipc.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace castor::platform {

#ifdef _WIN32

// Overlapped Windows Named Pipe connection backed by asio::windows::stream_handle.
class WinNamedPipeConnection final : public IpcConnection {
public:
    WinNamedPipeConnection(asio::io_context &io, HANDLE handle);
    ~WinNamedPipeConnection() override;

    WinNamedPipeConnection(const WinNamedPipeConnection &) = delete;
    WinNamedPipeConnection &operator=(const WinNamedPipeConnection &) = delete;

    asio::awaitable<std::size_t> asyncReadSome(std::uint8_t *buf,
                                               std::size_t maxLen,
                                               asio::error_code &ec) override;
    asio::awaitable<std::size_t> asyncWriteAll(const std::uint8_t *data,
                                               std::size_t len,
                                               asio::error_code &ec) override;
    void close() override;
    bool isOpen() const noexcept override;
    IpcPeerInfo peerInfo() const override;

    HANDLE nativeHandle() noexcept;

private:
    mutable std::mutex m_mutex;
    asio::windows::stream_handle m_handle;
    std::atomic<bool> m_open{true};
    IpcPeerInfo m_peer;
};

// Windows Named Pipe server enforcing a strict current-user-only DACL (D:(A;;GA;;;<USER_SID>))
// and PIPE_REJECT_REMOTE_CLIENTS so only the owning local user account can connect.
class WinNamedPipeServer final : public IpcServerTransport {
public:
    WinNamedPipeServer(asio::io_context &io, std::string endpoint, std::uint32_t maxInstances = 64);
    ~WinNamedPipeServer() override;

    WinNamedPipeServer(const WinNamedPipeServer &) = delete;
    WinNamedPipeServer &operator=(const WinNamedPipeServer &) = delete;

    const std::string &endpoint() const noexcept override { return m_endpoint; }
    // Acquires the per-user single-instance mutex and binds the first pipe handle synchronously.
    bool start(std::string &errorOut);
    asio::awaitable<std::shared_ptr<IpcConnection>> accept(asio::error_code &ec) override;
    void close() override;
    bool isOpen() const noexcept override { return !m_closed.load(std::memory_order_acquire); }

    // Builds an SDDL string granting generic-all access exclusively to the current process user SID.
    static bool buildCurrentUserDaclSddl(std::wstring &outSddl, std::string &errorOut);

private:
    static bool buildCurrentUserSidString(std::wstring &outSid, std::string &errorOut);
    std::wstring buildInstanceMutexName() const;
    HANDLE createPipeInstance(bool firstInstance, asio::error_code &ec) const;

    asio::io_context &m_io;
    std::string m_endpoint;
    std::wstring m_endpointWide;
    std::uint32_t m_maxInstances = 64;
    std::atomic<bool> m_closed{false};
    bool m_started = false;
    bool m_firstInstance = true;

    HANDLE m_instanceMutex = nullptr;
    std::mutex m_pendingMutex;
    HANDLE m_initialPipeHandle = INVALID_HANDLE_VALUE;
    HANDLE m_pendingHandle = INVALID_HANDLE_VALUE;
};

#endif // _WIN32

} // namespace castor::platform
