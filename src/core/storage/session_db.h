#pragma once

#include "core/json/session_domain_docs.h"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace castor::storage {

// One replayable row of the append-only journal event log.
struct JournalEventRow {
    std::string sessionId;
    std::int64_t seq = 0;
    std::string eventKind;
    std::int64_t savedAtMs = 0;
    std::string payloadJson;
};

// Crash-safe SQLite WAL store for the full session domain: structured agent
// conversations (prose, reasoning, tool calls, notices, token usage) plus the
// multi-provider resume handle chain. A single connection is guarded by a
// mutex, so one instance is safe to share across threads.
//
// Tables: session_records (one row per session, record_json carries the full
// SessionRecordDoc and adopted_native_id denormalizes the tail resume token
// for fast lookup), journal_items (one row per conversation entry, ordered by
// ordinal), journal_events (append-only delta audit log). Foreign keys cascade
// deletes from a session to its items and events.
class SessionDb {
public:
    SessionDb() = default;
    ~SessionDb();

    SessionDb(const SessionDb &) = delete;
    SessionDb &operator=(const SessionDb &) = delete;
    SessionDb(SessionDb &&) = delete;
    SessionDb &operator=(SessionDb &&) = delete;

    // Opens (creating schema on first use) the database at dbPath. The parent
    // directory is created when missing. On failure returns false and fills
    // *errOut when provided; the previous connection (if any) stays closed.
    bool open(const std::filesystem::path &dbPath, std::string *errOut = nullptr);

    // Convenience wrapper: opens <dataDir>/session-domain.db.
    bool openFromDataDir(const std::filesystem::path &dataDir, std::string *errOut = nullptr);

    void close();
    bool isOpen() const noexcept;

    // Inserts or replaces the session row. adopted_native_id, provider, and
    // timestamps are denormalized from the record atomically.
    bool upsertSession(const session_domain::SessionRecordDoc &record);

    bool loadSession(const std::string &sessionId, session_domain::SessionRecordDoc &out) const;

    // Finds a session by its tail (most recent) native resume token; stale
    // historical tokens do not match.
    std::optional<session_domain::SessionRecordDoc> findByNativeId(const std::string &nativeId) const;

    // Newest-first listing. Empty projectId/workspaceId means no filter on
    // that column. limit <= 0 means unlimited.
    std::vector<session_domain::SessionRecordDoc> listSessions(
        const std::string &projectId = {}, const std::string &workspaceId = {}, int limit = 200) const;

    // Appends a provider binding to the session's resume chain. An identical
    // tail binding is deduplicated. The session row's provider and
    // adopted_native_id always reflect the new tail afterwards, and
    // updated_at_ms is refreshed, all in one atomic step.
    bool appendProviderHandle(const std::string &sessionId, const session_domain::ProviderHandleDoc &handle);

    // Newest binding for a session, scanning backward for preferredProvider
    // first; falls back to the newest binding when no binding of that
    // provider exists. Returns nullopt when the session has no chain.
    std::optional<session_domain::ProviderHandleDoc> latestResumeHandle(
        const std::string &sessionId, const std::string &preferredProvider = {}) const;

    // Deletes the session row; journal items and events cascade.
    bool deleteSession(const std::string &sessionId);

    // Deletes every session in the workspace (with cascades).
    bool deleteWorkspaceSessions(const std::string &workspaceId);

    // Inserts or replaces a journal entry. On conflict the stored revision
    // increments (row column and payload stay in sync) and the session's
    // updated_at_ms advances to the item timestamp. The parent session must
    // exist (foreign key).
    bool upsertJournalItem(const session_domain::JournalItemDoc &item);

    // Conversation entries ordered by ordinal ascending. Rows whose payload
    // no longer decodes are skipped.
    std::vector<session_domain::JournalItemDoc> loadJournalItems(const std::string &sessionId) const;

    // Appends to the per-session audit log with a monotonic sequence number;
    // returns the assigned seq, or 0 on failure. The parent session must
    // exist (foreign key).
    std::int64_t appendJournalEvent(
        const std::string &sessionId, const std::string &eventKind, const std::string &payloadJson);

    // Event rows with seq > afterSeq, ascending, at most `limit` (<= 0 means
    // unlimited).
    std::vector<JournalEventRow> loadJournalEventsSince(
        const std::string &sessionId, std::int64_t afterSeq, int limit = 500) const;

    // Imports file-per-session JSONL transcripts (one <sessionId>.jsonl per
    // session) into session_records + journal_items. Sessions already present
    // in the store are skipped, so re-running over the same directory is a
    // no-op and post-import edits are never clobbered. Returns the number of
    // sessions newly imported this call.
    int importLegacyJsonlDir(const std::filesystem::path &legacySessionsDir);

private:
    void closeLocked();
    bool loadSessionLocked(const std::string &sessionId, session_domain::SessionRecordDoc &out) const;
    bool upsertSessionLocked(const session_domain::SessionRecordDoc &record);
    bool upsertJournalItemLocked(const session_domain::JournalItemDoc &item);
    bool importTranscriptFileLocked(const std::filesystem::path &file);

    mutable std::mutex m_mutex;
    sqlite3 *m_db = nullptr;
};

} // namespace castor::storage
