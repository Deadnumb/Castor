#include "core/git/libgit2_service.h"
#include "core/json/json_value.h"
#include "core/protocol/protocol_v2.h"
#include "core/storage/async_writer.h"
#include "core/storage/runtime_store.h"
#include "platform/fs/platform_paths.h"
#include "platform/process/process_info.h"
#include "platform/process/process_tree.h"
#include "runtime/agent_session_pool.h"
#include "runtime/builtin_rpc.h"
#include "runtime/ipc_server.h"
#include "runtime/orchestration/child_worker_registry.h"
#include "runtime/orchestration/orchestrator.h"
#include "runtime/orchestration/orchestrator_rpc.h"
#include "runtime/scheduler.h"
#include "runtime/session_registry.h"

#include <CLI/CLI.hpp>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>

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

    // Headless agent drivers keep chat turns streaming inside the runtime even
    // when no desktop client is connected.
    castor::runtime::AgentSessionPool agents(sessions);
    castor::runtime::registerAgentSessionRpc(server, agents, scheduler, sessions);

    castor::orchestration::ChildWorkerRegistry childWorkers(journal);
    castor::orchestration::Orchestrator orchestrator(
        castor::orchestration::makeRuntimeTaskBackend(sessions, childWorkers, pipeEndpoint),
        token,
        scheduler.ioContext().get_executor());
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
    const std::uint32_t pid = castor::platform::currentPid();
    store.saveManifest(instance, castor::json::JsonValue::object({
        {"version", castor::protocol::kProtocolVersion},
        {"instance", instance},
        {"pid", pid},
        {"pipe", pipeEndpoint},
        {"token", token},
    }));
    store.flush();

    castor::platform::installTerminationHandler(requestGracefulStop);

    spdlog::info("castor-runtime ready instance={} pid={} pipe={}", instance, pid, pipeEndpoint);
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
