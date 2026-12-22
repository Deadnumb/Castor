#pragma once

#include "runtime/drivers/claude_driver.h"
#include "runtime/drivers/codex_driver.h"
#include "runtime/session_registry.h"

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace castor::runtime {

struct PromptRequest {
    std::string prompt;
    std::string provider; // "codex" | "claude"
    std::string cwd;
    std::string model;
    std::string effort;
    std::string approvalPolicy;
    std::string threadId;
};

// Test seam: replaces real driver construction so headless tests can drive
// streaming through the LineWriter/feeding hooks without spawning external binaries.
struct AgentDriverFactory {
    std::function<std::shared_ptr<CodexDriver>()> makeCodex;
    std::function<std::shared_ptr<ClaudeDriver>()> makeClaude;
};

/**
 * Runtime-owned pool of live agent chat sessions decoupled from any UI client.
 *
 * Each session id maps to an independent Codex/Claude driver instance so chat
 * turns keep streaming into the SessionRegistry event log while no pane is
 * mounted; reconnecting clients replay missed events by sequence number.
 */
class AgentSessionPool {
public:
    explicit AgentSessionPool(SessionRegistry &registry, AgentDriverFactory factory = {});
    ~AgentSessionPool();

    AgentSessionPool(const AgentSessionPool &) = delete;
    AgentSessionPool &operator=(const AgentSessionPool &) = delete;

    // Creates the registry session record on demand, ensures a driver for the
    // requested provider, and starts streaming a prompt turn.
    bool startPrompt(const std::string &sessionId, const PromptRequest &req, std::string &errorOut);
    bool interrupt(const std::string &sessionId);
    void stopSession(const std::string &sessionId);
    void stopAll();
    std::size_t activeDriverCount() const;

    // Resume token captured from thread-ready callbacks; empty before the first turn completes.
    std::string threadIdFor(const std::string &sessionId) const;

private:
    struct LiveAgentSession {
        std::string provider;
        std::shared_ptr<CodexDriver> codex;
        std::shared_ptr<ClaudeDriver> claude;
        std::string threadId;
        std::mutex stateMutex;
    };

    std::shared_ptr<LiveAgentSession> ensureSessionLocked(const std::string &sessionId,
                                                          const std::string &provider,
                                                          const PromptRequest &req);

    static void wireCodexCallbacks(CodexDriver &driver,
                                   const std::weak_ptr<LiveAgentSession> &live,
                                   SessionRegistry *registry,
                                   const std::string &sessionId);
    static void wireClaudeCallbacks(ClaudeDriver &driver,
                                    const std::weak_ptr<LiveAgentSession> &live,
                                    SessionRegistry *registry,
                                    const std::string &sessionId);

    SessionRegistry &m_registry;
    AgentDriverFactory m_factory;
    mutable std::mutex m_mutex;
    std::map<std::string, std::shared_ptr<LiveAgentSession>> m_sessions;
};

} // namespace castor::runtime
