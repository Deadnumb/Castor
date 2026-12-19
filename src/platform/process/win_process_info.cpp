#include "platform/process/process_info.h"
#include "platform/win_utf8.h"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <limits>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <io.h>

namespace castor::platform {

namespace {

std::atomic<void (*)()> g_termHandler{nullptr};

void handlePosixSignal(int /*sig*/)
{
    if (auto fn = g_termHandler.load(std::memory_order_acquire)) {
        fn();
    }
}

BOOL WINAPI handleConsoleCtrl(DWORD ctrlType)
{
    switch (ctrlType) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        if (auto fn = g_termHandler.load(std::memory_order_acquire)) {
            fn();
        }
        return TRUE;
    default:
        return FALSE;
    }
}

} // namespace

std::uint32_t currentPid() noexcept
{
    return static_cast<std::uint32_t>(::GetCurrentProcessId());
}

bool isStreamTty(bool isStderr) noexcept
{
    FILE *stream = isStderr ? stderr : stdout;
    return _isatty(_fileno(stream)) != 0;
}

std::string currentUserName()
{
    wchar_t buf[256] = {};
    DWORD len = static_cast<DWORD>(std::size(buf));
    if (::GetUserNameW(buf, &len) && len > 1) {
        std::string utf8 = wideToUtf8(std::wstring_view(buf, len - 1));
        if (!utf8.empty()) {
            return utf8;
        }
    }
    return "user";
}

bool fillSecureRandom(std::uint8_t *buf, std::size_t len) noexcept
{
    if (len == 0) {
        return true;
    }
    if (!buf) {
        return false;
    }
    std::size_t offset = 0;
    const std::size_t maxChunk = static_cast<std::size_t>(std::numeric_limits<ULONG>::max());
    while (offset < len) {
        const std::size_t chunk = (len - offset > maxChunk) ? maxChunk : (len - offset);
        if (::BCryptGenRandom(nullptr,
                              buf + offset,
                              static_cast<ULONG>(chunk),
                              BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
            return false;
        }
        offset += chunk;
    }
    return true;
}

void installTerminationHandler(void (*handler)()) noexcept
{
    g_termHandler.store(handler, std::memory_order_release);
    std::signal(SIGINT, handlePosixSignal);
    std::signal(SIGTERM, handlePosixSignal);
    ::SetConsoleCtrlHandler(handleConsoleCtrl, TRUE);
}

std::string localIpcEndpointPath(std::string_view cleanInstance)
{
    return std::string(R"(\\.\pipe\castor-runtime-)") + currentUserName() + "-" +
           std::string(cleanInstance);
}

} // namespace castor::platform
