#include "runtime/agent_session_pool.h"

#include <utility>
#include <vector>

namespace castor::runtime {

using castor::json::JsonValue;

namespace {

JsonValue toolCallToJson(const CodexDriver::ToolCallEvent &ev)
{
    JsonValue obj = JsonValue::object({
        {"id", ev.id},
        {"kind", ev.kind},
        {"title", ev.title},
        {"detail", ev.detail},
        {"output", ev.output},
        {"outputDelta", ev.outputDelta},
        {"status", ev.status},
        {"durationText", ev.durationText},
    });
    if (ev.hasExitCode) {
        obj["exitCode"] = ev.exitCode;
    }
    return obj;
}

// Maps a driver turn status onto the canonical registry session status vocabulary.
std::string mappedTurnStatus(const std::string &driverStatus, const std::string &errorDetail)
{
    if (driverStatus == "failed" || !errorDetail.empty()) return "failed";
    if (driverStatus == "interrupted") return "idle";
    return "completed";
}

} // namespace

void AgentSessionPool::wireCodexCallbacks(CodexDriver &driver,
                                          const std::weak_ptr<LiveAgentSession> &live,
                                          SessionRegistry *registry,
                                          const std::string &sessionId)
{
    driver.onThreadOpened = [live, registry, sessionId](const std::string &threadId, const std::string &model) {
        if (auto shared = live.lock()) {
            std::lock_guard<std::mutex> guard(shared->stateMutex);
            shared->threadId = threadId;
        }
        registry->appendEvent(sessionId, "agent.thread_ready",
                              JsonValue::object({{"threadId", threadId}, {"model", model}}));
    };
    driver.onTraceUpdated = [registry, sessionId](const std::string &icon, const std::string &text, const std::string &elapsedMs) {
        registry->appendEvent(sessionId, "agent.trace",
                              JsonValue::object({{"icon", icon}, {"text", text}, {"elapsedMs", elapsedMs}}));
    };
    driver.onDeltaReceived = [registry, sessionId](const std::string &delta) {
        registry->appendEvent(sessionId, "agent.delta", JsonValue::object({{"text", delta}}));
    };
    driver.onReasoningDelta = [registry, sessionId](const std::string &delta) {
        registry->appendEvent(sessionId, "agent.reasoning", JsonValue::object({{"text", delta}}));
    };
    driver.onToolCallUpdated = [registry, sessionId](const CodexDriver::ToolCallEvent &ev) {
        registry->appendEvent(sessionId, "agent.tool", toolCallToJson(ev));
    };
    driver.onNoticeEmitted = [registry, sessionId](const CodexDriver::NoticeEvent &ev) {
        registry->appendEvent(sessionId, "agent.notice",
                              JsonValue::object({{"severity", ev.severity},
                                                 {"text", ev.text},
                                                 {"willRetry", ev.willRetry}}));
    };
    driver.onTokenUsageUpdated =
        [registry, sessionId](std::int64_t inputTokens, std::int64_t outputTokens,
                              std::int64_t cachedInputTokens, std::int64_t reasoningOutputTokens,
                              std::int64_t totalTokens, std::int64_t modelContextWindow) {
            registry->appendEvent(sessionId, "agent.token_usage",
                                  JsonValue::object({
                                      {"inputTokens", inputTokens},
                                      {"outputTokens", outputTokens},
                                      {"cachedInputTokens", cachedInputTokens},
                                      {"reasoningOutputTokens", reasoningOutputTokens},
                                      {"totalTokens", totalTokens},
                                      {"modelContextWindow", modelContextWindow},
                                  }));
        };
    driver.onTurnCompleted = [registry, sessionId](const std::string &status, const std::string &errorDetail) {
        registry->updateStatus(sessionId, mappedTurnStatus(status, errorDetail));
        registry->appendEvent(sessionId, "agent.turn_completed",
                              JsonValue::object({{"status", status}, {"error", errorDetail}}));
    };
    driver.onErrorOccurred = [registry, sessionId](const std::string &message) {
        registry->appendEvent(sessionId, "agent.error", JsonValue::object({{"message", message}}));
    };
    driver.onProcessStopped = [registry, sessionId]() {
        registry->updateStatus(sessionId, "stopped");
        registry->appendEvent(sessionId, "agent.process_stopped", JsonValue::object({{"ok", true}}));
    };
}

void AgentSessionPool::wireClaudeCallbacks(ClaudeDriver &driver,
                                           const std::weak_ptr<LiveAgentSession> &live,
                                           SessionRegistry *registry,
                                           const std::string &sessionId)
{
    ClaudeDriver::Callbacks cb;
    cb.onThreadReady = [live, registry, sessionId](const std::string &threadId, const std::string &model) {
        if (auto shared = live.lock()) {
            std::lock_guard<std::mutex> guard(shared->stateMutex);
            shared->threadId = threadId;
        }
        registry->appendEvent(sessionId, "agent.thread_ready",
                              JsonValue::object({{"threadId", threadId}, {"model", model}}));
    };
    cb.onTurnStarted = [registry, sessionId]() {
        registry->appendEvent(sessionId, "agent.turn_started", JsonValue::object({{"ok", true}}));
    };
    cb.onTrace = [registry, sessionId](const std::string &icon, const std::string &text, const std::string &elapsedMs) {
        registry->appendEvent(sessionId, "agent.trace",
                              JsonValue::object({{"icon", icon}, {"text", text}, {"elapsedMs", elapsedMs}}));
    };
    cb.onDelta = [registry, sessionId](const std::string &delta) {
        registry->appendEvent(sessionId, "agent.delta", JsonValue::object({{"text", delta}}));
    };
    cb.onReasoningDelta = [registry, sessionId](const std::string &delta) {
        registry->appendEvent(sessionId, "agent.reasoning", JsonValue::object({{"text", delta}}));
    };
    cb.onToolEvent = [registry, sessionId](const ClaudeDriver::ToolCallEvent &ev) {
        JsonValue obj = JsonValue::object({
            {"id", ev.id},
            {"kind", ev.kind},
            {"title", ev.title},
            {"detail", ev.detail},
            {"output", ev.output},
            {"outputDelta", ev.outputDelta},
            {"status", ev.status},
            {"durationText", ev.durationText},
        });
        if (ev.hasExitCode) {
            obj["exitCode"] = ev.exitCode;
        }
        registry->appendEvent(sessionId, "agent.tool", std::move(obj));
    };
    cb.onNotice = [registry, sessionId](const ClaudeDriver::NoticeEvent &ev) {
        registry->appendEvent(sessionId, "agent.notice",
                              JsonValue::object({{"severity", ev.severity},
                                                 {"text", ev.text},
                                                 {"willRetry", ev.willRetry}}));
    };
    cb.onTokenUsage =
        [registry, sessionId](std::int64_t inputTokens, std::int64_t outputTokens,
                              std::int64_t cachedInputTokens, std::int64_t reasoningOutputTokens,
                              std::int64_t totalTokens, std::int64_t modelContextWindow) {
            registry->appendEvent(sessionId, "agent.token_usage",
                                  JsonValue::object({
                                      {"inputTokens", inputTokens},
                                      {"outputTokens", outputTokens},
                                      {"cachedInputTokens", cachedInputTokens},
                                      {"reasoningOutputTokens", reasoningOutputTokens},
                                      {"totalTokens", totalTokens},
                                      {"modelContextWindow", modelContextWindow},
                                  }));
        };
    cb.onTurnCompleted = [registry, sessionId](const std::string &status, const std::string &errorDetail) {
        registry->updateStatus(sessionId, mappedTurnStatus(status, errorDetail));
        registry->appendEvent(sessionId, "agent.turn_completed",
                              JsonValue::object({{"status", status}, {"error", errorDetail}}));
    };
    cb.onTurnFailed = [registry, sessionId](const std::string &errorDetail) {
        registry->updateStatus(sessionId, "failed");
        registry->appendEvent(sessionId, "agent.turn_completed",
                              JsonValue::object({{"status", std::string("failed")}, {"error", errorDetail}}));
    };
    cb.onError = [registry, sessionId](const std::string &message) {
        registry->appendEvent(sessionId, "agent.error", JsonValue::object({{"message", message}}));
    };
    cb.onProcessExited = [registry, sessionId]() {
        registry->updateStatus(sessionId, "stopped");
        registry->appendEvent(sessionId, "agent.process_stopped", JsonValue::object({{"ok", true}}));
    };
    driver.setCallbacks(std::move(cb));
}

std::string AgentSessionPool::threadIdFor(const std::string &sessionId) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) return {};
    std::lock_guard<std::mutex> guard(it->second->stateMutex);
    return it->second->threadId;
}

AgentSessionPool::AgentSessionPool(SessionRegistry &registry, AgentDriverFactory factory)
    : m_registry(registry)
    , m_factory(std::move(factory))
{
}

AgentSessionPool::~AgentSessionPool()
{
    stopAll();
}

std::shared_ptr<AgentSessionPool::LiveAgentSession> AgentSessionPool::ensureSessionLocked(
    const std::string &sessionId, const std::string &provider, const PromptRequest &req)
{
    auto it = m_sessions.find(sessionId);
    if (it != m_sessions.end() && it->second->provider == provider) {
        if (!req.approvalPolicy.empty()) {
            if (provider == "codex") {
                it->second->codex->setApprovalPolicy(req.approvalPolicy);
            } else {
                it->second->claude->setApprovalPolicy(req.approvalPolicy);
            }
        }
        return it->second;
    }
    if (it != m_sessions.end()) {
        // Provider switched: tear the old driver down before replacing the slot.
        if (it->second->codex) it->second->codex->stop();
        if (it->second->claude) it->second->claude->stop();
        m_sessions.erase(it);
    }

    auto liveSession = std::make_shared<LiveAgentSession>();
    liveSession->provider = provider;
    const std::weak_ptr<LiveAgentSession> weak = liveSession;
    SessionRegistry *registry = &m_registry;
    if (provider == "codex") {
        liveSession->codex = m_factory.makeCodex ? m_factory.makeCodex() : std::make_shared<CodexDriver>();
        wireCodexCallbacks(*liveSession->codex, weak, registry, sessionId);
        if (!req.approvalPolicy.empty()) liveSession->codex->setApprovalPolicy(req.approvalPolicy);
    } else {
        liveSession->claude = m_factory.makeClaude ? m_factory.makeClaude() : std::make_shared<ClaudeDriver>();
        wireClaudeCallbacks(*liveSession->claude, weak, registry, sessionId);
        if (!req.approvalPolicy.empty()) liveSession->claude->setApprovalPolicy(req.approvalPolicy);
    }
    m_sessions[sessionId] = liveSession;
    return liveSession;
}

bool AgentSessionPool::startPrompt(const std::string &sessionId, const PromptRequest &req, std::string &errorOut)
{
    errorOut.clear();
    const std::string provider = req.provider.empty() ? "codex" : req.provider;
    if (provider != "codex" && provider != "claude") {
        errorOut = "Unsupported provider: " + req.provider;
        return false;
    }
    if (req.prompt.empty()) {
        errorOut = "Prompt text is empty";
        return false;
    }

    if (!m_registry.getSession(sessionId).has_value()) {
        m_registry.createChatSession("Chat", {}, req.cwd, provider, sessionId);
    }

    std::shared_ptr<LiveAgentSession> liveSession;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        liveSession = ensureSessionLocked(sessionId, provider, req);
    }
    if (!req.threadId.empty()) {
        std::lock_guard<std::mutex> guard(liveSession->stateMutex);
        liveSession->threadId = req.threadId;
    }
    std::string resumeId;
    {
        std::lock_guard<std::mutex> guard(liveSession->stateMutex);
        resumeId = liveSession->threadId;
    }

    m_registry.updateStatus(sessionId, "running");
    m_registry.appendEvent(sessionId, "agent.prompt", JsonValue::object({
        {"text", req.prompt},
        {"provider", provider},
        {"cwd", req.cwd},
        {"model", req.model},
    }));

    const std::string workingDir = req.cwd.empty() ? "." : req.cwd;
    if (provider == "codex") {
        liveSession->codex->sendPrompt(workingDir, resumeId, req.prompt);
    } else {
        ClaudeDriver::TurnRequest turn;
        turn.workingDir = workingDir;
        turn.resumeSessionId = resumeId;
        turn.prompt = req.prompt;
        turn.model = req.model;
        turn.effort = req.effort;
        if (!liveSession->claude->startTurn(turn)) {
            errorOut = "Failed to start claude turn";
            return false;
        }
    }
    return true;
}

bool AgentSessionPool::interrupt(const std::string &sessionId)
{
    std::shared_ptr<LiveAgentSession> liveSession;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_sessions.find(sessionId);
        if (it == m_sessions.end()) return false;
        liveSession = it->second;
    }
    if (liveSession->codex) liveSession->codex->interruptTurn();
    if (liveSession->claude) liveSession->claude->cancelTurn();
    m_registry.appendEvent(sessionId, "agent.interrupt", JsonValue::object({{"ok", true}}));
    return true;
}

void AgentSessionPool::stopSession(const std::string &sessionId)
{
    std::shared_ptr<LiveAgentSession> liveSession;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_sessions.find(sessionId);
        if (it == m_sessions.end()) return;
        liveSession = std::move(it->second);
        m_sessions.erase(it);
    }
    if (liveSession->codex) liveSession->codex->stop();
    if (liveSession->claude) liveSession->claude->stop();
    m_registry.updateStatus(sessionId, "stopped");
}

void AgentSessionPool::stopAll()
{
    std::vector<std::shared_ptr<LiveAgentSession>> draining;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        draining.reserve(m_sessions.size());
        for (auto &kv : m_sessions) {
            draining.push_back(std::move(kv.second));
        }
        m_sessions.clear();
    }
    for (auto &liveSession : draining) {
        if (liveSession->codex) liveSession->codex->stop();
        if (liveSession->claude) liveSession->claude->stop();
    }
}

std::size_t AgentSessionPool::activeDriverCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sessions.size();
}

} // namespace castor::runtime
