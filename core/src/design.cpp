#include "cbr2/design.h"
#include "cbr2/edit.h"
#include "cbr2/fft.h"
#include <functional>
#include <map>

namespace cbr2 {
namespace {

using Raws = std::vector<std::vector<float>>;
constexpr double kC = 343.0;

/// Sanitised parameters.
struct P
{
    DesignMethod method = DesignMethod::Fdn;
    double sr = 48000; int channels = 2; uint64_t seed = 1;
    int n = 0, pre = 0;                 // body length / pre-delay in samples
    BandArray t60 {};
    double size, density, diffusion, modulation, brightness, width, character, character2;
    double maxT60 = 1;                  // longest decay of the bands below Nyquist
    double t60At (double hz) const { return interpolateBands (t60, hz); }
};

uint64_t subSeed (const P& p, uint64_t salt) { return p.seed * 0x9E3779B97F4A7C15ull + salt * 0xD1B54A32D192ED03ull + (uint64_t) p.method; }
double tapeTime (const P& p) { return 0.06 + 0.54 * p.size; }
int impossibleShape (const P& p) { return clampv ((int) (p.character * 5.0), 0, 4); }
float raisedCos (double x) { x = clampv (x, 0.0, 1.0); return (float) (0.5 - 0.5 * std::cos (kPi * x)); }

P sanitizeParams (const DesignParams& d)
{
    P p;
    const int m = (int) d.method;
    p.method = (m < 0 || m > (int) DesignMethod::Impossible) ? DesignMethod::Fdn : d.method;
    p.sr = sanitize (d.sampleRate, kMinSampleRate, kMaxSampleRate, 48000.0);
    p.channels = clampv (d.channels, 1, kMaxDesignChannels);
    p.seed = d.seed;
    p.maxT60 = 0;
    for (int b = 0; b < kNumBands; ++b)
    {
        p.t60[(size_t) b] = sanitize (d.t60[(size_t) b], 0.05, kMaxIrSeconds, 1.0);
        if (b == 0 || kBandHz[(size_t) b] < 0.45 * p.sr) p.maxT60 = std::max (p.maxT60, p.t60[(size_t) b]);
    }
    p.size = sanitize (d.size, 0.0, 1.0, 0.5); p.density = sanitize (d.density, 0.0, 1.0, 0.7);
    p.diffusion = sanitize (d.diffusion, 0.0, 1.0, 0.7); p.modulation = sanitize (d.modulation, 0.0, 1.0, 0.0);
    p.brightness = sanitize (d.brightness, 0.0, 1.0, 0.5); p.width = sanitize (d.width, 0.0, 2.0, 1.0);
    p.character = sanitize (d.character, 0.0, 1.0, 0.5); p.character2 = sanitize (d.character2, 0.0, 1.0, 0.5);

    double sec = d.seconds;
    if (! std::isfinite (sec) || sec <= 0)
    {
        sec = 1.1 * p.maxT60 + 0.05;
        if (p.method == DesignMethod::TapeEcho) sec += tapeTime (p);
        if (p.method == DesignMethod::Impossible)
        {
            const int shape = impossibleShape (p);
            sec = shape == 2 ? 2.0 * p.maxT60 + 0.05 : (shape == 4 ? 1.1 * p.maxT60 + 0.05 : p.maxT60 + 0.05);
        }
    }
    sec = clampv (sec, 0.05, kMaxIrSeconds);
    const int maxN = (int) (kMaxIrSeconds * p.sr);
    p.pre = (int) std::lround (sanitize (d.preDelayMs, 0.0, 500.0, 0.0) * 0.001 * p.sr);
    p.n = clampv ((int) std::lround (sec * p.sr), 64, maxN - p.pre);
    return p;
}

// =============================================================================================
// Absorption filter: gain + graphic-EQ cascade whose attenuation over `delaySamples` samples corresponds
// to 60 dB per T60(f).
struct Absorb
{
    double gain = 1; int ns = 0; Biquad s[kNumBands];
    inline double process (double x) { x *= gain; for (int i = 0; i < ns; ++i) x = s[i].process (x); return x; }
    double magDb (double f, double sr) const { double d = gainToDb (gain); for (int i = 0; i < ns; ++i) d += gainToDb (s[i].magnitude (f, sr)); return d; }
};

Absorb designAbsorb (const BandArray& t60, double delaySamples, double sr)
{
    auto target = [&] (double f) { return -60.0 * delaySamples / (sr * interpolateBands (t60, f)); };
    int nb = 0; while (nb < kNumBands && kBandHz[(size_t) nb] < 0.42 * sr) ++nb;
    Absorb a;
    const double g0 = target (kBandHz[(size_t) std::min (4, std::max (0, nb - 1))]);
    a.gain = dbToGain (g0);
    if (nb < 3) return a;
    auto section = [&] (int k, double g)
    {
        if (k == 0) return Biquad::lowShelf (sr, std::sqrt (kBandHz[0] * kBandHz[1]), g);
        if (k == nb - 1) return Biquad::highShelf (sr, std::sqrt (kBandHz[(size_t) nb - 2] * kBandHz[(size_t) nb - 1]), g);
        return Biquad::peak (sr, kBandHz[(size_t) k], 1.1, g);
    };
    std::vector<double> fs { 0.6 * kBandHz[0] };
    for (int k = 0; k < nb; ++k)
    {
        fs.push_back (kBandHz[(size_t) k]);
        if (k + 1 < nb) fs.push_back (std::sqrt (kBandHz[(size_t) k] * kBandHz[(size_t) k + 1]));
    }
    fs.push_back (std::min (1.35 * kBandHz[(size_t) nb - 1], 0.46 * sr));
    const int nf = (int) fs.size();
    std::vector<double> tgt ((size_t) nf);
    double tmax = -1e9;
    for (int j = 0; j < nf; ++j) { const double t = target (fs[(size_t) j]); tmax = std::max (tmax, t); tgt[(size_t) j] = t - g0; }
    double g[kNumBands];
    for (int k = 0; k < nb; ++k) g[k] = clampv (target (kBandHz[(size_t) k]) - g0, -36.0, 36.0);

    std::vector<double> J ((size_t) nf * kNumBands), res ((size_t) nf);
    for (int it = 0; it < 6; ++it)
    {
        std::fill (res.begin(), res.end(), 0.0);
        for (int k = 0; k < nb; ++k)
        {
            const Biquad q0 = section (k, g[k]), q1 = section (k, g[k] + 0.25);
            for (int j = 0; j < nf; ++j)
            {
                const double d0 = gainToDb (q0.magnitude (fs[(size_t) j], sr));
                res[(size_t) j] += d0;
                J[(size_t) j * kNumBands + (size_t) k] = (gainToDb (q1.magnitude (fs[(size_t) j], sr)) - d0) / 0.25;
            }
        }
        // normal equations (J^T J + lambda I) dg = J^T (tgt - res)
        double A[kNumBands][kNumBands + 1];
        for (int r = 0; r < nb; ++r)
        {
            for (int c = 0; c < nb; ++c)
            {
                double s = 0; for (int j = 0; j < nf; ++j) s += J[(size_t) j * kNumBands + (size_t) r] * J[(size_t) j * kNumBands + (size_t) c];
                A[r][c] = s + (r == c ? 1e-3 : 0.0);
            }
            double s = 0; for (int j = 0; j < nf; ++j) s += J[(size_t) j * kNumBands + (size_t) r] * (tgt[(size_t) j] - res[(size_t) j]);
            A[r][nb] = s;
        }
        for (int c = 0; c < nb; ++c)
        {
            int piv = c; for (int r = c + 1; r < nb; ++r) if (std::abs (A[r][c]) > std::abs (A[piv][c])) piv = r;
            if (piv != c) for (int k = 0; k <= nb; ++k) std::swap (A[c][k], A[piv][k]);
            if (std::abs (A[c][c]) < 1e-12) continue;
            for (int r = 0; r < nb; ++r)
            {
                if (r == c) continue;
                const double f = A[r][c] / A[c][c];
                for (int k = c; k <= nb; ++k) A[r][k] -= f * A[c][k];
            }
        }
        for (int k = 0; k < nb; ++k)
            if (std::abs (A[k][k]) > 1e-12) g[k] = sanitize (g[k] + A[k][nb] / A[k][k], -36.0, 36.0, g[k]);
    }
    a.ns = nb;
    for (int k = 0; k < nb; ++k) a.s[k] = section (k, g[k]);
    // safety: a feedback loop needs |H| < 1 everywhere
    double mx = std::max (a.magDb (0.5, sr), a.magDb (0.4999 * sr, sr));
    for (int i = 0; i < 96; ++i) mx = std::max (mx, a.magDb (10.0 * std::pow (0.499 * sr / 10.0, i / 95.0), sr));
    const double limit = 0.5 * std::min (tmax, -1e-4);
    if (mx > limit) a.gain *= dbToGain (limit - mx);
    return a;
}

inline double readFrac (const std::vector<double>& buf, size_t mask, size_t w, double delay)
{
    const int di = (int) delay; const double fr = delay - di;
    const double xm = buf[(w - di + 1) & mask], x0 = buf[(w - di) & mask], x1 = buf[(w - di - 1) & mask], x2 = buf[(w - di - 2) & mask];
    return xm * (-fr * (fr - 1) * (fr - 2) / 6.0) + x0 * ((fr + 1) * (fr - 1) * (fr - 2) / 2.0)
         + x1 * (-(fr + 1) * fr * (fr - 2) / 2.0) + x2 * ((fr + 1) * fr * (fr - 1) / 6.0);
}
inline double flush (double v) { return std::abs (v) < 1e-30 ? 0.0 : v; }

// =============================================================================================
// Feedback delay network
void fwht16 (double* v)
{
    for (int h = 1; h < 16; h <<= 1)
        for (int i = 0; i < 16; i += h << 1)
            for (int j = i; j < i + h; ++j) { const double a = v[j], b = v[j + h]; v[j] = a + b; v[j + h] = a - b; }
    for (int i = 0; i < 16; ++i) v[i] *= 0.25;
}
bool isPrime (int v) { if (v < 2) return false; for (int d = 2; (long long) d * d <= v; ++d) if (v % d == 0) return false; return true; }

Raws renderFdn (const P& p, int nRaw)
{
    constexpr int N = 16;
    const int n = p.n; const double sr = p.sr;
    Rng rng (subSeed (p, 1));
    const double lminMs = 6.0 * std::pow (50.0 / 6.0, p.size);
    int len[N]; int maxLen = 0;
    for (int i = 0; i < N; ++i)
    {
        int L = std::max (7, (int) std::lround (lminMs * std::pow (3.2, (i + rng.uniform (0.2, 0.8)) / N) * 0.001 * sr));
        for (;; ++L)
        {
            bool used = false; for (int k = 0; k < i; ++k) used = used || len[k] == L;
            if (! used && isPrime (L)) break;
        }
        len[i] = L; maxLen = std::max (maxLen, L);
    }
    Absorb ab[N];
    for (int i = 0; i < N; ++i) ab[i] = designAbsorb (p.t60, len[i], sr);

    // input diffuser: stages of (stratified random delays, polarity flips, shuffle, Hadamard)
    const int stages = 2 + (int) std::lround (2.0 * p.density);
    const double dtot = p.diffusion * lminMs * 1.5 * 0.001 * sr;
    const int Ld = (int) std::ceil (dtot) + 2;
    std::vector<std::array<double, N>> diff ((size_t) Ld), tmp ((size_t) Ld);
    for (auto& f : diff) f.fill (0.0);
    for (int c = 0; c < N; ++c) diff[0][(size_t) c] = rng.uniform() < 0.5 ? -0.25 : 0.25;
    auto shuffled = [&] { std::array<int, N> a; for (int i = 0; i < N; ++i) a[(size_t) i] = i; for (int i = N - 1; i > 0; --i) std::swap (a[(size_t) i], a[(size_t) (rng.next() % (uint64_t) (i + 1))]); return a; };
    for (int s = 0; s < stages; ++s)
    {
        const double Ds = dtot * std::pow (2.0, s) / (std::pow (2.0, stages) - 1.0);
        const auto strat = shuffled(); const auto perm = shuffled();
        int d[N]; double sign[N];
        for (int c = 0; c < N; ++c) { d[c] = (int) ((strat[(size_t) c] + rng.uniform()) / N * Ds); sign[c] = rng.uniform() < 0.5 ? -1.0 : 1.0; }
        for (auto& f : tmp) f.fill (0.0);
        for (int t = 0; t < Ld; ++t)
            for (int c = 0; c < N; ++c)
                if (diff[(size_t) t][(size_t) c] != 0.0 && t + d[c] < Ld) tmp[(size_t) (t + d[c])][(size_t) perm[(size_t) c]] += sign[c] * diff[(size_t) t][(size_t) c];
        for (int t = 0; t < Ld; ++t) fwht16 (tmp[(size_t) t].data());
        diff.swap (tmp);
    }

    // modulation of every second line
    double depth = p.modulation * 12.0 * sr / 48000.0;
    double rate[N], phase[N], md[N];
    for (int i = 0; i < N; ++i)
    {
        rate[i] = kTwoPi * rng.uniform (0.15, 1.3) / sr; phase[i] = rng.uniform (0.0, kTwoPi);
        md[i] = (i & 1) ? std::min (depth, (len[i] - 4) * 0.25) : 0.0;
    }
    // output taps: orthogonal sign patterns, channel-specific read positions inside the lines
    std::vector<std::array<int, N>> off ((size_t) nRaw); std::vector<std::array<double, N>> sg ((size_t) nRaw);
    double lineSign[N]; for (int i = 0; i < N; ++i) lineSign[i] = rng.uniform() < 0.5 ? -1.0 : 1.0;
    for (int j = 0; j < nRaw; ++j)
    {
        int mn = 1 << 30;
        for (int i = 0; i < N; ++i)
        {
            off[(size_t) j][(size_t) i] = (int) (rng.uniform (0.0, 0.5) * len[i]); mn = std::min (mn, off[(size_t) j][(size_t) i]);
            int bits = j & i, par = 0; while (bits) { par ^= bits & 1; bits >>= 1; }
            sg[(size_t) j][(size_t) i] = lineSign[i] * (j < N ? (par ? -1.0 : 1.0) : (rng.uniform() < 0.5 ? -1.0 : 1.0));
        }
        for (int i = 0; i < N; ++i) off[(size_t) j][(size_t) i] -= mn;
    }

    const size_t bufSize = (size_t) nextPow2 (maxLen + (int) depth + 8), mask = bufSize - 1;
    std::vector<std::vector<double>> dl ((size_t) N, std::vector<double> (bufSize, 0.0));
    Raws out ((size_t) nRaw, std::vector<float> ((size_t) n));
    const auto perm = shuffled();
    size_t w = bufSize;
    double y[N], v[N];
    for (int t = 0; t < n; ++t, ++w)
    {
        for (int i = 0; i < N; ++i)
        {
            double d;
            if (md[i] > 0) { d = readFrac (dl[(size_t) i], mask, w, len[i] + md[i] * std::sin (phase[i])); phase[i] += rate[i]; }
            else d = dl[(size_t) i][(w - (size_t) len[i]) & mask];
            y[i] = ab[i].process (d);
        }
        for (int i = 0; i < N; ++i) v[i] = y[perm[(size_t) i]];
        fwht16 (v);
        for (int i = 0; i < N; ++i) dl[(size_t) i][w & mask] = flush (v[i] + (t < Ld ? diff[(size_t) t][(size_t) i] : 0.0));
        for (int j = 0; j < nRaw; ++j)
        {
            double acc = 0;
            for (int i = 0; i < N; ++i) acc += sg[(size_t) j][(size_t) i] * dl[(size_t) i][(w - (size_t) off[(size_t) j][(size_t) i]) & mask];
            out[(size_t) j][(size_t) t] = (float) acc;
        }
    }
    return out;
}

// =============================================================================================
// Band noise engine: white Gaussian noise (optionally sparse at the start), split into octave bands,
// each band multiplied by its own envelope.
using EnvFn = std::function<void (int band, std::vector<float>& env)>;

Raws renderBandNoise (const P& p, int nRaw, uint64_t salt, const EnvFn& envFn, const std::vector<float>* startProb = nullptr)
{
    const int n = p.n;
    Raws out ((size_t) nRaw, std::vector<float> ((size_t) n, 0.0f));
    const bool cache = (double) n * kNumBands <= 2.0e7;
    std::vector<std::vector<float>> envs;
    if (cache) { envs.resize (kNumBands); for (int b = 0; b < kNumBands; ++b) { envs[(size_t) b].assign ((size_t) n, 0.0f); envFn (b, envs[(size_t) b]); } }
    std::vector<float> white ((size_t) n), env;
    for (int j = 0; j < nRaw; ++j)
    {
        Rng rng (subSeed (p, salt + 1000ull * (uint64_t) (j + 1)));
        for (int i = 0; i < n; ++i)
        {
            double g = rng.gaussian();
            if (startProb && i < (int) startProb->size())
            {
                const double pr = (*startProb)[(size_t) i];
                g = rng.uniform() < pr ? g / std::sqrt (pr) : 0.0;
            }
            white[(size_t) i] = (float) g;
        }
        auto bands = splitOctaveBands (white.data(), n, p.sr);
        auto& o = out[(size_t) j];
        for (int b = 0; b < kNumBands; ++b)
        {
            if (! cache) { env.assign ((size_t) n, 0.0f); envFn (b, env); }
            const auto& e = cache ? envs[(size_t) b] : env; const auto& x = bands[(size_t) b];
            for (int i = 0; i < n; ++i) o[(size_t) i] += x[(size_t) i] * e[(size_t) i];
        }
    }
    return out;
}

void fillExp (std::vector<float>& env, double t60, double sr, int from = 0)
{
    const double k = std::exp (-std::log (1000.0) / (t60 * sr));
    double g = 1.0;
    for (size_t i = (size_t) std::max (0, from); i < env.size(); ++i) { env[i] = (float) g; g *= k; if (g < 1e-30) g = 0; }
}

Raws renderNoise (const P& p, int nRaw)
{
    // echo density grows quadratically (like in a room) from a sparse start to fully dense at tMix
    const double tMix = 0.002 + 0.25 * (1.0 - p.density) * (1.0 - p.density) * (0.3 + p.size);
    const double pmin = std::min (1.0, (150.0 + 4000.0 * p.diffusion * p.diffusion) / p.sr);
    std::vector<float> prob ((size_t) std::min (p.n, (int) (tMix * p.sr)));
    for (size_t i = 0; i < prob.size(); ++i) { const double u = i / (tMix * p.sr); prob[i] = (float) std::min (1.0, pmin + u * u); }
    return renderBandNoise (p, nRaw, 2, [&] (int b, std::vector<float>& e) { fillExp (e, p.t60[(size_t) b], p.sr); }, &prob);
}

// =============================================================================================
// Modal engine: sum of exponentially damped cosines, synthesised in the frequency domain. Every mode is a
// Lorentzian 0.5 / (alpha + j (w - wk)), evaluated on +-B Hz around its frequency with a Hann taper. The
// taper only smooths the attack of each mode over about 1/B seconds; decay and frequency are exact. Modes
// are grouped by the FFT size their decay needs.
struct ModeSet
{
    std::vector<float> f, alpha;                 // Hz, 1/s (amplitude decay rate)
    std::vector<std::vector<float>> amp;         // [raw][mode]
    void init (int nRaw) { amp.assign ((size_t) nRaw, {}); }
    size_t size() const { return f.size(); }
};

Raws renderModes (const ModeSet& ms, int nRaw, int n, double sr)
{
    Raws out ((size_t) nRaw, std::vector<float> ((size_t) n, 0.0f));
    const int M = (int) ms.size();
    if (M == 0) return out;
    const int nCap = nextPow2 (n + (int) (0.03 * sr));
    std::map<int, std::vector<int>> groups;
    double secSum = 0;
    for (int k = 0; k < M; ++k)
    {
        const double t60 = std::log (1000.0) / std::max (1e-3f, ms.alpha[(size_t) k]);
        const int N = clampv (nextPow2 ((int) std::min (1.0e9, sr * (1.25 * t60 + 0.03))), 4096, nCap);
        groups[N].push_back (k); secSum += N / sr;
    }
    const double B = clampv (8.0e7 / (2.0 * secSum), 50.0, 600.0);       // half-width in Hz
    const int shift = (int) std::lround (sr / B);
    std::vector<float> lr, li, y;
    std::vector<std::complex<float>> spec;
    for (auto& [N, idx] : groups)
    {
        FFTf fft (N);
        const int W = std::max (2, (int) std::ceil (B * N / sr)), nb = N / 2 + 1;
        std::vector<float> tw ((size_t) 2 * W + 2);
        for (int i = 0; i < 2 * W + 2; ++i) { const double d = (i - W - 0.5) / (W + 1.0); tw[(size_t) i] = (float) (0.5 + 0.5 * std::cos (kPi * clampv (d, -1.0, 1.0))); }
        lr.resize ((size_t) 2 * W + 2); li.resize ((size_t) 2 * W + 2);
        const int batch = clampv ((int) (6.0e6 / nb), 1, nRaw);
        y.resize ((size_t) N); spec.resize ((size_t) nb);
        for (int j0 = 0; j0 < nRaw; j0 += batch)
        {
            const int jn = std::min (batch, nRaw - j0);
            std::vector<std::vector<float>> re ((size_t) jn, std::vector<float> ((size_t) nb, 0.0f)), im = re;
            const float binW = (float) (kTwoPi * sr / N);
            for (int k : idx)
            {
                const double kc = ms.f[(size_t) k] * (double) N / sr;
                const int k0 = (int) std::floor (kc) - W;
                const int i0 = std::max (0, 1 - k0), i1 = std::min (2 * W + 2, nb - 1 - k0);
                if (i1 <= i0) continue;
                const float al = ms.alpha[(size_t) k], d0 = (float) ((k0 - kc) * binW), c = (float) (0.5 * sr);
                for (int i = i0; i < i1; ++i)
                {
                    const float dw = d0 + i * binW;
                    const float g = c * tw[(size_t) i] / (al * al + dw * dw);
                    lr[(size_t) i] = al * g; li[(size_t) i] = -dw * g;
                }
                for (int j = 0; j < jn; ++j)
                {
                    const float a = ms.amp[(size_t) (j0 + j)][(size_t) k];
                    if (a == 0.0f) continue;
                    float* r = re[(size_t) j].data() + k0; float* q = im[(size_t) j].data() + k0;
                    for (int i = i0; i < i1; ++i) { r[i] += a * lr[(size_t) i]; q[i] += a * li[(size_t) i]; }
                }
            }
            for (int j = 0; j < jn; ++j)
            {
                for (int b = 0; b < nb; ++b) spec[(size_t) b] = { re[(size_t) j][(size_t) b], im[(size_t) j][(size_t) b] };
                fft.inverseReal (spec.data(), y.data());
                auto& o = out[(size_t) (j0 + j)];
                const int lim = std::min (n, N - shift);
                for (int t = 0; t < lim; ++t) o[(size_t) t] += y[(size_t) ((t - shift + N) % N)];
            }
        }
    }
    const int fade = std::min (n, shift / 2);
    for (auto& o : out) for (int t = 0; t < fade; ++t) o[(size_t) t] *= raisedCos ((t + 0.5) / fade);
    return out;
}

Raws renderRoomModes (const P& p, int nRaw)
{
    Rng rng (subSeed (p, 3));
    const double V = 30.0 * std::pow (20000.0 / 30.0, p.size), asp = 1.0 + 1.5 * p.character;
    const double rx = 1.31 * asp, ry = 1.13 * (1.0 + 0.6 * (asp - 1.0));
    const double h = std::cbrt (V / (rx * ry));
    const double L[3] = { rx * h, ry * h, h };
    const double S = 2.0 * (L[0] * L[1] + L[1] * L[2] + L[0] * L[2]), E = 4.0 * (L[0] + L[1] + L[2]);
    const double fmax = std::min (18000.0, 0.45 * p.sr);
    const int K = 3000 + (int) (12000 * p.density);
    auto count = [&] (double f) { const double x = f / kC; return 4.0 * kPi * V / 3.0 * x * x * x + kPi * S / 4.0 * x * x + E / 8.0 * x; };
    auto dens = [&] (double f) { return 4.0 * kPi * V * f * f / (kC * kC * kC) + kPi * S * f / (2.0 * kC * kC) + E / (8.0 * kC); };
    double lo = 10.0, hi = fmax;
    if (count (fmax) > K / 2) { for (int i = 0; i < 50; ++i) { const double m = 0.5 * (lo + hi); (count (m) > K / 2 ? hi : lo) = m; } }
    const double fc = hi;

    const double q = p.character2;
    double src[3]; std::vector<std::array<double, 3>> rcv ((size_t) nRaw);
    for (int a = 0; a < 3; ++a)
    {
        src[a] = (1.0 - q) * rng.uniform (0.3, 0.42) + q * rng.uniform (0.02, 0.07);
        for (int j = 0; j < nRaw; ++j)
        {
            const double centre = rng.uniform (0.2, 0.8), corner = rng.uniform() < 0.5 ? rng.uniform (0.02, 0.1) : rng.uniform (0.9, 0.98);
            rcv[(size_t) j][(size_t) a] = (1.0 - q) * centre + q * corner;
        }
    }
    ModeSet ms; ms.init (nRaw);
    auto addMode = [&] (double f, double weight, const double* amps)
    {
        ms.f.push_back ((float) f);
        ms.alpha.push_back ((float) (std::log (1000.0) / p.t60At (f) * clampv (1.0 + 0.05 * rng.gaussian(), 0.85, 1.15)));
        for (int j = 0; j < nRaw; ++j) ms.amp[(size_t) j].push_back ((float) (weight * amps[j]));
    };
    std::vector<double> amps ((size_t) nRaw);
    const int mx = (int) (2.0 * fc * L[0] / kC) + 1, my = (int) (2.0 * fc * L[1] / kC) + 1, mz = (int) (2.0 * fc * L[2] / kC) + 1;
    for (int ix = 0; ix <= mx; ++ix)
        for (int iy = 0; iy <= my; ++iy)
            for (int iz = 0; iz <= mz; ++iz)
            {
                if (ix + iy + iz == 0) continue;
                double f = 0.5 * kC * std::sqrt ((ix / L[0]) * (ix / L[0]) + (iy / L[1]) * (iy / L[1]) + (iz / L[2]) * (iz / L[2]));
                if (f >= fc || f < 15.0) continue;
                f *= 1.0 + 0.002 * rng.gaussian();
                const double ps = std::cos (kPi * ix * src[0]) * std::cos (kPi * iy * src[1]) * std::cos (kPi * iz * src[2]);
                for (int j = 0; j < nRaw; ++j)
                    amps[(size_t) j] = ps * std::cos (kPi * ix * rcv[(size_t) j][0]) * std::cos (kPi * iy * rcv[(size_t) j][1]) * std::cos (kPi * iz * rcv[(size_t) j][2]);
                addMode (f, 1.0 / std::sqrt (dens (f)), amps.data());
            }
    const int Ks = K - (int) ms.size();
    if (fc < fmax * 0.98 && Ks > 0)
    {
        const double lg = std::log (fmax / fc);
        for (int k = 0; k < Ks; ++k)
        {
            const double f = (k & 1) ? rng.uniform (fc, fmax) : fc * std::exp (rng.uniform() * lg);
            const double ns = 0.5 * Ks / (fmax - fc) + 0.5 * Ks / (f * lg);
            for (int j = 0; j < nRaw; ++j) amps[(size_t) j] = 0.125 * rng.gaussian();
            addMode (f, 1.0 / std::sqrt (ns), amps.data());
        }
    }
    return renderModes (ms, nRaw, p.n, p.sr);
}

Raws renderPlate (const P& p, int nRaw)
{
    Rng rng (subSeed (p, 4));
    const double Lx = 2.0 * std::pow (2.0, p.size - 0.5), Ly = 0.53 * Lx;
    const double h = 0.0003 * std::pow (1.0 / 0.3, p.character);            // thickness in m
    const double kappa = h * 5300.0 / std::sqrt (12.0);                    // sqrt (D / (rho h)) for steel
    const double fmax = std::min (20000.0, 0.45 * p.sr), c0 = 0.5 * kPi * kappa;
    const int mMax = (int) (Lx * std::sqrt (fmax / c0)) + 1, nMax = (int) (Ly * std::sqrt (fmax / c0)) + 1;
    // count first, then thin out to the budget
    long long total = 0;
    for (int m = 1; m <= mMax; ++m)
        for (int k = 1; k <= nMax; ++k) { const double f = c0 * (m * m / (Lx * Lx) + k * k / (Ly * Ly)); if (f >= fmax) break; if (f >= 30.0) ++total; }
    double keep = 0.3 + 0.7 * p.density;
    if (total * keep > 30000.0) keep = 30000.0 / total;

    const double xd = 0.371 + rng.uniform (-0.03, 0.03), yd = 0.433 + rng.uniform (-0.03, 0.03);
    std::vector<double> xp ((size_t) nRaw), yp ((size_t) nRaw);
    auto fold = [] (double v) { v = std::abs (v); v = std::fmod (v, 2.0); if (v > 1.0) v = 2.0 - v; return clampv (v, 0.04, 0.96); };
    for (int j = 0; j < nRaw; ++j)
    {
        const double r = 0.08 + 0.45 * p.character2 * rng.uniform (0.7, 1.0), th = rng.uniform (0.0, kTwoPi);
        xp[(size_t) j] = fold (xd + r * std::cos (th)); yp[(size_t) j] = fold (yd + 2.0 * r * std::sin (th) * 0.53);
    }
    ModeSet ms; ms.init (nRaw);
    for (int m = 1; m <= mMax; ++m)
        for (int k = 1; k <= nMax; ++k)
        {
            double f = c0 * (m * m / (Lx * Lx) + k * k / (Ly * Ly));
            if (f >= fmax) break;
            if (f < 30.0 || rng.uniform() >= keep) continue;
            f *= 1.0 + 0.002 * rng.gaussian();
            const double drive = std::sin (kPi * m * xd) * std::sin (kPi * k * yd);
            // user decay + thermoelastic/radiation losses growing with frequency
            const double alpha = std::log (1000.0) * (1.0 / p.t60At (f) * clampv (1.0 + 0.08 * rng.gaussian(), 0.75, 1.25) + (f / 16000.0) * (f / 16000.0) / 3.0);
            ms.f.push_back ((float) f); ms.alpha.push_back ((float) alpha);
            for (int j = 0; j < nRaw; ++j)
                ms.amp[(size_t) j].push_back ((float) (drive * std::sin (kPi * m * xp[(size_t) j]) * std::sin (kPi * k * yp[(size_t) j])));
        }
    return renderModes (ms, nRaw, p.n, p.sr);
}

// =============================================================================================
// Spring: dispersive loops after Valimaki / Parker / Abel.
std::vector<float> renderSpring (const P& p, double td, double fc, double a, int M, double hfLevel)
{
    const int n = p.n; const double sr = p.sr;
    const int K = std::max (1, (int) std::lround (sr / (2.0 * fc)));
    const double fcEff = std::min (sr / (2.0 * K) * 0.93, 0.45 * sr);
    const int L = std::max (1, (int) std::lround (td * sr - K * M * (1.0 - a) / (1.0 + a)));
    Absorb ab = designAbsorb (p.t60, td * sr, sr);
    Biquad lp[3] = { Biquad::lowpass (sr, fcEff, 0.5176), Biquad::lowpass (sr, fcEff, 0.7071), Biquad::lowpass (sr, fcEff, 1.9319) };
    std::vector<double> st ((size_t) M * (size_t) K, 0.0), dl ((size_t) L, 0.0);

    const int Mh = 2 * M; const double ah = -0.6;
    const double tdh = td / 2.3;
    const int Lh = std::max (1, (int) std::lround (tdh * sr - Mh * 0.25));
    Absorb abh = designAbsorb (p.t60, tdh * sr, sr);
    std::vector<double> sth ((size_t) Mh, 0.0), dlh ((size_t) Lh, 0.0);
    Biquad hpH = Biquad::highpass (sr, std::min (0.5 * fcEff, 0.4 * sr), 0.7071), dc = Biquad::highpass (sr, 55.0, 0.7071);

    std::vector<float> out ((size_t) n);
    int kIdx = 0, dIdx = 0, hIdx = 0;
    for (int t = 0; t < n; ++t)
    {
        const double x = t == 0 ? 1.0 : 0.0;
        // low-frequency chirps: stretched allpass cascade, band-limited to the transition frequency
        double u = x - ab.process (dl[(size_t) dIdx]);
        double* s = st.data() + kIdx;
        for (int m = 0; m < M; ++m, s += K) { const double old = *s, v = u - a * old; u = a * v + old; *s = v; }
        for (auto& f : lp) u = f.process (u);
        u = flush (u);
        dl[(size_t) dIdx] = u;
        // high-frequency chirps: plain first-order allpass cascade with the opposite dispersion
        double uh = x - 0.7 * abh.process (dlh[(size_t) hIdx]);
        for (int m = 0; m < Mh; ++m) { const double old = sth[(size_t) m], v = uh - ah * old; uh = ah * v + old; sth[(size_t) m] = v; }
        uh = flush (uh);
        dlh[(size_t) hIdx] = uh;
        out[(size_t) t] = (float) dc.process (u + hfLevel * hpH.process (uh));
        if (++kIdx == K) kIdx = 0;
        if (++dIdx == L) dIdx = 0;
        if (++hIdx == Lh) hIdx = 0;
    }
    return out;
}

Raws renderSprings (const P& p, int nRaw)
{
    Rng rng (subSeed (p, 5));
    const int nS = clampv (nRaw, 3, 8);
    const double base = 0.025 + 0.050 * p.size;
    std::vector<std::vector<float>> springs;
    for (int s = 0; s < nS; ++s)
    {
        const double td = base * (0.85 + 0.42 * (s + rng.uniform (0.0, 0.6)) / nS);
        const double fc = 4300.0 * rng.uniform (0.9, 1.12);
        const double a = clampv (0.45 + 0.35 * p.character + rng.uniform (-0.02, 0.02), 0.3, 0.85);
        const int M = 60 + (int) (80 * p.character) + (int) rng.uniform (0, 10);
        springs.push_back (renderSpring (p, td, fc, a, M, 0.02 + 0.3 * p.character2 * p.character2));
    }
    // orthogonal (Householder) combinations: every output is dominated by different springs
    Raws out ((size_t) nRaw, std::vector<float> ((size_t) p.n, 0.0f));
    for (int j = 0; j < nRaw; ++j)
        for (int s = 0; s < nS; ++s)
        {
            double w = 2.0 / nS - (s == j % nS ? 1.0 : 0.0);
            if (j >= nS && ((s + j / nS) & 1)) w = -w;
            for (int i = 0; i < p.n; ++i) out[(size_t) j][(size_t) i] += (float) w * springs[(size_t) s][(size_t) i];
        }
    return out;
}

// =============================================================================================
Raws renderTape (const P& p, int nRaw)
{
    const int n = p.n; const double sr = p.sr;
    const double Ts = tapeTime (p) * sr;
    Raws out ((size_t) nRaw, std::vector<float> ((size_t) n));
    for (int j = 0; j < nRaw; ++j)
    {
        Rng rng (subSeed (p, 6 + 100ull * (uint64_t) j));
        Absorb ab = designAbsorb (p.t60, Ts, sr);
        const double c = p.character;
        Biquad hp = Biquad::highpass (sr, 60.0 + 70.0 * c, 0.7071), lp = Biquad::lowpass (sr, std::min (0.45 * sr, 10000.0 - 6500.0 * c), 0.6);
        // head bump: only as far as the loop stays below unity gain there (it vanishes for very long decays)
        Biquad bump = Biquad::peak (sr, 110.0, 0.8, clampv (-0.3 - ab.magDb (110.0, sr), 0.0, 3.0 * c));
        // allpass diffusers: the smear grows with every repeat
        const double apMs[3] = { 2.3, 3.7, 5.9 };
        std::vector<double> apBuf[3]; int apIdx[3] = { 0, 0, 0 };
        for (int k = 0; k < 3; ++k) apBuf[k].assign ((size_t) std::max (1, (int) (apMs[k] * rng.uniform (0.8, 1.25) * 0.001 * sr)), 0.0);
        const double apG = 0.62 * p.diffusion;
        const double hw[3] = { 0.5 * p.character2, 0.7 * p.character2, 1.0 }, hf[3] = { 1.0 / 3.0, 2.0 / 3.0, 1.0 };
        const double norm = 1.0 / (hw[0] + hw[1] + hw[2]);
        const double depth = c * 0.0025 * Ts;
        double ph1 = rng.uniform (0, kTwoPi), ph2 = rng.uniform (0, kTwoPi), ph3 = rng.uniform (0, kTwoPi);
        const double r1 = kTwoPi * rng.uniform (0.4, 1.1) / sr, r2 = kTwoPi * rng.uniform (5.0, 9.0) / sr, r3 = kTwoPi * rng.uniform (0.07, 0.2) / sr;
        const size_t size = (size_t) nextPow2 ((int) (Ts * 1.02 + depth * 2 + 16)), mask = size - 1;
        std::vector<double> dl (size, 0.0);
        size_t w = size;
        for (int t = 0; t < n; ++t, ++w)
        {
            const double mod = depth * (0.6 * std::sin (ph1) + 0.15 * std::sin (ph2) + 0.4 * std::sin (ph3));
            ph1 += r1; ph2 += r2; ph3 += r3;
            double s = 0;
            for (int k = 0; k < 3; ++k)
                if (hw[k] > 0) s += hw[k] * readFrac (dl, mask, w, std::max (3.0, hf[k] * (Ts + mod)));
            double y = bump.process (lp.process (hp.process (s * norm)));
            for (int k = 0; k < 3; ++k)
            {
                auto& b = apBuf[k]; const double old = b[(size_t) apIdx[k]], v = y - apG * old;
                y = apG * v + old; b[(size_t) apIdx[k]] = v;
                if (++apIdx[k] == (int) b.size()) apIdx[k] = 0;
            }
            out[(size_t) j][(size_t) t] = (float) y;
            dl[w & mask] = flush ((t == 0 ? 1.0 : 0.0) + ab.process (y));
        }
    }
    return out;
}

// =============================================================================================
void addSinc (std::vector<float>& x, double pos, double amp)
{
    const int c = (int) std::floor (pos); const double fr = pos - c;
    for (int k = -7; k <= 8; ++k)
    {
        const int i = c + k; if (i < 0 || i >= (int) x.size()) continue;
        const double d = k - fr, win = 0.5 + 0.5 * std::cos (kPi * clampv (d / 8.5, -1.0, 1.0));
        x[(size_t) i] += (float) (amp * win * (std::abs (d) < 1e-9 ? 1.0 : std::sin (kPi * d) / (kPi * d)));
    }
}

Raws renderChamber (const P& p, int nRaw)
{
    const int n = p.n; const double sr = p.sr;
    Rng rng (subSeed (p, 7));
    const double sc = 0.6 + 1.4 * p.size;
    const double L[3] = { 3.6 * sc, 2.7 * sc, 2.2 * sc };
    const double V = L[0] * L[1] * L[2], S = 2.0 * (L[0] * L[1] + L[1] * L[2] + L[0] * L[2]);
    const double beta = clampv (std::exp (-std::log (1000.0) * 4.0 * V / (kC * S * p.t60[4]) * 0.5), 0.3, 0.98);
    double te = clampv ((0.03 + 0.05 * (1.0 - p.density)) * sc, 0.015, 0.12);
    te = std::min (te, 0.5 * n / sr);
    const double src[3] = { L[0] * rng.uniform (0.18, 0.28), L[1] * rng.uniform (0.26, 0.36), L[2] * rng.uniform (0.36, 0.48) };

    // dense tail (all raws), envelope starts at 0
    Raws tail = renderBandNoise (p, nRaw, 8, [&] (int b, std::vector<float>& e) { fillExp (e, p.t60[(size_t) b], sr); });
    Raws out ((size_t) nRaw, std::vector<float> ((size_t) n, 0.0f));
    const int w0 = (int) (0.5 * te * sr), w1 = std::max (w0 + 1, (int) (te * sr));
    double eImg = 0, eTail = 0;
    for (int j = 0; j < nRaw; ++j)
    {
        double rc[3]; for (int a = 0; a < 3; ++a) rc[a] = L[a] * rng.uniform (0.35, 0.8);
        const double rd = std::sqrt ((src[0] - rc[0]) * (src[0] - rc[0]) + (src[1] - rc[1]) * (src[1] - rc[1]) + (src[2] - rc[2]) * (src[2] - rc[2]));
        const double rmax = kC * te + rd;
        int R[3]; for (int a = 0; a < 3; ++a) R[a] = (int) std::ceil (rmax / (2.0 * L[a])) + 1;
        auto& o = out[(size_t) j];
        for (int ix = -R[0]; ix <= R[0]; ++ix)
            for (int iy = -R[1]; iy <= R[1]; ++iy)
                for (int iz = -R[2]; iz <= R[2]; ++iz)
                    for (int q = 0; q < 8; ++q)
                    {
                        const int qx = q & 1, qy = (q >> 1) & 1, qz = (q >> 2) & 1;
                        const double dx = (1 - 2 * qx) * src[0] + 2.0 * ix * L[0] - rc[0], dy = (1 - 2 * qy) * src[1] + 2.0 * iy * L[1] - rc[1], dz = (1 - 2 * qz) * src[2] + 2.0 * iz * L[2] - rc[2];
                        const double r = std::sqrt (dx * dx + dy * dy + dz * dz);
                        if (r > rmax) continue;
                        const int refl = std::abs (2 * ix - qx) + std::abs (2 * iy - qy) + std::abs (2 * iz - qz);
                        const double jit = refl > 0 ? rng.gaussian() * p.diffusion * 0.00015 * refl : 0.0;
                        const double t = std::max (0.0, (r - rd) / kC + jit);
                        addSinc (o, t * sr + 8.0, std::pow (beta, refl) * rd / std::max (r, 0.2));
                    }
        // all-positive image sources pile up energy below the first room mode: remove it
        Biquad hp = Biquad::highpass (sr, kC / (2.0 * L[0]), 0.7071);
        hp.processBlock (o.data(), std::min (n, w1 + (int) (0.05 * sr)));
        for (int i = w0; i < std::min (w1, n); ++i) { eImg += (double) o[(size_t) i] * o[(size_t) i]; eTail += (double) tail[(size_t) j][(size_t) i] * tail[(size_t) j][(size_t) i]; }
    }
    const double g = eTail > 0 && eImg > 0 ? std::sqrt (eImg / eTail) : 1.0;
    for (int j = 0; j < nRaw; ++j)
        for (int i = 0; i < n; ++i)
        {
            const double u = clampv ((double) (i - w0) / (w1 - w0), 0.0, 1.0);
            out[(size_t) j][(size_t) i] = (float) (out[(size_t) j][(size_t) i] * std::cos (0.5 * kPi * u) + g * tail[(size_t) j][(size_t) i] * std::sin (0.5 * kPi * u));
        }
    return out;
}

// =============================================================================================
Raws renderImpossible (const P& p, int nRaw)
{
    const int shape = impossibleShape (p), n = p.n;
    const double sr = p.sr, c2 = p.character2, tMax = p.maxT60;
    auto env = [&] (int b, std::vector<float>& e)
    {
        const double T = std::min (p.t60[(size_t) b], tMax);
        switch (shape)
        {
            case 0:     // reverse: exponential rise, all bands culminate together, short release
            {
                const double range = 30.0 + 60.0 * c2, t0 = tMax - T, rel = 0.02;
                for (int i = 0; i < n; ++i)
                {
                    const double t = i / sr;
                    if (t < t0) continue;
                    e[(size_t) i] = t <= tMax ? (float) (std::pow (10.0, -range * (1.0 - (t - t0) / T) / 20.0) * raisedCos ((t - t0) / 0.01))
                                              : 1.0f - raisedCos ((t - tMax) / rel);
                }
                break;
            }
            case 1:     // linear / power-law decay that really ends
            {
                const double pw = 0.5 + 1.5 * c2;
                for (int i = 0; i < n; ++i) { const double u = 1.0 - i / (sr * T); if (u <= 0) break; e[(size_t) i] = (float) std::pow (u, pw); }
                break;
            }
            case 2:     // two-stage decay: fast start, long quiet second slope
            {
                std::vector<float> slow (e.size());
                fillExp (e, 0.3 * T, sr); fillExp (slow, 2.0 * T, sr);
                const float lvl = (float) dbToGain (-(8.0 + 24.0 * c2));
                for (int i = 0; i < n; ++i) e[(size_t) i] += lvl * slow[(size_t) i];
                break;
            }
            case 3:     // bloom: grows, then is cut
            {
                const double pw = 1.0 + 3.0 * c2, t0 = tMax - T, rel = 0.03;
                for (int i = 0; i < n; ++i)
                {
                    const double t = i / sr;
                    if (t < t0) continue;
                    e[(size_t) i] = t <= tMax ? (float) std::pow ((t - t0) / T, pw) : 1.0f - raisedCos ((t - tMax) / rel);
                }
                break;
            }
            default:    // shimmer: successive generations of the tail are shifted up by an interval
            {
                const double shift = c2 < 1.0 / 3.0 ? 1.0 : (c2 > 2.0 / 3.0 ? 7.0 / 12.0 : 0.79);
                const int stages = (int) std::ceil (6.5 / shift);
                const double tau = 0.15 * p.t60[4];
                std::vector<double> w ((size_t) stages + 1), pk ((size_t) stages + 1);
                for (int s = 0; s <= stages; ++s)
                {
                    const double u = (b - 3.0 - s * shift) / 1.3;
                    w[(size_t) s] = std::exp (-0.5 * u * u) * std::pow (0.85, s) * std::pow (2.0, -0.5 * (b - 3));   // equal energy per octave
                    pk[(size_t) s] = s == 0 ? 1.0 : std::pow ((double) s, (double) s) * std::exp (-(double) s);    // max of x^s e^-x
                }
                const int step = 16;      // the envelope is slow: evaluate on a coarse grid
                double prev = 0, next = 0;
                for (int i = 0; i < n; ++i)
                {
                    if (i % step == 0)
                    {
                        auto at = [&] (int k)
                        {
                            const double t = k / sr, x = t / tau; double sum = 0, xp = 1.0;
                            for (int s = 0; s <= stages; ++s) { const double v = w[(size_t) s] * xp * std::exp (-x) / pk[(size_t) s]; sum += v * v; xp *= x; }
                            return std::sqrt (sum) * std::pow (10.0, -3.0 * t / T);
                        };
                        prev = i == 0 ? at (0) : next; next = at (i + step);
                    }
                    e[(size_t) i] = (float) (prev + (next - prev) * (i % step) / step);
                }
                break;
            }
        }
    };
    return renderBandNoise (p, nRaw, 9, env);
}

int findOnsetOf (const AudioBuffer& x, int n)
{
    float pk = 0;
    for (auto& c : x.ch) for (int i = 0; i < std::min (n, (int) c.size()); ++i) if (std::isfinite (c[(size_t) i])) pk = std::max (pk, std::abs (c[(size_t) i]));
    if (! (pk > 0)) return 0;
    for (int i = 0; i < n; ++i)
        for (auto& c : x.ch) if (i < (int) c.size() && std::abs (c[(size_t) i]) >= 0.1f * pk) return i;
    return 0;
}

} // namespace

// =============================================================================================
AudioBuffer designIr (const DesignParams& params)
{
    const P p = sanitizeParams (params);
    const int nRaw = p.channels + 1, n = p.n;
    Raws raws;
    switch (p.method)
    {
        case DesignMethod::Noise:      raws = renderNoise (p, nRaw); break;
        case DesignMethod::Modal:      raws = renderRoomModes (p, nRaw); break;
        case DesignMethod::Spring:     raws = renderSprings (p, nRaw); break;
        case DesignMethod::Plate:      raws = renderPlate (p, nRaw); break;
        case DesignMethod::TapeEcho:   raws = renderTape (p, nRaw); break;
        case DesignMethod::Chamber:    raws = renderChamber (p, nRaw); break;
        case DesignMethod::Impossible: raws = renderImpossible (p, nRaw); break;
        case DesignMethod::Fdn:
        default:                       raws = renderFdn (p, nRaw); break;
    }
    // equalise the raw signals' energies, then mix: raw 0 is common to all channels
    for (auto& r : raws)
    {
        double e = 0; for (auto& v : r) { if (! std::isfinite (v)) v = 0.0f; e += (double) v * v; }
        if (e > 1e-30) { const float g = (float) (1.0 / std::sqrt (e)); for (auto& v : r) v *= g; }
    }
    AudioBuffer out (p.channels, p.pre + n, p.sr);
    const double th = 0.5 * kPi * std::min (p.width, 1.0), cm = std::cos (th), cu = std::sin (th);
    const double anti = 0.5 * std::max (0.0, p.width - 1.0);
    BandArray tilt;
    for (int b = 0; b < kNumBands; ++b) tilt[(size_t) b] = dbToGain ((p.brightness - 0.5) * 6.0 * (b - 4));
    const int fade = std::min (n / 4, (int) (0.05 * p.sr) + n / 20);
    std::vector<float> tmp ((size_t) n);
    for (int c = 0; c < p.channels; ++c)
    {
        const auto& common = raws[0]; const auto& own = raws[(size_t) c + 1];
        const int partner = (c ^ 1) < p.channels ? (c ^ 1) : -1;
        for (int i = 0; i < n; ++i)
        {
            double v = cu * own[(size_t) i];
            if (anti > 0 && partner >= 0) v -= anti * raws[(size_t) partner + 1][(size_t) i];
            tmp[(size_t) i] = (float) (cm * common[(size_t) i] + v);
        }
        if (p.brightness != 0.5) applyBandGains (tmp.data(), n, p.sr, tilt);
        for (int i = 0; i < fade; ++i) tmp[(size_t) (n - 1 - i)] *= raisedCos ((i + 0.5) / fade);
        std::copy (tmp.begin(), tmp.end(), out.ch[(size_t) c].begin() + p.pre);
    }
    for (auto& ch : out.ch) for (auto& v : ch) if (! std::isfinite (v)) v = 0.0f;
    const double e = out.energy() / p.channels;
    if (e > 1e-30) out.applyGain ((float) (1.0 / std::sqrt (e)));
    const float pk = out.peak();
    if (pk > 0.9f) out.applyGain (0.9f / pk);
    return out;
}

AudioBuffer morphIrs (const AudioBuffer& a, const AudioBuffer& b, double amount)
{
    const double m = sanitize (amount, 0.0, 1.0, 0.0);
    const int nca = std::min (a.numChannels(), kMaxChannels), ncb = std::min (b.numChannels(), kMaxChannels);
    if (m <= 0.0 || nca == 0 || ncb == 0 || ! std::isfinite (a.sampleRate) || ! (std::abs (a.sampleRate - b.sampleRate) < 1e-6)
        || a.sampleRate < kMinSampleRate || a.sampleRate > kMaxSampleRate) return a;
    if (m >= 1.0) return b;
    const int maxN = (int) (kMaxIrSeconds * a.sampleRate);
    int na = 0, nb = 0;
    for (int c = 0; c < nca; ++c) na = std::max (na, (int) std::min (a.ch[(size_t) c].size(), (size_t) maxN));
    for (int c = 0; c < ncb; ++c) nb = std::max (nb, (int) std::min (b.ch[(size_t) c].size(), (size_t) maxN));
    const int oa = findOnsetOf (a, na), ob = findOnsetOf (b, nb);
    const int o = (int) std::lround ((1.0 - m) * oa + m * ob);
    const double la = irLoudnessDb (a), lb = irLoudnessDb (b);
    const bool loud = la > -190.0 && lb > -190.0;
    const double lt = (1.0 - m) * la + m * lb;
    const double wa = std::cos (0.5 * kPi * m) * (loud ? dbToGain (lt - la) : 1.0), wb = std::sin (0.5 * kPi * m) * (loud ? dbToGain (lt - lb) : 1.0);
    const int nc = std::max (nca, ncb), len = std::min (maxN, std::max (na - oa, nb - ob) + o);
    AudioBuffer out (nc, len, a.sampleRate);
    for (int c = 0; c < nc; ++c)
    {
        const auto& xa = a.ch[(size_t) (c % nca)]; const auto& xb = b.ch[(size_t) (c % ncb)];
        auto& y = out.ch[(size_t) c];
        for (int i = 0; i < len; ++i)
        {
            const int ia = i - o + oa, ib = i - o + ob;
            double v = 0;
            if (ia >= 0 && ia < (int) xa.size() && std::isfinite (xa[(size_t) ia])) v += wa * xa[(size_t) ia];
            if (ib >= 0 && ib < (int) xb.size() && std::isfinite (xb[(size_t) ib])) v += wb * xb[(size_t) ib];
            y[(size_t) i] = (float) clampv (v, -1.0e6, 1.0e6);
        }
    }
    if (loud)
    {
        const double l = irLoudnessDb (out);
        if (l > -190.0) out.applyGain ((float) dbToGain (clampv (lt - l, -24.0, 24.0)));
    }
    return out;
}

// =============================================================================================
const std::vector<DesignPreset>& designPresets()
{
    static const std::vector<DesignPreset> presets = []
    {
        std::vector<DesignPreset> v;
        auto add = [&] (const char* name, const char* cat, const char* desc, DesignMethod m, BandArray t60,
                        double size, double density, double diffusion, double modulation, double brightness,
                        double character = 0.5, double character2 = 0.5, double preDelayMs = 0, double width = 1.0)
        {
            DesignPreset p; p.name = name; p.category = cat; p.description = desc;
            p.params.method = m; p.params.t60 = t60; p.params.size = size; p.params.density = density; p.params.diffusion = diffusion;
            p.params.modulation = modulation; p.params.brightness = brightness; p.params.character = character; p.params.character2 = character2;
            p.params.preDelayMs = preDelayMs; p.params.width = width; p.params.seed = 1 + v.size();
            v.push_back (std::move (p));
        };
        using M = DesignMethod;
        // ---- rooms
        add ("Vocal Booth", "Rooms", "Very small, dry and neutral.", M::Fdn, { 0.30, 0.28, 0.26, 0.24, 0.22, 0.20, 0.18, 0.15, 0.12 }, 0.08, 0.9, 0.8, 0.0, 0.5);
        add ("Studio Live Room", "Rooms", "Controlled medium room with a short, even decay.", M::Fdn, { 0.55, 0.55, 0.50, 0.48, 0.45, 0.42, 0.38, 0.30, 0.22 }, 0.25, 0.8, 0.75, 0.05, 0.5);
        add ("Drum Room", "Rooms", "Lively wooden room with punchy early energy.", M::Fdn, { 0.9, 0.85, 0.8, 0.75, 0.75, 0.7, 0.6, 0.45, 0.3 }, 0.33, 0.6, 0.6, 0.05, 0.55, 0.5, 0.5, 4);
        add ("Tiled Bathroom", "Rooms", "Small, hard and bright with audible resonances.", M::Modal, { 1.1, 1.2, 1.3, 1.3, 1.25, 1.1, 0.9, 0.65, 0.4 }, 0.02, 0.9, 0.7, 0.0, 0.6, 0.2, 0.7);
        add ("Stairwell", "Rooms", "Tall concrete stairwell with long low mids.", M::Fdn, { 2.6, 2.8, 2.6, 2.3, 2.0, 1.6, 1.2, 0.8, 0.45 }, 0.45, 0.5, 0.5, 0.05, 0.45, 0.5, 0.5, 8);
        add ("Soft Ambience", "Rooms", "Short diffuse noise ambience that stays out of the way.", M::Noise, { 0.45, 0.45, 0.42, 0.40, 0.38, 0.35, 0.30, 0.25, 0.18 }, 0.2, 0.95, 0.9, 0.0, 0.5);
        // ---- halls
        add ("Chamber Music Hall", "Halls", "Warm small hall for acoustic ensembles.", M::Fdn, { 1.5, 1.6, 1.55, 1.5, 1.4, 1.25, 1.0, 0.7, 0.4 }, 0.5, 0.75, 0.75, 0.1, 0.5, 0.5, 0.5, 12);
        add ("Concert Hall", "Halls", "Large shoebox hall, 2 s mid decay with a warm bass.", M::Fdn, { 2.5, 2.4, 2.2, 2.1, 2.0, 1.8, 1.4, 0.9, 0.5 }, 0.68, 0.7, 0.8, 0.15, 0.5, 0.5, 0.5, 20);
        add ("Cathedral", "Halls", "Huge stone space with a very long, dark tail.", M::Fdn, { 7.5, 7.0, 6.5, 6.0, 5.2, 4.0, 2.6, 1.4, 0.7 }, 0.9, 0.6, 0.7, 0.2, 0.45, 0.5, 0.5, 35);
        add ("Smooth Hall", "Halls", "Ideal, perfectly diffuse hall without any colouration.", M::Noise, { 2.2, 2.2, 2.1, 2.0, 1.9, 1.7, 1.3, 0.9, 0.5 }, 0.6, 0.6, 0.6, 0.0, 0.5, 0.5, 0.5, 15);
        add ("Arena", "Halls", "Vast space with a slow build-up and distinct early echoes.", M::Noise, { 4.5, 4.2, 3.8, 3.4, 3.0, 2.5, 1.8, 1.1, 0.6 }, 1.0, 0.15, 0.2, 0.0, 0.45, 0.5, 0.5, 40);
        add ("Resonant Hall", "Halls", "Modal hall: individual room resonances stay audible.", M::Modal, { 3.0, 2.8, 2.6, 2.4, 2.2, 1.9, 1.4, 0.9, 0.5 }, 0.55, 1.0, 0.7, 0.0, 0.5, 0.5, 0.3);
        // ---- plates
        add ("Vintage Plate", "Plates", "Classic 2 m steel plate, damper half open.", M::Plate, { 3.2, 3.2, 3.0, 2.8, 2.6, 2.3, 1.9, 1.4, 0.9 }, 0.5, 1.0, 0.7, 0.0, 0.5, 0.5, 0.5);
        add ("Short Bright Plate", "Plates", "Heavily damped plate for drums and vocals.", M::Plate, { 1.3, 1.3, 1.25, 1.2, 1.15, 1.1, 1.0, 0.8, 0.55 }, 0.4, 1.0, 0.7, 0.0, 0.6, 0.45, 0.4);
        add ("Dark Long Plate", "Plates", "Large undamped plate with a long, dark decay.", M::Plate, { 5.5, 5.5, 5.0, 4.5, 3.8, 3.0, 2.0, 1.2, 0.7 }, 0.9, 1.0, 0.7, 0.0, 0.42, 0.55, 0.8);
        add ("Thin Foil", "Plates", "Small thin foil: dense, fast and shimmering.", M::Plate, { 1.8, 1.8, 1.8, 1.8, 1.7, 1.6, 1.4, 1.1, 0.8 }, 0.15, 1.0, 0.7, 0.0, 0.58, 0.05, 0.6);
        // ---- springs
        add ("Amp Spring", "Springs", "Guitar amplifier tank with the typical drip.", M::Spring, { 1.6, 1.8, 2.0, 2.0, 1.9, 1.7, 1.3, 0.9, 0.6 }, 0.4, 0.7, 0.7, 0.0, 0.5, 0.55, 0.4);
        add ("Long Tank", "Springs", "Studio spring unit: long springs, deep and smooth.", M::Spring, { 2.6, 2.8, 3.0, 3.0, 2.8, 2.4, 1.8, 1.2, 0.8 }, 0.9, 0.7, 0.7, 0.0, 0.45, 0.4, 0.25);
        add ("Boing", "Springs", "Exaggerated dispersion for surf and dub effects.", M::Spring, { 1.4, 1.5, 1.6, 1.7, 1.7, 1.6, 1.3, 0.9, 0.6 }, 0.2, 0.7, 0.7, 0.0, 0.55, 1.0, 0.8);
        // ---- chambers
        add ("Echo Chamber", "Chambers", "Classic studio echo chamber: dense and bright.", M::Chamber, { 1.5, 1.6, 1.7, 1.7, 1.6, 1.5, 1.3, 1.0, 0.65 }, 0.5, 0.7, 0.5, 0.0, 0.55);
        add ("Concrete Cellar", "Chambers", "Small hard cellar with strong early reflections.", M::Chamber, { 1.2, 1.2, 1.1, 1.0, 0.95, 0.9, 0.8, 0.6, 0.4 }, 0.25, 0.3, 0.2, 0.0, 0.5);
        add ("Large Chamber", "Chambers", "Big reverberation chamber with a long bright decay.", M::Chamber, { 2.8, 3.0, 3.0, 2.9, 2.7, 2.4, 2.0, 1.4, 0.9 }, 0.95, 0.8, 0.7, 0.0, 0.55, 0.5, 0.5, 10);
        // ---- echoes
        add ("Tape Slap", "Echoes", "Short slap-back with only a few repeats.", M::TapeEcho, { 0.5, 0.55, 0.6, 0.6, 0.6, 0.55, 0.5, 0.4, 0.3 }, 0.1, 0.7, 0.2, 0.0, 0.5, 0.3, 0.0);
        add ("Tape Echo", "Echoes", "Quarter-note style tape delay, repeats getting darker and softer.", M::TapeEcho, { 2.0, 2.4, 2.8, 3.0, 3.0, 2.6, 2.0, 1.4, 0.9 }, 0.5, 0.7, 0.5, 0.0, 0.5, 0.5, 0.0);
        add ("Multi-Head Echo", "Echoes", "Three playback heads create a rhythmic pattern.", M::TapeEcho, { 2.2, 2.6, 3.0, 3.2, 3.2, 2.8, 2.2, 1.5, 1.0 }, 0.7, 0.7, 0.4, 0.0, 0.5, 0.4, 1.0);
        add ("Worn Dub Echo", "Echoes", "Old machine: wobbly, band-limited repeats dissolving into a wash.", M::TapeEcho, { 3.0, 4.0, 5.0, 5.5, 5.5, 4.5, 3.0, 1.8, 1.0 }, 0.6, 0.7, 1.0, 0.0, 0.45, 1.0, 0.3);
        // ---- special fx
        add ("Reverse Swell", "Special FX", "Reverb that rises instead of decaying, then stops.", M::Impossible, { 1.2, 1.2, 1.2, 1.2, 1.2, 1.2, 1.1, 1.0, 0.9 }, 0.5, 0.7, 0.7, 0.0, 0.5, 0.1, 0.4);
        add ("Gated Linear", "Special FX", "Linear decay that ends completely: the classic gated drum reverb.", M::Impossible, { 0.45, 0.45, 0.45, 0.45, 0.45, 0.45, 0.42, 0.4, 0.36 }, 0.5, 0.7, 0.7, 0.0, 0.55, 0.3, 0.2);
        add ("Two-Stage Decay", "Special FX", "Tight at first, with a long quiet halo behind it.", M::Impossible, { 2.6, 2.6, 2.5, 2.4, 2.2, 2.0, 1.6, 1.1, 0.7 }, 0.5, 0.7, 0.7, 0.0, 0.5, 0.5, 0.4);
        add ("Bloom", "Special FX", "Sound grows out of nothing and is cut at its maximum.", M::Impossible, { 1.6, 1.6, 1.6, 1.5, 1.4, 1.3, 1.2, 1.0, 0.8 }, 0.5, 0.7, 0.7, 0.0, 0.5, 0.7, 0.3);
        add ("Shimmer Octaves", "Special FX", "The tail climbs up in octaves.", M::Impossible, { 5.0, 5.0, 5.0, 5.0, 5.0, 5.0, 4.5, 4.0, 3.0 }, 0.5, 0.7, 0.7, 0.0, 0.5, 0.9, 0.1);
        add ("Shimmer Fifths", "Special FX", "The tail climbs up in fifths: denser and more ethereal.", M::Impossible, { 6.0, 6.0, 6.0, 6.0, 6.0, 6.0, 5.5, 4.5, 3.5 }, 0.5, 0.7, 0.7, 0.0, 0.5, 0.9, 0.9);
        add ("Metal Tank", "Special FX", "Small resonant metal body: clangorous and long.", M::Modal, { 2.5, 2.8, 3.0, 3.2, 3.2, 3.0, 2.6, 2.0, 1.4 }, 0.0, 0.2, 0.7, 0.0, 0.55, 0.9, 0.9);
        return v;
    }();
    return presets;
}

} // namespace cbr2
