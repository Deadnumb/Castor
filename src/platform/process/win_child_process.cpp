#include "platform/process/child_process.h"

#include "platform/process/win_job_object.h"
#include "platform/win_utf8.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cwchar>
#include <fstream>
#include <mutex>
#include <regex>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace castor::platform {

namespace {

bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool endsWithIgnoreCase(std::string_view text, std::string_view suffix)
{
    if (text.size() < suffix.size()) return false;
    return equalsIgnoreCaseAscii(text.substr(text.size() - suffix.size()), suffix);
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

std::vector<wchar_t> buildChildEnvBlock(bool scrubNoColor)
{
    if (!scrubNoColor) {
        return {};
    }
    LPWCH rawEnv = ::GetEnvironmentStringsW();
    if (!rawEnv) {
        return {};
    }

    std::vector<wchar_t> block;
    const wchar_t *p = rawEnv;
    while (*p != L'\0') {
        const std::size_t len = std::wcslen(p);
        std::wstring_view entry(p, len);
        bool skip = false;
        const std::size_t eq = entry.find(L'=');
        if (eq > 0 && eq != std::wstring_view::npos) {
            const std::string key = wideToUtf8(entry.substr(0, eq));
            if (equalsIgnoreCaseAscii(key, "NO_COLOR")) {
                skip = true;
            }
        }
        if (!skip) {
            block.insert(block.end(), p, p + len + 1);
        }
        p += len + 1;
    }
    ::FreeEnvironmentStringsW(rawEnv);

    if (block.empty()) {
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

void closeHandleSafe(HANDLE &h) noexcept
{
    if (h && h != INVALID_HANDLE_VALUE) {
        ::CloseHandle(h);
        h = nullptr;
    }
}

void joinThreadSafe(std::thread &t)
{
    if (t.joinable()) {
        if (t.get_id() == std::this_thread::get_id()) {
            t.detach();
        } else {
            t.join();
        }
    }
}

std::vector<std::filesystem::path> candidateSearchDirs()
{
    std::vector<std::filesystem::path> dirs;
    const std::string pathEnv = getEnvUtf8(L"PATH");
    std::size_t start = 0;
    while (start <= pathEnv.size()) {
        const std::size_t sep = pathEnv.find(';', start);
        std::string_view part = (sep == std::string::npos)
            ? std::string_view(pathEnv).substr(start)
            : std::string_view(pathEnv).substr(start, sep - start);
        if (part.size() >= 2 && part.front() == '"' && part.back() == '"') {
            part = part.substr(1, part.size() - 2);
        }
        if (!part.empty()) {
            dirs.push_back(utf8ToPath(part));
        }
        if (sep == std::string::npos) break;
        start = sep + 1;
    }

    auto appendSubdir = [&dirs](const wchar_t *envName, const char *rel) {
        const std::string base = getEnvUtf8(envName);
        if (!base.empty()) {
            dirs.push_back(utf8ToPath(base) / rel);
        }
    };
    appendSubdir(L"APPDATA", "npm");
    appendSubdir(L"LOCALAPPDATA", "Programs");
    appendSubdir(L"USERPROFILE", ".local/bin");
    appendSubdir(L"USERPROFILE", ".cargo/bin");
    return dirs;
}

std::filesystem::path findFileInDirs(std::string_view filename)
{
    const auto dirs = candidateSearchDirs();
    const std::filesystem::path namePath = utf8ToPath(filename);
    std::error_code ec;
    for (const auto &dir : dirs) {
        const auto candidate = dir / namePath;
        ec.clear();
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
            return candidate.lexically_normal();
        }
    }
    return {};
}

bool isSafeShimRelativePath(std::string_view rel)
{
    if (rel.empty()) return false;
    // Reject drive prefixes, NTFS alternate data streams, and shell metacharacters
    // so the unpacked target stays a plain relative script path under the shim directory.
    if (rel.find(':') != std::string_view::npos) return false;
    return rel.find_first_of("&|<>^%!()\"") == std::string_view::npos;
}

bool unpackNpmCmdShim(const std::filesystem::path &cmdPath,
                      std::string &outProgram,
                      std::vector<std::string> &outPrefixArgs)
{
    std::ifstream in(cmdPath, std::ios::binary);
    if (!in.is_open()) return false;
    std::string text(8192, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));

    static const std::regex shimRe(R"re("%_prog%"\s+"%dp0%\\([^"]+\.c?js)")re");
    std::smatch match;
    if (!std::regex_search(text, match, shimRe) || match.size() < 2) {
        return false;
    }

    const std::string rel = match[1].str();
    if (!isSafeShimRelativePath(rel)) {
        return false;
    }

    const std::filesystem::path baseDir = cmdPath.parent_path();
    const std::filesystem::path scriptPath = (baseDir / utf8ToPath(rel)).lexically_normal();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(scriptPath, ec) || ec) {
        return false;
    }

    std::filesystem::path nodeExe = baseDir / "node.exe";
    ec.clear();
    if (!std::filesystem::is_regular_file(nodeExe, ec) || ec) {
        nodeExe = findFileInDirs("node.exe");
    }
    if (nodeExe.empty()) {
        return false;
    }

    outProgram = pathToUtf8(nodeExe);
    outPrefixArgs = {pathToUtf8(scriptPath)};
    return true;
}

} // namespace

struct ChildProcess::Impl {
    WinJobObject job;
    HANDLE hProcess = nullptr;
    HANDLE hStdinWrite = nullptr;
    HANDLE hStdoutRead = nullptr;
    HANDLE hStderrRead = nullptr;
    std::atomic<bool> running{false};
    std::atomic<std::uint32_t> pid{0};
    std::mutex stdinMutex;
    ChildProcessCallbacks callbacks;
    std::thread stdoutThread;
    std::thread stderrThread;
    std::thread waitThread;

    void joinAll()
    {
        joinThreadSafe(stdoutThread);
        joinThreadSafe(stderrThread);
        joinThreadSafe(waitThread);
    }

    void closeParentPipes() noexcept
    {
        {
            std::lock_guard<std::mutex> lock(stdinMutex);
            closeHandleSafe(hStdinWrite);
        }
        closeHandleSafe(hStdoutRead);
        closeHandleSafe(hStderrRead);
    }
};

ChildProcess::ChildProcess()
    : m_impl(std::make_unique<Impl>())
{
}

ChildProcess::~ChildProcess()
{
    stop();
}

bool ChildProcess::start(const ChildProcessOptions &options,
                         ChildProcessCallbacks callbacks,
                         std::string &errorOut)
{
    errorOut.clear();
    if (options.program.empty()) {
        errorOut = "Executable path is empty";
        return false;
    }
    if (m_impl->running.load(std::memory_order_acquire)) {
        errorOut = "Child process is already running";
        return false;
    }

    m_impl->joinAll();
    m_impl->closeParentPipes();
    closeHandleSafe(m_impl->hProcess);
    m_impl->job.close();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE stdinRead = nullptr;
    HANDLE stdinWrite = nullptr;
    HANDLE stdoutRead = nullptr;
    HANDLE stdoutWrite = nullptr;
    HANDLE stderrRead = nullptr;
    HANDLE stderrWrite = nullptr;

    auto cleanupPipes = [&]() {
        closeHandleSafe(stdinRead);
        closeHandleSafe(stdinWrite);
        closeHandleSafe(stdoutRead);
        closeHandleSafe(stdoutWrite);
        closeHandleSafe(stderrRead);
        closeHandleSafe(stderrWrite);
    };

    if (!::CreatePipe(&stdinRead, &stdinWrite, &sa, 0) ||
        !::CreatePipe(&stdoutRead, &stdoutWrite, &sa, 0) ||
        !::CreatePipe(&stderrRead, &stderrWrite, &sa, 0)) {
        errorOut = "CreatePipe failed: " + formatWin32Error(::GetLastError());
        cleanupPipes();
        return false;
    }

    ::SetHandleInformation(stdinWrite, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(stderrRead, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmdLine = quoteWin32Arg(utf8ToWide(options.program));
    for (const std::string &arg : options.args) {
        cmdLine.push_back(L' ');
        cmdLine += quoteWin32Arg(utf8ToWide(arg));
    }

    const std::wstring cwdW = options.workingDir.empty() ? std::wstring() : options.workingDir.wstring();
    const std::vector<wchar_t> envBlock = buildChildEnvBlock(options.scrubNoColor);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = stdinRead;
    si.hStdOutput = stdoutWrite;
    si.hStdError = stderrWrite;

    PROCESS_INFORMATION pi{};
    if (!m_impl->job.spawnProcess(cmdLine, cwdW, envBlock, true, si, pi, errorOut, CREATE_NO_WINDOW)) {
        cleanupPipes();
        m_impl->job.close();
        return false;
    }

    // Close child pipe ends in the parent so reads terminate cleanly with EOF when the child exits.
    closeHandleSafe(stdinRead);
    closeHandleSafe(stdoutWrite);
    closeHandleSafe(stderrWrite);
    closeHandleSafe(pi.hThread);

    m_impl->hProcess = pi.hProcess;
    {
        std::lock_guard<std::mutex> lock(m_impl->stdinMutex);
        m_impl->hStdinWrite = stdinWrite;
    }
    m_impl->hStdoutRead = stdoutRead;
    m_impl->hStderrRead = stderrRead;
    m_impl->pid.store(static_cast<std::uint32_t>(pi.dwProcessId), std::memory_order_release);
    m_impl->callbacks = std::move(callbacks);
    m_impl->running.store(true, std::memory_order_release);

    Impl *impl = m_impl.get();
    impl->stdoutThread = std::thread([impl]() {
        char buf[16384];
        for (;;) {
            DWORD bytesRead = 0;
            if (!::ReadFile(impl->hStdoutRead, buf, sizeof(buf), &bytesRead, nullptr) || bytesRead == 0) {
                break;
            }
            if (impl->callbacks.onStdout) {
                impl->callbacks.onStdout(std::string_view(buf, static_cast<std::size_t>(bytesRead)));
            }
        }
    });

    impl->stderrThread = std::thread([impl]() {
        char buf[4096];
        for (;;) {
            DWORD bytesRead = 0;
            if (!::ReadFile(impl->hStderrRead, buf, sizeof(buf), &bytesRead, nullptr) || bytesRead == 0) {
                break;
            }
            if (impl->callbacks.onStderr) {
                impl->callbacks.onStderr(std::string_view(buf, static_cast<std::size_t>(bytesRead)));
            }
        }
    });

    impl->waitThread = std::thread([impl]() {
        ::WaitForSingleObject(impl->hProcess, INFINITE);
        DWORD exitCode = 0;
        ::GetExitCodeProcess(impl->hProcess, &exitCode);

        joinThreadSafe(impl->stdoutThread);
        joinThreadSafe(impl->stderrThread);

        impl->running.store(false, std::memory_order_release);
        impl->pid.store(0, std::memory_order_release);

        if (impl->callbacks.onExit) {
            impl->callbacks.onExit(static_cast<int>(exitCode));
        }
    });

    return true;
}

bool ChildProcess::isRunning() const noexcept
{
    return m_impl->running.load(std::memory_order_acquire);
}

std::uint32_t ChildProcess::pid() const noexcept
{
    return m_impl->pid.load(std::memory_order_acquire);
}

bool ChildProcess::writeStdin(std::string_view data)
{
    if (data.empty()) return true;
    std::lock_guard<std::mutex> lock(m_impl->stdinMutex);
    if (!m_impl->hStdinWrite || m_impl->hStdinWrite == INVALID_HANDLE_VALUE) {
        return false;
    }

    std::size_t offset = 0;
    while (offset < data.size()) {
        const std::size_t chunk = std::min<std::size_t>(data.size() - offset, 64 * 1024);
        DWORD written = 0;
        if (!::WriteFile(m_impl->hStdinWrite,
                         data.data() + offset,
                         static_cast<DWORD>(chunk),
                         &written,
                         nullptr) ||
            written == 0) {
            return false;
        }
        offset += static_cast<std::size_t>(written);
    }
    return true;
}

void ChildProcess::closeStdin()
{
    std::lock_guard<std::mutex> lock(m_impl->stdinMutex);
    closeHandleSafe(m_impl->hStdinWrite);
}

void ChildProcess::stop(std::uint32_t gracefulWaitMs, std::uint32_t killWaitMs)
{
    closeStdin();

    if (m_impl->hProcess && m_impl->running.load(std::memory_order_acquire)) {
        const DWORD waitRes = ::WaitForSingleObject(m_impl->hProcess, static_cast<DWORD>(gracefulWaitMs));
        if (waitRes == WAIT_TIMEOUT) {
            m_impl->job.terminate(1);
            ::WaitForSingleObject(m_impl->hProcess, static_cast<DWORD>(killWaitMs));
        }
    }

    m_impl->joinAll();
    m_impl->closeParentPipes();
    closeHandleSafe(m_impl->hProcess);
    m_impl->job.close();
    m_impl->running.store(false, std::memory_order_release);
    m_impl->pid.store(0, std::memory_order_release);
    m_impl->callbacks = {};
}

void ChildProcess::kill()
{
    closeStdin();
    if (m_impl->job.isValid()) {
        m_impl->job.terminate(1);
    }
    if (m_impl->hProcess) {
        ::WaitForSingleObject(m_impl->hProcess, 800);
    }
}

bool resolveAgentExecutable(std::string_view toolName,
                            std::string &outProgram,
                            std::vector<std::string> &outPrefixArgs)
{
    outProgram.clear();
    outPrefixArgs.clear();
    if (toolName.empty()) {
        return false;
    }

    std::filesystem::path found;
    const std::string base(toolName);
    const bool hasExt = endsWithIgnoreCase(base, ".cmd") ||
                        endsWithIgnoreCase(base, ".bat") ||
                        endsWithIgnoreCase(base, ".exe");

    if (hasExt) {
        found = findFileInDirs(base);
    } else {
        found = findFileInDirs(base + ".cmd");
        if (found.empty()) found = findFileInDirs(base + ".exe");
        if (found.empty()) found = findFileInDirs(base + ".bat");
        if (found.empty()) found = findFileInDirs(base);
    }

    if (found.empty()) {
        return false;
    }

    const std::string foundUtf8 = pathToUtf8(found);
    if (endsWithIgnoreCase(foundUtf8, ".cmd") || endsWithIgnoreCase(foundUtf8, ".bat")) {
        if (unpackNpmCmdShim(found, outProgram, outPrefixArgs)) {
            return true;
        }
        outProgram = "cmd.exe";
        outPrefixArgs = {"/d", "/c", foundUtf8};
        return true;
    }

    outProgram = foundUtf8;
    return true;
}

} // namespace castor::platform
