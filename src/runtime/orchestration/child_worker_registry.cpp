#include "runtime/orchestration/child_worker_registry.h"

#include <utility>
#include <vector>

namespace castor::orchestration {

ChildWorkerRegistry::ChildWorkerRegistry(castor::platform::OwnershipJournal &journal)
    : m_journal(journal)
{
}

ChildWorkerRegistry::~ChildWorkerRegistry()
{
    stopAll();
}

void ChildWorkerRegistry::setOrchestrator(Orchestrator *orch)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_orchestrator = orch;
}

bool ChildWorkerRegistry::spawnWorker(const std::string &pipeEndpoint,
                                      const TaskRecord &task,
                                      const std::string &workerCmd,
                                      std::string &errorOut)
{
    castor::platform::ScopedWorkerRequest req;
    req.commandLine = workerCmd;
    req.workingDir = task.cwd;
    req.pipeEndpoint = pipeEndpoint;
    req.scopedToken = task.scopedToken;
    req.taskId = task.taskId;

    auto spawned = castor::platform::spawnScopedChildWorker(req, errorOut);
    if (!spawned) {
        return false;
    }

    auto entry = std::make_shared<WorkerEntry>();
    entry->pid = spawned->pid();
    const std::uint64_t created = spawned->creationTime();
    entry->worker = std::move(spawned);
    m_journal.record(entry->pid, created, "orch:" + task.taskId);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_workers[task.taskId] = entry;
    }

    const std::string taskId = task.taskId;
    entry->watcher = std::thread([this, taskId, entry]() {
        const std::uint32_t exitCode = entry->worker ? entry->worker->waitForExit() : 1u;
        m_journal.remove(entry->pid);
        if (!entry->stopping.load(std::memory_order_acquire)) {
            Orchestrator *orch = nullptr;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                orch = m_orchestrator;
            }
            if (orch) {
                if (exitCode == 0) {
                    (void)orch->completeTask(taskId, "Worker exited with code 0");
                } else {
                    (void)orch->failTask(taskId, "Worker exited with code " + std::to_string(exitCode));
                }
            }
        }
    });
    return true;
}

void ChildWorkerRegistry::stopWorker(const std::string &taskId)
{
    std::shared_ptr<WorkerEntry> entry;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_workers.find(taskId);
        if (it == m_workers.end()) {
            return;
        }
        entry = std::move(it->second);
        m_workers.erase(it);
    }
    terminateEntry(entry);
}

void ChildWorkerRegistry::stopAll()
{
    std::vector<std::shared_ptr<WorkerEntry>> workers;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_orchestrator = nullptr;
        workers.reserve(m_workers.size());
        for (auto &kv : m_workers) {
            workers.push_back(std::move(kv.second));
        }
        m_workers.clear();
    }
    for (auto &w : workers) {
        terminateEntry(w);
    }
}

void ChildWorkerRegistry::terminateEntry(const std::shared_ptr<WorkerEntry> &entry)
{
    if (!entry) {
        return;
    }
    entry->stopping.store(true, std::memory_order_release);
    if (entry->worker) {
        entry->worker->terminate(1);
    }
    if (entry->watcher.joinable() && entry->watcher.get_id() != std::this_thread::get_id()) {
        entry->watcher.join();
    }
    if (entry->worker) {
        entry->worker->close();
        entry->worker.reset();
    }
    if (entry->pid != 0) {
        m_journal.remove(entry->pid);
    }
}

} // namespace castor::orchestration
