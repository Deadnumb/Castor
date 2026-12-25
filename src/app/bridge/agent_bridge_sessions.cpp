#include "app/bridge/agent_bridge.h"

#include "app/bridge/agent_cli_registry.h"
#include "app/bridge/agent_discovery.h"
#include "app/bridge/desktop_session_adapter.h"

QVariantList AgentBridge::agentCliList() const { return m_cliRegistry->entries(); }
bool AgentBridge::agentCliScanning() const { return m_cliRegistry->scanning(); }
QString AgentBridge::agentPlatformTag() const { return m_cliRegistry->platformTag(); }
QString AgentBridge::streamingSessionId() const { return m_runtime->streamingSessionId(); }

QObject *AgentBridge::sessionMessageModel(const QString &sessionId)
{
    return m_runtime->sessionMessageModel(sessionId);
}

bool AgentBridge::isSessionStreaming(const QString &sessionId) const
{
    return m_runtime->isSessionStreaming(sessionId);
}

QString AgentBridge::sessionMessageTextAt(const QString &sessionId, int row) const
{
    return m_runtime->sessionMessageTextAt(sessionId, row);
}

QString AgentBridge::sessionProvider(const QString &sessionId) const
{
    return m_runtime->sessionProvider(sessionId);
}

void AgentBridge::sendUserMessageToSession(const QString &sessionId, const QString &prompt)
{
    m_runtime->sendUserMessageToSession(sessionId, prompt);
}

void AgentBridge::stopStreamingForSession(const QString &sessionId)
{
    m_runtime->stopStreamingForSession(sessionId);
}

void AgentBridge::refreshAgentCliList()
{
    m_cliRegistry->refreshAsync();
    m_discovery->refreshAsync();
}

void AgentBridge::setAgentCliOverride(const QString &agentId,
                                      const QString &customCommand,
                                      const QString &extraArgs,
                                      const QString &envText)
{
    m_cliRegistry->setOverride(agentId, customCommand, extraArgs, envText);
    m_discovery->refreshAsync();
}

void AgentBridge::resetAgentCliOverride(const QString &agentId)
{
    m_cliRegistry->resetOverride(agentId);
    m_discovery->refreshAsync();
}

void AgentBridge::applyAllAgentCliOverrides()
{
    for (const QString &id : {QStringLiteral("codex"), QStringLiteral("claude")}) {
        const AgentCliOverride ov = m_cliRegistry->overrideFor(id);
        m_runtime->setAgentCommandOverride(id, ov.customCommand, AgentCliRegistry::splitArgs(ov.extraArgs));
    }
}
