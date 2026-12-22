#include "platform/pty/win_conpty_raw.h"
#include "platform/win_utf8.h"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <map>
#include <random>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace castor::platform {

#ifdef _WIN32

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
};

std::filesystem::path executableDir()
{
    std::vector<wchar_t> buf(MAX_PATH);
    while (true) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size() - 1) {
            return std::filesystem::path(std::wstring(buf.data(), len)).parent_path();
        }
        buf.resize(buf.size() * 2);
    }
}

ConPtyApi loadConPtyApi()
{
    ConPtyApi api{};
    const auto exeDir = executableDir();
    const auto bundled = exeDir / L"conpty.dll";
    std::error_code ec;
    if (!exeDir.empty() && std::filesystem::exists(bundled, ec) && !ec) {
        // Load bundled conpty.dll from the executable directory so OpenConsole.exe resolves alongside it.
        HMODULE mod = LoadLibraryExW(
            bundled.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!mod) {
            mod = LoadLibraryW(bundled.c_str());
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
                return api;
            }
            FreeLibrary(mod);
        }
    }

    if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll")) {
        api.create = reinterpret_cast<CreatePseudoConsoleFn>(GetProcAddress(k32, "CreatePseudoConsole"));
        api.resize = reinterpret_cast<ResizePseudoConsoleFn>(GetProcAddress(k32, "ResizePseudoConsole"));
        api.release = reinterpret_cast<ReleasePseudoConsoleFn>(GetProcAddress(k32, "ReleasePseudoConsole"));
        api.close = reinterpret_cast<ClosePseudoConsoleFn>(GetProcAddress(k32, "ClosePseudoConsole"));
    }
    return api;
}

std::wstring systemDirectoryPath()
{
    std::vector<wchar_t> buf(MAX_PATH);
    while (true) {
        const UINT len = GetSystemDirectoryW(buf.data(), static_cast<UINT>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size()) {
            return std::wstring(buf.data(), len);
        }
        buf.resize(len + 1);
    }
}

using EnvMap = std::map<std::wstring, std::pair<std::wstring, std::wstring>>;
using CreateEnvironmentBlockFn = BOOL(WINAPI *)(LPVOID *, HANDLE, BOOL);
using DestroyEnvironmentBlockFn = BOOL(WINAPI *)(LPVOID);

std::wstring trimWide(std::wstring_view s)
{
    while (!s.empty() && std::iswspace(s.front())) s.remove_prefix(1);
    while (!s.empty() && std::iswspace(s.back())) s.remove_suffix(1);
    return std::wstring(s);
}

std::wstring normalizePathSegmentKey(std::wstring_view segment)
{
    std::wstring s = trimWide(segment);
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
        s = trimWide(std::wstring_view(s).substr(1, s.size() - 2));
    }
    for (wchar_t &ch : s) if (ch == L'/') ch = L'\\';
    while (s.size() > 1 && s.back() == L'\\') {
        if (s.size() == 3 && std::iswalpha(s[0]) && s[1] == L':') break;
        s.pop_back();
    }
    return toUpperInvariant(s);
}

std::wstring mergeSemicolonList(const std::wstring &primary, const std::wstring &secondary)
{
    std::unordered_set<std::wstring> seen;
    std::wstring out;
    auto appendAll = [&](std::wstring_view list) {
        std::size_t start = 0;
        while (start <= list.size()) {
            const std::size_t semi = list.find(L';', start);
            const std::size_t end = (semi == std::wstring_view::npos) ? list.size() : semi;
            const std::wstring trimmed = trimWide(list.substr(start, end - start));
            if (!trimmed.empty()) {
                const std::wstring key = normalizePathSegmentKey(trimmed);
                if (!key.empty() && seen.insert(key).second) {
                    if (!out.empty()) out.push_back(L';');
                    out.append(trimmed);
                }
            }
            if (semi == std::wstring_view::npos) break;
            start = semi + 1;
        }
    };
    // Prepend fresh registry segments, then append unique process segments.
    appendAll(primary);
    appendAll(secondary);
    return out;
}

void parseEnvBlock(const wchar_t *envStrings, EnvMap &out)
{
    if (!envStrings) return;
    for (const wchar_t *p = envStrings; *p != L'\0';) {
        std::wstring entry(p);
        p += entry.size() + 1;
        const std::size_t eq = entry.find(L'=');
        if (eq == std::wstring::npos || eq == 0) continue;
        std::wstring key = entry.substr(0, eq);
        std::wstring upperKey = toUpperInvariant(key);
        out[std::move(upperKey)] = {std::move(key), entry.substr(eq + 1)};
    }
}

void loadFreshRegistryEnv(EnvMap &out)
{
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &hToken)) return;
    if (HMODULE userenv = LoadLibraryW(L"userenv.dll")) {
        auto createFn = reinterpret_cast<CreateEnvironmentBlockFn>(
            GetProcAddress(userenv, "CreateEnvironmentBlock"));
        auto destroyFn = reinterpret_cast<DestroyEnvironmentBlockFn>(
            GetProcAddress(userenv, "DestroyEnvironmentBlock"));
        if (createFn && destroyFn) {
            LPVOID freshEnv = nullptr;
            // bInherit=FALSE fetches the fresh registry-merged Machine + User block.
            if (createFn(&freshEnv, hToken, FALSE) && freshEnv) {
                parseEnvBlock(static_cast<const wchar_t *>(freshEnv), out);
                destroyFn(freshEnv);
            }
        }
        FreeLibrary(userenv);
    }
    CloseHandle(hToken);
}

std::wstring lookupEnvValue(const EnvMap &env, const wchar_t *upperName)
{
    if (const auto it = env.find(upperName); it != env.end() && !it->second.second.empty()) {
        return it->second.second;
    }
    const DWORD needed = GetEnvironmentVariableW(upperName, nullptr, 0);
    if (needed == 0) return {};
    std::wstring buf(needed, L'\0');
    const DWORD written = GetEnvironmentVariableW(upperName, buf.data(), needed);
    if (written == 0) return {};
    buf.resize(written);
    return buf;
}

bool isExistingFile(const std::wstring &path)
{
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring findOnPath(const wchar_t *name, const std::wstring &pathEnv)
{
    if (pathEnv.empty()) return {};
    const DWORD needed = SearchPathW(pathEnv.c_str(), name, nullptr, 0, nullptr, nullptr);
    if (needed == 0) return {};
    std::wstring buf(needed, L'\0');
    const DWORD len = SearchPathW(pathEnv.c_str(), name, nullptr, needed, buf.data(), nullptr);
    if (len == 0) return {};
    buf.resize(len);
    return buf;
}

std::wstring findPwshExecutable(const EnvMap &env)
{
    if (const std::wstring onPath = findOnPath(L"pwsh.exe", lookupEnvValue(env, L"PATH")); !onPath.empty()) {
        return onPath;
    }
    const std::pair<const wchar_t *, const wchar_t *> kCandidates[] = {
        {L"PROGRAMFILES", L"PowerShell\\7\\pwsh.exe"},
        {L"PROGRAMFILES(X86)", L"PowerShell\\7\\pwsh.exe"},
        {L"LOCALAPPDATA", L"Microsoft\\WindowsApps\\pwsh.exe"},
    };
    for (const auto &entry : kCandidates) {
        const std::wstring base = lookupEnvValue(env, entry.first);
        if (base.empty()) continue;
        const std::wstring cand = (std::filesystem::path(base) / entry.second).wstring();
        if (isExistingFile(cand)) return cand;
    }
    return {};
}

std::wstring stripNoProfileForInteractivePowerShell(const std::wstring &cmd)
{
    std::vector<std::wstring_view> tokens;
    for (std::size_t i = 0, n = cmd.size(); i < n;) {
        while (i < n && std::iswspace(cmd[i])) ++i;
        if (i >= n) break;
        const std::size_t start = i;
        bool inQuotes = false;
        while (i < n && (inQuotes || !std::iswspace(cmd[i]))) {
            if (cmd[i] == L'"') inQuotes = !inQuotes;
            ++i;
        }
        tokens.emplace_back(cmd.data() + start, i - start);
    }
    if (tokens.size() < 2) return cmd;

    std::wstring exeRaw;
    for (wchar_t ch : tokens[0]) if (ch != L'"') exeRaw.push_back(ch);
    const std::wstring exeName = toUpperInvariant(std::filesystem::path(exeRaw).filename().wstring());
    if (exeName != L"PWSH" && exeName != L"PWSH.EXE" &&
        exeName != L"POWERSHELL" && exeName != L"POWERSHELL.EXE") {
        return cmd;
    }

    bool hasNoProfile = false;
    for (std::size_t i = 1; i < tokens.size(); ++i) {
        const std::wstring tok = toUpperInvariant(tokens[i]);
        if (tok == L"-COMMAND" || tok == L"-C" || tok == L"-FILE" || tok == L"-F" ||
            tok == L"-ENCODEDCOMMAND" || tok == L"-EC" || tok == L"-E") {
            return cmd;
        }
        if (tok == L"-NOPROFILE" || tok == L"-NOP") hasNoProfile = true;
    }
    if (!hasNoProfile) return cmd;

    std::wstring out;
    out.reserve(cmd.size());
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (i > 0) {
            const std::wstring upperTok = toUpperInvariant(tokens[i]);
            if (upperTok == L"-NOPROFILE" || upperTok == L"-NOP") continue;
        }
        if (!out.empty()) out.push_back(L' ');
        out.append(tokens[i]);
    }
    return out;
}

std::wstring resolveDefaultShell(const std::string &requested, const EnvMap &env)
{
    if (requested.find_first_not_of(" \t\r\n") != std::string::npos) {
        return stripNoProfileForInteractivePowerShell(utf8ToWide(requested));
    }
    const std::wstring pwsh = findPwshExecutable(env);
    if (!pwsh.empty()) {
        return L"\"" + pwsh + L"\" -NoLogo";
    }
    const std::wstring powershell = findOnPath(L"powershell.exe", lookupEnvValue(env, L"PATH"));
    if (!powershell.empty()) {
        return L"\"" + powershell + L"\" -NoLogo";
    }
    const std::wstring sysDir = systemDirectoryPath();
    if (!sysDir.empty()) {
        const std::filesystem::path sysPs =
            std::filesystem::path(sysDir) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
        if (isExistingFile(sysPs.wstring())) {
            return L"\"" + sysPs.wstring() + L"\" -NoLogo";
        }
        const std::filesystem::path sysCmd = std::filesystem::path(sysDir) / L"cmd.exe";
        return L"\"" + sysCmd.wstring() + L"\"";
    }
    return L"cmd.exe";
}

std::wstring generateUuidV4Wide()
{
    std::uint8_t bytes[16]{};
    const bool filled =
        BCryptGenRandom(nullptr, bytes, static_cast<ULONG>(sizeof(bytes)), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
    if (!filled) {
        std::random_device rd;
        for (auto &b : bytes) {
            b = static_cast<std::uint8_t>(rd() & 0xFFu);
        }
    }
    bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0Fu) | 0x40u);
    bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3Fu) | 0x80u);

    static constexpr wchar_t kHex[] = L"0123456789abcdef";
    std::wstring out;
    out.reserve(36);
    for (std::size_t i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            out.push_back(L'-');
        }
        out.push_back(kHex[(bytes[i] >> 4) & 0x0Fu]);
        out.push_back(kHex[bytes[i] & 0x0Fu]);
    }
    return out;
}

EnvMap buildMergedChildEnv(const WinConPtyRaw::EnvList &extraEnv)
{
    EnvMap merged;
    if (LPWCH envStrings = GetEnvironmentStringsW()) {
        parseEnvBlock(envStrings, merged);
        FreeEnvironmentStringsW(envStrings);
    }

    EnvMap fresh;
    loadFreshRegistryEnv(fresh);
    for (const auto &kv : fresh) {
        const std::wstring &upperKey = kv.first;
        if (upperKey == L"PATH" || upperKey == L"PSMODULEPATH") {
            auto existing = merged.find(upperKey);
            if (existing != merged.end()) {
                std::wstring keyName = kv.second.first;
                std::wstring combined = mergeSemicolonList(kv.second.second, existing->second.second);
                existing->second = {std::move(keyName), std::move(combined)};
            } else {
                merged[upperKey] = kv.second;
            }
        } else {
            merged[upperKey] = kv.second;
        }
    }

    auto setVar = [&merged](const std::wstring &k, const std::wstring &v) {
        merged[toUpperInvariant(k)] = {k, v};
    };
    setVar(L"TERM", L"xterm-256color");
    setVar(L"COLORTERM", L"truecolor");
    setVar(L"TERM_PROGRAM", L"Castor");
    setVar(L"FORCE_COLOR", L"1");
    if (merged.find(L"WT_SESSION") == merged.end()) {
        // Advertise modern ConPTY + OSC 10/11 support to Windows CLI/TUI tools.
        setVar(L"WT_SESSION", generateUuidV4Wide());
    }

    for (const auto &kv : extraEnv) {
        if (!kv.first.empty()) {
            setVar(utf8ToWide(kv.first), utf8ToWide(kv.second));
        }
    }
    return merged;
}

std::vector<wchar_t> serializeEnvBlock(const EnvMap &merged)
{
    std::vector<wchar_t> block;
    block.reserve(8192);
    for (const auto &kv : merged) {
        block.insert(block.end(), kv.second.first.begin(), kv.second.first.end());
        block.push_back(L'=');
        block.insert(block.end(), kv.second.second.begin(), kv.second.second.end());
        block.push_back(L'\0');
    }
    if (block.empty()) {
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

} // namespace

#endif // _WIN32

WinConPtyRaw::~WinConPtyRaw()
{
    stop();
}

bool WinConPtyRaw::start(const std::string &command,
                         const std::string &workingDir,
                         int cols,
                         int rows,
                         OutputCallback onOutput,
                         ExitCallback onExit,
                         std::string &errorOut,
                         const EnvList &extraEnv)
{
    errorOut.clear();
    stop();

#ifdef _WIN32
    auto api = loadConPtyApi();
    if (!api.create || !api.resize || !api.close) {
        errorOut = "ConPTY API is unavailable on this Windows build";
        return false;
    }

    m_conptyModule = api.module;
    m_resizeFn = reinterpret_cast<void *>(api.resize);
    m_releaseFn = reinterpret_cast<void *>(api.release);
    m_closeFn = reinterpret_cast<void *>(api.close);

    m_cols = std::clamp(cols, 2, 1000);
    m_rows = std::clamp(rows, 1, 1000);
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
        errorOut = "Failed to create ConPTY pipes";
        stop();
        return false;
    }

    COORD size{static_cast<SHORT>(m_cols), static_cast<SHORT>(m_rows)};
    HPCON hpc = nullptr;
    const HRESULT hr = api.create(size, pipeInRead, pipeOutWrite, 0, &hpc);
    CloseHandle(pipeInRead);
    CloseHandle(pipeOutWrite);
    if (FAILED(hr) || !hpc) {
        CloseHandle(pipeInWrite);
        CloseHandle(pipeOutRead);
        errorOut = "CreatePseudoConsole failed";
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
        errorOut = "UpdateProcThreadAttribute(PSEUDOCONSOLE) failed";
        stop();
        return false;
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.lpAttributeList = attrList;

    const EnvMap mergedEnv = buildMergedChildEnv(extraEnv);
    std::wstring cmdW = resolveDefaultShell(command, mergedEnv);
    std::wstring cwdW;
    if (!workingDir.empty()) {
        std::error_code ec;
        std::filesystem::path p(utf8ToWide(workingDir));
        p.make_preferred();
        if (std::filesystem::is_directory(p, ec) && !ec) {
            cwdW = p.wstring();
        }
    }
    const auto envBlock = serializeEnvBlock(mergedEnv);

    PROCESS_INFORMATION pi{};
    const bool spawned = m_job.spawnProcess(
        cmdW, cwdW, envBlock, false, si.StartupInfo, pi, errorOut, EXTENDED_STARTUPINFO_PRESENT);
    DeleteProcThreadAttributeList(attrList);

    if (!spawned) {
        api.close(hpc);
        CloseHandle(pipeInWrite);
        CloseHandle(pipeOutRead);
        stop();
        return false;
    }

    HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stopEvent) {
        api.close(hpc);
        CloseHandle(pipeInWrite);
        CloseHandle(pipeOutRead);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        errorOut = "CreateEventW failed for ConPTY exit watcher";
        stop();
        return false;
    }

    m_hpc = hpc;
    m_pipeInWrite = pipeInWrite;
    m_pipeOutRead = pipeOutRead;
    m_process = pi.hProcess;
    m_thread = pi.hThread;
    m_stopEvent = stopEvent;
    m_pid.store(static_cast<std::uint32_t>(pi.dwProcessId), std::memory_order_release);
    m_creationTime.store(WinJobObject::queryProcessHandleCreationTime(pi.hProcess), std::memory_order_release);
    m_running.store(true, std::memory_order_release);

    m_readerThread = std::thread(&WinConPtyRaw::readerLoop, this);
    m_exitWatchThread = std::thread(&WinConPtyRaw::exitWatchLoop, this);
    return true;
#else
    (void)command;
    (void)workingDir;
    (void)cols;
    (void)rows;
    (void)onOutput;
    (void)onExit;
    (void)extraEnv;
    errorOut = "WinConPtyRaw is Windows-only";
    return false;
#endif
}

void WinConPtyRaw::sendInterrupt()
{
#ifdef _WIN32
    if (!m_running.load(std::memory_order_acquire)) {
        return;
    }
    m_interruptPending.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_writeMutex);
    if (m_pipeInWrite != INVALID_HANDLE_VALUE) {
        const char ctrlC = '\x03';
        DWORD written = 0;
        WriteFile(m_pipeInWrite, &ctrlC, 1, &written, nullptr);
    }
    m_interruptPending.store(false, std::memory_order_release);
#endif
}

std::size_t WinConPtyRaw::write(const std::uint8_t *data, std::size_t len)
{
#ifdef _WIN32
    if (!data || len == 0 || !m_running.load(std::memory_order_acquire)) {
        return 0;
    }
    if (len == 1 && data[0] == 0x03) {
        sendInterrupt();
        return 1;
    }
    std::size_t offset = 0;
    while (offset < len && m_running.load(std::memory_order_acquire)) {
        if (m_interruptPending.load(std::memory_order_acquire)) {
            break;
        }
        std::lock_guard<std::mutex> lock(m_writeMutex);
        if (m_pipeInWrite == INVALID_HANDLE_VALUE) {
            break;
        }
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(len - offset, 4096));
        DWORD written = 0;
        if (!WriteFile(m_pipeInWrite, data + offset, chunk, &written, nullptr) || written == 0) {
            break;
        }
        offset += written;
    }
    return offset;
#else
    (void)data;
    (void)len;
    return 0;
#endif
}

void WinConPtyRaw::resize(int cols, int rows)
{
#ifdef _WIN32
    cols = std::clamp(cols, 2, 1000);
    rows = std::clamp(rows, 1, 1000);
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
    (void)cols;
    (void)rows;
#endif
}

void WinConPtyRaw::readerLoop()
{
#ifdef _WIN32
    std::vector<std::uint8_t> buf(65536);
    while (true) {
        DWORD bytesRead = 0;
        const BOOL ok = ReadFile(m_pipeOutRead, buf.data(), static_cast<DWORD>(buf.size()), &bytesRead, nullptr);
        if (!ok || bytesRead == 0) {
            break;
        }
        if (m_onOutput && !m_stopping.load(std::memory_order_acquire)) {
            m_onOutput(buf.data(), static_cast<std::size_t>(bytesRead));
        }
    }

    int exitCode = 0;
    if (m_process) {
        WaitForSingleObject(m_process, 500);
        DWORD code = 0;
        if (GetExitCodeProcess(m_process, &code)) {
            exitCode = static_cast<int>(code);
        }
    }
    m_running.store(false, std::memory_order_release);
    if (m_onExit && !m_stopping.load(std::memory_order_acquire)) {
        m_onExit(exitCode);
    }
#endif
}

void WinConPtyRaw::closePseudoConsole()
{
#ifdef _WIN32
    HPCON hpcToClose = nullptr;
    ReleasePseudoConsoleFn releaseFn = nullptr;
    ClosePseudoConsoleFn closeFn = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_resizeMutex);
        hpcToClose = static_cast<HPCON>(m_hpc);
        m_hpc = nullptr;
        releaseFn = reinterpret_cast<ReleasePseudoConsoleFn>(m_releaseFn);
        closeFn = reinterpret_cast<ClosePseudoConsoleFn>(m_closeFn);
    }
    if (hpcToClose) {
        if (releaseFn) releaseFn(hpcToClose);
        if (closeFn) closeFn(hpcToClose);
    }
#endif
}

void WinConPtyRaw::exitWatchLoop()
{
#ifdef _WIN32
    if (!m_process || !m_stopEvent) {
        return;
    }
    HANDLE waitHandles[2] = {m_stopEvent, m_process};
    const DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
    if (waitRes == WAIT_OBJECT_0 + 1 && !m_stopping.load(std::memory_order_acquire)) {
        // Closing HPCON flushes remaining output and signals EOF to readerLoop().
        closePseudoConsole();
    }
#endif
}

void WinConPtyRaw::stop()
{
#ifdef _WIN32
    m_stopping.store(true, std::memory_order_release);
    m_running.store(false, std::memory_order_release);
    m_interruptPending.store(false, std::memory_order_release);
    if (m_stopEvent) {
        SetEvent(m_stopEvent);
    }

    // Terminate the job tree first so no descendant keeps the ConPTY output pipe open.
    m_job.terminate(0);
    m_job.close();

    if (m_exitWatchThread.joinable()) {
        m_exitWatchThread.join();
    }

    // Close HPCON outside m_writeMutex to unblock any active WriteFile cleanly.
    closePseudoConsole();

    {
        std::lock_guard<std::mutex> lock(m_writeMutex);
        if (m_pipeInWrite != INVALID_HANDLE_VALUE) {
            CloseHandle(m_pipeInWrite);
            m_pipeInWrite = INVALID_HANDLE_VALUE;
        }
    }

    if (m_readerThread.joinable()) {
        if (m_pipeOutRead != INVALID_HANDLE_VALUE) {
            CancelIoEx(m_pipeOutRead, nullptr);
        }
        m_readerThread.join();
    }

    if (m_pipeOutRead != INVALID_HANDLE_VALUE) {
        CloseHandle(m_pipeOutRead);
        m_pipeOutRead = INVALID_HANDLE_VALUE;
    }
    if (m_stopEvent) {
        CloseHandle(m_stopEvent);
        m_stopEvent = nullptr;
    }
    if (m_thread) {
        CloseHandle(m_thread);
        m_thread = nullptr;
    }
    if (m_process) {
        CloseHandle(m_process);
        m_process = nullptr;
    }
    if (m_conptyModule) {
        FreeLibrary(static_cast<HMODULE>(m_conptyModule));
        m_conptyModule = nullptr;
    }
    m_resizeFn = nullptr;
    m_releaseFn = nullptr;
    m_closeFn = nullptr;
    m_pid.store(0, std::memory_order_release);
    m_creationTime.store(0, std::memory_order_release);
#endif
}

std::unique_ptr<RawPty> createRawPty()
{
    return std::make_unique<WinConPtyRaw>();
}

bool ptyPullScrollbackOnResize() noexcept
{
#ifdef _WIN32
    return false;
#else
    return true;
#endif
}

} // namespace castor::platform
