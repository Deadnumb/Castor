#pragma once

#include <asio.hpp>

#include <atomic>
#include <cstddef>
#include <exception>
#include <memory>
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
        auto callerExec = co_await asio::this_coro::executor;
        auto work = std::make_shared<std::decay_t<Fn>>(std::forward<Fn>(fn));
        auto exPtr = std::make_shared<std::exception_ptr>();

        auto token = asio::use_awaitable;
        if constexpr (std::is_void_v<Result>) {
            co_await asio::async_initiate<decltype(token), void()>(
                [this, callerExec, work, exPtr](auto handler) mutable {
                    auto guard = asio::make_work_guard(callerExec);
                    auto sharedHandler = std::make_shared<std::decay_t<decltype(handler)>>(std::move(handler));
                    asio::post(m_pool, [callerExec, guard = std::move(guard), work, exPtr, sharedHandler]() mutable {
                        try {
                            (*work)();
                        } catch (...) {
                            *exPtr = std::current_exception();
                        }
                        asio::post(callerExec, [sharedHandler]() mutable {
                            (*sharedHandler)();
                        });
                    });
                },
                token);
            if (*exPtr) {
                std::rethrow_exception(*exPtr);
            }
            co_return;
        } else {
            auto result = std::make_shared<std::optional<Result>>();
            co_await asio::async_initiate<decltype(token), void()>(
                [this, callerExec, work, result, exPtr](auto handler) mutable {
                    auto guard = asio::make_work_guard(callerExec);
                    auto sharedHandler = std::make_shared<std::decay_t<decltype(handler)>>(std::move(handler));
                    asio::post(m_pool, [callerExec, guard = std::move(guard), work, result, exPtr, sharedHandler]() mutable {
                        try {
                            *result = (*work)();
                        } catch (...) {
                            *exPtr = std::current_exception();
                        }
                        asio::post(callerExec, [sharedHandler]() mutable {
                            (*sharedHandler)();
                        });
                    });
                },
                token);
            if (*exPtr) {
                std::rethrow_exception(*exPtr);
            }
            co_return std::move(**result);
        }
    }

private:
    asio::io_context m_io;
    std::optional<asio::executor_work_guard<asio::io_context::executor_type>> m_workGuard;
    asio::thread_pool m_pool;
    std::atomic<bool> m_stopped{false};
};

} // namespace castor::runtime
