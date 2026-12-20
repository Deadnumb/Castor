#include "platform/process/child_process.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace castor::platform {

namespace {

void closeFdSafe(int &fd) noexcept
{
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

void joinThreadSafe(std::thread &t)
{
    if (t.joinable()) {
        if (t.get_id() == std::this_thread::get_id()) {
            t.detach();
        } else {
            t.join();
        }
    }
}

std::vector<std::filesystem::path> candidateSearchDirs()
{
    std::vector<std::filesystem::path> dirs;
    if (const char *pathEnv = std::getenv("PATH")) {
        std::string_view sv(pathEnv);
        std::size_t start = 0;
        while (start <= sv.size()) {
            const std::size_t sep = sv.find(':', start);
            const std::string_view part = (sep == std::string_view::npos)
                ? sv.substr(start)
                : sv.substr(start, sep - start);
            if (!part.empty()) {
                dirs.emplace_back(part);
            }
            if (sep == std::string_view::npos) break;
            start = sep + 1;
        }
    }
    if (const char *home = std::getenv("HOME"); home && *home != '\0') {
        dirs.push_back(std::filesystem::path(home) / ".local" / "bin");
        dirs.push_back(std::filesystem::path(home) / ".cargo" / "bin");
    }
    dirs.emplace_back("/usr/local/bin");
    dirs.emplace_back("/opt/homebrew/bin");
    return dirs;
}

} // namespace

struct ChildProcess::Impl {
    pid_t pid = -1;
    int stdinFd = -1;
    int stdoutFd = -1;
    int stderrFd = -1;
    std::atomic<bool> running{false};
    std::atomic<bool> reaped{false};
    std::mutex stdinMutex;
    std::mutex waitMutex;
    ChildProcessCallbacks callbacks;
    std::thread stdoutThread;
    std::thread stderrThread;
    std::thread waitThread;

    void joinAll()
    {
        joinThreadSafe(stdoutThread);
        joinThreadSafe(stderrThread);
        joinThreadSafe(waitThread);
    }

    void closeParentFds() noexcept
    {
        {
            std::lock_guard<std::mutex> lock(stdinMutex);
            closeFdSafe(stdinFd);
        }
        closeFdSafe(stdoutFd);
        closeFdSafe(stderrFd);
    }
};

ChildProcess::ChildProcess()
    : m_impl(std::make_unique<Impl>())
{
}

ChildProcess::~ChildProcess()
{
    stop();
}

bool ChildProcess::start(const ChildProcessOptions &options,
                         ChildProcessCallbacks callbacks,
                         std::string &errorOut)
{
    errorOut.clear();
    if (options.program.empty()) {
        errorOut = "Executable path is empty";
        return false;
    }
    if (m_impl->running.load(std::memory_order_acquire)) {
        errorOut = "Child process is already running";
        return false;
    }

    m_impl->joinAll();
    m_impl->closeParentFds();

    int stdinPipe[2] = {-1, -1};
    int stdoutPipe[2] = {-1, -1};
    int stderrPipe[2] = {-1, -1};
    auto cleanup = [&]() {
        closeFdSafe(stdinPipe[0]);
        closeFdSafe(stdinPipe[1]);
        closeFdSafe(stdoutPipe[0]);
        closeFdSafe(stdoutPipe[1]);
        closeFdSafe(stderrPipe[0]);
        closeFdSafe(stderrPipe[1]);
    };

    if (::pipe(stdinPipe) != 0 || ::pipe(stdoutPipe) != 0 || ::pipe(stderrPipe) != 0) {
        errorOut = std::string("pipe failed: ") + std::strerror(errno);
        cleanup();
        return false;
    }

    const pid_t childPid = ::fork();
    if (childPid < 0) {
        errorOut = std::string("fork failed: ") + std::strerror(errno);
        cleanup();
        return false;
    }

    if (childPid == 0) {
        ::setpgid(0, 0);
        ::dup2(stdinPipe[0], STDIN_FILENO);
        ::dup2(stdoutPipe[1], STDOUT_FILENO);
        ::dup2(stderrPipe[1], STDERR_FILENO);
        cleanup();

        if (!options.workingDir.empty()) {
            (void)::chdir(options.workingDir.c_str());
        }
        if (options.scrubNoColor) {
            ::unsetenv("NO_COLOR");
        }

        std::vector<std::string> ownedArgs;
        ownedArgs.reserve(options.args.size() + 1);
        ownedArgs.push_back(options.program);
        for (const auto &a : options.args) {
            ownedArgs.push_back(a);
        }
        std::vector<char *> argv;
        argv.reserve(ownedArgs.size() + 1);
        for (auto &s : ownedArgs) {
            argv.push_back(s.data());
        }
        argv.push_back(nullptr);
        ::execvp(options.program.c_str(), argv.data());
        ::_exit(127);
    }

    closeFdSafe(stdinPipe[0]);
    closeFdSafe(stdoutPipe[1]);
    closeFdSafe(stderrPipe[1]);

    m_impl->pid = childPid;
    {
        std::lock_guard<std::mutex> lock(m_impl->stdinMutex);
        m_impl->stdinFd = stdinPipe[1];
    }
    m_impl->stdoutFd = stdoutPipe[0];
    m_impl->stderrFd = stderrPipe[0];
    m_impl->callbacks = std::move(callbacks);
    m_impl->reaped.store(false, std::memory_order_release);
    m_impl->running.store(true, std::memory_order_release);

    Impl *impl = m_impl.get();
    impl->stdoutThread = std::thread([impl]() {
        char buf[16384];
        for (;;) {
            const ssize_t n = ::read(impl->stdoutFd, buf, sizeof(buf));
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (n == 0) break;
            if (impl->callbacks.onStdout) {
                impl->callbacks.onStdout(std::string_view(buf, static_cast<std::size_t>(n)));
            }
        }
    });

    impl->stderrThread = std::thread([impl]() {
        char buf[4096];
        for (;;) {
            const ssize_t n = ::read(impl->stderrFd, buf, sizeof(buf));
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (n == 0) break;
            if (impl->callbacks.onStderr) {
                impl->callbacks.onStderr(std::string_view(buf, static_cast<std::size_t>(n)));
            }
        }
    });

    impl->waitThread = std::thread([impl]() {
        int status = 0;
        int exitCode = -1;
        while (::waitpid(impl->pid, &status, 0) < 0) {
            if (errno != EINTR) break;
        }
        if (WIFEXITED(status)) {
            exitCode = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            exitCode = 128 + WTERMSIG(status);
        }
        impl->reaped.store(true, std::memory_order_release);

        joinThreadSafe(impl->stdoutThread);
        joinThreadSafe(impl->stderrThread);
        impl->running.store(false, std::memory_order_release);

        if (impl->callbacks.onExit) {
            impl->callbacks.onExit(exitCode);
        }
    });

    return true;
}

bool ChildProcess::isRunning() const noexcept
{
    return m_impl->running.load(std::memory_order_acquire);
}

std::uint32_t ChildProcess::pid() const noexcept
{
    return m_impl->running.load(std::memory_order_acquire)
        ? static_cast<std::uint32_t>(m_impl->pid)
        : 0;
}

bool ChildProcess::writeStdin(std::string_view data)
{
    if (data.empty()) return true;
    std::lock_guard<std::mutex> lock(m_impl->stdinMutex);
    if (m_impl->stdinFd < 0) {
        return false;
    }
    std::size_t offset = 0;
    while (offset < data.size()) {
        const ssize_t n = ::write(m_impl->stdinFd, data.data() + offset, data.size() - offset);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        offset += static_cast<std::size_t>(n);
    }
    return true;
}

void ChildProcess::closeStdin()
{
    std::lock_guard<std::mutex> lock(m_impl->stdinMutex);
    closeFdSafe(m_impl->stdinFd);
}

void ChildProcess::stop(std::uint32_t gracefulWaitMs, std::uint32_t killWaitMs)
{
    closeStdin();

    if (m_impl->pid > 0 && m_impl->running.load(std::memory_order_acquire)) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(gracefulWaitMs);
        while (!m_impl->reaped.load(std::memory_order_acquire) &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (!m_impl->reaped.load(std::memory_order_acquire)) {
            ::kill(-m_impl->pid, SIGKILL);
            const auto killDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(killWaitMs);
            while (!m_impl->reaped.load(std::memory_order_acquire) &&
                   std::chrono::steady_clock::now() < killDeadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
    }

    m_impl->joinAll();
    m_impl->closeParentFds();
    m_impl->pid = -1;
    m_impl->running.store(false, std::memory_order_release);
    m_impl->callbacks = {};
}

void ChildProcess::kill()
{
    closeStdin();
    if (m_impl->pid > 0 && !m_impl->reaped.load(std::memory_order_acquire)) {
        ::kill(-m_impl->pid, SIGKILL);
    }
}

bool resolveAgentExecutable(std::string_view toolName,
                            std::string &outProgram,
                            std::vector<std::string> &outPrefixArgs)
{
    outProgram.clear();
    outPrefixArgs.clear();
    if (toolName.empty()) {
        return false;
    }

    const auto dirs = candidateSearchDirs();
    for (const auto &dir : dirs) {
        const auto candidate = (dir / std::filesystem::path(toolName)).lexically_normal();
        if (::access(candidate.c_str(), X_OK) == 0 && std::filesystem::is_regular_file(candidate)) {
            outProgram = candidate.string();
            return true;
        }
    }
    return false;
}

} // namespace castor::platform
