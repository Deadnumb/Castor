#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace castor::fs {

enum class ChangeKind {
    Added,
    Modified,
    Removed,
    Renamed,
};

struct FileChangeEvent {
    std::filesystem::path path;
    ChangeKind kind = ChangeKind::Modified;
};

using FileChangeCallback = std::function<void(const std::vector<FileChangeEvent> &)>;
using WatcherErrorCallback = std::function<void(const std::string &)>;

/**
 * Asynchronous directory watcher emitting debounced file change batches.
 * Callbacks run on the watcher's background thread.
 */
class DirWatcher {
public:
    virtual ~DirWatcher() = default;

    virtual bool start(const std::filesystem::path &rootDir,
                       FileChangeCallback callback,
                       std::string *errorOut = nullptr,
                       bool recursive = true) = 0;

    virtual void setErrorCallback(WatcherErrorCallback callback) { (void)callback; }
    virtual void stop() = 0;
    virtual bool isRunning() const = 0;
    virtual const std::filesystem::path &rootDirectory() const = 0;
};

std::unique_ptr<DirWatcher> createDirWatcher(std::uint32_t debounceMs = 80);

} // namespace castor::fs
