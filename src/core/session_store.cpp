#include "session_store.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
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

void insertOptionalString(QJsonObject &dst, const QVariantMap &src, const QString &key)
{
    const QString val = src.value(key).toString();
    if (!val.isEmpty()) {
        dst.insert(key, val);
    }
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

        QJsonParseError parseErr{};
        const QJsonDocument doc = QJsonDocument::fromJson(line, &parseErr);
        if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
            continue;
        }

        QVariantMap map = doc.object().toVariantMap();
        const qint64 recordSeq = map.value(QStringLiteral("seq")).toLongLong();
        seq = (recordSeq > seq) ? recordSeq : (seq + 1);

        const QString tid = map.value(QStringLiteral("threadId")).toString();
        if (!tid.isEmpty()) {
            transcript.threadId = tid;
        }
        const QString prov = map.value(QStringLiteral("provider")).toString();
        if (!prov.isEmpty()) {
            transcript.provider = prov;
        }

        if (!map.contains(QStringLiteral("traceMs")) && map.contains(QStringLiteral("durationMs"))) {
            const qint64 dur = map.value(QStringLiteral("durationMs")).toLongLong();
            if (dur >= 0) {
                map.insert(QStringLiteral("traceMs"), QStringLiteral("%1 ms").arg(dur));
            }
        }

        transcript.events.append(map);

        const QString role = map.value(QStringLiteral("role")).toString();
        if (role == QLatin1String("user") || role == QLatin1String("assistant")) {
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
    QJsonObject obj;
    obj.insert(QStringLiteral("version"), kCanonicalSchemaVersion);
    obj.insert(QStringLiteral("sessionId"), safeId);
    obj.insert(QStringLiteral("seq"), nextSequenceLocked(safeId));
    obj.insert(QStringLiteral("ts"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    obj.insert(QStringLiteral("kind"), kind);
    obj.insert(QStringLiteral("role"), role);
    obj.insert(QStringLiteral("text"), event.value(QStringLiteral("text")).toString());

    static const QStringList kOptionalStringKeys = {
        QStringLiteral("projectPath"),
        QStringLiteral("provider"),
        QStringLiteral("threadId"),
        QStringLiteral("codeTitle"),
        QStringLiteral("codeBody"),
        QStringLiteral("toolName"),
        QStringLiteral("traceIcon"),
        QStringLiteral("traceText"),
        QStringLiteral("traceMs"),
    };
    for (const QString &key : kOptionalStringKeys) {
        insertOptionalString(obj, event, key);
    }

    if (event.contains(QStringLiteral("durationMs"))) {
        bool ok = false;
        const qint64 dur = event.value(QStringLiteral("durationMs")).toLongLong(&ok);
        if (ok && dur >= 0) {
            obj.insert(QStringLiteral("durationMs"), dur);
        }
    }

    const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
    return f.write(payload) == payload.size();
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
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (!doc.isObject()) continue;
        const qint64 recordSeq = doc.object().value(QStringLiteral("seq")).toVariant().toLongLong();
        seq = (recordSeq > seq) ? recordSeq : (seq + 1);
    }
    return seq;
}
