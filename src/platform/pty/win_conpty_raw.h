#pragma once

#include "core/ring_buffer.h"
#include "platform/process/win_job_object.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace castor::platform {

// Zero-Qt Win32 ConPTY wrapper backed by WinJobObject process-tree ownership
// and a lock-free SPSC byte ring buffer for headless terminal I/O.
class WinConPtyRaw {
public:
    using OutputCallback = std::function<void(const std::uint8_t *data, std::size_t len)>;
    using ExitCallback = std::function<void(int exitCode)>;

    explicit WinConPtyRaw(std::size_t ringCapacity = 262144);
    ~WinConPtyRaw();

    WinConPtyRaw(const WinConPtyRaw &) = delete;
    WinConPtyRaw &operator=(const WinConPtyRaw &) = delete;

    bool start(const std::string &command,
               const std::string &workingDir,
               int cols,
               int rows,
               OutputCallback onOutput,
               ExitCallback onExit,
               std::string &errorOut);

    std::size_t write(const std::uint8_t *data, std::size_t len);
    void resize(int cols, int rows);
    void stop();

    bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    std::uint32_t processId() const noexcept { return m_pid.load(std::memory_order_acquire); }
    std::uint64_t processCreationTime() const noexcept { return m_creationTime.load(std::memory_order_acquire); }

    std::size_t drainOutput(std::uint8_t *dst, std::size_t maxLen) noexcept;

private:
    void readerLoop();
    void exitWatchLoop();
    void closePseudoConsole();

    castor::core::SpscByteRingBuffer m_outputRing;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopping{false};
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
