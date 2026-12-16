#include "conpty_process.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

using CreatePseudoConsoleFn = HRESULT(WINAPI *)(COORD, HANDLE, HANDLE, DWORD, HPCON *);
using ResizePseudoConsoleFn = HRESULT(WINAPI *)(HPCON, COORD);
using ClosePseudoConsoleFn = void(WINAPI *)(HPCON);

struct ConPtyApi {
    CreatePseudoConsoleFn create = nullptr;
    ResizePseudoConsoleFn resize = nullptr;
    ClosePseudoConsoleFn close = nullptr;
    HMODULE module = nullptr;
};

ConPtyApi loadConPtyApi()
{
    ConPtyApi api{};
    // Prefer bundled conpty.dll alongside exe if present (newer OpenConsole), else kernel32.dll
    const QString bundledPath = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("conpty.dll"));
    if (QFileInfo::exists(bundledPath)) {
        HMODULE mod = LoadLibraryW(reinterpret_cast<LPCWSTR>(bundledPath.utf16()));
        if (mod) {
            api.create = reinterpret_cast<CreatePseudoConsoleFn>(GetProcAddress(mod, "CreatePseudoConsole"));
            api.resize = reinterpret_cast<ResizePseudoConsoleFn>(GetProcAddress(mod, "ResizePseudoConsole"));
            api.close = reinterpret_cast<ClosePseudoConsoleFn>(GetProcAddress(mod, "ClosePseudoConsole"));
            if (api.create && api.resize && api.close) {
                api.module = mod;
                return api;
            }
            FreeLibrary(mod);
        }
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (k32) {
        api.create = reinterpret_cast<CreatePseudoConsoleFn>(GetProcAddress(k32, "CreatePseudoConsole"));
        api.resize = reinterpret_cast<ResizePseudoConsoleFn>(GetProcAddress(k32, "ResizePseudoConsole"));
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

} // namespace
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
                          ExitCallback onExit)
{
    stop();

#ifdef Q_OS_WIN
    auto api = loadConPtyApi();
    if (!api.create || !api.resize || !api.close) {
        return false;
    }
    m_conptyModule = api.module;

    m_cols = qMax(2, cols);
    m_rows = qMax(1, rows);
    m_onOutput = std::move(onOutput);
    m_onExit = std::move(onExit);
    m_stopping.store(false, std::memory_order_release);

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
        return false;
    }

    COORD size{};
    size.X = static_cast<SHORT>(m_cols);
    size.Y = static_cast<SHORT>(m_rows);

    HPCON hpc = nullptr;
    HRESULT hr = api.create(size, pipeInRead, pipeOutWrite, 0, &hpc);
    // ConPTY duplicates the pipe ends it uses; close our copies of the child ends
    CloseHandle(pipeInRead);
    CloseHandle(pipeOutWrite);

    if (FAILED(hr) || !hpc) {
        CloseHandle(pipeInWrite);
        CloseHandle(pipeOutRead);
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
        return false;
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nullptr;
    si.StartupInfo.hStdOutput = nullptr;
    si.StartupInfo.hStdError = nullptr;
    si.lpAttributeList = attrList;

    // Ensure Ctrl+C (SIGINT / CTRL_C_EVENT) is enabled even if parent launched us with CREATE_NEW_PROCESS_GROUP
    SetConsoleCtrlHandler(nullptr, FALSE);

    // Set terminal environment hints cleanly for modern CLI agents (claude, codex, pwsh, git)
    SetEnvironmentVariableW(L"TERM", L"xterm-256color");
    SetEnvironmentVariableW(L"COLORTERM", L"truecolor");
    SetEnvironmentVariableW(L"TERM_PROGRAM", L"Castor");
    SetEnvironmentVariableW(L"FORCE_COLOR", L"1");

    const QString cmdLine = resolveDefaultShell(command);
    std::wstring cmdW = cmdLine.toStdWString();
    std::wstring cwdW;
    LPCWSTR cwdPtr = nullptr;
    if (!workingDir.isEmpty() && QDir(workingDir).exists()) {
        cwdW = QDir::toNativeSeparators(workingDir).toStdWString();
        cwdPtr = cwdW.c_str();
    }

    PROCESS_INFORMATION pi{};
    BOOL created = CreateProcessW(
        nullptr,
        cmdW.data(),
        nullptr,
        nullptr,
        FALSE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
        nullptr,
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

    // Attach child tree to Job Object so closing tab or Castor kills all child agents cleanly
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
        AssignProcessToJobObject(job, pi.hProcess);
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
    return false;
#endif
}

void ConPtyProcess::write(const char *data, size_t len)
{
#ifdef Q_OS_WIN
    if (!data || len == 0 || !m_running.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_writeMutex);
    HANDLE h = static_cast<HANDLE>(m_pipeInWrite);
    if (!h || h == INVALID_HANDLE_VALUE) {
        return;
    }
    size_t offset = 0;
    while (offset < len) {
        DWORD written = 0;
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(len - offset, 16384));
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

    HMODULE mod = m_conptyModule ? static_cast<HMODULE>(m_conptyModule) : GetModuleHandleW(L"kernel32.dll");
    auto resizeFn = reinterpret_cast<ResizePseudoConsoleFn>(GetProcAddress(mod, "ResizePseudoConsole"));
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
    while (!m_stopping.load(std::memory_order_acquire)) {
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

    // 1. Close Job Object first to cleanly terminate child process tree
    if (m_job) {
        CloseHandle(static_cast<HANDLE>(m_job));
        m_job = nullptr;
    }

    // 2. Close input pipe
    {
        std::lock_guard<std::mutex> lock(m_writeMutex);
        if (m_pipeInWrite) {
            CloseHandle(static_cast<HANDLE>(m_pipeInWrite));
            m_pipeInWrite = nullptr;
        }
    }

    // 3. Cancel blocked ReadFile on reader thread and close ConPTY safely
    if (m_pipeOutRead) {
        CancelIoEx(static_cast<HANDLE>(m_pipeOutRead), nullptr);
    }

    if (m_hpc) {
        HMODULE mod = m_conptyModule ? static_cast<HMODULE>(m_conptyModule) : GetModuleHandleW(L"kernel32.dll");
        auto closeFn = reinterpret_cast<ClosePseudoConsoleFn>(GetProcAddress(mod, "ClosePseudoConsole"));
        HPCON hpc = static_cast<HPCON>(m_hpc);
        m_hpc = nullptr;
        if (closeFn) {
            // Drain happens as reader thread finishes while ConPTY closes its write end
            closeFn(hpc);
        }
    }

    if (m_readerThread.joinable()) {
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
#endif
}
