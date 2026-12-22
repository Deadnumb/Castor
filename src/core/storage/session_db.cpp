#include "core/storage/session_db.h"

#include "core/json/storage_docs.h"
#include "platform/fs/platform_paths.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <string_view>
#include <utility>
#include <vector>

namespace castor::storage {

namespace {

using session_domain::JournalItemDoc;
using session_domain::NoticeRecordDoc;
using session_domain::ProviderHandleDoc;
using session_domain::SessionRecordDoc;
using session_domain::ToolCallRecordDoc;

constexpr const char *kSchemaSql = R"SQL(
CREATE TABLE IF NOT EXISTS schema_meta (
    key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS session_records (
    session_id TEXT PRIMARY KEY,
    project_id TEXT NOT NULL DEFAULT '', workspace_id TEXT NOT NULL DEFAULT '',
    provider TEXT NOT NULL DEFAULT '', title TEXT NOT NULL DEFAULT '',
    status TEXT NOT NULL DEFAULT 'idle', adopted_native_id TEXT NOT NULL DEFAULT '',
    created_at_ms INTEGER NOT NULL DEFAULT 0, updated_at_ms INTEGER NOT NULL DEFAULT 0,
    record_json TEXT NOT NULL);
CREATE INDEX IF NOT EXISTS idx_session_records_project ON session_records(project_id);
CREATE INDEX IF NOT EXISTS idx_session_records_workspace ON session_records(workspace_id);
CREATE INDEX IF NOT EXISTS idx_session_records_adopted ON session_records(adopted_native_id);
CREATE TABLE IF NOT EXISTS journal_items (
    session_id TEXT NOT NULL REFERENCES session_records(session_id) ON DELETE CASCADE,
    item_id TEXT NOT NULL, ordinal INTEGER NOT NULL, revision INTEGER NOT NULL DEFAULT 1,
    kind TEXT NOT NULL, role TEXT NOT NULL, updated_at_ms INTEGER NOT NULL DEFAULT 0,
    payload_json TEXT NOT NULL, PRIMARY KEY(session_id, item_id));
CREATE INDEX IF NOT EXISTS idx_journal_items_ordinal ON journal_items(session_id, ordinal);
CREATE TABLE IF NOT EXISTS journal_events (
    session_id TEXT NOT NULL REFERENCES session_records(session_id) ON DELETE CASCADE,
    seq INTEGER NOT NULL, event_kind TEXT NOT NULL, saved_at_ms INTEGER NOT NULL,
    payload_json TEXT NOT NULL, PRIMARY KEY(session_id, seq));
INSERT OR IGNORE INTO schema_meta(key, value) VALUES('schema_version', '1');
)SQL";

std::int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// RAII wrapper around sqlite3_stmt so every error path finalizes the handle.
class DbStmt {
public:
    DbStmt() = default;
    ~DbStmt() { sqlite3_finalize(m_stmt); }
    DbStmt(const DbStmt &) = delete;
    DbStmt &operator=(const DbStmt &) = delete;

    bool prepare(sqlite3 *db, const char *sql)
    {
        return sqlite3_prepare_v2(db, sql, -1, &m_stmt, nullptr) == SQLITE_OK && m_stmt != nullptr;
    }
    // SQLITE_TRANSIENT makes SQLite copy immediately, so caller-owned buffers never dangle across step().
    void bind(int idx, std::string_view value)
    {
        sqlite3_bind_text(m_stmt, idx, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
    }
    void bind(int idx, std::int64_t value) { sqlite3_bind_int64(m_stmt, idx, value); }

    bool stepRow() const { return sqlite3_step(m_stmt) == SQLITE_ROW; }
    bool stepDone() const { return sqlite3_step(m_stmt) == SQLITE_DONE; }

    std::string columnText(int idx) const
    {
        const unsigned char *ptr = sqlite3_column_text(m_stmt, idx);
        if (ptr == nullptr) {
            return {};
        }
        return std::string(reinterpret_cast<const char *>(ptr),
            static_cast<std::size_t>(sqlite3_column_bytes(m_stmt, idx)));
    }

    std::int64_t columnInt64(int idx) const { return sqlite3_column_int64(m_stmt, idx); }

private:
    sqlite3_stmt *m_stmt = nullptr;
};

bool execSimple(sqlite3 *db, const char *sql)
{
    char *errMsg = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &errMsg);
    if (errMsg != nullptr) {
        sqlite3_free(errMsg);
    }
    return rc == SQLITE_OK;
}

std::string tailNativeId(const std::vector<ProviderHandleDoc> &chain)
{
    return chain.empty() ? std::string{} : chain.back().resumeToken();
}

std::string transportForProvider(const std::string &provider)
{
    if (provider == "claude") {
        return "claude-stream-json";
    }
    if (provider == "acp") {
        return "acp";
    }
    return "codex-app-server";
}

std::string firstNonEmpty(const std::optional<std::string> &a, const std::optional<std::string> &b)
{
    if (a.has_value() && !a->empty()) {
        return *a;
    }
    if (b.has_value() && !b->empty()) {
        return *b;
    }
    return {};
}

std::string firstLineOf(const std::string &text)
{
    const std::size_t nl = text.find('\n');
    return nl == std::string::npos ? text : text.substr(0, nl);
}

constexpr std::int64_t kPowersOfTen[4] = {1, 10, 100, 1000};

bool readDigits(std::string_view s, std::size_t pos, std::size_t count, std::int64_t &out)
{
    if (pos + count > s.size()) {
        return false;
    }
    std::int64_t value = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const char c = s[pos + i];
        if (c < '0' || c > '9') {
            return false;
        }
        value = value * 10 + (c - '0');
    }
    out = value;
    return true;
}

// Days since 1970-01-01 for a civil Y/M/D date (proleptic Gregorian).
std::int64_t daysFromCivil(std::int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

// Parses "YYYY-MM-DDTHH:MM:SS(.fff)?(Z|+HH:MM|-HH:MM)?" into epoch ms treating
// wall time as UTC; returns 0 when the stamp does not parse.
std::int64_t isoToEpochMs(std::string_view ts)
{
    std::int64_t year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (ts.size() < 19 || ts[4] != '-' || ts[7] != '-' || (ts[10] != 'T' && ts[10] != ' ')
        || ts[13] != ':' || ts[16] != ':'
        || !readDigits(ts, 0, 4, year) || !readDigits(ts, 5, 2, month) || !readDigits(ts, 8, 2, day)
        || !readDigits(ts, 11, 2, hour) || !readDigits(ts, 14, 2, minute) || !readDigits(ts, 17, 2, second)) {
        return 0;
    }
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) {
        return 0;
    }

    std::size_t pos = 19;
    std::int64_t ms = 0;
    if (pos < ts.size() && ts[pos] == '.') {
        std::size_t digits = 0;
        std::int64_t fraction = 0;
        for (++pos; pos < ts.size() && ts[pos] >= '0' && ts[pos] <= '9'; ++pos) {
            if (digits < 3) {
                fraction = fraction * 10 + (ts[pos] - '0');
                ++digits;
            }
        }
        ms = fraction * kPowersOfTen[3 - digits];
    }

    std::int64_t epochSec = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400
        + hour * 3600 + minute * 60 + second;
    if (pos < ts.size() && (ts[pos] == '+' || ts[pos] == '-')) {
        const std::int64_t sign = ts[pos] == '-' ? -1 : 1;
        std::int64_t offHour = 0, offMinute = 0;
        if (!readDigits(ts, pos + 1, 2, offHour)) {
            return 0;
        }
        if (pos + 3 < ts.size() && ts[pos + 3] == ':' && !readDigits(ts, pos + 4, 2, offMinute)) {
            return 0;
        }
        epochSec -= sign * (offHour * 3600 + offMinute * 60);
    }
    return epochSec * 1000 + ms;
}

} // namespace

SessionDb::~SessionDb()
{
    close();
}

bool SessionDb::open(const std::filesystem::path &dbPath, std::string *errOut)
{
    std::scoped_lock lock(m_mutex);
    closeLocked();

    auto fail = [&errOut](const std::string &msg) {
        if (errOut != nullptr) {
            *errOut = msg;
        }
        return false;
    };
    if (dbPath.empty()) {
        return fail("empty database path");
    }

    std::error_code ec;
    if (const std::filesystem::path parent = dbPath.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);  // best effort; open below fails loudly otherwise
        ec.clear();
    }

    sqlite3 *db = nullptr;
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(castor::platform::pathToUtf8(dbPath).c_str(), &db, flags, nullptr) != SQLITE_OK) {
        const std::string msg = db != nullptr ? sqlite3_errmsg(db) : "sqlite3_open_v2 failed";
        sqlite3_close_v2(db);
        return fail(msg);
    }
    sqlite3_busy_timeout(db, 5000);
    if (!execSimple(db, "PRAGMA journal_mode = WAL;") || !execSimple(db, "PRAGMA synchronous = NORMAL;")
        || !execSimple(db, "PRAGMA foreign_keys = ON;") || !execSimple(db, kSchemaSql)) {
        const std::string msg = sqlite3_errmsg(db);
        sqlite3_close_v2(db);
        return fail(msg);
    }

    m_db = db;
    if (errOut != nullptr) {
        errOut->clear();
    }
    return true;
}

bool SessionDb::openFromDataDir(const std::filesystem::path &dataDir, std::string *errOut)
{
    return open(dataDir / "session-domain.db", errOut);
}

void SessionDb::close()
{
    std::scoped_lock lock(m_mutex);
    closeLocked();
}

void SessionDb::closeLocked()
{
    if (m_db != nullptr) {
        sqlite3_close_v2(m_db);
        m_db = nullptr;
    }
}

bool SessionDb::isOpen() const noexcept
{
    std::scoped_lock lock(m_mutex);
    return m_db != nullptr;
}

bool SessionDb::upsertSession(const SessionRecordDoc &record)
{
    std::scoped_lock lock(m_mutex);
    return upsertSessionLocked(record);
}

bool SessionDb::upsertSessionLocked(const SessionRecordDoc &record)
{
    if (m_db == nullptr || record.sessionId.empty()) { return false; }
    const std::string payload = session_domain::encodeSessionRecordJson(record);
    if (payload.empty()) { return false; }

    DbStmt stmt;
    if (!stmt.prepare(m_db,
            "INSERT INTO session_records(session_id, project_id, workspace_id, provider, title, status,"
            " adopted_native_id, created_at_ms, updated_at_ms, record_json)"
            " VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10)"
            " ON CONFLICT(session_id) DO UPDATE SET"
            " project_id = excluded.project_id, workspace_id = excluded.workspace_id,"
            " provider = excluded.provider, title = excluded.title, status = excluded.status,"
            " adopted_native_id = excluded.adopted_native_id, created_at_ms = excluded.created_at_ms,"
            " updated_at_ms = excluded.updated_at_ms, record_json = excluded.record_json")) {
        return false;
    }
    stmt.bind(1, record.sessionId);
    stmt.bind(2, record.projectId);
    stmt.bind(3, record.workspaceId);
    stmt.bind(4, record.provider);
    stmt.bind(5, record.title);
    stmt.bind(6, record.status);
    stmt.bind(7, tailNativeId(record.providerHandleChain));
    stmt.bind(8, record.createdAtMs);
    stmt.bind(9, record.updatedAtMs);
    stmt.bind(10, payload);
    return stmt.stepDone();
}

bool SessionDb::loadSession(const std::string &sessionId, SessionRecordDoc &out) const
{
    std::scoped_lock lock(m_mutex);
    return loadSessionLocked(sessionId, out);
}

bool SessionDb::loadSessionLocked(const std::string &sessionId, SessionRecordDoc &out) const
{
    if (m_db == nullptr || sessionId.empty()) { return false; }
    DbStmt stmt;
    if (!stmt.prepare(m_db, "SELECT record_json, updated_at_ms FROM session_records WHERE session_id = ?1")) {
        return false;
    }
    stmt.bind(1, sessionId);
    if (!stmt.stepRow()) { return false; }
    if (!session_domain::decodeSessionRecordJson(stmt.columnText(0), out)) { return false; }
    out.updatedAtMs = std::max(out.updatedAtMs, stmt.columnInt64(1));
    return true;
}

std::optional<SessionRecordDoc> SessionDb::findByNativeId(const std::string &nativeId) const
{
    std::scoped_lock lock(m_mutex);
    if (m_db == nullptr || nativeId.empty()) { return std::nullopt; }
    DbStmt stmt;
    if (!stmt.prepare(m_db, "SELECT record_json, updated_at_ms FROM session_records WHERE adopted_native_id = ?1 LIMIT 1")) {
        return std::nullopt;
    }
    stmt.bind(1, nativeId);
    if (!stmt.stepRow()) { return std::nullopt; }
    SessionRecordDoc doc;
    if (!session_domain::decodeSessionRecordJson(stmt.columnText(0), doc)) {
        return std::nullopt;
    }
    doc.updatedAtMs = std::max(doc.updatedAtMs, stmt.columnInt64(1));
    return doc;
}

std::vector<SessionRecordDoc> SessionDb::listSessions(
    const std::string &projectId, const std::string &workspaceId, int limit) const
{
    std::scoped_lock lock(m_mutex);
    std::vector<SessionRecordDoc> out;
    if (m_db == nullptr) {
        return out;
    }

    const bool byProject = !projectId.empty();
    const bool byWorkspace = !workspaceId.empty();
    std::string sql = "SELECT record_json, updated_at_ms FROM session_records";
    if (byProject && byWorkspace) {
        sql += " WHERE project_id = ?1 AND workspace_id = ?2";
    } else if (byProject) {
        sql += " WHERE project_id = ?1";
    } else if (byWorkspace) {
        sql += " WHERE workspace_id = ?1";
    }
    sql += " ORDER BY updated_at_ms DESC, session_id ASC LIMIT ";
    sql += std::to_string(limit > 0 ? limit : -1);

    DbStmt stmt;
    if (!stmt.prepare(m_db, sql.c_str())) {
        return out;
    }
    if (byProject) {
        stmt.bind(1, projectId);
    }
    if (byWorkspace) {
        stmt.bind(byProject ? 2 : 1, workspaceId);
    }
    while (stmt.stepRow()) {
        SessionRecordDoc doc;
        if (session_domain::decodeSessionRecordJson(stmt.columnText(0), doc)) {
            doc.updatedAtMs = std::max(doc.updatedAtMs, stmt.columnInt64(1));
            out.push_back(std::move(doc));
        }
    }
    return out;
}

bool SessionDb::appendProviderHandle(const std::string &sessionId, const ProviderHandleDoc &handle)
{
    std::scoped_lock lock(m_mutex);
    if (m_db == nullptr || sessionId.empty() || handle.resumeToken().empty()) {
        return false;
    }

    SessionRecordDoc record;
    if (!loadSessionLocked(sessionId, record)) {
        return false;
    }

    ProviderHandleDoc bound = handle;
    if (bound.boundAtMs <= 0) { bound.boundAtMs = nowMs(); }

    // A binding equal to the chain tail carries no new information; skip the
    // append but still refresh the denormalized columns and timestamp.
    const bool identicalTail = !record.providerHandleChain.empty()
        && record.providerHandleChain.back().provider == bound.provider
        && record.providerHandleChain.back().resumeToken() == bound.resumeToken();
    if (!identicalTail) {
        record.providerHandleChain.push_back(bound);
    }

    record.provider = bound.provider;
    record.updatedAtMs = nowMs();
    return upsertSessionLocked(record);
}

std::optional<ProviderHandleDoc> SessionDb::latestResumeHandle(
    const std::string &sessionId, const std::string &preferredProvider) const
{
    std::scoped_lock lock(m_mutex);
    SessionRecordDoc record;
    if (m_db == nullptr || !loadSessionLocked(sessionId, record) || record.providerHandleChain.empty()) {
        return std::nullopt;
    }
    if (!preferredProvider.empty()) {  // scan backward so the newest match wins
        for (auto it = record.providerHandleChain.rbegin(); it != record.providerHandleChain.rend(); ++it) {
            if (it->provider == preferredProvider) {
                return *it;
            }
        }
        return std::nullopt;
    }
    return record.providerHandleChain.back();
}

bool SessionDb::deleteSession(const std::string &sessionId)
{
    std::scoped_lock lock(m_mutex);
    if (m_db == nullptr || sessionId.empty()) { return false; }
    DbStmt stmt;
    if (!stmt.prepare(m_db, "DELETE FROM session_records WHERE session_id = ?1")) {
        return false;
    }
    stmt.bind(1, sessionId);
    return stmt.stepDone() && sqlite3_changes(m_db) > 0;
}

bool SessionDb::deleteWorkspaceSessions(const std::string &workspaceId)
{
    std::scoped_lock lock(m_mutex);
    if (m_db == nullptr || workspaceId.empty()) {
        return false;
    }
    DbStmt stmt;
    if (!stmt.prepare(m_db, "DELETE FROM session_records WHERE workspace_id = ?1")) {
        return false;
    }
    stmt.bind(1, workspaceId);
    return stmt.stepDone() && sqlite3_changes(m_db) > 0;
}

bool SessionDb::upsertJournalItem(const JournalItemDoc &item)
{
    std::scoped_lock lock(m_mutex);
    return upsertJournalItemLocked(item);
}

bool SessionDb::upsertJournalItemLocked(const JournalItemDoc &item)
{
    if (m_db == nullptr || item.sessionId.empty() || item.itemId.empty()) { return false; }

    // The revision counts writes: read the stored counter, bump it, and keep
    // the payload's revision field in sync so readers never see a mismatch.
    std::int64_t priorRevision = 0;
    DbStmt sel;
    if (sel.prepare(m_db, "SELECT revision FROM journal_items WHERE session_id = ?1 AND item_id = ?2")) {
        sel.bind(1, item.sessionId);
        sel.bind(2, item.itemId);
        if (sel.stepRow()) {
            priorRevision = sel.columnInt64(0);
        }
    }
    JournalItemDoc stored = item;
    stored.revision = priorRevision > 0 ? priorRevision + 1 : std::max<std::int64_t>(item.revision, 1);
    const std::string payload = session_domain::encodeJournalItemPayloadJson(stored);
    if (payload.empty()) { return false; }

    DbStmt stmt;
    if (!stmt.prepare(m_db,
            "INSERT INTO journal_items(session_id, item_id, ordinal, revision, kind, role, updated_at_ms,"
            " payload_json) VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)"
            " ON CONFLICT(session_id, item_id) DO UPDATE SET ordinal = excluded.ordinal,"
            " revision = excluded.revision, kind = excluded.kind, role = excluded.role,"
            " updated_at_ms = excluded.updated_at_ms, payload_json = excluded.payload_json")) {
        return false;
    }
    stmt.bind(1, stored.sessionId);
    stmt.bind(2, stored.itemId);
    stmt.bind(3, stored.ordinal);
    stmt.bind(4, stored.revision);
    stmt.bind(5, stored.kind);
    stmt.bind(6, stored.role);
    stmt.bind(7, stored.updatedAtMs);
    stmt.bind(8, payload);
    if (!stmt.stepDone()) {
        return false;
    }

    const std::int64_t touchMs = stored.updatedAtMs > 0 ? stored.updatedAtMs : nowMs();
    DbStmt bump;
    if (!bump.prepare(m_db,
            "UPDATE session_records SET updated_at_ms = MAX(updated_at_ms, ?2) WHERE session_id = ?1")) {
        return false;
    }
    bump.bind(1, stored.sessionId);
    bump.bind(2, touchMs);
    return bump.stepDone();
}

std::vector<JournalItemDoc> SessionDb::loadJournalItems(const std::string &sessionId) const
{
    std::scoped_lock lock(m_mutex);
    std::vector<JournalItemDoc> out;
    if (m_db == nullptr || sessionId.empty()) { return out; }
    DbStmt stmt;
    if (!stmt.prepare(m_db,
            "SELECT payload_json FROM journal_items WHERE session_id = ?1 ORDER BY ordinal ASC, item_id ASC")) {
        return out;
    }
    stmt.bind(1, sessionId);
    while (stmt.stepRow()) {
        JournalItemDoc item;
        if (session_domain::decodeJournalItemPayloadJson(stmt.columnText(0), item)) {
            out.push_back(std::move(item));
        }
    }
    return out;
}

std::int64_t SessionDb::appendJournalEvent(
    const std::string &sessionId, const std::string &eventKind, const std::string &payloadJson)
{
    std::scoped_lock lock(m_mutex);
    if (m_db == nullptr || sessionId.empty()) {
        return 0;
    }

    DbStmt maxStmt;
    if (!maxStmt.prepare(m_db, "SELECT COALESCE(MAX(seq), 0) FROM journal_events WHERE session_id = ?1")) {
        return 0;
    }
    maxStmt.bind(1, sessionId);
    std::int64_t nextSeq = 1;
    if (maxStmt.stepRow()) {
        nextSeq = maxStmt.columnInt64(0) + 1;
    }

    DbStmt stmt;
    if (!stmt.prepare(m_db,
            "INSERT INTO journal_events(session_id, seq, event_kind, saved_at_ms, payload_json)"
            " VALUES(?1, ?2, ?3, ?4, ?5)")) {
        return 0;
    }
    stmt.bind(1, sessionId);
    stmt.bind(2, nextSeq);
    stmt.bind(3, eventKind);
    stmt.bind(4, nowMs());
    stmt.bind(5, payloadJson);
    if (!stmt.stepDone()) {
        return 0;
    }
    return nextSeq;
}

std::vector<JournalEventRow> SessionDb::loadJournalEventsSince(
    const std::string &sessionId, std::int64_t afterSeq, int limit) const
{
    std::scoped_lock lock(m_mutex);
    std::vector<JournalEventRow> out;
    if (m_db == nullptr || sessionId.empty()) { return out; }

    std::string sql = "SELECT session_id, seq, event_kind, saved_at_ms, payload_json FROM journal_events"
                      " WHERE session_id = ?1 AND seq > ?2 ORDER BY seq ASC LIMIT ";
    sql += std::to_string(limit > 0 ? limit : -1);

    DbStmt stmt;
    if (!stmt.prepare(m_db, sql.c_str())) {
        return out;
    }
    stmt.bind(1, sessionId);
    stmt.bind(2, afterSeq);
    while (stmt.stepRow()) {
        JournalEventRow row;
        row.sessionId = stmt.columnText(0);
        row.seq = stmt.columnInt64(1);
        row.eventKind = stmt.columnText(2);
        row.savedAtMs = stmt.columnInt64(3);
        row.payloadJson = stmt.columnText(4);
        out.push_back(std::move(row));
    }
    return out;
}

int SessionDb::importLegacyJsonlDir(const std::filesystem::path &legacySessionsDir)
{
    std::scoped_lock lock(m_mutex);
    if (m_db == nullptr) { return 0; }
    std::error_code ec;
    if (!std::filesystem::is_directory(legacySessionsDir, ec)) { return 0; }

    int imported = 0;
    for (std::filesystem::directory_iterator it(legacySessionsDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc) || entryEc) {
            continue;
        }
        if (it->path().extension() != ".jsonl") {
            continue;
        }
        if (importTranscriptFileLocked(it->path())) {
            ++imported;
        }
    }
    return imported;
}

bool SessionDb::importTranscriptFileLocked(const std::filesystem::path &file)
{
    const std::string sessionId = file.stem().string();
    if (sessionId.empty()) {
        return false;
    }
    // A session already present in the store wins, so re-running the import
    // is a no-op and never clobbers post-import edits.
    SessionRecordDoc existing;
    if (loadSessionLocked(sessionId, existing)) {
        return false;
    }

    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return false;
    }

    SessionRecordDoc record;
    record.schemaVersion = 1;
    record.sessionId = sessionId;
    record.status = "idle";
    record.titleSource = "imported";

    std::vector<JournalItemDoc> items;
    bool anyDecoded = false;
    std::int64_t firstTsMs = 0;
    std::int64_t lastTsMs = 0;
    std::int64_t lineNo = 0;

    std::string line;
    while (std::getline(in, line)) {
        ++lineNo;
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) { line.pop_back(); }
        if (line.empty()) { continue; }

        castor::json::SessionEventDoc ev;
        if (!castor::json::decodeSessionEventJson(line, ev).ok) {
            continue;
        }
        anyDecoded = true;

        const std::int64_t ordinal = ev.seq > 0 ? ev.seq : lineNo;
        const std::int64_t tsMs = isoToEpochMs(ev.ts);
        if (tsMs > 0) {
            firstTsMs = (firstTsMs == 0 || tsMs < firstTsMs) ? tsMs : firstTsMs;
            lastTsMs = std::max(lastTsMs, tsMs);
        }

        if (ev.projectPath.has_value() && !ev.projectPath->empty() && record.launchDirectory.empty()) {
            record.launchDirectory = *ev.projectPath;
            record.projectId = *ev.projectPath;
        }
        if (ev.provider.has_value() && !ev.provider->empty()) {
            record.provider = *ev.provider;
        }
        if (ev.threadId.has_value() && !ev.threadId->empty()) {
            const bool repeatsTail = !record.providerHandleChain.empty()
                && record.providerHandleChain.back().threadId == *ev.threadId;
            if (!repeatsTail) {
                ProviderHandleDoc handle;
                handle.provider = record.provider.empty() ? "codex" : record.provider;
                handle.transport = transportForProvider(handle.provider);
                handle.threadId = *ev.threadId;
                handle.boundAtMs = tsMs;
                record.providerHandleChain.push_back(std::move(handle));
            }
        }

        JournalItemDoc item;
        item.sessionId = sessionId;
        item.itemId = "legacy-" + std::to_string(ordinal);
        item.ordinal = ordinal;
        item.revision = 1;
        item.provider = ev.provider.value_or(record.provider);
        item.createdAtMs = tsMs;
        item.updatedAtMs = tsMs;
        item.traceIcon = ev.traceIcon.value_or("");
        item.traceText = ev.traceText.value_or("");
        if (ev.durationMs.has_value() && *ev.durationMs >= 0) {
            item.durationMs = *ev.durationMs;
            item.traceDuration = std::to_string(*ev.durationMs) + " ms";
        } else if (ev.traceMs.has_value() && !ev.traceMs->empty()) { item.traceDuration = *ev.traceMs; }

        const std::string &kind = ev.kind;
        if (kind == "turn.user") {
            item.kind = "turn.user";
            item.role = "user";
            item.text = ev.text.value_or("");
            if (record.title.empty() && !item.text.empty()) { record.title = firstLineOf(item.text).substr(0, 160); }
        } else if (kind == "turn.assistant.delta" || kind == "turn.assistant.completed") {
            item.kind = "turn.assistant";
            item.role = "assistant";
            item.text = ev.text.value_or("");
        } else if (kind == "tool.started" || kind == "tool.completed") {
            item.kind = "turn.assistant";
            item.role = "assistant";
            ToolCallRecordDoc call;
            call.id = item.itemId;
            call.kind = "tool";
            call.title = firstNonEmpty(ev.codeTitle, ev.toolName);
            call.detail = ev.codeBody.value_or("");
            call.status = kind == "tool.started" ? "running" : "completed";
            if (ev.durationMs.has_value() && *ev.durationMs >= 0) { call.durationText = std::to_string(*ev.durationMs) + " ms"; }
            item.toolCalls.push_back(std::move(call));
        } else if (kind == "turn.error") {
            item.kind = "turn.error";
            item.role = "system";
            item.text = ev.text.value_or("");
            NoticeRecordDoc notice;
            notice.severity = "error";
            notice.text = item.text;
            item.notices.push_back(std::move(notice));
        } else {
            item.kind = "system.notice";
            item.role = "system";
            item.text = firstNonEmpty(ev.text, ev.codeTitle);
            NoticeRecordDoc notice;
            notice.severity = "info";
            notice.text = item.text;
            item.notices.push_back(std::move(notice));
        }

        items.push_back(std::move(item));
    }

    // A file with zero parseable events carries no session; skip it.
    if (!anyDecoded) { return false; }

    record.createdAtMs = firstTsMs;
    record.updatedAtMs = lastTsMs;
    if (!upsertSessionLocked(record)) { return false; }

    std::sort(items.begin(), items.end(),
        [](const JournalItemDoc &a, const JournalItemDoc &b) { return a.ordinal < b.ordinal; });
    for (const auto &item : items) {
        if (!upsertJournalItemLocked(item)) { return false; }
    }
    return true;
}

} // namespace castor::storage
