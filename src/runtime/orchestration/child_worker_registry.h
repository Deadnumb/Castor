#pragma once

#include "platform/process/win_job_object.h"
#include "runtime/orchestration/orchestrator.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace castor::orchestration {

// Owns scoped child worker processes spawned by orchestration tasks and binds
// each worker to a dedicated OS job object and ownership journal entry.
class ChildWorkerRegistry {
public:
    explicit ChildWorkerRegistry(castor::platform::OwnershipJournal &journal);
    ~ChildWorkerRegistry();

    ChildWorkerRegistry(const ChildWorkerRegistry &) = delete;
    ChildWorkerRegistry &operator=(const ChildWorkerRegistry &) = delete;

    void setOrchestrator(Orchestrator *orch);

    bool spawnWorker(const std::string &pipeEndpoint,
                     const TaskRecord &task,
                     const std::string &workerCmd,
                     std::string &errorOut);

    void stopWorker(const std::string &taskId);
    void stopAll();

private:
#ifdef _WIN32
    struct WorkerEntry {
        castor::platform::WinJobObject job;
        HANDLE process = nullptr;
        std::uint32_t pid = 0;
        std::atomic<bool> stopping{false};
        std::thread watcher;
    };

    void terminateEntry(const std::shared_ptr<WorkerEntry> &worker);
    std::map<std::string, std::shared_ptr<WorkerEntry>> m_workers;
#endif

    castor::platform::OwnershipJournal &m_journal;
    std::mutex m_mutex;
    Orchestrator *m_orchestrator = nullptr;
};

} // namespace castor::orchestration
