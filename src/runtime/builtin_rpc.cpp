#include "runtime/builtin_rpc.h"

#include "core/protocol/protocol_v2.h"
#include "platform/process/process_info.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

namespace castor::runtime {

using castor::json::JsonValue;

namespace {

using rpc_json::getBool;
using rpc_json::getInt;
using rpc_json::getString;
using rpc_json::getUInt32;
using rpc_json::getUInt64;

BuiltinRpcResult okResult(JsonValue body, bool triggerStop = false)
{
    return BuiltinRpcResult{std::move(body), {}, {}, triggerStop};
}

} // namespace

void registerBuiltinRpc(IpcServer &server, BuiltinRpcContext ctx)
{
    auto shared = std::make_shared<BuiltinRpcContext>(std::move(ctx));

    server.registerBuiltinRpcHandler(
        "runtime.ping",
        [shared](const JsonValue & /*params*/) -> asio::awaitable<BuiltinRpcResult> {
            co_return okResult(JsonValue::object({
                {"ok", true},
                {"pong", true},
                {"uptimeMs", shared->uptimeMs()},
                {"pid", castor::platform::currentPid()},
                {"instance", shared->instanceName},
            }));
        },
        /*allowScoped=*/true);

    server.registerBuiltinRpcHandler(
        "runtime.status",
        [shared](const JsonValue & /*params*/) -> asio::awaitable<BuiltinRpcResult> {
            co_return okResult(JsonValue::object({
                {"ok", true},
                {"version", castor::protocol::kProtocolVersion},
                {"instance", shared->instanceName},
                {"pid", castor::platform::currentPid()},
                {"endpoint", shared->endpoint},
                {"uptimeMs", shared->uptimeMs()},
                {"sessionCount", shared->sessions.sessionCount()},
                {"connectionCount", shared->connectionCount()},
            }));
        });

    server.registerBuiltinRpcHandler(
        "runtime.stop",
        [](const JsonValue & /*params*/) -> asio::awaitable<BuiltinRpcResult> {
            co_return okResult(JsonValue::object({{"ok", true}, {"stopping", true}}), /*triggerStop=*/true);
        });

    server.registerBuiltinRpcHandler(
        "session.create",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string title = getString(params, "title", "Chat");
            const std::string projectPath = getString(params, "projectPath");
            const std::string cwd = getString(params, "cwd");
            const std::string vendor = getString(params, "vendor", "openai");
            const std::string customId = getString(params, "id");
            co_return co_await shared->scheduler.runBlocking(
                [shared, title, projectPath, cwd, vendor, customId]() -> BuiltinRpcResult {
                    const SessionRecord rec = shared->sessions.createChatSession(
                        title, projectPath, cwd, vendor, customId);
                    return okResult(rec.toJson());
                });
        });

    server.registerBuiltinRpcHandler(
        "session.list",
        [shared](const JsonValue & /*params*/) -> asio::awaitable<BuiltinRpcResult> {
            JsonValue list = JsonValue::array();
            for (const auto &s : shared->sessions.listSessions()) {
                list.append(s.toJson());
            }
            co_return okResult(JsonValue::object({{"sessions", std::move(list)}}));
        });

    server.registerBuiltinRpcHandler(
        "session.get",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string sessionId = getString(params, "sessionId");
            const auto rec = shared->sessions.getSession(sessionId);
            if (!rec.has_value()) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Session not found");
            }
            co_return okResult(rec->toJson());
        });

    server.registerBuiltinRpcHandler(
        "session.send",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string sessionId = getString(params, "sessionId");
            const std::string eventType = getString(params, "type", "user.message");
            JsonValue payload = (params.contains("payload") && params["payload"].isObject())
                                         ? params["payload"]
                                         : JsonValue::object();
            if (params.contains("text") && !payload.contains("text")) {
                payload["text"] = params["text"];
            }
            const std::uint64_t seq =
                shared->sessions.appendEvent(sessionId, eventType, std::move(payload));
            if (seq == 0) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Session not found");
            }
            co_return okResult(JsonValue::object({{"ok", true}, {"sessionId", sessionId}, {"seq", seq}}));
        });

    server.registerBuiltinRpcHandler(
        "session.stop",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string sessionId = getString(params, "sessionId");
            co_return co_await shared->scheduler.runBlocking(
                [shared, sessionId]() -> BuiltinRpcResult {
                    if (!shared->sessions.stopSession(sessionId)) {
                        return BuiltinRpcResult::error("ERR_NOT_FOUND", "Session not found");
                    }
                    return okResult(JsonValue::object({{"ok", true}, {"sessionId", sessionId}}));
                });
        });

    server.registerBuiltinRpcHandler(
        "session.kill",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string sessionId = getString(params, "sessionId");
            co_return co_await shared->scheduler.runBlocking(
                [shared, sessionId]() -> BuiltinRpcResult {
                    if (!shared->sessions.killSession(sessionId)) {
                        return BuiltinRpcResult::error("ERR_NOT_FOUND", "Session not found");
                    }
                    return okResult(JsonValue::object({{"ok", true}, {"sessionId", sessionId}}));
                });
        });

    server.registerBuiltinRpcHandler(
        "terminal.create",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string title = getString(params, "title", "Terminal");
            const std::string cwd = getString(params, "cwd");
            const int cols = getInt(params, "cols", 120);
            const int rows = getInt(params, "rows", 30);
            const std::string cmd = getString(params, "command");
            const bool spawnPty = getBool(params, "spawnPty", true);
            const std::string customId = getString(params, "id");
            co_return co_await shared->scheduler.runBlocking(
                [shared, title, cwd, cols, rows, cmd, spawnPty, customId]() -> BuiltinRpcResult {
                    std::string err;
                    const SessionRecord rec = shared->sessions.createTerminalSession(
                        title, cwd, cols, rows, cmd, spawnPty, err, customId);
                    if (!err.empty() || rec.id.empty()) {
                        return BuiltinRpcResult::error(
                            "ERR_TERMINAL_SPAWN",
                            err.empty() ? "Failed to start terminal" : std::move(err));
                    }
                    return okResult(rec.toJson());
                });
        });

    server.registerBuiltinRpcHandler(
        "terminal.resize",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            std::uint32_t streamId = getUInt32(params, "streamId", 0u);
            if (streamId == 0) {
                const std::string sessionId = getString(params, "sessionId");
                if (auto sid = shared->sessions.streamIdForSession(sessionId)) {
                    streamId = *sid;
                }
            }
            const int cols = getInt(params, "cols", 120);
            const int rows = getInt(params, "rows", 30);
            if (streamId == 0 || !shared->sessions.resizeTerminal(streamId, cols, rows)) {
                co_return BuiltinRpcResult::error("ERR_NOT_FOUND", "Terminal stream not found");
            }
            co_return okResult(JsonValue::object({{"ok", true}, {"streamId", streamId}, {"cols", cols}, {"rows", rows}}));
        });

    server.registerBuiltinRpcHandler(
        "git.status",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string repoPath = getString(params, "repoPath");
            co_return co_await shared->scheduler.runBlocking(
                [shared, repoPath]() -> BuiltinRpcResult {
                    const auto st = shared->git.status(repoPath);
                    if (!st.ok) return BuiltinRpcResult::error("ERR_GIT", st.error);
                    const auto br = shared->git.currentBranch(repoPath);
                    JsonValue entries = JsonValue::array();
                    for (const auto &e : st.value) entries.append(e.toJson());
                    return okResult(JsonValue::object({
                        {"branch", br.ok ? br.value : std::string()},
                        {"entries", std::move(entries)},
                    }));
                });
        });

    server.registerBuiltinRpcHandler(
        "git.diff",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string repoPath = getString(params, "repoPath");
            const bool staged = getBool(params, "staged", false);
            const std::string filter = getString(params, "path");
            co_return co_await shared->scheduler.runBlocking(
                [shared, repoPath, staged, filter]() -> BuiltinRpcResult {
                    const auto d = shared->git.diff(repoPath, staged, filter);
                    if (!d.ok) return BuiltinRpcResult::error("ERR_GIT", d.error);
                    return okResult(JsonValue::object({{"patch", d.value}, {"staged", staged}}));
                });
        });

    server.registerBuiltinRpcHandler(
        "git.log",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string repoPath = getString(params, "repoPath");
            const std::size_t maxCount = static_cast<std::size_t>(
                std::min<std::uint64_t>(getUInt64(params, "maxCount", 30), 1000));
            co_return co_await shared->scheduler.runBlocking(
                [shared, repoPath, maxCount]() -> BuiltinRpcResult {
                    const auto l = shared->git.log(repoPath, maxCount);
                    if (!l.ok) return BuiltinRpcResult::error("ERR_GIT", l.error);
                    JsonValue commits = JsonValue::array();
                    for (const auto &c : l.value) commits.append(c.toJson());
                    return okResult(JsonValue::object({{"commits", std::move(commits)}}));
                });
        });

    server.registerBuiltinRpcHandler(
        "git.branches",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string repoPath = getString(params, "repoPath");
            const bool includeRemote = getBool(params, "includeRemote", true);
            co_return co_await shared->scheduler.runBlocking(
                [shared, repoPath, includeRemote]() -> BuiltinRpcResult {
                    const auto b = shared->git.branches(repoPath, includeRemote);
                    if (!b.ok) return BuiltinRpcResult::error("ERR_GIT", b.error);
                    JsonValue list = JsonValue::array();
                    for (const auto &item : b.value) list.append(item.toJson());
                    return okResult(JsonValue::object({{"branches", std::move(list)}}));
                });
        });

    server.registerBuiltinRpcHandler(
        "git.worktrees",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string repoPath = getString(params, "repoPath");
            const std::string action = getString(params, "action", "list");
            const std::string name = getString(params, "name");
            const std::string wtPath = getString(params, "path");
            const std::string branch = getString(params, "branch");
            const bool force = getBool(params, "force", false);
            co_return co_await shared->scheduler.runBlocking(
                [shared, repoPath, action, name, wtPath, branch, force]() -> BuiltinRpcResult {
                    if (action == "add") {
                        const auto res = shared->git.addWorktree(repoPath, name, wtPath, branch);
                        if (!res.ok) return BuiltinRpcResult::error("ERR_GIT", res.error);
                        return okResult(JsonValue::object({{"ok", true}, {"path", res.value}}));
                    }
                    if (action == "remove") {
                        const auto res = shared->git.removeWorktree(repoPath, name, force);
                        if (!res.ok) return BuiltinRpcResult::error("ERR_GIT", res.error);
                        return okResult(JsonValue::object({{"ok", true}}));
                    }
                    const auto res = shared->git.worktrees(repoPath);
                    if (!res.ok) return BuiltinRpcResult::error("ERR_GIT", res.error);
                    JsonValue list = JsonValue::array();
                    for (const auto &wt : res.value) list.append(wt.toJson());
                    return okResult(JsonValue::object({{"worktrees", std::move(list)}}));
                });
        });

    server.registerBuiltinRpcHandler(
        "git.stage",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string repoPath = getString(params, "repoPath");
            const std::string path = getString(params, "path");
            co_return co_await shared->scheduler.runBlocking(
                [shared, repoPath, path]() -> BuiltinRpcResult {
                    const auto res = shared->git.stageFile(repoPath, path);
                    if (!res.ok) return BuiltinRpcResult::error("ERR_GIT", res.error);
                    return okResult(JsonValue::object({{"ok", true}, {"path", path}}));
                });
        });

    server.registerBuiltinRpcHandler(
        "git.unstage",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string repoPath = getString(params, "repoPath");
            const std::string path = getString(params, "path");
            co_return co_await shared->scheduler.runBlocking(
                [shared, repoPath, path]() -> BuiltinRpcResult {
                    const auto res = shared->git.unstageFile(repoPath, path);
                    if (!res.ok) return BuiltinRpcResult::error("ERR_GIT", res.error);
                    return okResult(JsonValue::object({{"ok", true}, {"path", path}}));
                });
        });

    server.registerBuiltinRpcHandler(
        "git.commit",
        [shared](const JsonValue &params) -> asio::awaitable<BuiltinRpcResult> {
            const std::string repoPath = getString(params, "repoPath");
            const std::string msg = getString(params, "message");
            const std::string authorName = getString(params, "authorName");
            const std::string authorEmail = getString(params, "authorEmail");
            co_return co_await shared->scheduler.runBlocking(
                [shared, repoPath, msg, authorName, authorEmail]() -> BuiltinRpcResult {
                    const auto res = shared->git.commit(repoPath, msg, authorName, authorEmail);
                    if (!res.ok) return BuiltinRpcResult::error("ERR_GIT", res.error);
                    return okResult(JsonValue::object({{"ok", true}, {"oid", res.value}}));
                });
        });
}

} // namespace castor::runtime
