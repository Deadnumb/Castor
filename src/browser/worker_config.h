#pragma once

#include "platform/browser/cef_host.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace castor::browser {

/// Command line of the worker process.
struct WorkerConfig {
    /// Name that tells the workers of one OS user apart. It is part of the control-channel
    /// endpoint and of the file names the worker creates.
    std::string instance = "default";
    /// Control-channel endpoint override; empty takes the endpoint of the instance.
    std::string endpoint;
    /// Directory of the manifest and of the engine state; empty takes the platform default.
    std::string dataDir;
    /// Process that receives the shared texture handles and whose end takes the worker down.
    std::uint32_t parentPid = 0;
    /// Grace window after the last tab closed, in milliseconds.
    std::uint32_t idleGraceMs = 15000;
    /// DevTools port on the IPv4 loopback interface; 0 reserves one.
    int cdpPort = 0;
    /// Upper bound of frames per second, clamped to 1..240.
    std::uint32_t frameRate = 60;
    std::string locale;
    std::string logLevel = "info";
    bool cdpEnabled = true;
    /// Keep cookies and web storage across worker restarts. Without it the pages live in memory
    /// only, and every worker of the instance starts from an empty directory.
    bool persistProfile = false;
    bool sharedTextures = true;
    bool disableGpu = false;
};

/// Values of the machine the worker runs on. The caller supplies them so that the configuration
/// logic stays free of platform code.
struct WorkerEnvironment {
    std::string defaultDataDir;
    std::string defaultEndpoint;
    std::uint32_t processId = 0;
};

/// Parses the command line with CLI11. Returns std::nullopt when the worker should run with
/// |config|. Any other result is the exit code of the process: 0 after --help or --version
/// printed their text, and 2 with a reason in |errorOut| for a rejected line.
std::optional<int> parseWorkerConfig(int argc, char *argv[], WorkerConfig &config, std::string &errorOut);

/// Validates the configuration and fills in the values it leaves open. Returns false with a
/// reason in |errorOut|.
bool resolveWorkerConfig(WorkerConfig &config, const WorkerEnvironment &environment, std::string &errorOut);

/// Directory of everything this worker keeps on disk. A worker of another instance never writes
/// here.
std::string instanceDirPath(const WorkerConfig &config);

/// Directory of the engine state of this worker, inside instanceDirPath(). The engine keeps a
/// single-instance lock on it, so it is private to one instance.
std::string engineCacheDir(const WorkerConfig &config);

/// File that tells a spawner where this worker listens.
std::string manifestPath(const WorkerConfig &config);

platform::browser::CefHostConfig toCefHostConfig(const WorkerConfig &config);

/// Sets the spdlog level from a name (trace, debug, info, warn, error, off). Returns false and
/// leaves the level unchanged for any other name.
bool applyLogLevel(std::string_view level);

} // namespace castor::browser
