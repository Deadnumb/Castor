#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace castor::platform {

// Qt-free platform-neutral raw pseudo-terminal interface used by headless runtime sessions.
class RawPty {
public:
    using OutputCallback = std::function<void(const std::uint8_t *data, std::size_t len)>;
    using ExitCallback = std::function<void(int exitCode)>;
    using EnvList = std::vector<std::pair<std::string, std::string>>;

    virtual ~RawPty() = default;

    virtual bool start(const std::string &command,
                       const std::string &workingDir,
                       int cols,
                       int rows,
                       OutputCallback onOutput,
                       ExitCallback onExit,
                       std::string &errorOut,
                       const EnvList &extraEnv = {}) = 0;

    virtual std::size_t write(const std::uint8_t *data, std::size_t len) = 0;
    virtual void sendInterrupt() = 0;
    virtual void resize(int cols, int rows) = 0;
    virtual void stop() = 0;

    virtual bool isRunning() const noexcept = 0;
    virtual std::uint32_t processId() const noexcept = 0;
    virtual std::uint64_t processCreationTime() const noexcept = 0;
};

std::unique_ptr<RawPty> createRawPty();

// Returns false on backends (e.g. ConPTY) that own their active screen without scrollback,
// so terminal resize should keep the top edge aligned with the PTY.
bool ptyPullScrollbackOnResize() noexcept;

} // namespace castor::platform
