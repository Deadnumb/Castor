#pragma once

#include "core/git/libgit2_service.h"
#include "runtime/ipc_server.h"
#include "runtime/scheduler.h"
#include "runtime/session_registry.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <limits>
#include <string>

namespace castor::runtime {

namespace rpc_json {

inline std::string getString(const nlohmann::json &obj, const char *key, const std::string &def = {})
{
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return def;
    return it->get<std::string>();
}

inline bool getBool(const nlohmann::json &obj, const char *key, bool def = false)
{
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_boolean()) return def;
    return it->get<bool>();
}

inline std::uint64_t getUInt64(const nlohmann::json &obj, const char *key, std::uint64_t def = 0)
{
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end()) return def;
    if (it->is_number_unsigned()) return it->get<std::uint64_t>();
    if (it->is_number_integer()) {
        const auto v = it->get<std::int64_t>();
        return v >= 0 ? static_cast<std::uint64_t>(v) : def;
    }
    return def;
}

inline std::uint32_t getUInt32(const nlohmann::json &obj, const char *key, std::uint32_t def = 0)
{
    const std::uint64_t v = getUInt64(obj, key, static_cast<std::uint64_t>(def));
    if (v > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
        return def;
    }
    return static_cast<std::uint32_t>(v);
}

inline int getInt(const nlohmann::json &obj, const char *key, int def = 0)
{
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end()) return def;
    if (it->is_number_integer()) {
        const auto v = it->get<std::int64_t>();
        if (v < std::numeric_limits<int>::min() || v > std::numeric_limits<int>::max()) {
            return def;
        }
        return static_cast<int>(v);
    }
    if (it->is_number_unsigned()) {
        const auto v = it->get<std::uint64_t>();
        if (v > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
            return def;
        }
        return static_cast<int>(v);
    }
    return def;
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

} // namespace castor::runtime
