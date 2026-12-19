#pragma once

#include "platform/process/process_tree.h"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace castor::platform {

#ifdef _WIN32

// Owns a Win32 Job Object configured with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE so closing
// the job handle deterministically terminates every descendant process in the tree.
class WinJobObject final : public ProcessTree {
public:
    WinJobObject();
    ~WinJobObject() override;

    WinJobObject(const WinJobObject &) = delete;
    WinJobObject &operator=(const WinJobObject &) = delete;
    WinJobObject(WinJobObject &&other) noexcept;
    WinJobObject &operator=(WinJobObject &&other) noexcept;

    bool isValid() const noexcept override { return m_job != nullptr; }
    bool create(std::string &errorOut);
    bool assignProcessHandle(HANDLE hProcess, std::string &errorOut);

    // Launches a process suspended, assigns it to this job before any descendant can spawn,
    // and then resumes the primary thread.
    bool spawnProcess(std::wstring &commandLine,
                      const std::wstring &workingDir,
                      const std::vector<wchar_t> &envBlock,
                      bool inheritHandles,
                      STARTUPINFOW &si,
                      PROCESS_INFORMATION &outPi,
                      std::string &errorOut,
                      DWORD extraCreationFlags = 0);

    bool terminate(std::uint32_t exitCode = 1) override;
    void close() override;

    HANDLE nativeHandle() const noexcept { return m_job; }

    static std::uint64_t queryProcessCreationTime(std::uint32_t pid);
    static std::uint64_t queryProcessHandleCreationTime(HANDLE hProcess);

private:
    HANDLE m_job = nullptr;
};

#endif // _WIN32

// Records owned child PIDs and exact creation FILETIMEs on disk (%LOCALAPPDATA%\Castor\
// ownership-<instance>.json) so stale children from an abrupt exit can be cleaned up safely
// on startup without risking PID-reuse kills.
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

} // namespace castor::platform
