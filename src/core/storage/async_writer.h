#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace castor::core {

// Dedicated single-thread serial file writer performing atomic write-flush-rename
// on an Asio thread pool so event loops never block on disk I/O or fsync latency.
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

    std::uint64_t completedCount() const noexcept
    {
        return m_completedCount.load(std::memory_order_acquire);
    }
    std::uint64_t failedCount() const noexcept
    {
        return m_failedCount.load(std::memory_order_acquire);
    }
    std::string lastError() const;

    // Writes bytes atomically to path on the calling thread via temp file + flush + replace.
    static bool writeFileAtomic(const std::filesystem::path &path,
                                const std::uint8_t *data,
                                std::size_t size,
                                std::uint64_t tempTag,
                                std::string &errorOut);

private:
    struct PoolState;

    mutable std::mutex m_mutex;
    std::uint64_t m_nextSeq = 1;
    bool m_stopping = false;
    std::string m_lastError;

    std::atomic<bool> m_stoppingFlag{false};
    std::atomic<std::uint64_t> m_completedCount{0};
    std::atomic<std::uint64_t> m_failedCount{0};
    std::unique_ptr<PoolState> m_pool;
};

// Returns the process-wide serial AsyncFileWriter shared by desktop UI stores.
AsyncFileWriter &sharedAsyncFileWriter();

} // namespace castor::core
