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
#include <filesystem>
#include <string>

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
    if (g_orchestrator) {
        g_orchestrator->shutdown();
    }
    if (g_server) {
        g_server->stop();
    }
    if (g_scheduler) {
        g_scheduler->stop();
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
#else
std::uint32_t currentPid() noexcept
{
    return static_cast<std::uint32_t>(getpid());
}
#endif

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
    journal.cleanupStaleProcesses();

    castor::runtime::Scheduler scheduler(4);
    castor::core::Libgit2Service git;
    castor::runtime::SessionRegistry sessions(&store, &journal);
    sessions.loadFromStore();

    castor::runtime::IpcServerConfig cfg;
    cfg.endpoint = pipeEndpoint;
    cfg.token = token;
    cfg.instanceName = instance;

    castor::runtime::IpcServer server(scheduler, sessions, git, cfg);

    castor::orchestration::TaskBackend orchBackend;
    orchBackend.onSpawn = [&sessions](const castor::orchestration::TaskRecord &task, std::string & /*errorOut*/) {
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
    orchBackend.onStop = [&sessions](const castor::orchestration::TaskRecord &task, std::string & /*errorOut*/) {
        sessions.stopSession(task.sessionId);
        return true;
    };
    orchBackend.onKill = [&sessions](const castor::orchestration::TaskRecord &task, std::string & /*errorOut*/) {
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
    server.setExtraTokenValidator([&orchestrator](std::string_view tok) {
        return orchestrator.hasToken(tok);
    });
    for (const char *method : {"orch.spawn", "orch.send", "orch.wait", "orch.status", "orch.stop", "orch.kill"}) {
        const std::string m(method);
        server.registerRpcHandler(m, [&orchestrator, m](const nlohmann::json &params, const std::string &callerToken) {
            return orchestrator.handleRpc(m, params, callerToken);
        });
    }

    g_scheduler = &scheduler;
    g_server = &server;
    g_orchestrator = &orchestrator;
    server.setStopHandler([]() { requestGracefulStop(); });

    std::string err;
    if (!server.start(err)) {
        std::fprintf(stderr, "Failed to start castor-runtime IPC server: %s\n", err.c_str());
        g_server = nullptr;
        g_scheduler = nullptr;
        return 1;
    }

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
