#include "core/git/libgit2_service.h"
#include "core/protocol/protocol_v2.h"
#include "core/storage/async_writer.h"
#include "core/storage/runtime_store.h"
#include "platform/process/win_job_object.h"
#include "platform/win_utf8.h"
#include "runtime/ipc_server.h"
#include "runtime/orchestration/child_worker_registry.h"
#include "runtime/orchestration/orchestrator.h"
#include "runtime/orchestration/orchestrator_rpc.h"
#include "runtime/scheduler.h"
#include "runtime/session_registry.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>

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
            if (g_orchestrator) g_orchestrator->shutdown();
            if (g_server) g_server->stop();
            if (g_scheduler) g_scheduler->stop();
        });
        return;
    }
    if (g_orchestrator) g_orchestrator->shutdown();
    if (g_server) g_server->stop();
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
    return static_cast<std::uint32_t>(::GetCurrentProcessId());
}
#else
std::uint32_t currentPid() noexcept
{
    return static_cast<std::uint32_t>(getpid());
}
#endif

void initLogger()
{
    auto logger = spdlog::stderr_color_mt("castor-runtime");
    logger->set_pattern("[%H:%M:%S.%e] [%^%l%$] %v");
    logger->flush_on(spdlog::level::info);
    spdlog::set_default_logger(std::move(logger));
}

} // namespace

int main(int argc, char *argv[])
{
    initLogger();

    std::string instance = "default";
    std::string pipeEndpoint;
    std::string dataDirStr;
    std::string token;

    CLI::App cli{"Castor headless runtime daemon", "castor-runtime"};
    cli.add_option("--instance", instance, "Runtime instance name")->default_val("default");
    cli.add_option("--pipe", pipeEndpoint, "Local IPC endpoint override");
    cli.add_option("--data-dir", dataDirStr, "Persistent state directory override");
    cli.add_option("--token", token, "Capability token override");

    try {
        cli.parse(argc, argv);
    } catch (const CLI::CallForHelp &e) {
        return cli.exit(e);
    } catch (const CLI::ParseError &e) {
        spdlog::error("Invalid arguments: {}", e.what());
        return 2;
    }

    if (pipeEndpoint.empty()) {
        pipeEndpoint = castor::protocol::defaultLocalIpcEndpoint(instance);
    }
    const std::filesystem::path dataDir =
        dataDirStr.empty() ? castor::core::RuntimeStore::defaultDataDir()
                           : castor::platform::utf8ToPath(dataDirStr);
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

    castor::orchestration::ChildWorkerRegistry childWorkers(journal);
    castor::orchestration::Orchestrator orchestrator(
        castor::orchestration::makeRuntimeTaskBackend(sessions, childWorkers, pipeEndpoint), token);
    childWorkers.setOrchestrator(&orchestrator);
    castor::orchestration::registerOrchestratorRpc(server, orchestrator, token);

    g_scheduler = &scheduler;
    g_server = &server;
    g_orchestrator = &orchestrator;
    server.setStopHandler([]() { requestGracefulStop(); });

    // Acquire single-instance mutex and first pipe handle before touching journal, sessions, or manifest.
    std::string err;
    if (!server.start(err)) {
        spdlog::error("Failed to start castor-runtime IPC server: {}", err);
        g_orchestrator = nullptr;
        g_server = nullptr;
        g_scheduler = nullptr;
        return 1;
    }

    journal.cleanupStaleProcesses();
    sessions.loadFromStore();
    store.saveManifest(instance, {
        {"version", castor::protocol::kProtocolVersion},
        {"instance", instance},
        {"pid", currentPid()},
        {"pipe", pipeEndpoint},
        {"token", token},
    });
    store.flush();

    std::signal(SIGINT, handlePosixSignal);
    std::signal(SIGTERM, handlePosixSignal);
#ifdef _WIN32
    ::SetConsoleCtrlHandler(handleConsoleCtrl, TRUE);
#endif

    spdlog::info("castor-runtime ready instance={} pid={} pipe={}", instance, currentPid(), pipeEndpoint);
    scheduler.run();

    orchestrator.shutdown();
    childWorkers.stopAll();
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
