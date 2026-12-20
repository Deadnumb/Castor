#include "agent_bridge.h"

#include "app/bridge/desktop_session_adapter.h"
#include "core/protocol/protocol_v2.h"
#include "core/storage/project_store.h"
#include "core/storage/session_store.h"
#include "core/text/markdown_renderer.h"
#include "platform/ipc/win_pipe_client.h"
#include "platform/process/process_tree.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPointer>
#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

castor::ipc::RpcCallResult callRuntimeRpc(const QString &dataDir,
                                          const QString &instance,
                                          std::string_view method,
                                          std::uint32_t connectTimeoutMs,
                                          std::uint32_t rpcTimeoutMs)
{
    castor::ipc::PipeEndpointConfig overrides;
    overrides.instance = instance.toUtf8().toStdString();
    overrides.dataDir = dataDir.toUtf8().toStdString();
    overrides.connectTimeoutMs = connectTimeoutMs;

    const castor::ipc::PipeEndpointConfig cfg = castor::ipc::resolveEndpointConfig(overrides);
    if (cfg.pipePath.empty() || cfg.token.empty()) {
        return {};
    }

    castor::ipc::WinPipeClient client(cfg);
    std::string err;
    if (!client.connect(err) || !client.hello("castor-shell", err, 1000)) {
        return {};
    }
    return client.rpcCall(method, nlohmann::json::object(), rpcTimeoutMs);
}

struct AtomicFlagGuard {
    std::atomic<bool> &flag;
    ~AtomicFlagGuard() { flag.store(false); }
};

} // namespace

AgentBridge::AgentBridge(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_dataDir(dataDir)
    , m_projectStore(std::make_unique<ProjectStore>(dataDir))
    , m_sessionStore(std::make_unique<SessionStore>(dataDir))
    , m_runtime(std::make_unique<DesktopSessionAdapter>(m_projectStore.get(), m_sessionStore.get()))
{
    connect(m_projectStore.get(), &ProjectStore::workspaceChanged, this, &AgentBridge::workspaceChanged);
    connect(m_projectStore.get(), &ProjectStore::projectsChanged, this, &AgentBridge::projectsChanged);
    connect(m_projectStore.get(), &ProjectStore::projectFilesChanged, this, &AgentBridge::projectFilesChanged);
    connect(m_projectStore.get(), &ProjectStore::gitChanged, this, &AgentBridge::gitChanged);

    connect(m_runtime.get(), &DesktopSessionAdapter::modelChanged, this, [this]() {
        const QString sid = m_runtime->activeSessionId();
        if (!sid.isEmpty()) {
            const QString hint = !m_runtime->activeModel().isEmpty()
                ? m_runtime->activeModel()
                : m_runtime->activeProvider();
            m_projectStore->setSessionVendor(sid, hint);
        }
        emit modelChanged();
    });
    connect(m_runtime.get(), &DesktopSessionAdapter::sessionChanged, this, &AgentBridge::sessionChanged);
    connect(m_runtime.get(), &DesktopSessionAdapter::streamingChanged, this, [this]() {
        const bool nowStreaming = m_runtime->streaming();
        if (nowStreaming) {
            m_wasStreaming = true;
            m_lastStreamingSessionId = m_runtime->activeSessionId();
            if (!m_lastStreamingSessionId.isEmpty()) {
                const QString hint = !m_runtime->activeModel().isEmpty()
                    ? m_runtime->activeModel()
                    : m_runtime->activeProvider();
                m_projectStore->setSessionVendor(m_lastStreamingSessionId, hint);
                m_projectStore->setSessionStatus(m_lastStreamingSessionId, QStringLiteral("running"));
            }
        } else if (m_wasStreaming) {
            m_wasStreaming = false;
            const QString targetId = m_lastStreamingSessionId;
            m_lastStreamingSessionId.clear();
            if (!targetId.isEmpty()) {
                QString nextStatus = QStringLiteral("idle");
                if (targetId == m_runtime->activeSessionId()) {
                    const QVariantList msgs = m_runtime->messages();
                    if (!msgs.isEmpty()) {
                        const QString lastKind = msgs.last().toMap().value(QStringLiteral("kind")).toString();
                        if (lastKind == QLatin1String("turn.error")) {
                            nextStatus = QStringLiteral("failed");
                        } else if (lastKind == QLatin1String("turn.assistant.completed")) {
                            nextStatus = QStringLiteral("completed");
                        }
                    }
                }
                m_projectStore->setSessionStatus(targetId, nextStatus);
            }
        }
        emit streamingChanged();
    });
    connect(m_runtime.get(), &DesktopSessionAdapter::messagesChanged, this, &AgentBridge::messagesChanged);

    m_projectStore->load();
    m_runtime->restoreActiveSession();
}

AgentBridge::~AgentBridge()
{
    m_shuttingDown.store(true);
    if (m_runtimeSpawnThread.joinable()) {
        m_runtimeSpawnThread.join();
    }
    if (m_runtimeStopThread.joinable()) {
        m_runtimeStopThread.join();
    }
}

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
}

bool AgentBridge::streaming() const { return m_runtime->streaming(); }
QVariantList AgentBridge::projects() const { return m_projectStore->projects(); }
QVariantList AgentBridge::messages() const { return m_runtime->messages(); }
QVariantList AgentBridge::projectFiles() const { return m_projectStore->projectFiles(); }
QString AgentBridge::fileBrowserRelPath() const { return m_projectStore->fileBrowserRelPath(); }
int AgentBridge::gitDirtyCount() const { return m_projectStore->gitDirtyCount(); }
QString AgentBridge::gitBranch() const { return m_projectStore->gitBranch(); }
QVariantList AgentBridge::gitChangedFiles() const { return m_projectStore->gitChangedFiles(); }
QVariantList AgentBridge::gitCommits() const { return m_projectStore->gitCommits(); }

QString AgentBridge::openProjectFolder(const QString &folderPath) { return m_projectStore->openProjectFolder(folderPath); }
void AgentBridge::removeProject(const QString &projectId) { m_projectStore->removeProject(projectId); }
void AgentBridge::setProjectAppearance(const QString &projectId, const QString &iconName, int colorIndex)
{
    m_projectStore->setProjectAppearance(projectId, iconName, colorIndex);
}
void AgentBridge::selectProject(const QString &projectId) { m_projectStore->selectProject(projectId); }
void AgentBridge::selectSession(const QString &sessionId) { m_runtime->selectSession(sessionId); }
QString AgentBridge::startNewTask(const QString &projectId, const QString &provider)
{
    const QString sid = m_runtime->startNewTask(projectId, provider);
    if (!sid.isEmpty()) {
        const QString hint = !provider.trimmed().isEmpty()
            ? provider
            : (!m_runtime->activeProvider().isEmpty() ? m_runtime->activeProvider() : m_runtime->activeModel());
        m_projectStore->setSessionVendor(sid, hint);
    }
    return sid;
}
void AgentBridge::setSessionStatus(const QString &sessionId, const QString &status)
{
    m_projectStore->setSessionStatus(sessionId, status);
}
void AgentBridge::setSessionVendor(const QString &sessionId, const QString &vendor)
{
    m_projectStore->setSessionVendor(sessionId, vendor);
}

void AgentBridge::refreshGitStatus() { m_projectStore->refreshGitStatus(); }
QString AgentBridge::commitAllChanges(const QString &message) { return m_projectStore->commitAllChanges(message); }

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

bool AgentBridge::ensureRuntimeDaemon()
{
    if (m_shuttingDown.load()) {
        return false;
    }
    // Single-flight guard coalesces concurrent spawn calls into one background attempt.
    bool expected = false;
    if (!m_runtimeSpawnInFlight.compare_exchange_strong(expected, true)) {
        return false;
    }
    if (m_runtimeSpawnThread.joinable()) {
        m_runtimeSpawnThread.join();
    }

    const QString instance = m_dataDir.isEmpty() ? QStringLiteral("default") : QStringLiteral("sandbox");
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString dataDirCopy = m_dataDir;

    QPointer<AgentBridge> self(this);
    m_runtimeSpawnThread = std::thread([this, self, instance, appDir, dataDirCopy]() {
        AtomicFlagGuard guard{m_runtimeSpawnInFlight};
        int pid = 0;
        bool connected = false;

        if (const auto status = callRuntimeRpc(dataDirCopy, instance, "runtime.status", 500, 1500);
            status.ok) {
            pid = status.result.value("pid", 0);
            connected = true;
        } else if (!m_shuttingDown.load()) {
            QString runtimeExe = QDir(appDir).filePath(QStringLiteral("castor-runtime.exe"));
            if (!QFileInfo::exists(runtimeExe)) {
                runtimeExe = QDir(appDir).filePath(QStringLiteral("castor-runtime"));
            }
            if (QFileInfo::exists(runtimeExe)) {
                std::vector<std::string> args{"--instance", instance.toUtf8().toStdString()};
                if (!dataDirCopy.isEmpty()) {
                    args.emplace_back("--data-dir");
                    args.push_back(dataDirCopy.toUtf8().toStdString());
                }
                std::string spawnErr;
                // Pin daemon working directory to the application binary directory.
                if (castor::platform::spawnDetachedProcess(
                        std::filesystem::path(runtimeExe.toStdWString()),
                        args,
                        std::filesystem::path(QDir::toNativeSeparators(appDir).toStdWString()),
                        spawnErr)) {
                    for (int attempt = 0; attempt < 25 && !m_shuttingDown.load(); ++attempt) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(40));
                        if (m_shuttingDown.load()) break;
                        const auto res =
                            callRuntimeRpc(dataDirCopy, instance, "runtime.status", 500, 1500);
                        if (res.ok) {
                            pid = res.result.value("pid", 0);
                            connected = true;
                            break;
                        }
                    }
                }
            }
        }

        if (m_shuttingDown.load() || !self) return;
        QMetaObject::invokeMethod(self, [self, connected, pid]() {
            if (!self) return;
            if (self->m_runtimeConnected != connected || self->m_runtimePid != pid) {
                self->m_runtimeConnected = connected;
                self->m_runtimePid = pid;
                emit self->runtimeStateChanged();
            }
        }, Qt::QueuedConnection);
    });
    return true;
}

bool AgentBridge::stopBackgroundRuntime()
{
    const QString instance = m_dataDir.isEmpty() ? QStringLiteral("default") : QStringLiteral("sandbox");
    const bool stopped = callRuntimeRpc(m_dataDir, instance, "runtime.stop", 800, 2000).ok;
    if (stopped) {
        m_runtimeConnected = false;
        m_runtimePid = 0;
        emit runtimeStateChanged();
    }
    return stopped;
}

void AgentBridge::stopBackgroundRuntimeAsync()
{
    if (m_shuttingDown.load()) {
        return;
    }
    bool expected = false;
    if (!m_runtimeStopInFlight.compare_exchange_strong(expected, true)) {
        return;
    }
    if (m_runtimeStopThread.joinable()) {
        m_runtimeStopThread.join();
    }

    const QString instance = m_dataDir.isEmpty() ? QStringLiteral("default") : QStringLiteral("sandbox");
    const QString dataDirCopy = m_dataDir;
    QPointer<AgentBridge> self(this);
    m_runtimeStopThread = std::thread([this, self, dataDirCopy, instance]() {
        AtomicFlagGuard guard{m_runtimeStopInFlight};
        const bool stopped = callRuntimeRpc(dataDirCopy, instance, "runtime.stop", 800, 2000).ok;
        if (m_shuttingDown.load() || !self) return;
        QMetaObject::invokeMethod(self, [self, stopped]() {
            if (!self) return;
            if (stopped) {
                self->m_runtimeConnected = false;
                self->m_runtimePid = 0;
                emit self->runtimeStateChanged();
            }
            emit self->runtimeStopFinished(stopped);
        }, Qt::QueuedConnection);
    });
}
