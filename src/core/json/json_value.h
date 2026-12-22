#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace castor::json {

// Dynamic JSON value for schema-less payloads (JSON-RPC envelopes, manifests, event payloads).
//
// Contract:
// - Integers and floating-point numbers are distinct kinds: integral C++ values are stored as
//   std::int64_t and always serialize without a fractional part ("1", never "1.0").
// - Object members are kept in lexicographic key order, so dumps are deterministic.
// - Read accessors never throw: a missing member, an out-of-range index, or a value of another
//   kind yields the caller-supplied default (or a shared null / empty container).
// - Parsing and serialization live in json_value.cpp (glaze); this header has no glaze dependency.
class JsonValue {
public:
    // Enumerator order matches the Storage alternative order.
    enum class Type : std::uint8_t { Null, Int, Double, String, Bool, Array, Object };

    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue, std::less<>>;
    using Storage = std::variant<std::nullptr_t, std::int64_t, double, std::string, bool, Array, Object>;

    JsonValue() noexcept = default;
    JsonValue(std::nullptr_t) noexcept {}
    JsonValue(bool v) noexcept : m_data(v) {}
    template <class T>
        requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
    JsonValue(T v) noexcept
    {
        if constexpr (std::is_unsigned_v<T>) {
            if (static_cast<std::uint64_t>(v) > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                m_data = static_cast<double>(v);
                return;
            }
        }
        m_data = static_cast<std::int64_t>(v);
    }
    JsonValue(double v) noexcept : m_data(v) {}
    JsonValue(float v) noexcept : m_data(static_cast<double>(v)) {}
    JsonValue(const char *v) : m_data(std::string(v ? v : "")) {}
    JsonValue(std::string v) noexcept : m_data(std::move(v)) {}
    JsonValue(std::string_view v) : m_data(std::string(v)) {}
    JsonValue(Array v) noexcept : m_data(std::move(v)) {}
    JsonValue(Object v) noexcept : m_data(std::move(v)) {}
    // A bare braced list cannot say whether it means an array or an object (and nested pairs of
    // strings would otherwise bind to std::string's iterator-pair constructor); spell it with
    // array() or object() instead.
    JsonValue(std::initializer_list<JsonValue>) = delete;

    static JsonValue array() { return JsonValue(Array{}); }
    static JsonValue array(std::initializer_list<JsonValue> items) { return JsonValue(Array(items)); }
    // Builds an array from any range whose elements convert to JsonValue (e.g. std::vector<std::string>).
    template <class Range>
    static JsonValue arrayFrom(const Range &items)
    {
        Array out;
        for (const auto &item : items) out.emplace_back(item);
        return JsonValue(std::move(out));
    }
    static JsonValue object() { return JsonValue(Object{}); }
    static JsonValue object(std::initializer_list<std::pair<std::string_view, JsonValue>> members);

    Type type() const noexcept { return static_cast<Type>(m_data.index()); }
    bool isNull() const noexcept { return type() == Type::Null; }
    bool isBool() const noexcept { return type() == Type::Bool; }
    bool isInt() const noexcept { return type() == Type::Int; }
    bool isDouble() const noexcept { return type() == Type::Double; }
    bool isNumber() const noexcept { return isInt() || isDouble(); }
    bool isString() const noexcept { return type() == Type::String; }
    bool isArray() const noexcept { return type() == Type::Array; }
    bool isObject() const noexcept { return type() == Type::Object; }

    // Scalar reads. Integer reads accept doubles only when they hold an exact in-range integer.
    bool asBool(bool def = false) const noexcept;
    std::int64_t asInt64(std::int64_t def = 0) const noexcept;
    std::uint64_t asUInt64(std::uint64_t def = 0) const noexcept;
    int asInt(int def = 0) const noexcept;
    double asDouble(double def = 0.0) const noexcept;
    std::string asString(std::string_view def = {}) const;
    // Borrowed view of a string value; empty for any other kind.
    std::string_view stringView() const noexcept;

    // Container reads return a shared empty container for any other kind.
    const Array &asArray() const noexcept;
    const Object &asObject() const noexcept;
    // Container writes replace any other kind with an empty container first.
    Array &mutableArray();
    Object &mutableObject();

    // Object member access.
    bool contains(std::string_view key) const noexcept { return find(key) != nullptr; }
    const JsonValue *find(std::string_view key) const noexcept;
    JsonValue *find(std::string_view key) noexcept;
    const JsonValue &operator[](std::string_view key) const noexcept;
    JsonValue &operator[](std::string_view key);
    bool erase(std::string_view key);

    std::string getString(std::string_view key, std::string_view def = {}) const;
    bool getBool(std::string_view key, bool def = false) const noexcept;
    std::int64_t getInt64(std::string_view key, std::int64_t def = 0) const noexcept;
    std::uint64_t getUInt64(std::string_view key, std::uint64_t def = 0) const noexcept;
    int getInt(std::string_view key, int def = 0) const noexcept;
    double getDouble(std::string_view key, double def = 0.0) const noexcept;

    // Array element access. The mutable overload grows the array with nulls as needed.
    const JsonValue &operator[](std::size_t index) const noexcept;
    JsonValue &operator[](std::size_t index);
    void append(JsonValue value);

    // Element count of an array or member count of an object; 0 for every other kind.
    std::size_t size() const noexcept;
    bool empty() const noexcept { return size() == 0; }

    // Serializes to JSON text; pretty output uses 2-space indentation.
    std::string dump(bool pretty = false) const;

    // Raw storage for codec implementations.
    Storage &storage() noexcept { return m_data; }
    const Storage &storage() const noexcept { return m_data; }

    // Deep equality; an Int and a Double compare equal when numerically equal.
    friend bool operator==(const JsonValue &a, const JsonValue &b) noexcept { return a.equals(b); }

private:
    bool equals(const JsonValue &other) const noexcept;

    Storage m_data;
};

struct JsonParseResult {
    JsonValue value;
    std::string error;
    bool ok = false;

    explicit operator bool() const noexcept { return ok; }
};

// Parses one complete JSON document (or JSONC when allowComments is true). Never throws; on
// failure ok is false, value is null, and error carries a human-readable message with position.
JsonParseResult parseJson(std::string_view text, bool allowComments = false);

std::string dumpJson(const JsonValue &value, bool pretty = false);

} // namespace castor::json
