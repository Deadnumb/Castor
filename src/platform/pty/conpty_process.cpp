#include "platform/pty/conpty_process.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUuid>
#include <algorithm>
#include <cwctype>
#include <map>
#include <string>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

using CreatePseudoConsoleFn = HRESULT(WINAPI *)(COORD, HANDLE, HANDLE, DWORD, HPCON *);
using ResizePseudoConsoleFn = HRESULT(WINAPI *)(HPCON, COORD);
using ReleasePseudoConsoleFn = HRESULT(WINAPI *)(HPCON);
using ClosePseudoConsoleFn = void(WINAPI *)(HPCON);

struct ConPtyApi {
    CreatePseudoConsoleFn create = nullptr;
    ResizePseudoConsoleFn resize = nullptr;
    ReleasePseudoConsoleFn release = nullptr;
    ClosePseudoConsoleFn close = nullptr;
    HMODULE module = nullptr;
    bool bundled = false;
};

QString resolveExecutableDir()
{
    std::vector<wchar_t> buf(MAX_PATH);
    while (true) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            break;
        }
        if (len < buf.size() - 1) {
            const QString exePath = QString::fromWCharArray(buf.data(), static_cast<qsizetype>(len));
            return QFileInfo(exePath).absolutePath();
        }
        buf.resize(buf.size() * 2);
    }
    return QCoreApplication::applicationDirPath();
}

ConPtyApi loadConPtyApi()
{
    ConPtyApi api{};
    const QString exeDir = resolveExecutableDir();
    const QString bundledPath = QDir(exeDir).filePath(QStringLiteral("conpty.dll"));
    if (!exeDir.isEmpty() && QFileInfo::exists(bundledPath)) {
        // Load bundled conpty.dll from the executable directory so OpenConsole.exe resolves alongside it.
        HMODULE mod = LoadLibraryExW(
            reinterpret_cast<LPCWSTR>(bundledPath.utf16()),
            nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!mod) {
            mod = LoadLibraryW(reinterpret_cast<LPCWSTR>(bundledPath.utf16()));
        }
        if (mod) {
            api.create = reinterpret_cast<CreatePseudoConsoleFn>(GetProcAddress(mod, "ConptyCreatePseudoConsole"));
            if (!api.create) {
                api.create = reinterpret_cast<CreatePseudoConsoleFn>(GetProcAddress(mod, "CreatePseudoConsole"));
            }
            api.resize = reinterpret_cast<ResizePseudoConsoleFn>(GetProcAddress(mod, "ConptyResizePseudoConsole"));
            if (!api.resize) {
                api.resize = reinterpret_cast<ResizePseudoConsoleFn>(GetProcAddress(mod, "ResizePseudoConsole"));
            }
            api.release = reinterpret_cast<ReleasePseudoConsoleFn>(GetProcAddress(mod, "ConptyReleasePseudoConsole"));
            if (!api.release) {
                api.release = reinterpret_cast<ReleasePseudoConsoleFn>(GetProcAddress(mod, "ReleasePseudoConsole"));
            }
            api.close = reinterpret_cast<ClosePseudoConsoleFn>(GetProcAddress(mod, "ConptyClosePseudoConsole"));
            if (!api.close) {
                api.close = reinterpret_cast<ClosePseudoConsoleFn>(GetProcAddress(mod, "ClosePseudoConsole"));
            }
            if (api.create && api.resize && api.close) {
                api.module = mod;
                api.bundled = true;
                return api;
            }
            FreeLibrary(mod);
        }
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (k32) {
        api.create = reinterpret_cast<CreatePseudoConsoleFn>(GetProcAddress(k32, "CreatePseudoConsole"));
        api.resize = reinterpret_cast<ResizePseudoConsoleFn>(GetProcAddress(k32, "ResizePseudoConsole"));
        api.release = reinterpret_cast<ReleasePseudoConsoleFn>(GetProcAddress(k32, "ReleasePseudoConsole"));
        api.close = reinterpret_cast<ClosePseudoConsoleFn>(GetProcAddress(k32, "ClosePseudoConsole"));
    }
    return api;
}

QString resolveDefaultShell(const QString &requested)
{
    if (!requested.trimmed().isEmpty()) {
        return requested;
    }
    const QString pwsh = QStandardPaths::findExecutable(QStringLiteral("pwsh"));
    if (!pwsh.isEmpty()) {
        return QStringLiteral("\"%1\" -NoLogo").arg(QDir::toNativeSeparators(pwsh));
    }
    const QString powershell = QStandardPaths::findExecutable(QStringLiteral("powershell"));
    if (!powershell.isEmpty()) {
        return QStringLiteral("\"%1\" -NoLogo").arg(QDir::toNativeSeparators(powershell));
    }
    return QStringLiteral("cmd.exe");
}

std::wstring toUpperInvariant(const std::wstring &s)
{
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        out.push_back(static_cast<wchar_t>(std::towupper(ch)));
    }
    return out;
}

// Build a sorted, case-insensitive deduplicated UTF-16 environment block so child
// processes receive clean terminal hints without mutating Castor's global process env.
std::vector<wchar_t> buildChildEnvironmentBlock(const QMap<QString, QString> &extraEnv)
{
    std::map<std::wstring, std::pair<std::wstring, std::wstring>> merged;

    if (LPWCH envStrings = GetEnvironmentStringsW()) {
        const wchar_t *p = envStrings;
        while (*p != L'\0') {
            std::wstring entry(p);
            p += entry.size() + 1;
            const size_t eq = entry.find(L'=');
            if (eq == std::wstring::npos || eq == 0) {
                continue;
            }
            std::wstring key = entry.substr(0, eq);
            std::wstring val = entry.substr(eq + 1);
            std::wstring upperKey = toUpperInvariant(key);
            merged[std::move(upperKey)] = {std::move(key), std::move(val)};
        }
        FreeEnvironmentStringsW(envStrings);
    }

    auto setVar = [&merged](const std::wstring &k, const std::wstring &v) {
        merged[toUpperInvariant(k)] = {k, v};
    };

    setVar(L"TERM", L"xterm-256color");
    setVar(L"COLORTERM", L"truecolor");
    setVar(L"TERM_PROGRAM", L"Castor");
    setVar(L"FORCE_COLOR", L"1");
    if (merged.find(L"WT_SESSION") == merged.end()) {
        // Advertise modern ConPTY + OSC 10/11 capability to Windows CLI/TUI ecosystems (e.g. Codex, ratatui).
        setVar(L"WT_SESSION", QUuid::createUuid().toString(QUuid::WithoutBraces).toStdWString());
    }

    for (auto it = extraEnv.cbegin(); it != extraEnv.cend(); ++it) {
        if (!it.key().isEmpty()) {
            setVar(it.key().toStdWString(), it.value().toStdWString());
        }
    }

    std::vector<wchar_t> block;
    block.reserve(8192);
    for (const auto &kv : merged) {
        const std::wstring &key = kv.second.first;
        const std::wstring &val = kv.second.second;
        block.insert(block.end(), key.begin(), key.end());
        block.push_back(L'=');
        block.insert(block.end(), val.begin(), val.end());
        block.push_back(L'\0');
    }
    if (block.empty()) {
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

} // namespace
#endif

#ifdef Q_OS_WIN
std::unique_ptr<PtyProcess> createPlatformPty()
{
    return std::make_unique<ConPtyProcess>();
}
#endif

ConPtyProcess::ConPtyProcess() = default;

ConPtyProcess::~ConPtyProcess()
{
    stop();
}

bool ConPtyProcess::start(const QString &command,
                          const QString &workingDir,
                          int cols,
                          int rows,
                          OutputCallback onOutput,
                          ExitCallback onExit,
                          const QMap<QString, QString> &extraEnv)
{
    stop();

#ifdef Q_OS_WIN
    auto api = loadConPtyApi();
    if (!api.create || !api.resize || !api.close) {
        return false;
    }
    m_conptyModule = api.module;
    m_resizeFn = reinterpret_cast<void *>(api.resize);
    m_releaseFn = reinterpret_cast<void *>(api.release);
    m_closeFn = reinterpret_cast<void *>(api.close);
    m_usingBundledConpty = api.bundled;

    m_cols = qMax(2, cols);
    m_rows = qMax(1, rows);
    m_onOutput = std::move(onOutput);
    m_onExit = std::move(onExit);
    m_stopping.store(false, std::memory_order_release);
    m_interruptPending.store(false, std::memory_order_release);

    HANDLE pipeInRead = INVALID_HANDLE_VALUE;
    HANDLE pipeInWrite = INVALID_HANDLE_VALUE;
    HANDLE pipeOutRead = INVALID_HANDLE_VALUE;
    HANDLE pipeOutWrite = INVALID_HANDLE_VALUE;

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;

    if (!CreatePipe(&pipeInRead, &pipeInWrite, &sa, 0) ||
        !CreatePipe(&pipeOutRead, &pipeOutWrite, &sa, 0)) {
        if (pipeInRead != INVALID_HANDLE_VALUE) CloseHandle(pipeInRead);
        if (pipeInWrite != INVALID_HANDLE_VALUE) CloseHandle(pipeInWrite);
        if (pipeOutRead != INVALID_HANDLE_VALUE) CloseHandle(pipeOutRead);
        if (pipeOutWrite != INVALID_HANDLE_VALUE) CloseHandle(pipeOutWrite);
        stop();
        return false;
    }

    COORD size{};
    size.X = static_cast<SHORT>(m_cols);
    size.Y = static_cast<SHORT>(m_rows);

    HPCON hpc = nullptr;
    HRESULT hr = api.create(size, pipeInRead, pipeOutWrite, 0, &hpc);
    CloseHandle(pipeInRead);
    CloseHandle(pipeOutWrite);

    if (FAILED(hr) || !hpc) {
        CloseHandle(pipeInWrite);
        CloseHandle(pipeOutRead);
        stop();
        return false;
    }

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<BYTE> attrBuf(attrSize);
    auto *attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    if (!InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize) ||
        !UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                   hpc, sizeof(HPCON), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(attrList);
        api.close(hpc);
        CloseHandle(pipeInWrite);
        CloseHandle(pipeOutRead);
        stop();
        return false;
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nullptr;
    si.StartupInfo.hStdOutput = nullptr;
    si.StartupInfo.hStdError = nullptr;
    si.lpAttributeList = attrList;

    std::vector<wchar_t> envBlock = buildChildEnvironmentBlock(extraEnv);
    const QString cmdLine = resolveDefaultShell(command);
    std::wstring cmdW = cmdLine.toStdWString();
    std::wstring cwdW;
    LPCWSTR cwdPtr = nullptr;
    if (!workingDir.isEmpty() && QDir(workingDir).exists()) {
        cwdW = QDir::toNativeSeparators(workingDir).toStdWString();
        cwdPtr = cwdW.c_str();
    }

    // Launch suspended so Job Object binds BEFORE any child process can spawn or escape.
    PROCESS_INFORMATION pi{};
    BOOL created = CreateProcessW(
        nullptr,
        cmdW.data(),
        nullptr,
        nullptr,
        FALSE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
        envBlock.data(),
        cwdPtr,
        &si.StartupInfo,
        &pi);

    DeleteProcThreadAttributeList(attrList);

    if (!created) {
        api.close(hpc);
        CloseHandle(pipeInWrite);
        CloseHandle(pipeOutRead);
        return false;
    }

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
        AssignProcessToJobObject(job, pi.hProcess);
    }

    if (ResumeThread(pi.hThread) == static_cast<DWORD>(-1)) {
        if (job) {
            TerminateJobObject(job, 1);
            CloseHandle(job);
        } else {
            TerminateProcess(pi.hProcess, 1);
        }
        api.close(hpc);
        CloseHandle(pipeInWrite);
        CloseHandle(pipeOutRead);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return false;
    }

    m_hpc = hpc;
    m_pipeInWrite = pipeInWrite;
    m_pipeOutRead = pipeOutRead;
    m_process = pi.hProcess;
    m_thread = pi.hThread;
    m_job = job;
    m_running.store(true, std::memory_order_release);

    m_readerThread = std::thread(&ConPtyProcess::readerLoop, this);
    return true;
#else
    Q_UNUSED(command);
    Q_UNUSED(workingDir);
    Q_UNUSED(cols);
    Q_UNUSED(rows);
    Q_UNUSED(onOutput);
    Q_UNUSED(onExit);
    Q_UNUSED(extraEnv);
    return false;
#endif
}

void ConPtyProcess::sendInterrupt()
{
#ifdef Q_OS_WIN
    if (!m_running.load(std::memory_order_acquire)) {
        return;
    }
    m_interruptPending.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_writeMutex);
    HANDLE h = static_cast<HANDLE>(m_pipeInWrite);
    if (h && h != INVALID_HANDLE_VALUE) {
        const char ctrlC = '\x03';
        DWORD written = 0;
        WriteFile(h, &ctrlC, 1, &written, nullptr);
    }
    m_interruptPending.store(false, std::memory_order_release);
#endif
}

void ConPtyProcess::write(const char *data, size_t len)
{
#ifdef Q_OS_WIN
    if (!data || len == 0 || !m_running.load(std::memory_order_acquire)) {
        return;
    }
    if (len == 1 && data[0] == '\x03') {
        sendInterrupt();
        return;
    }
    size_t offset = 0;
    while (offset < len && m_running.load(std::memory_order_acquire)) {
        if (m_interruptPending.load(std::memory_order_acquire)) {
            break;
        }
        std::lock_guard<std::mutex> lock(m_writeMutex);
        HANDLE h = static_cast<HANDLE>(m_pipeInWrite);
        if (!h || h == INVALID_HANDLE_VALUE) {
            return;
        }
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(len - offset, 4096));
        if (!WriteFile(h, data + offset, chunk, &written, nullptr) || written == 0) {
            break;
        }
        offset += written;
    }
#else
    Q_UNUSED(data);
    Q_UNUSED(len);
#endif
}

void ConPtyProcess::resize(int cols, int rows)
{
#ifdef Q_OS_WIN
    cols = qMax(2, cols);
    rows = qMax(1, rows);
    std::lock_guard<std::mutex> lock(m_resizeMutex);
    if (!m_hpc || !m_running.load(std::memory_order_acquire)) {
        return;
    }
    if (cols == m_cols && rows == m_rows) {
        return;
    }
    m_cols = cols;
    m_rows = rows;

    auto resizeFn = reinterpret_cast<ResizePseudoConsoleFn>(m_resizeFn);
    if (resizeFn) {
        COORD sz{static_cast<SHORT>(cols), static_cast<SHORT>(rows)};
        resizeFn(static_cast<HPCON>(m_hpc), sz);
    }
#else
    Q_UNUSED(cols);
    Q_UNUSED(rows);
#endif
}

void ConPtyProcess::readerLoop()
{
#ifdef Q_OS_WIN
    std::vector<char> buf(65536);
    HANDLE hRead = static_cast<HANDLE>(m_pipeOutRead);
    while (true) {
        DWORD bytesRead = 0;
        BOOL ok = ReadFile(hRead, buf.data(), static_cast<DWORD>(buf.size()), &bytesRead, nullptr);
        if (!ok || bytesRead == 0) {
            break;
        }
        if (m_onOutput && !m_stopping.load(std::memory_order_acquire)) {
            m_onOutput(buf.data(), static_cast<size_t>(bytesRead));
        }
    }

    int exitCode = 0;
    if (m_process) {
        WaitForSingleObject(static_cast<HANDLE>(m_process), 500);
        DWORD code = 0;
        if (GetExitCodeProcess(static_cast<HANDLE>(m_process), &code)) {
            exitCode = static_cast<int>(code);
        }
    }
    m_running.store(false, std::memory_order_release);
    if (m_onExit && !m_stopping.load(std::memory_order_acquire)) {
        m_onExit(exitCode);
    }
#endif
}

void ConPtyProcess::stop()
{
#ifdef Q_OS_WIN
    m_stopping.store(true, std::memory_order_release);
    m_running.store(false, std::memory_order_release);

    // 1. Terminate child process tree first so nothing keeps output pipes pinned open.
    if (m_job) {
        TerminateJobObject(static_cast<HANDLE>(m_job), 0);
        CloseHandle(static_cast<HANDLE>(m_job));
        m_job = nullptr;
    } else if (m_process) {
        TerminateProcess(static_cast<HANDLE>(m_process), 0);
    }

    // 2. Close HPCON OUTSIDE m_writeMutex: unblocks any stuck WriteFile with ERROR_BROKEN_PIPE
    //    and closes ConPTY's output write end so readerLoop drains cleanly to EOF.
    HPCON hpcToClose = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_resizeMutex);
        hpcToClose = static_cast<HPCON>(m_hpc);
        m_hpc = nullptr;
    }
    if (hpcToClose) {
        auto releaseFn = reinterpret_cast<ReleasePseudoConsoleFn>(m_releaseFn);
        auto closeFn = reinterpret_cast<ClosePseudoConsoleFn>(m_closeFn);
        if (releaseFn) {
            releaseFn(hpcToClose);
        }
        if (closeFn) {
            closeFn(hpcToClose);
        }
    }

    // 3. Now safe to acquire m_writeMutex and close input pipe without deadlocking.
    {
        std::lock_guard<std::mutex> lock(m_writeMutex);
        if (m_pipeInWrite) {
            CloseHandle(static_cast<HANDLE>(m_pipeInWrite));
            m_pipeInWrite = nullptr;
        }
    }

    // 4. Join reader thread as it finishes draining to EOF.
    if (m_readerThread.joinable()) {
        if (m_pipeOutRead) {
            CancelIoEx(static_cast<HANDLE>(m_pipeOutRead), nullptr);
        }
        m_readerThread.join();
    }

    if (m_pipeOutRead) {
        CloseHandle(static_cast<HANDLE>(m_pipeOutRead));
        m_pipeOutRead = nullptr;
    }
    if (m_thread) {
        CloseHandle(static_cast<HANDLE>(m_thread));
        m_thread = nullptr;
    }
    if (m_process) {
        CloseHandle(static_cast<HANDLE>(m_process));
        m_process = nullptr;
    }
    if (m_conptyModule) {
        FreeLibrary(static_cast<HMODULE>(m_conptyModule));
        m_conptyModule = nullptr;
    }
    m_resizeFn = nullptr;
    m_releaseFn = nullptr;
    m_closeFn = nullptr;
    m_usingBundledConpty = false;
#endif
}
