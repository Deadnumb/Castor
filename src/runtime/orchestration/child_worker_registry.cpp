#include "runtime/orchestration/child_worker_registry.h"

#include "platform/win_utf8.h"

#include <filesystem>
#include <map>
#include <utility>
#include <vector>

namespace castor::orchestration {

namespace {

#ifdef _WIN32
std::vector<wchar_t> buildScopedWorkerEnv(const std::string &pipeEndpoint,
                                          const std::string &scopedToken,
                                          const std::string &taskId)
{
    std::map<std::wstring, std::pair<std::wstring, std::wstring>> merged;
    if (LPWCH envStrings = ::GetEnvironmentStringsW()) {
        const wchar_t *p = envStrings;
        while (*p != L'\0') {
            std::wstring entry(p);
            p += entry.size() + 1;
            const std::size_t eq = entry.find(L'=');
            if (eq == std::wstring::npos || eq == 0) {
                continue;
            }
            std::wstring key = entry.substr(0, eq);
            std::wstring val = entry.substr(eq + 1);
            merged[castor::platform::toUpperInvariant(key)] = {std::move(key), std::move(val)};
        }
        ::FreeEnvironmentStringsW(envStrings);
    }

    auto setVar = [&merged](const std::wstring &k, const std::wstring &v) {
        merged[castor::platform::toUpperInvariant(k)] = {k, v};
    };
    setVar(L"CASTOR_IPC_PIPE", castor::platform::utf8ToWide(pipeEndpoint));
    setVar(L"CASTOR_IPC_TOKEN", castor::platform::utf8ToWide(scopedToken));
    setVar(L"CASTOR_TASK_ID", castor::platform::utf8ToWide(taskId));
    setVar(L"CASTOR_ORCH_SCOPED", L"1");

    std::vector<wchar_t> block;
    for (const auto &[_, kv] : merged) {
        block.insert(block.end(), kv.first.begin(), kv.first.end());
        block.push_back(L'=');
        block.insert(block.end(), kv.second.begin(), kv.second.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}
#endif

} // namespace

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
#ifdef _WIN32
    auto worker = std::make_shared<WorkerEntry>();
    std::wstring cmdW = castor::platform::utf8ToWide(workerCmd);
    std::wstring cwdW;
    if (!task.cwd.empty()) {
        std::error_code ec;
        const std::filesystem::path p = castor::platform::utf8ToPath(task.cwd);
        if (std::filesystem::exists(p, ec) && !ec) {
            cwdW = p.wstring();
        }
    }
    const auto envBlock = buildScopedWorkerEnv(pipeEndpoint, task.scopedToken, task.taskId);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!worker->job.spawnProcess(cmdW, cwdW, envBlock, false, si, pi, errorOut, CREATE_NO_WINDOW)) {
        return false;
    }
    ::CloseHandle(pi.hThread);
    worker->process = pi.hProcess;
    worker->pid = static_cast<std::uint32_t>(pi.dwProcessId);
    const std::uint64_t created =
        castor::platform::WinJobObject::queryProcessHandleCreationTime(pi.hProcess);
    m_journal.record(worker->pid, created, "orch:" + task.taskId);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_workers[task.taskId] = worker;
    }

    const std::string taskId = task.taskId;
    worker->watcher = std::thread([this, taskId, worker]() {
        ::WaitForSingleObject(worker->process, INFINITE);
        DWORD exitCode = 1;
        ::GetExitCodeProcess(worker->process, &exitCode);
        m_journal.remove(worker->pid);
        if (!worker->stopping.load(std::memory_order_acquire)) {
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
#else
    (void)pipeEndpoint;
    (void)task;
    (void)workerCmd;
    errorOut = "Child worker spawning is not implemented on this platform";
    return false;
#endif
}

void ChildWorkerRegistry::stopWorker(const std::string &taskId)
{
#ifdef _WIN32
    std::shared_ptr<WorkerEntry> worker;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_workers.find(taskId);
        if (it == m_workers.end()) {
            return;
        }
        worker = std::move(it->second);
        m_workers.erase(it);
    }
    terminateEntry(worker);
#else
    (void)taskId;
#endif
}

void ChildWorkerRegistry::stopAll()
{
#ifdef _WIN32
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
#else
    std::lock_guard<std::mutex> lock(m_mutex);
    m_orchestrator = nullptr;
#endif
}

#ifdef _WIN32
void ChildWorkerRegistry::terminateEntry(const std::shared_ptr<WorkerEntry> &worker)
{
    if (!worker) {
        return;
    }
    worker->stopping.store(true, std::memory_order_release);
    worker->job.terminate(1);
    worker->job.close();
    if (worker->watcher.joinable() && worker->watcher.get_id() != std::this_thread::get_id()) {
        worker->watcher.join();
    }
    if (worker->process) {
        ::CloseHandle(worker->process);
        worker->process = nullptr;
    }
    if (worker->pid != 0) {
        m_journal.remove(worker->pid);
    }
}
#endif

} // namespace castor::orchestration
