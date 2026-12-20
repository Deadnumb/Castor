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

constexpr int kProjectsSchemaVersion = 1;
constexpr qint64 kMaxDocumentReadBytes = 256 * 1024;

QString inferVendorFromHint(const QString &hint)
{
    const QString s = hint.trimmed().toLower();
    if (s.isEmpty()) return QString();
    if (s.contains(QLatin1String("claude")) || s.contains(QLatin1String("anthropic"))) {
        return QStringLiteral("claude");
    }
    if (s.contains(QLatin1String("antigravity")) || s.contains(QLatin1String("agy"))
        || s.contains(QLatin1String("gemini")) || s.contains(QLatin1String("google"))) {
        return QStringLiteral("antigravity");
    }
    if (s.contains(QLatin1String("opencode"))) {
        return QStringLiteral("opencode");
    }
    if (s.contains(QLatin1String("cursor"))) {
        return QStringLiteral("cursor");
    }
    if (s.contains(QLatin1String("openai")) || s.contains(QLatin1String("codex")) || s.contains(QLatin1String("gpt"))) {
        return QStringLiteral("openai");
    }
    return QString();
}

QString inferSessionVendor(const QVariantMap &sess, const QString &fallbackHint = QString())
{
    const QString fromVendor = inferVendorFromHint(sess.value(QStringLiteral("vendor")).toString());
    if (!fromVendor.isEmpty()) return fromVendor;
    const QString fromProvider = inferVendorFromHint(sess.value(QStringLiteral("provider")).toString());
    if (!fromProvider.isEmpty()) return fromProvider;
    const QString fromModel = inferVendorFromHint(sess.value(QStringLiteral("model")).toString());
    if (!fromModel.isEmpty()) return fromModel;
    const QString fromFallback = inferVendorFromHint(fallbackHint);
    if (!fromFallback.isEmpty()) return fromFallback;
    return QStringLiteral("openai");
}

QString normalizeSessionStatus(const QString &raw, bool liveFallback = false)
{
    const QString s = raw.trimmed().toLower();
    if (s == QLatin1String("running")
        || s == QLatin1String("completed")
        || s == QLatin1String("waiting")
        || s == QLatin1String("failed")
        || s == QLatin1String("idle")) {
        return s;
    }
    return liveFallback ? QStringLiteral("running") : QStringLiteral("idle");
}

QString monogramLetter(const QString &name)
{
    const QString clean = name.trimmed();
    for (const QChar ch : clean) {
        if (ch.isLetterOrNumber()) {
            return QString(ch.toUpper());
        }
    }
    return clean.isEmpty() ? QStringLiteral("?") : clean.left(1).toUpper();
}

int stableColorIndex(const QString &seed)
{
    // 32-bit FNV-1a hash maps project names deterministically onto the 8-color badge palette.
    uint32_t h = 2166136261u;
    for (const QChar ch : seed) {
        h ^= static_cast<uint32_t>(ch.unicode());
        h *= 16777619u;
    }
    return static_cast<int>(h % 8u);
}

bool isIgnoredEntry(const QString &name)
{
    static const QSet<QString> kIgnored = {
        QStringLiteral(".git"),
        QStringLiteral(".xmake"),
        QStringLiteral(".audit"),
        QStringLiteral("build"),
        QStringLiteral("node_modules"),
        QStringLiteral("__pycache__"),
        QStringLiteral(".vs"),
        QStringLiteral(".vscode"),
        QStringLiteral("dist"),
        QStringLiteral("target"),
    };
    return kIgnored.contains(name);
}

bool isMarkdownPath(const QString &filePath)
{
    const QString ext = QFileInfo(filePath).suffix().toLower();
    return ext == QLatin1String("md")
        || ext == QLatin1String("markdown")
        || ext == QLatin1String("mdx");
}

} // namespace

ProjectStore::ProjectStore(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_dataDir(dataDir)
{
}

ProjectStore::~ProjectStore()
{
    castor::core::sharedAsyncFileWriter().flush();
}

QString ProjectStore::baseDataDir() const
{
    return m_dataDir.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        : m_dataDir;
}

QString ProjectStore::projectsStorePath() const
{
    return QDir(baseDataDir()).filePath(QStringLiteral("projects.json"));
}

void ProjectStore::refreshGitMetadata(QVariantMap &proj) const
{
    const QString path = proj.value(QStringLiteral("path")).toString();
    const QString branch = GitClient::readBranchDirect(path);
    proj.insert(QStringLiteral("branch"), branch);
    proj.insert(QStringLiteral("worktrees"), GitClient::readWorktreesDirect(path, branch));
}

void ProjectStore::load()
{
    m_projects.clear();
    m_activeProjectId.clear();
    m_activeProjectName.clear();
    m_activeProjectPath.clear();
    m_activeSessionId.clear();
    m_projectFiles.clear();
    m_fileBrowserRelPath.clear();
    m_gitDirtyCount = 0;
    m_gitBranch.clear();
    m_gitChangedFiles.clear();
    m_gitCommits.clear();

    castor::json::ProjectRegistryDoc doc;
    if (castor::storage::loadProjectsDoc(projectsStorePath(), doc)) {
        for (const auto &projDoc : doc.projects) {
            const QString path = QString::fromStdString(projDoc.path);
            if (path.isEmpty() || !QDir(path).exists()) continue;
            QVariantMap proj = castor::storage::projectDocToMap(projDoc);
            refreshGitMetadata(proj);
            m_projects.append(proj);
        }

        m_nextSessionNum = qMax(1, doc.nextSessionNum.value_or(1));
        m_activeSessionId = QString::fromStdString(doc.activeSessionId);
        if (!m_activeSessionId.isEmpty() && !findSession(m_activeSessionId).found) {
            m_activeSessionId.clear();
        }

        const QString savedProjId = QString::fromStdString(doc.activeProjectId);
        const bool restored = !savedProjId.isEmpty() && selectProjectInternal(savedProjId, false);
        if (!restored && !m_projects.isEmpty()) {
            selectProjectInternal(m_projects.first().toMap().value(QStringLiteral("id")).toString(), false);
        }
    }

    emit projectsChanged();
}

void ProjectStore::save() const
{
    castor::json::ProjectRegistryDoc doc;
    doc.version = kProjectsSchemaVersion;
    doc.activeProjectId = m_activeProjectId.toStdString();
    doc.activeSessionId = m_activeSessionId.toStdString();
    doc.nextSessionNum = qMax(1, m_nextSessionNum);
    doc.projects.reserve(static_cast<std::size_t>(m_projects.size()));

    for (const QVariant &pv : m_projects) {
        doc.projects.push_back(castor::storage::projectMapToDoc(pv.toMap()));
    }
    castor::storage::saveProjectsDoc(projectsStorePath(), doc);
}

void ProjectStore::setActiveProjectName(const QString &name)
{
    if (m_activeProjectName == name) return;
    m_activeProjectName = name;
    emit workspaceChanged();
}

void ProjectStore::setActiveProjectPath(const QString &path)
{
    if (m_activeProjectPath == path) return;
    m_activeProjectPath = path;
    refreshFiles();
    m_gitBranch = GitClient::readBranchDirect(m_activeProjectPath);
    m_gitDirtyCount = 0;
    m_gitChangedFiles.clear();
    m_gitCommits.clear();
    emit gitChanged();
    scheduleGitRefresh();
    emit workspaceChanged();
}

void ProjectStore::setActiveSessionId(const QString &sessionId, bool persist)
{
    m_activeSessionId = sessionId;
    if (persist) {
        save();
    }
}

QString ProjectStore::openProjectFolder(const QString &folderPath)
{
    const QString raw = folderPath.trimmed();
    if (raw.isEmpty()) return QString();
    const QString clean = QDir::cleanPath(QDir(raw).absolutePath());
    if (clean.isEmpty() || !QDir(clean).exists()) return QString();

    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (QDir::cleanPath(proj.value(QStringLiteral("path")).toString()).compare(clean, Qt::CaseInsensitive) == 0) {
            refreshGitMetadata(proj);
            m_projects[i] = proj;
            const QString id = proj.value(QStringLiteral("id")).toString();
            selectProjectInternal(id, true);
            return id;
        }
    }

    const QFileInfo fi(clean);
    const QString name = fi.fileName().isEmpty() ? clean : fi.fileName();
    const QString id = QStringLiteral("proj_") + QUuid::createUuid().toString(QUuid::Id128).left(8);

    QVariantMap proj{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("path"), clean},
        {QStringLiteral("badgeLetter"), monogramLetter(name)},
        {QStringLiteral("iconName"), QString()},
        {QStringLiteral("colorIndex"), stableColorIndex(name)},
        {QStringLiteral("sessions"), QVariantList{}},
    };
    refreshGitMetadata(proj);
    m_projects.prepend(proj);

    emit projectsChanged();
    selectProjectInternal(id, true);
    return id;
}

void ProjectStore::removeProject(const QString &projectId)
{
    for (int i = 0; i < m_projects.size(); ++i) {
        if (m_projects[i].toMap().value(QStringLiteral("id")).toString() != projectId) {
            continue;
        }
        m_projects.removeAt(i);
        if (!m_activeSessionId.isEmpty() && !findSession(m_activeSessionId).found) {
            m_activeSessionId.clear();
        }
        if (m_activeProjectId == projectId) {
            m_activeProjectId.clear();
            m_activeProjectName.clear();
            m_activeProjectPath.clear();
            m_projectFiles.clear();
            m_fileBrowserRelPath.clear();
            if (!m_projects.isEmpty()) {
                selectProjectInternal(m_projects.first().toMap().value(QStringLiteral("id")).toString(), false);
            } else {
                clearGitState();
                emit workspaceChanged();
                emit projectFilesChanged();
            }
        }
        save();
        emit projectsChanged();
        return;
    }
}

void ProjectStore::setProjectAppearance(const QString &projectId, const QString &iconName, int colorIndex)
{
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (proj.value(QStringLiteral("id")).toString() != projectId) {
            continue;
        }
        proj.insert(QStringLiteral("iconName"), iconName);
        if (colorIndex >= 0) {
            proj.insert(QStringLiteral("colorIndex"), colorIndex % 8);
        }
        m_projects[i] = proj;
        save();
        emit projectsChanged();
        return;
    }
}

bool ProjectStore::selectProject(const QString &projectId)
{
    return selectProjectInternal(projectId, true);
}

bool ProjectStore::selectProjectInternal(const QString &projectId, bool persist)
{
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (proj.value(QStringLiteral("id")).toString() != projectId) {
            continue;
        }
        refreshGitMetadata(proj);
        m_projects[i] = proj;
        m_activeProjectId = projectId;
        m_activeProjectName = proj.value(QStringLiteral("name")).toString();
        m_activeProjectPath = proj.value(QStringLiteral("path")).toString();
        m_fileBrowserRelPath.clear();
        refreshFiles();
        m_gitBranch = proj.value(QStringLiteral("branch")).toString();
        m_gitDirtyCount = 0;
        m_gitChangedFiles.clear();
        m_gitCommits.clear();
        emit gitChanged();
        scheduleGitRefresh();
        emit workspaceChanged();
        emit projectsChanged();
        if (persist) {
            save();
        }
        return true;
    }
    return false;
}

QVariantList ProjectStore::projectWorktrees(const QString &projectId) const
{
    const QString targetId = projectId.isEmpty() ? m_activeProjectId : projectId;
    for (const QVariant &pv : m_projects) {
        const QVariantMap proj = pv.toMap();
        if (proj.value(QStringLiteral("id")).toString() != targetId) {
            continue;
        }
        const QString path = proj.value(QStringLiteral("path")).toString();
        const QString branch = proj.value(QStringLiteral("branch")).toString();
        return GitClient::listWorktreeEntries(path, branch);
    }
    return {};
}

ProjectSessionInfo ProjectStore::findSession(const QString &sessionId) const
{
    ProjectSessionInfo info;
    if (sessionId.isEmpty()) return info;

    for (const QVariant &pv : m_projects) {
        const QVariantMap proj = pv.toMap();
        const QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        for (const QVariant &sv : sessions) {
            const QVariantMap sess = sv.toMap();
            if (sess.value(QStringLiteral("id")).toString() == sessionId) {
                info.found = true;
                info.projectId = proj.value(QStringLiteral("id")).toString();
                info.projectName = proj.value(QStringLiteral("name")).toString();
                info.projectPath = proj.value(QStringLiteral("path")).toString();
                info.sessionId = sessionId;
                info.title = sess.value(QStringLiteral("title")).toString();
                info.vendor = inferSessionVendor(sess);
                info.worktree = sess.value(QStringLiteral("worktree")).toString();
                info.worktreePath = sess.value(QStringLiteral("worktreePath")).toString();
                info.live = sess.value(QStringLiteral("live")).toBool();
                info.status = normalizeSessionStatus(sess.value(QStringLiteral("status")).toString(), info.live);
                return info;
            }
        }
    }
    return info;
}

ProjectSessionInfo ProjectStore::createSession(const QString &projectId,
                                                 const QString &vendorOrProvider,
                                                 const QString &worktreeName,
                                                 const QString &worktreePath)
{
    ProjectSessionInfo info;

    QString targetProjId = projectId.isEmpty() ? m_activeProjectId : projectId;
    if (targetProjId.isEmpty() && !m_projects.isEmpty()) {
        targetProjId = m_projects.first().toMap().value(QStringLiteral("id")).toString();
    }
    if (targetProjId.isEmpty()) {
        return info;
    }

    const QString id = QStringLiteral("sess_") + QUuid::createUuid().toString(QUuid::Id128).left(10);
    const QString title = QStringLiteral("新对话 %1").arg(m_nextSessionNum++);
    const QString vendor = inferVendorFromHint(vendorOrProvider).isEmpty()
        ? QStringLiteral("openai")
        : inferVendorFromHint(vendorOrProvider);
    const bool switchingProject = (targetProjId != m_activeProjectId);

    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (proj.value(QStringLiteral("id")).toString() != targetProjId) continue;

        const QString branch = proj.value(QStringLiteral("branch")).toString();
        const QString effectiveWorktree = !worktreeName.trimmed().isEmpty()
            ? worktreeName.trimmed()
            : (branch.isEmpty() ? QStringLiteral("main") : branch);
        const QString effectiveWtPath = worktreePath.trimmed();

        QVariantMap sessEntry{
            {QStringLiteral("id"), id},
            {QStringLiteral("title"), title},
            {QStringLiteral("worktree"), effectiveWorktree},
            {QStringLiteral("vendor"), vendor},
            {QStringLiteral("status"), QStringLiteral("idle")},
            {QStringLiteral("live"), false},
            {QStringLiteral("updatedAt"), QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"))},
        };
        if (!effectiveWtPath.isEmpty()) {
            sessEntry.insert(QStringLiteral("worktreePath"), effectiveWtPath);
        }

        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        sessions.prepend(sessEntry);
        proj.insert(QStringLiteral("sessions"), sessions);
        if (!worktreeName.trimmed().isEmpty()) {
            refreshGitMetadata(proj);
        }
        m_projects[i] = proj;

        m_activeProjectId = targetProjId;
        m_activeProjectName = proj.value(QStringLiteral("name")).toString();
        m_activeProjectPath = proj.value(QStringLiteral("path")).toString();
        m_activeSessionId = id;

        info.found = true;
        info.projectId = targetProjId;
        info.projectName = m_activeProjectName;
        info.projectPath = m_activeProjectPath;
        info.sessionId = id;
        info.title = title;
        info.vendor = vendor;
        info.worktree = effectiveWorktree;
        info.worktreePath = effectiveWtPath;
        info.status = QStringLiteral("idle");
        info.live = false;
        break;
    }

    if (!info.found) {
        return info;
    }

    if (switchingProject) {
        m_fileBrowserRelPath.clear();
        refreshFiles();
        m_gitBranch = GitClient::readBranchDirect(m_activeProjectPath);
        m_gitDirtyCount = 0;
        m_gitChangedFiles.clear();
        m_gitCommits.clear();
        emit gitChanged();
        scheduleGitRefresh();
    }

    save();
    emit projectsChanged();
    emit workspaceChanged();
    return info;
}

QString ProjectStore::updateSessionMetadata(const QString &sessionId,
                                            bool live,
                                            const QString &titleIfDefault)
{
    if (sessionId.isEmpty()) return QString();

    const QString nowStr = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"));
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        for (int j = 0; j < sessions.size(); ++j) {
            QVariantMap sess = sessions[j].toMap();
            if (sess.value(QStringLiteral("id")).toString() != sessionId) {
                continue;
            }
            sess.insert(QStringLiteral("live"), live);
            sess.insert(QStringLiteral("updatedAt"), nowStr);
            if (!sess.contains(QStringLiteral("vendor"))) {
                sess.insert(QStringLiteral("vendor"), inferSessionVendor(sess));
            }
            if (live) {
                sess.insert(QStringLiteral("status"), QStringLiteral("running"));
            } else {
                const QString curStatus = sess.value(QStringLiteral("status")).toString();
                if (curStatus.isEmpty() || curStatus == QLatin1String("running")) {
                    sess.insert(QStringLiteral("status"), QStringLiteral("idle"));
                }
            }

            QString effectiveTitle = sess.value(QStringLiteral("title")).toString();
            if (!titleIfDefault.isEmpty() && effectiveTitle.startsWith(QStringLiteral("新对话 "))) {
                effectiveTitle = titleIfDefault.left(28).trimmed();
                sess.insert(QStringLiteral("title"), effectiveTitle);
            }
            sessions[j] = sess;
            proj.insert(QStringLiteral("sessions"), sessions);
            m_projects[i] = proj;
            save();
            emit projectsChanged();
            return effectiveTitle;
        }
    }
    return QString();
}

void ProjectStore::setSessionStatus(const QString &sessionId, const QString &status)
{
    if (sessionId.isEmpty()) return;
    const QString norm = normalizeSessionStatus(status, false);
    const bool isRunning = (norm == QLatin1String("running"));

    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        for (int j = 0; j < sessions.size(); ++j) {
            QVariantMap sess = sessions[j].toMap();
            if (sess.value(QStringLiteral("id")).toString() != sessionId) {
                continue;
            }
            if (sess.value(QStringLiteral("status")).toString() == norm
                && sess.value(QStringLiteral("live")).toBool() == isRunning) {
                return;
            }
            sess.insert(QStringLiteral("status"), norm);
            sess.insert(QStringLiteral("live"), isRunning);
            if (!sess.contains(QStringLiteral("vendor"))) {
                sess.insert(QStringLiteral("vendor"), inferSessionVendor(sess));
            }
            sessions[j] = sess;
            proj.insert(QStringLiteral("sessions"), sessions);
            m_projects[i] = proj;
            emit projectsChanged();
            return;
        }
    }
}

void ProjectStore::setSessionVendor(const QString &sessionId, const QString &vendorOrProvider)
{
    if (sessionId.isEmpty()) return;
    const QString inferred = inferVendorFromHint(vendorOrProvider);
    const QString vendor = inferred.isEmpty() ? QStringLiteral("openai") : inferred;

    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        for (int j = 0; j < sessions.size(); ++j) {
            QVariantMap sess = sessions[j].toMap();
            if (sess.value(QStringLiteral("id")).toString() != sessionId) {
                continue;
            }
            if (sess.value(QStringLiteral("vendor")).toString() == vendor) {
                return;
            }
            sess.insert(QStringLiteral("vendor"), vendor);
            sessions[j] = sess;
            proj.insert(QStringLiteral("sessions"), sessions);
            m_projects[i] = proj;
            save();
            emit projectsChanged();
            return;
        }
    }
}

void ProjectStore::scheduleGitRefresh()
{
    if (m_gitRefreshScheduled) return;
    m_gitRefreshScheduled = true;
    QTimer::singleShot(0, this, &ProjectStore::refreshGitStatus);
}

void ProjectStore::clearGitState()
{
    const bool hadData = m_gitDirtyCount != 0
        || !m_gitBranch.isEmpty()
        || !m_gitChangedFiles.isEmpty()
        || !m_gitCommits.isEmpty();
    m_gitDirtyCount = 0;
    m_gitBranch.clear();
    m_gitChangedFiles.clear();
    m_gitCommits.clear();
    if (hadData) {
        emit gitChanged();
    }
}

void ProjectStore::refreshGitStatus()
{
    m_gitRefreshScheduled = false;

    if (m_activeProjectPath.isEmpty() || !GitClient::isGitRepo(m_activeProjectPath)) {
        clearGitState();
        return;
    }

    const GitStatusSnapshot snap = GitClient::readStatusAndLog(m_activeProjectPath, 15);
    m_gitBranch = snap.branch;
    m_gitDirtyCount = snap.dirtyCount;
    m_gitChangedFiles = snap.changedFiles;
    m_gitCommits = snap.commits;
    emit gitChanged();
}

QString ProjectStore::commitAllChanges(const QString &message)
{
    const QString err = GitClient::commitAllChanges(m_activeProjectPath, message);
    if (!m_activeProjectPath.isEmpty() && GitClient::isGitRepo(m_activeProjectPath)) {
        refreshGitStatus();
    }
    return err;
}

void ProjectStore::browseSubdir(const QString &relPath)
{
    QString cleaned = QDir::cleanPath(relPath);
    if (cleaned == QLatin1String(".") || cleaned.startsWith(QLatin1String("..")) || QDir::isAbsolutePath(cleaned)) {
        cleaned.clear();
    }
    m_fileBrowserRelPath = cleaned;
    refreshFiles();
}

void ProjectStore::browseUp()
{
    if (m_fileBrowserRelPath.isEmpty()) return;
    const QFileInfo fi(m_fileBrowserRelPath);
    const QString parent = fi.path();
    m_fileBrowserRelPath = (parent == QLatin1String(".") || parent.isEmpty()) ? QString() : parent;
    refreshFiles();
}

void ProjectStore::refreshFiles()
{
    m_projectFiles.clear();
    if (m_activeProjectPath.isEmpty() || !QDir(m_activeProjectPath).exists()) {
        emit projectFilesChanged();
        return;
    }

    const QString targetDir = m_fileBrowserRelPath.isEmpty()
        ? m_activeProjectPath
        : QDir(m_activeProjectPath).filePath(m_fileBrowserRelPath);
    QDir dir(targetDir);
    if (!dir.exists()) {
        m_fileBrowserRelPath.clear();
        dir.setPath(m_activeProjectPath);
    }

    const QFileInfoList entries = dir.entryInfoList(
        QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
        QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);

    const QDir rootDir(m_activeProjectPath);
    for (const QFileInfo &fi : entries) {
        if (isIgnoredEntry(fi.fileName())) continue;
        const bool isDir = fi.isDir();
        const QString rel = QDir::cleanPath(rootDir.relativeFilePath(fi.absoluteFilePath()));
        m_projectFiles.append(QVariantMap{
            {QStringLiteral("name"), fi.fileName()},
            {QStringLiteral("path"), QDir::cleanPath(fi.absoluteFilePath())},
            {QStringLiteral("relPath"), rel},
            {QStringLiteral("isDir"), isDir},
            {QStringLiteral("isMarkdown"), !isDir && isMarkdownPath(fi.fileName())},
        });
    }
    emit projectFilesChanged();
}

QVariantMap ProjectStore::readFileDocument(const QString &absFilePath, bool dark) const
{
    QVariantMap result;
    const QFileInfo fi(absFilePath);
    result.insert(QStringLiteral("path"), QDir::cleanPath(absFilePath));
    result.insert(QStringLiteral("title"), fi.fileName());
    result.insert(QStringLiteral("exists"), fi.exists() && fi.isFile());

    if (!fi.exists() || !fi.isFile()) {
        result.insert(QStringLiteral("blocks"), QVariantList{});
        return result;
    }

    QFile f(absFilePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        result.insert(QStringLiteral("blocks"), QVariantList{});
        return result;
    }

    QTextStream ts(&f);
    const QString content = ts.read(kMaxDocumentReadBytes);
    const bool isMd = isMarkdownPath(absFilePath);
    result.insert(QStringLiteral("isMarkdown"), isMd);
    result.insert(QStringLiteral("language"),
                  isMd ? QStringLiteral("markdown")
                       : MarkdownRenderer::detectLanguageFromPath(absFilePath));
    result.insert(QStringLiteral("blocks"),
                  isMd ? MarkdownRenderer::parseMarkdownBlocks(content, dark, fi.absolutePath())
                       : MarkdownRenderer::renderSourceCodeBlocks(absFilePath, content, dark));
    return result;
}
