#include "project_store.h"

#include "core/git/git_client.h"
#include "core/storage/async_writer.h"
#include "core/storage/storage_qt_codec.h"
#include "core/text/markdown_renderer.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>
#include <QTimer>
#include <QUuid>
#include <QtGlobal>
#include <cstdint>
#include <filesystem>

namespace {
constexpr int kProjectsSchemaVersion = 2;
constexpr qint64 kMaxDocumentReadBytes = 256 * 1024;
QString inferVendorFromHint(const QString &h) { return castor::storage::inferProjectVendorHint(h); }
QString inferSessionVendor(const QVariantMap &s, const QString &fb = QString()) { return castor::storage::inferProjectSessionVendor(s, fb); }
QString normalizeSessionStatus(const QString &r, bool live = false) { return castor::storage::normalizeProjectSessionStatus(r, live); }
QString monogramLetter(const QString &n) { return castor::storage::projectMonogramLetter(n); }
int stableColorIndex(const QString &seed) {
    uint32_t h = 2166136261u;
    for (const QChar ch : seed) { h ^= static_cast<uint32_t>(ch.unicode()); h *= 16777619u; }
    return static_cast<int>(h % 8u);
}
bool isIgnoredEntry(const QString &name) {
    static const QSet<QString> kIgnored = {
        QStringLiteral(".git"), QStringLiteral(".xmake"), QStringLiteral(".audit"),
        QStringLiteral("build"), QStringLiteral("node_modules"), QStringLiteral("__pycache__"),
        QStringLiteral(".vs"), QStringLiteral(".vscode"), QStringLiteral("dist"), QStringLiteral("target"),
    };
    return kIgnored.contains(name);
}
bool isMarkdownPath(const QString &p) {
    const QString ext = QFileInfo(p).suffix().toLower();
    return ext == QLatin1String("md") || ext == QLatin1String("markdown") || ext == QLatin1String("mdx");
}
bool workspaceIdTaken(const QVariantList &workspaces, const QString &candidate) {
    for (const QVariant &wv : workspaces) {
        if (wv.toMap().value(QStringLiteral("id")).toString() == candidate) return true;
    }
    return false;
}
// `ws-<projectId>-<slug>` with a numeric suffix when the slug is already taken.
QString slugWorkspaceId(const QString &projectId, const QString &name, const QVariantList &workspaces) {
    QString slug;
    for (const QChar ch : name.toLower()) {
        if (ch.isLetterOrNumber()) slug.append(ch);
        else if (!slug.endsWith(QLatin1Char('-'))) slug.append(QLatin1Char('-'));
    }
    while (slug.endsWith(QLatin1Char('-'))) slug.chop(1);
    if (slug.isEmpty()) slug = QStringLiteral("ws");
    QString candidate = QStringLiteral("ws-%1-%2").arg(projectId, slug);
    for (int n = 2; workspaceIdTaken(workspaces, candidate); ++n) {
        candidate = QStringLiteral("ws-%1-%2-%3").arg(projectId, slug).arg(n);
    }
    return candidate;
}
// First free `ws-<projectId>-<n>` id so a replacement workspace never reuses a deleted id.
QString freshWorkspaceId(const QString &projectId, const QVariantList &workspaces) {
    for (int n = 1;; ++n) {
        const QString candidate = QStringLiteral("ws-%1-%2").arg(projectId).arg(n);
        if (!workspaceIdTaken(workspaces, candidate)) return candidate;
    }
}
} // namespace

ProjectStore::ProjectStore(const QString &dataDir, QObject *parent)
    : QObject(parent), m_dataDir(dataDir) {}
ProjectStore::~ProjectStore() { castor::core::sharedAsyncFileWriter().flush(); }

QString ProjectStore::baseDataDir() const {
    return m_dataDir.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : m_dataDir;
}
QString ProjectStore::projectsStorePath() const { return QDir(baseDataDir()).filePath(QStringLiteral("projects.json")); }
QString ProjectStore::defaultWorkspaceId(const QString &projectId) { return castor::storage::defaultWorkspaceIdForProject(projectId); }
void ProjectStore::ensureDefaultWorkspace(QVariantMap &proj) const { castor::storage::ensureProjectDefaultWorkspace(proj); }

// The project default is its isDefault entry; ids stay stable across deletions.
QString ProjectStore::preferredWorkspaceId(const QVariantMap &proj) const {
    const QVariantList workspaces = proj.value(QStringLiteral("workspaces")).toList();
    for (const QVariant &wv : workspaces) {
        const QVariantMap ws = wv.toMap();
        if (ws.value(QStringLiteral("isDefault")).toBool()) return ws.value(QStringLiteral("id")).toString();
    }
    if (!workspaces.isEmpty()) return workspaces.first().toMap().value(QStringLiteral("id")).toString();
    return defaultWorkspaceId(proj.value(QStringLiteral("id")).toString());
}

void ProjectStore::refreshGitMetadata(QVariantMap &proj) const {
    const QString path = proj.value(QStringLiteral("path")).toString();
    const QString branch = GitClient::readBranchDirect(path);
    proj.insert(QStringLiteral("branch"), branch);
    proj.insert(QStringLiteral("worktrees"), GitClient::readWorktreesDirect(path, branch));
    ensureDefaultWorkspace(proj);
}

// Sessions always live in a workspace of their project; entries without an owner,
// or pointing at a dead workspace id, map to the project default.
void ProjectStore::adoptSessionWorkspaceOwnership(QVariantMap &proj) const {
    const QVariantList workspaces = proj.value(QStringLiteral("workspaces")).toList();
    if (workspaces.isEmpty()) return;
    QSet<QString> knownIds;
    QString fallback;
    for (const QVariant &wv : workspaces) {
        const QVariantMap ws = wv.toMap();
        const QString id = ws.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) continue;
        knownIds.insert(id);
        if (ws.value(QStringLiteral("isDefault")).toBool() || fallback.isEmpty()) fallback = id;
    }
    QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
    bool touched = false;
    for (int j = 0; j < sessions.size(); ++j) {
        QVariantMap sess = sessions[j].toMap();
        if (knownIds.contains(sess.value(QStringLiteral("workspaceId")).toString())) continue;
        sess.insert(QStringLiteral("workspaceId"), fallback);
        sessions[j] = sess;
        touched = true;
    }
    if (touched) proj.insert(QStringLiteral("sessions"), sessions);
}

void ProjectStore::load() {
    m_projects.clear();
    m_activeProjectId.clear(); m_activeProjectName.clear(); m_activeProjectPath.clear();
    m_activeWorkspaceId.clear(); m_activeSessionId.clear();
    m_projectFiles.clear(); m_fileBrowserRelPath.clear();
    m_gitDirtyCount = 0; m_gitBranch.clear(); m_gitChangedFiles.clear(); m_gitCommits.clear();

    castor::json::ProjectRegistryDoc doc;
    if (castor::storage::loadProjectsDoc(projectsStorePath(), doc)) {
        for (const auto &projDoc : doc.projects) {
            const QString path = QString::fromStdString(projDoc.path);
            if (path.isEmpty() || !QDir(path).exists()) continue;
            QVariantMap proj = castor::storage::projectDocToMap(projDoc);
            refreshGitMetadata(proj);
            adoptSessionWorkspaceOwnership(proj);
            m_projects.append(proj);
        }

        m_nextSessionNum = qMax(1, doc.nextSessionNum.value_or(1));
        m_activeSessionId = QString::fromStdString(doc.activeSessionId);
        if (!m_activeSessionId.isEmpty() && !findSession(m_activeSessionId).found) m_activeSessionId.clear();

        const QString savedWsId = QString::fromStdString(doc.activeWorkspaceId.value_or(""));
        const QString savedProjId = QString::fromStdString(doc.activeProjectId);
        bool restored = false;
        if (!savedWsId.isEmpty() && !findWorkspace(savedWsId).isEmpty()) restored = setActiveWorkspace(savedWsId, false);
        if (!restored && !savedProjId.isEmpty()) restored = selectProjectInternal(savedProjId, false);
        if (!restored && !m_projects.isEmpty())
            selectProjectInternal(m_projects.first().toMap().value(QStringLiteral("id")).toString(), false);
    }

    emit projectsChanged();
    emit workspacesChanged();
    emit activeWorkspaceChanged();
}

void ProjectStore::save() const {
    castor::json::ProjectRegistryDoc doc;
    doc.version = kProjectsSchemaVersion;
    doc.activeProjectId = m_activeProjectId.toStdString();
    doc.activeSessionId = m_activeSessionId.toStdString();
    doc.nextSessionNum = qMax(1, m_nextSessionNum);
    if (!m_activeWorkspaceId.isEmpty()) doc.activeWorkspaceId = m_activeWorkspaceId.toStdString();
    doc.projects.reserve(static_cast<std::size_t>(m_projects.size()));
    for (const QVariant &pv : m_projects) {
        QVariantMap proj = pv.toMap();
        ensureDefaultWorkspace(proj);
        adoptSessionWorkspaceOwnership(proj);
        doc.projects.push_back(castor::storage::projectMapToDoc(proj));
    }
    castor::storage::saveProjectsDoc(projectsStorePath(), doc);
}

void ProjectStore::setActiveProjectName(const QString &name) {
    if (m_activeProjectName == name) return;
    m_activeProjectName = name;
    emit workspaceChanged();
}

void ProjectStore::setActiveProjectPath(const QString &path) {
    if (m_activeProjectPath == path) return;
    m_activeProjectPath = path;
    refreshFiles();
    m_gitBranch = GitClient::readBranchDirect(m_activeProjectPath);
    m_gitDirtyCount = 0; m_gitChangedFiles.clear(); m_gitCommits.clear();
    emit gitChanged();
    scheduleGitRefresh();
    emit workspaceChanged();
}

void ProjectStore::setActiveSessionId(const QString &sessionId, bool persist) {
    m_activeSessionId = sessionId;
    if (persist) save();
}

QString ProjectStore::openProjectFolder(const QString &folderPath) {
    const QString raw = folderPath.trimmed();
    if (raw.isEmpty()) return QString();
    const QString clean = QDir::cleanPath(QDir(raw).absolutePath());
    if (clean.isEmpty() || !QDir(clean).exists()) return QString();

    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (QDir::cleanPath(proj.value(QStringLiteral("path")).toString()).compare(clean, Qt::CaseInsensitive) != 0) continue;
        refreshGitMetadata(proj);
        m_projects[i] = proj;
        const QString id = proj.value(QStringLiteral("id")).toString();
        selectProjectInternal(id, true);
        return id;
    }

    const QFileInfo fi(clean);
    const QString name = fi.fileName().isEmpty() ? clean : fi.fileName();
    const QString id = QStringLiteral("proj_") + QUuid::createUuid().toString(QUuid::Id128).left(8);
    QVariantMap proj{
        {QStringLiteral("id"), id}, {QStringLiteral("name"), name}, {QStringLiteral("path"), clean},
        {QStringLiteral("badgeLetter"), monogramLetter(name)}, {QStringLiteral("iconName"), QString()},
        {QStringLiteral("colorIndex"), stableColorIndex(name)}, {QStringLiteral("sessions"), QVariantList{}},
    };
    refreshGitMetadata(proj);
    m_projects.prepend(proj);
    emit projectsChanged();
    selectProjectInternal(id, true);
    return id;
}

void ProjectStore::removeProject(const QString &projectId) {
    for (int i = 0; i < m_projects.size(); ++i) {
        if (m_projects[i].toMap().value(QStringLiteral("id")).toString() != projectId) continue;
        m_projects.removeAt(i);
        if (!m_activeSessionId.isEmpty() && !findSession(m_activeSessionId).found) m_activeSessionId.clear();
        if (m_activeProjectId == projectId) {
            m_activeProjectId.clear(); m_activeProjectName.clear(); m_activeProjectPath.clear();
            m_activeWorkspaceId.clear();
            m_projectFiles.clear(); m_fileBrowserRelPath.clear();
            if (!m_projects.isEmpty()) {
                selectProjectInternal(m_projects.first().toMap().value(QStringLiteral("id")).toString(), false);
            } else {
                clearGitState();
                emit workspaceChanged();
                emit activeWorkspaceChanged();
                emit projectFilesChanged();
            }
        }
        save();
        emit workspacesChanged();
        emit projectsChanged();
        return;
    }
}

void ProjectStore::setProjectAppearance(const QString &projectId, const QString &iconName, int colorIndex) {
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (proj.value(QStringLiteral("id")).toString() != projectId) continue;
        proj.insert(QStringLiteral("iconName"), iconName);
        if (colorIndex >= 0) proj.insert(QStringLiteral("colorIndex"), colorIndex % 8);
        m_projects[i] = proj;
        save();
        emit projectsChanged();
        return;
    }
}

bool ProjectStore::selectProject(const QString &projectId) { return selectProjectInternal(projectId, true); }

bool ProjectStore::selectProjectInternal(const QString &projectId, bool persist) {
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (proj.value(QStringLiteral("id")).toString() != projectId) continue;
        refreshGitMetadata(proj);
        m_projects[i] = proj;
        m_activeProjectId = projectId;
        m_activeProjectName = proj.value(QStringLiteral("name")).toString();
        m_activeProjectPath = proj.value(QStringLiteral("path")).toString();
        const bool wsInProject = (findWorkspace(m_activeWorkspaceId).value(QStringLiteral("projectId")).toString() == projectId);
        const QString nextWsId = wsInProject ? m_activeWorkspaceId : preferredWorkspaceId(proj);
        const bool wsChanged = (m_activeWorkspaceId != nextWsId);
        m_activeWorkspaceId = nextWsId;
        if (wsInProject) {
            const QString wsPath = findWorkspace(m_activeWorkspaceId).value(QStringLiteral("path")).toString();
            if (!wsPath.isEmpty()) m_activeProjectPath = wsPath;
        }
        m_fileBrowserRelPath.clear();
        refreshFiles();
        m_gitBranch = proj.value(QStringLiteral("branch")).toString();
        m_gitDirtyCount = 0; m_gitChangedFiles.clear(); m_gitCommits.clear();
        emit gitChanged();
        scheduleGitRefresh();
        emit workspaceChanged();
        if (wsChanged) emit activeWorkspaceChanged();
        emit workspacesChanged();
        emit projectsChanged();
        if (persist) save();
        return true;
    }
    return false;
}

QVariantList ProjectStore::activeProjectWorkspaces() const { return projectWorkspaces(m_activeProjectId); }

QVariantList ProjectStore::projectWorkspaces(const QString &projectId) const {
    const QString targetId = projectId.isEmpty() ? m_activeProjectId : projectId;
    for (const QVariant &pv : m_projects) {
        const QVariantMap proj = pv.toMap();
        if (proj.value(QStringLiteral("id")).toString() == targetId) return proj.value(QStringLiteral("workspaces")).toList();
    }
    return {};
}

QVariantMap ProjectStore::findWorkspace(const QString &workspaceId) const {
    if (workspaceId.isEmpty()) return {};
    for (const QVariant &pv : m_projects) {
        const QVariantMap proj = pv.toMap();
        const QString pid = proj.value(QStringLiteral("id")).toString();
        for (const QVariant &wv : proj.value(QStringLiteral("workspaces")).toList()) {
            QVariantMap ws = wv.toMap();
            if (ws.value(QStringLiteral("id")).toString() == workspaceId) { ws.insert(QStringLiteral("projectId"), pid); return ws; }
        }
    }
    return {};
}

bool ProjectStore::setActiveWorkspace(const QString &workspaceId, bool persist) {
    const QVariantMap ws = findWorkspace(workspaceId);
    if (ws.isEmpty()) return false;
    const QString projId = ws.value(QStringLiteral("projectId")).toString();
    const QString wsPath = ws.value(QStringLiteral("path")).toString();
    const bool wsChanged = (m_activeWorkspaceId != workspaceId);
    const bool switchingProject = (projId != m_activeProjectId);
    m_activeWorkspaceId = workspaceId;
    if (switchingProject) selectProjectInternal(projId, false);
    if (!wsPath.isEmpty() && m_activeProjectPath != wsPath) {
        m_activeProjectPath = wsPath;
        m_fileBrowserRelPath.clear();
        refreshFiles();
        m_gitBranch = GitClient::readBranchDirect(m_activeProjectPath);
        m_gitDirtyCount = 0; m_gitChangedFiles.clear(); m_gitCommits.clear();
        emit gitChanged();
        scheduleGitRefresh();
    }
    if (persist) save();
    if (wsChanged) emit activeWorkspaceChanged();
    if (!switchingProject) emit workspaceChanged();
    return true;
}

QString ProjectStore::createWorkspace(const QString &projectId,
                                      const QString &name,
                                      const QString &worktreePath,
                                      const QString &branch) {
    const QString targetProjId = projectId.isEmpty() ? m_activeProjectId : projectId;
    const QString cleanName = name.trimmed();
    if (targetProjId.isEmpty() || cleanName.isEmpty()) return {};
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (proj.value(QStringLiteral("id")).toString() != targetProjId) continue;
        ensureDefaultWorkspace(proj);
        const QVariantList current = proj.value(QStringLiteral("workspaces")).toList();
        const QString wsId = slugWorkspaceId(targetProjId, cleanName, current);
        const QString effectivePath = worktreePath.trimmed().isEmpty()
            ? proj.value(QStringLiteral("path")).toString() : QDir::cleanPath(worktreePath.trimmed());
        QVariantList workspaces = current;
        workspaces.append(QVariantMap{
            {QStringLiteral("id"), wsId}, {QStringLiteral("name"), cleanName},
            {QStringLiteral("path"), effectivePath},
            {QStringLiteral("worktree"), worktreePath.trimmed().isEmpty() ? QString() : cleanName},
            {QStringLiteral("branch"), branch.trimmed()},
            {QStringLiteral("iconName"), QStringLiteral("layers")}, {QStringLiteral("isDefault"), false},
        });
        proj.insert(QStringLiteral("workspaces"), workspaces);
        m_projects[i] = proj;
        save();
        emit workspacesChanged();
        emit projectsChanged();
        return wsId;
    }
    return {};
}

// Renames (and optionally re-icons) any workspace entry, default included.
bool ProjectStore::applyWorkspaceMutation(const QString &workspaceId, const QString &newName,
                                          const QString &iconName, bool withIcon) {
    const QString clean = newName.trimmed();
    const QString cleanIcon = iconName.trimmed();
    if (workspaceId.isEmpty() || clean.isEmpty()) return false;
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        QVariantList workspaces = proj.value(QStringLiteral("workspaces")).toList();
        bool touched = false;
        for (int j = 0; j < workspaces.size(); ++j) {
            QVariantMap ws = workspaces[j].toMap();
            if (ws.value(QStringLiteral("id")).toString() != workspaceId) continue;
            const bool sameName = (ws.value(QStringLiteral("name")).toString() == clean);
            const bool sameIcon = (!withIcon || ws.value(QStringLiteral("iconName")).toString() == cleanIcon);
            if (sameName && sameIcon) return true;
            ws.insert(QStringLiteral("name"), clean);
            if (withIcon) ws.insert(QStringLiteral("iconName"), cleanIcon);
            workspaces[j] = ws;
            touched = true;
            break;
        }
        if (!touched) continue;
        proj.insert(QStringLiteral("workspaces"), workspaces);
        m_projects[i] = proj;
        save();
        emit workspacesChanged();
        emit projectsChanged();
        return true;
    }
    return false;
}

bool ProjectStore::renameWorkspace(const QString &workspaceId, const QString &newName) {
    return applyWorkspaceMutation(workspaceId, newName, QString(), false);
}
bool ProjectStore::updateWorkspaceSettings(const QString &workspaceId, const QString &newName, const QString &iconName) {
    return applyWorkspaceMutation(workspaceId, newName, iconName, true);
}

// Deleting any workspace always succeeds: sessions and active state fold into the
// first survivor; a deleted last workspace is replaced by a fresh one so its
// layout can never reappear.
bool ProjectStore::removeWorkspace(const QString &workspaceId, bool deleteSessions) {
    if (workspaceId.isEmpty()) return false;
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        const QString projectId = proj.value(QStringLiteral("id")).toString();
        QVariantList workspaces = proj.value(QStringLiteral("workspaces")).toList();
        int wsIdx = -1;
        for (int j = 0; j < workspaces.size(); ++j) {
            if (workspaces[j].toMap().value(QStringLiteral("id")).toString() == workspaceId) { wsIdx = j; break; }
        }
        if (wsIdx < 0) continue;

        const bool wasDefault = workspaces[wsIdx].toMap().value(QStringLiteral("isDefault")).toBool();
        workspaces.removeAt(wsIdx);
        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();

        QString survivorId;
        if (!workspaces.isEmpty()) {
            survivorId = workspaces.first().toMap().value(QStringLiteral("id")).toString();
            if (wasDefault) {
                QVariantMap promoted = workspaces.first().toMap();
                promoted.insert(QStringLiteral("isDefault"), true);
                workspaces[0] = promoted;
            }
        } else {
            survivorId = freshWorkspaceId(projectId, workspaces);
            workspaces.append(QVariantMap{
                {QStringLiteral("id"), survivorId}, {QStringLiteral("name"), QStringLiteral("默认工作区")},
                {QStringLiteral("path"), proj.value(QStringLiteral("path")).toString()},
                {QStringLiteral("iconName"), QStringLiteral("layers")}, {QStringLiteral("isDefault"), true},
            });
        }

        for (int j = sessions.size() - 1; j >= 0; --j) {
            QVariantMap sess = sessions[j].toMap();
            if (sess.value(QStringLiteral("workspaceId")).toString() != workspaceId) continue;
            if (deleteSessions) { sessions.removeAt(j); continue; }
            sess.insert(QStringLiteral("workspaceId"), survivorId);
            sessions[j] = sess;
        }
        if (deleteSessions && !m_activeSessionId.isEmpty() && !findSession(m_activeSessionId).found) {
            m_activeSessionId = sessions.isEmpty() ? QString() : sessions.first().toMap().value(QStringLiteral("id")).toString();
        }
        if (m_activeWorkspaceId == workspaceId) m_activeWorkspaceId = survivorId;

        proj.insert(QStringLiteral("workspaces"), workspaces);
        proj.insert(QStringLiteral("sessions"), sessions);
        m_projects[i] = proj;
        save();
        emit workspacesChanged();
        emit projectsChanged();
        emit activeWorkspaceChanged();
        emit workspaceChanged();
        return true;
    }
    return false;
}

QVariantList ProjectStore::projectWorktrees(const QString &projectId) const {
    const QString targetId = projectId.isEmpty() ? m_activeProjectId : projectId;
    for (const QVariant &pv : m_projects) {
        const QVariantMap proj = pv.toMap();
        if (proj.value(QStringLiteral("id")).toString() != targetId) continue;
        return GitClient::listWorktreeEntries(proj.value(QStringLiteral("path")).toString(), proj.value(QStringLiteral("branch")).toString());
    }
    return {};
}

ProjectSessionInfo ProjectStore::findSession(const QString &sessionId) const {
    ProjectSessionInfo info;
    if (sessionId.isEmpty()) return info;
    for (const QVariant &pv : m_projects) {
        const QVariantMap proj = pv.toMap();
        for (const QVariant &sv : proj.value(QStringLiteral("sessions")).toList()) {
            const QVariantMap sess = sv.toMap();
            if (sess.value(QStringLiteral("id")).toString() != sessionId) continue;
            const bool live = sess.value(QStringLiteral("live")).toBool();
            return ProjectSessionInfo{true, proj.value(QStringLiteral("id")).toString(),
                                      proj.value(QStringLiteral("name")).toString(),
                                      proj.value(QStringLiteral("path")).toString(), sessionId,
                                      sess.value(QStringLiteral("title")).toString(),
                                      inferSessionVendor(sess),
                                      normalizeSessionStatus(sess.value(QStringLiteral("status")).toString(), live),
                                      sess.value(QStringLiteral("worktree")).toString(),
                                      sess.value(QStringLiteral("worktreePath")).toString(), live};
        }
    }
    return info;
}

ProjectSessionInfo ProjectStore::createSession(const QString &projectId,
                                               const QString &vendorOrProvider,
                                               const QString &worktreeName,
                                               const QString &worktreePath) {
    ProjectSessionInfo info;
    QString targetProjId = projectId.isEmpty() ? m_activeProjectId : projectId;
    if (targetProjId.isEmpty() && !m_projects.isEmpty()) {
        targetProjId = m_projects.first().toMap().value(QStringLiteral("id")).toString();
    }
    if (targetProjId.isEmpty()) return info;

    const QString id = QStringLiteral("sess_") + QUuid::createUuid().toString(QUuid::Id128).left(10);
    // Counter-free placeholder; the first prompt replaces it via updateSessionMetadata.
    const QString title = QStringLiteral("新对话");
    const QString vendor = inferVendorFromHint(vendorOrProvider).isEmpty()
        ? QStringLiteral("openai") : inferVendorFromHint(vendorOrProvider);
    const bool switchingProject = (targetProjId != m_activeProjectId);
    const QString ownerWsId = (!switchingProject
        && findWorkspace(m_activeWorkspaceId).value(QStringLiteral("projectId")).toString() == targetProjId)
        ? m_activeWorkspaceId : QString();

    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (proj.value(QStringLiteral("id")).toString() != targetProjId) continue;
        const QString branch = proj.value(QStringLiteral("branch")).toString();
        const QString effectiveWorktree = !worktreeName.trimmed().isEmpty()
            ? worktreeName.trimmed() : (branch.isEmpty() ? QStringLiteral("main") : branch);
        const QString effectiveWtPath = worktreePath.trimmed();
        ensureDefaultWorkspace(proj);
        const QString bindWsId = ownerWsId.isEmpty() ? preferredWorkspaceId(proj) : ownerWsId;
        QVariantMap sessEntry{
            {QStringLiteral("id"), id}, {QStringLiteral("title"), title},
            {QStringLiteral("worktree"), effectiveWorktree}, {QStringLiteral("vendor"), vendor},
            {QStringLiteral("status"), QStringLiteral("idle")}, {QStringLiteral("live"), false},
            {QStringLiteral("workspaceId"), bindWsId},
            {QStringLiteral("updatedAt"), QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"))},
        };
        if (!effectiveWtPath.isEmpty()) sessEntry.insert(QStringLiteral("worktreePath"), effectiveWtPath);
        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        sessions.prepend(sessEntry);
        proj.insert(QStringLiteral("sessions"), sessions);
        if (!worktreeName.trimmed().isEmpty()) refreshGitMetadata(proj);
        m_projects[i] = proj;

        m_activeProjectId = targetProjId;
        m_activeProjectName = proj.value(QStringLiteral("name")).toString();
        m_activeProjectPath = proj.value(QStringLiteral("path")).toString();
        if (switchingProject) m_activeWorkspaceId = bindWsId;
        m_activeSessionId = id;
        info = ProjectSessionInfo{true, targetProjId, m_activeProjectName, m_activeProjectPath, id, title,
                                  vendor, QStringLiteral("idle"), effectiveWorktree, effectiveWtPath, false};
        break;
    }

    if (!info.found) return info;
    if (switchingProject) {
        m_fileBrowserRelPath.clear();
        refreshFiles();
        m_gitBranch = GitClient::readBranchDirect(m_activeProjectPath);
        m_gitDirtyCount = 0; m_gitChangedFiles.clear(); m_gitCommits.clear();
        emit gitChanged();
        scheduleGitRefresh();
        emit activeWorkspaceChanged();
    }
    save();
    emit projectsChanged();
    emit workspaceChanged();
    return info;
}

bool ProjectStore::locateSession(const QString &sessionId, int *projIndex, QVariantList *sessions,
                                 int *sessIndex, QString *projectId) const {
    for (int i = 0; i < m_projects.size(); ++i) {
        const QVariantList list = m_projects[i].toMap().value(QStringLiteral("sessions")).toList();
        for (int j = 0; j < list.size(); ++j) {
            if (list[j].toMap().value(QStringLiteral("id")).toString() != sessionId) continue;
            if (projIndex) *projIndex = i;
            if (sessions) *sessions = list;
            if (sessIndex) *sessIndex = j;
            if (projectId) *projectId = m_projects[i].toMap().value(QStringLiteral("id")).toString();
            return true;
        }
    }
    return false;
}

void ProjectStore::writeBackProjectSessions(int projIndex, const QVariantList &sessions) {
    QVariantMap proj = m_projects[projIndex].toMap();
    proj.insert(QStringLiteral("sessions"), sessions);
    m_projects[projIndex] = proj;
}
QString ProjectStore::updateSessionMetadata(const QString &sessionId, bool live, const QString &titleIfDefault) {
    if (sessionId.isEmpty()) return QString();
    int pi = -1, si = -1; QVariantList sessions;
    if (!locateSession(sessionId, &pi, &sessions, &si)) return QString();
    QVariantMap sess = sessions[si].toMap();
    sess.insert(QStringLiteral("live"), live);
    sess.insert(QStringLiteral("updatedAt"), QDateTime::currentDateTime().toString(QStringLiteral("HH:mm")));
    if (!sess.contains(QStringLiteral("vendor"))) sess.insert(QStringLiteral("vendor"), inferSessionVendor(sess));
    const QString curStatus = sess.value(QStringLiteral("status")).toString();
    sess.insert(QStringLiteral("status"), live ? QStringLiteral("running")
                : (curStatus.isEmpty() || curStatus == QLatin1String("running")) ? QStringLiteral("idle") : curStatus);
    QString effectiveTitle = sess.value(QStringLiteral("title")).toString();
    const bool titleIsPlaceholder = effectiveTitle.isEmpty() || effectiveTitle == QStringLiteral("未命名对话")
        || effectiveTitle == QStringLiteral("新对话") || effectiveTitle.startsWith(QStringLiteral("新对话 "));
    if (!titleIfDefault.isEmpty() && titleIsPlaceholder) {
        sess.insert(QStringLiteral("title"), effectiveTitle = titleIfDefault.left(32).trimmed());
    }
    sessions[si] = sess;
    writeBackProjectSessions(pi, sessions);
    save();
    emit projectsChanged();
    return effectiveTitle;
}

void ProjectStore::setSessionStatus(const QString &sessionId, const QString &status) {
    if (sessionId.isEmpty()) return;
    const bool isRunning = (normalizeSessionStatus(status, false) == QLatin1String("running"));
    const QString norm = normalizeSessionStatus(status, false);
    int pi = -1, si = -1; QVariantList sessions;
    if (!locateSession(sessionId, &pi, &sessions, &si)) return;
    QVariantMap sess = sessions[si].toMap();
    if (sess.value(QStringLiteral("status")).toString() == norm && sess.value(QStringLiteral("live")).toBool() == isRunning) return;
    sess.insert(QStringLiteral("status"), norm);
    sess.insert(QStringLiteral("live"), isRunning);
    if (!sess.contains(QStringLiteral("vendor"))) sess.insert(QStringLiteral("vendor"), inferSessionVendor(sess));
    sessions[si] = sess;
    writeBackProjectSessions(pi, sessions);
    emit projectsChanged();
}
void ProjectStore::setSessionVendor(const QString &sessionId, const QString &vendorOrProvider) {
    if (sessionId.isEmpty()) return;
    const QString inferred = inferVendorFromHint(vendorOrProvider);
    const QString vendor = inferred.isEmpty() ? QStringLiteral("openai") : inferred;
    int pi = -1, si = -1; QVariantList sessions;
    if (!locateSession(sessionId, &pi, &sessions, &si)) return;
    QVariantMap sess = sessions[si].toMap();
    if (sess.value(QStringLiteral("vendor")).toString() == vendor) return;
    sess.insert(QStringLiteral("vendor"), vendor);
    sessions[si] = sess;
    writeBackProjectSessions(pi, sessions);
    save();
    emit projectsChanged();
}
bool ProjectStore::renameSession(const QString &sessionId, const QString &newTitle) {
    const QString clean = newTitle.trimmed();
    if (sessionId.isEmpty() || clean.isEmpty()) return false;
    int pi = -1, si = -1; QVariantList sessions;
    if (!locateSession(sessionId, &pi, &sessions, &si)) return false;
    QVariantMap sess = sessions[si].toMap();
    if (sess.value(QStringLiteral("title")).toString() == clean) return true;
    sess.insert(QStringLiteral("title"), clean);
    sessions[si] = sess;
    writeBackProjectSessions(pi, sessions);
    save();
    emit projectsChanged();
    return true;
}
bool ProjectStore::moveSessionToWorkspace(const QString &sessionId, const QString &targetWorkspaceId) {
    if (sessionId.isEmpty() || targetWorkspaceId.isEmpty()) return false;
    const QVariantMap targetWs = findWorkspace(targetWorkspaceId);
    if (targetWs.isEmpty()) return false;
    int pi = -1, si = -1; QVariantList sessions;
    QString sessionProjId;
    if (!locateSession(sessionId, &pi, &sessions, &si, &sessionProjId)) return false;
    if (sessionProjId != targetWs.value(QStringLiteral("projectId")).toString()) return false;
    QVariantMap sess = sessions[si].toMap();
    if (sess.value(QStringLiteral("workspaceId")).toString() == targetWorkspaceId) return true;
    sess.insert(QStringLiteral("workspaceId"), targetWorkspaceId);
    sessions[si] = sess;
    writeBackProjectSessions(pi, sessions);
    save();
    emit projectsChanged();
    return true;
}
bool ProjectStore::deleteSession(const QString &sessionId) {
    if (sessionId.isEmpty()) return false;
    int pi = -1, si = -1; QVariantList sessions;
    if (!locateSession(sessionId, &pi, &sessions, &si)) return false;
    sessions.removeAt(si);
    writeBackProjectSessions(pi, sessions);
    if (m_activeSessionId == sessionId) {
        m_activeSessionId = sessions.isEmpty() ? QString() : sessions.first().toMap().value(QStringLiteral("id")).toString();
    }
    save();
    emit projectsChanged();
    return true;
}

void ProjectStore::scheduleGitRefresh() {
    if (m_gitRefreshScheduled) return;
    m_gitRefreshScheduled = true;
    QTimer::singleShot(0, this, &ProjectStore::refreshGitStatus);
}
void ProjectStore::clearGitState() {
    const bool hadData = m_gitDirtyCount != 0
        || !m_gitBranch.isEmpty() || !m_gitChangedFiles.isEmpty() || !m_gitCommits.isEmpty();
    m_gitDirtyCount = 0; m_gitBranch.clear(); m_gitChangedFiles.clear(); m_gitCommits.clear();
    if (hadData) emit gitChanged();
}
void ProjectStore::refreshGitStatus() {
    m_gitRefreshScheduled = false;
    if (m_activeProjectPath.isEmpty() || !GitClient::isGitRepo(m_activeProjectPath)) {
        clearGitState();
        return;
    }
    const GitStatusSnapshot snap = GitClient::readStatusAndLog(m_activeProjectPath, 15);
    m_gitBranch = snap.branch; m_gitDirtyCount = snap.dirtyCount;
    m_gitChangedFiles = snap.changedFiles; m_gitCommits = snap.commits;
    emit gitChanged();
}
QString ProjectStore::commitAllChanges(const QString &message) {
    const QString err = GitClient::commitAllChanges(m_activeProjectPath, message);
    if (!m_activeProjectPath.isEmpty() && GitClient::isGitRepo(m_activeProjectPath)) refreshGitStatus();
    return err;
}
void ProjectStore::browseSubdir(const QString &relPath) {
    QString cleaned = QDir::cleanPath(relPath);
    if (cleaned == QLatin1String(".") || cleaned.startsWith(QLatin1String("..")) || QDir::isAbsolutePath(cleaned)) cleaned.clear();
    m_fileBrowserRelPath = cleaned;
    refreshFiles();
}
void ProjectStore::browseUp() {
    if (m_fileBrowserRelPath.isEmpty()) return;
    const QFileInfo fi(m_fileBrowserRelPath);
    const QString parent = fi.path();
    m_fileBrowserRelPath = (parent == QLatin1String(".") || parent.isEmpty()) ? QString() : parent;
    refreshFiles();
}

void ProjectStore::refreshFiles() {
    m_projectFiles.clear();
    if (m_activeProjectPath.isEmpty() || !QDir(m_activeProjectPath).exists()) {
        emit projectFilesChanged();
        return;
    }
    const QString targetDir = m_fileBrowserRelPath.isEmpty()
        ? m_activeProjectPath : QDir(m_activeProjectPath).filePath(m_fileBrowserRelPath);
    QDir dir(targetDir);
    if (!dir.exists()) { m_fileBrowserRelPath.clear(); dir.setPath(m_activeProjectPath); }
    const QFileInfoList entries = dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
                                                    QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    const QDir rootDir(m_activeProjectPath);
    for (const QFileInfo &fi : entries) {
        if (isIgnoredEntry(fi.fileName())) continue;
        const bool isDir = fi.isDir();
        m_projectFiles.append(QVariantMap{
            {QStringLiteral("name"), fi.fileName()}, {QStringLiteral("path"), QDir::cleanPath(fi.absoluteFilePath())},
            {QStringLiteral("relPath"), QDir::cleanPath(rootDir.relativeFilePath(fi.absoluteFilePath()))},
            {QStringLiteral("isDir"), isDir},
            {QStringLiteral("isMarkdown"), !isDir && isMarkdownPath(fi.fileName())},
        });
    }
    emit projectFilesChanged();
}

QVariantMap ProjectStore::readFileDocument(const QString &absFilePath, bool dark) const {
    const QFileInfo fi(absFilePath);
    QVariantMap result{
        {QStringLiteral("path"), QDir::cleanPath(absFilePath)},
        {QStringLiteral("title"), fi.fileName()},
        {QStringLiteral("exists"), fi.exists() && fi.isFile()},
    };
    QFile f(absFilePath);
    if (!fi.exists() || !fi.isFile() || !f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        result.insert(QStringLiteral("blocks"), QVariantList{});
        return result;
    }
    const QString content = QTextStream(&f).read(kMaxDocumentReadBytes);
    const bool isMd = isMarkdownPath(absFilePath);
    result.insert(QStringLiteral("isMarkdown"), isMd);
    result.insert(QStringLiteral("language"), isMd ? QStringLiteral("markdown") : MarkdownRenderer::detectLanguageFromPath(absFilePath));
    result.insert(QStringLiteral("blocks"), isMd ? MarkdownRenderer::buildDisplayUnits(MarkdownRenderer::parseMarkdownBlocks(content, dark, fi.absolutePath()), false, dark, 1000)
                                                  : MarkdownRenderer::renderSourceCodeBlocks(absFilePath, content, dark));
    return result;
}
