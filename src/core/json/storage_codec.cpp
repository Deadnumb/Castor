#include "core/json/storage_docs.h"

#include <glaze/glaze.hpp>
#include <glaze/json/schema.hpp>

#include <string>
#include <string_view>

namespace castor::json {

namespace {

constexpr glz::opts kWriteCompactOpts{
    .skip_null_members = true,
    .prettify = false,
};

constexpr glz::opts kWritePrettyOpts{
    .skip_null_members = true,
    .prettify = true,
};

constexpr glz::opts kReadLenientOpts{
    .null_terminated = false,
    .error_on_unknown_keys = false,
};

template <typename T>
std::string encodeWithOpts(const T &doc, bool pretty)
{
    std::string buffer;
    glz::error_ctx ec{};
    if (pretty) {
        ec = glz::write<kWritePrettyOpts>(doc, buffer);
    } else {
        ec = glz::write<kWriteCompactOpts>(doc, buffer);
    }
    if (ec) {
        return {};
    }
    return buffer;
}

template <typename T>
JsonDecodeResult decodeWithOpts(std::string_view input, T &out)
{
    JsonDecodeResult res;
    out = T{};
    const glz::error_ctx ec = glz::read<kReadLenientOpts>(out, input);
    if (ec) {
        res.ok = false;
        res.error = glz::format_error(ec, input);
        return res;
    }
    res.ok = true;
    return res;
}

template <typename T>
std::string writeSchemaFor(bool pretty)
{
    const auto schema = glz::write_json_schema<T>();
    if (!schema) {
        return {};
    }
    if (!pretty) {
        return *schema;
    }
    std::string prettyOut;
    glz::prettify_json(*schema, prettyOut);
    return prettyOut.empty() ? *schema : prettyOut;
}

} // namespace

std::string encodeProjectsJson(const ProjectRegistryDoc &doc, bool pretty)
{
    return encodeWithOpts(doc, pretty);
}

JsonDecodeResult decodeProjectsJson(std::string_view input, ProjectRegistryDoc &out)
{
    return decodeWithOpts(input, out);
}

std::string encodeWorkspaceLayoutJson(const WorkspaceLayoutDoc &doc, bool pretty)
{
    return encodeWithOpts(doc, pretty);
}

JsonDecodeResult decodeWorkspaceLayoutJson(std::string_view input, WorkspaceLayoutDoc &out)
{
    return decodeWithOpts(input, out);
}

std::string encodeSessionEventJson(const SessionEventDoc &doc, bool pretty)
{
    return encodeWithOpts(doc, pretty);
}

JsonDecodeResult decodeSessionEventJson(std::string_view input, SessionEventDoc &out)
{
    return decodeWithOpts(input, out);
}

std::string encodeTerminalPrefsJson(const TerminalPrefsDoc &doc, bool pretty)
{
    return encodeWithOpts(doc, pretty);
}

JsonDecodeResult decodeTerminalPrefsJson(std::string_view input, TerminalPrefsDoc &out)
{
    return decodeWithOpts(input, out);
}

std::string writeProjectsJsonSchema(bool pretty)
{
    return writeSchemaFor<ProjectRegistryDoc>(pretty);
}

std::string writeWorkspaceLayoutJsonSchema(bool pretty)
{
    return writeSchemaFor<WorkspaceLayoutDoc>(pretty);
}

std::string writeSessionEventJsonSchema(bool pretty)
{
    return writeSchemaFor<SessionEventDoc>(pretty);
}

std::string writeTerminalPrefsJsonSchema(bool pretty)
{
    return writeSchemaFor<TerminalPrefsDoc>(pretty);
}

} // namespace castor::json
