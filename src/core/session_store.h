#pragma once

#include <QHash>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <mutex>

/**
 * Snapshot of a persisted session transcript reconstructed from JSONL storage.
 */
struct SessionTranscript {
    QVariantList messages;
    QVariantList events;
    QString threadId;
    QString provider;
    qint64 lastSeq = 0;
};

/**
 * Append-only canonical JSONL transcript store for agent sessions.
 *
 * Each session is persisted to `<dataDir>/sessions/<sessionId>.jsonl`, one
 * compact JSON object per line, using QtCore exclusively so the store can run
 * inside either the desktop process or a headless daemon.
 */
class SessionStore {
public:
    explicit SessionStore(const QString &dataDir = QString());

    QString baseDataDir() const;
    QString sessionsDirPath() const;
    QString sessionFilePath(const QString &sessionId) const;

    /**
     * Loads and normalizes all valid JSONL records for @p sessionId, extracting
     * displayable user/assistant messages and the most recent thread metadata.
     */
    SessionTranscript loadTranscript(const QString &sessionId) const;

    /**
     * Appends a single canonical event record to @p sessionId with an
     * automatically assigned monotonic sequence number and UTC ISO timestamp.
     */
    bool appendEvent(const QString &sessionId, const QVariantMap &event);

private:
    qint64 nextSequenceLocked(const QString &safeId);
    qint64 scanHighestSequenceLocked(const QString &safeId) const;

    QString m_dataDir;
    mutable std::mutex m_mutex;
    mutable QHash<QString, qint64> m_seqBySession;
};
