#include "agent_bridge.h"

#include "core/markdown_renderer.h"

#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <QTextStream>
#include <QUuid>
#include <algorithm>

namespace {

QString readGitBranchFast(const QString &repoPath)
{
    if (repoPath.isEmpty()) return QString();
    QDir dir(repoPath);
    QString gitDirPath = dir.filePath(QStringLiteral(".git"));
    QFileInfo gi(gitDirPath);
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

    QFile headFile(QDir(gitDirPath).filePath(QStringLiteral("HEAD")));
    if (!headFile.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
    const QString head = QString::fromUtf8(headFile.readLine()).trimmed();
    const QString prefix = QStringLiteral("ref: refs/heads/");
    if (head.startsWith(prefix)) {
        return head.mid(prefix.size());
    }
    return head.left(7);
}

QVariantList readGitWorktreesFast(const QString &repoPath, const QString &mainBranch)
{
    QVariantList result;
    if (!mainBranch.isEmpty()) {
        result.append(mainBranch);
    }
    QDir wtDir(QDir(repoPath).filePath(QStringLiteral(".git/worktrees")));
    if (!wtDir.exists()) return result;

    const QStringList entries = wtDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : entries) {
        QFile hf(wtDir.filePath(name + QStringLiteral("/HEAD")));
        QString branch = name;
        if (hf.open(QIODevice::ReadOnly | QIODevice::Text)) {
            const QString head = QString::fromUtf8(hf.readLine()).trimmed();
            const QString prefix = QStringLiteral("ref: refs/heads/");
            if (head.startsWith(prefix)) branch = head.mid(prefix.size());
        }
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
    return ext == QLatin1String("md") || ext == QLatin1String("markdown") || ext == QLatin1String("mdx");
}

} // namespace

AgentBridge::AgentBridge(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_dataDir(dataDir)
    , m_codex(std::make_unique<CodexDriver>(this))
{
    wireCodexDriver();
    loadProjects();
}

AgentBridge::~AgentBridge()
{
    if (m_codex) {
        m_codex->stop();
    }
}

QString AgentBridge::baseDataDir() const
{
    return m_dataDir.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        : m_dataDir;
}

QString AgentBridge::projectsStorePath() const
{
    return QDir(baseDataDir()).filePath(QStringLiteral("projects.json"));
}

QString AgentBridge::sessionsDirPath() const
{
    return QDir(baseDataDir()).filePath(QStringLiteral("sessions"));
}

QString AgentBridge::sessionFilePath(const QString &sessionId) const
{
    return QDir(sessionsDirPath()).filePath(sessionId + QStringLiteral(".jsonl"));
}

void AgentBridge::wireCodexDriver()
{
    connect(m_codex.get(), &CodexDriver::traceUpdated, this, [this](const QString &icon, const QString &text, const QString &ms) {
        if (m_messages.isEmpty()) return;
        QVariantMap last = m_messages.last().toMap();
        if (last.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;
        last.insert(QStringLiteral("traceIcon"), icon);
        last.insert(QStringLiteral("traceText"), text);
        last.insert(QStringLiteral("traceMs"), ms);
        m_messages[m_messages.size() - 1] = last;
        emit messagesChanged();
    });

    connect(m_codex.get(), &CodexDriver::threadOpened, this, [this](const QString &threadId, const QString &modelName) {
        m_activeThreadId = threadId;
        if (!modelName.isEmpty()) {
            setActiveModel(QStringLiteral("codex · %1").arg(modelName));
        }
        if (!m_activeSessionId.isEmpty()) {
            appendSessionEvent(m_activeSessionId, QVariantMap{
                {QStringLiteral("kind"), QStringLiteral("session.created")},
                {QStringLiteral("provider"), QStringLiteral("codex")},
                {QStringLiteral("threadId"), threadId},
            });
        }
    });

    connect(m_codex.get(), &CodexDriver::deltaReceived, this, [this](const QString &delta) {
        if (m_messages.isEmpty()) return;
        QVariantMap last = m_messages.last().toMap();
        if (last.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;
        last.insert(QStringLiteral("text"), last.value(QStringLiteral("text")).toString() + delta);
        m_messages[m_messages.size() - 1] = last;
        emit messagesChanged();
    });

    connect(m_codex.get(), &CodexDriver::turnCompleted, this, [this](const QString &, const QString &errorDetail) {
        if (!m_messages.isEmpty()) {
            QVariantMap last = m_messages.last().toMap();
            if (!errorDetail.isEmpty() && last.value(QStringLiteral("role")).toString() == QLatin1String("assistant")) {
                const QString existing = last.value(QStringLiteral("text")).toString();
                if (!existing.contains(errorDetail)) {
                    last.insert(QStringLiteral("text"), existing.isEmpty() ? errorDetail : (existing + QStringLiteral("\n\n") + errorDetail));
                    m_messages[m_messages.size() - 1] = last;
                    emit messagesChanged();
                }
            }
            if (!m_activeSessionId.isEmpty()) {
                appendSessionEvent(m_activeSessionId, m_messages.last().toMap());
            }
        }
        if (m_streaming) {
            m_streaming = false;
            emit streamingChanged();
        }
    });

    connect(m_codex.get(), &CodexDriver::errorOccurred, this, [this](const QString &msg) {
        if (!m_messages.isEmpty()) {
            QVariantMap last = m_messages.last().toMap();
            if (last.value(QStringLiteral("role")).toString() == QLatin1String("assistant")) {
                const QString existing = last.value(QStringLiteral("text")).toString();
                last.insert(QStringLiteral("text"), existing.isEmpty() ? msg : (existing + QStringLiteral("\n\n") + msg));
                last.insert(QStringLiteral("traceIcon"), QStringLiteral("zap"));
                last.insert(QStringLiteral("traceText"), QStringLiteral("codex app-server error"));
                m_messages[m_messages.size() - 1] = last;
                emit messagesChanged();
                if (!m_activeSessionId.isEmpty()) {
                    appendSessionEvent(m_activeSessionId, last);
                }
            }
        }
        if (m_streaming) {
            m_streaming = false;
            emit streamingChanged();
        }
    });

    connect(m_codex.get(), &CodexDriver::processStopped, this, [this]() {
        if (m_streaming) {
            m_streaming = false;
            emit streamingChanged();
        }
    });
}

void AgentBridge::refreshGitMetadata(QVariantMap &proj) const
{
    const QString path = proj.value(QStringLiteral("path")).toString();
    const QString branch = readGitBranchFast(path);
    proj.insert(QStringLiteral("branch"), branch);
    proj.insert(QStringLiteral("worktrees"), readGitWorktreesFast(path, branch));
}

void AgentBridge::loadProjects()
{
    m_projects.clear();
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
                // Reset runtime-only live flags to false on fresh launch (zero background agents!)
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
            const QString savedProjId = root.value(QStringLiteral("activeProjectId")).toString();
            const QString savedSessId = root.value(QStringLiteral("activeSessionId")).toString();
            if (!savedProjId.isEmpty()) {
                selectProject(savedProjId);
            } else if (!m_projects.isEmpty()) {
                selectProject(m_projects.first().toMap().value(QStringLiteral("id")).toString());
            }
            if (!savedSessId.isEmpty()) {
                selectSession(savedSessId);
            }
        }
    }
    emit projectsChanged();
}

void AgentBridge::saveProjects() const
{
    const QString path = projectsStorePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("activeProjectId"), m_activeProjectId);
    root.insert(QStringLiteral("activeSessionId"), m_activeSessionId);
    root.insert(QStringLiteral("nextSessionNum"), m_nextSessionNum);
    root.insert(QStringLiteral("projects"), QJsonArray::fromVariantList(m_projects));

    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    }
}

QString AgentBridge::openProjectFolder(const QString &folderPath)
{
    const QString clean = QDir::cleanPath(folderPath.trimmed());
    if (clean.isEmpty() || !QDir(clean).exists()) return QString();

    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (QDir::cleanPath(proj.value(QStringLiteral("path")).toString()).compare(clean, Qt::CaseInsensitive) == 0) {
            refreshGitMetadata(proj);
            m_projects[i] = proj;
            const QString id = proj.value(QStringLiteral("id")).toString();
            selectProject(id);
            saveProjects();
            emit projectsChanged();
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
    selectProject(id);
    saveProjects();
    return id;
}

void AgentBridge::removeProject(const QString &projectId)
{
    for (int i = 0; i < m_projects.size(); ++i) {
        if (m_projects[i].toMap().value(QStringLiteral("id")).toString() == projectId) {
            m_projects.removeAt(i);
            if (m_activeProjectId == projectId) {
                m_activeProjectId.clear();
                m_workspaceName.clear();
                m_workspacePath.clear();
                m_projectFiles.clear();
                m_fileBrowserRelPath.clear();
                if (!m_projects.isEmpty()) {
                    selectProject(m_projects.first().toMap().value(QStringLiteral("id")).toString());
                } else {
                    emit workspaceChanged();
                    emit projectFilesChanged();
                }
            }
            saveProjects();
            emit projectsChanged();
            return;
        }
    }
}

void AgentBridge::setProjectAppearance(const QString &projectId, const QString &iconName, int colorIndex)
{
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (proj.value(QStringLiteral("id")).toString() == projectId) {
            proj.insert(QStringLiteral("iconName"), iconName);
            if (colorIndex >= 0) {
                proj.insert(QStringLiteral("colorIndex"), colorIndex % 8);
            }
            m_projects[i] = proj;
            saveProjects();
            emit projectsChanged();
            return;
        }
    }
}

void AgentBridge::selectProject(const QString &projectId)
{
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        if (proj.value(QStringLiteral("id")).toString() == projectId) {
            refreshGitMetadata(proj);
            m_projects[i] = proj;
            m_activeProjectId = projectId;
            m_workspaceName = proj.value(QStringLiteral("name")).toString();
            m_workspacePath = proj.value(QStringLiteral("path")).toString();
            m_fileBrowserRelPath.clear();
            refreshProjectFiles();
            emit workspaceChanged();
            emit projectsChanged();
            saveProjects();
            return;
        }
    }
}

void AgentBridge::selectSession(const QString &sessionId)
{
    if (sessionId.isEmpty()) return;
    for (const QVariant &pv : m_projects) {
        const QVariantMap proj = pv.toMap();
        const QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        for (const QVariant &sv : sessions) {
            const QVariantMap sess = sv.toMap();
            if (sess.value(QStringLiteral("id")).toString() == sessionId) {
                stopStreaming();
                m_activeSessionId = sessionId;
                m_activeSessionTitle = sess.value(QStringLiteral("title")).toString();
                m_sessionLive = sess.value(QStringLiteral("live")).toBool();
                const QString pid = proj.value(QStringLiteral("id")).toString();
                if (m_activeProjectId != pid) {
                    selectProject(pid);
                }
                loadSessionTranscript(sessionId);
                emit sessionChanged();
                saveProjects();
                return;
            }
        }
    }
}

QString AgentBridge::startNewTask(const QString &projectId)
{
    stopStreaming();
    m_activeThreadId.clear();

    QString targetProjId = projectId.isEmpty() ? m_activeProjectId : projectId;
    if (targetProjId.isEmpty() && !m_projects.isEmpty()) {
        targetProjId = m_projects.first().toMap().value(QStringLiteral("id")).toString();
    }
    if (targetProjId.isEmpty()) {
        return QString();
    }

    const QString id = QStringLiteral("sess_") + QUuid::createUuid().toString(QUuid::Id128).left(10);
    const QString title = QStringLiteral("新对话 %1").arg(m_nextSessionNum++);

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
        m_workspaceName = proj.value(QStringLiteral("name")).toString();
        m_workspacePath = proj.value(QStringLiteral("path")).toString();
        break;
    }

    m_activeSessionId = id;
    m_activeSessionTitle = title;
    m_sessionLive = false;
    m_messages.clear();

    saveProjects();
    emit projectsChanged();
    emit workspaceChanged();
    emit sessionChanged();
    emit messagesChanged();
    return id;
}

void AgentBridge::browseProjectSubdir(const QString &relPath)
{
    m_fileBrowserRelPath = QDir::cleanPath(relPath);
    if (m_fileBrowserRelPath == QLatin1String(".")) m_fileBrowserRelPath.clear();
    refreshProjectFiles();
}

void AgentBridge::browseProjectUp()
{
    if (m_fileBrowserRelPath.isEmpty()) return;
    const QFileInfo fi(m_fileBrowserRelPath);
    const QString parent = fi.path();
    m_fileBrowserRelPath = (parent == QLatin1String(".") || parent.isEmpty()) ? QString() : parent;
    refreshProjectFiles();
}

void AgentBridge::refreshProjectFiles()
{
    m_projectFiles.clear();
    if (m_workspacePath.isEmpty() || !QDir(m_workspacePath).exists()) {
        emit projectFilesChanged();
        return;
    }

    const QString targetDir = m_fileBrowserRelPath.isEmpty()
        ? m_workspacePath
        : QDir(m_workspacePath).filePath(m_fileBrowserRelPath);
    QDir dir(targetDir);
    if (!dir.exists()) {
        m_fileBrowserRelPath.clear();
        dir.setPath(m_workspacePath);
    }

    const QFileInfoList entries = dir.entryInfoList(
        QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
        QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);

    const QDir rootDir(m_workspacePath);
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

QVariantMap AgentBridge::readFileDocument(const QString &absFilePath) const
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
    const QString content = ts.read(256 * 1024);
    const bool isMd = isMarkdownPath(absFilePath);
    result.insert(QStringLiteral("isMarkdown"), isMd);
    result.insert(QStringLiteral("language"), isMd ? QStringLiteral("markdown") : MarkdownRenderer::detectLanguageFromPath(absFilePath));
    result.insert(QStringLiteral("blocks"),
                  isMd ? MarkdownRenderer::parseMarkdownBlocks(content, m_darkMode)
                       : MarkdownRenderer::renderSourceCodeBlocks(absFilePath, content, m_darkMode));
    return result;
}

QVariantList AgentBridge::renderMarkdownBlocks(const QString &markdown) const
{
    return MarkdownRenderer::parseMarkdownBlocks(markdown, m_darkMode);
}

void AgentBridge::copyToClipboard(const QString &text) const
{
    if (QClipboard *cb = QGuiApplication::clipboard()) {
        cb->setText(text);
    }
}

void AgentBridge::appendSessionEvent(const QString &sessionId, const QVariantMap &event)
{
    if (sessionId.isEmpty()) return;
    const QString path = sessionFilePath(sessionId);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return;
    }

    QJsonObject obj = QJsonObject::fromVariantMap(event);
    obj.insert(QStringLiteral("version"), 1);
    obj.insert(QStringLiteral("sessionId"), sessionId);
    obj.insert(QStringLiteral("ts"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));

    f.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    f.write("\n");
}

void AgentBridge::loadSessionTranscript(const QString &sessionId)
{
    m_messages.clear();
    m_activeThreadId.clear();
    QFile f(sessionFilePath(sessionId));
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        while (!f.atEnd()) {
            const QByteArray line = f.readLine().trimmed();
            if (line.isEmpty()) continue;
            const QJsonDocument doc = QJsonDocument::fromJson(line);
            if (!doc.isObject()) continue;
            const QVariantMap map = doc.object().toVariantMap();
            const QString tid = map.value(QStringLiteral("threadId")).toString();
            if (!tid.isEmpty()) {
                m_activeThreadId = tid;
            }
            const QString role = map.value(QStringLiteral("role")).toString();
            if (role == QLatin1String("user") || role == QLatin1String("assistant")) {
                m_messages.append(map);
            }
        }
    }
    emit messagesChanged();
}

void AgentBridge::updateSessionMeta(const QString &sessionId, bool live, const QString &titleIfEmpty)
{
    const QString nowStr = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"));
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        for (int j = 0; j < sessions.size(); ++j) {
            QVariantMap sess = sessions[j].toMap();
            if (sess.value(QStringLiteral("id")).toString() == sessionId) {
                sess.insert(QStringLiteral("live"), live);
                sess.insert(QStringLiteral("updatedAt"), nowStr);
                const QString curTitle = sess.value(QStringLiteral("title")).toString();
                if (!titleIfEmpty.isEmpty() && curTitle.startsWith(QStringLiteral("新对话 "))) {
                    const QString renamed = titleIfEmpty.left(28).trimmed();
                    sess.insert(QStringLiteral("title"), renamed);
                    m_activeSessionTitle = renamed;
                }
                sessions[j] = sess;
                proj.insert(QStringLiteral("sessions"), sessions);
                m_projects[i] = proj;
                saveProjects();
                emit projectsChanged();
                return;
            }
        }
    }
}

void AgentBridge::setWorkspaceName(const QString &name)
{
    if (m_workspaceName == name) return;
    m_workspaceName = name;
    emit workspaceChanged();
}

void AgentBridge::setWorkspacePath(const QString &path)
{
    if (m_workspacePath == path) return;
    m_workspacePath = path;
    refreshProjectFiles();
    emit workspaceChanged();
}

void AgentBridge::setActiveModel(const QString &model)
{
    if (m_activeModel == model) return;
    m_activeModel = model;
    emit modelChanged();
}

void AgentBridge::setDarkMode(bool dark)
{
    if (m_darkMode == dark) return;
    m_darkMode = dark;
    emit darkModeChanged();
    emit docChanged();
}

void AgentBridge::sendUserMessage(const QString &prompt)
{
    const QString clean = prompt.trimmed();
    if (clean.isEmpty()) return;

    if (m_activeSessionId.isEmpty() && !m_projects.isEmpty()) {
        startNewTask(m_activeProjectId);
    }

    stopStreaming();

    m_sessionLive = true;
    updateSessionMeta(m_activeSessionId, true, clean);
    emit sessionChanged();

    const QVariantMap userMsg{
        {QStringLiteral("kind"), QStringLiteral("turn.user")},
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("text"), clean},
    };
    m_messages.append(userMsg);
    appendSessionEvent(m_activeSessionId, userMsg);

    const QVariantMap replyMsg{
        {QStringLiteral("kind"), QStringLiteral("turn.assistant.completed")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("traceIcon"), QStringLiteral("zap")},
        {QStringLiteral("traceText"), QStringLiteral("codex app-server")},
        {QStringLiteral("traceMs"), QStringLiteral("0 ms")},
        {QStringLiteral("text"), QString()},
    };
    m_messages.append(replyMsg);
    emit messagesChanged();

    m_streaming = true;
    emit streamingChanged();
    const QString cwd = m_workspacePath.isEmpty() ? QDir::currentPath() : m_workspacePath;
    m_codex->sendPrompt(cwd, m_activeThreadId, clean);
}

void AgentBridge::stopStreaming()
{
    if (m_codex && m_streaming) {
        m_codex->interruptTurn();
    }
    if (m_streaming) {
        m_streaming = false;
        emit streamingChanged();
    }
}
