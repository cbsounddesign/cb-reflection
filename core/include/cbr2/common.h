// CB Reflection 2 – DSP core "cbr2". Pure C++20, no framework dependencies.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace cbr2 {

inline constexpr int    kEngineVersion = 200;          // 2.0.0 – stored in every state/recipe
inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kTwoPi = 2.0 * kPi;

// ---- hard limits for untrusted input (recipes, sessions, files) -------------------------
inline constexpr double kMinSampleRate = 8000.0;
inline constexpr double kMaxSampleRate = 384000.0;
inline constexpr double kMaxIrSeconds  = 30.0;
inline constexpr int    kMaxChannels   = 64;
inline constexpr double kMinRoomDim    = 0.5;    // metres
inline constexpr double kMaxRoomDim    = 200.0;

template <typename T> constexpr T clampv (T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }
/// Clamp that also maps NaN/Inf to a safe default.
inline double sanitize (double v, double lo, double hi, double fallback)
{
    if (! std::isfinite (v)) return fallback;
    return clampv (v, lo, hi);
}
inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }
inline double gainToDb (double g)  { return 20.0 * std::log10 (std::max (g, 1.0e-30)); }
inline int nextPow2 (int n) { int p = 1; while (p < n) p <<= 1; return p; }

struct Vec3
{
    double x = 0, y = 0, z = 0;
    Vec3 operator+ (const Vec3& o) const { return { x + o.x, y + o.y, z + o.z }; }
    Vec3 operator- (const Vec3& o) const { return { x - o.x, y - o.y, z - o.z }; }
    Vec3 operator* (double s) const { return { x * s, y * s, z * s }; }
    double dot (const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
    Vec3 cross (const Vec3& o) const { return { y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x }; }
    double length() const { return std::sqrt (dot (*this)); }
    Vec3 normalized() const { const double l = length(); return l > 1e-12 ? (*this) * (1.0 / l) : Vec3 { 1, 0, 0 }; }
    double operator[] (int i) const { return i == 0 ? x : (i == 1 ? y : z); }
    double& at (int i) { return i == 0 ? x : (i == 1 ? y : z); }
};

/// Multi-channel audio / impulse response. Planar float.
struct AudioBuffer
{
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> ch;

    AudioBuffer() = default;
    AudioBuffer (int channels, int samples, double sr) : sampleRate (sr), ch ((size_t) channels, std::vector<float> ((size_t) samples, 0.0f)) {}
    int numChannels() const { return (int) ch.size(); }
    int numSamples() const { return ch.empty() ? 0 : (int) ch[0].size(); }
    void resize (int channels, int samples) { ch.resize ((size_t) channels); for (auto& c : ch) c.resize ((size_t) samples, 0.0f); }
    double seconds() const { return sampleRate > 0 ? numSamples() / sampleRate : 0.0; }
    float peak() const { float p = 0; for (auto& c : ch) for (float v : c) p = std::max (p, std::abs (v)); return p; }
    double energy() const { double e = 0; for (auto& c : ch) for (float v : c) e += (double) v * v; return e; }
    void applyGain (float g) { for (auto& c : ch) for (auto& v : c) v *= g; }
};

/// Small, fast, reproducible PRNG (xoshiro256++). Not JS-compatible on purpose.
class Rng
{
public:
    explicit Rng (uint64_t seed = 0x9E3779B97F4A7C15ull) { reseed (seed); }
    void reseed (uint64_t seed)
    {
        for (auto& v : s) { seed += 0x9E3779B97F4A7C15ull; uint64_t z = seed; z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; v = z ^ (z >> 31); }
        haveSpare = false;
    }
    uint64_t next()
    {
        const uint64_t r = rotl (s[0] + s[3], 23) + s[0], t = s[1] << 17;
        s[2] ^= s[0]; s[3] ^= s[1]; s[1] ^= s[2]; s[0] ^= s[3]; s[2] ^= t; s[3] = rotl (s[3], 45);
        return r;
    }
    /// uniform in [0,1)
    double uniform() { return (double) (next() >> 11) * (1.0 / 9007199254740992.0); }
    double uniform (double lo, double hi) { return lo + (hi - lo) * uniform(); }
    double gaussian()
    {
        if (haveSpare) { haveSpare = false; return spare; }
        double u, v, r;
        do { u = uniform (-1, 1); v = uniform (-1, 1); r = u * u + v * v; } while (r >= 1.0 || r == 0.0);
        const double f = std::sqrt (-2.0 * std::log (r) / r);
        spare = v * f; haveSpare = true;
        return u * f;
    }
    Vec3 unitVector()
    {
        const double z = uniform (-1, 1), a = uniform (0, kTwoPi), r = std::sqrt (std::max (0.0, 1 - z * z));
        return { r * std::cos (a), r * std::sin (a), z };
    }
private:
    static uint64_t rotl (uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }
    uint64_t s[4];
    double spare = 0; bool haveSpare = false;
};

} // namespace cbr2
