#include "platform/process/win_job_object.h"

#include "core/storage/async_writer.h"
#include "core/storage/runtime_store.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <system_error>

namespace castor::platform {

namespace {

#ifdef _WIN32
std::string formatOsError(DWORD code)
{
    char *buf = nullptr;
    const DWORD len = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<LPSTR>(&buf), 0, nullptr);
    std::string out = "Win32 error " + std::to_string(code);
    if (len > 0 && buf) {
        std::string msg(buf, len);
        while (!msg.empty() && (msg.back() == '\r' || msg.back() == '\n' || msg.back() == ' ')) {
            msg.pop_back();
        }
        if (!msg.empty()) {
            out += ": " + msg;
        }
        LocalFree(buf);
    }
    return out;
}

std::uint64_t filetimeToU64(const FILETIME &ft) noexcept
{
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) |
           static_cast<std::uint64_t>(ft.dwLowDateTime);
}
#endif

} // namespace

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
        errorOut = "CreateJobObjectW failed: " + formatOsError(GetLastError());
        return false;
    }

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
        const DWORD err = GetLastError();
        CloseHandle(job);
        errorOut = "SetInformationJobObject failed: " + formatOsError(err);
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
        errorOut = "AssignProcessToJobObject failed: " + formatOsError(GetLastError());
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
        errorOut = "CreateProcessW failed: " + formatOsError(GetLastError());
        return false;
    }

    if (!AssignProcessToJobObject(m_job, outPi.hProcess)) {
        const DWORD err = GetLastError();
        TerminateProcess(outPi.hProcess, 1);
        CloseHandle(outPi.hThread);
        CloseHandle(outPi.hProcess);
        outPi = {};
        errorOut = "AssignProcessToJobObject failed: " + formatOsError(err);
        return false;
    }

    if (ResumeThread(outPi.hThread) == static_cast<DWORD>(-1)) {
        const DWORD err = GetLastError();
        TerminateProcess(outPi.hProcess, 1);
        CloseHandle(outPi.hThread);
        CloseHandle(outPi.hProcess);
        outPi = {};
        errorOut = "ResumeThread failed: " + formatOsError(err);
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
    const nlohmann::json doc = nlohmann::json::parse(ss.str(), nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) {
        return out;
    }
    for (const auto &item : doc) {
        if (!item.is_object()) continue;
        ProcessIdentity id;
        id.pid = item.value("pid", 0u);
        id.creationTime = item.value("creationTime", static_cast<std::uint64_t>(0));
        id.label = item.value("label", std::string());
        if (id.pid != 0 && id.creationTime != 0) {
            out.push_back(std::move(id));
        }
    }
    return out;
}

bool OwnershipJournal::saveUnlocked(const std::vector<ProcessIdentity> &list) const
{
    nlohmann::json doc = nlohmann::json::array();
    for (const auto &id : list) {
        doc.push_back({
            {"pid", id.pid},
            {"creationTime", id.creationTime},
            {"label", id.label},
        });
    }
    const std::string bytes = doc.dump(2);
    std::string err;
    return castor::core::AsyncFileWriter::writeFileAtomic(
        m_path,
        reinterpret_cast<const std::uint8_t *>(bytes.data()),
        bytes.size(),
        0,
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
