#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace castor::compute {

namespace detail {

struct CancellationState {
    std::atomic<std::uint64_t> generation{0};
};

} // namespace detail

/** Delivered through a future when a job is discarded because its token fired before it started. */
class OperationCancelled : public std::exception {
public:
    const char *what() const noexcept override { return "operation cancelled"; }
};

/**
 * Copyable handle polled by long-running jobs at loop boundaries.
 *
 * A token is cancelled once its source moved on to a newer generation. That lets one
 * CancellationSource serve an entire typing session: token() hands out a live token per request
 * and cancel() retires every token issued so far, with no reset step to forget.
 */
class CancellationToken {
public:
    CancellationToken() = default;

    /// A default-constructed token has no source and is never cancelled.
    bool cancelled() const noexcept
    {
        return m_state && m_state->generation.load(std::memory_order_acquire) != m_birth;
    }

    /// Generation the token was born into; equal to the source generation while it is live.
    std::uint64_t generation() const noexcept { return m_birth; }

    bool hasSource() const noexcept { return m_state != nullptr; }

private:
    friend class CancellationSource;
    CancellationToken(std::shared_ptr<detail::CancellationState> state, std::uint64_t birth) noexcept
        : m_state(std::move(state))
        , m_birth(birth)
    {
    }

    std::shared_ptr<detail::CancellationState> m_state;
    std::uint64_t m_birth = 0;
};

/**
 * Move-only owner of a cancellation generation.
 *
 * Destruction cancels too, so jobs that outlive the component which requested them stop by
 * themselves instead of running against a destroyed result sink.
 */
class CancellationSource {
public:
    CancellationSource()
        : m_state(std::make_shared<detail::CancellationState>())
    {
    }
    ~CancellationSource() { cancel(); }

    CancellationSource(const CancellationSource &) = delete;
    CancellationSource &operator=(const CancellationSource &) = delete;
    CancellationSource(CancellationSource &&other) noexcept = default;
    CancellationSource &operator=(CancellationSource &&other) noexcept
    {
        if (this != &other) {
            cancel();
            m_state = std::move(other.m_state);
        }
        return *this;
    }

    CancellationToken token() const noexcept
    {
        if (!m_state) {
            return {};
        }
        return CancellationToken(m_state, m_state->generation.load(std::memory_order_acquire));
    }

    /// Retires every token issued so far; tokens issued afterwards are live again.
    void cancel() noexcept
    {
        if (m_state) {
            m_state->generation.fetch_add(1, std::memory_order_release);
        }
    }

    std::uint64_t generation() const noexcept
    {
        return m_state ? m_state->generation.load(std::memory_order_acquire) : 0;
    }

private:
    std::shared_ptr<detail::CancellationState> m_state;
};

/**
 * One unit of work handed to a pool.
 *
 * run executes on a worker. When the token already fired by the time the job is dequeued, the
 * pool runs discard instead and never starts run, so superseded requests cost one dequeue and
 * waiters are always released. Both callables must be copyable and must not throw.
 */
struct ComputeJob {
    CancellationToken token;
    std::function<void()> run;
    std::function<void()> discard;
};

/**
 * Backend-neutral execution boundary for CPU and blocking-disk work.
 *
 * Callers depend on this contract only, which keeps the backend exchangeable: an implementation
 * backed by a work-stealing executor satisfies the same operations. Blocking fan-out entry points
 * must not be called from inside a job, because a saturated pool would then wait on itself.
 * Completion runs on a worker thread; owners marshal results onto their own event loop.
 */
class IComputePool {
public:
    virtual ~IComputePool() = default;

    virtual std::size_t workerCount() const noexcept = 0;
    /// Jobs queued but not started yet.
    virtual std::size_t pendingJobs() const noexcept = 0;

    /// Returns false when the pool stopped accepting work; the job is then released without running.
    virtual bool submit(ComputeJob job) = 0;

    /**
     * Splits [0, total) into at most maxChunks contiguous ranges and runs work(first, last) over
     * each of them. Blocks until every range finished or its token fired. Returns false when the
     * pool rejected a submission, in which case part of the range may be unprocessed.
     */
    virtual bool forEachChunk(const CancellationToken &token, std::size_t total, std::size_t maxChunks,
                              const std::function<void(std::size_t first, std::size_t last)> &work);

    /// Blocks until the queue is empty and no worker is executing a job.
    virtual void waitIdle() = 0;

    /// Stops accepting work and joins the workers after queued jobs complete.
    virtual void shutdown() = 0;
};

/**
 * Submits fn and returns its result future.
 *
 * The future holds OperationCancelled when the token fired before the job started, and
 * std::runtime_error when the pool rejected the submission.
 */
template <class Fn>
std::future<std::invoke_result_t<Fn &>> submitAsync(IComputePool &pool, Fn &&fn, CancellationToken token = {})
{
    using Result = std::invoke_result_t<Fn &>;
    auto promise = std::make_shared<std::promise<Result>>();
    std::future<Result> future = promise->get_future();

    ComputeJob job;
    job.token = token;
    job.run = [promise, fn = std::forward<Fn>(fn)]() mutable {
        try {
            if constexpr (std::is_void_v<Result>) {
                fn();
                promise->set_value();
            } else {
                promise->set_value(fn());
            }
        } catch (...) {
            promise->set_exception(std::current_exception());
        }
    };
    job.discard = [promise] { promise->set_exception(std::make_exception_ptr(OperationCancelled())); };

    if (!pool.submit(std::move(job))) {
        promise->set_exception(std::make_exception_ptr(
            std::runtime_error("compute pool is shut down")));
    }
    return future;
}

/// clamp(hardware_concurrency / 2, 2, 4): background scans leave half the cores to the UI,
/// the user's compiler, and laptop thermal headroom.
std::size_t defaultWorkerCount() noexcept;

/** Fixed-size thread pool; workers defaults to defaultWorkerCount(). */
class ThreadComputePool final : public IComputePool {
public:
    explicit ThreadComputePool(std::size_t workers = 0);
    ~ThreadComputePool() override;

    ThreadComputePool(const ThreadComputePool &) = delete;
    ThreadComputePool &operator=(const ThreadComputePool &) = delete;

    std::size_t workerCount() const noexcept override;
    std::size_t pendingJobs() const noexcept override;
    bool submit(ComputeJob job) override;
    void waitIdle() override;
    void shutdown() override;

private:
    struct State;
    std::unique_ptr<State> m_state;
};

/**
 * Runs every job synchronously on the submitting thread; never queues and never spawns. It suits
 * callers that already hold a worker, where a blocking fan-out would wait on itself. Not
 * synchronized: one owner thread at a time.
 */
class InlineComputePool final : public IComputePool {
public:
    std::size_t workerCount() const noexcept override { return 1; }
    std::size_t pendingJobs() const noexcept override { return 0; }
    bool submit(ComputeJob job) override;
    void waitIdle() override {}
    void shutdown() override { m_accepting = false; }

private:
    bool m_accepting = true;
};

std::unique_ptr<IComputePool> makeThreadComputePool(std::size_t workers = 0);
std::unique_ptr<IComputePool> makeInlineComputePool();

/// Process-wide pool for callers without a dedicated one.
IComputePool &sharedComputePool();

} // namespace castor::compute
