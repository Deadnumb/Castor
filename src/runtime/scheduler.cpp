#include "runtime/scheduler.h"

#include <algorithm>
#include <cstdio>
#include <exception>

namespace castor::runtime {

Scheduler::Scheduler(std::size_t workerThreads)
    : m_workGuard(asio::make_work_guard(m_io.get_executor()))
    , m_pool(std::clamp<std::size_t>(workerThreads, 1, 16))
{
}

Scheduler::~Scheduler()
{
    stop();
}

void Scheduler::run()
{
    while (!m_stopped.load(std::memory_order_acquire)) {
        try {
            m_io.run();
            break;
        } catch (const std::exception &ex) {
            std::fprintf(stderr, "castor-runtime scheduler caught unhandled exception: %s\n", ex.what());
            std::fflush(stderr);
            if (m_stopped.load(std::memory_order_acquire)) {
                break;
            }
            m_io.restart();
        } catch (...) {
            std::fprintf(stderr, "castor-runtime scheduler caught unknown unhandled exception\n");
            std::fflush(stderr);
            if (m_stopped.load(std::memory_order_acquire)) {
                break;
            }
            m_io.restart();
        }
    }
}

void Scheduler::stop()
{
    if (m_stopped.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    m_workGuard.reset();
    m_io.stop();
    m_pool.join();
}

} // namespace castor::runtime
