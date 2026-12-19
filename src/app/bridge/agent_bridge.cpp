#include "agent_bridge.h"

#include "core/protocol/protocol_v2.h"
#include "core/storage/project_store.h"
#include "core/storage/session_store.h"
#include "core/text/markdown_renderer.h"
#include "platform/ipc/win_pipe_client.h"
#include "runtime/agent_runtime.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QStandardPaths>
#include <chrono>
#include <thread>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

QString runtimeManifestPath(const QString &dataDir, const QString &instance)
{
    QString base = dataDir;
    if (base.isEmpty()) {
        base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
        if (!base.isEmpty()) {
            base = QDir(base).filePath(QStringLiteral("Castor"));
        }
    }
    return QDir(base).filePath(QStringLiteral("runtime-%1.json").arg(instance));
}

bool loadManifestEndpoint(const QString &manifestPath, std::string &pipeOut, std::string &tokenOut)
{
    QFile f(manifestPath);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return false;
    const QJsonObject obj = doc.object();
    const QString pipe = obj.value(QStringLiteral("pipe")).toString();
    const QString token = obj.value(QStringLiteral("token")).toString();
    if (pipe.isEmpty() || token.isEmpty()) return false;
    pipeOut = pipe.toStdString();
    tokenOut = token.toStdString();
    return true;
}

bool probeRuntimeStatus(const std::string &pipe, const std::string &token, int &pidOut)
{
    castor::ipc::PipeEndpointConfig cfg;
    cfg.pipePath = pipe;
    cfg.token = token;
    cfg.connectTimeoutMs = 500;
    castor::ipc::WinPipeClient client(cfg);
    std::string err;
    if (!client.connect(err) || !client.hello("castor-shell", err, 1000)) {
        return false;
    }
    const auto res = client.rpcCall("runtime.status", nlohmann::json::object(), 1500);
    if (!res.ok) return false;
    pidOut = res.result.value("pid", 0);
    return true;
}

struct AtomicFlagGuard {
    std::atomic<bool> &flag;
    ~AtomicFlagGuard() { flag.store(false); }
};

bool sendRuntimeStopRpc(const QString &manifestPath)
{
    std::string pipe;
    std::string token;
    if (!loadManifestEndpoint(manifestPath, pipe, token)) {
        return false;
    }

    castor::ipc::PipeEndpointConfig cfg;
    cfg.pipePath = pipe;
    cfg.token = token;
    cfg.connectTimeoutMs = 800;
    castor::ipc::WinPipeClient client(cfg);
    std::string err;
    if (!client.connect(err) || !client.hello("castor-shell", err, 1000)) {
        return false;
    }
    const auto res = client.rpcCall("runtime.stop", nlohmann::json::object(), 2000);
    return res.ok;
}

} // namespace

AgentBridge::AgentBridge(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_dataDir(dataDir)
    , m_projectStore(std::make_unique<ProjectStore>(dataDir))
    , m_sessionStore(std::make_unique<SessionStore>(dataDir))
    , m_runtime(std::make_unique<AgentRuntime>(m_projectStore.get(), m_sessionStore.get()))
{
    connect(m_projectStore.get(), &ProjectStore::workspaceChanged, this, &AgentBridge::workspaceChanged);
    connect(m_projectStore.get(), &ProjectStore::projectsChanged, this, &AgentBridge::projectsChanged);
    connect(m_projectStore.get(), &ProjectStore::projectFilesChanged, this, &AgentBridge::projectFilesChanged);
    connect(m_projectStore.get(), &ProjectStore::gitChanged, this, &AgentBridge::gitChanged);

    connect(m_runtime.get(), &AgentRuntime::modelChanged, this, [this]() {
        const QString sid = m_runtime->activeSessionId();
        if (!sid.isEmpty()) {
            const QString hint = !m_runtime->activeModel().isEmpty()
                ? m_runtime->activeModel()
                : m_runtime->activeProvider();
            m_projectStore->setSessionVendor(sid, hint);
        }
        emit modelChanged();
    });
    connect(m_runtime.get(), &AgentRuntime::sessionChanged, this, &AgentBridge::sessionChanged);
    connect(m_runtime.get(), &AgentRuntime::streamingChanged, this, [this]() {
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
    connect(m_runtime.get(), &AgentRuntime::messagesChanged, this, &AgentBridge::messagesChanged);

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
    const QString manifestPath = runtimeManifestPath(m_dataDir, instance);
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString dataDirCopy = m_dataDir;

    QPointer<AgentBridge> self(this);
    m_runtimeSpawnThread = std::thread([this, self, instance, manifestPath, appDir, dataDirCopy]() {
        AtomicFlagGuard guard{m_runtimeSpawnInFlight};
        std::string pipe;
        std::string token;
        int pid = 0;
        bool connected = false;

        if (loadManifestEndpoint(manifestPath, pipe, token) && probeRuntimeStatus(pipe, token, pid)) {
            connected = true;
        } else if (!m_shuttingDown.load()) {
#ifdef Q_OS_WIN
            const QString runtimeExe = QDir(appDir).filePath(QStringLiteral("castor-runtime.exe"));
            if (QFileInfo::exists(runtimeExe)) {
                QString cmdLine = QStringLiteral("\"%1\" --instance \"%2\"").arg(runtimeExe, instance);
                if (!dataDirCopy.isEmpty()) {
                    cmdLine += QStringLiteral(" --data-dir \"%1\"").arg(dataDirCopy);
                }
                std::wstring wideCmd = cmdLine.toStdWString();
                // Pin daemon working directory to the application binary directory.
                const std::wstring wideAppDir = QDir::toNativeSeparators(appDir).toStdWString();
                STARTUPINFOW si{};
                si.cb = sizeof(si);
                PROCESS_INFORMATION pi{};
                if (CreateProcessW(
                        nullptr,
                        wideCmd.data(),
                        nullptr,
                        nullptr,
                        FALSE,
                        DETACHED_PROCESS | CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
                        nullptr,
                        wideAppDir.empty() ? nullptr : wideAppDir.c_str(),
                        &si,
                        &pi)) {
                    CloseHandle(pi.hThread);
                    CloseHandle(pi.hProcess);
                    for (int attempt = 0; attempt < 25 && !m_shuttingDown.load(); ++attempt) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(40));
                        if (m_shuttingDown.load()) break;
                        if (loadManifestEndpoint(manifestPath, pipe, token)
                            && probeRuntimeStatus(pipe, token, pid)) {
                            connected = true;
                            break;
                        }
                    }
                }
            }
#endif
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
    const QString manifestPath = runtimeManifestPath(m_dataDir, instance);
    const bool stopped = sendRuntimeStopRpc(manifestPath);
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
    const QString manifestPath = runtimeManifestPath(m_dataDir, instance);
    QPointer<AgentBridge> self(this);
    m_runtimeStopThread = std::thread([this, self, manifestPath]() {
        AtomicFlagGuard guard{m_runtimeStopInFlight};
        const bool stopped = sendRuntimeStopRpc(manifestPath);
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
