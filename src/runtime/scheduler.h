#pragma once

#include <asio.hpp>

#include <atomic>
#include <cstddef>
#include <optional>
#include <type_traits>
#include <utility>

namespace castor::runtime {

// Hosts the standalone Asio coroutine event loop paired with a bounded worker pool
// so blocking disk, CPU, or libgit2 work runs off the I/O thread via co_await.
class Scheduler {
public:
    explicit Scheduler(std::size_t workerThreads = 4);
    ~Scheduler();

    Scheduler(const Scheduler &) = delete;
    Scheduler &operator=(const Scheduler &) = delete;

    asio::io_context &ioContext() noexcept { return m_io; }
    asio::thread_pool &workerPool() noexcept { return m_pool; }

    // Runs the event loop until stop() is called. No idle timeout is enforced.
    void run();

    // Releases the work guard, stops the event loop, and joins the worker pool.
    void stop();

    bool isStopped() const noexcept { return m_stopped.load(std::memory_order_acquire); }

    template <typename Fn>
    auto runBlocking(Fn &&fn) -> asio::awaitable<std::invoke_result_t<std::decay_t<Fn>>>
    {
        using Result = std::invoke_result_t<std::decay_t<Fn>>;
        auto coro = invokeOnPool<Fn>(std::forward<Fn>(fn));
        if constexpr (std::is_void_v<Result>) {
            co_await asio::co_spawn(m_pool, std::move(coro), asio::use_awaitable);
        } else {
            co_return co_await asio::co_spawn(m_pool, std::move(coro), asio::use_awaitable);
        }
    }

private:
    template <typename Fn>
    static auto invokeOnPool(std::decay_t<Fn> work)
        -> asio::awaitable<std::invoke_result_t<std::decay_t<Fn>>>
    {
        if constexpr (std::is_void_v<std::invoke_result_t<std::decay_t<Fn>>>) {
            work();
            co_return;
        } else {
            co_return work();
        }
    }
    asio::io_context m_io;
    std::optional<asio::executor_work_guard<asio::io_context::executor_type>> m_workGuard;
    asio::thread_pool m_pool;
    std::atomic<bool> m_stopped{false};
};

} // namespace castor::runtime
