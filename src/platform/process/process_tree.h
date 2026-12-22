#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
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

// Records owned child PIDs and exact kernel creation timestamps on disk
// (ownership-<instance>.json) so stale children from an abrupt exit can be
// cleaned up safely on startup without risking PID-reuse kills.
class OwnershipJournal {
public:
    OwnershipJournal(std::filesystem::path dataDir, std::string_view instanceName);

    const std::filesystem::path &path() const noexcept { return m_path; }

    bool record(std::uint32_t pid, std::uint64_t creationTime, std::string label = {});
    bool remove(std::uint32_t pid);
    std::vector<ProcessIdentity> entries() const;

    // Terminates only recorded processes whose live kernel creation time matches exactly.
    std::size_t cleanupStaleProcesses();

private:
    std::vector<ProcessIdentity> loadUnlocked() const;
    bool saveUnlocked(const std::vector<ProcessIdentity> &list) const;

    std::filesystem::path m_path;
    mutable std::mutex m_mutex;
};

struct ScopedWorkerRequest {
    std::string commandLine;
    std::string workingDir;
    std::string pipeEndpoint;
    std::string scopedToken;
    std::string taskId;
};

// Owns a scoped orchestration child worker process bound to an OS job/process-group.
class ScopedChildWorker {
public:
    virtual ~ScopedChildWorker() = default;

    virtual std::uint32_t pid() const noexcept = 0;
    virtual std::uint64_t creationTime() const noexcept = 0;
    virtual std::uint32_t waitForExit() = 0;
    virtual void terminate(std::uint32_t exitCode = 1) = 0;
    virtual void close() = 0;
};

// Spawns a scoped child worker with isolated orchestration environment variables.
std::unique_ptr<ScopedChildWorker> spawnScopedChildWorker(const ScopedWorkerRequest &req,
                                                          std::string &errorOut);

// Spawns a detached background executable with no console window and its own process group.
bool spawnDetachedProcess(const std::filesystem::path &exePath,
                          const std::vector<std::string> &args,
                          const std::filesystem::path &workDir,
                          std::string &errorOut);

} // namespace castor::platform
