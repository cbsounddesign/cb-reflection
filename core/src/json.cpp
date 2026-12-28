#include "cbr2/json.h"

#include <algorithm>
#include <cfloat>
#include <charconv>
#include <climits>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <numeric>

namespace cbr2 {

namespace {

const Json& nullJson() { static const Json n; return n; }
const std::string& emptyString() { static const std::string s; return s; }
const Json::Object& emptyObject() { static const Json::Object o; return o; }

// ---- number <-> text ---------------------------------------------------------------------
double clampHuge (double v)
{
    if (std::isnan (v)) return 0.0;
    if (std::isinf (v)) return v > 0 ? DBL_MAX : -DBL_MAX;
    return v;
}

double strtodPortable (const char* b, const char* e)
{
    std::string tmp (b, e);
    const char* dp = std::localeconv()->decimal_point;
    if (dp != nullptr && dp[0] != '.' && dp[0] != 0)
        for (auto& c : tmp) if (c == '.') c = dp[0];
    return clampHuge (std::strtod (tmp.c_str(), nullptr));
}

/// [b, e) has already been validated against the JSON number grammar.
double textToDouble (const char* b, const char* e)
{
#if defined(__cpp_lib_to_chars)
    double v = 0;
    const auto r = std::from_chars (b, e, v);
    if (r.ec == std::errc()) return clampHuge (v);
#endif
    return strtodPortable (b, e);   // also handles overflow (-> +-DBL_MAX) and underflow (-> 0 / denormal)
}

void appendNumber (std::string& out, double d)
{
    if (! std::isfinite (d)) { out += "null"; return; }
    if (d == 0.0) { out += std::signbit (d) ? "-0" : "0"; return; }
    char buf[48];
    if (std::abs (d) < 9007199254740992.0 && d == std::floor (d))
    {
        const auto r = std::to_chars (buf, buf + sizeof (buf), (long long) d);
        out.append (buf, r.ptr);
        return;
    }
#if defined(__cpp_lib_to_chars)
    const auto r = std::to_chars (buf, buf + sizeof (buf), d);
    out.append (buf, r.ptr);
#else
    for (int prec = 15; prec <= 17; ++prec)
    {
        std::snprintf (buf, sizeof (buf), "%.*g", prec, d);
        if (prec == 17 || std::strtod (buf, nullptr) == d) break;
    }
    for (char* c = buf; *c; ++c) if (*c == ',') *c = '.';
    out += buf;
#endif
}

// ---- UTF-8 -------------------------------------------------------------------------------
/// Length (1..4) of the valid UTF-8 sequence at p, or 0 if invalid (overlong, surrogate, > U+10FFFF, truncated).
int utf8SequenceLength (const unsigned char* p, const unsigned char* end)
{
    const unsigned c = p[0];
    if (c < 0x80) return 1;
    auto cont = [&] (int i) { return p + i < end && (p[i] & 0xC0) == 0x80; };
    if (c >= 0xC2 && c <= 0xDF) return cont (1) ? 2 : 0;
    if (c >= 0xE0 && c <= 0xEF)
    {
        if (! cont (1) || ! cont (2)) return 0;
        if (c == 0xE0 && p[1] < 0xA0) return 0;      // overlong
        if (c == 0xED && p[1] >= 0xA0) return 0;     // surrogates
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4)
    {
        if (! cont (1) || ! cont (2) || ! cont (3)) return 0;
        if (c == 0xF0 && p[1] < 0x90) return 0;      // overlong
        if (c == 0xF4 && p[1] >= 0x90) return 0;     // > U+10FFFF
        return 4;
    }
    return 0;
}

void appendUtf8 (std::string& s, unsigned cp)
{
    if (cp < 0x80) s += (char) cp;
    else if (cp < 0x800) { s += (char) (0xC0 | (cp >> 6)); s += (char) (0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { s += (char) (0xE0 | (cp >> 12)); s += (char) (0x80 | ((cp >> 6) & 0x3F)); s += (char) (0x80 | (cp & 0x3F)); }
    else { s += (char) (0xF0 | (cp >> 18)); s += (char) (0x80 | ((cp >> 12) & 0x3F)); s += (char) (0x80 | ((cp >> 6) & 0x3F)); s += (char) (0x80 | (cp & 0x3F)); }
}

void appendQuoted (std::string& out, const std::string& s)
{
    static const char hex[] = "0123456789abcdef";
    out += '"';
    const auto* p = (const unsigned char*) s.data();
    const auto* end = p + s.size();
    while (p < end)
    {
        const unsigned c = *p;
        if (c == '"') { out += "\\\""; ++p; }
        else if (c == '\\') { out += "\\\\"; ++p; }
        else if (c < 0x20)
        {
            switch (c)
            {
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:   out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15]; break;
            }
            ++p;
        }
        else if (c < 0x80) { out += (char) c; ++p; }
        else
        {
            const int n = utf8SequenceLength (p, end);
            if (n == 0) { out += "\xEF\xBF\xBD"; ++p; }
            else { out.append ((const char*) p, (size_t) n); p += n; }
        }
    }
    out += '"';
}

} // namespace

// ---- Json ---------------------------------------------------------------------------------
Json Json::array()  { Json j; j.v = Array(); return j; }
Json Json::object() { Json j; j.v = Object(); return j; }

bool Json::asBool (bool fallback) const { if (auto* b = std::get_if<bool> (&v)) return *b; return fallback; }
double Json::asNumber (double fallback) const { if (auto* d = std::get_if<double> (&v)) return *d; return fallback; }

int Json::asInt (int fallback) const
{
    auto* d = std::get_if<double> (&v);
    if (d == nullptr || ! std::isfinite (*d)) return fallback;
    const double r = std::nearbyint (*d);
    if (r <= (double) INT_MIN) return INT_MIN;
    if (r >= (double) INT_MAX) return INT_MAX;
    return (int) r;
}

const std::string& Json::asString() const { if (auto* s = std::get_if<std::string> (&v)) return *s; return emptyString(); }
std::string Json::asString (const std::string& fallback) const { if (auto* s = std::get_if<std::string> (&v)) return *s; return fallback; }

size_t Json::size() const
{
    if (auto* a = std::get_if<Array> (&v)) return a->size();
    if (auto* o = std::get_if<Object> (&v)) return o->size();
    return 0;
}

const Json& Json::operator[] (size_t index) const
{
    if (auto* a = std::get_if<Array> (&v)) if (index < a->size()) return (*a)[index];
    return nullJson();
}

void Json::push (Json value)
{
    if (! isArray()) v = Array();
    std::get<Array> (v).push_back (std::move (value));
}

bool Json::has (const std::string& key) const
{
    if (auto* o = std::get_if<Object> (&v))
        for (auto& m : *o) if (m.first == key) return true;
    return false;
}

const Json& Json::operator[] (const std::string& key) const
{
    if (auto* o = std::get_if<Object> (&v))
        for (auto& m : *o) if (m.first == key) return m.second;
    return nullJson();
}

Json& Json::set (const std::string& key, Json value)
{
    if (! isObject()) v = Object();
    auto& o = std::get<Object> (v);
    for (auto& m : o) if (m.first == key) { m.second = std::move (value); return *this; }
    o.emplace_back (key, std::move (value));
    return *this;
}

const Json::Object& Json::items() const
{
    if (auto* o = std::get_if<Object> (&v)) return *o;
    return emptyObject();
}

double Json::number (const std::string& key, double fallback, double lo, double hi) const
{
    const Json& j = (*this)[key];
    auto* d = std::get_if<double> (&j.v);
    if (d == nullptr || ! std::isfinite (*d)) return fallback;
    return *d < lo ? lo : (*d > hi ? hi : *d);
}

void Json::dumpTo (std::string& out, int indent, int level) const
{
    auto newline = [&] (int lvl) { if (indent > 0) { out += '\n'; out.append ((size_t) indent * (size_t) lvl, ' '); } };
    switch (type())
    {
        case Type::Null:   out += "null"; break;
        case Type::Bool:   out += std::get<bool> (v) ? "true" : "false"; break;
        case Type::Number: appendNumber (out, std::get<double> (v)); break;
        case Type::String: appendQuoted (out, std::get<std::string> (v)); break;
        case Type::Array:
        {
            auto& a = std::get<Array> (v);
            if (a.empty()) { out += "[]"; break; }
            out += '[';
            for (size_t i = 0; i < a.size(); ++i)
            {
                if (i) out += ',';
                newline (level + 1);
                a[i].dumpTo (out, indent, level + 1);
            }
            newline (level);
            out += ']';
            break;
        }
        case Type::Object:
        {
            auto& o = std::get<Object> (v);
            if (o.empty()) { out += "{}"; break; }
            out += '{';
            for (size_t i = 0; i < o.size(); ++i)
            {
                if (i) out += ',';
                newline (level + 1);
                appendQuoted (out, o[i].first);
                out += indent > 0 ? ": " : ":";
                o[i].second.dumpTo (out, indent, level + 1);
            }
            newline (level);
            out += '}';
            break;
        }
    }
}

std::string Json::dump (int indent) const
{
    std::string out;
    dumpTo (out, std::clamp (indent, 0, 16), 0);
    return out;
}

// ---- parser -------------------------------------------------------------------------------
namespace detail {

struct JsonParser
{
    const char* begin;
    const char* p;
    const char* end;
    JsonLimits lim;
    size_t nodes = 0;
    std::string err;

    bool fail (const char* msg)
    {
        if (err.empty()) err = std::string (msg) + " at byte " + std::to_string ((size_t) (p - begin));
        return false;
    }

    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }

    bool literal (const char* word)
    {
        const size_t n = std::strlen (word);
        if ((size_t) (end - p) < n || std::memcmp (p, word, n) != 0) return fail ("invalid literal");
        p += n;
        return true;
    }

    static int hexVal (char c)
    {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    bool hex4 (unsigned& out)
    {
        if (end - p < 4) return fail ("truncated \\u escape");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i)
        {
            const int h = hexVal (p[i]);
            if (h < 0) return fail ("invalid \\u escape");
            v = (v << 4) | (unsigned) h;
        }
        p += 4;
        out = v;
        return true;
    }

    bool string (std::string& s)   // p is at the opening quote
    {
        ++p;
        for (;;)
        {
            const char* run = p;
            while (p < end && (unsigned char) *p >= 0x20 && (unsigned char) *p < 0x80 && *p != '"' && *p != '\\') ++p;
            if (p != run)
            {
                if (s.size() + (size_t) (p - run) > lim.maxStringBytes) return fail ("string too long");
                s.append (run, p);
            }
            if (p >= end) return fail ("unterminated string");
            const unsigned char c = (unsigned char) *p;
            if (c == '"') { ++p; return true; }
            if (c < 0x20) return fail ("control character in string");
            if (s.size() + 4 > lim.maxStringBytes) return fail ("string too long");
            if (c >= 0x80)
            {
                const int n = utf8SequenceLength ((const unsigned char*) p, (const unsigned char*) end);
                if (n == 0) return fail ("invalid UTF-8");
                s.append (p, (size_t) n);
                p += n;
                continue;
            }
            ++p;   // backslash
            if (p >= end) return fail ("unterminated string");
            const char e = *p++;
            switch (e)
            {
                case '"': s += '"'; break;
                case '\\': s += '\\'; break;
                case '/': s += '/'; break;
                case 'b': s += '\b'; break;
                case 'f': s += '\f'; break;
                case 'n': s += '\n'; break;
                case 'r': s += '\r'; break;
                case 't': s += '\t'; break;
                case 'u':
                {
                    unsigned cp = 0;
                    if (! hex4 (cp)) return false;
                    if (cp >= 0xDC00 && cp <= 0xDFFF) return fail ("lone low surrogate");
                    if (cp >= 0xD800 && cp <= 0xDBFF)
                    {
                        if (end - p < 2 || p[0] != '\\' || p[1] != 'u') return fail ("lone high surrogate");
                        p += 2;
                        unsigned lo = 0;
                        if (! hex4 (lo)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) return fail ("invalid surrogate pair");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    appendUtf8 (s, cp);
                    break;
                }
                default: --p; return fail ("invalid escape");
            }
        }
    }

    bool number (Json& out)
    {
        const char* b = p;
        auto digit = [&] { return p < end && *p >= '0' && *p <= '9'; };
        if (p < end && *p == '-') ++p;
        if (! digit()) return fail ("invalid number");
        if (*p == '0') ++p; else while (digit()) ++p;
        if (p < end && *p == '.')
        {
            ++p;
            if (! digit()) return fail ("invalid number");
            while (digit()) ++p;
        }
        if (p < end && (*p == 'e' || *p == 'E'))
        {
            ++p;
            if (p < end && (*p == '+' || *p == '-')) ++p;
            if (! digit()) return fail ("invalid number");
            while (digit()) ++p;
        }
        out.v = textToDouble (b, p);
        return true;
    }

    /// Last duplicate wins, keeps the position of the first occurrence.
    static void dedupe (Json::Object& o)
    {
        if (o.size() < 2) return;
        std::vector<size_t> idx (o.size());
        std::iota (idx.begin(), idx.end(), (size_t) 0);
        std::sort (idx.begin(), idx.end(), [&] (size_t a, size_t b) { const int c = o[a].first.compare (o[b].first); return c != 0 ? c < 0 : a < b; });
        std::vector<char> drop;
        for (size_t i = 0; i < idx.size();)
        {
            size_t j = i + 1;
            while (j < idx.size() && o[idx[j]].first == o[idx[i]].first) ++j;
            if (j - i > 1)
            {
                if (drop.empty()) drop.assign (o.size(), 0);
                o[idx[i]].second = std::move (o[idx[j - 1]].second);
                for (size_t k = i + 1; k < j; ++k) drop[idx[k]] = 1;
            }
            i = j;
        }
        if (drop.empty()) return;
        size_t w = 0;
        for (size_t r = 0; r < o.size(); ++r)
            if (! drop[r]) { if (w != r) o[w] = std::move (o[r]); ++w; }
        o.resize (w, Json::Member());
    }

    bool value (Json& out, int depth)
    {
        ws();
        if (p >= end) return fail ("unexpected end of input");
        if (++nodes > lim.maxNodes) return fail ("too many values");
        switch (*p)
        {
            case 'n': return literal ("null");
            case 't': if (! literal ("true")) return false; out.v = true; return true;
            case 'f': if (! literal ("false")) return false; out.v = false; return true;
            case '"':
            {
                out.v = std::string();
                return string (std::get<std::string> (out.v));
            }
            case '[':
            {
                if (depth >= lim.maxDepth) return fail ("nesting too deep");
                ++p;
                out.v = Json::Array();
                auto& a = std::get<Json::Array> (out.v);
                ws();
                if (p < end && *p == ']') { ++p; return true; }
                for (;;)
                {
                    a.emplace_back();
                    if (! value (a.back(), depth + 1)) return false;
                    ws();
                    if (p >= end) return fail ("unterminated array");
                    if (*p == ',') { ++p; continue; }
                    if (*p == ']') { ++p; return true; }
                    return fail ("expected ',' or ']'");
                }
            }
            case '{':
            {
                if (depth >= lim.maxDepth) return fail ("nesting too deep");
                ++p;
                out.v = Json::Object();
                auto& o = std::get<Json::Object> (out.v);
                ws();
                if (p < end && *p == '}') { ++p; return true; }
                for (;;)
                {
                    ws();
                    if (p >= end || *p != '"') return fail ("expected object key");
                    o.emplace_back();
                    if (! string (o.back().first)) return false;
                    ws();
                    if (p >= end || *p != ':') return fail ("expected ':'");
                    ++p;
                    if (! value (o.back().second, depth + 1)) return false;
                    ws();
                    if (p >= end) return fail ("unterminated object");
                    if (*p == ',') { ++p; continue; }
                    if (*p == '}') { ++p; dedupe (o); return true; }
                    return fail ("expected ',' or '}'");
                }
            }
            default:
                if (*p == '-' || (*p >= '0' && *p <= '9')) return number (out);
                return fail ("unexpected character");
        }
    }
};

} // namespace detail

bool parseJson (std::string_view text, Json& out, std::string* error, const JsonLimits& limits)
{
    auto setError = [&] (const std::string& e) { if (error != nullptr) { try { *error = e; } catch (...) {} } };
    try
    {
        out = Json();
        if (text.size() > limits.maxBytes) { setError ("JSON document too large"); return false; }
        detail::JsonParser ps { text.data(), text.data(), text.data() + text.size(), limits, 0, {} };
        ps.lim.maxDepth = std::clamp (limits.maxDepth, 0, 1000);
        if (text.size() >= 3 && std::memcmp (text.data(), "\xEF\xBB\xBF", 3) == 0) ps.p += 3;
        Json result;
        bool ok = ps.value (result, 0);
        if (ok)
        {
            ps.ws();
            if (ps.p != ps.end) ok = ps.fail ("unexpected data after document");
        }
        if (! ok) { setError (ps.err); return false; }
        out = std::move (result);
        return true;
    }
    catch (const std::bad_alloc&) { setError ("out of memory"); }
    catch (...) { setError ("internal error"); }
    return false;
}

} // namespace cbr2
