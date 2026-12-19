#include "runtime/drivers/codex_runtime_driver.h"

#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace castor::runtime {

namespace {

#ifdef _WIN32
std::wstring utf8ToWide(const std::string &s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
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

std::wstring findExecutableOnPath(const wchar_t *name)
{
    const DWORD needed = SearchPathW(nullptr, name, nullptr, 0, nullptr, nullptr);
    if (needed == 0) return {};
    std::wstring buf(needed, L'\0');
    const DWORD len = SearchPathW(nullptr, name, nullptr, needed, buf.data(), nullptr);
    if (len == 0) return {};
    buf.resize(len);
    return buf;
}

std::wstring quoteArg(const std::wstring &arg)
{
    if (arg.find_first_of(L" \t\"") == std::wstring::npos) {
        return arg;
    }
    std::wstring out = L"\"";
    for (wchar_t ch : arg) {
        if (ch == L'"') out += L"\\\"";
        else out.push_back(ch);
    }
    out.push_back(L'"');
    return out;
}

bool isSafeShimRelativePath(const std::string &rel)
{
    if (rel.empty() || rel.find(':') != std::string::npos) return false;
    return rel.find_first_of("&|<>^%!()\"") == std::string::npos;
}

bool unpackNpmCmdShim(const std::filesystem::path &cmdPath,
                      std::wstring &outProgram,
                      std::vector<std::wstring> &outPrefixArgs)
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
    const std::filesystem::path scriptPath = (baseDir / rel).lexically_normal();
    std::error_code ec;
    if (!std::filesystem::exists(scriptPath, ec) || ec) {
        return false;
    }
    const std::filesystem::path bundledNode = baseDir / L"node.exe";
    std::wstring nodeExe;
    if (std::filesystem::exists(bundledNode, ec) && !ec) {
        nodeExe = bundledNode.wstring();
    } else {
        nodeExe = findExecutableOnPath(L"node.exe");
    }
    if (nodeExe.empty()) {
        return false;
    }
    outProgram = std::move(nodeExe);
    outPrefixArgs = {scriptPath.wstring()};
    return true;
}

std::vector<wchar_t> buildCleanEnvBlock()
{
    std::map<std::wstring, std::pair<std::wstring, std::wstring>> merged;
    if (LPWCH envStrings = GetEnvironmentStringsW()) {
        const wchar_t *p = envStrings;
        while (*p != L'\0') {
            std::wstring entry(p);
            p += entry.size() + 1;
            const std::size_t eq = entry.find(L'=');
            if (eq == std::wstring::npos || eq == 0) continue;
            std::wstring key = entry.substr(0, eq);
            std::wstring upper = toUpperInvariant(key);
            if (upper == L"NO_COLOR") continue;
            merged[std::move(upper)] = {std::move(key), entry.substr(eq + 1)};
        }
        FreeEnvironmentStringsW(envStrings);
    }

    std::vector<wchar_t> block;
    block.reserve(8192);
    for (const auto &kv : merged) {
        block.insert(block.end(), kv.second.first.begin(), kv.second.first.end());
        block.push_back(L'=');
        block.insert(block.end(), kv.second.second.begin(), kv.second.second.end());
        block.push_back(L'\0');
    }
    if (block.empty()) block.push_back(L'\0');
    block.push_back(L'\0');
    return block;
}
#endif

} // namespace

CodexRuntimeDriver::CodexRuntimeDriver() = default;

CodexRuntimeDriver::~CodexRuntimeDriver()
{
    stop();
}

void CodexRuntimeDriver::setCallbacks(DeltaCallback onDelta,
                                      ThreadOpenedCallback onThreadOpened,
                                      TurnCompletedCallback onTurnCompleted,
                                      ErrorCallback onError)
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_onDelta = std::move(onDelta);
    m_onThreadOpened = std::move(onThreadOpened);
    m_onTurnCompleted = std::move(onTurnCompleted);
    m_onError = std::move(onError);
}

bool CodexRuntimeDriver::resolveCodexInvocation(std::wstring &outProgram,
                                                std::vector<std::wstring> &outPrefixArgs,
                                                std::string &errorOut)
{
    outProgram.clear();
    outPrefixArgs.clear();
    errorOut.clear();

#ifdef _WIN32
    std::wstring found = findExecutableOnPath(L"codex.cmd");
    if (found.empty()) found = findExecutableOnPath(L"codex.exe");
    if (found.empty()) found = findExecutableOnPath(L"codex");
    if (found.empty()) {
        errorOut = "codex CLI was not found on PATH";
        return false;
    }

    const std::filesystem::path p(found);
    std::wstring ext = toUpperInvariant(p.extension().wstring());
    if (ext == L".CMD" || ext == L".BAT") {
        if (unpackNpmCmdShim(p, outProgram, outPrefixArgs)) {
            return true;
        }
        outProgram = L"cmd.exe";
        outPrefixArgs = {L"/d", L"/c", found};
        return true;
    }
    outProgram = found;
    return true;
#else
    errorOut = "CodexRuntimeDriver process launch is not implemented on this platform";
    return false;
#endif
}

bool CodexRuntimeDriver::start(const std::string &workingDir, std::string &errorOut)
{
    errorOut.clear();
    if (isRunning()) {
        return true;
    }

#ifdef _WIN32
    std::wstring program;
    std::vector<std::wstring> args;
    if (!resolveCodexInvocation(program, args, errorOut)) {
        return false;
    }
    args.push_back(L"app-server");
    args.push_back(L"--disable");
    args.push_back(L"daemon_auto_start");

    std::wstring cmdLine = quoteArg(program);
    for (const auto &a : args) {
        cmdLine.push_back(L' ');
        cmdLine += quoteArg(a);
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE stdinRead = INVALID_HANDLE_VALUE;
    HANDLE stdinWrite = INVALID_HANDLE_VALUE;
    HANDLE stdoutRead = INVALID_HANDLE_VALUE;
    HANDLE stdoutWrite = INVALID_HANDLE_VALUE;

    if (!CreatePipe(&stdinRead, &stdinWrite, &sa, 0) ||
        !CreatePipe(&stdoutRead, &stdoutWrite, &sa, 0)) {
        if (stdinRead != INVALID_HANDLE_VALUE) CloseHandle(stdinRead);
        if (stdinWrite != INVALID_HANDLE_VALUE) CloseHandle(stdinWrite);
        if (stdoutRead != INVALID_HANDLE_VALUE) CloseHandle(stdoutRead);
        if (stdoutWrite != INVALID_HANDLE_VALUE) CloseHandle(stdoutWrite);
        errorOut = "Failed to create stdio pipes for codex app-server";
        return false;
    }

    SetHandleInformation(stdinWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = stdinRead;
    si.hStdOutput = stdoutWrite;
    si.hStdError = stdoutWrite;

    const std::wstring cwdW = utf8ToWide(workingDir);
    const auto envBlock = buildCleanEnvBlock();

    PROCESS_INFORMATION pi{};
    const bool ok = m_job.spawnProcess(cmdLine, cwdW, envBlock, true, si, pi, errorOut, CREATE_NO_WINDOW);
    CloseHandle(stdinRead);
    CloseHandle(stdoutWrite);
    if (!ok) {
        CloseHandle(stdinWrite);
        CloseHandle(stdoutRead);
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_workingDir = workingDir;
        m_initialized = false;
        m_threadId.clear();
        m_activeTurnId.clear();
        m_pendingReplies.clear();
        m_turnReceivedDelta = false;
    }

    m_stdinWrite = stdinWrite;
    m_stdoutRead = stdoutRead;
    m_process = pi.hProcess;
    m_thread = pi.hThread;
    m_pid.store(static_cast<std::uint32_t>(pi.dwProcessId), std::memory_order_release);
    m_stopping.store(false, std::memory_order_release);
    m_running.store(true, std::memory_order_release);

    m_readerThread = std::thread(&CodexRuntimeDriver::readerLoop, this);
    sendInitialize();
    return true;
#else
    (void)workingDir;
    errorOut = "CodexRuntimeDriver is Windows-only";
    return false;
#endif
}

bool CodexRuntimeDriver::sendPrompt(const std::string &workingDir,
                                    const std::string &resumeThreadId,
                                    const std::string &prompt,
                                    std::string &errorOut)
{
    errorOut.clear();
    if (prompt.empty()) {
        errorOut = "Prompt is empty";
        return false;
    }
    bool ready = false;
    bool hasThread = false;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_pendingPrompt = prompt;
        if (resumeThreadId != m_threadId) {
            m_resumeThreadId = resumeThreadId;
            m_threadId.clear();
        }
        ready = m_initialized;
        hasThread = !m_threadId.empty();
    }

    if (!isRunning()) {
        if (!start(workingDir, errorOut)) {
            return false;
        }
        return true;
    }

    if (ready) {
        if (!hasThread) {
            openOrResumeThread(workingDir, resumeThreadId);
        } else {
            dispatchPendingPrompt();
        }
    }
    return true;
}

void CodexRuntimeDriver::interruptTurn()
{
    std::string tid;
    std::string turnId;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_pendingPrompt.clear();
        tid = m_threadId;
        turnId = m_activeTurnId;
        m_activeTurnId.clear();
    }
    if (!tid.empty() && !turnId.empty() && isRunning()) {
        sendRequest("turn/interrupt", {{"threadId", tid}, {"turnId", turnId}}, nullptr);
    }
}

void CodexRuntimeDriver::stop()
{
#ifdef _WIN32
    m_stopping.store(true, std::memory_order_release);
    m_running.store(false, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lock(m_writeMutex);
        if (m_stdinWrite != INVALID_HANDLE_VALUE) {
            CloseHandle(m_stdinWrite);
            m_stdinWrite = INVALID_HANDLE_VALUE;
        }
    }

    m_job.terminate(0);
    m_job.close();

    if (m_readerThread.joinable()) {
        if (m_stdoutRead != INVALID_HANDLE_VALUE) {
            CancelIoEx(m_stdoutRead, nullptr);
        }
        m_readerThread.join();
    }

    if (m_stdoutRead != INVALID_HANDLE_VALUE) {
        CloseHandle(m_stdoutRead);
        m_stdoutRead = INVALID_HANDLE_VALUE;
    }
    if (m_thread) {
        CloseHandle(m_thread);
        m_thread = nullptr;
    }
    if (m_process) {
        CloseHandle(m_process);
        m_process = nullptr;
    }

    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_pendingReplies.clear();
    m_initialized = false;
    m_threadId.clear();
    m_activeTurnId.clear();
    m_pid.store(0, std::memory_order_release);
#endif
}

void CodexRuntimeDriver::sendJsonLine(const nlohmann::json &obj)
{
#ifdef _WIN32
    if (!isRunning()) return;
    std::string line = obj.dump();
    line.push_back('\n');
    std::lock_guard<std::mutex> lock(m_writeMutex);
    if (m_stdinWrite == INVALID_HANDLE_VALUE) return;
    std::size_t offset = 0;
    while (offset < line.size()) {
        DWORD written = 0;
        if (!WriteFile(m_stdinWrite, line.data() + offset,
                       static_cast<DWORD>(line.size() - offset), &written, nullptr) || written == 0) {
            break;
        }
        offset += written;
    }
#else
    (void)obj;
#endif
}

int CodexRuntimeDriver::sendRequest(const std::string &method,
                                    const nlohmann::json &params,
                                    ReplyHandler onReply)
{
    int id = 0;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        id = m_nextId++;
        if (onReply) {
            m_pendingReplies[id] = std::move(onReply);
        }
    }
    sendJsonLine({
        {"id", id},
        {"method", method},
        {"params", params},
    });
    return id;
}

void CodexRuntimeDriver::sendNotification(const std::string &method, const nlohmann::json &params)
{
    nlohmann::json frame = {{"method", method}};
    if (!params.is_null() && !params.empty()) {
        frame["params"] = params;
    }
    sendJsonLine(frame);
}

void CodexRuntimeDriver::sendInitialize()
{
    const nlohmann::json params = {
        {"clientInfo", {
            {"name", "castor_runtime"},
            {"title", "Castor Runtime"},
            {"version", "0.1.0"},
        }},
        {"capabilities", {
            {"experimentalApi", true},
            {"requestAttestation", false},
            {"mcpServerOpenaiFormElicitation", false},
        }},
    };
    sendRequest("initialize", params, [this](const nlohmann::json &, const nlohmann::json &err) {
        if (!err.is_null() && !err.empty()) {
            ErrorCallback cb;
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                cb = m_onError;
            }
            if (cb) cb(err.value("message", std::string("codex initialize failed")));
            return;
        }
        std::string wd;
        std::string resume;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_initialized = true;
            wd = m_workingDir;
            resume = m_resumeThreadId;
        }
        sendNotification("initialized");
        openOrResumeThread(wd, resume);
    });
}

void CodexRuntimeDriver::openOrResumeThread(const std::string &workDir, const std::string &resumeThreadId)
{
    const bool tryingResume = !resumeThreadId.empty();
    nlohmann::json params = {{"cwd", workDir}};
    if (tryingResume) {
        params["threadId"] = resumeThreadId;
    }
    const std::string method = tryingResume ? "thread/resume" : "thread/start";
    sendRequest(method, params, [this, tryingResume, workDir](const nlohmann::json &result, const nlohmann::json &err) {
        if (!err.is_null() && !err.empty()) {
            if (tryingResume) {
                {
                    std::lock_guard<std::mutex> lock(m_stateMutex);
                    m_resumeThreadId.clear();
                }
                openOrResumeThread(workDir, {});
                return;
            }
            ErrorCallback cb;
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                cb = m_onError;
            }
            if (cb) cb(err.value("message", std::string("codex thread/start failed")));
            return;
        }

        std::string tid;
        if (result.contains("thread") && result["thread"].is_object()) {
            tid = result["thread"].value("id", std::string());
        }
        if (tid.empty()) {
            tid = result.value("threadId", std::string());
        }
        const std::string model = result.value("model", std::string());

        ThreadOpenedCallback cb;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_threadId = tid;
            cb = m_onThreadOpened;
        }
        if (cb) cb(tid, model);
        dispatchPendingPrompt();
    });
}

void CodexRuntimeDriver::dispatchPendingPrompt()
{
    std::string prompt;
    std::string tid;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (m_pendingPrompt.empty() || m_threadId.empty()) return;
        prompt = std::move(m_pendingPrompt);
        m_pendingPrompt.clear();
        m_turnReceivedDelta = false;
        tid = m_threadId;
    }

    const nlohmann::json params = {
        {"threadId", tid},
        {"input", nlohmann::json::array({{{"type", "text"}, {"text", prompt}}})},
    };
    sendRequest("turn/start", params, [this](const nlohmann::json &result, const nlohmann::json &err) {
        if (!err.is_null() && !err.empty()) {
            ErrorCallback cb;
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                cb = m_onError;
            }
            if (cb) cb(err.value("message", std::string("codex turn/start failed")));
            return;
        }
        std::string turnId;
        if (result.contains("turn") && result["turn"].is_object()) {
            turnId = result["turn"].value("id", std::string());
        }
        if (turnId.empty()) turnId = result.value("turnId", std::string());
        if (!turnId.empty()) {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_activeTurnId = std::move(turnId);
        }
    });
}

void CodexRuntimeDriver::readerLoop()
{
#ifdef _WIN32
    std::string pending;
    std::vector<char> buf(16384);
    while (true) {
        DWORD readBytes = 0;
        const BOOL ok = ReadFile(m_stdoutRead, buf.data(), static_cast<DWORD>(buf.size()), &readBytes, nullptr);
        if (!ok || readBytes == 0) {
            break;
        }
        pending.append(buf.data(), readBytes);
        while (true) {
            const std::size_t nl = pending.find('\n');
            if (nl == std::string::npos) break;
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
                line.pop_back();
            }
            if (!line.empty() && !m_stopping.load(std::memory_order_acquire)) {
                handleLine(line);
            }
        }
    }
    m_running.store(false, std::memory_order_release);
#endif
}

void CodexRuntimeDriver::handleLine(const std::string &line)
{
    const nlohmann::json obj = nlohmann::json::parse(line, nullptr, false);
    if (obj.is_discarded() || !obj.is_object()) {
        return;
    }

    const bool hasMethod = obj.contains("method") && obj["method"].is_string();
    const bool hasId = obj.contains("id");

    if (!hasMethod && hasId) {
        if (!obj["id"].is_number_integer()) return;
        const int id = obj["id"].get<int>();
        ReplyHandler cb;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            auto it = m_pendingReplies.find(id);
            if (it == m_pendingReplies.end()) return;
            cb = std::move(it->second);
            m_pendingReplies.erase(it);
        }
        if (cb) {
            const nlohmann::json res = obj.contains("result") ? obj["result"] : nlohmann::json::object();
            const nlohmann::json err = obj.contains("error") ? obj["error"] : nlohmann::json();
            cb(res, err);
        }
        return;
    }

    if (!hasMethod) return;
    const std::string method = obj["method"].get<std::string>();
    const nlohmann::json params = obj.contains("params") && obj["params"].is_object()
                                      ? obj["params"]
                                      : nlohmann::json::object();

    // Reverse requests in headless mode receive a safe decline reply so the server never stalls.
    if (hasId) {
        sendJsonLine({
            {"id", obj["id"]},
            {"result", {{"decision", "decline"}}},
        });
        return;
    }

    if (method == "item/agentMessage/delta") {
        const std::string delta = params.value("delta", std::string());
        if (delta.empty()) return;
        DeltaCallback cb;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_turnReceivedDelta = true;
            cb = m_onDelta;
        }
        if (cb) cb(delta);
        return;
    }

    if (method == "turn/completed") {
        std::string status = "completed";
        std::string errMsg;
        if (params.contains("turn") && params["turn"].is_object()) {
            const auto &turn = params["turn"];
            status = turn.value("status", std::string("completed"));
            if (turn.contains("error") && turn["error"].is_object()) {
                errMsg = turn["error"].value("message", std::string());
            } else if (turn.contains("error") && turn["error"].is_string()) {
                errMsg = turn["error"].get<std::string>();
            }
        }
        TurnCompletedCallback cb;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_activeTurnId.clear();
            cb = m_onTurnCompleted;
        }
        if (cb) cb(status, errMsg);
        return;
    }

    if (method == "error") {
        std::string msg = params.value("message", std::string());
        if (msg.empty() && params.contains("error") && params["error"].is_object()) {
            msg = params["error"].value("message", std::string());
        }
        if (msg.empty()) return;
        ErrorCallback cb;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            cb = m_onError;
        }
        if (cb) cb(msg);
    }
}

} // namespace castor::runtime
