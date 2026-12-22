#pragma once

#include "platform/process/process_tree.h"
#include "runtime/orchestration/orchestrator.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace castor::orchestration {

// Owns scoped child worker processes spawned by orchestration tasks and binds
// each worker to a dedicated OS process-tree handle and ownership journal entry.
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
    struct WorkerEntry {
        std::unique_ptr<castor::platform::ScopedChildWorker> worker;
        std::uint32_t pid = 0;
        std::atomic<bool> stopping{false};
        std::thread watcher;
    };

    void terminateEntry(const std::shared_ptr<WorkerEntry> &entry);

    std::map<std::string, std::shared_ptr<WorkerEntry>> m_workers;
    castor::platform::OwnershipJournal &m_journal;
    std::mutex m_mutex;
    Orchestrator *m_orchestrator = nullptr;
};

} // namespace castor::orchestration
