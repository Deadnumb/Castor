#pragma once

#include <cstdint>
#include <string>

namespace castor::platform::browser {

/// Watch on the lifetime of the process that spawned the worker. The watch pins that process in
/// the operating system, so its answer stays correct after the process identifier would be
/// eligible for reuse.
class ParentProcessWatch {
public:
    ParentProcessWatch() = default;
    ~ParentProcessWatch();

    ParentProcessWatch(const ParentProcessWatch &) = delete;
    ParentProcessWatch &operator=(const ParentProcessWatch &) = delete;

    /// Starts watching |pid|. Returns false with a reason in |errorOut|; the watched process then
    /// counts as alive for as long as the watch lives.
    bool open(std::uint32_t pid, std::string &errorOut);

    /// True once the watched process terminated.
    bool hasExited() const noexcept;

    void close() noexcept;

private:
    /// Platform handle of the watched process; 0 while nothing is watched.
    std::uint64_t m_handle = 0;
};

} // namespace castor::platform::browser
