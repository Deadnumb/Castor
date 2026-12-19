#include "platform/ipc/win_named_pipe.h"

#ifdef _WIN32
#include <sddl.h>
#include <vector>
#endif

namespace castor::platform {

#ifdef _WIN32

namespace {

std::wstring utf8ToWide(const std::string &utf8)
{
    if (utf8.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string formatWin32Error(DWORD code)
{
    char *buf = nullptr;
    const DWORD len = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<LPSTR>(&buf), 0, nullptr);
    std::string out = "Win32 error " + std::to_string(code);
    if (len > 0 && buf) {
        std::string msg(buf, len);
        while (!msg.empty() && (msg.back() == '\r' || msg.back() == '\n' || msg.back() == ' ')) {
            msg.pop_back();
        }
        if (!msg.empty()) {
            out += ": " + msg;
        }
        LocalFree(buf);
    }
    return out;
}

} // namespace

WinNamedPipeConnection::WinNamedPipeConnection(asio::io_context &io, HANDLE handle)
    : m_handle(io, handle)
{
    ULONG clientPid = 0;
    if (GetNamedPipeClientProcessId(handle, &clientPid)) {
        m_peer.processId = static_cast<std::uint32_t>(clientPid);
        m_peer.description = "pipe-pid:" + std::to_string(clientPid);
    } else {
        m_peer.description = "pipe-client";
    }
}

WinNamedPipeConnection::~WinNamedPipeConnection()
{
    close();
}

asio::awaitable<std::size_t> WinNamedPipeConnection::asyncReadSome(std::uint8_t *buf,
                                                                   std::size_t maxLen,
                                                                   asio::error_code &ec)
{
    ec.clear();
    if (!m_open.load(std::memory_order_acquire)) {
        ec = asio::error::operation_aborted;
        co_return 0;
    }
    auto [readEc, bytes] = co_await m_handle.async_read_some(
        asio::buffer(buf, maxLen), asio::as_tuple(asio::use_awaitable));
    ec = readEc;
    co_return bytes;
}

asio::awaitable<std::size_t> WinNamedPipeConnection::asyncWriteAll(const std::uint8_t *data,
                                                                   std::size_t len,
                                                                   asio::error_code &ec)
{
    ec.clear();
    if (!m_open.load(std::memory_order_acquire)) {
        ec = asio::error::operation_aborted;
        co_return 0;
    }
    auto [writeEc, bytes] = co_await asio::async_write(
        m_handle, asio::buffer(data, len), asio::as_tuple(asio::use_awaitable));
    ec = writeEc;
    co_return bytes;
}

void WinNamedPipeConnection::close()
{
    if (!m_open.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_handle.is_open()) {
        asio::error_code ignore;
        HANDLE raw = m_handle.native_handle();
        if (raw && raw != INVALID_HANDLE_VALUE) {
            CancelIoEx(raw, nullptr);
            DisconnectNamedPipe(raw);
        }
        m_handle.close(ignore);
    }
}

bool WinNamedPipeConnection::isOpen() const noexcept
{
    return m_open.load(std::memory_order_acquire);
}

IpcPeerInfo WinNamedPipeConnection::peerInfo() const
{
    return m_peer;
}

HANDLE WinNamedPipeConnection::nativeHandle() noexcept
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_handle.is_open() ? m_handle.native_handle() : INVALID_HANDLE_VALUE;
}

WinNamedPipeServer::WinNamedPipeServer(asio::io_context &io,
                                       std::string endpoint,
                                       std::uint32_t maxInstances)
    : m_io(io)
    , m_endpoint(std::move(endpoint))
    , m_endpointWide(utf8ToWide(m_endpoint))
    , m_maxInstances(maxInstances == 0 ? 64 : maxInstances)
{
}

WinNamedPipeServer::~WinNamedPipeServer()
{
    close();
}

bool WinNamedPipeServer::buildCurrentUserDaclSddl(std::wstring &outSddl, std::string &errorOut)
{
    outSddl.clear();
    errorOut.clear();

    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        errorOut = "OpenProcessToken failed: " + formatWin32Error(GetLastError());
        return false;
    }

    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    if (needed == 0) {
        const DWORD err = GetLastError();
        CloseHandle(token);
        errorOut = "GetTokenInformation sizing failed: " + formatWin32Error(err);
        return false;
    }

    std::vector<BYTE> buffer(needed);
    if (!GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed)) {
        const DWORD err = GetLastError();
        CloseHandle(token);
        errorOut = "GetTokenInformation(TokenUser) failed: " + formatWin32Error(err);
        return false;
    }
    CloseHandle(token);

    const auto *userInfo = reinterpret_cast<const TOKEN_USER *>(buffer.data());
    LPWSTR sidStr = nullptr;
    if (!ConvertSidToStringSidW(userInfo->User.Sid, &sidStr) || !sidStr) {
        errorOut = "ConvertSidToStringSidW failed: " + formatWin32Error(GetLastError());
        return false;
    }

    outSddl = L"D:(A;;GA;;;";
    outSddl += sidStr;
    outSddl += L")";
    LocalFree(sidStr);
    return true;
}

HANDLE WinNamedPipeServer::createPipeInstance(bool firstInstance, asio::error_code &ec) const
{
    ec.clear();
    std::wstring sddl;
    std::string sddlErr;
    if (!buildCurrentUserDaclSddl(sddl, sddlErr)) {
        ec = asio::error::access_denied;
        return INVALID_HANDLE_VALUE;
    }

    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &sd, nullptr) || !sd) {
        ec = asio::error_code(static_cast<int>(GetLastError()), asio::error::get_system_category());
        return INVALID_HANDLE_VALUE;
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
    if (firstInstance) {
        openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
    }

    const DWORD pipeMode = PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
    const DWORD maxInst = (m_maxInstances > PIPE_UNLIMITED_INSTANCES)
                              ? PIPE_UNLIMITED_INSTANCES
                              : static_cast<DWORD>(m_maxInstances);

    HANDLE hPipe = CreateNamedPipeW(
        m_endpointWide.c_str(),
        openMode,
        pipeMode,
        maxInst,
        65536,
        65536,
        0,
        &sa);
    const DWORD createErr = (hPipe == INVALID_HANDLE_VALUE) ? GetLastError() : ERROR_SUCCESS;
    LocalFree(sd);

    if (hPipe == INVALID_HANDLE_VALUE) {
        ec = asio::error_code(static_cast<int>(createErr), asio::error::get_system_category());
    }
    return hPipe;
}

asio::awaitable<std::shared_ptr<IpcConnection>> WinNamedPipeServer::accept(asio::error_code &ec)
{
    ec.clear();
    if (m_closed.load(std::memory_order_acquire)) {
        ec = asio::error::operation_aborted;
        co_return nullptr;
    }

    HANDLE hPipe = createPipeInstance(m_firstInstance, ec);
    if (hPipe == INVALID_HANDLE_VALUE || ec) {
        co_return nullptr;
    }
    m_firstInstance = false;

    // Bind pipe to the io_context IOCP before issuing overlapped ConnectNamedPipe.
    auto conn = std::make_shared<WinNamedPipeConnection>(m_io, hPipe);
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        if (m_closed.load(std::memory_order_acquire)) {
            conn->close();
            ec = asio::error::operation_aborted;
            co_return nullptr;
        }
        m_pendingHandle = hPipe;
    }

    auto token = asio::as_tuple(asio::use_awaitable);
    auto [connectEc, ignoredBytes] = co_await asio::async_initiate<
        decltype(token),
        void(asio::error_code, std::size_t)>(
        [this, hPipe](auto handler) {
            asio::windows::overlapped_ptr overlapped(m_io.get_executor(), std::move(handler));
            const BOOL ok = ConnectNamedPipe(hPipe, overlapped.get());
            if (ok) {
                overlapped.complete(asio::error_code{}, 0);
                return;
            }
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                overlapped.release();
            } else if (err == ERROR_PIPE_CONNECTED) {
                overlapped.complete(asio::error_code{}, 0);
            } else {
                overlapped.complete(
                    asio::error_code(static_cast<int>(err), asio::error::get_system_category()), 0);
            }
        },
        token);
    (void)ignoredBytes;

    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        if (m_pendingHandle == hPipe) {
            m_pendingHandle = INVALID_HANDLE_VALUE;
        }
    }

    if (connectEc || m_closed.load(std::memory_order_acquire)) {
        conn->close();
        ec = connectEc ? connectEc : asio::error::operation_aborted;
        co_return nullptr;
    }

    co_return conn;
}

void WinNamedPipeServer::close()
{
    if (m_closed.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    HANDLE pending = INVALID_HANDLE_VALUE;
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        pending = m_pendingHandle;
        m_pendingHandle = INVALID_HANDLE_VALUE;
    }
    if (pending != INVALID_HANDLE_VALUE) {
        CancelIoEx(pending, nullptr);
    }
}

#endif // _WIN32

std::unique_ptr<IpcServerTransport> createLocalIpcServer(asio::io_context &io,
                                                         std::string endpoint,
                                                         std::string &errorOut)
{
    errorOut.clear();
#ifdef _WIN32
    return std::make_unique<WinNamedPipeServer>(io, std::move(endpoint));
#else
    (void)io;
    (void)endpoint;
    errorOut = "Local IPC server transport is not implemented on this platform";
    return nullptr;
#endif
}

} // namespace castor::platform
