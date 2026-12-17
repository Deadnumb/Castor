#include "agent_bridge.h"

#include "core/markdown_renderer.h"
#include "core/project_store.h"
#include "core/session_store.h"
#include "runtime/agent_runtime.h"

#include <QClipboard>
#include <QGuiApplication>

AgentBridge::AgentBridge(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_projectStore(std::make_unique<ProjectStore>(dataDir))
    , m_sessionStore(std::make_unique<SessionStore>(dataDir))
    , m_runtime(std::make_unique<AgentRuntime>(m_projectStore.get(), m_sessionStore.get()))
{
    connect(m_projectStore.get(), &ProjectStore::workspaceChanged, this, &AgentBridge::workspaceChanged);
    connect(m_projectStore.get(), &ProjectStore::projectsChanged, this, &AgentBridge::projectsChanged);
    connect(m_projectStore.get(), &ProjectStore::projectFilesChanged, this, &AgentBridge::projectFilesChanged);

    connect(m_runtime.get(), &AgentRuntime::modelChanged, this, &AgentBridge::modelChanged);
    connect(m_runtime.get(), &AgentRuntime::sessionChanged, this, &AgentBridge::sessionChanged);
    connect(m_runtime.get(), &AgentRuntime::streamingChanged, this, &AgentBridge::streamingChanged);
    connect(m_runtime.get(), &AgentRuntime::messagesChanged, this, &AgentBridge::messagesChanged);

    m_projectStore->load();
    m_runtime->restoreActiveSession();
}

AgentBridge::~AgentBridge() = default;

QString AgentBridge::workspaceName() const { return m_projectStore->activeProjectName(); }
void AgentBridge::setWorkspaceName(const QString &name) { m_projectStore->setActiveProjectName(name); }

QString AgentBridge::workspacePath() const { return m_projectStore->activeProjectPath(); }
void AgentBridge::setWorkspacePath(const QString &path) { m_projectStore->setActiveProjectPath(path); }

QString AgentBridge::activeProjectId() const { return m_projectStore->activeProjectId(); }

QString AgentBridge::activeModel() const { return m_runtime->activeModel(); }
void AgentBridge::setActiveModel(const QString &model) { m_runtime->setActiveModel(model); }

QString AgentBridge::activeProvider() const { return m_runtime->activeProvider(); }
QString AgentBridge::activeSessionId() const { return m_runtime->activeSessionId(); }
QString AgentBridge::activeSessionTitle() const { return m_runtime->activeSessionTitle(); }
bool AgentBridge::sessionLive() const { return m_runtime->sessionLive(); }

void AgentBridge::setDarkMode(bool dark)
{
    if (m_darkMode == dark) return;
    m_darkMode = dark;
    emit darkModeChanged();
    emit docChanged();
}

bool AgentBridge::streaming() const { return m_runtime->streaming(); }
QVariantList AgentBridge::projects() const { return m_projectStore->projects(); }
QVariantList AgentBridge::messages() const { return m_runtime->messages(); }
QVariantList AgentBridge::projectFiles() const { return m_projectStore->projectFiles(); }
QString AgentBridge::fileBrowserRelPath() const { return m_projectStore->fileBrowserRelPath(); }

QString AgentBridge::openProjectFolder(const QString &folderPath) { return m_projectStore->openProjectFolder(folderPath); }
void AgentBridge::removeProject(const QString &projectId) { m_projectStore->removeProject(projectId); }
void AgentBridge::setProjectAppearance(const QString &projectId, const QString &iconName, int colorIndex)
{
    m_projectStore->setProjectAppearance(projectId, iconName, colorIndex);
}
void AgentBridge::selectProject(const QString &projectId) { m_projectStore->selectProject(projectId); }
void AgentBridge::selectSession(const QString &sessionId) { m_runtime->selectSession(sessionId); }
QString AgentBridge::startNewTask(const QString &projectId) { return m_runtime->startNewTask(projectId); }

void AgentBridge::browseProjectSubdir(const QString &relPath) { m_projectStore->browseSubdir(relPath); }
void AgentBridge::browseProjectUp() { m_projectStore->browseUp(); }
void AgentBridge::refreshProjectFiles() { m_projectStore->refreshFiles(); }

QVariantMap AgentBridge::readFileDocument(const QString &absFilePath) const
{
    return m_projectStore->readFileDocument(absFilePath, m_darkMode);
}

QVariantList AgentBridge::renderMarkdownBlocks(const QString &markdown) const
{
    return MarkdownRenderer::parseMarkdownBlocks(markdown, m_darkMode, m_projectStore->activeProjectPath());
}

void AgentBridge::copyToClipboard(const QString &text) const
{
    if (QClipboard *cb = QGuiApplication::clipboard()) {
        cb->setText(text);
    }
}

void AgentBridge::sendUserMessage(const QString &prompt) { m_runtime->sendUserMessage(prompt); }
void AgentBridge::stopStreaming() { m_runtime->stopStreaming(); }
