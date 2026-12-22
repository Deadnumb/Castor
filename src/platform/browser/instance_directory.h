#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace castor::platform::browser {

/// Directory of one worker instance inside the data directory, with the hold that keeps it
/// private to one worker at a time. The hold is not a file: it ends by itself when the process
/// dies, so a worker that was killed leaves nothing behind that the next one has to release.
class InstanceDirectory {
public:
    InstanceDirectory() = default;
    ~InstanceDirectory();

    InstanceDirectory(const InstanceDirectory &) = delete;
    InstanceDirectory &operator=(const InstanceDirectory &) = delete;

    /// Creates |dir| and takes the hold on it. Returns false with a reason in |errorOut| while
    /// another process of this session holds it.
    bool open(const std::filesystem::path &dir, std::string &errorOut);

    /// Removes everything inside the directory. An entry that stays open in another process is
    /// left behind instead of ending the removal, as it would in std::filesystem::remove_all; a
    /// directory that keeps an entry stays as well. Returns how many entries stayed.
    std::size_t clear() const;

    /// Ends the hold. The directory goes with it once clear() left it empty.
    void close() noexcept;

private:
    /// Hold of the operating system on the directory; 0 while nothing is held.
    std::uint64_t m_handle = 0;
    std::filesystem::path m_dir;
};

} // namespace castor::platform::browser
