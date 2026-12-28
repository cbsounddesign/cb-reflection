// Minimal test framework (no external dependency).
#pragma once
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace cbrtest {
struct Case { const char* name; std::function<void()> fn; };
inline std::vector<Case>& cases() { static std::vector<Case> c; return c; }
inline int& failures() { static int f = 0; return f; }
struct Reg { Reg (const char* n, std::function<void()> f) { cases().push_back ({ n, std::move (f) }); } };
}
#define TEST(name) static void test_##name(); static cbrtest::Reg reg_##name (#name, test_##name); static void test_##name()
#define CHECK(cond) do { if (! (cond)) { ++cbrtest::failures(); std::printf ("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_NEAR(a, b, tol) do { const double _a = (a), _b = (b), _t = (tol); if (! (std::abs (_a - _b) <= _t)) { ++cbrtest::failures(); std::printf ("  FAIL %s:%d  %s = %g, expected %g (tol %g)\n", __FILE__, __LINE__, #a, _a, _b, _t); } } while (0)
