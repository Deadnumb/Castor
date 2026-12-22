#include "browser/worker_config.h"
#include "browser/cdp_endpoint.h"
#include "browser/worker_wire.h"
#include "core/protocol/protocol_v2.h"

#include <CLI/CLI.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <optional>

namespace castor::browser {
namespace {

constexpr std::size_t kMaxInstanceNameLength = 64;
constexpr std::uint32_t kMaxFrameRate = 240;
constexpr int kMaxPort = 65535;

/// True for a name that is safe inside a pipe name and a file name.
bool instanceNameAllowed(std::string_view name)
{
    if (name.empty() || name.size() > kMaxInstanceNameLength) {
        return false;
    }
    for (const char ch : name) {
        const bool allowed = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                             (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-';
        if (!allowed) {
            return false;
        }
    }
    // A name made of dots would address the directory itself instead of a child.
    return name.find_first_not_of('.') != std::string_view::npos;
}

} // namespace

std::optional<int> parseWorkerConfig(int argc, char *argv[], WorkerConfig &config, std::string &errorOut)
{
    errorOut.clear();
    bool noCdp = false;
    bool noSharedTextures = false;

    CLI::App cli{"Castor browser worker", "castor-browser-worker"};
    cli.set_help_flag("-h,--help", "Print the options and exit");
    cli.set_version_flag("--version",
                         "castor-browser-worker, browser contract " + std::to_string(kContractVersion) +
                             ", Castor Protocol v" +
                             std::to_string(castor::protocol::kProtocolVersion));
    cli.add_option("--instance", config.instance, "Worker instance name")->capture_default_str();
    cli.add_option("--endpoint", config.endpoint, "Control-channel endpoint override");
    cli.add_option("--data-dir", config.dataDir, "Directory of the manifest and the engine state");
    cli.add_option("--parent-pid", config.parentPid,
                   "Process that receives shared texture handles and whose end stops the worker")
        ->capture_default_str();
    cli.add_option("--idle-grace-ms", config.idleGraceMs,
                   "Time the worker stays alive without an open tab, in milliseconds")
        ->capture_default_str();
    cli.add_option("--cdp-port", config.cdpPort, "DevTools port on 127.0.0.1; 0 reserves one")
        ->capture_default_str();
    cli.add_option("--frame-rate", config.frameRate, "Upper bound of frames per second, 1..240")
        ->capture_default_str();
    cli.add_option("--locale", config.locale, "ICU locale of the engine, such as en-US");
    cli.add_option("--log-level", config.logLevel, "trace, debug, info, warn, error, or off")
        ->capture_default_str();
    cli.add_flag("--no-cdp", noCdp, "Switch the DevTools endpoint off");
    cli.add_flag("--persist-profile", config.persistProfile,
                 "Keep cookies and web storage across worker restarts; default keeps them in memory");
    cli.add_flag("--no-shared-textures", noSharedTextures, "Deliver every frame through CPU memory");
    cli.add_flag("--disable-gpu", config.disableGpu, "Force software compositing");

    try {
        cli.parse(argc, argv);
    } catch (const CLI::CallForHelp &e) {
        return cli.exit(e);
    } catch (const CLI::CallForVersion &e) {
        return cli.exit(e);
    } catch (const CLI::ParseError &e) {
        errorOut = std::string("invalid arguments: ") + e.what();
        return 2;
    }

    config.cdpEnabled = !noCdp;
    config.sharedTextures = !noSharedTextures;
    return std::nullopt;
}

bool resolveWorkerConfig(WorkerConfig &config, const WorkerEnvironment &environment,
                         std::string &errorOut)
{
    errorOut.clear();
    if (!instanceNameAllowed(config.instance)) {
        errorOut = "the instance name must be 1 to " + std::to_string(kMaxInstanceNameLength) +
                   " characters from letters, digits, '.', '_', and '-', and not only dots";
        return false;
    }
    if (config.idleGraceMs == 0) {
        // Without a window the worker leaves as soon as it goes idle, which already happens
        // between its startup and the first CreateTabRequest of the shell.
        errorOut = "the idle grace window must be longer than 0 milliseconds";
        return false;
    }
    if (config.endpoint.empty()) {
        config.endpoint = environment.defaultEndpoint;
    }
    if (config.endpoint.empty()) {
        errorOut = "the worker has no control-channel endpoint";
        return false;
    }
    if (config.dataDir.empty()) {
        config.dataDir = environment.defaultDataDir;
    }
    if (config.dataDir.empty()) {
        errorOut = "the worker has no data directory";
        return false;
    }
    if (config.cdpPort < 0 || config.cdpPort > kMaxPort) {
        errorOut = "the DevTools port must be between 0 and " + std::to_string(kMaxPort);
        return false;
    }
    if (config.cdpEnabled && config.cdpPort == 0) {
        config.cdpPort = reserveLoopbackPort(errorOut);
        if (config.cdpPort == 0) {
            return false;
        }
    }
    if (!config.cdpEnabled) {
        config.cdpPort = 0;
    }
    config.frameRate = std::clamp(config.frameRate, 1u, kMaxFrameRate);
    return true;
}

std::string instanceDirPath(const WorkerConfig &config)
{
    return config.dataDir + "/browser-worker-" + config.instance;
}

std::string engineCacheDir(const WorkerConfig &config)
{
    return instanceDirPath(config) + "/engine";
}

std::string manifestPath(const WorkerConfig &config)
{
    return config.dataDir + "/browser-worker-" + config.instance + ".json";
}

platform::browser::CefHostConfig toCefHostConfig(const WorkerConfig &config)
{
    platform::browser::CefHostConfig engine;
    engine.rootCacheDir = engineCacheDir(config);
    engine.persistentProfile = config.persistProfile;
    engine.logFile = engine.rootCacheDir + "/engine.log";
    engine.locale = config.locale;
    engine.remoteDebuggingPort = config.cdpEnabled ? static_cast<std::uint16_t>(config.cdpPort) : 0;
    engine.frameRate = config.frameRate;
    engine.sharedTextures = config.sharedTextures;
    engine.disableGpu = config.disableGpu;
    return engine;
}

bool applyLogLevel(std::string_view level)
{
    static constexpr std::array<std::pair<std::string_view, spdlog::level::level_enum>, 6> kLevels{{
        {"trace", spdlog::level::trace},
        {"debug", spdlog::level::debug},
        {"info", spdlog::level::info},
        {"warn", spdlog::level::warn},
        {"error", spdlog::level::err},
        {"off", spdlog::level::off},
    }};
    for (const auto &[name, value] : kLevels) {
        if (level == name) {
            spdlog::set_level(value);
            return true;
        }
    }
    return false;
}

} // namespace castor::browser
