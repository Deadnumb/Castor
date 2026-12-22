#include "core/json/session_domain_docs.h"

#include <glaze/glaze.hpp>

#include <string>
#include <string_view>

namespace castor::session_domain {

namespace {

constexpr glz::opts kWriteCompactOpts{
    .skip_null_members = true,
    .prettify = false,
};

constexpr glz::opts kReadLenientOpts{
    .null_terminated = false,
    .error_on_unknown_keys = false,
};

template <typename T>
std::string encodeCompact(const T &doc)
{
    std::string buffer;
    if (glz::write<kWriteCompactOpts>(doc, buffer)) {
        return {};
    }
    return buffer;
}

template <typename T>
bool decodeLenient(std::string_view json, T &out)
{
    out = T{};
    return !glz::read<kReadLenientOpts>(out, json);
}

} // namespace

std::string ProviderHandleDoc::resumeToken() const
{
    if (!nativeId.empty()) {
        return nativeId;
    }
    if (!sessionId.empty()) {
        return sessionId;
    }
    return threadId;
}

std::string encodeSessionRecordJson(const SessionRecordDoc &doc)
{
    return encodeCompact(doc);
}

bool decodeSessionRecordJson(std::string_view json, SessionRecordDoc &out)
{
    return decodeLenient(json, out);
}

std::string encodeJournalItemPayloadJson(const JournalItemDoc &doc)
{
    return encodeCompact(doc);
}

bool decodeJournalItemPayloadJson(std::string_view json, JournalItemDoc &out)
{
    return decodeLenient(json, out);
}

std::string encodeProviderHandleChainJson(const std::vector<ProviderHandleDoc> &chain)
{
    return encodeCompact(chain);
}

bool decodeProviderHandleChainJson(std::string_view json, std::vector<ProviderHandleDoc> &out)
{
    return decodeLenient(json, out);
}

} // namespace castor::session_domain
