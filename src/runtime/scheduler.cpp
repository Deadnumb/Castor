#include "runtime/scheduler.h"

#include <algorithm>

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
    m_io.run();
}

void Scheduler::stop()
{
    if (m_stopped) {
        return;
    }
    m_stopped = true;
    m_workGuard.reset();
    m_io.stop();
    m_pool.join();
}

} // namespace castor::runtime
