#include "pty_process.h"

#ifndef Q_OS_WIN

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#if defined(__APPLE__)
#include <util.h>
#elif defined(__FreeBSD__)
#include <libutil.h>
#else
#include <pty.h>
#endif

namespace {

QString resolvePosixShell(const QString &requested)
{
    if (!requested.trimmed().isEmpty()) {
        return requested.trimmed();
    }
    const QString envShell = qEnvironmentVariable("SHELL");
    if (!envShell.isEmpty() && QFileInfo::exists(envShell)) {
        return envShell;
    }
    for (const char *cand : {"zsh", "bash", "sh"}) {
        const QString found = QStandardPaths::findExecutable(QString::fromLatin1(cand));
        if (!found.isEmpty()) {
            return found;
        }
    }
    return QStringLiteral("/bin/sh");
}

class PosixPtyProcess final : public PtyProcess {
public:
    PosixPtyProcess() = default;
    ~PosixPtyProcess() override { stop(); }

    PosixPtyProcess(const PosixPtyProcess &) = delete;
    PosixPtyProcess &operator=(const PosixPtyProcess &) = delete;

    bool start(const QString &command,
               const QString &workingDir,
               int cols,
               int rows,
               OutputCallback onOutput,
               ExitCallback onExit,
               const QMap<QString, QString> &extraEnv = {}) override
    {
        stop();

        m_cols = std::max(2, cols);
        m_rows = std::max(1, rows);
        m_onOutput = std::move(onOutput);
        m_onExit = std::move(onExit);
        m_stopping.store(false, std::memory_order_release);

        struct winsize ws{};
        ws.ws_col = static_cast<unsigned short>(m_cols);
        ws.ws_row = static_cast<unsigned short>(m_rows);

        const QString shellCmd = resolvePosixShell(command);
        const QByteArray shellUtf8 = shellCmd.toUtf8();
        const bool hasArgs = shellCmd.contains(QLatin1Char(' ')) || shellCmd.contains(QLatin1Char('\t'));
        const QByteArray cwdUtf8 = (!workingDir.isEmpty() && QDir(workingDir).exists())
            ? workingDir.toUtf8()
            : QByteArray();

        std::vector<std::pair<std::string, std::string>> envPairs;
        envPairs.reserve(static_cast<size_t>(extraEnv.size()) + 4);
        envPairs.emplace_back("TERM", "xterm-256color");
        envPairs.emplace_back("COLORTERM", "truecolor");
        envPairs.emplace_back("TERM_PROGRAM", "Castor");
        envPairs.emplace_back("FORCE_COLOR", "1");
        for (auto it = extraEnv.cbegin(); it != extraEnv.cend(); ++it) {
            if (!it.key().isEmpty()) {
                envPairs.emplace_back(it.key().toStdString(), it.value().toStdString());
            }
        }

        int masterFd = -1;
        const pid_t pid = ::forkpty(&masterFd, nullptr, nullptr, &ws);
        if (pid < 0) {
            return false;
        }

        if (pid == 0) {
            if (!cwdUtf8.isEmpty()) {
                if (::chdir(cwdUtf8.constData()) != 0) {
                    // Continue in inherited directory if chdir fails.
                }
            }
            for (const auto &kv : envPairs) {
                ::setenv(kv.first.c_str(), kv.second.c_str(), 1);
            }
            if (hasArgs) {
                const char *argv[] = {"/bin/sh", "-lc", shellUtf8.constData(), nullptr};
                ::execv("/bin/sh", const_cast<char *const *>(argv));
            } else {
                const char *argv[] = {shellUtf8.constData(), "-l", nullptr};
                ::execv(shellUtf8.constData(), const_cast<char *const *>(argv));
            }
            ::_exit(127);
        }

        const int flags = ::fcntl(masterFd, F_GETFL, 0);
        if (flags >= 0) {
            ::fcntl(masterFd, F_SETFL, flags | O_NONBLOCK);
        }
        ::fcntl(masterFd, F_SETFD, FD_CLOEXEC);

        m_masterFd = masterFd;
        m_childPid = pid;
        m_running.store(true, std::memory_order_release);
        m_readerThread = std::thread(&PosixPtyProcess::readerLoop, this);
        return true;
    }

    void write(const char *data, size_t len) override
    {
        if (!data || len == 0 || !m_running.load(std::memory_order_acquire)) {
            return;
        }
        std::lock_guard<std::mutex> lock(m_writeMutex);
        if (m_masterFd < 0) {
            return;
        }
        size_t offset = 0;
        while (offset < len && m_running.load(std::memory_order_acquire)) {
            const ssize_t n = ::write(m_masterFd, data + offset, len - offset);
            if (n > 0) {
                offset += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
                struct pollfd pfd{m_masterFd, POLLOUT, 0};
                if (::poll(&pfd, 1, 50) <= 0) {
                    break;
                }
                continue;
            }
            break;
        }
    }

    void sendInterrupt() override
    {
        const char ctrlC = '\x03';
        write(&ctrlC, 1);
    }

    void resize(int cols, int rows) override
    {
        cols = std::max(2, cols);
        rows = std::max(1, rows);
        std::lock_guard<std::mutex> lock(m_writeMutex);
        if (m_masterFd < 0 || !m_running.load(std::memory_order_acquire)) {
            return;
        }
        if (cols == m_cols && rows == m_rows) {
            return;
        }
        m_cols = cols;
        m_rows = rows;
        struct winsize ws{};
        ws.ws_col = static_cast<unsigned short>(cols);
        ws.ws_row = static_cast<unsigned short>(rows);
        ::ioctl(m_masterFd, TIOCSWINSZ, &ws);
    }

    void stop() override
    {
        m_stopping.store(true, std::memory_order_release);
        m_running.store(false, std::memory_order_release);

        if (m_childPid > 0) {
            ::kill(-m_childPid, SIGHUP);
            ::kill(-m_childPid, SIGTERM);
        }

        if (m_readerThread.joinable()) {
            m_readerThread.join();
        }

        {
            std::lock_guard<std::mutex> lock(m_writeMutex);
            if (m_masterFd >= 0) {
                ::close(m_masterFd);
                m_masterFd = -1;
            }
        }

        if (m_childPid > 0) {
            int status = 0;
            if (::waitpid(m_childPid, &status, WNOHANG) == 0) {
                ::kill(-m_childPid, SIGKILL);
                ::waitpid(m_childPid, &status, 0);
            }
            m_childPid = -1;
        }
    }

    bool isRunning() const override { return m_running.load(std::memory_order_acquire); }

private:
    void readerLoop()
    {
        std::vector<char> buf(65536);
        while (!m_stopping.load(std::memory_order_acquire)) {
            struct pollfd pfd{m_masterFd, POLLIN, 0};
            const int rc = ::poll(&pfd, 1, 50);
            if (rc < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (rc == 0) continue;
            if (pfd.revents & POLLIN) {
                const ssize_t n = ::read(m_masterFd, buf.data(), buf.size());
                if (n > 0) {
                    if (m_onOutput && !m_stopping.load(std::memory_order_acquire)) {
                        m_onOutput(buf.data(), static_cast<size_t>(n));
                    }
                    continue;
                }
                if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
                    continue;
                }
                break;
            }
            if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) {
                break;
            }
        }

        int exitCode = 0;
        if (m_childPid > 0) {
            int status = 0;
            if (::waitpid(m_childPid, &status, 0) > 0) {
                if (WIFEXITED(status)) {
                    exitCode = WEXITSTATUS(status);
                } else if (WIFSIGNALED(status)) {
                    exitCode = 128 + WTERMSIG(status);
                }
                m_childPid = -1;
            }
        }
        m_running.store(false, std::memory_order_release);
        if (m_onExit && !m_stopping.load(std::memory_order_acquire)) {
            m_onExit(exitCode);
        }
    }

    int m_masterFd = -1;
    pid_t m_childPid = -1;
    int m_cols = 80;
    int m_rows = 24;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopping{false};
    std::mutex m_writeMutex;
    std::thread m_readerThread;
    OutputCallback m_onOutput;
    ExitCallback m_onExit;
};

} // namespace

std::unique_ptr<PtyProcess> createPlatformPty()
{
    return std::make_unique<PosixPtyProcess>();
}

#endif // !Q_OS_WIN
