#include "test.h"
#include "cbr2/json.h"

#include <cfloat>
#include <cmath>
#include <limits>

using namespace cbr2;

static Json parseOk (const std::string& s)
{
    Json j; std::string err;
    const bool ok = parseJson (s, j, &err);
    if (! ok) std::printf ("  parse failed: %s  (%s)\n", s.substr (0, 60).c_str(), err.c_str());
    CHECK (ok);
    return j;
}

TEST (json_build_and_access)
{
    Json o = Json::object();
    o.set ("name", "Hall").set ("size", 12.5).set ("on", true).set ("n", 3).set ("nil", Json());
    Json a = Json::array();
    a.push (1); a.push ("two"); a.push (Json::object().set ("k", 3.0));
    o.set ("list", a);
    CHECK (o.isObject() && o.size() == 6);
    CHECK (o["name"].asString() == "Hall");
    CHECK_NEAR (o["size"].asNumber(), 12.5, 0);
    CHECK (o["on"].asBool());
    CHECK (o["n"].asInt() == 3);
    CHECK (o["nil"].isNull() && o.has ("nil") && ! o.has ("nope"));
    CHECK (o["nope"].isNull() && o["nope"]["deeper"][7].isNull());
    CHECK (o["list"].size() == 3 && o["list"][1].asString() == "two" && o["list"][2]["k"].asInt() == 3);
    CHECK (o["list"][99].isNull());
    CHECK (o["name"].asNumber (7) == 7 && o["size"].asString ("fb") == "fb" && o["size"].asString().empty());
    o.set ("name", "Room");                       // replace keeps position
    CHECK (o.items()[0].first == "name" && o.items()[0].second.asString() == "Room" && o.size() == 6);
    CHECK (Json ((const char*) nullptr).isNull());
    CHECK (Json (2.6).asInt() == 3 && Json (1e30).asInt() == 2147483647 && Json (-1e30).asInt() == (-2147483647 - 1));
    CHECK (Json (std::nan ("")).asInt (5) == 5);
}

TEST (json_number_clamping)
{
    Json o = Json::object();
    o.set ("a", 5.0).set ("nan", std::nan ("")).set ("inf", std::numeric_limits<double>::infinity()).set ("s", "x");
    CHECK_NEAR (o.number ("a", 1, 0, 10), 5, 0);
    CHECK_NEAR (o.number ("a", 1, 6, 10), 6, 0);
    CHECK_NEAR (o.number ("a", 1, 0, 2), 2, 0);
    CHECK_NEAR (o.number ("nan", 1, 0, 10), 1, 0);
    CHECK_NEAR (o.number ("inf", 1, 0, 10), 1, 0);
    CHECK_NEAR (o.number ("s", 1, 0, 10), 1, 0);
    CHECK_NEAR (o.number ("missing", 1, 0, 10), 1, 0);
    CHECK_NEAR (Json (3).number ("a", 1, 0, 10), 1, 0);
    CHECK (o.dump (0) == "{\"a\":5,\"nan\":null,\"inf\":null,\"s\":\"x\"}");
}

TEST (json_roundtrip_basic)
{
    const std::string src = "{\"a\":[1,2.5,-3,true,false,null,\"x\"],\"b\":{\"c\":{}},\"d\":[],\"e\":\"\"}";
    Json j = parseOk (src);
    CHECK (j.dump (0) == src);
    const std::string pretty = j.dump();
    CHECK (pretty.find ("\n  \"a\": [\n    1,") != std::string::npos);
    Json k = parseOk (pretty);
    CHECK (k.dump (0) == src);
    CHECK (k.dump() == pretty);
    CHECK (parseOk (" \t\r\n [ 1 , 2 ] \n").size() == 2);
    CHECK (parseOk ("\xEF\xBB\xBF{}").isObject());
    CHECK (parseOk ("{\"a\":1,\"b\":2,\"a\":3}").dump (0) == "{\"a\":3,\"b\":2}");
}

TEST (json_escapes)
{
    Json j = parseOk ("\"q\\\" b\\\\ s\\/ \\b\\f\\n\\r\\t \\u0041\\u00e9\\u20AC\\ud83d\\ude00 \\u0000 \\u001f\"");
    std::string expect = "q\" b\\ s/ \b\f\n\r\t A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80 ";
    expect += '\0'; expect += " \x1f";
    CHECK (j.asString() == expect);
    const std::string d = j.dump (0);
    CHECK (d == "\"q\\\" b\\\\ s/ \\b\\f\\n\\r\\t A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80 \\u0000 \\u001f\"");
    CHECK (parseOk (d).asString() == expect);
}

TEST (json_unicode)
{
    const std::string s = "\"Gr\xC3\xB6\xC3\x9F" "e \xE6\x97\xA5\xE6\x9C\xAC \xF0\x9D\x84\x9E \x7f\"";
    Json j = parseOk (s);
    CHECK (j.dump (0) == s);
    // keys too
    Json o = parseOk ("{\"\xC3\xA4\":1}");
    CHECK (o["\xC3\xA4"].asInt() == 1);
    // invalid UTF-8 in programmatically built strings is replaced, so the dump always re-parses
    Json bad (std::string ("a\xFF" "b\xC3"));
    const std::string d = bad.dump (0);
    CHECK (d == "\"a\xEF\xBF\xBD" "b\xEF\xBF\xBD\"");
    parseOk (d);
    // invalid UTF-8 in input is rejected
    Json t;
    const char* invalid[] = { "\"\xFF\"", "\"\xC3\"", "\"\xC0\xAF\"", "\"\xE0\x80\xAF\"", "\"\xED\xA0\x80\"", "\"\xF4\x90\x80\x80\"", "\"\xF8\x88\x80\x80\x80\"", "\"\x80\"", "\"\xE2\x82\"" };
    for (auto* i : invalid) CHECK (! parseJson (i, t));
}

TEST (json_numbers)
{
    auto rt = [] (const std::string& text, double expect, const std::string& dumped)
    {
        Json j = parseOk (text);
        CHECK (j.isNumber());
        CHECK (j.asNumber() == expect);
        CHECK (j.dump (0) == dumped);
        Json k = parseOk (j.dump (0));
        CHECK (k.asNumber() == expect);
    };
    rt ("0", 0, "0");
    rt ("1e308", 1e308, "1e+308");
    rt ("1e-320", 1e-320, "1e-320");
    rt ("9007199254740993", 9007199254740992.0, "9007199254740992");
    rt ("123456789012345678901234567890", 1.2345678901234568e29, "1.2345678901234568e+29");
    rt ("48000", 48000, "48000");
    rt ("100000", 100000, "100000");
    rt ("-17", -17, "-17");
    rt ("0.1", 0.1, "0.1");
    rt ("-2.5E-3", -0.0025, "-0.0025");
    rt ("1E2", 100, "100");
    rt ("3.141592653589793", 3.141592653589793, "3.141592653589793");
    rt ("1e400", DBL_MAX, "1.7976931348623157e+308");
    rt ("-1e400", -DBL_MAX, "-1.7976931348623157e+308");
    rt ("1e-400", 0, "0");
    Json nz = parseOk ("-0");
    CHECK (nz.asNumber() == 0 && std::signbit (nz.asNumber()) && nz.dump() == "-0");
    CHECK (std::signbit (parseOk (nz.dump()).asNumber()));
    CHECK (parseOk ("-0.0").dump() == "-0");
    CHECK (Json (0.30000000000000004).dump() == "0.30000000000000004");
    CHECK (Json (1.0 / 3.0).dump() == "0.3333333333333333");
}

TEST (json_depth_limit)
{
    auto nested = [] (int n) { return std::string ((size_t) n, '[') + std::string ((size_t) n, ']'); };
    Json j; std::string err;
    CHECK (parseJson (nested (64), j, &err));
    CHECK (! parseJson (nested (65), j, &err));
    CHECK (err.find ("deep") != std::string::npos && j.isNull());
    JsonLimits lim; lim.maxDepth = 3;
    CHECK (parseJson ("{\"a\":[{\"b\":1}]}", j, nullptr, lim));
    CHECK (! parseJson ("{\"a\":[{\"b\":[]}]}", j, nullptr, lim));
    // a hostile depth must not blow the stack
    CHECK (! parseJson (std::string (200000, '['), j, &err));
    lim.maxDepth = 1 << 30;
    CHECK (! parseJson (std::string (200000, '['), j, &err, lim));
    std::string objs; for (int i = 0; i < 5000; ++i) objs += "{\"a\":";
    CHECK (! parseJson (objs, j, &err));
}

TEST (json_node_and_size_limits)
{
    JsonLimits lim; lim.maxNodes = 5;
    Json j; std::string err;
    CHECK (parseJson ("[1,2,3,4]", j, &err, lim));
    CHECK (! parseJson ("[1,2,3,4,5]", j, &err, lim));
    CHECK (err.find ("too many") != std::string::npos);
    lim = {}; lim.maxStringBytes = 8;
    CHECK (parseJson ("\"12345678\"", j, &err, lim));
    CHECK (! parseJson ("\"123456789\"", j, &err, lim));
    CHECK (! parseJson ("{\"123456789\":1}", j, &err, lim));
    lim = {}; lim.maxBytes = 4;
    CHECK (parseJson ("[10]", j, &err, lim));
    CHECK (! parseJson ("[100]", j, &err, lim));
    // many duplicate keys stay fast and collapse to one
    std::string big = "{";
    for (int i = 0; i < 100000; ++i) { big += "\"k\":"; big += std::to_string (i); big += ','; }
    big += "\"z\":1}";
    CHECK (parseJson (big, j, &err));
    CHECK (j.size() == 2 && j["k"].asInt() == 99999);
}

TEST (json_invalid_documents)
{
    const char* bad[] = {
        "", " ", "[", "]", "{", "}", "[1,]", "[,1]", "[1 2]", "{\"a\":1,}", "{,}", "{\"a\"}", "{\"a\" 1}", "{a:1}", "{'a':1}",
        "{\"a\":1 \"b\":2}", "{1:2}", "[1]]", "[1] x", "1 2", "nul", "nulll", "True", "tru", "falsey", "NaN", "Infinity", "-Infinity",
        "+1", "01", "-01", "1.", ".5", "1.e5", "1e", "1e+", "-", "--1", "0x10", "1_000", "1e5.5",
        "\"abc", "\"a\nb\"", "\"a\tb\"", "\"\\x41\"", "\"\\u12\"", "\"\\u12G4\"", "\"\\ud800\"", "\"\\ud800\\u0041\"", "\"\\udc00\"", "\"\\ud800x\"", "\"\\",
        "'a'", "[1] // c", "/* c */ 1", "[1,\n#\n2]", "[\"a\",,\"b\"]", "{\"a\":}", "[\x01]", "\"a\" \"b\"", "{\"a\":1}}", "[1}", "{\"a\":1]",
        "\xEF\xBB\xBF", "\xEF\xBB", "nu\0ll",
    };
    for (auto* b : bad)
    {
        Json j (1); std::string err;
        const bool ok = parseJson (b, j, &err);
        if (ok) std::printf ("  accepted invalid document: %s\n", b);
        CHECK (! ok);
        CHECK (! err.empty() && err.find ("byte") != std::string::npos);
        CHECK (j.isNull());
    }
    Json j; std::string err;
    CHECK (! parseJson (std::string_view ("1\0", 2), j, &err));
    CHECK (! parseJson ("[1, 2, x]", j, &err));
    CHECK (err == "unexpected character at byte 7");
    CHECK (! parseJson ("[1]", j, nullptr) == false);
}

TEST (json_dump_parse_dump_stable)
{
    Json o = Json::object();
    Json arr = Json::array();
    const double vals[] = { 0.1, 1e-7, 1.5e300, 5e-324, 123456.789, -2.2250738585072014e-308, 1e21, 1e15, 4503599627370497.5, -0.0, 1.7976931348623157e308, 2.5 };
    for (double v : vals) arr.push (v);
    o.set ("vals", arr).set ("txt", std::string ("line1\nline2\t\"q\" \xC3\xBC \x01")).set ("nested", Json::object().set ("e", Json::array()).set ("o", Json::object()));
    o.set ("", "empty key");
    for (int indent : { 0, 2, 4 })
    {
        const std::string d1 = o.dump (indent);
        Json p = parseOk (d1);
        const std::string d2 = p.dump (indent);
        CHECK (d1 == d2);
        for (size_t i = 0; i < std::size (vals); ++i) CHECK (p["vals"][i].asNumber() == vals[i]);
        CHECK (p["txt"].asString() == o["txt"].asString());
    }
}
