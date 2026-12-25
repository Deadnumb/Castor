#include "core/text/compute_pool.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <thread>

namespace castor::compute {

std::size_t defaultWorkerCount() noexcept
{
    // hardware_concurrency() reports 0 when the count is unknown; the clamp floor covers it.
    const unsigned hardware = std::thread::hardware_concurrency();
    return std::clamp<std::size_t>(hardware / 2, 2, 4);
}

bool IComputePool::forEachChunk(const CancellationToken &token, std::size_t total, std::size_t maxChunks,
                                const std::function<void(std::size_t first, std::size_t last)> &work)
{
    if (total == 0) {
        return true;
    }

    const std::size_t chunks = std::max<std::size_t>(1, std::min(maxChunks, total));
    const std::size_t chunkSize = (total + chunks - 1) / chunks;
    std::vector<std::future<void>> futures;
    futures.reserve(chunks);
    std::exception_ptr failure;
    bool accepted = true;

    for (std::size_t first = 0; first < total; first += chunkSize) {
        const std::size_t last = std::min(total, first + chunkSize);
        auto promise = std::make_shared<std::promise<void>>();
        ComputeJob job;
        job.token = token;
        job.run = [promise, &work, first, last] {
            try {
                work(first, last);
                promise->set_value();
            } catch (...) {
                promise->set_exception(std::current_exception());
            }
        };
        futures.push_back(promise->get_future());
        if (!submit(std::move(job))) {
            accepted = false;
            break;
        }
    }

    for (auto &future : futures) {
        try {
            future.get();
        } catch (const std::future_error &) {
            // A discarded or rejected job releases its promise without running work.
        } catch (...) {
            if (!failure) {
                failure = std::current_exception();
            }
        }
    }
    if (failure) {
        std::rethrow_exception(failure);
    }
    return accepted;
}

struct ThreadComputePool::State {
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<ComputeJob> queue;
    std::vector<std::thread> threads;
    std::size_t workers = 0;
    std::size_t busy = 0;
    bool accepting = true;

    void workerLoop();
};

void ThreadComputePool::State::workerLoop()
{
    for (;;) {
        ComputeJob job;
        {
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait(lock, [&] { return !queue.empty() || !accepting; });
            // Workers leave only after the queue drains, so accepted jobs always complete.
            if (queue.empty()) {
                return;
            }
            job = std::move(queue.front());
            queue.pop_front();
            ++busy;
        }
        wake.notify_all();

        if (job.token.cancelled()) {
            if (job.discard) {
                job.discard();
            }
        } else if (job.run) {
            job.run();
        }

        {
            std::lock_guard<std::mutex> lock(mutex);
            --busy;
        }
        wake.notify_all();
    }
}

ThreadComputePool::ThreadComputePool(std::size_t workers)
    : m_state(std::make_unique<State>())
{
    m_state->workers = workers > 0 ? workers : defaultWorkerCount();
    m_state->threads.reserve(m_state->workers);
    try {
        for (std::size_t i = 0; i < m_state->workers; ++i) {
            m_state->threads.emplace_back([this] { m_state->workerLoop(); });
        }
    } catch (...) {
        shutdown();
        throw;
    }
}

ThreadComputePool::~ThreadComputePool()
{
    shutdown();
}

std::size_t ThreadComputePool::workerCount() const noexcept
{
    return m_state->workers;
}

std::size_t ThreadComputePool::pendingJobs() const noexcept
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->queue.size();
}

bool ThreadComputePool::submit(ComputeJob job)
{
    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        if (!m_state->accepting) {
            return false;
        }
        m_state->queue.push_back(std::move(job));
    }
    m_state->wake.notify_one();
    return true;
}

void ThreadComputePool::waitIdle()
{
    std::unique_lock<std::mutex> lock(m_state->mutex);
    m_state->wake.wait(lock, [&] { return m_state->queue.empty() && m_state->busy == 0; });
}

void ThreadComputePool::shutdown()
{
    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        m_state->accepting = false;
    }
    m_state->wake.notify_all();
    for (auto &thread : m_state->threads) {
        if (thread.joinable()) {
            thread.join();
        }
    }
    m_state->threads.clear();
}

bool InlineComputePool::submit(ComputeJob job)
{
    if (!m_accepting) {
        return false;
    }
    if (job.token.cancelled()) {
        if (job.discard) {
            job.discard();
        }
    } else if (job.run) {
        job.run();
    }
    return true;
}

std::unique_ptr<IComputePool> makeThreadComputePool(std::size_t workers)
{
    return std::make_unique<ThreadComputePool>(workers);
}

std::unique_ptr<IComputePool> makeInlineComputePool()
{
    return std::make_unique<InlineComputePool>();
}

IComputePool &sharedComputePool()
{
    static const std::unique_ptr<IComputePool> pool = makeThreadComputePool();
    return *pool;
}

} // namespace castor::compute
