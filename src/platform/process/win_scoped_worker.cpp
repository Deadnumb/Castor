#include "platform/process/process_tree.h"
#include "platform/process/win_job_object.h"
#include "platform/win_utf8.h"

#include <filesystem>
#include <map>
#include <utility>
#include <vector>

namespace castor::platform {

namespace {

std::vector<wchar_t> buildScopedWorkerEnv(const std::string &pipeEndpoint,
                                          const std::string &scopedToken,
                                          const std::string &taskId)
{
    std::map<std::wstring, std::pair<std::wstring, std::wstring>> merged;
    if (LPWCH envStrings = ::GetEnvironmentStringsW()) {
        const wchar_t *p = envStrings;
        while (*p != L'\0') {
            std::wstring entry(p);
            p += entry.size() + 1;
            const std::size_t eq = entry.find(L'=');
            if (eq == std::wstring::npos || eq == 0) {
                continue;
            }
            std::wstring key = entry.substr(0, eq);
            std::wstring val = entry.substr(eq + 1);
            merged[toUpperInvariant(key)] = {std::move(key), std::move(val)};
        }
        ::FreeEnvironmentStringsW(envStrings);
    }

    auto setVar = [&merged](const std::wstring &k, const std::wstring &v) {
        merged[toUpperInvariant(k)] = {k, v};
    };
    setVar(L"CASTOR_IPC_PIPE", utf8ToWide(pipeEndpoint));
    setVar(L"CASTOR_IPC_TOKEN", utf8ToWide(scopedToken));
    setVar(L"CASTOR_TASK_ID", utf8ToWide(taskId));
    setVar(L"CASTOR_ORCH_SCOPED", L"1");

    std::vector<wchar_t> block;
    for (const auto &[_, kv] : merged) {
        block.insert(block.end(), kv.first.begin(), kv.first.end());
        block.push_back(L'=');
        block.insert(block.end(), kv.second.begin(), kv.second.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

class WinScopedChildWorker final : public ScopedChildWorker {
public:
    WinScopedChildWorker(WinJobObject job, HANDLE process, std::uint32_t pid, std::uint64_t created)
        : m_job(std::move(job))
        , m_process(process)
        , m_pid(pid)
        , m_creationTime(created)
    {
    }

    ~WinScopedChildWorker() override { close(); }

    std::uint32_t pid() const noexcept override { return m_pid; }
    std::uint64_t creationTime() const noexcept override { return m_creationTime; }

    std::uint32_t waitForExit() override
    {
        if (!m_process) {
            return 1;
        }
        ::WaitForSingleObject(m_process, INFINITE);
        DWORD exitCode = 1;
        ::GetExitCodeProcess(m_process, &exitCode);
        return static_cast<std::uint32_t>(exitCode);
    }

    void terminate(std::uint32_t exitCode = 1) override
    {
        m_job.terminate(exitCode);
        m_job.close();
    }

    void close() override
    {
        m_job.close();
        if (m_process) {
            ::CloseHandle(m_process);
            m_process = nullptr;
        }
    }

private:
    WinJobObject m_job;
    HANDLE m_process = nullptr;
    std::uint32_t m_pid = 0;
    std::uint64_t m_creationTime = 0;
};

} // namespace

std::unique_ptr<ScopedChildWorker> spawnScopedChildWorker(const ScopedWorkerRequest &req,
                                                          std::string &errorOut)
{
    WinJobObject job;
    std::wstring cmdW = utf8ToWide(req.commandLine);
    std::wstring cwdW;
    if (!req.workingDir.empty()) {
        std::error_code ec;
        const std::filesystem::path p = utf8ToPath(req.workingDir);
        if (std::filesystem::exists(p, ec) && !ec) {
            cwdW = p.wstring();
        }
    }
    const auto envBlock = buildScopedWorkerEnv(req.pipeEndpoint, req.scopedToken, req.taskId);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!job.spawnProcess(cmdW, cwdW, envBlock, false, si, pi, errorOut, CREATE_NO_WINDOW)) {
        return nullptr;
    }
    ::CloseHandle(pi.hThread);
    const std::uint32_t pid = static_cast<std::uint32_t>(pi.dwProcessId);
    const std::uint64_t created = WinJobObject::queryProcessHandleCreationTime(pi.hProcess);
    return std::make_unique<WinScopedChildWorker>(std::move(job), pi.hProcess, pid, created);
}

} // namespace castor::platform
