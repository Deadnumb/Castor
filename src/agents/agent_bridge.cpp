#include "agent_bridge.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTextStream>
#include <QVariantMap>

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
    const QString strongColor = dark ? QStringLiteral("#F3F4F6") : QStringLiteral("#111827");
    const QString codeBg = dark ? QStringLiteral("#232733") : QStringLiteral("#F1F3F7");
    const QString codeFg = dark ? QStringLiteral("#E5E7EB") : QStringLiteral("#1F2937");
    const QString linkColor = dark ? QStringLiteral("#60A5FA") : QStringLiteral("#2563EB");

    // Bold **text**
    s.replace(QRegularExpression(QStringLiteral("\\*\\*(.+?)\\*\\*")),
              QStringLiteral("<strong style=\"font-weight:600;color:%1;\">\\1</strong>").arg(strongColor));
    // Inline code `code`
    s.replace(QRegularExpression(QStringLiteral("`([^`]+)`")),
              QStringLiteral("<span style=\"font-family:'CaskaydiaCove NFM','Cascadia Mono','Consolas',monospace;background:%1;padding:1px 5px;color:%2;\">\\1</span>")
                  .arg(codeBg, codeFg));
    // Markdown links [label](url)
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
        "Native AI Coding Agent Orchestrator\n\n"
        "Castor runs native Windows 11 Acrylic compositing, GPU-accelerated Qt Quick scene graph rendering, "
        "and a real ConPTY terminal engineered for high-frequency CLI agents.\n\n"
        "## Key Features\n\n"
        "- **Multi-agent orchestration** (Claude Code, Codex, Antigravity)\n"
        "- **True Win11 Acrylic** with solid white workspace contrast\n"
        "- **120Hz GPU terminal** with VT500, TrueColor, Alt-Screen, and Mode 2026\n"
        "- **Process lifecycle** via Windows Job Objects with zero zombie leaks\n"
        "- **Clean native UI** built on Qt 6 Quick + C++ without WebView\n\n"
        "## Quick Start\n\n"
        "```powershell\n"
        "# Run CLI agents in the terminal\n"
        "claude\n"
        "codex\n"
        "pwsh\n"
        "```\n\n"
        "## Architecture\n\n"
        "Use the terminal toolbar to open new tabs or split panes dynamically. "
        "Drag any divider to verify 120Hz resize stability without text scrambling.\n");
}

} // namespace

AgentBridge::AgentBridge(QObject *parent)
    : QObject(parent)
{
    m_workspacePath = QDir::currentPath();
    m_streamTimer.setInterval(12); // ~83-120Hz smooth token streaming
    connect(&m_streamTimer, &QTimer::timeout, this, &AgentBridge::advanceDemoStream);
    seedInitialState();
}

AgentBridge::~AgentBridge()
{
    stopStreaming();
}

void AgentBridge::seedInitialState()
{
    renderMarkdownToHtml(QStringLiteral("README.md"), defaultReadmeMarkdown());

    m_messages.clear();

    QVariantMap m1;
    m1[QStringLiteral("role")] = QStringLiteral("user");
    m1[QStringLiteral("author")] = QStringLiteral("You");
    m1[QStringLiteral("time")] = QStringLiteral("10:24 AM");
    m1[QStringLiteral("text")] = QStringLiteral(
        "Create a minimal FastAPI service with a health check endpoint and structured logging.");
    m1[QStringLiteral("codeTitle")] = QString();
    m1[QStringLiteral("codeBody")] = QString();
    m_messages.append(m1);

    QVariantMap m2;
    m2[QStringLiteral("role")] = QStringLiteral("assistant");
    m2[QStringLiteral("author")] = QStringLiteral("Castor Agent");
    m2[QStringLiteral("time")] = QStringLiteral("10:25 AM");
    m2[QStringLiteral("text")] = QStringLiteral(
        "Minimal FastAPI service with `/health` and structured logging:");
    m2[QStringLiteral("codeTitle")] = QStringLiteral("main.py");
    m2[QStringLiteral("codeBody")] = QStringLiteral(
        "from fastapi import FastAPI\n"
        "import logging\n\n"
        "logging.basicConfig(\n"
        "    level=logging.INFO,\n"
        "    format=\"%(asctime)s - %(levelname)s - %(message)s\",\n"
        ")\n"
        "logger = logging.getLogger(__name__)\n\n"
        "app = FastAPI(title=\"Castor Service\", version=\"1.0.0\")\n\n"
        "@app.get(\"/health\")\n"
        "async def health_check():\n"
        "    logger.info(\"Health check requested\")\n"
        "    return {\"status\": \"ok\", \"service\": \"castor\"}");
    m_messages.append(m2);

    emit messagesChanged();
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

void AgentBridge::selectProject(const QString &name)
{
    setWorkspaceName(name);
    if (name == QStringLiteral("castor-spec")) {
        const QString specPath = findRepoDocFile(QStringLiteral("docs/SPEC.md"), m_workspacePath);
        if (!specPath.isEmpty()) {
            loadMarkdownFile(specPath);
            return;
        }
    }
    renderMarkdownToHtml(QStringLiteral("README.md"), defaultReadmeMarkdown());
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

    const QString h1Color = m_darkMode ? QStringLiteral("#F9FAFB") : QStringLiteral("#111827");
    const QString h2Color = m_darkMode ? QStringLiteral("#F3F4F6") : QStringLiteral("#111827");
    const QString h3Color = m_darkMode ? QStringLiteral("#E5E7EB") : QStringLiteral("#1F2937");
    const QString bodyColor = m_darkMode ? QStringLiteral("#D1D5DB") : QStringLiteral("#374151");
    const QString quoteColor = m_darkMode ? QStringLiteral("#9CA3AF") : QStringLiteral("#4B5563");
    const QString codeBg = m_darkMode ? QStringLiteral("#1E222B") : QStringLiteral("#F4F6F9");
    const QString codeBorder = m_darkMode ? QStringLiteral("#2D3342") : QStringLiteral("#E5E7EB");
    const QString codeFg = m_darkMode ? QStringLiteral("#E5E7EB") : QStringLiteral("#1F2937");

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
                    "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"10\" "
                    "style=\"background:%1;border:1px solid %2;margin:10px 0;\">"
                    "<tr><td><pre style=\"margin:0;white-space:pre-wrap;word-wrap:break-word;"
                    "font-family:'CaskaydiaCove NFM','Cascadia Mono','Consolas',monospace;"
                    "font-size:12px;line-height:1.55;color:%3;\">%4</pre></td></tr></table>")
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
                "<h1 style=\"font-size:26px;font-weight:600;color:%1;margin:4px 0 8px 0;\">%2</h1>")
                        .arg(h1Color, formatInlineMarkdown(trimmed.mid(2), m_darkMode));
        } else if (trimmed.startsWith(QStringLiteral("## "))) {
            closeList();
            html += QStringLiteral(
                "<h2 style=\"font-size:16px;font-weight:600;color:%1;margin:20px 0 8px 0;\">%2</h2>")
                        .arg(h2Color, formatInlineMarkdown(trimmed.mid(3), m_darkMode));
        } else if (trimmed.startsWith(QStringLiteral("### "))) {
            closeList();
            html += QStringLiteral(
                "<h3 style=\"font-size:14px;font-weight:600;color:%1;margin:14px 0 6px 0;\">%2</h3>")
                        .arg(h3Color, formatInlineMarkdown(trimmed.mid(4), m_darkMode));
        } else if (trimmed.startsWith(QStringLiteral("> "))) {
            closeList();
            html += QStringLiteral(
                "<p style=\"margin:6px 0 10px 8px;line-height:1.6;color:%1;\">%2</p>")
                        .arg(quoteColor, formatInlineMarkdown(trimmed.mid(2), m_darkMode));
        } else if (trimmed.startsWith(QStringLiteral("- ")) || trimmed.startsWith(QStringLiteral("* "))) {
            if (!inList) {
                html += QStringLiteral("<ul style=\"margin:6px 0 12px -16px;line-height:1.65;\">");
                inList = true;
            }
            html += QStringLiteral("<li style=\"margin:4px 0;color:%1;\">%2</li>")
                        .arg(bodyColor, formatInlineMarkdown(trimmed.mid(2), m_darkMode));
        } else {
            closeList();
            html += QStringLiteral("<p style=\"margin:6px 0 10px 0;line-height:1.62;color:%1;\">%2</p>")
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

    const QString nowStr = QDateTime::currentDateTime().toString(QStringLiteral("hh:mm AP"));

    QVariantMap userMsg;
    userMsg[QStringLiteral("role")] = QStringLiteral("user");
    userMsg[QStringLiteral("author")] = QStringLiteral("You");
    userMsg[QStringLiteral("time")] = nowStr;
    userMsg[QStringLiteral("text")] = clean;
    userMsg[QStringLiteral("codeTitle")] = QString();
    userMsg[QStringLiteral("codeBody")] = QString();
    m_messages.append(userMsg);

    QVariantMap replyMsg;
    replyMsg[QStringLiteral("role")] = QStringLiteral("assistant");
    replyMsg[QStringLiteral("author")] = QStringLiteral("Castor Agent");
    replyMsg[QStringLiteral("time")] = nowStr;
    replyMsg[QStringLiteral("text")] = QString();
    replyMsg[QStringLiteral("codeTitle")] = QString();
    replyMsg[QStringLiteral("codeBody")] = QString();
    m_messages.append(replyMsg);

    emit messagesChanged();

    m_pendingStreamText = QStringLiteral(
        "Streaming preview via %1 on Qt Quick D3D11 Scene Graph.\n\n"
        "Prompt received: \"%2\"\n\n"
        "You can run real CLI agents (`claude`, `codex`, `pwsh`) directly in the right GPU terminal pane "
        "with full VT500, TrueColor, Alt-Screen, Ctrl+C, Backspace, and Chinese IME support.")
                              .arg(m_activeModel, clean);
    m_streamCursor = 0;
    m_streaming = true;
    emit streamingChanged();
    m_streamTimer.start();
}

void AgentBridge::advanceDemoStream()
{
    if (m_messages.isEmpty() || m_streamCursor >= m_pendingStreamText.size()) {
        stopStreaming();
        return;
    }

    const int step = std::min(4, static_cast<int>(m_pendingStreamText.size()) - m_streamCursor);
    m_streamCursor += step;

    QVariantMap last = m_messages.last().toMap();
    last[QStringLiteral("text")] = m_pendingStreamText.left(m_streamCursor);
    m_messages[m_messages.size() - 1] = last;
    emit messagesChanged();
}

void AgentBridge::startNewTask()
{
    stopStreaming();
    m_messages.clear();
    emit messagesChanged();
}

void AgentBridge::stopStreaming()
{
    m_streamTimer.stop();
    if (m_streaming) {
        m_streaming = false;
        emit streamingChanged();
    }
}
