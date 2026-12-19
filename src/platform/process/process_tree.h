#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace castor::platform {

// Identifies a live OS process unambiguously using PID plus kernel creation timestamp
// to prevent terminating an unrelated process after PID reuse.
struct ProcessIdentity {
    std::uint32_t pid = 0;
    std::uint64_t creationTime = 0;
    std::string label;
};

// Cross-platform handle representing an owned child process tree that terminates
// atomically when torn down or closed.
class ProcessTree {
public:
    virtual ~ProcessTree() = default;

    virtual bool isValid() const noexcept = 0;
    virtual bool terminate(std::uint32_t exitCode = 1) = 0;
    virtual void close() = 0;
};

// Spawns a detached background executable with no console window and its own process group.
bool spawnDetachedProcess(const std::filesystem::path &exePath,
                          const std::vector<std::string> &args,
                          const std::filesystem::path &workDir,
                          std::string &errorOut);

} // namespace castor::platform
