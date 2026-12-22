#include "browser/worker_app.h"
#include "platform/browser/cef_host.h"
#include "platform/process/process_info.h"

#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <string>
#include <utility>

namespace {

void initLogger()
{
    auto logger = spdlog::stderr_color_mt("castor-browser-worker");
    logger->set_pattern("[%H:%M:%S.%e] [%^%l%$] %v");
    logger->flush_on(spdlog::level::info);
    spdlog::set_default_logger(std::move(logger));
}

} // namespace

int main(int argc, char *argv[])
{
    // The engine starts its renderer and GPU processes as copies of this executable. They do
    // their work inside this call and never return from it.
    if (castor::platform::browser::runCefSubprocessIfRequested(argc, argv) >= 0) {
        return 0;
    }
    initLogger();

    castor::browser::WorkerConfig config;
    std::string error;
    // --help and --version print and end the process; a rejected line is an error.
    const auto exitCode = castor::browser::parseWorkerConfig(argc, argv, config, error);
    if (exitCode) {
        if (!error.empty()) {
            spdlog::error("{}", error);
        }
        return *exitCode;
    }
    if (!castor::browser::applyLogLevel(config.logLevel)) {
        spdlog::error("unknown log level '{}'", config.logLevel);
        return 2;
    }

    castor::browser::WorkerApplication application(std::move(config));
    castor::platform::installTerminationHandler(castor::browser::requestWorkerExit);
    if (!application.prepare(error)) {
        spdlog::error("{}", error);
        return 2;
    }
    return application.run();
}
