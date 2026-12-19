#include "runtime/ipc_server.h"
#include "runtime/orchestration/orchestrator.h"
#include "runtime/scheduler.h"
#include "runtime/session_registry.h"
#include "core/git/libgit2_service.h"
#include "core/protocol/protocol_v2.h"
#include "core/storage/async_writer.h"
#include "core/storage/runtime_store.h"
#include "platform/process/win_job_object.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

std::atomic<bool> g_stopRequested{false};
castor::runtime::Scheduler *g_scheduler = nullptr;
castor::runtime::IpcServer *g_server = nullptr;
castor::orchestration::Orchestrator *g_orchestrator = nullptr;

void requestGracefulStop()
{
    if (g_stopRequested.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (g_scheduler) {
        asio::post(g_scheduler->ioContext(), []() {
            if (g_orchestrator) {
                g_orchestrator->shutdown();
            }
            if (g_server) {
                g_server->stop();
            }
            if (g_scheduler) {
                g_scheduler->stop();
            }
        });
        return;
    }
    if (g_orchestrator) {
        g_orchestrator->shutdown();
    }
    if (g_server) {
        g_server->stop();
    }
}

void handlePosixSignal(int /*sig*/)
{
    requestGracefulStop();
}

#ifdef _WIN32
BOOL WINAPI handleConsoleCtrl(DWORD ctrlType)
{
    switch (ctrlType) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        requestGracefulStop();
        return TRUE;
    default:
        return FALSE;
    }
}

std::uint32_t currentPid() noexcept
{
    return static_cast<std::uint32_t>(GetCurrentProcessId());
}

std::wstring utf8ToWide(std::string_view utf8)
{
    if (utf8.empty()) return {};
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string wideToUtf8(std::wstring_view wide)
{
    if (wide.empty()) return {};
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring toUpperInvariant(const std::wstring &s)
{
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        out.push_back(static_cast<wchar_t>(std::towupper(ch)));
    }
    return out;
}

std::string getEnvUtf8(const wchar_t *name)
{
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) return {};
    std::wstring buf(static_cast<std::size_t>(needed), L'\0');
    const DWORD written = GetEnvironmentVariableW(name, buf.data(), needed);
    if (written == 0) return {};
    buf.resize(written);
    return wideToUtf8(buf);
}

std::vector<wchar_t> buildScopedWorkerEnv(const std::string &pipeEndpoint,
                                          const std::string &scopedToken,
                                          const std::string &taskId)
{
    std::map<std::wstring, std::pair<std::wstring, std::wstring>> merged;
    if (LPWCH envStrings = GetEnvironmentStringsW()) {
        const wchar_t *p = envStrings;
        while (*p != L'\0') {
            std::wstring entry(p);
            p += entry.size() + 1;
            const std::size_t eq = entry.find(L'=');
            if (eq == std::wstring::npos || eq == 0) continue;
            std::wstring key = entry.substr(0, eq);
            std::wstring val = entry.substr(eq + 1);
            merged[toUpperInvariant(key)] = {std::move(key), std::move(val)};
        }
        FreeEnvironmentStringsW(envStrings);
    }

    auto setVar = [&merged](const std::wstring &k, const std::wstring &v) {
        merged[toUpperInvariant(k)] = {k, v};
    };
    setVar(L"CASTOR_IPC_PIPE", utf8ToWide(pipeEndpoint));
    setVar(L"CASTOR_IPC_TOKEN", utf8ToWide(scopedToken));
    setVar(L"CASTOR_TASK_ID", utf8ToWide(taskId));
    setVar(L"CASTOR_ORCH_SCOPED", L"1");

    std::vector<wchar_t> block;
    block.reserve(8192);
    for (const auto &kv : merged) {
        block.insert(block.end(), kv.second.first.begin(), kv.second.first.end());
        block.push_back(L'=');
        block.insert(block.end(), kv.second.second.begin(), kv.second.second.end());
        block.push_back(L'\0');
    }
    if (block.empty()) {
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

class ChildWorkerRegistry {
public:
    explicit ChildWorkerRegistry(castor::platform::OwnershipJournal &journal)
        : m_journal(journal)
    {
    }

    ~ChildWorkerRegistry()
    {
        stopAll();
    }

    void setOrchestrator(castor::orchestration::Orchestrator *orch)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_orchestrator = orch;
    }

    bool spawnWorker(const std::string &pipeEndpoint,
                     const castor::orchestration::TaskRecord &task,
                     const std::string &workerCmd,
                     std::string &errorOut)
    {
        auto worker = std::make_shared<WorkerEntry>();
        std::wstring cmdW = utf8ToWide(workerCmd);
        std::wstring cwdW;
        if (!task.cwd.empty()) {
            std::error_code ec;
            const std::filesystem::path p(utf8ToWide(task.cwd));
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
        CloseHandle(pi.hThread);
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
            WaitForSingleObject(worker->process, INFINITE);
            DWORD exitCode = 1;
            GetExitCodeProcess(worker->process, &exitCode);
            m_journal.remove(worker->pid);
            const bool stopping = worker->stopping.load(std::memory_order_acquire);
            if (!stopping) {
                castor::orchestration::Orchestrator *orch = nullptr;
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

    void stopWorker(const std::string &taskId)
    {
        std::shared_ptr<WorkerEntry> worker;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_workers.find(taskId);
            if (it == m_workers.end()) return;
            worker = std::move(it->second);
            m_workers.erase(it);
        }
        terminateEntry(worker);
    }

    void stopAll()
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

private:
    struct WorkerEntry {
        castor::platform::WinJobObject job;
        HANDLE process = nullptr;
        std::uint32_t pid = 0;
        std::atomic<bool> stopping{false};
        std::thread watcher;
    };

    void terminateEntry(const std::shared_ptr<WorkerEntry> &worker)
    {
        if (!worker) return;
        worker->stopping.store(true, std::memory_order_release);
        worker->job.terminate(1);
        worker->job.close();
        if (worker->watcher.joinable() && worker->watcher.get_id() != std::this_thread::get_id()) {
            worker->watcher.join();
        }
        if (worker->process) {
            CloseHandle(worker->process);
            worker->process = nullptr;
        }
        if (worker->pid != 0) {
            m_journal.remove(worker->pid);
        }
    }

    castor::platform::OwnershipJournal &m_journal;
    std::mutex m_mutex;
    castor::orchestration::Orchestrator *m_orchestrator = nullptr;
    std::map<std::string, std::shared_ptr<WorkerEntry>> m_workers;
};
#else
std::uint32_t currentPid() noexcept
{
    return static_cast<std::uint32_t>(getpid());
}
#endif

nlohmann::json makeOrchRpcError(int rpcCode, std::string_view errorCode, std::string_view message)
{
    return {
        {"error",
         {
             {"code", rpcCode},
             {"message", std::string(message)},
             {"data", {{"errorCode", std::string(errorCode)}}},
         }},
    };
}

void printUsage()
{
    std::fprintf(stdout,
                 "Usage: castor-runtime [options]\n"
                 "  --instance <name>   Runtime instance name (default: default)\n"
                 "  --pipe <path>       Local IPC endpoint override\n"
                 "  --data-dir <dir>    Persistent state directory override\n"
                 "  --token <hex>       Capability token override\n"
                 "  --help              Show this help message\n");
}

} // namespace

int main(int argc, char *argv[])
{
    std::string instance = "default";
    std::string pipeEndpoint;
    std::filesystem::path dataDir;
    std::string token;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        }
        if (arg == "--instance" && i + 1 < argc) {
            instance = argv[++i];
        } else if (arg == "--pipe" && i + 1 < argc) {
            pipeEndpoint = argv[++i];
        } else if (arg == "--data-dir" && i + 1 < argc) {
            dataDir = argv[++i];
        } else if (arg == "--token" && i + 1 < argc) {
            token = argv[++i];
        } else {
            std::fprintf(stderr, "Unknown or incomplete argument: %s\n", arg.c_str());
            return 2;
        }
    }

    if (pipeEndpoint.empty()) {
        pipeEndpoint = castor::protocol::defaultLocalIpcEndpoint(instance);
    }
    if (dataDir.empty()) {
        dataDir = castor::core::RuntimeStore::defaultDataDir();
    }
    if (token.empty()) {
        token = castor::protocol::generateCapabilityToken();
    }

    castor::core::AsyncFileWriter writer;
    castor::core::RuntimeStore store(dataDir, writer);
    castor::platform::OwnershipJournal journal(dataDir, instance);
    castor::runtime::Scheduler scheduler(4);
    castor::core::Libgit2Service git;
    castor::runtime::SessionRegistry sessions(&store, &journal);

    castor::runtime::IpcServerConfig cfg;
    cfg.endpoint = pipeEndpoint;
    cfg.token = token;
    cfg.instanceName = instance;

    castor::runtime::IpcServer server(scheduler, sessions, git, cfg);

#ifdef _WIN32
    ChildWorkerRegistry childWorkers(journal);
#endif

    castor::orchestration::TaskBackend orchBackend;
    orchBackend.onSpawn = [&sessions, &pipeEndpoint
#ifdef _WIN32
                           , &childWorkers
#endif
    ](const castor::orchestration::TaskRecord &task, std::string &errorOut) {
        const std::string vendor = (task.agentType == "claude") ? "anthropic" : "openai";
        const std::string title = task.prompt.size() > 64 ? task.prompt.substr(0, 64) : task.prompt;
        sessions.createChatSession(title.empty() ? task.taskId : title, task.cwd, task.cwd, vendor, task.sessionId);
        sessions.updateStatus(task.sessionId, "running");
        sessions.appendEvent(task.sessionId, "orch.spawn", {
            {"taskId", task.taskId},
            {"mode", castor::orchestration::toString(task.mode)},
            {"agentType", task.agentType},
            {"prompt", task.prompt},
        });
#ifdef _WIN32
        const std::string workerCmd = getEnvUtf8(L"CASTOR_ORCH_WORKER_CMD");
        if (!workerCmd.empty()) {
            if (!childWorkers.spawnWorker(pipeEndpoint, task, workerCmd, errorOut)) {
                return false;
            }
        }
#else
        (void)pipeEndpoint;
        (void)errorOut;
#endif
        return true;
    };
    orchBackend.onSend = [&sessions](const castor::orchestration::TaskRecord &task,
                                     std::string_view message,
                                     std::string & /*errorOut*/) {
        sessions.appendEvent(task.sessionId, "orch.message", {
            {"taskId", task.taskId},
            {"message", std::string(message)},
        });
        return true;
    };
    orchBackend.onStop = [&sessions
#ifdef _WIN32
                          , &childWorkers
#endif
    ](const castor::orchestration::TaskRecord &task, std::string & /*errorOut*/) {
#ifdef _WIN32
        childWorkers.stopWorker(task.taskId);
#endif
        sessions.stopSession(task.sessionId);
        return true;
    };
    orchBackend.onKill = [&sessions
#ifdef _WIN32
                          , &childWorkers
#endif
    ](const castor::orchestration::TaskRecord &task, std::string & /*errorOut*/) {
#ifdef _WIN32
        childWorkers.stopWorker(task.taskId);
#endif
        sessions.killSession(task.sessionId);
        return true;
    };
    orchBackend.onStateChanged = [&sessions](const castor::orchestration::TaskRecord &task) {
        sessions.updateStatus(task.sessionId, castor::orchestration::toString(task.state));
        sessions.appendEvent(task.sessionId, "orch.state", {
            {"taskId", task.taskId},
            {"state", castor::orchestration::toString(task.state)},
            {"resultSummary", task.resultSummary},
            {"errorMessage", task.errorMessage},
        });
    };

    castor::orchestration::Orchestrator orchestrator(std::move(orchBackend), token);
#ifdef _WIN32
    childWorkers.setOrchestrator(&orchestrator);
#endif

    server.setExtraTokenValidator([&orchestrator](std::string_view tok) {
        return orchestrator.hasToken(tok);
    });
    server.setConnectionClosedHook([&orchestrator](std::uint64_t connectionId) {
        orchestrator.cancelWaitsForOwner(connectionId);
    });
    for (const char *method : {"orch.spawn", "orch.send", "orch.status", "orch.stop", "orch.kill"}) {
        const std::string m(method);
        server.registerRpcHandler(m, [&orchestrator, m](const nlohmann::json &params, const std::string &callerToken) {
            return orchestrator.handleRpc(m, params, callerToken);
        });
    }
    server.registerAsyncRpcHandler(
        "orch.wait",
        [&orchestrator](const nlohmann::json &params,
                        const std::string &callerToken,
                        std::uint64_t connectionId,
                        castor::runtime::IpcServer::AsyncRpcCallback done) {
            if (!params.is_object() || !params.contains("taskIds") || !params["taskIds"].is_array()) {
                done(makeOrchRpcError(castor::orchestration::kRpcErrInvalidParams,
                                      castor::orchestration::kErrInvalidParams,
                                      "Missing array field 'taskIds'"));
                return;
            }
            std::vector<std::string> taskIds;
            taskIds.reserve(params["taskIds"].size());
            for (const auto &entry : params["taskIds"]) {
                if (!entry.is_string() || entry.get<std::string>().empty()) {
                    done(makeOrchRpcError(castor::orchestration::kRpcErrInvalidParams,
                                          castor::orchestration::kErrInvalidParams,
                                          "Each entry in 'taskIds' must be a non-empty string"));
                    return;
                }
                taskIds.push_back(entry.get<std::string>());
            }
            std::uint32_t timeoutMs = 0;
            if (params.contains("timeoutMs")) {
                const auto &tVal = params["timeoutMs"];
                if (tVal.is_number_unsigned()) {
                    const auto u = tVal.get<std::uint64_t>();
                    if (u > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
                        done(makeOrchRpcError(castor::orchestration::kRpcErrInvalidParams,
                                              castor::orchestration::kErrInvalidParams,
                                              "Field 'timeoutMs' is out of range"));
                        return;
                    }
                    timeoutMs = static_cast<std::uint32_t>(u);
                } else if (tVal.is_number_integer()) {
                    const auto s = tVal.get<std::int64_t>();
                    if (s < 0 || static_cast<std::uint64_t>(s) > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
                        done(makeOrchRpcError(castor::orchestration::kRpcErrInvalidParams,
                                              castor::orchestration::kErrInvalidParams,
                                              "Field 'timeoutMs' must be a non-negative uint32"));
                        return;
                    }
                    timeoutMs = static_cast<std::uint32_t>(s);
                } else {
                    done(makeOrchRpcError(castor::orchestration::kRpcErrInvalidParams,
                                          castor::orchestration::kErrInvalidParams,
                                          "Field 'timeoutMs' must be a non-negative integer"));
                    return;
                }
            }
            bool wakeOnWaitingInput = true;
            if (params.contains("wakeOnWaitingInput")) {
                if (!params["wakeOnWaitingInput"].is_boolean()) {
                    done(makeOrchRpcError(castor::orchestration::kRpcErrInvalidParams,
                                          castor::orchestration::kErrInvalidParams,
                                          "Field 'wakeOnWaitingInput' must be a boolean"));
                    return;
                }
                wakeOnWaitingInput = params["wakeOnWaitingInput"].get<bool>();
            }
            orchestrator.waitAsync(
                callerToken,
                taskIds,
                timeoutMs,
                wakeOnWaitingInput,
                [done](const castor::orchestration::WaitResult &res) {
                    if (!res.ok) {
                        done(makeOrchRpcError(res.rpcCode, res.errorCode, res.errorMessage));
                        return;
                    }
                    nlohmann::json tasks = nlohmann::json::array();
                    for (const auto &t : res.tasks) {
                        tasks.push_back(t.toJson(false));
                    }
                    done({
                        {"timedOut", res.timedOut},
                        {"wakeReason", res.wakeReason},
                        {"tasks", std::move(tasks)},
                    });
                },
                connectionId);
        });
    server.registerRpcHandler(
        "orch.complete",
        [&orchestrator, &token](const nlohmann::json &params, const std::string &callerToken) {
            if (!castor::runtime::IpcServer::constantTimeEquals(callerToken, token)) {
                return makeOrchRpcError(castor::orchestration::kRpcErrUnauthorized,
                                        castor::orchestration::kErrUnauthorized,
                                        "Only root callers may complete orchestration tasks");
            }
            if (!params.is_object() || !params.contains("taskId") || !params["taskId"].is_string()) {
                return makeOrchRpcError(castor::orchestration::kRpcErrInvalidParams,
                                        castor::orchestration::kErrInvalidParams,
                                        "Missing string field 'taskId'");
            }
            const std::string taskId = params["taskId"].get<std::string>();
            const std::string summary =
                (params.contains("summary") && params["summary"].is_string())
                    ? params["summary"].get<std::string>()
                    : std::string();
            const auto res = orchestrator.completeTask(taskId, summary);
            if (!res.ok) {
                return makeOrchRpcError(res.rpcCode, res.errorCode, res.errorMessage);
            }
            return nlohmann::json{
                {"task", res.task.has_value() ? res.task->toJson(false) : nlohmann::json(nullptr)},
            };
        });

    g_scheduler = &scheduler;
    g_server = &server;
    g_orchestrator = &orchestrator;
    server.setStopHandler([]() { requestGracefulStop(); });

    // Acquire single-instance mutex and first pipe handle before touching journal, sessions, or manifest.
    std::string err;
    if (!server.start(err)) {
        std::fprintf(stderr, "Failed to start castor-runtime IPC server: %s\n", err.c_str());
        g_orchestrator = nullptr;
        g_server = nullptr;
        g_scheduler = nullptr;
        return 1;
    }

    journal.cleanupStaleProcesses();
    sessions.loadFromStore();

    const nlohmann::json manifest = {
        {"version", castor::protocol::kProtocolVersion},
        {"instance", instance},
        {"pid", currentPid()},
        {"pipe", pipeEndpoint},
        {"token", token},
    };
    store.saveManifest(instance, manifest);
    store.flush();

    std::signal(SIGINT, handlePosixSignal);
    std::signal(SIGTERM, handlePosixSignal);
#ifdef _WIN32
    SetConsoleCtrlHandler(handleConsoleCtrl, TRUE);
#endif

    std::fprintf(stdout, "castor-runtime ready instance=%s pid=%u pipe=%s\n",
                 instance.c_str(), currentPid(), pipeEndpoint.c_str());
    std::fflush(stdout);

    // Stay alive indefinitely until explicit `runtime.stop` RPC or OS termination signal.
    scheduler.run();

    orchestrator.shutdown();
#ifdef _WIN32
    childWorkers.stopAll();
#endif
    server.stop();
    sessions.stopAll();
    store.removeManifest(instance);
    store.flush();
    writer.stop();

    g_orchestrator = nullptr;
    g_server = nullptr;
    g_scheduler = nullptr;
    return 0;
}
