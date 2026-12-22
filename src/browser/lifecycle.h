#pragma once

#include <cstdint>

namespace castor::browser {

/// Lifecycle phase of the worker process. Values match WorkerState of the browser contract.
enum class WorkerPhase : std::uint8_t {
    Dormant = 0,
    Starting = 1,
    Active = 2,
    Idle = 3,
    Exiting = 4,
};

/// Why the worker leaves. Values match ExitReason of the browser contract.
enum class ExitReason : std::uint8_t {
    None = 0,
    LastTabClosed = 1,
    ShutdownRequested = 2,
    EngineFailure = 3,
    IdleTimeout = 4,
    /// The process that spawned the worker went away without a ShutdownRequest.
    ParentExited = 5,
};

/// Lower-case name of a phase, for logs.
const char *phaseName(WorkerPhase phase) noexcept;

/// Lower-case name of an exit reason, for logs.
const char *exitReasonName(ExitReason reason) noexcept;

/// Result of one input to the state machine.
struct PhaseChange {
    bool changed = false;
    WorkerPhase from = WorkerPhase::Dormant;
    WorkerPhase to = WorkerPhase::Dormant;
};

/// Pure state machine of the lazy worker; the caller supplies the clock in Unix milliseconds.
///
///   Dormant --onSpawned--> Starting --onEngineReady--> Idle or Active
///   Active --setOpenTabs(0)--> Idle --grace window elapsed--> Exiting
///   Idle   --setOpenTabs(n > 0)--> Active       any phase --requestExit--> Exiting
///
/// Exiting is final: a worker that started leaving never takes work again.
class WorkerLifecycle {
public:
    explicit WorkerLifecycle(std::uint32_t idleGraceMs) noexcept;

    PhaseChange onSpawned();
    PhaseChange onEngineReady(std::int64_t nowMs);
    PhaseChange onEngineFailed();
    PhaseChange setOpenTabs(std::int64_t nowMs, std::uint32_t openTabs);
    /// Moves an Idle worker whose grace window elapsed to Exiting.
    PhaseChange advance(std::int64_t nowMs);
    PhaseChange requestExit(ExitReason reason);

    WorkerPhase phase() const noexcept { return m_phase; }
    ExitReason exitReason() const noexcept { return m_exitReason; }
    std::uint32_t openTabs() const noexcept { return m_openTabs; }
    std::uint32_t idleGraceMs() const noexcept { return m_idleGraceMs; }
    /// Worker-clock time at which an Idle worker exits; 0 in every other phase.
    std::int64_t idleExitDeadlineMs() const noexcept;
    bool isExiting() const noexcept { return m_phase == WorkerPhase::Exiting; }

private:
    PhaseChange enter(WorkerPhase to, std::int64_t nowMs) noexcept;

    std::int64_t m_idleDeadlineMs = 0;
    std::uint32_t m_idleGraceMs;
    std::uint32_t m_openTabs = 0;
    WorkerPhase m_phase = WorkerPhase::Dormant;
    ExitReason m_exitReason = ExitReason::None;
    bool m_everOpenedTab = false;
};

} // namespace castor::browser
