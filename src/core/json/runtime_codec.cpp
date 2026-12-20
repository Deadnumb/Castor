#include "core/json/runtime_docs.h"

#include <glaze/glaze.hpp>

#include <string>
#include <string_view>

namespace castor::json {

namespace {

constexpr glz::opts kCompactOpts{
    .skip_null_members = true,
    .prettify = false,
};

constexpr glz::opts kReadOpts{
    .null_terminated = false,
    .error_on_unknown_keys = false,
};

struct RawSessionEventWire {
    std::string sessionId;
    std::uint64_t seq = 0;
    std::string type;
    std::int64_t timestampMs = 0;
    glz::raw_json payload{"{}"};
};

template <typename T>
std::string writeCompact(const T &doc)
{
    std::string buffer;
    if (glz::write<kCompactOpts>(doc, buffer)) {
        return {};
    }
    return buffer;
}

template <typename T>
JsonDecodeResult readLenient(std::string_view input, T &out)
{
    JsonDecodeResult res;
    out = T{};
    const glz::error_ctx ec = glz::read<kReadOpts>(out, input);
    if (ec) {
        res.ok = false;
        res.error = glz::format_error(ec, input);
        return res;
    }
    res.ok = true;
    return res;
}

} // namespace

std::string encodeGitStatusEntry(const GitStatusEntryDoc &doc)
{
    return writeCompact(doc);
}

JsonDecodeResult decodeGitStatusEntry(std::string_view input, GitStatusEntryDoc &out)
{
    return readLenient(input, out);
}

std::string encodeGitStatusList(const std::vector<GitStatusEntryDoc> &items)
{
    return writeCompact(items);
}

JsonDecodeResult decodeGitStatusList(std::string_view input, std::vector<GitStatusEntryDoc> &out)
{
    return readLenient(input, out);
}

std::string encodeGitCommitInfo(const GitCommitInfoDoc &doc)
{
    return writeCompact(doc);
}

JsonDecodeResult decodeGitCommitInfo(std::string_view input, GitCommitInfoDoc &out)
{
    return readLenient(input, out);
}

std::string encodeGitCommitList(const std::vector<GitCommitInfoDoc> &items)
{
    return writeCompact(items);
}

JsonDecodeResult decodeGitCommitList(std::string_view input, std::vector<GitCommitInfoDoc> &out)
{
    return readLenient(input, out);
}

bool encodeGitCommitListTo(const std::vector<GitCommitInfoDoc> &items, std::string &outBuffer)
{
    return !static_cast<bool>(glz::write<kCompactOpts>(items, outBuffer));
}

bool decodeGitCommitListInto(std::string_view input, std::vector<GitCommitInfoDoc> &out)
{
    return !static_cast<bool>(glz::read<kReadOpts>(out, input));
}

bool encodeSessionEventListTo(const std::vector<SessionEventDoc> &items, std::string &outBuffer)
{
    return !static_cast<bool>(glz::write<kCompactOpts>(items, outBuffer));
}

bool decodeSessionEventListInto(std::string_view input, std::vector<SessionEventDoc> &out)
{
    return !static_cast<bool>(glz::read<kReadOpts>(out, input));
}

std::string encodeGitBranchInfo(const GitBranchInfoDoc &doc)
{
    return writeCompact(doc);
}

JsonDecodeResult decodeGitBranchInfo(std::string_view input, GitBranchInfoDoc &out)
{
    return readLenient(input, out);
}

std::string encodeGitWorktreeInfo(const GitWorktreeInfoDoc &doc)
{
    return writeCompact(doc);
}

JsonDecodeResult decodeGitWorktreeInfo(std::string_view input, GitWorktreeInfoDoc &out)
{
    return readLenient(input, out);
}

std::string encodeSessionRecord(const SessionRecordDoc &doc)
{
    return writeCompact(doc);
}

JsonDecodeResult decodeSessionRecord(std::string_view input, SessionRecordDoc &out)
{
    return readLenient(input, out);
}

std::string encodeSessionEventMeta(const SessionEventMetaDoc &doc)
{
    RawSessionEventWire wire;
    wire.sessionId = doc.sessionId;
    wire.seq = doc.seq;
    wire.type = doc.type;
    wire.timestampMs = doc.timestampMs;
    wire.payload.str = doc.payloadJson.empty() ? "{}" : doc.payloadJson;
    return writeCompact(wire);
}

JsonDecodeResult decodeSessionEventMeta(std::string_view input, SessionEventMetaDoc &out)
{
    RawSessionEventWire wire;
    JsonDecodeResult res = readLenient(input, wire);
    if (!res.ok) {
        out = SessionEventMetaDoc{};
        return res;
    }
    out.sessionId = std::move(wire.sessionId);
    out.seq = wire.seq;
    out.type = std::move(wire.type);
    out.timestampMs = wire.timestampMs;
    out.payloadJson = wire.payload.str.empty() ? "{}" : std::move(wire.payload.str);
    return res;
}

std::string encodeTaskRecord(const TaskRecordDoc &doc)
{
    return writeCompact(doc);
}

JsonDecodeResult decodeTaskRecord(std::string_view input, TaskRecordDoc &out)
{
    return readLenient(input, out);
}

} // namespace castor::json

template <>
struct glz::meta<castor::json::RawSessionEventWire> {
    using T = castor::json::RawSessionEventWire;
    static constexpr auto value = glz::object(
        "sessionId", &T::sessionId,
        "seq", &T::seq,
        "type", &T::type,
        "timestampMs", &T::timestampMs,
        "payload", &T::payload
    );
};
