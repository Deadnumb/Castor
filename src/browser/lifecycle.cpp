#include "browser/lifecycle.h"

namespace castor::browser {

const char *phaseName(WorkerPhase phase) noexcept
{
    switch (phase) {
    case WorkerPhase::Dormant:
        return "dormant";
    case WorkerPhase::Starting:
        return "starting";
    case WorkerPhase::Active:
        return "active";
    case WorkerPhase::Idle:
        return "idle";
    case WorkerPhase::Exiting:
        return "exiting";
    }
    return "unknown";
}

const char *exitReasonName(ExitReason reason) noexcept
{
    switch (reason) {
    case ExitReason::None:
        return "none";
    case ExitReason::LastTabClosed:
        return "last tab closed";
    case ExitReason::ShutdownRequested:
        return "shutdown requested";
    case ExitReason::EngineFailure:
        return "engine failure";
    case ExitReason::IdleTimeout:
        return "idle timeout";
    case ExitReason::ParentExited:
        return "parent exited";
    }
    return "unknown";
}

WorkerLifecycle::WorkerLifecycle(std::uint32_t idleGraceMs) noexcept : m_idleGraceMs(idleGraceMs)
{
}

PhaseChange WorkerLifecycle::onSpawned()
{
    if (m_phase != WorkerPhase::Dormant) {
        return {};
    }
    return enter(WorkerPhase::Starting, 0);
}

PhaseChange WorkerLifecycle::onEngineReady(std::int64_t nowMs)
{
    if (m_phase != WorkerPhase::Starting) {
        return {};
    }
    // A tab requested before the engine was ready counts, so the worker skips the Idle phase.
    return enter(m_openTabs > 0 ? WorkerPhase::Active : WorkerPhase::Idle, nowMs);
}

PhaseChange WorkerLifecycle::onEngineFailed()
{
    if (m_phase == WorkerPhase::Dormant) {
        m_phase = WorkerPhase::Starting;
    }
    m_exitReason = ExitReason::EngineFailure;
    return enter(WorkerPhase::Exiting, 0);
}

PhaseChange WorkerLifecycle::setOpenTabs(std::int64_t nowMs, std::uint32_t openTabs)
{
    m_openTabs = openTabs;
    m_everOpenedTab = m_everOpenedTab || openTabs > 0;
    // Before the engine is ready the phase is decided by onEngineReady().
    if (isExiting() || m_phase == WorkerPhase::Dormant || m_phase == WorkerPhase::Starting) {
        return {};
    }
    if (openTabs > 0) {
        return m_phase == WorkerPhase::Active ? PhaseChange{} : enter(WorkerPhase::Active, nowMs);
    }
    return m_phase == WorkerPhase::Idle ? PhaseChange{} : enter(WorkerPhase::Idle, nowMs);
}

PhaseChange WorkerLifecycle::advance(std::int64_t nowMs)
{
    if (m_phase != WorkerPhase::Idle || nowMs < m_idleDeadlineMs) {
        return {};
    }
    // A worker that never held a tab left for a different reason than one whose last tab closed.
    m_exitReason = m_everOpenedTab ? ExitReason::LastTabClosed : ExitReason::IdleTimeout;
    return enter(WorkerPhase::Exiting, nowMs);
}

PhaseChange WorkerLifecycle::requestExit(ExitReason reason)
{
    if (isExiting()) {
        return {};
    }
    m_exitReason = reason;
    return enter(WorkerPhase::Exiting, 0);
}

std::int64_t WorkerLifecycle::idleExitDeadlineMs() const noexcept
{
    return m_phase == WorkerPhase::Idle ? m_idleDeadlineMs : 0;
}

PhaseChange WorkerLifecycle::enter(WorkerPhase to, std::int64_t nowMs) noexcept
{
    const PhaseChange change{true, m_phase, to};
    m_phase = to;
    m_idleDeadlineMs = to == WorkerPhase::Idle ? nowMs + m_idleGraceMs : 0;
    return change;
}

} // namespace castor::browser
