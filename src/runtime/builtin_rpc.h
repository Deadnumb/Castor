#pragma once

#include "core/git/libgit2_service.h"
#include "runtime/ipc_server.h"
#include "runtime/scheduler.h"
#include "runtime/session_registry.h"

#include "core/json/json_value.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace castor::runtime {

class AgentSessionPool;

namespace rpc_json {

// Typed member reads that fall back to def when obj is not an object, the key is missing,
// or the member has another kind (integers must also fit the target range).
inline std::string getString(const castor::json::JsonValue &obj, const char *key, const std::string &def = {})
{
    return obj.getString(key, def);
}

inline bool getBool(const castor::json::JsonValue &obj, const char *key, bool def = false)
{
    return obj.getBool(key, def);
}

inline std::uint64_t getUInt64(const castor::json::JsonValue &obj, const char *key, std::uint64_t def = 0)
{
    return obj.getUInt64(key, def);
}

inline std::uint32_t getUInt32(const castor::json::JsonValue &obj, const char *key, std::uint32_t def = 0)
{
    const std::uint64_t v = getUInt64(obj, key, static_cast<std::uint64_t>(def));
    if (v > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
        return def;
    }
    return static_cast<std::uint32_t>(v);
}

inline int getInt(const castor::json::JsonValue &obj, const char *key, int def = 0)
{
    return obj.getInt(key, def);
}

} // namespace rpc_json

struct BuiltinRpcContext {
    Scheduler &scheduler;
    SessionRegistry &sessions;
    castor::core::Libgit2Service &git;
    std::string instanceName;
    std::string endpoint;
    std::function<std::int64_t()> uptimeMs;
    std::function<std::size_t()> connectionCount;
};

// Registers built-in runtime.*, session.*, terminal.*, and git.* JSON-RPC methods on server.
void registerBuiltinRpc(IpcServer &server, BuiltinRpcContext ctx);

// Registers the headless agent-driver session methods (session.prompt, session.interrupt,
// session.history) backed by the pool, keeping chat turns streaming while no UI is mounted.
void registerAgentSessionRpc(IpcServer &server,
                             AgentSessionPool &agents,
                             Scheduler &scheduler,
                             SessionRegistry &sessions);

// Shared JSON-RPC envelope helpers used by both the generic dispatch loop and
// the connection-bound terminal attach/detach handling.
castor::json::JsonValue formatCustomRpcEnvelope(const castor::json::JsonValue &id,
                                                castor::json::JsonValue res);
castor::json::JsonValue makeRpcErrorEnvelope(const castor::json::JsonValue &id,
                                             const std::string &code,
                                             const std::string &message);
std::string resolveCallerToken(const castor::json::JsonValue &req,
                               const castor::json::JsonValue &params,
                               const std::string &defaultToken,
                               bool isRootToken);

// Resolves a terminal.attach/detach target from sessionId or streamId params.
std::optional<std::pair<std::uint32_t, SessionRecord>> resolveTerminalStream(
    SessionRegistry &sessions, const castor::json::JsonValue &params);

// Builds the terminal.attach result payload (record info only; sink binding is
// deferred so the RPC reply precedes the replay frames on the wire).
BuiltinRpcResult attachTerminalInfo(SessionRegistry &sessions,
                                    const castor::json::JsonValue &params,
                                    std::uint32_t &streamIdOut);

// Unregisters only the calling connection's sink; the remote PTY stays alive.
BuiltinRpcResult detachTerminalConnection(std::uint64_t ownerTag,
                                          SessionRegistry &sessions,
                                          const castor::json::JsonValue &params);

// Wraps raw TerminalOutput frame encoding for a connection-bound sink callback.
SessionRegistry::TerminalOutputCallback makeIpcTerminalSinkCallback(
    std::function<void(std::vector<std::uint8_t>)> enqueueWire);

} // namespace castor::runtime
