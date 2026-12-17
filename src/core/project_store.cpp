#include "project_store.h"

#include "core/markdown_renderer.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>
#include <QUuid>
#include <QtGlobal>
#include <cstdint>

namespace {

constexpr int kProjectsSchemaVersion = 1;
constexpr qint64 kMaxDocumentReadBytes = 256 * 1024;

QString resolveGitDir(const QString &repoPath)
{
    if (repoPath.isEmpty()) return QString();
    const QDir dir(repoPath);
    QString gitDirPath = dir.filePath(QStringLiteral(".git"));
    const QFileInfo gi(gitDirPath);
    if (!gi.exists()) return QString();

    if (gi.isFile()) {
        QFile gf(gitDirPath);
        if (gf.open(QIODevice::ReadOnly | QIODevice::Text)) {
            const QString line = QString::fromUtf8(gf.readLine()).trimmed();
            if (line.startsWith(QStringLiteral("gitdir:"))) {
                const QString target = line.mid(7).trimmed();
                gitDirPath = QFileInfo(target).isAbsolute() ? target : dir.filePath(target);
            }
        }
    }
    return QDir::cleanPath(gitDirPath);
}

QString readHeadBranch(const QString &headFilePath)
{
    QFile headFile(headFilePath);
    if (!headFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }
    const QString head = QString::fromUtf8(headFile.readLine()).trimmed();
    const QString prefix = QStringLiteral("ref: refs/heads/");
    if (head.startsWith(prefix)) {
        return head.mid(prefix.size());
    }
    return head.left(7);
}

QString readGitBranchDirect(const QString &repoPath)
{
    const QString gitDirPath = resolveGitDir(repoPath);
    if (gitDirPath.isEmpty()) return QString();
    return readHeadBranch(QDir(gitDirPath).filePath(QStringLiteral("HEAD")));
}

QVariantList readGitWorktreesDirect(const QString &repoPath, const QString &mainBranch)
{
    QVariantList result;
    if (!mainBranch.isEmpty()) {
        result.append(mainBranch);
    }

    const QString gitDirPath = resolveGitDir(repoPath);
    if (gitDirPath.isEmpty()) return result;

    // Linked worktrees store a `commondir` pointer back to the shared `.git` root
    // where sibling worktree metadata lives under `worktrees/`.
    QString commonGitDir = gitDirPath;
    QFile commonFile(QDir(gitDirPath).filePath(QStringLiteral("commondir")));
    if (commonFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QString rel = QString::fromUtf8(commonFile.readLine()).trimmed();
        if (!rel.isEmpty()) {
            commonGitDir = QFileInfo(rel).isAbsolute()
                ? QDir::cleanPath(rel)
                : QDir::cleanPath(QDir(gitDirPath).filePath(rel));
        }
    }

    QDir wtDir(QDir(commonGitDir).filePath(QStringLiteral("worktrees")));
    if (!wtDir.exists()) return result;

    const QStringList entries = wtDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : entries) {
        const QString parsed = readHeadBranch(wtDir.filePath(name + QStringLiteral("/HEAD")));
        const QString branch = parsed.isEmpty() ? name : parsed;
        if (!result.contains(branch)) {
            result.append(branch);
        }
    }
    return result;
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
    const QString branch = readGitBranchDirect(path);
    proj.insert(QStringLiteral("branch"), branch);
    proj.insert(QStringLiteral("worktrees"), readGitWorktreesDirect(path, branch));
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

    QFile f(projectsStorePath());
    if (f.exists() && f.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (doc.isObject()) {
            const QJsonObject root = doc.object();
            const QVariantList arr = root.value(QStringLiteral("projects")).toArray().toVariantList();
            for (const QVariant &v : arr) {
                QVariantMap proj = v.toMap();
                const QString path = proj.value(QStringLiteral("path")).toString();
                if (path.isEmpty() || !QDir(path).exists()) continue;
                refreshGitMetadata(proj);

                // Reset runtime-only live indicators on startup because no child agents
                // are running until the user explicitly starts a turn.
                QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
                for (int i = 0; i < sessions.size(); ++i) {
                    QVariantMap s = sessions[i].toMap();
                    s.insert(QStringLiteral("live"), false);
                    sessions[i] = s;
                }
                proj.insert(QStringLiteral("sessions"), sessions);
                m_projects.append(proj);
            }

            m_nextSessionNum = qMax(1, root.value(QStringLiteral("nextSessionNum")).toInt(1));
            m_activeSessionId = root.value(QStringLiteral("activeSessionId")).toString();
            if (!m_activeSessionId.isEmpty() && !findSession(m_activeSessionId).found) {
                m_activeSessionId.clear();
            }

            const QString savedProjId = root.value(QStringLiteral("activeProjectId")).toString();
            const bool restored = !savedProjId.isEmpty() && selectProjectInternal(savedProjId, false);
            if (!restored && !m_projects.isEmpty()) {
                selectProjectInternal(m_projects.first().toMap().value(QStringLiteral("id")).toString(), false);
            }
        }
    }

    emit projectsChanged();
}

void ProjectStore::save() const
{
    const QString path = projectsStorePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject root;
    root.insert(QStringLiteral("version"), kProjectsSchemaVersion);
    root.insert(QStringLiteral("activeProjectId"), m_activeProjectId);
    root.insert(QStringLiteral("activeSessionId"), m_activeSessionId);
    root.insert(QStringLiteral("nextSessionNum"), m_nextSessionNum);
    root.insert(QStringLiteral("projects"), QJsonArray::fromVariantList(m_projects));

    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    }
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
    const QString clean = QDir::cleanPath(folderPath.trimmed());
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
        emit workspaceChanged();
        emit projectsChanged();
        if (persist) {
            save();
        }
        return true;
    }
    return false;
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
                info.live = sess.value(QStringLiteral("live")).toBool();
                return info;
            }
        }
    }
    return info;
}

ProjectSessionInfo ProjectStore::createSession(const QString &projectId)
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
    const bool switchingProject = (targetProjId != m_activeProjectId);

    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (proj.value(QStringLiteral("id")).toString() != targetProjId) continue;

        const QString branch = proj.value(QStringLiteral("branch")).toString();
        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        sessions.prepend(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("title"), title},
            {QStringLiteral("worktree"), branch.isEmpty() ? QStringLiteral("main") : branch},
            {QStringLiteral("live"), false},
            {QStringLiteral("updatedAt"), QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"))},
        });
        proj.insert(QStringLiteral("sessions"), sessions);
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
        info.live = false;
        break;
    }

    if (!info.found) {
        return info;
    }

    if (switchingProject) {
        m_fileBrowserRelPath.clear();
        refreshFiles();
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
