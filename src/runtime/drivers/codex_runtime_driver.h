#pragma once

#include "platform/process/win_job_object.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace castor::runtime {

// Zero-Qt driver managing `codex app-server --disable daemon_auto_start` inside a
// Win32 Job Object over newline-delimited stdio JSON-RPC pipes.
class CodexRuntimeDriver {
public:
    using DeltaCallback = std::function<void(const std::string &delta)>;
    using ThreadOpenedCallback = std::function<void(const std::string &threadId, const std::string &model)>;
    using TurnCompletedCallback = std::function<void(const std::string &status, const std::string &error)>;
    using ErrorCallback = std::function<void(const std::string &message)>;

    CodexRuntimeDriver();
    ~CodexRuntimeDriver();

    CodexRuntimeDriver(const CodexRuntimeDriver &) = delete;
    CodexRuntimeDriver &operator=(const CodexRuntimeDriver &) = delete;

    void setCallbacks(DeltaCallback onDelta,
                      ThreadOpenedCallback onThreadOpened,
                      TurnCompletedCallback onTurnCompleted,
                      ErrorCallback onError);

    bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    std::uint32_t processId() const noexcept { return m_pid.load(std::memory_order_acquire); }

    bool start(const std::string &workingDir, std::string &errorOut);
    bool sendPrompt(const std::string &workingDir,
                    const std::string &resumeThreadId,
                    const std::string &prompt,
                    std::string &errorOut);
    void interruptTurn();
    void stop();

    static bool resolveCodexInvocation(std::wstring &outProgram,
                                       std::vector<std::wstring> &outPrefixArgs,
                                       std::string &errorOut);

private:
    using ReplyHandler = std::function<void(const nlohmann::json &result, const nlohmann::json &error)>;

    void readerLoop();
    void handleLine(const std::string &line);
    void sendJsonLine(const nlohmann::json &obj);
    int sendRequest(const std::string &method, const nlohmann::json &params, ReplyHandler onReply);
    void sendNotification(const std::string &method, const nlohmann::json &params = nlohmann::json::object());
    void sendInitialize();
    void openOrResumeThread(const std::string &workDir, const std::string &resumeThreadId);
    void dispatchPendingPrompt();

    std::mutex m_stateMutex;
    std::mutex m_writeMutex;
    std::map<int, ReplyHandler> m_pendingReplies;
    int m_nextId = 1;

    std::string m_workingDir;
    std::string m_threadId;
    std::string m_resumeThreadId;
    std::string m_pendingPrompt;
    std::string m_activeTurnId;
    bool m_initialized = false;
    bool m_turnReceivedDelta = false;

    DeltaCallback m_onDelta;
    ThreadOpenedCallback m_onThreadOpened;
    TurnCompletedCallback m_onTurnCompleted;
    ErrorCallback m_onError;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopping{false};
    std::atomic<std::uint32_t> m_pid{0};
    std::thread m_readerThread;

#ifdef _WIN32
    castor::platform::WinJobObject m_job;
    HANDLE m_stdinWrite = INVALID_HANDLE_VALUE;
    HANDLE m_stdoutRead = INVALID_HANDLE_VALUE;
    HANDLE m_process = nullptr;
    HANDLE m_thread = nullptr;
#endif
};

} // namespace castor::runtime
