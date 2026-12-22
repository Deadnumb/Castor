#include "core/json/json_value.h"

#include <glaze/glaze.hpp>

#include <cmath>

// Glaze hooks: JsonValue reads and writes exactly like its Storage variant. The alternative
// order (null, int64, double, string, bool, array, object) mirrors glz::generic_i64, so glaze
// picks int64 for integral literals and double for literals with a fraction or exponent.
namespace glz {

template <>
struct from<JSON, castor::json::JsonValue> {
    template <auto Opts>
    static void op(auto &&value, is_context auto &&ctx, auto &&it, auto end)
    {
        parse<JSON>::op<Opts>(value.storage(), ctx, it, end);
    }
};

template <>
struct to<JSON, castor::json::JsonValue> {
    template <auto Opts, class... Args>
    static void op(auto &&value, is_context auto &&ctx, Args &&...args)
    {
        serialize<JSON>::op<Opts>(value.storage(), ctx, std::forward<Args>(args)...);
    }
};

} // namespace glz

namespace castor::json {

namespace {

struct ReadOpts : glz::opts {
    bool validate_trailing_whitespace = true;
};

struct WriteOpts : glz::opts {
    bool escape_control_characters = true;
    std::uint8_t indentation_width = 2;
};

constexpr ReadOpts kReadOpts = [] {
    ReadOpts o{};
    o.null_terminated = false;
    return o;
}();

constexpr ReadOpts kReadCommentsOpts = [] {
    ReadOpts o{};
    o.null_terminated = false;
    o.comments = true;
    return o;
}();

constexpr WriteOpts kCompactOpts = [] {
    WriteOpts o{};
    o.skip_null_members = false;
    return o;
}();

constexpr WriteOpts kPrettyOpts = [] {
    WriteOpts o{};
    o.skip_null_members = false;
    o.prettify = true;
    return o;
}();

const JsonValue &nullValue() noexcept
{
    static const JsonValue kNull;
    return kNull;
}

const JsonValue::Array &emptyArray() noexcept
{
    static const JsonValue::Array kEmpty;
    return kEmpty;
}

const JsonValue::Object &emptyObject() noexcept
{
    static const JsonValue::Object kEmpty;
    return kEmpty;
}

// Converts a double to int64 only when it holds an exact integer inside the int64 range.
bool exactInt64(double d, std::int64_t &out) noexcept
{
    if (!std::isfinite(d) || std::trunc(d) != d) return false;
    // 2^63 is exactly representable; the valid range is [-2^63, 2^63).
    constexpr double kLimit = 9223372036854775808.0;
    if (d < -kLimit || d >= kLimit) return false;
    out = static_cast<std::int64_t>(d);
    return true;
}

} // namespace

JsonValue JsonValue::object(std::initializer_list<std::pair<std::string_view, JsonValue>> members)
{
    Object obj;
    for (const auto &[key, value] : members) {
        obj.insert_or_assign(std::string(key), value);
    }
    return JsonValue(std::move(obj));
}

bool JsonValue::asBool(bool def) const noexcept
{
    if (const auto *b = std::get_if<bool>(&m_data)) return *b;
    return def;
}

std::int64_t JsonValue::asInt64(std::int64_t def) const noexcept
{
    if (const auto *i = std::get_if<std::int64_t>(&m_data)) return *i;
    if (const auto *d = std::get_if<double>(&m_data)) {
        std::int64_t out = 0;
        if (exactInt64(*d, out)) return out;
    }
    return def;
}

std::uint64_t JsonValue::asUInt64(std::uint64_t def) const noexcept
{
    if (const auto *i = std::get_if<std::int64_t>(&m_data)) {
        return *i >= 0 ? static_cast<std::uint64_t>(*i) : def;
    }
    if (const auto *d = std::get_if<double>(&m_data)) {
        // Values above int64 range arrive as doubles; accept exact integers up to 2^64.
        constexpr double kLimit = 18446744073709551616.0;
        if (std::isfinite(*d) && *d >= 0.0 && *d < kLimit && std::trunc(*d) == *d) {
            return static_cast<std::uint64_t>(*d);
        }
    }
    return def;
}

int JsonValue::asInt(int def) const noexcept
{
    constexpr std::int64_t kIntMin = static_cast<std::int64_t>(std::numeric_limits<int>::min());
    constexpr std::int64_t kIntMax = static_cast<std::int64_t>(std::numeric_limits<int>::max());
    if (!isNumber()) return def;
    std::int64_t v = 0;
    if (const auto *i = std::get_if<std::int64_t>(&m_data)) {
        v = *i;
    } else if (!exactInt64(std::get<double>(m_data), v)) {
        return def;
    }
    if (v < kIntMin || v > kIntMax) return def;
    return static_cast<int>(v);
}

double JsonValue::asDouble(double def) const noexcept
{
    if (const auto *d = std::get_if<double>(&m_data)) return *d;
    if (const auto *i = std::get_if<std::int64_t>(&m_data)) return static_cast<double>(*i);
    return def;
}

std::string JsonValue::asString(std::string_view def) const
{
    if (const auto *s = std::get_if<std::string>(&m_data)) return *s;
    return std::string(def);
}

std::string_view JsonValue::stringView() const noexcept
{
    if (const auto *s = std::get_if<std::string>(&m_data)) return *s;
    return {};
}

const JsonValue::Array &JsonValue::asArray() const noexcept
{
    if (const auto *a = std::get_if<Array>(&m_data)) return *a;
    return emptyArray();
}

const JsonValue::Object &JsonValue::asObject() const noexcept
{
    if (const auto *o = std::get_if<Object>(&m_data)) return *o;
    return emptyObject();
}

JsonValue::Array &JsonValue::mutableArray()
{
    if (!isArray()) m_data = Array{};
    return std::get<Array>(m_data);
}

JsonValue::Object &JsonValue::mutableObject()
{
    if (!isObject()) m_data = Object{};
    return std::get<Object>(m_data);
}

const JsonValue *JsonValue::find(std::string_view key) const noexcept
{
    const auto *o = std::get_if<Object>(&m_data);
    if (!o) return nullptr;
    const auto it = o->find(key);
    return it == o->end() ? nullptr : &it->second;
}

JsonValue *JsonValue::find(std::string_view key) noexcept
{
    auto *o = std::get_if<Object>(&m_data);
    if (!o) return nullptr;
    const auto it = o->find(key);
    return it == o->end() ? nullptr : &it->second;
}

const JsonValue &JsonValue::operator[](std::string_view key) const noexcept
{
    const JsonValue *v = find(key);
    return v ? *v : nullValue();
}

JsonValue &JsonValue::operator[](std::string_view key)
{
    Object &o = mutableObject();
    auto it = o.find(key);
    if (it == o.end()) {
        it = o.emplace(std::string(key), JsonValue{}).first;
    }
    return it->second;
}

bool JsonValue::erase(std::string_view key)
{
    auto *o = std::get_if<Object>(&m_data);
    if (!o) return false;
    const auto it = o->find(key);
    if (it == o->end()) return false;
    o->erase(it);
    return true;
}

std::string JsonValue::getString(std::string_view key, std::string_view def) const
{
    const JsonValue *v = find(key);
    return v ? v->asString(def) : std::string(def);
}

bool JsonValue::getBool(std::string_view key, bool def) const noexcept
{
    const JsonValue *v = find(key);
    return v ? v->asBool(def) : def;
}

std::int64_t JsonValue::getInt64(std::string_view key, std::int64_t def) const noexcept
{
    const JsonValue *v = find(key);
    return v ? v->asInt64(def) : def;
}

std::uint64_t JsonValue::getUInt64(std::string_view key, std::uint64_t def) const noexcept
{
    const JsonValue *v = find(key);
    return v ? v->asUInt64(def) : def;
}

int JsonValue::getInt(std::string_view key, int def) const noexcept
{
    const JsonValue *v = find(key);
    return v ? v->asInt(def) : def;
}

double JsonValue::getDouble(std::string_view key, double def) const noexcept
{
    const JsonValue *v = find(key);
    return v ? v->asDouble(def) : def;
}

const JsonValue &JsonValue::operator[](std::size_t index) const noexcept
{
    const auto *a = std::get_if<Array>(&m_data);
    if (!a || index >= a->size()) return nullValue();
    return (*a)[index];
}

JsonValue &JsonValue::operator[](std::size_t index)
{
    Array &a = mutableArray();
    if (index >= a.size()) a.resize(index + 1);
    return a[index];
}

void JsonValue::append(JsonValue value)
{
    mutableArray().push_back(std::move(value));
}

std::size_t JsonValue::size() const noexcept
{
    if (const auto *a = std::get_if<Array>(&m_data)) return a->size();
    if (const auto *o = std::get_if<Object>(&m_data)) return o->size();
    return 0;
}

std::string JsonValue::dump(bool pretty) const
{
    return dumpJson(*this, pretty);
}

bool JsonValue::equals(const JsonValue &other) const noexcept
{
    if (isNumber() && other.isNumber()) {
        if (isInt() && other.isInt()) return std::get<std::int64_t>(m_data) == std::get<std::int64_t>(other.m_data);
        return asDouble() == other.asDouble();
    }
    return m_data == other.m_data;
}

JsonParseResult parseJson(std::string_view text, bool allowComments)
{
    JsonParseResult res;
    const glz::error_ctx ec =
        allowComments ? glz::read<kReadCommentsOpts>(res.value, text) : glz::read<kReadOpts>(res.value, text);
    if (ec) {
        res.error = glz::format_error(ec, text);
        res.value = JsonValue{};
        return res;
    }
    res.ok = true;
    return res;
}

std::string dumpJson(const JsonValue &value, bool pretty)
{
    std::string out;
    const auto ec = pretty ? glz::write<kPrettyOpts>(value, out) : glz::write<kCompactOpts>(value, out);
    if (ec) return "null";
    return out;
}

} // namespace castor::json
