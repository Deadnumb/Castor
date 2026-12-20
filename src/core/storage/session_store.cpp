#include "session_store.h"

#include "core/json/storage_docs.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStringList>

namespace {

constexpr int kCanonicalSchemaVersion = 1;

QString sanitizeSessionId(const QString &sessionId)
{
    const QString trimmed = sessionId.trimmed();
    if (trimmed.isEmpty()) return QString();
    // Strip path separators so session IDs can never escape the sessions directory.
    QString safe = QFileInfo(trimmed).fileName();
    if (safe == QLatin1String(".") || safe == QLatin1String("..")) {
        return QString();
    }
    return safe;
}

QString defaultKindForRole(const QString &role)
{
    if (role == QLatin1String("user")) {
        return QStringLiteral("turn.user");
    }
    if (role == QLatin1String("assistant")) {
        return QStringLiteral("turn.assistant.completed");
    }
    return QStringLiteral("session.event");
}

std::optional<std::string> optionalNonEmptyString(const QVariantMap &src, const QString &key)
{
    const QString val = src.value(key).toString();
    if (val.isEmpty()) {
        return std::nullopt;
    }
    return val.toStdString();
}

QVariantMap sessionEventDocToMap(const castor::json::SessionEventDoc &doc)
{
    QVariantMap map{
        {QStringLiteral("version"), doc.version},
        {QStringLiteral("sessionId"), QString::fromStdString(doc.sessionId)},
        {QStringLiteral("seq"), static_cast<qlonglong>(doc.seq)},
        {QStringLiteral("ts"), QString::fromStdString(doc.ts)},
        {QStringLiteral("kind"), QString::fromStdString(doc.kind)},
    };
    auto putOpt = [&map](const QString &key, const std::optional<std::string> &val) {
        if (val.has_value()) {
            map.insert(key, QString::fromStdString(*val));
        }
    };
    putOpt(QStringLiteral("role"), doc.role);
    putOpt(QStringLiteral("text"), doc.text);
    putOpt(QStringLiteral("projectPath"), doc.projectPath);
    putOpt(QStringLiteral("provider"), doc.provider);
    putOpt(QStringLiteral("threadId"), doc.threadId);
    putOpt(QStringLiteral("codeTitle"), doc.codeTitle);
    putOpt(QStringLiteral("codeBody"), doc.codeBody);
    putOpt(QStringLiteral("toolName"), doc.toolName);
    putOpt(QStringLiteral("traceIcon"), doc.traceIcon);
    putOpt(QStringLiteral("traceText"), doc.traceText);
    putOpt(QStringLiteral("traceMs"), doc.traceMs);
    if (doc.durationMs.has_value()) {
        map.insert(QStringLiteral("durationMs"), static_cast<qlonglong>(*doc.durationMs));
    }
    return map;
}

} // namespace

SessionStore::SessionStore(const QString &dataDir)
    : m_dataDir(dataDir)
{
}

QString SessionStore::baseDataDir() const
{
    return m_dataDir.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        : m_dataDir;
}

QString SessionStore::sessionsDirPath() const
{
    return QDir(baseDataDir()).filePath(QStringLiteral("sessions"));
}

QString SessionStore::sessionFilePath(const QString &sessionId) const
{
    const QString safeId = sanitizeSessionId(sessionId);
    if (safeId.isEmpty()) return QString();
    return QDir(sessionsDirPath()).filePath(safeId + QStringLiteral(".jsonl"));
}

SessionTranscript SessionStore::loadTranscript(const QString &sessionId) const
{
    SessionTranscript transcript;
    const QString safeId = sanitizeSessionId(sessionId);
    if (safeId.isEmpty()) return transcript;

    const QString path = QDir(sessionsDirPath()).filePath(safeId + QStringLiteral(".jsonl"));
    std::lock_guard<std::mutex> lock(m_mutex);

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return transcript;
    }

    qint64 seq = 0;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (line.isEmpty()) continue;

        castor::json::SessionEventDoc doc;
        const auto decoded = castor::json::decodeSessionEventJson(
            std::string_view(line.constData(), static_cast<std::size_t>(line.size())), doc);
        if (!decoded.ok) {
            continue;
        }

        QVariantMap map = sessionEventDocToMap(doc);
        const qint64 recordSeq = static_cast<qint64>(doc.seq);
        seq = (recordSeq > seq) ? recordSeq : (seq + 1);

        if (doc.threadId.has_value() && !doc.threadId->empty()) {
            transcript.threadId = QString::fromStdString(*doc.threadId);
        }
        if (doc.provider.has_value() && !doc.provider->empty()) {
            transcript.provider = QString::fromStdString(*doc.provider);
        }

        if (!doc.traceMs.has_value() && doc.durationMs.has_value() && *doc.durationMs >= 0) {
            map.insert(QStringLiteral("traceMs"), QStringLiteral("%1 ms").arg(*doc.durationMs));
        }

        transcript.events.append(map);

        if (doc.role.has_value() && (*doc.role == "user" || *doc.role == "assistant")) {
            transcript.messages.append(map);
        }
    }

    transcript.lastSeq = seq;
    m_seqBySession.insert(safeId, seq);
    return transcript;
}

bool SessionStore::appendEvent(const QString &sessionId, const QVariantMap &event)
{
    const QString safeId = sanitizeSessionId(sessionId);
    if (safeId.isEmpty()) return false;

    const QString path = QDir(sessionsDirPath()).filePath(safeId + QStringLiteral(".jsonl"));
    std::lock_guard<std::mutex> lock(m_mutex);

    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return false;
    }

    QString role = event.value(QStringLiteral("role")).toString().trimmed();
    if (role.isEmpty()) {
        role = QStringLiteral("system");
    }

    QString kind = event.value(QStringLiteral("kind")).toString().trimmed();
    if (kind.isEmpty()) {
        kind = defaultKindForRole(role);
    }

    // Build the persisted record strictly from the schema-allowed properties in
    // schema/session-event.schema.json so additionalProperties: false always holds.
    castor::json::SessionEventDoc doc;
    doc.version = kCanonicalSchemaVersion;
    doc.sessionId = safeId.toStdString();
    doc.seq = static_cast<std::int64_t>(nextSequenceLocked(safeId));
    doc.ts = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString();
    doc.kind = kind.toStdString();
    doc.role = role.toStdString();
    doc.text = event.value(QStringLiteral("text")).toString().toStdString();
    doc.projectPath = optionalNonEmptyString(event, QStringLiteral("projectPath"));
    doc.provider = optionalNonEmptyString(event, QStringLiteral("provider"));
    doc.threadId = optionalNonEmptyString(event, QStringLiteral("threadId"));
    doc.codeTitle = optionalNonEmptyString(event, QStringLiteral("codeTitle"));
    doc.codeBody = optionalNonEmptyString(event, QStringLiteral("codeBody"));
    doc.toolName = optionalNonEmptyString(event, QStringLiteral("toolName"));
    doc.traceIcon = optionalNonEmptyString(event, QStringLiteral("traceIcon"));
    doc.traceText = optionalNonEmptyString(event, QStringLiteral("traceText"));
    doc.traceMs = optionalNonEmptyString(event, QStringLiteral("traceMs"));

    if (event.contains(QStringLiteral("durationMs"))) {
        bool ok = false;
        const qint64 dur = event.value(QStringLiteral("durationMs")).toLongLong(&ok);
        if (ok && dur >= 0) {
            doc.durationMs = static_cast<std::int64_t>(dur);
        }
    }

    std::string payload = castor::json::encodeSessionEventJson(doc, false);
    if (payload.empty()) {
        return false;
    }
    payload.push_back('\n');
    return f.write(payload.data(), static_cast<qint64>(payload.size()))
        == static_cast<qint64>(payload.size());
}

qint64 SessionStore::nextSequenceLocked(const QString &safeId)
{
    auto it = m_seqBySession.find(safeId);
    if (it == m_seqBySession.end()) {
        it = m_seqBySession.insert(safeId, scanHighestSequenceLocked(safeId));
    }
    it.value() += 1;
    return it.value();
}

qint64 SessionStore::scanHighestSequenceLocked(const QString &safeId) const
{
    if (safeId.isEmpty()) return 0;
    const QString path = QDir(sessionsDirPath()).filePath(safeId + QStringLiteral(".jsonl"));

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return 0;
    }

    qint64 seq = 0;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (line.isEmpty()) continue;
        castor::json::SessionEventDoc doc;
        if (!castor::json::decodeSessionEventJson(
                std::string_view(line.constData(), static_cast<std::size_t>(line.size())), doc).ok) {
            continue;
        }
        const qint64 recordSeq = static_cast<qint64>(doc.seq);
        seq = (recordSeq > seq) ? recordSeq : (seq + 1);
    }
    return seq;
}
