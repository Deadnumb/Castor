#include "project_store.h"

#include "core/markdown_renderer.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>
#include <QTimer>
#include <QUuid>
#include <QtGlobal>
#include <cstdint>

namespace {

constexpr int kProjectsSchemaVersion = 1;
constexpr qint64 kMaxDocumentReadBytes = 256 * 1024;
constexpr int kGitReadTimeoutMs = 1500;
constexpr int kGitWriteTimeoutMs = 2500;
constexpr int kMaxGitChangedFiles = 200;

QString inferVendorFromHint(const QString &hint)
{
    const QString s = hint.trimmed().toLower();
    if (s.isEmpty()) return QString();
    if (s.contains(QLatin1String("claude")) || s.contains(QLatin1String("anthropic"))) {
        return QStringLiteral("claude");
    }
    if (s.contains(QLatin1String("gemini")) || s.contains(QLatin1String("google"))) {
        return QStringLiteral("gemini");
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

QString providerForSchema(const QVariantMap &sess)
{
    const QString p = sess.value(QStringLiteral("provider")).toString().trimmed().toLower();
    if (p == QLatin1String("codex")
        || p == QLatin1String("claude")
        || p == QLatin1String("acp")
        || p == QLatin1String("terminal")) {
        return p;
    }
    const QString v = sess.value(QStringLiteral("vendor")).toString().trimmed().toLower();
    if (v == QLatin1String("claude")) return QStringLiteral("claude");
    if (v == QLatin1String("openai")) return QStringLiteral("codex");
    return QString();
}

struct GitCmdResult {
    bool ok = false;
    QString stdoutText;
    QString stderrText;
    QString error;
};

GitCmdResult runGitCommand(const QString &workingDir, const QStringList &args, int timeoutMs)
{
    GitCmdResult res;
    if (workingDir.isEmpty() || !QDir(workingDir).exists()) {
        res.error = QStringLiteral("工作区目录不存在");
        return res;
    }

    QProcess proc;
    proc.setWorkingDirectory(workingDir);
    proc.setProgram(QStringLiteral("git"));

    QStringList fullArgs;
    fullArgs.reserve(args.size() + 2);
    fullArgs << QStringLiteral("-c") << QStringLiteral("core.quotepath=false");
    fullArgs.append(args);
    proc.setArguments(fullArgs);

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    proc.setProcessEnvironment(env);

    proc.start();
    if (!proc.waitForStarted(qMin(timeoutMs, 500))) {
        res.error = QStringLiteral("无法启动 git");
        return res;
    }
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(200);
        res.error = QStringLiteral("Git 命令超时");
        return res;
    }

    res.stdoutText = QString::fromUtf8(proc.readAllStandardOutput());
    res.stderrText = QString::fromUtf8(proc.readAllStandardError());
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        const QString detail = res.stderrText.trimmed().isEmpty()
            ? res.stdoutText.trimmed()
            : res.stderrText.trimmed();
        res.error = detail.isEmpty() ? QStringLiteral("Git 命令执行失败") : detail.left(200);
        return res;
    }

    res.ok = true;
    return res;
}

QString mapPorcelainStatus(QChar x, QChar y)
{
    if (x == QLatin1Char('?') && y == QLatin1Char('?')) return QStringLiteral("?");
    if (x == QLatin1Char('R') || y == QLatin1Char('R')) return QStringLiteral("R");
    if (x == QLatin1Char('A') || y == QLatin1Char('A')) return QStringLiteral("A");
    if (x == QLatin1Char('D') || y == QLatin1Char('D')) return QStringLiteral("D");
    return QStringLiteral("M");
}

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
    m_gitDirtyCount = 0;
    m_gitBranch.clear();
    m_gitChangedFiles.clear();
    m_gitCommits.clear();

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
                    s.insert(QStringLiteral("vendor"), inferSessionVendor(s));
                    QString status = normalizeSessionStatus(s.value(QStringLiteral("status")).toString(), false);
                    if (status == QLatin1String("running")) {
                        status = QStringLiteral("idle");
                    }
                    s.insert(QStringLiteral("status"), status);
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

    QJsonArray persistedProjects;
    for (const QVariant &pv : m_projects) {
        QVariantMap proj = pv.toMap();
        QVariantList cleanSessions;
        const QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        for (const QVariant &sv : sessions) {
            const QVariantMap sess = sv.toMap();
            QVariantMap persistedSess{
                {QStringLiteral("id"), sess.value(QStringLiteral("id")).toString()},
                {QStringLiteral("title"), sess.value(QStringLiteral("title")).toString()},
            };
            if (sess.contains(QStringLiteral("worktree"))) {
                persistedSess.insert(QStringLiteral("worktree"), sess.value(QStringLiteral("worktree")).toString());
            }
            if (sess.contains(QStringLiteral("live"))) {
                persistedSess.insert(QStringLiteral("live"), sess.value(QStringLiteral("live")).toBool());
            }
            if (sess.contains(QStringLiteral("updatedAt"))) {
                persistedSess.insert(QStringLiteral("updatedAt"), sess.value(QStringLiteral("updatedAt")).toString());
            }
            const QString provider = providerForSchema(sess);
            if (!provider.isEmpty()) {
                persistedSess.insert(QStringLiteral("provider"), provider);
            }
            const QString threadId = sess.value(QStringLiteral("threadId")).toString();
            if (!threadId.isEmpty()) {
                persistedSess.insert(QStringLiteral("threadId"), threadId);
            }
            cleanSessions.append(persistedSess);
        }
        proj.insert(QStringLiteral("sessions"), cleanSessions);
        persistedProjects.append(QJsonObject::fromVariantMap(proj));
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kProjectsSchemaVersion);
    root.insert(QStringLiteral("activeProjectId"), m_activeProjectId);
    root.insert(QStringLiteral("activeSessionId"), m_activeSessionId);
    root.insert(QStringLiteral("nextSessionNum"), m_nextSessionNum);
    root.insert(QStringLiteral("projects"), persistedProjects);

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
    m_gitBranch = readGitBranchDirect(m_activeProjectPath);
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
                info.live = sess.value(QStringLiteral("live")).toBool();
                info.status = normalizeSessionStatus(sess.value(QStringLiteral("status")).toString(), info.live);
                return info;
            }
        }
    }
    return info;
}

ProjectSessionInfo ProjectStore::createSession(const QString &projectId,
                                                 const QString &vendorOrProvider)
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
        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        sessions.prepend(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("title"), title},
            {QStringLiteral("worktree"), branch.isEmpty() ? QStringLiteral("main") : branch},
            {QStringLiteral("vendor"), vendor},
            {QStringLiteral("status"), QStringLiteral("idle")},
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
        info.vendor = vendor;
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
        m_gitBranch = readGitBranchDirect(m_activeProjectPath);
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

    if (m_activeProjectPath.isEmpty() || resolveGitDir(m_activeProjectPath).isEmpty()) {
        clearGitState();
        return;
    }

    const QString repoPath = m_activeProjectPath;
    m_gitBranch = readGitBranchDirect(repoPath);

    QVariantList changedFiles;
    int dirtyCount = 0;
    const GitCmdResult statusRes = runGitCommand(
        repoPath,
        {QStringLiteral("--no-optional-locks"), QStringLiteral("status"), QStringLiteral("--porcelain=v1")},
        kGitReadTimeoutMs);
    if (statusRes.ok) {
        const QStringList lines = statusRes.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (QString line : lines) {
            if (line.endsWith(QLatin1Char('\r'))) {
                line.chop(1);
            }
            if (line.size() < 4) continue;

            const QChar x = line.at(0);
            const QChar y = line.at(1);
            QString rawPath = line.mid(3).trimmed();
            if (rawPath.isEmpty()) continue;

            const qsizetype arrowIdx = rawPath.indexOf(QLatin1String(" -> "));
            if (arrowIdx >= 0) {
                rawPath = rawPath.mid(arrowIdx + 4).trimmed();
            }
            if (rawPath.size() >= 2 && rawPath.startsWith(QLatin1Char('"')) && rawPath.endsWith(QLatin1Char('"'))) {
                rawPath = rawPath.mid(1, rawPath.size() - 2);
            }

            QString normPath = rawPath;
            normPath.replace(QLatin1Char('\\'), QLatin1Char('/'));
            const QString trimmedPath = normPath.endsWith(QLatin1Char('/'))
                ? normPath.left(normPath.size() - 1)
                : normPath;
            const qsizetype slash = trimmedPath.lastIndexOf(QLatin1Char('/'));
            const QString name = (slash >= 0) ? trimmedPath.mid(slash + 1) : trimmedPath;
            const QString dir = (slash >= 0) ? trimmedPath.left(slash) : QString();

            ++dirtyCount;
            if (changedFiles.size() < kMaxGitChangedFiles) {
                changedFiles.append(QVariantMap{
                    {QStringLiteral("path"), normPath},
                    {QStringLiteral("name"), name},
                    {QStringLiteral("dir"), dir},
                    {QStringLiteral("status"), mapPorcelainStatus(x, y)},
                });
            }
        }
    }

    QVariantList commits;
    const GitCmdResult logRes = runGitCommand(
        repoPath,
        {QStringLiteral("--no-optional-locks"),
         QStringLiteral("log"),
         QStringLiteral("-n"),
         QStringLiteral("15"),
         QStringLiteral("--format=%h%x1f%s%x1f%D")},
        kGitReadTimeoutMs);
    if (logRes.ok) {
        const QStringList lines = logRes.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (QString line : lines) {
            if (line.endsWith(QLatin1Char('\r'))) {
                line.chop(1);
            }
            const QStringList parts = line.split(QChar(0x1f));
            if (parts.isEmpty()) continue;
            const QString hash = parts.value(0).trimmed();
            if (hash.isEmpty()) continue;
            const QString subject = parts.value(1).trimmed();
            const QString refsRaw = parts.value(2).trimmed();

            bool isHead = false;
            QString refName;
            if (!refsRaw.isEmpty()) {
                const QStringList refs = refsRaw.split(QLatin1Char(','), Qt::SkipEmptyParts);
                for (const QString &rawRef : refs) {
                    const QString piece = rawRef.trimmed();
                    if (piece.startsWith(QLatin1String("HEAD -> "))) {
                        isHead = true;
                        refName = piece.mid(8).trimmed();
                    } else if (piece == QLatin1String("HEAD")) {
                        isHead = true;
                        if (refName.isEmpty()) {
                            refName = QStringLiteral("HEAD");
                        }
                    } else if (refName.isEmpty() && !piece.endsWith(QLatin1String("/HEAD"))) {
                        refName = piece.startsWith(QLatin1String("tag: "))
                            ? piece.mid(5).trimmed()
                            : piece;
                    }
                }
            }

            const int lane = (!isHead && !refName.isEmpty() && refName != m_gitBranch) ? 1 : 0;
            commits.append(QVariantMap{
                {QStringLiteral("hash"), hash},
                {QStringLiteral("subject"), subject},
                {QStringLiteral("refName"), refName},
                {QStringLiteral("isHead"), isHead},
                {QStringLiteral("lane"), lane},
            });
        }
    }

    m_gitDirtyCount = dirtyCount;
    m_gitChangedFiles = changedFiles;
    m_gitCommits = commits;
    emit gitChanged();
}

QString ProjectStore::commitAllChanges(const QString &message)
{
    const QString trimmed = message.trimmed();
    if (trimmed.isEmpty()) {
        return QStringLiteral("请输入提交信息");
    }
    if (m_activeProjectPath.isEmpty() || resolveGitDir(m_activeProjectPath).isEmpty()) {
        return QStringLiteral("当前目录不是 Git 仓库");
    }

    const GitCmdResult addRes = runGitCommand(
        m_activeProjectPath,
        {QStringLiteral("add"), QStringLiteral("-A")},
        kGitReadTimeoutMs);
    if (!addRes.ok) {
        return addRes.error;
    }

    const GitCmdResult commitRes = runGitCommand(
        m_activeProjectPath,
        {QStringLiteral("commit"), QStringLiteral("-m"), trimmed},
        kGitWriteTimeoutMs);
    refreshGitStatus();
    if (!commitRes.ok) {
        return commitRes.error;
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
