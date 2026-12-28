// Compact JSON DOM + strict RFC 8259 parser. All input is treated as untrusted.
#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace cbr2 {

namespace detail { struct JsonParser; }

class Json
{
public:
    enum class Type { Null, Bool, Number, String, Array, Object };
    using Array  = std::vector<Json>;
    using Member = std::pair<std::string, Json>;
    using Object = std::vector<Member>;

    Json() = default;
    Json (bool b) : v (b) {}
    Json (double d) : v (d) {}
    Json (int i) : v ((double) i) {}
    Json (const char* s) { if (s != nullptr) v = std::string (s); }
    Json (std::string s) : v (std::move (s)) {}

    static Json array();
    static Json object();

    Type type() const { return (Type) v.index(); }
    bool isNull() const   { return type() == Type::Null; }
    bool isBool() const   { return type() == Type::Bool; }
    bool isNumber() const { return type() == Type::Number; }
    bool isString() const { return type() == Type::String; }
    bool isArray() const  { return type() == Type::Array; }
    bool isObject() const { return type() == Type::Object; }

    bool asBool (bool fallback = false) const;
    double asNumber (double fallback = 0) const;        ///< fallback if not a number
    int asInt (int fallback = 0) const;                 ///< rounded + clamped to int range; fallback if not a finite number
    const std::string& asString() const;                ///< empty if not a string
    std::string asString (const std::string& fallback) const;

    // arrays
    size_t size() const;                                ///< elements (array) or members (object), else 0
    const Json& operator[] (size_t index) const;        ///< Null if out of range / not an array
    void push (Json value);                             ///< turns a non-array into an array first

    // objects (insertion-ordered)
    bool has (const std::string& key) const;
    const Json& operator[] (const std::string& key) const;   ///< Null if missing / not an object
    Json& set (const std::string& key, Json value);          ///< replaces an existing key; returns *this
    const Object& items() const;                              ///< empty if not an object

    /// Untrusted number: missing / wrong type / NaN / Inf -> fallback, otherwise clamped to [lo, hi].
    double number (const std::string& key, double fallback, double lo, double hi) const;

    /// Deterministic serialisation. indent <= 0 -> compact. Non-finite numbers are written as null,
    /// invalid UTF-8 in strings is replaced by U+FFFD, so the output is always valid JSON.
    std::string dump (int indent = 2) const;

private:
    friend struct detail::JsonParser;
    void dumpTo (std::string& out, int indent, int level) const;
    std::variant<std::monostate, bool, double, std::string, Array, Object> v;
};

struct JsonLimits
{
    size_t maxBytes = 8u << 20;
    int    maxDepth = 64;            ///< nesting of arrays/objects (hard-capped at 1000)
    size_t maxNodes = 1u << 20;
    size_t maxStringBytes = 4u << 20;
};

/// Strict RFC 8259 parser (UTF-8 validated, \uXXXX incl. surrogate pairs, no trailing commas, no comments).
/// A leading UTF-8 BOM is skipped. Duplicate keys: the last one wins. Numbers beyond the double range are
/// clamped to +-DBL_MAX. Returns false and fills *error (with byte offset) on failure; never throws.
bool parseJson (std::string_view text, Json& out, std::string* error = nullptr, const JsonLimits& limits = {});

} // namespace cbr2
