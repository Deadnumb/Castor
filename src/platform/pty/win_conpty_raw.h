#pragma once

#include "platform/process/win_job_object.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace castor::platform {

// Win32 ConPTY backend owned by a WinJobObject child-process tree.
// Supports bundled conpty.dll with kernel32.dll fallback, extra child env vars,
// interrupt preemption over chunked writes, and deadlock-free shutdown ordering.
class WinConPtyRaw {
public:
    using OutputCallback = std::function<void(const std::uint8_t *data, std::size_t len)>;
    using ExitCallback = std::function<void(int exitCode)>;
    using EnvList = std::vector<std::pair<std::string, std::string>>;

    WinConPtyRaw() = default;
    ~WinConPtyRaw();

    WinConPtyRaw(const WinConPtyRaw &) = delete;
    WinConPtyRaw &operator=(const WinConPtyRaw &) = delete;

    bool start(const std::string &command,
               const std::string &workingDir,
               int cols,
               int rows,
               OutputCallback onOutput,
               ExitCallback onExit,
               std::string &errorOut,
               const EnvList &extraEnv = {});

    std::size_t write(const std::uint8_t *data, std::size_t len);
    void sendInterrupt();
    void resize(int cols, int rows);
    void stop();

    bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    std::uint32_t processId() const noexcept { return m_pid.load(std::memory_order_acquire); }
    std::uint64_t processCreationTime() const noexcept { return m_creationTime.load(std::memory_order_acquire); }

private:
    void readerLoop();
    void exitWatchLoop();
    void closePseudoConsole();

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopping{false};
    std::atomic<bool> m_interruptPending{false};
    std::atomic<std::uint32_t> m_pid{0};
    std::atomic<std::uint64_t> m_creationTime{0};

    int m_cols = 120;
    int m_rows = 30;
    OutputCallback m_onOutput;
    ExitCallback m_onExit;

    std::mutex m_writeMutex;
    std::mutex m_resizeMutex;
    std::thread m_readerThread;
    std::thread m_exitWatchThread;

#ifdef _WIN32
    WinJobObject m_job;
    void *m_conptyModule = nullptr;
    void *m_resizeFn = nullptr;
    void *m_releaseFn = nullptr;
    void *m_closeFn = nullptr;
    void *m_hpc = nullptr;
    HANDLE m_pipeInWrite = INVALID_HANDLE_VALUE;
    HANDLE m_pipeOutRead = INVALID_HANDLE_VALUE;
    HANDLE m_process = nullptr;
    HANDLE m_thread = nullptr;
    HANDLE m_stopEvent = nullptr;
#endif
};

} // namespace castor::platform
