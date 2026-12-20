#pragma once

#include "runtime/drivers/codex_driver.h"

#include <QString>
#include <QVariantMap>
#include <string>

namespace castor::desktop_session {

inline QString normalizeProviderName(const QString &raw)
{
    const QString s = raw.trimmed().toLower();
    if (s.contains(QLatin1String("claude")) || s.contains(QLatin1String("anthropic"))) {
        return QStringLiteral("claude");
    }
    if (s.contains(QLatin1String("antigravity")) || s.contains(QLatin1String("agy"))
        || s.contains(QLatin1String("gemini")) || s.contains(QLatin1String("google"))) {
        return QStringLiteral("antigravity");
    }
    if (s.contains(QLatin1String("opencode"))) return QStringLiteral("opencode");
    if (s.contains(QLatin1String("cursor"))) return QStringLiteral("cursor");
    return QStringLiteral("codex");
}

inline QString defaultModelForProvider(const QString &provider)
{
    if (provider == QLatin1String("claude")) return QStringLiteral("claude code");
    if (provider == QLatin1String("antigravity")) return QStringLiteral("antigravity");
    if (provider == QLatin1String("opencode")) return QStringLiteral("opencode");
    if (provider == QLatin1String("cursor")) return QStringLiteral("cursor");
    return QStringLiteral("codex app-server");
}

inline QString providerDisplayName(const QString &provider)
{
    if (provider == QLatin1String("claude")) return QStringLiteral("Claude Code");
    if (provider == QLatin1String("antigravity")) return QStringLiteral("Antigravity");
    if (provider == QLatin1String("opencode")) return QStringLiteral("OpenCode");
    if (provider == QLatin1String("cursor")) return QStringLiteral("Cursor CLI");
    return QStringLiteral("OpenAI Codex");
}

inline QString fromStdUtf8(const std::string &s)
{
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

inline std::string toStdUtf8(const QString &s)
{
    const QByteArray bytes = s.toUtf8();
    return std::string(bytes.constData(), static_cast<std::size_t>(bytes.size()));
}

inline QString formatLiveWholeSeconds(qint64 ms)
{
    if (ms < 1000) return QStringLiteral("0s");
    const qint64 totalSec = ms / 1000;
    if (totalSec < 60) return QString::number(totalSec) + QStringLiteral("s");
    return QStringLiteral("%1m %2s").arg(totalSec / 60).arg(totalSec % 60);
}

inline QVariantMap toolEventToVariantMap(const CodexDriver::ToolCallEvent &ev)
{
    QVariantMap m;
    m.insert(QStringLiteral("id"), fromStdUtf8(ev.id));
    if (!ev.kind.empty()) m.insert(QStringLiteral("kind"), fromStdUtf8(ev.kind));
    if (!ev.title.empty()) m.insert(QStringLiteral("title"), fromStdUtf8(ev.title));
    if (!ev.detail.empty()) m.insert(QStringLiteral("detail"), fromStdUtf8(ev.detail));
    if (!ev.output.empty()) m.insert(QStringLiteral("output"), fromStdUtf8(ev.output));
    if (!ev.outputDelta.empty()) m.insert(QStringLiteral("outputDelta"), fromStdUtf8(ev.outputDelta));
    if (!ev.status.empty()) m.insert(QStringLiteral("status"), fromStdUtf8(ev.status));
    if (!ev.durationText.empty()) m.insert(QStringLiteral("durationText"), fromStdUtf8(ev.durationText));
    if (ev.hasExitCode) m.insert(QStringLiteral("exitCode"), ev.exitCode);
    return m;
}

inline QVariantMap noticeEventToVariantMap(const CodexDriver::NoticeEvent &ev)
{
    QVariantMap m;
    m.insert(QStringLiteral("severity"), fromStdUtf8(ev.severity.empty() ? std::string("info") : ev.severity));
    m.insert(QStringLiteral("text"), fromStdUtf8(ev.text));
    if (ev.willRetry) m.insert(QStringLiteral("willRetry"), true);
    return m;
}

} // namespace castor::desktop_session
