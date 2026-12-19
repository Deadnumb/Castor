#include "platform/process/process_info.h"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <pwd.h>
#include <unistd.h>

#ifdef __linux__
#include <sys/random.h>
#endif

namespace castor::platform {

namespace {

std::atomic<void (*)()> g_termHandler{nullptr};

void handlePosixSignal(int /*sig*/)
{
    if (auto fn = g_termHandler.load(std::memory_order_acquire)) {
        fn();
    }
}

bool readDevUrandom(std::uint8_t *buf, std::size_t len) noexcept
{
    const int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    std::size_t offset = 0;
    while (offset < len) {
        const ssize_t n = ::read(fd, buf + offset, len - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd);
            return false;
        }
        if (n == 0) {
            ::close(fd);
            return false;
        }
        offset += static_cast<std::size_t>(n);
    }
    ::close(fd);
    return true;
}

} // namespace

std::uint32_t currentPid() noexcept
{
    return static_cast<std::uint32_t>(::getpid());
}

bool isStreamTty(bool isStderr) noexcept
{
    FILE *stream = isStderr ? stderr : stdout;
    return ::isatty(::fileno(stream)) != 0;
}

std::string currentUserName()
{
    if (const char *env = std::getenv("USER"); env && *env != '\0') {
        return std::string(env);
    }
    if (const char *env = std::getenv("LOGNAME"); env && *env != '\0') {
        return std::string(env);
    }
    if (struct passwd *pw = ::getpwuid(::geteuid()); pw && pw->pw_name && *pw->pw_name != '\0') {
        return std::string(pw->pw_name);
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
#ifdef __linux__
    std::size_t offset = 0;
    while (offset < len) {
        const ssize_t n = ::getrandom(buf + offset, len - offset, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return readDevUrandom(buf + offset, len - offset);
        }
        offset += static_cast<std::size_t>(n);
    }
    return true;
#else
    return readDevUrandom(buf, len);
#endif
}

void installTerminationHandler(void (*handler)()) noexcept
{
    g_termHandler.store(handler, std::memory_order_release);
    std::signal(SIGINT, handlePosixSignal);
    std::signal(SIGTERM, handlePosixSignal);
}

std::string localIpcEndpointPath(std::string_view cleanInstance)
{
    return "/tmp/castor-runtime-" + std::string(cleanInstance) + ".sock";
}

} // namespace castor::platform
