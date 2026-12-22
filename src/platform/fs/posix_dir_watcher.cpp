#include "platform/fs/dir_watcher.h"

namespace castor::fs {

namespace {

class PosixDirWatcher final : public DirWatcher {
public:
    bool start(const std::filesystem::path &rootDir,
               FileChangeCallback,
               std::string *errorOut = nullptr,
               bool = true) override
    {
        m_rootDir = rootDir;
        if (errorOut) {
            *errorOut = "Directory watcher is not implemented on this platform";
        }
        return false;
    }

    void stop() override { m_rootDir.clear(); }
    bool isRunning() const override { return false; }
    const std::filesystem::path &rootDirectory() const override { return m_rootDir; }

private:
    std::filesystem::path m_rootDir;
};

} // namespace

std::unique_ptr<DirWatcher> createDirWatcher(std::uint32_t)
{
    return std::make_unique<PosixDirWatcher>();
}

} // namespace castor::fs
