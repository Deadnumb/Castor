#include "agent_bridge.h"

#include "app/bridge/agent_cli_registry.h"
#include "app/bridge/agent_discovery.h"
#include "app/bridge/desktop_session_adapter.h"
#include "core/git/git_client.h"
#include "core/protocol/protocol_v2.h"
#include "core/storage/project_store.h"
#include "core/storage/session_store.h"
#include "core/text/markdown_renderer.h"
#include "platform/ipc/local_ipc.h"
#include "platform/process/process_tree.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>
#include <chrono>
#include <cmath>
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

    auto client = castor::ipc::createLocalIpcClient(cfg);
    std::string err;
    if (!client->connect(err) || !client->hello("castor-shell", err, 1000)) {
        return {};
    }
    return client->rpcCall(method, castor::json::JsonValue::object(), rpcTimeoutMs);
}

struct AtomicFlagGuard {
    std::atomic<bool> &flag;
    ~AtomicFlagGuard() { flag.store(false); }
};

constexpr int kDefaultContextLimitTokens = 200000;
constexpr int kBaselineSystemOverheadTokens = 1600;

QString normalizeApprovalPolicyValue(const QString &raw)
{
    const QString s = raw.trimmed().toLower();
    // Exactly two policies exist (passthrough and full-auto); a detected "auto-edit"
    // from an agent's own configuration maps onto the passthrough mode.
    if (s == QLatin1String("auto-edit")) {
        return QLatin1String("on-request");
    }
    if (s == QLatin1String("on-request") || s == QLatin1String("never")) {
        return s;
    }
    return QString();
}

int estimateTextTokens(const QString &text)
{
    if (text.isEmpty()) return 0;
    double asciiChars = 0.0;
    double wideChars = 0.0;
    for (const QChar ch : text) {
        if (ch.unicode() <= 0x7F) {
            asciiChars += 1.0;
        } else {
            wideChars += 1.0;
        }
    }
    return static_cast<int>(std::ceil(asciiChars / 3.5 + wideChars / 1.5));
}

bool lookupCatalogModel(const QVariantList &catalog,
                        const QString &providerId,
                        const QString &modelId,
                        QString *outLabel,
                        QStringList *outEfforts,
                        QString *outDefaultEffort,
                        int *outContextWindow)
{
    for (const QVariant &pv : catalog) {
        const QVariantMap prov = pv.toMap();
        const QString pid = prov.value(QStringLiteral("id")).toString();
        if (!providerId.isEmpty() && pid.compare(providerId, Qt::CaseInsensitive) != 0) {
            continue;
        }
        const QVariantList models = prov.value(QStringLiteral("models")).toList();
        for (const QVariant &mv : models) {
            const QVariantMap mod = mv.toMap();
            const QString mid = mod.value(QStringLiteral("id")).toString();
            if (mid.compare(modelId, Qt::CaseInsensitive) != 0) {
                continue;
            }
            if (outLabel) *outLabel = mod.value(QStringLiteral("label")).toString();
            if (outEfforts) *outEfforts = mod.value(QStringLiteral("efforts")).toStringList();
            if (outDefaultEffort) *outDefaultEffort = mod.value(QStringLiteral("defaultEffort")).toString();
            if (outContextWindow) {
                bool ok = false;
                const int cw = mod.value(QStringLiteral("contextWindow")).toInt(&ok);
                *outContextWindow = (ok && cw > 0) ? cw : kDefaultContextLimitTokens;
            }
            return true;
        }
    }
    return false;
}

} // namespace

AgentBridge::AgentBridge(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_dataDir(dataDir)
    , m_projectStore(std::make_unique<ProjectStore>(dataDir))
    , m_sessionStore(std::make_unique<SessionStore>(dataDir))
    , m_discovery(std::make_unique<AgentDiscovery>(dataDir))
    , m_cliRegistry(std::make_unique<AgentCliRegistry>(dataDir))
    , m_runtime(std::make_unique<DesktopSessionAdapter>(m_projectStore.get(), m_sessionStore.get()))
{
    connect(m_projectStore.get(), &ProjectStore::workspaceChanged, this, [this]() {
        m_runtime->setRenderContext(m_darkMode, m_projectStore->activeProjectPath());
        emit workspaceChanged();
    });
    connect(m_projectStore.get(), &ProjectStore::projectsChanged, this, &AgentBridge::projectsChanged);
    connect(m_projectStore.get(), &ProjectStore::activeWorkspaceChanged, this, &AgentBridge::activeWorkspaceChanged);
    connect(m_projectStore.get(), &ProjectStore::workspacesChanged, this, &AgentBridge::workspacesChanged);
    connect(m_projectStore.get(), &ProjectStore::projectFilesChanged, this, &AgentBridge::projectFilesChanged);
    connect(m_projectStore.get(), &ProjectStore::gitChanged, this, &AgentBridge::gitChanged);

    connect(m_discovery.get(), &AgentDiscovery::catalogChanged, this, [this]() {
        applyDefaultDiscoveredModelIfUnset();
        m_cliRegistry->syncModelCounts(m_discovery->catalog());
        recalculateContextUsage();
        emit agentCatalogChanged();
    });
    connect(m_cliRegistry.get(), &AgentCliRegistry::entriesChanged, this, &AgentBridge::agentCliListChanged);
    connect(m_cliRegistry.get(), &AgentCliRegistry::scanningChanged, this, &AgentBridge::agentCliScanningChanged);
    connect(m_cliRegistry.get(), &AgentCliRegistry::overrideChanged, this, [this](const QString &) { applyAllAgentCliOverrides(); });
    connect(m_discovery.get(), &AgentDiscovery::loadingChanged, this, &AgentBridge::agentCatalogLoadingChanged);
    connect(m_discovery.get(), &AgentDiscovery::approvalPolicyDetected, this, [this](const QString &policy) {
        if (m_hasPersistedApprovalPolicy) return;
        const QString norm = normalizeApprovalPolicyValue(policy);
        if (!norm.isEmpty() && m_approvalPolicy != norm) {
            m_approvalPolicy = norm;
            emit approvalPolicyChanged();
        }
    });

    connect(m_runtime.get(), &DesktopSessionAdapter::modelChanged, this, [this]() {
        const QString sid = m_runtime->activeSessionId();
        if (!sid.isEmpty()) {
            const QString hint = !m_runtime->activeProvider().isEmpty()
                ? m_runtime->activeProvider()
                : m_runtime->activeModel();
            m_projectStore->setSessionVendor(sid, hint);
        }
        recalculateContextUsage();
        emit modelChanged();
    });
    connect(m_runtime.get(), &DesktopSessionAdapter::sessionChanged, this, [this]() {
        recalculateContextUsage();
        emit sessionChanged();
    });
    connect(m_runtime.get(), &DesktopSessionAdapter::draftSessionMaterialized,
            this, &AgentBridge::draftSessionMaterialized);
    connect(m_runtime.get(), &DesktopSessionAdapter::streamingChanged, this, [this]() {
        const bool nowStreaming = m_runtime->streaming();
        if (nowStreaming) {
            m_wasStreaming = true;
            m_lastStreamingSessionId = !m_runtime->streamingSessionId().isEmpty()
                ? m_runtime->streamingSessionId() : m_runtime->activeSessionId();
            if (!m_lastStreamingSessionId.isEmpty()) {
                const QString hint = !m_runtime->activeProvider().isEmpty()
                    ? m_runtime->activeProvider() : m_runtime->activeModel();
                m_projectStore->setSessionVendor(m_lastStreamingSessionId, hint);
                m_projectStore->setSessionStatus(m_lastStreamingSessionId, QStringLiteral("running"));
            }
        } else if (m_wasStreaming) {
            m_wasStreaming = false;
            const QString targetId = m_lastStreamingSessionId;
            m_lastStreamingSessionId.clear();
            if (!targetId.isEmpty()) {
                QString nextStatus = QStringLiteral("idle");
                if (ChatMessageModel *sm = m_runtime->sessionMessageModel(targetId); sm && sm->count() > 0) {
                    const QString lastKind = sm->messageAt(sm->count() - 1).value(QStringLiteral("kind")).toString();
                    if (lastKind == QLatin1String("turn.error")) nextStatus = QStringLiteral("failed");
                    else if (lastKind == QLatin1String("turn.assistant.completed")) nextStatus = QStringLiteral("completed");
                }
                m_projectStore->setSessionStatus(targetId, nextStatus);
            }
        }
        emit streamingChanged();
    });
    m_contextRecalcTimer.setSingleShot(true);
    m_contextRecalcTimer.setInterval(350);
    connect(&m_contextRecalcTimer, &QTimer::timeout, this, &AgentBridge::recalculateContextUsage);
    connect(m_runtime.get(), &DesktopSessionAdapter::tokenUsageUpdated, this, [this]() {
        recalculateContextUsage();
    });

    connect(m_runtime.get(), &DesktopSessionAdapter::messagesChanged, this, [this]() {
        recalculateContextUsage();
        emit messagesChanged();
    });
    connect(m_runtime.get(), &DesktopSessionAdapter::streamMetricsChanged, this, [this]() {
        if (!m_contextRecalcTimer.isActive()) {
            m_contextRecalcTimer.start();
        }
    });

    loadAgentPrefs();
    if (!m_hasPersistedApprovalPolicy) {
        const QString detected = normalizeApprovalPolicyValue(m_discovery->detectedApprovalPolicy());
        if (!detected.isEmpty()) {
            m_approvalPolicy = detected;
        }
    }
    m_runtime->setApprovalPolicy(m_approvalPolicy);

    m_projectStore->load();
    m_runtime->setRenderContext(m_darkMode, m_projectStore->activeProjectPath());
    applyAllAgentCliOverrides();
    m_runtime->restoreActiveSession();
    applyDefaultDiscoveredModelIfUnset();
    recalculateContextUsage();
    m_discovery->refreshAsync();
    m_cliRegistry->refreshAsync();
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
QString AgentBridge::activeWorkspaceId() const { return m_projectStore->activeWorkspaceId(); }
QVariantList AgentBridge::activeProjectWorkspaces() const { return m_projectStore->activeProjectWorkspaces(); }

QString AgentBridge::activeModel() const { return m_runtime->activeModel(); }
void AgentBridge::setActiveModel(const QString &model) { m_runtime->setActiveModel(model); }

QString AgentBridge::activeModelDisplayName() const { return m_runtime->activeModelDisplayName(); }
QString AgentBridge::activeEffort() const { return m_runtime->activeEffort(); }
void AgentBridge::setActiveEffort(const QString &effort) { m_runtime->setActiveEffort(effort); }
QStringList AgentBridge::activeModelEfforts() const { return m_runtime->activeModelEfforts(); }

QVariantList AgentBridge::agentCatalog() const { return m_discovery->catalog(); }
bool AgentBridge::agentCatalogLoading() const { return m_discovery->loading(); }

void AgentBridge::setApprovalPolicy(const QString &policy)
{
    const QString norm = normalizeApprovalPolicyValue(policy);
    if (norm.isEmpty()) return;
    m_hasPersistedApprovalPolicy = true;
    const bool changed = (m_approvalPolicy != norm);
    m_approvalPolicy = norm;
    m_runtime->setApprovalPolicy(m_approvalPolicy);
    saveAgentPrefs();
    if (changed) {
        emit approvalPolicyChanged();
    }
}

QString AgentBridge::activeProvider() const { return m_runtime->activeProvider(); }
QString AgentBridge::activeSessionId() const { return m_runtime->activeSessionId(); }
QString AgentBridge::activeSessionTitle() const { return m_runtime->activeSessionTitle(); }
bool AgentBridge::sessionLive() const { return m_runtime->sessionLive(); }

void AgentBridge::setDarkMode(bool dark)
{
    if (m_darkMode == dark) return;
    m_darkMode = dark;
    m_runtime->setRenderContext(m_darkMode, m_projectStore->activeProjectPath());
    emit darkModeChanged();
}

void AgentBridge::refreshMarkdownStyle()
{
    m_runtime->refreshMarkdownStyle();
}

bool AgentBridge::streaming() const { return m_runtime->streaming(); }
QVariantList AgentBridge::projects() const { return m_projectStore->projects(); }
QVariantList AgentBridge::messages() const { return m_runtime->messages(); }
QAbstractListModel *AgentBridge::messageModel() const { return m_runtime->messageModel(); }
QString AgentBridge::messageTextAt(int row) const { return m_runtime->messageTextAt(row); }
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
void AgentBridge::selectSession(const QString &sessionId)
{
    m_runtime->selectSession(sessionId);
    // A session restored without a concrete model adopts the discovered default
    // of its provider instead of a placeholder label.
    applyDefaultDiscoveredModelIfUnset();
}

QVariantList AgentBridge::projectWorkspaces(const QString &projectId) const
{
    return m_projectStore->projectWorkspaces(projectId);
}

bool AgentBridge::setActiveWorkspace(const QString &workspaceId)
{
    return m_projectStore->setActiveWorkspace(workspaceId, true);
}

QString AgentBridge::createWorkspace(const QString &projectId,
                                     const QString &name,
                                     const QString &worktreePath,
                                     const QString &branch)
{
    return m_projectStore->createWorkspace(projectId, name, worktreePath, branch);
}

bool AgentBridge::removeWorkspace(const QString &workspaceId, bool deleteSessions)
{
    return m_projectStore->removeWorkspace(workspaceId, deleteSessions);
}

bool AgentBridge::renameWorkspace(const QString &workspaceId, const QString &newName)
{
    return m_projectStore->renameWorkspace(workspaceId, newName);
}

bool AgentBridge::updateWorkspaceSettings(const QString &workspaceId, const QString &newName, const QString &iconName)
{
    return m_projectStore->updateWorkspaceSettings(workspaceId, newName, iconName);
}

bool AgentBridge::renameSession(const QString &sessionId, const QString &newTitle)
{
    return m_projectStore->renameSession(sessionId, newTitle);
}

bool AgentBridge::moveSessionToWorkspace(const QString &sessionId, const QString &targetWorkspaceId)
{
    return m_projectStore->moveSessionToWorkspace(sessionId, targetWorkspaceId);
}

bool AgentBridge::deleteSession(const QString &sessionId)
{
    m_runtime->evictSessionModel(sessionId);
    return m_projectStore->deleteSession(sessionId);
}

QVariantList AgentBridge::projectWorktrees(const QString &projectId) const
{
    return m_projectStore->projectWorktrees(projectId);
}

QString AgentBridge::projectPathForId(const QString &projectId) const
{
    const QString targetId = projectId.isEmpty() ? m_projectStore->activeProjectId() : projectId;
    const QVariantList list = m_projectStore->projects();
    for (const QVariant &pv : list) {
        const QVariantMap proj = pv.toMap();
        if (proj.value(QStringLiteral("id")).toString() == targetId) {
            return proj.value(QStringLiteral("path")).toString();
        }
    }
    return m_projectStore->activeProjectPath();
}

QString AgentBridge::resolveProjectWorkDir(const QString &projectId, const QString &worktreeName) const
{
    const QString targetId = projectId.isEmpty() ? m_projectStore->activeProjectId() : projectId;
    const QString projPath = projectPathForId(targetId);
    const QString cleanWt = worktreeName.trimmed();
    if (projPath.isEmpty() || cleanWt.isEmpty()) {
        return projPath;
    }

    const QVariantList entries = m_projectStore->projectWorktrees(targetId);
    for (const QVariant &wv : entries) {
        const QVariantMap wm = wv.toMap();
        const QString wtName = wm.value(QStringLiteral("name")).toString();
        const QString wtBranch = wm.value(QStringLiteral("branch")).toString();
        const QString wtPath = wm.value(QStringLiteral("path")).toString();
        if ((wtName.compare(cleanWt, Qt::CaseInsensitive) == 0
             || wtBranch.compare(cleanWt, Qt::CaseInsensitive) == 0)
            && !wtPath.isEmpty()
            && QDir(wtPath).exists()) {
            return wtPath;
        }
    }

    QString outPath;
    bool created = false;
    const QString baseDir = QDir(m_projectStore->baseDataDir())
        .filePath(QStringLiteral("worktrees/") + targetId);
    const QString err = GitClient::ensureWorktree(projPath, cleanWt, baseDir, &outPath, &created);
    if (err.isEmpty() && !outPath.isEmpty() && QDir(outPath).exists()) {
        return outPath;
    }
    return projPath;
}

QString AgentBridge::startNewTask(const QString &projectId,
                                  const QString &provider,
                                  const QString &worktreeName)
{
    const QString targetId = projectId.isEmpty() ? m_projectStore->activeProjectId() : projectId;
    QString effectiveWtName = worktreeName.trimmed();
    QString effectiveWtPath;
    if (!effectiveWtName.isEmpty() && !targetId.isEmpty()) {
        const QString projPath = projectPathForId(targetId);
        if (!projPath.isEmpty()) {
            const QString baseDir = QDir(m_projectStore->baseDataDir())
                .filePath(QStringLiteral("worktrees/") + targetId);
            bool created = false;
            const QString err = GitClient::ensureWorktree(
                projPath, effectiveWtName, baseDir, &effectiveWtPath, &created);
            if (!err.isEmpty()) {
                effectiveWtPath.clear();
            }
        }
    }

    const QString sid = m_runtime->startNewTask(targetId, provider, effectiveWtName, effectiveWtPath);
    if (!sid.isEmpty()) {
        const QString hint = !provider.trimmed().isEmpty()
            ? provider
            : (!m_runtime->activeProvider().isEmpty() ? m_runtime->activeProvider() : m_runtime->activeModel());
        m_projectStore->setSessionVendor(sid, hint);
    }
    applyDefaultDiscoveredModelIfUnset();
    return sid;
}

void AgentBridge::prepareDraftChat(const QString &projectId, const QString &provider)
{
    m_runtime->prepareDraftChat(projectId, provider);
    applyDefaultDiscoveredModelIfUnset();
}

void AgentBridge::refreshAgentCatalog()
{
    m_discovery->refreshAsync();
}

void AgentBridge::selectModelConfig(const QString &providerId,
                                    const QString &modelId,
                                    const QString &modelLabel,
                                    const QString &effort)
{
    const QVariantList catalog = m_discovery->catalog();
    QString resolvedLabel = modelLabel;
    QStringList efforts;
    QString defaultEffort;
    int contextWindow = kDefaultContextLimitTokens;
    const bool found = lookupCatalogModel(
        catalog, providerId, modelId, &resolvedLabel, &efforts, &defaultEffort, &contextWindow);
    if (!found) {
        if (resolvedLabel.isEmpty()) resolvedLabel = modelId;
        efforts = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")};
        defaultEffort = QStringLiteral("high");
    }
    const QString chosenEffort = effort.trimmed().isEmpty() ? defaultEffort : effort.trimmed();
    m_runtime->applyModelConfig(providerId, modelId, resolvedLabel, chosenEffort, efforts, contextWindow);
}

QString AgentBridge::agentPrefsPath() const
{
    const QString base = m_dataDir.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        : m_dataDir;
    return QDir(base).filePath(QStringLiteral("agent-prefs.json"));
}

void AgentBridge::loadAgentPrefs()
{
    QFile f(agentPrefsPath());
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return;
    }
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return;
    }
    const QString policy = normalizeApprovalPolicyValue(
        doc.object().value(QStringLiteral("approvalPolicy")).toString());
    if (!policy.isEmpty()) {
        m_approvalPolicy = policy;
        m_hasPersistedApprovalPolicy = true;
    }
}

void AgentBridge::saveAgentPrefs() const
{
    const QString path = agentPrefsPath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return;
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("version"), 1);
    obj.insert(QStringLiteral("approvalPolicy"), m_approvalPolicy);
    file.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    file.commit();
}

void AgentBridge::applyDefaultDiscoveredModelIfUnset()
{
    const QString curModel = m_runtime->activeModel().trimmed();
    const bool isGenericDefault = curModel.isEmpty()
        || curModel == QLatin1String("codex app-server")
        || curModel == QLatin1String("claude code")
        || curModel == QLatin1String("antigravity")
        || curModel == QLatin1String("opencode")
        || curModel == QLatin1String("cursor")
        || curModel == QLatin1String("OpenAI Codex")
        || curModel == QLatin1String("Claude Code")
        || curModel == QLatin1String("Cursor CLI");
    if (!isGenericDefault) {
        return;
    }

    const QVariantList catalog = m_discovery->catalog();
    if (catalog.isEmpty()) {
        return;
    }

    QVariantMap targetProv;
    const QString preferredProv = m_runtime->activeProvider();
    for (const QVariant &pv : catalog) {
        const QVariantMap pm = pv.toMap();
        if (pm.value(QStringLiteral("id")).toString() == preferredProv) {
            targetProv = pm;
            break;
        }
    }
    if (targetProv.isEmpty()) {
        targetProv = catalog.first().toMap();
    }

    const QString provId = targetProv.value(QStringLiteral("id")).toString();
    const QString modelId = targetProv.value(QStringLiteral("defaultModel")).toString();
    const QString effort = targetProv.value(QStringLiteral("defaultEffort")).toString();
    if (modelId.isEmpty()) {
        return;
    }

    QString label = modelId;
    QStringList efforts;
    QString defaultEffort = effort;
    int contextWindow = kDefaultContextLimitTokens;
    lookupCatalogModel(catalog, provId, modelId, &label, &efforts, &defaultEffort, &contextWindow);
    m_runtime->applyModelConfig(
        provId,
        modelId,
        label,
        effort.isEmpty() ? defaultEffort : effort,
        efforts,
        contextWindow);
}

void AgentBridge::recalculateContextUsage()
{
    int used = 0;
    int limit = qMax(1, m_runtime->activeContextLimitTokens());
    if (m_runtime->hasExactTokenUsage()) {
        used = qMax(0, m_runtime->contextUsedTokens());
        if (m_runtime->contextWindowTokens() > 0) {
            limit = m_runtime->contextWindowTokens();
        }
    } else {
        const QVariantList msgs = m_runtime->messages();
        if (!msgs.isEmpty()) {
            used = kBaselineSystemOverheadTokens;
            for (const QVariant &mv : msgs) {
                const QVariantMap mm = mv.toMap();
                used += estimateTextTokens(mm.value(QStringLiteral("text")).toString());
                used += estimateTextTokens(mm.value(QStringLiteral("codeBody")).toString());
                used += estimateTextTokens(mm.value(QStringLiteral("toolName")).toString());
            }
        }
    }

    const double ratio = std::clamp(static_cast<double>(used) / static_cast<double>(limit), 0.0, 1.0);
    if (m_contextUsedTokens != used
        || m_contextLimitTokens != limit
        || std::abs(m_contextUsageRatio - ratio) > 1e-6) {
        m_contextUsedTokens = used;
        m_contextLimitTokens = limit;
        m_contextUsageRatio = ratio;
        emit contextUsageChanged();
    }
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
void AgentBridge::injectSyntheticStreamTurnForTesting(const QString &prompt, const QString &ndjsonLines)
{
    m_runtime->injectSyntheticStreamTurnForTesting(prompt, ndjsonLines);
}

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
            pid = status.result.getInt("pid", 0);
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
                            pid = res.result.getInt("pid", 0);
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
