#include "cbr2/analysis.h"
#include "cbr2/filters.h"
#include <complex>
#include <cstring>
#include <locale>
#include <sstream>

namespace cbr2 {
namespace {

inline double finiteSample (float v)
{
    uint32_t u; std::memcpy (&u, &v, sizeof u);
    return (u & 0x7f800000u) == 0x7f800000u ? 0.0 : (double) v;
}
inline double powerDb (double p) { return 10.0 * std::log10 (std::max (p, 1.0e-300)); }

// ---- IEC 61260-like band filter: 6th-order Butterworth bandpass as three biquads ---------
struct Sos { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
using BandFilter = std::array<Sos, 3>;

bool designBandpass (double sr, double f1, double f2, BandFilter& out)
{
    f2 = std::min (f2, 0.49 * sr);
    if (! (f1 > 0) || ! (f2 > f1 * 1.05)) return false;
    using C = std::complex<double>;
    const double k = 2.0 * sr;
    const double w1 = k * std::tan (kPi * f1 / sr), w2 = k * std::tan (kPi * f2 / sr);
    const double w0 = std::sqrt (w1 * w2), bw = w2 - w1;
    // analogue bandpass poles from the 3rd-order Butterworth low-pass prototype
    const C pc = std::polar (1.0, 2.0 * kPi / 3.0);
    const C dc = std::sqrt (bw * bw * pc * pc - 4.0 * w0 * w0);
    const C sa = 0.5 * (bw * pc + dc), sb = 0.5 * (bw * pc - dc);
    const C dr = std::sqrt (C (bw * bw - 4.0 * w0 * w0, 0.0));
    const C pairs[3][2] = { { sa, std::conj (sa) }, { sb, std::conj (sb) }, { 0.5 * (-bw + dr), 0.5 * (-bw - dr) } };
    const double fd = sr / kPi * std::atan (w0 / k);            // digital centre frequency
    const C z1 = std::polar (1.0, -kTwoPi * fd / sr), z2 = z1 * z1;
    for (int i = 0; i < 3; ++i)
    {
        const C za = (k + pairs[i][0]) / (k - pairs[i][0]), zb = (k + pairs[i][1]) / (k - pairs[i][1]);
        Sos s;
        s.a1 = -(za + zb).real(); s.a2 = (za * zb).real();
        s.b0 = 1; s.b1 = 0; s.b2 = -1;
        const double g = std::abs ((1.0 - z2) / (1.0 + s.a1 * z1 + s.a2 * z2));
        if (! (g > 0) || ! std::isfinite (g) || ! (std::abs (s.a2) < 1.0)) return false;
        s.b0 /= g; s.b2 /= g;
        out[(size_t) i] = s;
    }
    return true;
}

void runFilter (const BandFilter& f, double* x, int n, bool reverse)
{
    for (const auto& s : f)
    {
        double z1 = 0, z2 = 0;
        if (! reverse)
            for (int i = 0; i < n; ++i)
            {
                const double in = x[i], y = s.b0 * in + z1;
                z1 = s.b1 * in - s.a1 * y + z2; z2 = s.b2 * in - s.a2 * y; x[i] = y;
            }
        else
            for (int i = n - 1; i >= 0; --i)
            {
                const double in = x[i], y = s.b0 * in + z1;
                z1 = s.b1 * in - s.a1 * y + z2; z2 = s.b2 * in - s.a2 * y; x[i] = y;
            }
    }
}

// ---- onset -------------------------------------------------------------------------------
int onsetEnergy (const double* e, int n)
{
    double pk = 0;
    for (int i = 0; i < n; ++i) pk = std::max (pk, e[i]);
    if (! (pk > 0)) return 0;
    const double thr = pk * 0.01;                               // -20 dB
    for (int i = 0; i < n; ++i) if (e[i] >= thr) return i;
    return 0;
}

// ---- Lundeby -----------------------------------------------------------------------------
struct Lundeby
{
    int trunc = 0;              // truncation sample (== n when not found)
    bool found = false;
    double noisePower = 0;      // mean noise power per sample (0 when unknown)
    double noiseDb = -300;
    double peakDb = -300;       // level of the strongest averaging block
    double slopeDbPerSec = 0;   // late decay (negative), 0 = unknown
};

Lundeby lundebyEnergy (const double* e, int n, double sr)
{
    Lundeby r; r.trunc = std::max (0, n);
    if (n < 64 || ! (sr > 0)) return r;
    std::vector<double> cs ((size_t) n + 1, 0.0);
    int i0 = 0; double pk = 0;
    for (int i = 0; i < n; ++i) { cs[(size_t) i + 1] = cs[(size_t) i] + e[i]; if (e[i] > pk) { pk = e[i]; i0 = i; } }
    const double total = cs[(size_t) n];
    if (! (total > 0) || ! std::isfinite (total)) return r;
    const int m = n - i0;
    if (m < 64) { r.peakDb = powerDb (pk); return r; }
    auto meanP = [&] (int a, int b) { a = clampv (a, 0, n); b = clampv (b, a, n); return b > a ? (cs[(size_t) b] - cs[(size_t) a]) / (b - a) : 0.0; };

    std::vector<double> lev;
    int bl = 0;
    auto average = [&] (int blockLen)
    {
        bl = clampv (blockLen, 2, std::max (2, m / 8));
        const int nb = m / bl;
        lev.resize ((size_t) nb);
        for (int k = 0; k < nb; ++k) lev[(size_t) k] = powerDb (meanP (i0 + k * bl, i0 + (k + 1) * bl));
    };
    auto regress = [&] (int k1, int k2, double& a, double& b)   // level = a * t + b, t in seconds from i0
    {
        double sx = 0, sy = 0, sxx = 0, sxy = 0; const int cnt = k2 - k1;
        for (int k = k1; k < k2; ++k) { const double t = (k + 0.5) * bl / sr, y = lev[(size_t) k]; sx += t; sy += y; sxx += t * t; sxy += t * y; }
        const double den = cnt * sxx - sx * sx;
        if (cnt < 2 || ! (den > 0)) return false;
        a = (cnt * sxy - sx * sy) / den; b = (sy - a * sx) / cnt;
        return std::isfinite (a) && std::isfinite (b);
    };

    // noise estimate from the last 10 %
    const int tail = std::max (8, m / 10);
    double noiseP = meanP (n - tail, n);
    r.peakDb = powerDb (meanP (i0, i0 + std::max (2, std::min (m / 8, (int) (0.005 * sr)))));
    if (! (noiseP > total * 1.0e-24)) return r;                 // digital silence at the end: nothing to truncate
    double noiseDb = powerDb (noiseP);
    r.noiseDb = noiseDb; r.noisePower = noiseP;

    // preliminary decay: from the peak down to noise + 10 dB. Shrink the blocks for very short decays.
    double a = 0, b = 0; bool ok = false;
    for (int blockLen = (int) std::lround (0.03 * sr); blockLen >= std::max (2, (int) (0.0005 * sr)); blockLen /= 2)
    {
        average (blockLen);
        const int nb = (int) lev.size();
        int kMax = 0;
        for (int k = 0; k < std::min (nb, 4); ++k) if (lev[(size_t) k] > lev[(size_t) kMax]) kMax = k;
        r.peakDb = std::max (r.peakDb, nb > 0 ? lev[(size_t) kMax] : -300.0);
        int kEnd = kMax;
        while (kEnd < nb && lev[(size_t) kEnd] >= noiseDb + 10.0) ++kEnd;
        if (kEnd - kMax >= 3 && regress (kMax, kEnd, a, b) && a < -1.0e-3) { ok = true; break; }
    }
    if (! ok) return r;                                         // no usable decay above the noise
    double tc = (noiseDb - b) / a;                              // crosspoint, seconds from i0

    for (int iter = 0; iter < 8; ++iter)
    {
        const double tenDb = 10.0 / -a;                         // seconds per 10 dB of decay
        average ((int) std::lround (clampv (tenDb / 6.0, 0.001, 0.25) * sr));
        const int nb = (int) lev.size();
        if (nb < 4) break;
        // noise from 7.5 dB of decay behind the crosspoint, but at least the last 10 %
        const int ns = clampv (i0 + (int) std::lround ((tc + 0.75 * tenDb) * sr), i0, n - tail);
        const double np = meanP (ns, n);
        if (! (np > 0)) break;
        noiseP = np; noiseDb = powerDb (np);
        // late decay: from noise + 25 dB down to noise + 7.5 dB (last crossings before the noise)
        const int kLimit = clampv ((int) std::ceil ((tc + 0.5 * tenDb) * sr / bl), 1, nb);
        int kLo = 0, kHi = 0;
        for (int k = 0; k < kLimit; ++k)
        {
            if (lev[(size_t) k] >= noiseDb + 7.5) kLo = k + 1;
            if (lev[(size_t) k] > noiseDb + 25.0) kHi = k + 1;
        }
        if (kHi > kLo - 3) kHi = std::max (0, kLo - 3);
        double a2 = 0, b2 = 0;
        if (kLo - kHi < 3 || ! regress (kHi, kLo, a2, b2) || ! (a2 < -1.0e-3)) break;
        const double tcNew = (noiseDb - b2) / a2;
        const bool converged = std::abs (tcNew - tc) < (double) bl / sr;
        a = a2; b = b2; tc = tcNew;
        if (converged) break;
    }
    r.noisePower = noiseP; r.noiseDb = noiseDb; r.slopeDbPerSec = a;
    const double tr = (double) i0 + tc * sr;
    if (std::isfinite (tr) && tr < (double) n)
    {
        r.trunc = std::max (i0 + 1, (int) std::lround (tr));
        r.found = r.trunc < n;
        if (! r.found) r.trunc = n;
    }
    return r;
}

/// Energy of the extrapolated decay behind the truncation point (the decay line passes through the
/// noise level there).
double tailEnergy (const Lundeby& l, int trunc, double sr)
{
    if (! (l.slopeDbPerSec < 0) || ! (l.noisePower > 0)) return 0.0;
    const double kPerSample = -l.slopeDbPerSec * std::log (10.0) / 10.0 / sr;
    const double pAt = l.noisePower * std::pow (10.0, l.slopeDbPerSec * (trunc - l.trunc) / sr / 10.0);
    const double c = pAt / (1.0 - std::exp (-kPerSample));
    return std::isfinite (c) ? c : 0.0;
}

/// Schroeder curve of e[start..trunc) in dB re its first value.
std::vector<double> schroederEnergy (const double* e, int start, int trunc, double noiseP, double tailE)
{
    std::vector<double> out ((size_t) std::max (0, trunc - start));
    double acc = tailE;
    for (int i = trunc - 1; i >= start; --i) { acc += e[i] - noiseP; out[(size_t) (i - start)] = acc; }
    if (out.empty()) return out;
    // the noise subtraction can make the integral non-monotonic near its end: enforce monotonicity
    double run = 1.0e-300;
    for (int i = (int) out.size() - 1; i >= 0; --i) { run = std::max (run, out[(size_t) i]); out[(size_t) i] = run; }
    const double ref = out[0];
    for (auto& v : out) v = 10.0 * std::log10 (v / ref);
    return out;
}

DecayFit fitDecay (const std::vector<double>& db, double sr, double hiDb, double loDb)
{
    DecayFit f;
    const int n = (int) db.size();
    int i1 = -1, i2 = -1;
    for (int i = 0; i < n; ++i)
    {
        if (i1 < 0 && db[(size_t) i] <= hiDb) i1 = i;
        if (db[(size_t) i] <= loDb) { i2 = i; break; }
    }
    if (i1 < 0 || i2 < 0 || i2 - i1 < 2) return f;
    double sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0; const double cnt = i2 - i1 + 1;
    for (int i = i1; i <= i2; ++i)
    {
        const double x = i - i1, y = db[(size_t) i];
        sx += x; sy += y; sxx += x * x; sxy += x * y; syy += y * y;
    }
    const double dx = cnt * sxx - sx * sx, dy = cnt * syy - sy * sy;
    if (! (dx > 0)) return f;
    const double slope = (cnt * sxy - sx * sy) / dx * sr;      // dB per second
    if (! (slope < -1.0e-6)) return f;
    f.t60 = -60.0 / slope;
    f.correlation = dy > 0 ? (cnt * sxy - sx * sy) / std::sqrt (dx * dy) : -1.0;
    f.valid = std::isfinite (f.t60);
    if (! f.valid) f.t60 = 0;
    return f;
}

inline double ratioDb (double a, double b)
{
    if (! (a > 0) && ! (b > 0)) return 0.0;
    if (! (b > 0)) return 100.0;
    if (! (a > 0)) return -100.0;
    return clampv (10.0 * std::log10 (a / b), -100.0, 100.0);
}

/// eDecay: squared (time-reverse-filtered) signal for the decay times, eZero: squared zero-phase
/// signal for the energy ratios. preroll = samples before the onset that belong to the band signal
/// (filter ringing), bandwidthHz = 0 for broadband.
BandMetrics computeMetrics (const std::vector<double>& eDecay, const std::vector<double>& eZero, double sr,
                            int onset, int preroll, double bandwidthHz)
{
    BandMetrics m;
    const int n = (int) eDecay.size();
    if (n < 64) return m;
    const int start = clampv (onset - preroll, 0, n - 1);

    // ---- decay times ----
    {
        const Lundeby l = lundebyEnergy (eDecay.data() + start, n - start, sr);
        m.snrDb = clampv (l.peakDb - l.noiseDb, 0.0, 200.0);
        if (l.peakDb <= -299.0) return m;                       // silent band
        const int trunc = start + l.trunc;
        Lundeby la = l; la.trunc = trunc;
        const auto db = schroederEnergy (eDecay.data(), start, trunc, l.found ? l.noisePower : 0.0,
                                         l.found ? tailEnergy (la, trunc, sr) : 0.0);
        const DecayFit edt = fitDecay (db, sr, 0.0, -10.0), t20 = fitDecay (db, sr, -5.0, -25.0), t30 = fitDecay (db, sr, -5.0, -35.0);
        if (edt.valid && m.snrDb >= 20.0) m.edt = edt.t60;
        if (t20.valid && m.snrDb >= 35.0) m.t20 = t20.t60;
        if (t30.valid && m.snrDb >= 45.0) m.t30 = t30.t60;
        m.valid = m.t20 > 0;
        // time-reversed filtering: the filter's own decay stays out of the way as long as B*T > 4
        if (bandwidthHz > 0 && m.valid && bandwidthHz * m.t20 < 4.0) m.valid = false;
    }

    // ---- energy ratios ----
    {
        const Lundeby l = lundebyEnergy (eZero.data() + start, n - start, sr);
        const int trunc = start + l.trunc;
        const double np = l.found ? l.noisePower : 0.0;
        Lundeby la = l; la.trunc = trunc;
        const double tailE = l.found ? tailEnergy (la, trunc, sr) : 0.0;
        std::vector<double> cs ((size_t) n + 1, 0.0);
        for (int i = 0; i < n; ++i) cs[(size_t) i + 1] = cs[(size_t) i] + eZero[(size_t) i];
        auto energy = [&] (int a, int b)
        {
            a = clampv (a, 0, trunc); b = clampv (b, a, trunc);
            return std::max (0.0, cs[(size_t) b] - cs[(size_t) a] - np * (b - a));
        };
        const int s50 = onset + (int) std::lround (0.05 * sr), s80 = onset + (int) std::lround (0.08 * sr);
        const double e50 = energy (start, s50), l50 = energy (s50, trunc) + tailE;
        const double e80 = energy (start, s80), l80 = energy (s80, trunc) + tailE;
        m.c50 = ratioDb (e50, l50);
        m.c80 = ratioDb (e80, l80);
        m.d50 = e50 + l50 > 0 ? e50 / (e50 + l50) : 0.0;
        // centre time
        double num = 0;
        for (int i = start; i < trunc; ++i) num += (double) (i - onset) * (eZero[(size_t) i] - np);
        if (tailE > 0 && l.slopeDbPerSec < 0)
            num += tailE * ((double) (trunc - onset) + sr * 10.0 / (-l.slopeDbPerSec * std::log (10.0)));
        const double tot = energy (start, trunc) + tailE;
        m.ts = tot > 0 ? std::max (0.0, num / tot / sr) : 0.0;
        // direct-to-reverberant ratio: +-2.5 ms around the direct sound
        const int w = std::max (1, (int) std::lround (0.0025 * sr));
        int d = clampv (onset, 0, n - 1);
        for (int i = d; i < std::min (n, onset + w); ++i) if (eZero[(size_t) i] > eZero[(size_t) d]) d = i;
        m.drr = ratioDb (energy (d - w, d + w + 1), energy (d + w + 1, trunc) + tailE);
    }
    return m;
}

const double kThirdNominal[] = { 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500, 630, 800, 1000, 1250, 1600, 2000,
                                 2500, 3150, 4000, 5000, 6300, 8000, 10000, 12500, 16000, 20000 };
constexpr int kNumThird = (int) (sizeof (kThirdNominal) / sizeof (kThirdNominal[0]));

std::vector<double> squared (const float* x, int n)
{
    std::vector<double> e ((size_t) std::max (0, n));
    for (int i = 0; i < n; ++i) { const double v = finiteSample (x[i]); e[(size_t) i] = v * v; }
    return e;
}

} // namespace

int findOnset (const float* ir, int n, double)
{
    if (ir == nullptr || n <= 0) return 0;
    const auto e = squared (ir, n);
    return onsetEnergy (e.data(), n);
}

int lundebyTruncation (const float* ir, int n, double sr, double* noiseDbOut, double* slopeOut)
{
    if (noiseDbOut) *noiseDbOut = -300.0;
    if (slopeOut) *slopeOut = 0.0;
    if (ir == nullptr || n <= 0) return 0;
    if (! std::isfinite (sr) || sr <= 0) return n;
    const auto e = squared (ir, n);
    const Lundeby l = lundebyEnergy (e.data(), n, sr);
    if (noiseDbOut) *noiseDbOut = l.noiseDb;
    if (slopeOut) *slopeOut = l.slopeDbPerSec;
    return l.trunc;
}

std::vector<double> schroederDb (const float* ir, int n, double sr, int truncation, bool compensateTail)
{
    if (ir == nullptr || n <= 0) return {};
    truncation = clampv (truncation, 0, n);
    const auto e = squared (ir, n);
    double np = 0, tailE = 0;
    if (compensateTail && std::isfinite (sr) && sr > 0)
    {
        const Lundeby l = lundebyEnergy (e.data(), n, sr);
        if (l.found) { np = l.noisePower; tailE = tailEnergy (l, truncation, sr); }
    }
    return schroederEnergy (e.data(), 0, truncation, np, tailE);
}

IrMetrics analyseIr (const AudioBuffer& ir, int channel, const AnalysisOptions& opt)
{
    IrMetrics m;
    m.octave.resize ((size_t) kNumBands);
    for (int b = 0; b < kNumBands; ++b) m.octave[(size_t) b].centreHz = kBandHz[(size_t) b];
    if (opt.thirdOctave)
    {
        m.thirdOctave.resize ((size_t) kNumThird);
        for (int b = 0; b < kNumThird; ++b) m.thirdOctave[(size_t) b].centreHz = kThirdNominal[b];
    }
    const double sr = ir.sampleRate;
    if (! std::isfinite (sr) || sr < kMinSampleRate || sr > kMaxSampleRate) return m;
    const int nCh = std::min (ir.numChannels(), kMaxChannels);
    if (nCh <= 0 || channel < -1 || channel >= nCh) return m;
    const int c0 = channel < 0 ? 0 : channel, c1 = channel < 0 ? nCh : channel + 1;
    size_t len = ir.ch[(size_t) c0].size();
    for (int c = c0; c < c1; ++c) len = std::min (len, ir.ch[(size_t) c].size());
    const int n = (int) std::min (len, (size_t) (kMaxIrSeconds * sr));
    if (n < 64) return m;
    const double norm = 1.0 / (c1 - c0);

    std::vector<double> e ((size_t) n, 0.0);
    for (int c = c0; c < c1; ++c)
    {
        const float* x = ir.ch[(size_t) c].data();
        for (int i = 0; i < n; ++i) { const double v = finiteSample (x[i]); e[(size_t) i] += v * v * norm; }
    }
    const int onset = onsetEnergy (e.data(), n);
    m.onsetSeconds = onset / sr;
    m.broadband = computeMetrics (e, e, sr, onset, 0, 0.0);

    std::vector<double> tmp ((size_t) n), eD ((size_t) n), eZ ((size_t) n);
    auto band = [&] (BandMetrics& bm, double fc, double halfWidth)
    {
        const double f1 = fc / halfWidth, f2 = fc * halfWidth;
        BandFilter f;
        if (fc >= 0.45 * sr || ! designBandpass (sr, f1, f2, f)) return;
        const double bw = std::min (f2, 0.49 * sr) - f1;
        std::fill (eD.begin(), eD.end(), 0.0); std::fill (eZ.begin(), eZ.end(), 0.0);
        for (int c = c0; c < c1; ++c)
        {
            const float* x = ir.ch[(size_t) c].data();
            for (int i = 0; i < n; ++i) tmp[(size_t) i] = finiteSample (x[i]);
            runFilter (f, tmp.data(), n, true);                 // time-reversed: no decay-time bias
            for (int i = 0; i < n; ++i) eD[(size_t) i] += tmp[(size_t) i] * tmp[(size_t) i] * norm;
            runFilter (f, tmp.data(), n, false);                // + forward pass = zero phase
            for (int i = 0; i < n; ++i) eZ[(size_t) i] += tmp[(size_t) i] * tmp[(size_t) i] * norm;
        }
        const double centre = bm.centreHz;
        bm = computeMetrics (eD, eZ, sr, onset, (int) std::ceil (sr / bw), bw);
        bm.centreHz = centre;
    };
    for (int b = 0; b < kNumBands; ++b) band (m.octave[(size_t) b], kBandHz[(size_t) b], std::sqrt (2.0));
    if (opt.thirdOctave)
        for (int b = 0; b < kNumThird; ++b)
            band (m.thirdOctave[(size_t) b], 1000.0 * std::pow (2.0, (b - 13) / 3.0), std::pow (2.0, 1.0 / 6.0));

    if (std::isfinite (opt.roomVolume) && opt.roomVolume > 0)
    {
        auto tOf = [] (const BandMetrics& bm) { return ! bm.valid ? 0.0 : (bm.t30 > 0 ? bm.t30 : bm.t20); };
        double sum = 0; int cnt = 0;
        for (int b : { 3, 4 }) if (tOf (m.octave[(size_t) b]) > 0) { sum += tOf (m.octave[(size_t) b]); ++cnt; }
        const double t = cnt > 0 ? sum / cnt : tOf (m.broadband);
        if (t > 0)
        {
            m.schroederHz = 2000.0 * std::sqrt (t / opt.roomVolume);
            m.criticalDistance = 0.057 * std::sqrt (opt.roomVolume / t);
        }
    }
    return m;
}

std::string metricsToCsv (const IrMetrics& m)
{
    std::ostringstream o;
    o.imbue (std::locale::classic());
    o.precision (5);
    o << "band,centre_hz,edt_s,t20_s,t30_s,c50_db,c80_db,d50,ts_s,drr_db,snr_db,valid\n";
    auto row = [&] (const char* kind, const BandMetrics& b)
    {
        auto v = [] (double x) { return std::isfinite (x) ? x : 0.0; };
        o << kind << ',' << v (b.centreHz) << ',' << v (b.edt) << ',' << v (b.t20) << ',' << v (b.t30) << ',' << v (b.c50) << ','
          << v (b.c80) << ',' << v (b.d50) << ',' << v (b.ts) << ',' << v (b.drr) << ',' << v (b.snrDb) << ',' << (b.valid ? 1 : 0) << '\n';
    };
    row ("broadband", m.broadband);
    const size_t maxRows = 256;
    for (size_t i = 0; i < std::min (m.octave.size(), maxRows); ++i) row ("oct", m.octave[i]);
    for (size_t i = 0; i < std::min (m.thirdOctave.size(), maxRows); ++i) row ("third", m.thirdOctave[i]);
    auto v = [] (double x) { return std::isfinite (x) ? x : 0.0; };
    o << "# onset_s," << v (m.onsetSeconds) << '\n';
    o << "# schroeder_hz," << v (m.schroederHz) << '\n';
    o << "# critical_distance_m," << v (m.criticalDistance) << '\n';
    return o.str();
}

} // namespace cbr2
