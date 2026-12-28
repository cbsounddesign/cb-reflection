#include "cbr2/capture.h"
#include "cbr2/analysis.h"
#include "cbr2/fft.h"
#include "cbr2/filters.h"
#include <cstring>
#include <map>

namespace cbr2 {
namespace {

inline bool isFiniteF (float v)
{
    uint32_t u; std::memcpy (&u, &v, sizeof u);
    return (u & 0x7f800000u) != 0x7f800000u;
}
inline float cleanF (float v) { return isFiniteF (v) ? v : 0.0f; }

SweepSpec sane (SweepSpec s)
{
    s.sampleRate = sanitize (s.sampleRate, kMinSampleRate, kMaxSampleRate, 48000.0);
    const double nyq = 0.5 * s.sampleRate;
    s.seconds = sanitize (s.seconds, 0.05, 60.0, 6.0);
    s.tailSeconds = sanitize (s.tailSeconds, 0.0, kMaxIrSeconds, 4.0);
    s.startHz = sanitize (s.startHz, 1.0, 0.5 * nyq, 20.0);
    s.endHz = sanitize (s.endHz, 1.5 * s.startHz, 0.999 * nyq, std::max (1.5 * s.startHz, std::min (20000.0, 0.95 * nyq)));
    s.fadeInSeconds = sanitize (s.fadeInSeconds, 0.0, 0.5 * s.seconds, 0.05);
    s.fadeOutSeconds = sanitize (s.fadeOutSeconds, 0.0, 0.25 * s.seconds, 0.02);
    s.levelDb = sanitize (s.levelDb, -120.0, 0.0, -6.0);
    return s;
}

/// Sweep rate L (seconds per e-fold of frequency), trimmed so that the final phase is a multiple
/// of 2 pi. Harmonic k leads the linear response by L * ln(k).
double sweepRate (const SweepSpec& s)
{
    const double T = s.seconds, f1 = s.startHz;
    const double L0 = T / std::log (s.endHz / f1);
    auto cycles = [&] (double L) { return f1 * L * std::expm1 (T / L); };   // decreasing in L
    const double target = std::round (cycles (L0));
    if (target < 1.0) return L0;
    double lo = L0 * (1.0 - 1.0e-3), hi = L0 * (1.0 + 1.0e-3);
    if (! (cycles (lo) >= target && cycles (hi) <= target)) return L0;
    for (int i = 0; i < 100; ++i)
    {
        const double mid = 0.5 * (lo + hi);
        if (cycles (mid) > target) lo = mid; else hi = mid;
    }
    return 0.5 * (lo + hi);
}

std::vector<float> sweepOnly (const SweepSpec& s)
{
    const double sr = s.sampleRate, L = sweepRate (s), amp = dbToGain (s.levelDb);
    const int n = (int) std::lround (s.seconds * sr);
    const int fi = (int) (s.fadeInSeconds * sr), fo = (int) (s.fadeOutSeconds * sr);
    std::vector<float> x ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        const double ph = kTwoPi * s.startHz * L * std::expm1 ((double) i / sr / L);
        double g = amp;
        if (i < fi) g *= 0.5 - 0.5 * std::cos (kPi * i / fi);
        if (i >= n - fo) g *= 0.5 - 0.5 * std::cos (kPi * (n - i) / fo);
        x[(size_t) i] = (float) (g * std::sin (ph));
    }
    return x;
}

/// 1 inside [f1, f2], raised-cosine (over log f) to 0 at 0.7 f1 and at min(1.1 f2, nyquist).
double bandWindow (double f, double f1, double f2, double nyq)
{
    if (f >= f1 && f <= f2) return 1.0;
    if (f < f1)
    {
        const double f0 = 0.7 * f1;
        if (f <= f0) return 0.0;
        return 0.5 - 0.5 * std::cos (kPi * std::log (f / f0) / std::log (f1 / f0));
    }
    const double f3 = std::min (1.1 * f2, nyq);
    if (f >= f3 || f3 <= f2) return 0.0;
    return 0.5 + 0.5 * std::cos (kPi * std::log (f / f2) / std::log (f3 / f2));
}

void appendWarning (std::string& w, const char* msg) { if (! w.empty()) w += "; "; w += msg; }

// ---- calibration text parsing --------------------------------------------------------------
bool parseNumber (const char*& p, const char* end, double& out)
{
    const char* q = p;
    bool neg = false;
    if (q < end && (*q == '+' || *q == '-')) { neg = *q == '-'; ++q; }
    double mant = 0; int digits = 0, sig = 0, exp10 = 0;
    while (q < end && *q >= '0' && *q <= '9') { if (sig < 18) { mant = mant * 10 + (*q - '0'); if (mant > 0) ++sig; } else ++exp10; ++digits; ++q; }
    if (q < end && *q == '.')
    {
        ++q;
        while (q < end && *q >= '0' && *q <= '9') { if (sig < 18) { mant = mant * 10 + (*q - '0'); --exp10; if (mant > 0) ++sig; } ++digits; ++q; }
    }
    if (digits == 0) return false;
    if (q < end && (*q == 'e' || *q == 'E'))
    {
        const char* e = q + 1; bool eneg = false;
        if (e < end && (*e == '+' || *e == '-')) { eneg = *e == '-'; ++e; }
        if (e < end && *e >= '0' && *e <= '9')
        {
            int ev = 0;
            while (e < end && *e >= '0' && *e <= '9') { if (ev < 10000) ev = ev * 10 + (*e - '0'); ++e; }
            exp10 += eneg ? -ev : ev; q = e;
        }
    }
    const double v = mant * std::pow (10.0, (double) clampv (exp10, -400, 400));
    out = neg ? -v : v; p = q;
    return std::isfinite (out);
}
inline bool isSep (char c) { return c == ' ' || c == '\t' || c == ',' || c == ';' || c == '|' || c == '\r'; }

} // namespace

// =============================================================================================
std::vector<float> makeSweep (const SweepSpec& specIn)
{
    const SweepSpec s = sane (specIn);
    std::vector<float> x = sweepOnly (s);
    x.resize (x.size() + (size_t) std::lround (s.tailSeconds * s.sampleRate), 0.0f);
    return x;
}

LevelReport checkLevel (const float* x, int n)
{
    LevelReport r;
    if (x == nullptr || n <= 0) { r.tooQuiet = true; return r; }
    double pk = 0, sum = 0;
    for (int i = 0; i < n; ++i)
    {
        if (! isFiniteF (x[i])) { r.clipped = true; continue; }
        const double v = std::abs ((double) x[i]);
        pk = std::max (pk, v); sum += v * v;
    }
    r.peakDb = std::max (-200.0, gainToDb (pk));
    r.rmsDb = std::max (-200.0, gainToDb (std::sqrt (sum / n)));
    if (pk >= 0.999) r.clipped = true;
    r.tooQuiet = r.peakDb < -40.0;
    return r;
}

DeconvolveResult deconvolveSweep (const std::vector<float>& recorded, const SweepSpec& specIn, const DeconvolveOptions& opt)
{
    DeconvolveResult r;
    const SweepSpec s = sane (specIn);
    const double sr = s.sampleRate, nyq = 0.5 * sr;
    const std::vector<float> sweep = sweepOnly (s);
    const int ns = (int) sweep.size();
    if (recorded.empty()) { r.warning = "empty recording"; r.tooQuiet = true; return r; }
    const int nr = (int) std::min (recorded.size(), (size_t) ns + (size_t) (kMaxIrSeconds * sr));

    const LevelReport lv = checkLevel (recorded.data(), nr);
    r.clipped = lv.clipped; r.tooQuiet = lv.tooQuiet;
    if (lv.clipped) appendWarning (r.warning, "recording is clipped");
    if (lv.tooQuiet) appendWarning (r.warning, "recording level is too low");
    if (nr < ns) appendWarning (r.warning, "recording is shorter than the sweep");

    double irSec = sanitize (opt.irSeconds, 0.0, kMaxIrSeconds, 0.0);
    if (irSec <= 0) irSec = s.tailSeconds > 0 ? s.tailSeconds : 1.0;
    const int N = nextPow2 (nr + ns);
    const int irLen = clampv ((int) std::lround (irSec * sr), 16, N / 2);

    // ---- H = Y X* / (|X|^2 + eps(f)) ----
    FFTd fft (N);
    std::vector<double> buf ((size_t) N, 0.0);
    std::vector<std::complex<double>> X ((size_t) N / 2 + 1), Y ((size_t) N / 2 + 1);
    for (int i = 0; i < ns; ++i) buf[(size_t) i] = sweep[(size_t) i];
    fft.forwardReal (buf.data(), X.data());
    std::fill (buf.begin(), buf.end(), 0.0);
    for (int i = 0; i < nr; ++i) buf[(size_t) i] = cleanF (recorded[(size_t) i]);
    fft.forwardReal (buf.data(), Y.data());
    double maxP = 0;
    for (const auto& v : X) maxP = std::max (maxP, std::norm (v));
    if (! (maxP > 0)) { r.warning = "invalid sweep"; return r; }
    const double lnIn = std::log (maxP * 1.0e-13);
    const double lnOut = std::log (maxP * std::pow (10.0, sanitize (opt.regularisationDb, -120.0, -10.0, -60.0) / 10.0));
    for (int k = 0; k <= N / 2; ++k)
    {
        const double w = bandWindow (k * sr / N, s.startHz, s.endHz, nyq);
        const double eps = std::exp (w * lnIn + (1.0 - w) * lnOut);
        Y[(size_t) k] = Y[(size_t) k] * std::conj (X[(size_t) k]) / (std::norm (X[(size_t) k]) + eps) * (opt.bandlimit ? w : 1.0);
    }
    fft.inverseReal (Y.data(), buf.data());
    const std::vector<double>& h = buf;                 // circular: negative times at the end

    // ---- linear IR ----
    int lat = 0; double pk = 0;
    for (int i = 0; i < irLen; ++i) if (std::abs (h[(size_t) i]) > pk) { pk = std::abs (h[(size_t) i]); lat = i; }
    r.latencySamples = lat;
    r.ir.resize ((size_t) irLen);
    for (int i = 0; i < irLen; ++i) r.ir[(size_t) i] = (float) h[(size_t) i];
    {
        const int tail = std::max (1, irLen / 10);
        double sum = 0;
        for (int i = irLen - tail; i < irLen; ++i) sum += h[(size_t) i] * h[(size_t) i];
        const double rms = std::sqrt (sum / tail);
        r.peakToNoiseDb = (pk > 0 && rms > 0) ? clampv (20.0 * std::log10 (pk / rms), -200.0, 200.0) : (pk > 0 ? 200.0 : 0.0);
        if (pk > 0 && r.peakToNoiseDb < 30.0) appendWarning (r.warning, "low peak-to-noise ratio");
    }

    // ---- harmonic IRs and THD ----
    const int K = clampv (opt.harmonics, 0, 16);
    if (K >= 2 && pk > 0)
    {
        const double L = sweepRate (s);
        auto dt = [&] (int k) { return L * std::log ((double) k) * sr; };              // samples before the linear IR
        auto pre = [&] (int k) { return std::min (0.005 * sr, 0.25 * (dt (k + 1) - dt (k))); };
        // window [begin, begin+len) of the circular response with a fade-in over `fin` samples and a 10 % fade-out
        auto cut = [&] (double begin, int len, int fin)
        {
            std::vector<float> out ((size_t) len);
            const long long b0 = (long long) std::floor (begin);
            const int fout = std::max (1, len / 10);
            for (int i = 0; i < len; ++i)
            {
                const long long idx = (((b0 + i) % N) + N) % N;
                double g = 1.0;
                if (i < fin) g *= 0.5 - 0.5 * std::cos (kPi * (i + 0.5) / fin);
                if (i >= len - fout) g *= 0.5 - 0.5 * std::cos (kPi * (len - i - 0.5) / fout);
                out[(size_t) i] = (float) (g * h[(size_t) idx]);
            }
            return out;
        };
        const int pre1 = (int) pre (1);
        const std::vector<float> lin = cut (lat - pre1, irLen, pre1);
        const int Nf = nextPow2 (irLen);
        FFTd f2 (Nf);
        std::vector<double> tb ((size_t) Nf);
        std::vector<std::complex<double>> sp ((size_t) Nf / 2 + 1);
        auto powerSpec = [&] (const std::vector<float>& v)
        {
            std::fill (tb.begin(), tb.end(), 0.0);
            for (size_t i = 0; i < v.size() && i < tb.size(); ++i) tb[i] = v[i];
            f2.forwardReal (tb.data(), sp.data());
            std::vector<double> p (sp.size());
            for (size_t i = 0; i < sp.size(); ++i) p[i] = std::norm (sp[i]);
            return p;
        };
        const std::vector<double> pLin = powerSpec (lin);
        double sumSq = 0;
        for (int k = 2; k <= K; ++k)
        {
            const double begin = lat - dt (k) - pre (k), end = lat - dt (k - 1) - pre (k - 1);
            const int len = (int) std::min ((double) irLen, end - begin);
            if (len < 32 || dt (k) + pre (k) >= ns) break;      // harmonics too close together / outside the sweep
            r.harmonicIrs.push_back (cut (begin, len, (int) pre (k)));
            // energy of the harmonic re the fundamental over the band both of them cover
            const double fLo = 1.5 * k * s.startHz, fHi = std::min (s.endHz, 0.98 * nyq) / 1.1;
            double eh = 0, el = 0;
            if (fLo < fHi)
            {
                const std::vector<double> ph = powerSpec (r.harmonicIrs.back());
                const int k1 = (int) std::ceil (fLo * Nf / sr), k2 = std::min (Nf / 2, (int) std::floor (fHi * Nf / sr));
                for (int b = k1; b <= k2; ++b) { eh += ph[(size_t) b]; el += pLin[(size_t) b]; }
            }
            const double thd = el > 0 ? 100.0 * std::sqrt (eh / el) : 0.0;
            r.thdPercentPerHarmonic.push_back (std::isfinite (thd) ? thd : 0.0);
            sumSq += r.thdPercentPerHarmonic.back() * r.thdPercentPerHarmonic.back();
        }
        r.thdPercent = std::sqrt (sumSq);
    }
    return r;
}

std::vector<float> averageSweeps (const std::vector<std::vector<float>>& recordings)
{
    auto usable = [] (const std::vector<float>& t)
    {
        if (t.empty()) return false;
        for (float v : t) if (! isFiniteF (v)) return false;
        return true;
    };
    std::map<size_t, int> lengths;
    std::vector<char> ok (recordings.size(), 0);
    for (size_t i = 0; i < recordings.size(); ++i)
        if (usable (recordings[i])) { ok[i] = 1; ++lengths[recordings[i].size()]; }
    size_t len = 0; int best = 0;
    for (const auto& [l, c] : lengths) if (c > best) { best = c; len = l; }
    if (best == 0) return {};
    std::vector<double> acc (len, 0.0);
    for (size_t i = 0; i < recordings.size(); ++i)
        if (ok[i] && recordings[i].size() == len)
            for (size_t j = 0; j < len; ++j) acc[j] += recordings[i][j];
    std::vector<float> out (len);
    for (size_t j = 0; j < len; ++j) out[j] = (float) (acc[j] / best);
    return out;
}

int estimateLatency (const std::vector<float>& rec, const SweepSpec& spec)
{
    if (rec.empty()) return 0;
    const SweepSpec s = sane (spec);
    DeconvolveOptions o; o.harmonics = 0;
    const double extra = (double) rec.size() / s.sampleRate - s.seconds;
    o.irSeconds = clampv (std::max (extra, s.tailSeconds), 0.05, kMaxIrSeconds);
    const DeconvolveResult r = deconvolveSweep (rec, s, o);
    return r.latencySamples;
}

// =============================================================================================
AudioBuffer removeNoiseFloor (const AudioBuffer& ir, double extendToDb, uint64_t seed)
{
    AudioBuffer out;
    const double sr = sanitize (ir.sampleRate, kMinSampleRate, kMaxSampleRate, 48000.0);
    out.sampleRate = sr;
    const int nCh = std::min (ir.numChannels(), kMaxChannels);
    if (nCh <= 0) return out;
    const int maxLen = (int) (kMaxIrSeconds * sr);
    size_t longest = 0;
    for (int c = 0; c < nCh; ++c) longest = std::max (longest, ir.ch[(size_t) c].size());
    const int n = (int) std::min (longest, (size_t) maxLen);
    // sanitised, equal-length copy
    std::vector<std::vector<float>> in ((size_t) nCh, std::vector<float> ((size_t) n, 0.0f));
    double peak = 0;
    for (int c = 0; c < nCh; ++c)
        for (int i = 0; i < std::min (n, (int) ir.ch[(size_t) c].size()); ++i)
        {
            const float v = cleanF (ir.ch[(size_t) c][(size_t) i]);
            in[(size_t) c][(size_t) i] = v; peak = std::max (peak, (double) std::abs (v));
        }
    if (n < 256 || ! (peak > 0)) { out.ch = std::move (in); return out; }
    const double targetDb = 20.0 * std::log10 (peak) + sanitize (extendToDb, -200.0, -20.0, -100.0);

    struct Plan { bool replace = false; int trunc = 0; double slope = 0, noiseDb = -300; int t1 = 0, t2 = 0, end = 0; };
    std::vector<std::vector<std::vector<float>>> bands ((size_t) nCh);
    std::vector<std::array<Plan, kNumBands>> plans ((size_t) nCh);
    int outLen = 1;
    for (int c = 0; c < nCh; ++c)
    {
        double bbNoise = -300, bbSlope = 0;
        const int bbTrunc = lundebyTruncation (in[(size_t) c].data(), n, sr, &bbNoise, &bbSlope);
        bands[(size_t) c] = splitOctaveBands (in[(size_t) c].data(), n, sr);
        for (int b = 0; b < kNumBands; ++b)
        {
            Plan& p = plans[(size_t) c][(size_t) b];
            p.trunc = lundebyTruncation (bands[(size_t) c][(size_t) b].data(), n, sr, &p.noiseDb, &p.slope);
            const bool slopeOk = std::isfinite (p.slope) && p.slope < -0.5;
            if (p.trunc < n && slopeOk) p.replace = true;
            else if (p.noiseDb > -250.0 && bbTrunc < n && bbSlope < -0.5)
            {
                // band without a usable decay of its own (noise only, or too little dynamic range):
                // borrow the broadband truncation point and decay rate
                p.replace = true; p.slope = bbSlope;
                if (p.trunc >= n) p.trunc = bbTrunc;
            }
            if (! p.replace) { outLen = std::max (outLen, n); continue; }
            p.slope = std::max (p.slope, -6000.0);
            const double perDb = sr / -p.slope;                 // samples per dB of decay
            p.t2 = clampv ((int) std::lround (p.trunc - 3.0 * perDb), 1, n);
            p.t1 = clampv ((int) std::lround (p.trunc - 10.0 * perDb), 0, p.t2 - 1);
            if (p.t2 - p.t1 < 16) p.t1 = std::max (0, p.t2 - 16);
            const double endS = p.trunc + std::max (0.0, p.noiseDb - targetDb) * perDb;
            p.end = (int) clampv (endS, (double) p.t2, (double) maxLen);
            outLen = std::max (outLen, p.end);
        }
    }
    outLen = clampv (outLen, 1, maxLen);

    out.ch.assign ((size_t) nCh, std::vector<float> ((size_t) outLen, 0.0f));
    const int fadeEnd = std::max (1, (int) (0.01 * sr));
    std::vector<float> white ((size_t) outLen);
    for (int c = 0; c < nCh; ++c)
    {
        Rng rng (seed * 0x9E3779B97F4A7C15ull + 0xD1B54A32D192ED03ull * (uint64_t) (c + 1));
        for (auto& v : white) v = (float) rng.gaussian();
        const auto noise = splitOctaveBands (white.data(), outLen, sr);
        auto& y = out.ch[(size_t) c];
        for (int b = 0; b < kNumBands; ++b)
        {
            const Plan& p = plans[(size_t) c][(size_t) b];
            const auto& x = bands[(size_t) c][(size_t) b];
            if (! p.replace)
            {
                for (int i = 0; i < std::min (n, outLen); ++i) y[(size_t) i] += x[(size_t) i];
                continue;
            }
            const auto& nz = noise[(size_t) b];
            double sum = 0;
            for (float v : nz) sum += (double) v * v;
            const double norm = sum > 0 ? 1.0 / std::sqrt (sum / outLen) : 0.0;
            const int last = std::min (outLen, std::max (p.end, p.t2));
            for (int i = 0; i < last; ++i)
            {
                if (i < p.t1) { y[(size_t) i] += x[(size_t) i]; continue; }
                const double u = clampv ((double) (i - p.t1) / (p.t2 - p.t1), 0.0, 1.0);
                double v = i < p.t2 ? std::cos (0.5 * kPi * u) * x[(size_t) i] : 0.0;
                if (i < p.end)
                {
                    const double amp = std::pow (10.0, (p.noiseDb + p.slope * (i - p.trunc) / sr) / 20.0);
                    const double g = std::sin (0.5 * kPi * u) * std::min (1.0, (double) (p.end - i) / fadeEnd);
                    v += g * amp * norm * nz[(size_t) i];
                }
                y[(size_t) i] += (float) v;
            }
        }
    }
    return out;
}

// =============================================================================================
bool CalibrationCurve::valid() const
{
    if (hz.size() < 2 || hz.size() != db.size()) return false;
    for (size_t i = 0; i < hz.size(); ++i)
    {
        if (! std::isfinite (hz[i]) || ! std::isfinite (db[i]) || ! (hz[i] > 0)) return false;
        if (i > 0 && ! (hz[i] > hz[i - 1])) return false;
    }
    return true;
}

double CalibrationCurve::dbAt (double f) const
{
    const size_t n = std::min (hz.size(), db.size());
    if (n == 0) return 0.0;
    if (! (f > hz[0])) return db[0];                            // also NaN
    if (f >= hz[n - 1]) return db[n - 1];
    const size_t i = (size_t) (std::upper_bound (hz.begin(), hz.begin() + (std::ptrdiff_t) n, f) - hz.begin());
    if (i == 0 || i >= n) return db[n - 1];
    const double h0 = hz[i - 1], h1 = hz[i];
    if (! (h0 > 0) || ! (h1 > h0)) return db[i - 1];
    const double t = std::log (f / h0) / std::log (h1 / h0);
    return db[i - 1] + (db[i] - db[i - 1]) * clampv (t, 0.0, 1.0);
}

CalibrationCurve parseCalibration (const std::string& text)
{
    CalibrationCurve c;
    const size_t maxBytes = 8u << 20, maxPoints = 65536;
    const char* p = text.data();
    const char* const end = p + std::min (text.size(), maxBytes);
    std::vector<std::pair<double, double>> pts;
    std::string line;
    while (p < end && pts.size() < maxPoints)
    {
        const char* e = p;
        while (e < end && *e != '\n') ++e;
        line.assign (p, (size_t) std::min<std::ptrdiff_t> (e - p, 512));
        p = e < end ? e + 1 : end;

        // "Sens Factor =-1.378dB, SERNO: ..." (miniDSP)
        const size_t sf = line.find ("Sens Factor");
        if (sf != std::string::npos)
        {
            const size_t eq = line.find ('=', sf);
            if (eq != std::string::npos)
            {
                const char* q = line.data() + eq + 1; const char* qe = line.data() + line.size();
                while (q < qe && *q == ' ') ++q;
                double v = 0;
                if (parseNumber (q, qe, v)) c.sensitivityDb = clampv (v, -200.0, 200.0);
            }
            continue;
        }
        size_t i = 0;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        if (i >= line.size()) continue;
        const char first = line[i];
        if (! ((first >= '0' && first <= '9') || first == '.' || first == '+' || first == '-')) continue;   // comment / header
        // decimal comma: commas next to another separator style ("20,0 <tab> -1,5")
        if (line.find (',') != std::string::npos && line.find_first_of (" \t;", i) != std::string::npos)
        {
            bool decimalComma = true;
            for (size_t k = i; k + 1 < line.size(); ++k)
                if (line[k] == ',' && ! (line[k + 1] >= '0' && line[k + 1] <= '9')) { decimalComma = false; break; }
            if (decimalComma) for (auto& ch : line) if (ch == ',') ch = '.';
        }
        const char* q = line.data() + i; const char* qe = line.data() + line.size();
        double f = 0, d = 0;
        if (! parseNumber (q, qe, f)) continue;
        if (q < qe && ! isSep (*q)) continue;
        while (q < qe && isSep (*q)) ++q;
        if (! parseNumber (q, qe, d)) continue;
        if (! (f > 0) || f > 1.0e6 || ! std::isfinite (d)) continue;
        pts.emplace_back (f, clampv (d, -200.0, 200.0));
    }
    std::stable_sort (pts.begin(), pts.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& pt : pts)
    {
        if (! c.hz.empty() && ! (pt.first > c.hz.back())) continue;
        c.hz.push_back (pt.first); c.db.push_back (pt.second);
    }
    return c;
}

void applyCalibration (AudioBuffer& ir, const CalibrationCurve& cal, bool minimumPhase, double maxBoostDb)
{
    if (! cal.valid()) return;
    const double sr = ir.sampleRate;
    if (! std::isfinite (sr) || sr < kMinSampleRate || sr > kMaxSampleRate) return;
    const double lim = sanitize (maxBoostDb, 0.0, 60.0, 20.0);
    const double lo = cal.hz.front(), hi = cal.hz.back();
    const size_t maxLen = (size_t) (kMaxIrSeconds * sr);

    int curN = 0;
    std::unique_ptr<FFTd> fft;
    std::vector<std::complex<double>> G, X;
    std::vector<double> buf;
    const int nCh = std::min (ir.numChannels(), kMaxChannels);
    for (int c = 0; c < nCh; ++c)
    {
        auto& x = ir.ch[(size_t) c];
        if (x.empty() || x.size() > maxLen) continue;
        const int n = (int) x.size();
        const int N = nextPow2 (2 * std::max (n, 8192));
        if (N != curN)
        {
            curN = N;
            fft = std::make_unique<FFTd> (N);
            G.assign ((size_t) N / 2 + 1, 0.0); X.resize ((size_t) N / 2 + 1); buf.assign ((size_t) N, 0.0);
            std::vector<double> lnMag ((size_t) N / 2 + 1);
            for (int k = 0; k <= N / 2; ++k)
            {
                const double f = k * sr / N;
                double taper = 1.0;
                if (! (f > 0)) taper = 0.0;
                else if (f < lo) taper = std::max (0.0, 1.0 - std::log2 (lo / f));
                else if (f > hi) taper = std::max (0.0, 1.0 - std::log2 (f / hi));
                const double corrDb = clampv (-taper * cal.dbAt (f), -lim, lim);
                lnMag[(size_t) k] = corrDb * std::log (10.0) / 20.0;
            }
            if (! minimumPhase)
                for (int k = 0; k <= N / 2; ++k) G[(size_t) k] = std::exp (lnMag[(size_t) k]);
            else
            {
                // minimum phase from the real cepstrum (fold the anti-causal half onto the causal one)
                for (int k = 0; k <= N / 2; ++k) X[(size_t) k] = lnMag[(size_t) k];
                fft->inverseReal (X.data(), buf.data());
                for (int i = 1; i < N / 2; ++i) { buf[(size_t) i] *= 2.0; buf[(size_t) (N - i)] = 0.0; }
                fft->forwardReal (buf.data(), X.data());
                for (int k = 0; k <= N / 2; ++k) G[(size_t) k] = std::exp (X[(size_t) k]);
                G[0] = G[0].real(); G[(size_t) N / 2] = G[(size_t) N / 2].real();
            }
        }
        std::fill (buf.begin(), buf.end(), 0.0);
        for (int i = 0; i < n; ++i) buf[(size_t) i] = cleanF (x[(size_t) i]);
        fft->forwardReal (buf.data(), X.data());
        for (int k = 0; k <= N / 2; ++k) X[(size_t) k] *= G[(size_t) k];
        fft->inverseReal (X.data(), buf.data());
        for (int i = 0; i < n; ++i) x[(size_t) i] = (float) buf[(size_t) i];
    }
}

} // namespace cbr2
