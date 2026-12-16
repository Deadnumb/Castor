#pragma once

#include <QString>
#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

class ConPtyProcess {
public:
    using OutputCallback = std::function<void(const char *data, size_t len)>;
    using ExitCallback = std::function<void(int exitCode)>;

    ConPtyProcess();
    ~ConPtyProcess();

    ConPtyProcess(const ConPtyProcess &) = delete;
    ConPtyProcess &operator=(const ConPtyProcess &) = delete;

    bool start(const QString &command,
               const QString &workingDir,
               int cols,
               int rows,
               OutputCallback onOutput,
               ExitCallback onExit);

    void write(const char *data, size_t len);
    void resize(int cols, int rows);
    void stop();
    bool isRunning() const { return m_running.load(std::memory_order_acquire); }

private:
    void readerLoop();

    void *m_hpc = nullptr;        // HPCON
    void *m_pipeInWrite = nullptr;
    void *m_pipeOutRead = nullptr;
    void *m_process = nullptr;
    void *m_thread = nullptr;
    void *m_job = nullptr;
    void *m_conptyModule = nullptr;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopping{false};
    std::mutex m_writeMutex;
    std::mutex m_resizeMutex;
    std::thread m_readerThread;
    OutputCallback m_onOutput;
    ExitCallback m_onExit;
    int m_cols = 80;
    int m_rows = 24;
};
