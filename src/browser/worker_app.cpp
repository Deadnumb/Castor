#include "browser/worker_app.h"

#include "browser/worker_controller.h"
#include "browser/worker_ipc_server.h"
#include "browser/worker_wire.h"
#include "core/json/json_value.h"
#include "core/protocol/protocol_v2.h"
#include "platform/browser/child_processes.h"
#include "platform/browser/parent_process.h"
#include "platform/browser/shared_texture_bridge.h"
#include "platform/fs/atomic_file.h"
#include "platform/fs/platform_paths.h"
#include "platform/process/process_info.h"

#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <span>
#include <system_error>
#include <thread>
#include <utility>

namespace castor::browser {
namespace {

std::atomic<WorkerApplication *> g_running{nullptr};

/// How many tries a worker takes to empty its directory before the engine starts, and how long
/// it waits between two of them.
constexpr int kStartClearAttempts = 4;
constexpr std::chrono::milliseconds kStartClearRetryDelay{25};

/// Platform values that complete a configuration.
WorkerEnvironment environmentOf(const WorkerConfig &config)
{
    WorkerEnvironment environment;
    environment.defaultDataDir = castor::platform::pathToUtf8(castor::platform::defaultRuntimeDataDir());
    environment.defaultEndpoint = platform::browser::browserWorkerEndpoint(config.instance);
    environment.processId = platform::browser::currentProcessId();
    return environment;
}

WorkerControllerSettings controllerSettingsFor(const WorkerConfig &config,
                                               platform::browser::SharedTextureBridge *textures)
{
    WorkerControllerSettings settings;
    settings.instance = config.instance;
    settings.processId = platform::browser::currentProcessId();
    settings.parentPid = config.parentPid;
    settings.idleGraceMs = config.idleGraceMs;
    settings.textures = textures;
    settings.engine = toCefHostConfig(config);
    return settings;
}

/// Hands the engine of this platform to the controller.
CefHostFactory engineFactoryFor()
{
    return [](platform::browser::CefHostObserver &observer,
              platform::browser::SharedTextureBridge *textures,
              std::string &errorOut) {
        return platform::browser::createCefHost(observer, textures, errorOut);
    };
}

} // namespace

WorkerApplication::WorkerApplication(WorkerConfig config) : m_config(std::move(config))
{
}

WorkerApplication::~WorkerApplication()
{
    g_running.store(nullptr, std::memory_order_release);
    // WorkerIpcServer joins its thread here, before the controller it calls goes away.
    m_ipc.reset();
}

void requestWorkerExit()
{
    if (auto *application = g_running.load(std::memory_order_acquire)) {
        application->requestExit(ExitReason::ShutdownRequested);
    }
}

bool WorkerApplication::prepare(std::string &errorOut)
{
    return resolveWorkerConfig(m_config, environmentOf(m_config), errorOut);
}

void WorkerApplication::requestExit(ExitReason reason)
{
    if (m_controller) {
        m_controller->requestExit(reason);
    }
}

int WorkerApplication::run()
{
    g_running.store(this, std::memory_order_release);
    std::string error;

    // One worker per instance directory, whatever control-channel endpoint it was given: both
    // would write the same manifest, and the later one would take the files of the earlier one
    // for what a predecessor left behind.
    if (!m_directory.open(platform::utf8ToPath(instanceDirPath(m_config)), error)) {
        spdlog::error("browser worker: {}", error);
        return 1;
    }
    // The engine starts processes of its own. One that outlives a worker killed from outside
    // holds memory and files, so all of them end together with the worker.
    if (!platform::browser::takeChildProcessesDownTogether(error)) {
        spdlog::debug("browser worker: the processes it starts do not end together with it ({})",
                      error);
    }

    // The texture handles only exist in a process that can open them. Without one the engine
    // paints into CPU memory, which every consumer can read.
    if (!m_config.sharedTextures) {
        spdlog::info("browser worker: shared textures are switched off; frames travel through CPU memory");
    } else if (m_config.parentPid == 0) {
        spdlog::warn("browser worker: no parent process given; frames travel through CPU memory "
                     "because no process can open shared texture handles");
    } else {
        m_bridge = platform::browser::createSharedTextureBridge(m_config.parentPid, error);
        if (m_bridge == nullptr) {
            spdlog::warn("browser worker: shared textures are unavailable ({}); frames travel through "
                         "CPU memory",
                         error);
        }
    }

    m_controller = std::make_unique<WorkerController>(controllerSettingsFor(m_config, m_bridge.get()),
                                                      engineFactoryFor());
    WorkerIpcSettings ipcSettings;
    ipcSettings.endpoint = m_config.endpoint;
    ipcSettings.instance = m_config.instance;
    ipcSettings.processId = platform::browser::currentProcessId();
    m_ipc = std::make_unique<WorkerIpcServer>(*m_controller, platform::createLocalIpcServer, ipcSettings);
    m_controller->setWakeHandler([this] { m_ipc->wake(); });
    m_controller->setExitHandler([this](ExitReason) { m_ipc->requestStop(); });

    if (m_config.cdpEnabled) {
        m_ipc->startCdpDiscovery(static_cast<std::uint16_t>(m_config.cdpPort));
    }
    if (m_config.parentPid != 0) {
        auto watch = std::make_unique<platform::browser::ParentProcessWatch>();
        if (!watch->open(m_config.parentPid, error)) {
            spdlog::warn("browser worker: cannot watch the parent process: {}", error);
        } else if (watch->hasExited()) {
            spdlog::warn("browser worker: parent process {} is gone; not starting", m_config.parentPid);
            return 0;
        } else {
            m_parentWatch = std::move(watch);
            m_ipc->startParentWatch([this] { return m_parentWatch->hasExited(); });
        }
    }

    if (!m_ipc->start(error)) {
        spdlog::error("browser worker: {}", error);
        return 1;
    }
    // The control channel listens first, so a spawner that connects early is answered instead
    // of getting a refused connection.
    if (!prepareEngineDirectory(error)) {
        spdlog::error("browser worker: {}", error);
        m_ipc->requestStop();
        m_ipc->join();
        return 1;
    }
    if (!m_controller->startEngine(error)) {
        m_ipc->requestStop();
        m_ipc->join();
        return 1;
    }

    writeManifest();
    spdlog::info("browser worker: ready instance={} pid={} endpoint={} cdp_port={}",
                 m_config.instance,
                 platform::browser::currentProcessId(),
                 m_config.endpoint,
                 m_config.cdpPort);

    // An exit that arrived while the engine started leaves nothing to run.
    if (m_controller->phase() != WorkerPhase::Exiting) {
        m_controller->engine().run();
    }
    // The shells receive the exit events while the engine is still intact.
    m_ipc->requestStop();
    m_ipc->join();
    removeManifest();
    m_controller->engine().shutdown();
    // The engine is gone, so nothing writes anymore. Without a persistent profile what it left
    // behind are caches, databases, and metrics of the engine itself: the pages of this worker
    // never reach the disk. Taking them along keeps an idle worker from costing anything, disk
    // included. The files the engine holds open until the process ends stay for the next worker
    // of the instance, which starts by removing them.
    if (!m_config.persistProfile) {
        clearInstanceDirectory();
    }
    m_directory.close();
    spdlog::info("browser worker: left ({})", exitReasonName(m_controller->exitReason()));
    // A spawner that is not connected has the exit code alone to tell an announced exit from a
    // failure of the engine.
    return m_controller->exitReason() == ExitReason::EngineFailure ? 1 : 0;
}

bool WorkerApplication::prepareEngineDirectory(std::string &errorOut)
{
    // Without a persistent profile every worker of the instance starts from nothing. The worker
    // that was here before could not take along the files the engine holds open until its
    // process ends, and a worker that was killed from outside took none of them. The engine
    // processes of that worker may still be closing their files, hence the repeated tries.
    if (!m_config.persistProfile) {
        std::size_t stayed = clearInstanceDirectory();
        for (int attempt = 1; stayed != 0 && attempt < kStartClearAttempts; ++attempt) {
            std::this_thread::sleep_for(kStartClearRetryDelay);
            stayed = clearInstanceDirectory();
        }
    }
    // The engine needs its directory before it starts, and it holds a single-instance lock on it.
    std::error_code ec;
    std::filesystem::create_directories(platform::utf8ToPath(engineCacheDir(m_config)), ec);
    if (ec) {
        errorOut = "cannot create " + engineCacheDir(m_config) + ": " + ec.message();
        return false;
    }
    return true;
}

std::size_t WorkerApplication::clearInstanceDirectory() const
{
    const std::size_t stayed = m_directory.clear();
    if (stayed != 0) {
        spdlog::debug("browser worker: {} entries stay in the directory of the instance", stayed);
    }
    return stayed;
}

void WorkerApplication::writeManifest() const
{
    const castor::json::JsonValue manifest = castor::json::JsonValue::object({
        {"instance", m_config.instance},
        {"pid", platform::browser::currentProcessId()},
        {"endpoint", m_config.endpoint},
        {"protocol", castor::protocol::kProtocolVersion},
        {"contract", kContractVersion},
        {"cdp_port", m_config.cdpPort},
    });
    // A spawner polls for the file, so it must never see a half-written manifest.
    const std::string text = manifest.dump();
    std::string error;
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(text.data());
    if (!platform::writeFileAtomic(
            platform::utf8ToPath(manifestPath(m_config)), std::span<const std::uint8_t>(bytes, text.size()), error)) {
        spdlog::warn("browser worker: cannot write the manifest: {}", error);
    }
}

void WorkerApplication::removeManifest() const
{
    std::error_code ec;
    std::filesystem::remove(platform::utf8ToPath(manifestPath(m_config)), ec);
    if (ec) {
        spdlog::warn("browser worker: cannot remove the manifest: {}", ec.message());
    }
}

} // namespace castor::browser
