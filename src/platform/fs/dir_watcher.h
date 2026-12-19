#pragma once

#include <filesystem>
#include <functional>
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

/**
 * Asynchronous recursive directory watcher emitting debounced file change batches.
 * Callbacks run on the watcher's background thread and must not call stop() synchronously.
 */
class DirWatcher {
public:
    virtual ~DirWatcher() = default;

    virtual bool start(const std::filesystem::path &rootDir,
                       FileChangeCallback callback,
                       std::string *errorOut = nullptr) = 0;

    virtual void stop() = 0;
    virtual bool isRunning() const = 0;
    virtual const std::filesystem::path &rootDirectory() const = 0;
};

} // namespace castor::fs
