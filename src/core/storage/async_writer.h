#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace castor::core {

// Dedicated single-thread serial file writer performing atomic write-flush-rename
// so event loops never block on disk I/O or fsync latency.
class AsyncFileWriter {
public:
    AsyncFileWriter();
    ~AsyncFileWriter();

    AsyncFileWriter(const AsyncFileWriter &) = delete;
    AsyncFileWriter &operator=(const AsyncFileWriter &) = delete;

    // Enqueues an atomic replacement write and returns its monotonic write sequence id.
    std::uint64_t enqueue(std::filesystem::path path, std::vector<std::uint8_t> bytes);
    std::uint64_t enqueue(std::filesystem::path path, std::string_view text);

    // Blocks until every write enqueued before this call has finished on disk.
    // Returns true only when every enqueued write up to that point succeeded.
    bool flush();

    // Drains all queued writes and joins the worker thread. Safe to call repeatedly.
    void stop();

    std::uint64_t completedCount() const noexcept { return m_completedCount.load(std::memory_order_acquire); }
    std::uint64_t failedCount() const noexcept { return m_failedCount.load(std::memory_order_acquire); }
    std::string lastError() const;

    // Writes bytes atomically to path on the calling thread via temp file + flush + replace.
    static bool writeFileAtomic(const std::filesystem::path &path,
                                const std::uint8_t *data,
                                std::size_t size,
                                std::uint64_t tempTag,
                                std::string &errorOut);

private:
    struct WriteTask {
        std::uint64_t seq = 0;
        std::filesystem::path path;
        std::vector<std::uint8_t> bytes;
    };

    static bool writeFileAtomicImpl(const std::filesystem::path &path,
                                    const std::uint8_t *data,
                                    std::size_t size,
                                    std::uint64_t tempTag,
                                    const std::atomic<bool> *cancelFlag,
                                    std::string &errorOut);
    void workerLoop();

    mutable std::mutex m_mutex;
    std::condition_variable m_cvWork;
    std::condition_variable m_cvDone;
    std::deque<WriteTask> m_queue;
    std::uint64_t m_nextSeq = 1;
    std::uint64_t m_doneSeq = 0;
    bool m_stopping = false;
    std::atomic<bool> m_stoppingFlag{false};
    std::string m_lastError;

    std::atomic<std::uint64_t> m_completedCount{0};
    std::atomic<std::uint64_t> m_failedCount{0};
    std::thread m_worker;
};

// Returns the process-wide serial AsyncFileWriter shared by desktop UI stores.
AsyncFileWriter &sharedAsyncFileWriter();

} // namespace castor::core
