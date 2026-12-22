#include "runtime/terminal_rpc.h"

#include "runtime/builtin_rpc.h"

#include <asio/redirect_error.hpp>
#include <asio/steady_timer.hpp>
#include <asio/use_awaitable.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace castor::runtime {

using castor::json::JsonValue;

namespace {

using rpc_json::getBool;
using rpc_json::getInt;
using rpc_json::getString;
using rpc_json::getUInt32;
using rpc_json::getUInt64;

constexpr std::uint32_t kDefaultReadLines = 200;
constexpr std::uint32_t kShowTailLines = 20;
constexpr std::size_t kMaxReadBytes = 64u * 1024u;
constexpr std::uint32_t kPollIntervalMs = 40;
constexpr std::uint32_t kTuiIdleQuietMs = 240;

BuiltinRpcResult okResult(JsonValue body)
{
    return BuiltinRpcResult{std::move(body), {}, {}, false};
}

bool isTerminalExitedStatus(std::string_view status)
{
    return status == "completed" || status == "failed" ||
           status == "stopped" || status == "killed" || status == "exited";
}

// Strips ANSI/VT escape sequences (CSI, OSC, and 2-byte escapes) from raw PTY bytes
// while preserving printable text, tabs, and newlines.
std::string stripAnsi(const std::vector<std::uint8_t> &raw)
{
    std::string out;
    out.reserve(raw.size());
    std::size_t i = 0;
    while (i < raw.size()) {
        const unsigned char c = raw[i];
        if (c == 0x1Bu && i + 1 < raw.size()) {
            const unsigned char next = raw[i + 1];
            if (next == '[') {
                // CSI: ESC [ params intermediates final-byte (0x40..0x7E)
                i += 2;
                while (i < raw.size()) {
                    const unsigned char b = raw[i++];
                    if (b >= 0x40u && b <= 0x7Eu) break;
                }
                continue;
            }
            if (next == ']') {
                // OSC: ESC ] ... BEL or ESC \ (ST)
                i += 2;
                while (i < raw.size()) {
                    const unsigned char b = raw[i++];
                    if (b == 0x07u) break;
                    if (b == 0x1Bu && i < raw.size() && raw[i] == '\\') {
                        ++i;
                        break;
                    }
                }
                continue;
            }
            // Any other 2-byte escape sequence.
            i += 2;
            continue;
        }
        if (c == '\r') {
            ++i;
            continue;
        }
        out.push_back(static_cast<char>(c));
        ++i;
    }
    return out;
}

std::vector<std::string> splitLines(const std::string &text)
{
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t nl = text.find('\n', start);
        if (nl == std::string::npos) {
            if (start < text.size()) {
                lines.push_back(text.substr(start));
            }
            break;
        }
        lines.push_back(text.substr(start, nl - start));
        start = nl + 1;
    }
    return lines;
}

std::optional<int> latestExitCode(const SessionRegistry &sessions, const std::string &sessionId)
{
    const auto events = sessions.replayEvents(sessionId, 0);
    for (auto it = events.rbegin(); it != events.rend(); ++it) {
        if (it->type == "terminal.exit" && it->payload.isObject() &&
            it->payload.contains("exitCode") && it->payload["exitCode"].isInt()) {
            return it->payload.getInt("exitCode");
        }
    }
    return std::nullopt;
}

struct TerminalMeta {
    std::string workspaceId = "default";
    std::string slot;
    std::string command;
    bool customTitle = false;
    bool detach = false;
};

struct TerminalRpcState {
    Scheduler &scheduler;
    SessionRegistry &sessions;

    mutable std::mutex mutex;
    std::map<std::string, TerminalMeta> metaById;
    std::string activeWorkspaceId = "default";
    std::string activeSessionId;

    TerminalRpcState(Scheduler &sched, SessionRegistry &sess)
        : scheduler(sched)
        , sessions(sess)
    {
    }

    std::string resolveWorkspaceLocked(const std::string &requested) const
    {
        if (requested.empty() || requested == "active") {
            return activeWorkspaceId.empty() ? std::string("default") : activeWorkspaceId;
        }
        return requested;
    }

    std::string resolveSessionId(const std::string &requested) const
    {
        if (!requested.empty()) {
            return requested;
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!activeSessionId.empty()) {
                const auto rec = sessions.getSession(activeSessionId);
                if (rec.has_value() && rec->kind == SessionKind::Terminal) {
                    return activeSessionId;
                }
            }
        }
        // Fallback: most recently updated live terminal, otherwise most recent terminal.
        std::optional<SessionRecord> bestLive;
        std::optional<SessionRecord> bestAny;
        for (const auto &s : sessions.listSessions()) {
            if (s.kind != SessionKind::Terminal) continue;
            if (!bestAny.has_value() || s.updatedAtMs >= bestAny->updatedAtMs) {
                bestAny = s;
            }
            if (!isTerminalExitedStatus(s.status)) {
                if (!bestLive.has_value() || s.updatedAtMs >= bestLive->updatedAtMs) {
                    bestLive = s;
                }
            }
        }
        if (bestLive.has_value()) return bestLive->id;
        return bestAny.has_value() ? bestAny->id : std::string();
    }

    JsonValue recordToJson(const SessionRecord &rec, const std::string &outcome = {}) const
    {
        TerminalMeta meta;
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = metaById.find(rec.id);
            if (it != metaById.end()) {
                meta = it->second;
            } else {
                meta.workspaceId = activeWorkspaceId.empty() ? std::string("default") : activeWorkspaceId;
            }
        }
        JsonValue obj = rec.toJson();
        obj["workspaceId"] = meta.workspaceId;
        obj["slot"] = meta.slot;
        obj["command"] = meta.command;
        obj["detach"] = meta.detach;
        if (!outcome.empty()) {
            obj["outcome"] = outcome;
        }
        if (isTerminalExitedStatus(rec.status)) {
            if (auto code = latestExitCode(sessions, rec.id)) {
                obj["exitCode"] = *code;
            }
        }
        return obj;
    }

    std::optional<SessionRecord> findLiveMatch(const std::string &workspaceId,
                                               const std::string &slot,
                                               const std::string &title) const
    {
        if (slot.empty() && title.empty()) return std::nullopt;
        const auto all = sessions.listSessions();
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto &s : all) {
            if (s.kind != SessionKind::Terminal || isTerminalExitedStatus(s.status)) continue;
            auto it = metaById.find(s.id);
            const std::string recWs = (it != metaById.end()) ? it->second.workspaceId : activeWorkspaceId;
            if (recWs != workspaceId) continue;
            if (!slot.empty()) {
                if (it != metaById.end() && it->second.slot == slot) return s;
            } else if (!title.empty()) {
                if (it != metaById.end() && it->second.customTitle && s.title == title) return s;
            }
        }
        return std::nullopt;
    }

    void setMeta(const std::string &sessionId, TerminalMeta meta, bool makeActive)
    {
        std::lock_guard<std::mutex> lock(mutex);
        metaById[sessionId] = std::move(meta);
        if (makeActive) {
            activeSessionId = sessionId;
        }
    }

    TerminalMeta metaFor(const std::string &sessionId) const
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = metaById.find(sessionId);
        if (it != metaById.end()) return it->second;
        TerminalMeta meta;
        meta.workspaceId = activeWorkspaceId.empty() ? std::string("default") : activeWorkspaceId;
        return meta;
    }

    BuiltinRpcResult createOrMatch(const std::string &workspaceId,
                                   const std::string &title,
                                   const std::string &cwd,
                                   int cols,
                                   int rows,
                                   const std::string &command,
                                   bool spawnPty,
                                   const std::string &customId,
                                   const std::string &slot,
                                   bool reuse,
                                   bool restart,
                                   bool detach)
    {
        const bool hasCustomTitle = !title.empty();
        std::string outcome = "created";

        if (!slot.empty() || hasCustomTitle) {
            const auto match = findLiveMatch(workspaceId, slot, hasCustomTitle ? title : std::string());
            if (match.has_value()) {
                if (reuse) {
                    return okResult(recordToJson(*match, "reused"));
                }
                if (restart) {
                    sessions.stopSession(match->id);
                    outcome = "restarted";
                } else {
                    return BuiltinRpcResult::error(
                        "ERR_TERMINAL_IN_USE",
                        "A live terminal already matches the requested slot or title");
                }
            }
        }

        std::string err;
        const std::string effectiveTitle = hasCustomTitle ? title : std::string("Terminal");
        const SessionRecord rec = sessions.createTerminalSession(
            effectiveTitle, cwd, cols, rows, command, spawnPty, err, customId);
        if (!err.empty() || rec.id.empty()) {
            return BuiltinRpcResult::error(
                "ERR_TERMINAL_SPAWN",
                err.empty() ? "Failed to start terminal" : std::move(err));
        }

        TerminalMeta meta;
        meta.workspaceId = workspaceId;
        meta.slot = slot;
        meta.command = command;
        meta.customTitle = hasCustomTitle;
        meta.detach = detach;
        setMeta(rec.id, std::move(meta), /*makeActive=*/true);
        return okResult(recordToJson(rec, outcome));
    }
};

asio::awaitable<void> sleepMs(asio::io_context &io, std::uint32_t ms)
{
    asio::steady_timer timer(io, std::chrono::milliseconds(ms));
    asio::error_code ec;
    co_await timer.async_wait(asio::redirect_error(asio::use_awaitable, ec));
}

JsonValue buildReadTail(const std::vector<std::string> &lines,
                        bool hasCursor,
                        std::uint64_t cursor,
                        std::uint32_t limit,
                        bool screenRequested)
{
    const std::uint64_t oldestCursor = 0;
    const std::uint64_t latestCursor = static_cast<std::uint64_t>(lines.size());
    std::uint64_t startIdx = hasCursor ? std::min<std::uint64_t>(cursor, latestCursor) : 0;
    bool truncated = false;
    if (hasCursor && cursor > latestCursor) {
        startIdx = latestCursor;
        truncated = true;
    }

    const std::uint32_t effectiveLimit = (limit > 0) ? limit : kDefaultReadLines;
    std::uint64_t endIdx = std::min<std::uint64_t>(latestCursor, startIdx + effectiveLimit);
    if (!hasCursor && limit > 0 && latestCursor > effectiveLimit) {
        startIdx = latestCursor - effectiveLimit;
        endIdx = latestCursor;
        truncated = true;
    }

    JsonValue tail = JsonValue::array();
    std::size_t byteCount = 0;
    bool limited = endIdx < latestCursor;
    std::uint64_t nextCursor = startIdx;
    for (std::uint64_t i = startIdx; i < endIdx; ++i) {
        const auto &line = lines[static_cast<std::size_t>(i)];
        if (i > startIdx && byteCount + line.size() + 1 > kMaxReadBytes) {
            limited = true;
            break;
        }
        tail.append(line);
        byteCount += line.size() + 1;
        nextCursor = i + 1;
    }

    return JsonValue::object({
        {"tail", std::move(tail)},
        {"truncated", truncated},
        {"limited", limited},
        {"oldestCursor", oldestCursor},
        {"nextCursor", nextCursor},
        {"latestCursor", latestCursor},
        {"source", screenRequested ? "screen-unavailable" : "stream"},
    });
}

} // namespace

void registerTerminalRpc(IpcServer &server, Scheduler &scheduler, SessionRegistry &sessions)
{
    auto state = std::make_shared<TerminalRpcState>(scheduler, sessions);

    server.registerBuiltinRpcHandler(
        "terminal.create",
        [state](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            std::string workspaceId;
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                workspaceId = state->resolveWorkspaceLocked(getString(params, "workspace", "active"));
            }
            const std::string title = getString(params, "title");
            const std::string cwd = getString(params, "cwd");
            const int cols = getInt(params, "cols", 120);
            const int rows = getInt(params, "rows", 30);
            const std::string cmd = getString(params, "command");
            const bool spawnPty = getBool(params, "spawnPty", true);
            const std::string customId = getString(params, "id");
            const std::string slot = getString(params, "slot");
            const bool reuse = getBool(params, "reuse", false);
            const bool restart = getBool(params, "restart", false);
            const bool detach = getBool(params, "detach", false);
            co_return co_await state->scheduler.runBlocking(
                [state, workspaceId, title, cwd, cols, rows, cmd, spawnPty, customId, slot, reuse, restart, detach]() {
                    return state->createOrMatch(
                        workspaceId, title, cwd, cols, rows, cmd, spawnPty, customId, slot, reuse, restart, detach);
                });
        });

    server.registerBuiltinRpcHandler(
        "terminal.split",
        [state](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string parentId = getString(params, "sessionId");
            const std::string direction = getString(params, "direction");
            if (direction != "vertical" && direction != "horizontal") {
                co_return BuiltinRpcResult::error(
                    "ERR_INVALID_ARGUMENT", "direction must be 'vertical' or 'horizontal'");
            }
            const auto parent = state->sessions.getSession(parentId);
            if (!parent.has_value() || parent->kind != SessionKind::Terminal) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal session not found");
            }
            const TerminalMeta parentMeta = state->metaFor(parentId);
            const std::string title = getString(params, "title");
            const std::string cmd = getString(params, "command");
            const std::string slot = getString(params, "slot");
            const bool reuse = getBool(params, "reuse", false);
            const bool restart = getBool(params, "restart", false);
            co_return co_await state->scheduler.runBlocking(
                [state, parent, parentMeta, title, cmd, slot, reuse, restart]() {
                    return state->createOrMatch(
                        parentMeta.workspaceId, title, parent->cwd, parent->cols, parent->rows,
                        cmd, /*spawnPty=*/true, /*customId=*/{}, slot, reuse, restart, parentMeta.detach);
                });
        });

    server.registerBuiltinRpcHandler(
        "terminal.list",
        [state](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string requestedWs = getString(params, "workspace");
            const bool includeVisual = getBool(params, "includeVisualLayouts", false);
            std::string activeWs;
            std::string filterWs;
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                activeWs = state->activeWorkspaceId.empty() ? std::string("default") : state->activeWorkspaceId;
                if (!requestedWs.empty()) {
                    filterWs = state->resolveWorkspaceLocked(requestedWs);
                }
            }

            JsonValue terminals = JsonValue::array();
            JsonValue sessionsArr = JsonValue::array();
            std::set<std::string> workspaceIds;
            workspaceIds.insert(activeWs);
            for (const auto &s : state->sessions.listSessions()) {
                if (s.kind != SessionKind::Terminal) continue;
                const TerminalMeta meta = state->metaFor(s.id);
                workspaceIds.insert(meta.workspaceId);
                if (!filterWs.empty() && meta.workspaceId != filterWs) continue;
                JsonValue rec = state->recordToJson(s);
                terminals.append(rec);
                sessionsArr.append(std::move(rec));
            }
            JsonValue workspaces = JsonValue::array();
            for (const auto &ws : workspaceIds) {
                workspaces.append(JsonValue::object({
                    {"id", ws},
                    {"name", ws},
                    {"active", ws == activeWs},
                }));
            }
            JsonValue result = JsonValue::object({
                {"terminals", std::move(terminals)},
                {"sessions", std::move(sessionsArr)},
                {"workspaces", std::move(workspaces)},
            });
            if (includeVisual) {
                result["visualLayouts"] = JsonValue::array();
            }
            co_return okResult(std::move(result));
        });

    server.registerBuiltinRpcHandler(
        "terminal.show",
        [state](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string sessionId = getString(params, "sessionId");
            const auto rec = state->sessions.getSession(sessionId);
            if (!rec.has_value() || rec->kind != SessionKind::Terminal) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal session not found");
            }
            JsonValue result = state->recordToJson(*rec);
            const auto lines = splitLines(stripAnsi(state->sessions.terminalReplaySnapshot(rec->streamId)));
            JsonValue tail = JsonValue::array();
            const std::size_t start = (lines.size() > kShowTailLines) ? (lines.size() - kShowTailLines) : 0;
            for (std::size_t i = start; i < lines.size(); ++i) {
                tail.append(lines[i]);
            }
            result["tail"] = std::move(tail);
            co_return okResult(std::move(result));
        });

    server.registerBuiltinRpcHandler(
        "terminal.read",
        [state](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string sessionId = state->resolveSessionId(getString(params, "sessionId"));
            const auto rec = state->sessions.getSession(sessionId);
            if (!rec.has_value() || rec->kind != SessionKind::Terminal) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal session not found");
            }
            const bool hasCursor = params.contains("cursor");
            const std::uint64_t cursor = getUInt64(params, "cursor", 0);
            const std::uint32_t limit = getUInt32(params, "limit", 0);
            const bool screen = getBool(params, "screen", false);

            const auto lines = splitLines(stripAnsi(state->sessions.terminalReplaySnapshot(rec->streamId)));
            JsonValue result = buildReadTail(lines, hasCursor, cursor, limit, screen);
            result["sessionId"] = rec->id;
            result["status"] = rec->status;
            co_return okResult(std::move(result));
        });

    server.registerBuiltinRpcHandler(
        "terminal.send",
        [state](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string sessionId = state->resolveSessionId(getString(params, "sessionId"));
            const auto rec = state->sessions.getSession(sessionId);
            if (!rec.has_value() || rec->kind != SessionKind::Terminal) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal session not found");
            }
            std::string payload = getString(params, "text");
            if (getBool(params, "enter", false)) {
                payload.push_back('\r');
            }
            const std::uint64_t waitSubmitMs = getUInt64(params, "waitSubmitMs", 0);
            const std::size_t beforeSize = state->sessions.terminalReplaySnapshot(rec->streamId).size();
            const std::size_t written = payload.empty()
                                            ? 0
                                            : state->sessions.writeTerminalInput(
                                                  rec->streamId,
                                                  reinterpret_cast<const std::uint8_t *>(payload.data()),
                                                  payload.size());
            const bool accepted = (written == payload.size());
            bool submitObserved = false;
            if (accepted && waitSubmitMs > 0) {
                const auto deadline = std::chrono::steady_clock::now() +
                                      std::chrono::milliseconds(waitSubmitMs);
                while (std::chrono::steady_clock::now() < deadline) {
                    co_await sleepMs(state->scheduler.ioContext(), kPollIntervalMs);
                    if (state->sessions.terminalReplaySnapshot(rec->streamId).size() > beforeSize) {
                        submitObserved = true;
                        break;
                    }
                    const auto cur = state->sessions.getSession(sessionId);
                    if (!cur.has_value() || isTerminalExitedStatus(cur->status)) {
                        submitObserved = true;
                        break;
                    }
                }
            }
            co_return okResult(JsonValue::object({
                {"sessionId", rec->id},
                {"accepted", accepted},
                {"submitObserved", submitObserved},
            }));
        });

    server.registerBuiltinRpcHandler(
        "terminal.wait",
        [state](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string condition = getString(params, "for");
            if (condition != "exit" && condition != "tui-idle") {
                co_return BuiltinRpcResult::error(
                    "ERR_INVALID_ARGUMENT", "for must be 'exit' or 'tui-idle'");
            }
            const std::uint64_t timeoutMs = getUInt64(params, "timeoutMs", 0);
            if (timeoutMs == 0) {
                co_return BuiltinRpcResult::error(
                    "ERR_INVALID_ARGUMENT", "timeoutMs must be positive");
            }
            const std::string sessionId = state->resolveSessionId(getString(params, "sessionId"));
            const auto initial = state->sessions.getSession(sessionId);
            if (!initial.has_value() || initial->kind != SessionKind::Terminal) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal session not found");
            }

            const auto start = std::chrono::steady_clock::now();
            const auto deadline = start + std::chrono::milliseconds(timeoutMs);
            auto lastChange = start;
            std::vector<std::uint8_t> lastSnap = state->sessions.terminalReplaySnapshot(initial->streamId);

            std::string wakeReason = "timeout";
            bool timedOut = true;
            SessionRecord latest = *initial;

            while (true) {
                if (auto cur = state->sessions.getSession(sessionId)) {
                    latest = *cur;
                }
                if (isTerminalExitedStatus(latest.status)) {
                    wakeReason = "exit";
                    timedOut = false;
                    break;
                }
                const auto now = std::chrono::steady_clock::now();
                if (condition == "tui-idle") {
                    auto snap = state->sessions.terminalReplaySnapshot(latest.streamId);
                    if (snap != lastSnap) {
                        lastSnap = std::move(snap);
                        lastChange = now;
                    } else if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastChange).count() >=
                               kTuiIdleQuietMs) {
                        wakeReason = "tui-idle";
                        timedOut = false;
                        break;
                    }
                }
                if (now >= deadline) {
                    break;
                }
                co_await sleepMs(state->scheduler.ioContext(), kPollIntervalMs);
            }

            JsonValue result = JsonValue::object({
                {"sessionId", latest.id},
                {"status", latest.status},
                {"timedOut", timedOut},
                {"wakeReason", wakeReason},
            });
            if (isTerminalExitedStatus(latest.status)) {
                if (auto code = latestExitCode(state->sessions, latest.id)) {
                    result["exitCode"] = *code;
                }
            }
            co_return okResult(std::move(result));
        });

    server.registerBuiltinRpcHandler(
        "terminal.rename",
        [state](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string sessionId = getString(params, "sessionId");
            const std::string title = getString(params, "title");
            if (sessionId.empty() || title.empty()) {
                co_return BuiltinRpcResult::error(
                    "ERR_INVALID_ARGUMENT", "sessionId and title are required");
            }
            const auto existing = state->sessions.getSession(sessionId);
            if (!existing.has_value() || existing->kind != SessionKind::Terminal) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal session not found");
            }
            if (!state->sessions.renameSession(sessionId, title)) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal session not found");
            }
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                auto &meta = state->metaById[sessionId];
                meta.customTitle = true;
            }
            const auto updated = state->sessions.getSession(sessionId);
            co_return okResult(state->recordToJson(*updated));
        });

    server.registerBuiltinRpcHandler(
        "terminal.switch",
        [state](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string sessionId = getString(params, "sessionId");
            const auto rec = state->sessions.getSession(sessionId);
            if (!rec.has_value() || rec->kind != SessionKind::Terminal) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal session not found");
            }
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                state->activeSessionId = sessionId;
                auto it = state->metaById.find(sessionId);
                if (it != state->metaById.end()) {
                    state->activeWorkspaceId = it->second.workspaceId;
                }
            }
            co_return okResult(JsonValue::object({
                {"sessionId", rec->id},
                {"navigated", false},
            }));
        });

    server.registerBuiltinRpcHandler(
        "terminal.close",
        [state](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string sessionId = getString(params, "sessionId");
            const bool closeAll = getBool(params, "all", false);
            if (!sessionId.empty()) {
                const auto rec = state->sessions.getSession(sessionId);
                if (!rec.has_value() || rec->kind != SessionKind::Terminal) {
                    co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal session not found");
                }
                co_return co_await state->scheduler.runBlocking([state, sessionId]() -> BuiltinRpcResult {
                    if (!state->sessions.stopSession(sessionId)) {
                        return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal session not found");
                    }
                    return okResult(JsonValue::object({
                        {"closed", JsonValue::arrayFrom(std::vector<std::string>{sessionId})},
                        {"closedCount", 1},
                    }));
                });
            }
            if (!closeAll) {
                co_return BuiltinRpcResult::error(
                    "ERR_INVALID_ARGUMENT", "sessionId or {workspace, all: true} is required");
            }
            std::string targetWs;
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                targetWs = state->resolveWorkspaceLocked(getString(params, "workspace", "active"));
            }
            std::vector<std::string> targets;
            for (const auto &s : state->sessions.listSessions()) {
                if (s.kind != SessionKind::Terminal) continue;
                const TerminalMeta meta = state->metaFor(s.id);
                if (meta.workspaceId == targetWs) {
                    targets.push_back(s.id);
                }
            }
            co_return co_await state->scheduler.runBlocking([state, targets]() -> BuiltinRpcResult {
                std::vector<std::string> closed;
                for (const auto &id : targets) {
                    if (state->sessions.stopSession(id)) {
                        closed.push_back(id);
                    }
                }
                return okResult(JsonValue::object({
                    {"closed", JsonValue::arrayFrom(closed)},
                    {"closedCount", static_cast<int>(closed.size())},
                }));
            });
        });
}

} // namespace castor::runtime
