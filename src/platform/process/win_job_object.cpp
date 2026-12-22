#include "platform/process/win_job_object.h"

#include "core/json/json_value.h"
#include "core/storage/runtime_store.h"
#include "platform/fs/atomic_file.h"
#include "platform/win_utf8.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <system_error>

#ifndef _WIN32
#include <cerrno>
#include <cstring>
#include <unistd.h>
#endif

namespace castor::platform {

namespace {

#ifdef _WIN32
std::uint64_t filetimeToU64(const FILETIME &ft) noexcept
{
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) |
           static_cast<std::uint64_t>(ft.dwLowDateTime);
}

std::wstring quoteWin32Arg(std::wstring_view arg)
{
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring_view::npos) {
        return std::wstring(arg);
    }
    std::wstring out;
    out.push_back(L'"');
    std::size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            out.push_back(ch);
            backslashes = 0;
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}
#endif

} // namespace

bool spawnDetachedProcess(const std::filesystem::path &exePath,
                          const std::vector<std::string> &args,
                          const std::filesystem::path &workDir,
                          std::string &errorOut)
{
    errorOut.clear();
    if (exePath.empty()) {
        errorOut = "Executable path is empty";
        return false;
    }

#ifdef _WIN32
    const std::wstring exeW = exePath.wstring();
    std::wstring cmdLine = quoteWin32Arg(exeW);
    for (const std::string &arg : args) {
        cmdLine.push_back(L' ');
        cmdLine += quoteWin32Arg(utf8ToWide(arg));
    }

    std::wstring cwdW;
    LPCWSTR cwdPtr = nullptr;
    if (!workDir.empty()) {
        cwdW = workDir.wstring();
        cwdPtr = cwdW.c_str();
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exeW.c_str(),
                        cmdLine.data(),
                        nullptr,
                        nullptr,
                        FALSE,
                        DETACHED_PROCESS | CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
                        nullptr,
                        cwdPtr,
                        &si,
                        &pi)) {
        errorOut = "CreateProcessW failed: " + formatWin32Error(GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    const pid_t pid = ::fork();
    if (pid < 0) {
        errorOut = std::string("fork failed: ") + std::strerror(errno);
        return false;
    }
    if (pid == 0) {
        ::setsid();
        if (!workDir.empty()) {
            (void)::chdir(workDir.c_str());
        }
        std::string exeStr = exePath.string();
        std::vector<std::string> ownedArgs;
        ownedArgs.reserve(args.size() + 1);
        ownedArgs.push_back(exeStr);
        for (const auto &a : args) {
            ownedArgs.push_back(a);
        }
        std::vector<char *> argv;
        argv.reserve(ownedArgs.size() + 1);
        for (auto &s : ownedArgs) {
            argv.push_back(s.data());
        }
        argv.push_back(nullptr);
        ::execv(exeStr.c_str(), argv.data());
        ::_exit(127);
    }
    return true;
#endif
}

#ifdef _WIN32

WinJobObject::WinJobObject() = default;

WinJobObject::~WinJobObject()
{
    close();
}

WinJobObject::WinJobObject(WinJobObject &&other) noexcept
    : m_job(other.m_job)
{
    other.m_job = nullptr;
}

WinJobObject &WinJobObject::operator=(WinJobObject &&other) noexcept
{
    if (this != &other) {
        close();
        m_job = other.m_job;
        other.m_job = nullptr;
    }
    return *this;
}

bool WinJobObject::create(std::string &errorOut)
{
    errorOut.clear();
    close();

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) {
        errorOut = "CreateJobObjectW failed: " + formatWin32Error(GetLastError());
        return false;
    }

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
        const DWORD err = GetLastError();
        CloseHandle(job);
        errorOut = "SetInformationJobObject failed: " + formatWin32Error(err);
        return false;
    }

    m_job = job;
    return true;
}

bool WinJobObject::assignProcessHandle(HANDLE hProcess, std::string &errorOut)
{
    errorOut.clear();
    if (!m_job) {
        if (!create(errorOut)) {
            return false;
        }
    }
    if (!AssignProcessToJobObject(m_job, hProcess)) {
        errorOut = "AssignProcessToJobObject failed: " + formatWin32Error(GetLastError());
        return false;
    }
    return true;
}

bool WinJobObject::spawnProcess(std::wstring &commandLine,
                                const std::wstring &workingDir,
                                const std::vector<wchar_t> &envBlock,
                                bool inheritHandles,
                                STARTUPINFOW &si,
                                PROCESS_INFORMATION &outPi,
                                std::string &errorOut,
                                DWORD extraCreationFlags)
{
    errorOut.clear();
    outPi = {};

    if (!m_job && !create(errorOut)) {
        return false;
    }

    DWORD flags = CREATE_SUSPENDED | extraCreationFlags;
    LPVOID envPtr = nullptr;
    if (!envBlock.empty()) {
        flags |= CREATE_UNICODE_ENVIRONMENT;
        envPtr = const_cast<wchar_t *>(envBlock.data());
    }

    const LPCWSTR cwdPtr = workingDir.empty() ? nullptr : workingDir.c_str();
    const BOOL created = CreateProcessW(
        nullptr,
        commandLine.data(),
        nullptr,
        nullptr,
        inheritHandles ? TRUE : FALSE,
        flags,
        envPtr,
        cwdPtr,
        &si,
        &outPi);
    if (!created) {
        errorOut = "CreateProcessW failed: " + formatWin32Error(GetLastError());
        return false;
    }

    if (!AssignProcessToJobObject(m_job, outPi.hProcess)) {
        const DWORD err = GetLastError();
        TerminateProcess(outPi.hProcess, 1);
        CloseHandle(outPi.hThread);
        CloseHandle(outPi.hProcess);
        outPi = {};
        errorOut = "AssignProcessToJobObject failed: " + formatWin32Error(err);
        return false;
    }

    if (ResumeThread(outPi.hThread) == static_cast<DWORD>(-1)) {
        const DWORD err = GetLastError();
        TerminateProcess(outPi.hProcess, 1);
        CloseHandle(outPi.hThread);
        CloseHandle(outPi.hProcess);
        outPi = {};
        errorOut = "ResumeThread failed: " + formatWin32Error(err);
        return false;
    }

    return true;
}

bool WinJobObject::terminate(std::uint32_t exitCode)
{
    if (!m_job) return false;
    return TerminateJobObject(m_job, static_cast<UINT>(exitCode)) != FALSE;
}

void WinJobObject::close()
{
    if (m_job) {
        CloseHandle(m_job);
        m_job = nullptr;
    }
}

std::uint64_t WinJobObject::queryProcessHandleCreationTime(HANDLE hProcess)
{
    if (!hProcess || hProcess == INVALID_HANDLE_VALUE) return 0;
    FILETIME createTime{};
    FILETIME exitTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    if (!GetProcessTimes(hProcess, &createTime, &exitTime, &kernelTime, &userTime)) {
        return 0;
    }
    return filetimeToU64(createTime);
}

std::uint64_t WinJobObject::queryProcessCreationTime(std::uint32_t pid)
{
    if (pid == 0) return 0;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!h) return 0;
    const std::uint64_t ft = queryProcessHandleCreationTime(h);
    CloseHandle(h);
    return ft;
}

#endif // _WIN32

OwnershipJournal::OwnershipJournal(std::filesystem::path dataDir, std::string_view instanceName)
{
    const std::string key = castor::core::RuntimeStore::sanitizeKey(instanceName, "default");
    m_path = std::move(dataDir) / ("ownership-" + key + ".json");
}

std::vector<ProcessIdentity> OwnershipJournal::loadUnlocked() const
{
    std::vector<ProcessIdentity> out;
    std::error_code ec;
    if (!std::filesystem::exists(m_path, ec) || ec) {
        return out;
    }
    std::ifstream in(m_path, std::ios::binary);
    if (!in.is_open()) return out;
    std::ostringstream ss;
    ss << in.rdbuf();
    const auto parsed = castor::json::parseJson(ss.str());
    if (!parsed.ok || !parsed.value.isArray()) {
        return out;
    }
    for (const auto &item : parsed.value.asArray()) {
        if (!item.isObject()) continue;
        ProcessIdentity id;
        id.pid = static_cast<std::uint32_t>(item.getUInt64("pid", 0));
        id.creationTime = item.getUInt64("creationTime", 0);
        id.label = item.getString("label");
        if (id.pid != 0 && id.creationTime != 0) {
            out.push_back(std::move(id));
        }
    }
    return out;
}

bool OwnershipJournal::saveUnlocked(const std::vector<ProcessIdentity> &list) const
{
    auto doc = castor::json::JsonValue::array();
    for (const auto &id : list) {
        doc.append(castor::json::JsonValue::object({
            {"pid", id.pid},
            {"creationTime", id.creationTime},
            {"label", id.label},
        }));
    }
    const std::string bytes = doc.dump(true);
    std::string err;
    return castor::platform::writeFileAtomic(
        m_path,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(bytes.data()),
                                      bytes.size()),
        err);
}

bool OwnershipJournal::record(std::uint32_t pid, std::uint64_t creationTime, std::string label)
{
    if (pid == 0 || creationTime == 0) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto list = loadUnlocked();
    auto it = std::find_if(list.begin(), list.end(), [pid](const ProcessIdentity &e) {
        return e.pid == pid;
    });
    if (it != list.end()) {
        it->creationTime = creationTime;
        it->label = std::move(label);
    } else {
        list.push_back(ProcessIdentity{pid, creationTime, std::move(label)});
    }
    return saveUnlocked(list);
}

bool OwnershipJournal::remove(std::uint32_t pid)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto list = loadUnlocked();
    const auto oldSize = list.size();
    list.erase(std::remove_if(list.begin(), list.end(), [pid](const ProcessIdentity &e) {
        return e.pid == pid;
    }), list.end());
    if (list.size() == oldSize) {
        return true;
    }
    return saveUnlocked(list);
}

std::vector<ProcessIdentity> OwnershipJournal::entries() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return loadUnlocked();
}

std::size_t OwnershipJournal::cleanupStaleProcesses()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto list = loadUnlocked();
    std::size_t killed = 0;

#ifdef _WIN32
    for (const auto &entry : list) {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE,
                               FALSE,
                               static_cast<DWORD>(entry.pid));
        if (!h) {
            continue;
        }
        const std::uint64_t liveCreation = WinJobObject::queryProcessHandleCreationTime(h);
        if (liveCreation != 0 && liveCreation == entry.creationTime) {
            if (TerminateProcess(h, 1)) {
                WaitForSingleObject(h, 1000);
                ++killed;
            }
        }
        CloseHandle(h);
    }
#endif

    saveUnlocked({});
    return killed;
}

} // namespace castor::platform
