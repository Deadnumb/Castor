#include "agent_bridge.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextStream>
#include <algorithm>

namespace {

QString escapeHtml(const QString &s)
{
    QString out = s;
    out.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
    out.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    out.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    return out;
}

QString formatInlineMarkdown(const QString &line, bool dark)
{
    QString s = escapeHtml(line);
    const QString strongColor = dark ? QStringLiteral("#F3F6FB") : QStringLiteral("#14171F");
    const QString codeBg = dark ? QStringLiteral("#1E2430") : QStringLiteral("#EFF2F6");
    const QString codeFg = dark ? QStringLiteral("#E2E8F0") : QStringLiteral("#1F2937");
    const QString linkColor = dark ? QStringLiteral("#60A5FA") : QStringLiteral("#2563EB");

    s.replace(QRegularExpression(QStringLiteral("\\*\\*(.+?)\\*\\*")),
              QStringLiteral("<strong style=\"font-weight:600;color:%1;\">\\1</strong>").arg(strongColor));
    s.replace(QRegularExpression(QStringLiteral("`([^`]+)`")),
              QStringLiteral("<span style=\"font-family:'Monaspace Xenon NF','CaskaydiaCove NFM','Cascadia Mono','Consolas',monospace;background:%1;padding:1px 5px;color:%2;\">\\1</span>")
                  .arg(codeBg, codeFg));
    s.replace(QRegularExpression(QStringLiteral("\\[([^\\]]+)\\]\\(([^\\)]+)\\)")),
              QStringLiteral("<span style=\"color:%1;text-decoration:underline;\">\\1</span>").arg(linkColor));
    return s;
}

QString findRepoDocFile(const QString &relPath, const QString &workspacePath)
{
    QStringList searchRoots;
    if (!workspacePath.isEmpty()) searchRoots << workspacePath;
    searchRoots << QDir::currentPath();
    if (QCoreApplication::instance()) {
        searchRoots << QCoreApplication::applicationDirPath();
    }

    for (const QString &start : searchRoots) {
        QDir dir(start);
        for (int depth = 0; depth < 6; ++depth) {
            const QString candidate = dir.filePath(relPath);
            if (QFileInfo::exists(candidate)) {
                return candidate;
            }
            if (!dir.cdUp()) break;
        }
    }
    return QString();
}

QString defaultReadmeMarkdown()
{
    return QStringLiteral(
        "# Castor\n\n"
        "Native Qt 6 Quick + Win11 DWM Acrylic + 2-Draw-Call GPU terminal workbench.\n\n"
        "## Architecture\n\n"
        "- **Zero-overhead sidebar**: 2-tier `Project -> Sessions` by default; Git Worktrees stay hidden until enabled.\n"
        "- **Universal tabs & arbitrary splits**: place Chat, Markdown, or GPU Terminal in any split pane; layout restores exactly on reopen.\n"
        "- **Zero-jitter cold start**: persisted local transcripts open instantly without spawning background agent processes.\n\n"
        "## Quick Commands\n\n"
        "```powershell\n"
        "xmake lint\n"
        "xmake build -j 4\n"
        "python tests/castor_ctl.py launch --run-id verify-1\n"
        "```\n");
}

} // namespace

AgentBridge::AgentBridge(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_dataDir(dataDir)
    , m_codex(std::make_unique<CodexDriver>(this))
{
    m_workspacePath = QDir::currentPath();
    wireCodexDriver();
    seedOrLoadSessions();
}

AgentBridge::~AgentBridge()
{
    if (m_codex) {
        m_codex->stop();
    }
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
        appendSessionEvent(m_activeSessionId, QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("session.created")},
            {QStringLiteral("provider"), QStringLiteral("codex")},
            {QStringLiteral("threadId"), threadId},
        });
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
            appendSessionEvent(m_activeSessionId, m_messages.last().toMap());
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
                appendSessionEvent(m_activeSessionId, last);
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

QString AgentBridge::sessionsDirPath() const
{
    const QString base = m_dataDir.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        : m_dataDir;
    return QDir(base).filePath(QStringLiteral("sessions"));
}

QString AgentBridge::sessionFilePath(const QString &sessionId) const
{
    return QDir(sessionsDirPath()).filePath(sessionId + QStringLiteral(".jsonl"));
}

void AgentBridge::seedOrLoadSessions()
{
    const QString readmePath = findRepoDocFile(QStringLiteral("README.md"), m_workspacePath);
    if (!readmePath.isEmpty()) {
        loadMarkdownFile(readmePath);
    } else {
        renderMarkdownToHtml(QStringLiteral("README.md"), defaultReadmeMarkdown());
    }

    // Default 2-tier sidebar model (all sessions start idle/hibernated -> zero cold-start process jitter!)
    m_projects = QVariantList{
        QVariantMap{
            {QStringLiteral("id"), QStringLiteral("Castor")},
            {QStringLiteral("name"), QStringLiteral("Castor")},
            {QStringLiteral("branch"), QStringLiteral("main")},
            {QStringLiteral("sessions"), QVariantList{
                QVariantMap{
                    {QStringLiteral("id"), QStringLiteral("s-conpty")},
                    {QStringLiteral("title"), QStringLiteral("ConPTY 退出死锁修复")},
                    {QStringLiteral("worktree"), QStringLiteral("main")},
                    {QStringLiteral("live"), false},
                    {QStringLiteral("time"), QStringLiteral("休眠")},
                },
                QVariantMap{
                    {QStringLiteral("id"), QStringLiteral("s-theme")},
                    {QStringLiteral("title"), QStringLiteral("QML 主题令牌与纯亚克力")},
                    {QStringLiteral("worktree"), QStringLiteral("wt/theme-tokens")},
                    {QStringLiteral("live"), false},
                    {QStringLiteral("time"), QStringLiteral("休眠")},
                },
            }},
        },
        QVariantMap{
            {QStringLiteral("id"), QStringLiteral("castor-spec")},
            {QStringLiteral("name"), QStringLiteral("castor-spec")},
            {QStringLiteral("branch"), QStringLiteral("docs")},
            {QStringLiteral("sessions"), QVariantList{
                QVariantMap{
                    {QStringLiteral("id"), QStringLiteral("s-codex")},
                    {QStringLiteral("title"), QStringLiteral("Codex app-server 接入")},
                    {QStringLiteral("worktree"), QStringLiteral("main")},
                    {QStringLiteral("live"), false},
                    {QStringLiteral("time"), QStringLiteral("休眠")},
                },
            }},
        },
    };

    // Seed canonical JSONL transcripts if absent so local persistence works immediately
    if (!QFileInfo::exists(sessionFilePath(QStringLiteral("s-conpty")))) {
        appendSessionEvent(QStringLiteral("s-conpty"), QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("turn.user")},
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("text"), QStringLiteral("对照 Orca 的 terminal-host 修掉 conpty_process.cpp 里的 stop() 死锁，并把子进程放进 Job Object 防逃逸。")},
        });
        appendSessionEvent(QStringLiteral("s-conpty"), QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("turn.assistant.completed")},
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("traceIcon"), QStringLiteral("database")},
            {QStringLiteral("traceText"), QStringLiteral("本地记录秒读（进程休眠，发消息时按需唤醒）")},
            {QStringLiteral("traceMs"), QStringLiteral("1 ms")},
            {QStringLiteral("text"), QStringLiteral("已调整退出时序：先终止 Job Object 内进程树，在锁外调用 ClosePseudoConsole 解除阻塞写句柄，最后等读线程自然排空到 EOF。")},
            {QStringLiteral("codeTitle"), QStringLiteral("src/terminal/conpty_process.cpp")},
            {QStringLiteral("codeBody"), QStringLiteral(
                "void ConPtyProcess::stop() {\n"
                "    if (m_job) TerminateJobObject(static_cast<HANDLE>(m_job), 0);\n"
                "    if (hpcToClose) closeFn(hpcToClose);\n"
                "    if (m_readerThread.joinable()) m_readerThread.join();\n"
                "}")},
        });
    }

    if (!QFileInfo::exists(sessionFilePath(QStringLiteral("s-theme")))) {
        appendSessionEvent(QStringLiteral("s-theme"), QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("turn.user")},
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("text"), QStringLiteral("把 Light / Dark / Pure Acrylic 全部收口到 Theme.qml，只改纯数值令牌不改结构。")},
        });
        appendSessionEvent(QStringLiteral("s-theme"), QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("turn.assistant.completed")},
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("traceIcon"), QStringLiteral("database")},
            {QStringLiteral("traceText"), QStringLiteral("本地记录秒读（进程休眠）")},
            {QStringLiteral("traceMs"), QStringLiteral("1 ms")},
            {QStringLiteral("text"), QStringLiteral("三套皮肤全部通过 Theme.qml 纯数值令牌切换，由 xmake lint 强制禁止面板硬编码色值。")},
        });
    }

    if (!QFileInfo::exists(sessionFilePath(QStringLiteral("s-codex")))) {
        appendSessionEvent(QStringLiteral("s-codex"), QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("turn.user")},
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("text"), QStringLiteral("通过 codex app-server stdio JSON-RPC 接入真实流式对话，剥离冲突沙箱参数。")},
        });
    }

    loadSessionTranscript(m_activeSessionId);
    emit projectsChanged();
    emit sessionChanged();
}

void AgentBridge::appendSessionEvent(const QString &sessionId, const QVariantMap &event)
{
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

void AgentBridge::updateSessionLiveFlag(const QString &sessionId, bool live, const QString &timeLabel)
{
    for (int i = 0; i < m_projects.size(); ++i) {
        QVariantMap proj = m_projects[i].toMap();
        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        for (int j = 0; j < sessions.size(); ++j) {
            QVariantMap sess = sessions[j].toMap();
            if (sess.value(QStringLiteral("id")).toString() == sessionId) {
                sess.insert(QStringLiteral("live"), live);
                if (!timeLabel.isEmpty()) {
                    sess.insert(QStringLiteral("time"), timeLabel);
                }
                sessions[j] = sess;
                proj.insert(QStringLiteral("sessions"), sessions);
                m_projects[i] = proj;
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
    if (!m_activeDocMarkdown.isEmpty()) {
        renderMarkdownToHtml(m_activeDocTitle, m_activeDocMarkdown);
    }
}

void AgentBridge::selectProject(const QString &projectId)
{
    setWorkspaceName(projectId);
    if (projectId == QStringLiteral("castor-spec")) {
        const QString specPath = findRepoDocFile(QStringLiteral("docs/SPEC.md"), m_workspacePath);
        if (!specPath.isEmpty()) {
            loadMarkdownFile(specPath);
            return;
        }
    }
    const QString readmePath = findRepoDocFile(QStringLiteral("README.md"), m_workspacePath);
    if (!readmePath.isEmpty()) {
        loadMarkdownFile(readmePath);
    } else {
        renderMarkdownToHtml(QStringLiteral("README.md"), defaultReadmeMarkdown());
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
                selectProject(proj.value(QStringLiteral("id")).toString());
                loadSessionTranscript(sessionId);
                emit sessionChanged();
                return;
            }
        }
    }
}

void AgentBridge::loadMarkdownFile(const QString &filePath)
{
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }
    QTextStream ts(&f);
    const QString content = ts.read(65536);
    renderMarkdownToHtml(QFileInfo(filePath).fileName(), content);
}

void AgentBridge::renderMarkdownToHtml(const QString &title, const QString &markdown)
{
    m_activeDocTitle = title;
    m_activeDocMarkdown = markdown;

    const QString h1Color = m_darkMode ? QStringLiteral("#F8FAFC") : QStringLiteral("#14171F");
    const QString h2Color = m_darkMode ? QStringLiteral("#EDF2F7") : QStringLiteral("#14171F");
    const QString h3Color = m_darkMode ? QStringLiteral("#DCE4F0") : QStringLiteral("#1F2937");
    const QString bodyColor = m_darkMode ? QStringLiteral("#D4DFEE") : QStringLiteral("#4B5563");
    const QString quoteColor = m_darkMode ? QStringLiteral("#A9BAD2") : QStringLiteral("#5B6370");
    const QString codeBg = m_darkMode ? QStringLiteral("#141822") : QStringLiteral("#F4F6F9");
    const QString codeBorder = m_darkMode ? QStringLiteral("#263042") : QStringLiteral("#E5E7EB");
    const QString codeFg = m_darkMode ? QStringLiteral("#E2E8F0") : QStringLiteral("#1F2937");

    QString html;
    html.reserve(markdown.size() * 2);
    const QStringList lines = markdown.split(QLatin1Char('\n'));

    bool inCode = false;
    bool inList = false;
    QString codeBuf;

    auto closeList = [&]() {
        if (inList) {
            html += QStringLiteral("</ul>");
            inList = false;
        }
    };

    for (const QString &rawLine : lines) {
        const QString line = rawLine.endsWith(QLatin1Char('\r')) ? rawLine.left(rawLine.size() - 1) : rawLine;
        const QString trimmed = line.trimmed();

        if (trimmed.startsWith(QStringLiteral("```"))) {
            closeList();
            if (!inCode) {
                inCode = true;
                codeBuf.clear();
            } else {
                inCode = false;
                html += QStringLiteral(
                    "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"9\" "
                    "style=\"background:%1;border:1px solid %2;margin:8px 0;\">"
                    "<tr><td><pre style=\"margin:0;white-space:pre-wrap;word-wrap:break-word;"
                    "font-family:'Monaspace Xenon NF','CaskaydiaCove NFM','Cascadia Mono','Consolas',monospace;"
                    "font-size:11px;line-height:1.5;color:%3;\">%4</pre></td></tr></table>")
                            .arg(codeBg, codeBorder, codeFg, escapeHtml(codeBuf.trimmed()));
            }
            continue;
        }

        if (inCode) {
            codeBuf += line + QLatin1Char('\n');
            continue;
        }

        if (trimmed.isEmpty()) {
            closeList();
            continue;
        }

        if (trimmed.startsWith(QStringLiteral("# "))) {
            closeList();
            html += QStringLiteral(
                "<h1 style=\"font-size:20px;font-weight:600;color:%1;margin:2px 0 8px 0;\">%2</h1>")
                        .arg(h1Color, formatInlineMarkdown(trimmed.mid(2), m_darkMode));
        } else if (trimmed.startsWith(QStringLiteral("## "))) {
            closeList();
            html += QStringLiteral(
                "<h2 style=\"font-size:14px;font-weight:600;color:%1;margin:16px 0 6px 0;\">%2</h2>")
                        .arg(h2Color, formatInlineMarkdown(trimmed.mid(3), m_darkMode));
        } else if (trimmed.startsWith(QStringLiteral("### "))) {
            closeList();
            html += QStringLiteral(
                "<h3 style=\"font-size:13px;font-weight:600;color:%1;margin:12px 0 5px 0;\">%2</h3>")
                        .arg(h3Color, formatInlineMarkdown(trimmed.mid(4), m_darkMode));
        } else if (trimmed.startsWith(QStringLiteral("> "))) {
            closeList();
            html += QStringLiteral(
                "<p style=\"margin:5px 0 8px 8px;line-height:1.55;color:%1;\">%2</p>")
                        .arg(quoteColor, formatInlineMarkdown(trimmed.mid(2), m_darkMode));
        } else if (trimmed.startsWith(QStringLiteral("- ")) || trimmed.startsWith(QStringLiteral("* "))) {
            if (!inList) {
                html += QStringLiteral("<ul style=\"margin:5px 0 10px -16px;line-height:1.6;\">");
                inList = true;
            }
            html += QStringLiteral("<li style=\"margin:3px 0;color:%1;\">%2</li>")
                        .arg(bodyColor, formatInlineMarkdown(trimmed.mid(2), m_darkMode));
        } else {
            closeList();
            html += QStringLiteral("<p style=\"margin:5px 0 8px 0;line-height:1.58;color:%1;\">%2</p>")
                        .arg(bodyColor, formatInlineMarkdown(trimmed, m_darkMode));
        }
    }
    closeList();

    m_activeDocHtml = html;
    emit docChanged();
}

void AgentBridge::sendUserMessage(const QString &prompt)
{
    const QString clean = prompt.trimmed();
    if (clean.isEmpty()) return;

    stopStreaming();

    m_sessionLive = true;
    updateSessionLiveFlag(m_activeSessionId, true, QStringLiteral("刚刚"));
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
        {QStringLiteral("traceText"), QStringLiteral("codex app-server · on-demand wake")},
        {QStringLiteral("traceMs"), QStringLiteral("0 ms")},
        {QStringLiteral("text"), QString()},
    };
    m_messages.append(replyMsg);
    emit messagesChanged();

    m_streaming = true;
    emit streamingChanged();
    m_codex->sendPrompt(m_workspacePath, m_activeThreadId, clean);
}

void AgentBridge::startNewTask()
{
    stopStreaming();
    m_activeThreadId.clear();
    const QString id = QStringLiteral("s-new-%1").arg(m_nextSessionNum++);
    const QString title = QStringLiteral("新会话 %1").arg(m_nextSessionNum - 1);

    if (!m_projects.isEmpty()) {
        QVariantMap proj = m_projects[0].toMap();
        QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
        sessions.prepend(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("title"), title},
            {QStringLiteral("worktree"), QStringLiteral("main")},
            {QStringLiteral("live"), false},
            {QStringLiteral("time"), QStringLiteral("新建")},
        });
        proj.insert(QStringLiteral("sessions"), sessions);
        m_projects[0] = proj;
        emit projectsChanged();
    }

    m_activeSessionId = id;
    m_activeSessionTitle = title;
    m_sessionLive = false;
    m_messages.clear();
    emit sessionChanged();
    emit messagesChanged();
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
