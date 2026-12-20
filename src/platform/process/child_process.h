#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace castor::platform {

struct ChildProcessOptions {
    std::string program;
    std::vector<std::string> args;
    std::filesystem::path workingDir;
    bool scrubNoColor = true;
};

struct ChildProcessCallbacks {
    std::function<void(std::string_view chunk)> onStdout;
    std::function<void(std::string_view chunk)> onStderr;
    std::function<void(int exitCode)> onExit;
};

/**
 * Owned child process with redirected stdin/stdout/stderr pipes and
 * deterministic process-tree termination.
 */
class ChildProcess {
public:
    ChildProcess();
    ~ChildProcess();

    ChildProcess(const ChildProcess &) = delete;
    ChildProcess &operator=(const ChildProcess &) = delete;

    bool start(const ChildProcessOptions &options,
               ChildProcessCallbacks callbacks,
               std::string &errorOut);

    bool isRunning() const noexcept;
    std::uint32_t pid() const noexcept;
    bool writeStdin(std::string_view data);
    void closeStdin();

    /**
     * Closes stdin and waits up to @p gracefulWaitMs for a clean exit before
     * terminating the entire process tree. Joins reader threads before return.
     */
    void stop(std::uint32_t gracefulWaitMs = 1200, std::uint32_t killWaitMs = 800);
    void kill();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

/**
 * Locates a local agent CLI binary on PATH or standard user install folders.
 * On Windows, npm `.cmd`/`.bat` shims are statically parsed to launch
 * `node.exe <script.js>` directly without an intermediate `cmd.exe` wrapper.
 */
bool resolveAgentExecutable(std::string_view toolName,
                            std::string &outProgram,
                            std::vector<std::string> &outPrefixArgs);

} // namespace castor::platform
