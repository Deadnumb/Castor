#pragma once

#include "platform/pty/pty_process.h"

#include <atomic>
#include <mutex>
#include <thread>

/**
 * Windows ConPTY backend implementing PtyProcess.
 *
 * Runtime invariants:
 * - Prefers a bundled conpty.dll beside the executable and falls back to
 *   kernel32.dll pseudo-console exports.
 * - Spawns child processes CREATE_SUSPENDED and binds them to a Win32 Job
 *   Object with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE before resuming so no
 *   grandchild can outlive the terminal pane.
 * - Shutdown (stop()) terminates the job tree and closes HPCON outside
 *   m_writeMutex before closing m_pipeInWrite and joining m_readerThread,
 *   preventing WriteFile/ReadFile deadlocks.
 */
class ConPtyProcess final : public PtyProcess {
public:
    ConPtyProcess();
    ~ConPtyProcess() override;

    ConPtyProcess(const ConPtyProcess &) = delete;
    ConPtyProcess &operator=(const ConPtyProcess &) = delete;

    bool start(const QString &command,
               const QString &workingDir,
               int cols,
               int rows,
               OutputCallback onOutput,
               ExitCallback onExit,
               const QMap<QString, QString> &extraEnv = {}) override;

    void write(const char *data, size_t len) override;
    void sendInterrupt() override;
    void resize(int cols, int rows) override;
    void stop() override;
    bool isRunning() const override { return m_running.load(std::memory_order_acquire); }

private:
    void readerLoop();

    void *m_hpc = nullptr;
    void *m_pipeInWrite = nullptr;
    void *m_pipeOutRead = nullptr;
    void *m_process = nullptr;
    void *m_thread = nullptr;
    void *m_job = nullptr;
    void *m_conptyModule = nullptr;
    void *m_resizeFn = nullptr;
    void *m_releaseFn = nullptr;
    void *m_closeFn = nullptr;
    bool m_usingBundledConpty = false;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopping{false};
    std::atomic<bool> m_interruptPending{false};
    std::mutex m_writeMutex;
    std::mutex m_resizeMutex;
    std::thread m_readerThread;
    OutputCallback m_onOutput;
    ExitCallback m_onExit;
    int m_cols = 80;
    int m_rows = 24;
};
