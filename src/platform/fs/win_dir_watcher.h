#pragma once

#include "platform/fs/dir_watcher.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

namespace castor::fs {

/**
 * Win32 ReadDirectoryChangesW overlapped directory watcher.
 * Blocks on OS events with zero idle polling, coalesces rapid write bursts over
 * a configurable debounce window, emits a root-directory Modified event on buffer
 * overflow so callers can rescan, and skips noisy build/VCS subtrees.
 */
class WinDirWatcher final : public DirWatcher {
public:
    explicit WinDirWatcher(std::uint32_t debounceMs = 80);
    ~WinDirWatcher() override;

    WinDirWatcher(const WinDirWatcher &) = delete;
    WinDirWatcher &operator=(const WinDirWatcher &) = delete;

    bool start(const std::filesystem::path &rootDir,
               FileChangeCallback callback,
               std::string *errorOut = nullptr,
               bool recursive = true) override;

    void setErrorCallback(WatcherErrorCallback callback) override;
    void stop() override;
    bool isRunning() const override { return m_running.load(std::memory_order_acquire); }
    const std::filesystem::path &rootDirectory() const override { return m_rootDir; }

private:
    void workerLoop();
    void reportError(const std::string &message);

    std::uint32_t m_debounceMs = 80;
    bool m_recursive = true;
    std::filesystem::path m_rootDir;
    FileChangeCallback m_callback;
    std::mutex m_errorCallbackMutex;
    WatcherErrorCallback m_errorCallback;

    void *m_dirHandle = nullptr;
    void *m_notifyEvent = nullptr;
    void *m_stopEvent = nullptr;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopRequested{false};
    std::thread m_worker;
};

} // namespace castor::fs
