#include "core/storage/async_writer.h"

#include "platform/fs/atomic_file.h"

#include <asio/post.hpp>
#include <asio/thread_pool.hpp>

#include <future>
#include <memory>
#include <span>
#include <utility>

namespace castor::core {

struct AsyncFileWriter::PoolState {
    asio::thread_pool pool{1};
    std::once_flag joinOnce;
};

AsyncFileWriter::AsyncFileWriter()
    : m_pool(std::make_unique<PoolState>())
{
}

AsyncFileWriter::~AsyncFileWriter()
{
    stop();
}

std::uint64_t AsyncFileWriter::enqueue(std::filesystem::path path,
                                       std::vector<std::uint8_t> bytes)
{
    std::uint64_t seq = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopping) {
            return 0;
        }
        seq = m_nextSeq++;
        asio::post(m_pool->pool,
                   [this, seq, path = std::move(path), bytes = std::move(bytes)]() {
                       std::string err;
                       const bool ok = castor::platform::writeFileAtomic(
                           path,
                           std::span<const std::uint8_t>(bytes.data(), bytes.size()),
                           err,
                           &m_stoppingFlag,
                           seq);
                       if (!ok) {
                           {
                               std::lock_guard<std::mutex> errLock(m_mutex);
                               m_lastError = std::move(err);
                           }
                           m_failedCount.fetch_add(1, std::memory_order_release);
                       } else {
                           m_completedCount.fetch_add(1, std::memory_order_release);
                       }
                   });
    }
    return seq;
}

std::uint64_t AsyncFileWriter::enqueue(std::filesystem::path path, std::string_view text)
{
    std::vector<std::uint8_t> bytes(
        reinterpret_cast<const std::uint8_t *>(text.data()),
        reinterpret_cast<const std::uint8_t *>(text.data()) + text.size());
    return enqueue(std::move(path), std::move(bytes));
}

bool AsyncFileWriter::flush()
{
    std::future<void> fut;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopping) {
            return m_failedCount.load(std::memory_order_acquire) == 0;
        }
        auto done = std::make_shared<std::promise<void>>();
        fut = done->get_future();
        asio::post(m_pool->pool, [done = std::move(done)]() { done->set_value(); });
    }
    fut.wait();
    return m_failedCount.load(std::memory_order_acquire) == 0;
}

void AsyncFileWriter::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = true;
        m_stoppingFlag.store(true, std::memory_order_release);
    }
    if (m_pool) {
        std::call_once(m_pool->joinOnce, [this]() { m_pool->pool.join(); });
    }
}

std::string AsyncFileWriter::lastError() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastError;
}

bool AsyncFileWriter::writeFileAtomic(const std::filesystem::path &path,
                                      const std::uint8_t *data,
                                      std::size_t size,
                                      std::uint64_t tempTag,
                                      std::string &errorOut)
{
    const std::span<const std::uint8_t> span =
        (data && size > 0) ? std::span<const std::uint8_t>(data, size)
                           : std::span<const std::uint8_t>{};
    return castor::platform::writeFileAtomic(path, span, errorOut, nullptr, tempTag);
}

AsyncFileWriter &sharedAsyncFileWriter()
{
    static AsyncFileWriter instance;
    return instance;
}

} // namespace castor::core
