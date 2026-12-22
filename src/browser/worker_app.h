#pragma once

#include "browser/lifecycle.h"
#include "browser/worker_config.h"
#include "platform/browser/instance_directory.h"

#include <cstddef>
#include <memory>
#include <string>

namespace castor::platform::browser {
class ParentProcessWatch;
class SharedTextureBridge;
} // namespace castor::platform::browser

namespace castor::browser {

class WorkerController;
class WorkerIpcServer;

/// Assembles and runs the worker process. Startup goes bridge, control channel, engine; the
/// shutdown runs the same steps backwards, so every exit event reaches the shells before the
/// engine goes away.
class WorkerApplication {
public:
    explicit WorkerApplication(WorkerConfig config);
    ~WorkerApplication();

    WorkerApplication(const WorkerApplication &) = delete;
    WorkerApplication &operator=(const WorkerApplication &) = delete;

    /// Resolves the configuration: fills in what the command line left open and rejects what
    /// cannot work. Returns false with a reason in |errorOut|; run() must not be called
    /// afterwards.
    bool prepare(std::string &errorOut);

    /// Runs until the worker exits by itself or was asked to. Returns the exit code of the
    /// process: 0 when the worker left as it announced, 1 when it could not start or its engine
    /// failed.
    int run();

    /// Asks a running worker to leave. Safe from any thread, signal handlers included.
    void requestExit(ExitReason reason);

private:
    /// Empties the directory of the worker unless the pages are kept across restarts, then
    /// creates the directory of the engine inside it. Returns false with a reason in |errorOut|.
    bool prepareEngineDirectory(std::string &errorOut);

    /// Removes everything from the directory of the worker. Returns how many entries stayed
    /// because another process keeps them open.
    std::size_t clearInstanceDirectory() const;

    void writeManifest() const;
    void removeManifest() const;

    WorkerConfig m_config;
    std::unique_ptr<platform::browser::SharedTextureBridge> m_bridge;
    std::unique_ptr<WorkerController> m_controller;
    std::unique_ptr<WorkerIpcServer> m_ipc;
    std::unique_ptr<platform::browser::ParentProcessWatch> m_parentWatch;
    /// Ends its hold once the worker is gone, and takes the directory along when it is empty.
    platform::browser::InstanceDirectory m_directory;
};

/// Asks the running WorkerApplication to leave; does nothing while none runs.
void requestWorkerExit();

} // namespace castor::browser
