#include "cbr2/edit.h"
#include "cbr2/fft.h"

namespace cbr2 {
namespace {

constexpr int kMaxOps = 256, kMaxEnvPoints = 4096, kMaxEqBands = 32;

double finiteOr (double v, double fb) { return std::isfinite (v) ? v : fb; }
int secToSamples (double sec, double sr, int n) { return (int) clampv (std::llround (sanitize (sec, 0.0, kMaxIrSeconds, 0.0) * sr), 0ll, (long long) n); }
int maxSamples (double sr) { return (int) (kMaxIrSeconds * sr); }
float raisedCos (double x) { x = clampv (x, 0.0, 1.0); return (float) (0.5 - 0.5 * std::cos (kPi * x)); }
double dbGainMute (double db) { db = sanitize (db, -120.0, 24.0, 0.0); return db <= -120.0 ? 0.0 : dbToGain (db); }

/// Copy with all limits enforced: sample rate, channel count, length, equal channel lengths, finite samples.
AudioBuffer sanitized (const AudioBuffer& src)
{
    AudioBuffer o;
    o.sampleRate = sanitize (src.sampleRate, kMinSampleRate, kMaxSampleRate, 48000.0);
    const int nc = std::min (src.numChannels(), kMaxChannels);
    size_t n = 0;
    for (int c = 0; c < nc; ++c) n = std::max (n, src.ch[(size_t) c].size());
    n = std::min (n, (size_t) maxSamples (o.sampleRate));
    o.ch.resize ((size_t) nc);
    for (int c = 0; c < nc; ++c)
    {
        auto& d = o.ch[(size_t) c]; const auto& s = src.ch[(size_t) c];
        d.assign (s.begin(), s.begin() + (std::ptrdiff_t) std::min (n, s.size()));
        d.resize (n, 0.0f);
        for (auto& v : d) if (! std::isfinite (v)) v = 0.0f; else v = clampv (v, -1.0e6f, 1.0e6f);
    }
    return o;
}

int findOnset (const AudioBuffer& x)
{
    const float p = x.peak();
    if (! (p > 0)) return 0;
    const float thr = 0.1f * p;
    const int n = x.numSamples();
    for (int i = 0; i < n; ++i)
        for (auto& c : x.ch) if (std::abs (c[(size_t) i]) >= thr) return i;
    return 0;
}

// ---- decay estimation ----------------------------------------------------------------------
struct Decay { bool valid = false; double t60 = 0; int knee = 0; };

int decayBlock (double sr) { return std::max (1, (int) std::lround (sr * 0.005)); }
/// Adds the energy of 5 ms blocks after the onset to E.
void addBlockEnergies (std::vector<double>& E, const float* x, int n, int onset, double sr)
{
    const int block = decayBlock (sr), nb = std::max (0, (n - onset) / block);
    E.resize ((size_t) nb, 0.0);
    for (int i = 0; i < nb; ++i)
    {
        const float* p = x + onset + (size_t) i * block; double e = 0;
        for (int k = 0; k < block; ++k) e += (double) p[k] * p[k];
        E[(size_t) i] += e;
    }
}

/// Fits the decay of block energies E (see addBlockEnergies). knee = sample index at which the decay
/// reaches a (stationary) noise floor, or n when there is none.
Decay estimateDecay (const std::vector<double>& E, int n, int onset, double sr)
{
    Decay d; d.knee = n;
    const int block = decayBlock (sr);
    const int nb = (int) E.size();
    if (nb < 8) return d;
    std::vector<double> L ((size_t) nb);
    int ip = 0; double emax = 0;
    for (int i = 0; i < nb; ++i)
    {
        const double e = E[(size_t) i];
        if (e > emax) { emax = e; ip = i; }
        L[(size_t) i] = 10.0 * std::log10 (e + 1e-300);
    }
    if (! (emax > 0)) return d;
    const double peakDb = 10.0 * std::log10 (emax);
    const int tailN = std::max (2, nb / 10);
    auto meanDb = [&] (int from, int to) { double s = 0; for (int i = from; i < to; ++i) s += std::pow (10.0, 0.1 * L[(size_t) i]); return 10.0 * std::log10 (s / std::max (1, to - from) + 1e-300); };
    double noiseDb = meanDb (nb - tailN, nb);
    // still decaying at the very end -> there is no visible noise floor
    const bool hasFloor = nb >= 3 * tailN && std::abs (meanDb (nb - 2 * tailN, nb - tailN) - noiseDb) < 1.0 && noiseDb > peakDb - 140.0;
    if (! hasFloor) noiseDb = -1e9;

    auto fit = [&] (double stopDb, double& slope, double& icpt) -> bool
    {
        int i0 = ip + 1;
        while (i0 < nb && L[(size_t) i0] > peakDb - 5.0) ++i0;
        int i1 = i0;
        const double lowest = std::max (stopDb, peakDb - 65.0);
        while (i1 < nb && L[(size_t) i1] > lowest) ++i1;
        if (i1 - i0 < 4) return false;
        double sx = 0, sy = 0, sxx = 0, sxy = 0; const double m = i1 - i0;
        for (int i = i0; i < i1; ++i) { sx += i; sy += L[(size_t) i]; sxx += (double) i * i; sxy += i * L[(size_t) i]; }
        const double den = m * sxx - sx * sx;
        if (std::abs (den) < 1e-12) return false;
        slope = (m * sxy - sx * sy) / den; icpt = (sy - slope * sx) / m;
        return slope < -1e-9;
    };
    double slope = 0, icpt = 0;
    bool ok = fit (noiseDb + 10.0, slope, icpt);
    if (! ok) ok = fit (-1e9, slope, icpt);      // poor dynamic range: use everything after the peak
    if (! ok) return d;
    d.valid = true;
    d.t60 = clampv (-60.0 / slope * block / sr, 0.005, 1000.0);
    if (hasFloor)
    {
        const double ix = (noiseDb - icpt) / slope;
        d.knee = onset + (int) clampv (ix * block, (double) (ip + 4) * block, (double) (n - onset));
    }
    return d;
}

/// exp(k * t) after the onset; for boosts the exponent is frozen at the knee.
void applyDecayGain (float* x, int n, int onset, double sr, double t60, double factor, int knee)
{
    factor = sanitize (factor, 0.05, 20.0, 1.0);
    if (factor == 1.0 || ! (t60 > 0)) return;
    const double k = std::log (1000.0) / t60 * (1.0 - 1.0 / factor) / sr;   // per sample
    const double capHi = std::log (1.0e4), capLo = -46.0;
    const int hold = k > 0 ? std::max (onset, knee) : n;
    for (int i = onset + 1; i < n; ++i)
    {
        const double e = clampv (k * (std::min (i, hold) - onset), capLo, capHi);
        x[i] = (float) (x[i] * std::exp (e));
    }
}

void opDecayScale (AudioBuffer& x, double factor)
{
    const int n = x.numSamples(); if (n < 2) return;
    const int onset = findOnset (x);
    std::vector<double> E; for (auto& c : x.ch) addBlockEnergies (E, c.data(), n, onset, x.sampleRate);
    const Decay d = estimateDecay (E, n, onset, x.sampleRate);
    if (! d.valid) return;
    for (auto& c : x.ch) applyDecayGain (c.data(), n, onset, x.sampleRate, d.t60, factor, d.knee);
}

void opBandDecay (AudioBuffer& x, const BandArray& factors)
{
    const int n = x.numSamples(); if (n < 2) return;
    BandArray f; bool any = false;
    for (int b = 0; b < kNumBands; ++b) { f[(size_t) b] = sanitize (factors[(size_t) b], 0.05, 20.0, 1.0); any = any || f[(size_t) b] != 1.0; }
    if (! any) return;
    const int onset = findOnset (x);
    const double sr = x.sampleRate;
    if ((n - onset) / decayBlock (sr) < 8) return;      // too short for a decay fit
    // pass 1: per-band decay fit over all channels; pass 2: apply. The band split is cached for small
    // buffers and recomputed otherwise (bounded memory for many-channel IRs).
    const bool cache = (double) n * x.numChannels() * kNumBands <= 3.0e7;
    std::vector<std::vector<std::vector<float>>> cached;   // [ch][band]
    std::array<std::vector<double>, kNumBands> E;
    for (auto& c : x.ch)
    {
        auto bands = splitOctaveBands (c.data(), n, sr);
        for (int b = 0; b < kNumBands; ++b) if (f[(size_t) b] != 1.0) addBlockEnergies (E[(size_t) b], bands[(size_t) b].data(), n, onset, sr);
        if (cache) cached.push_back (std::move (bands));
    }
    std::array<Decay, kNumBands> dec;
    for (int b = 0; b < kNumBands; ++b) if (f[(size_t) b] != 1.0) dec[(size_t) b] = estimateDecay (E[(size_t) b], n, onset, sr);
    for (size_t c = 0; c < x.ch.size(); ++c)
    {
        auto bands = cache ? std::move (cached[c]) : splitOctaveBands (x.ch[c].data(), n, sr);
        auto& out = x.ch[c];
        for (int b = 0; b < kNumBands; ++b)
        {
            if (f[(size_t) b] == 1.0 || ! dec[(size_t) b].valid) continue;
            auto& band = bands[(size_t) b];
            for (int i = 0; i < n; ++i) out[(size_t) i] -= band[(size_t) i];
            applyDecayGain (band.data(), n, onset, sr, dec[(size_t) b].t60, f[(size_t) b], dec[(size_t) b].knee);
            for (int i = 0; i < n; ++i) out[(size_t) i] += band[(size_t) i];
        }
    }
}

// ---- simple time-domain ops ------------------------------------------------------------------
void cutRange (AudioBuffer& x, int s0, int e0)
{
    const int n = x.numSamples(); if (n == 0) return;
    s0 = clampv (s0, 0, n - 1); e0 = clampv (e0, s0 + 1, n);
    const int pre = std::min (s0, (int) std::lround (0.0005 * x.sampleRate));
    const int len = e0 - (s0 - pre);
    const int fo = e0 < n ? std::min (len / 2, (int) std::lround (0.002 * x.sampleRate)) : 0;
    for (auto& c : x.ch)
    {
        c.erase (c.begin(), c.begin() + (s0 - pre)); c.resize ((size_t) len);
        for (int i = 0; i < pre; ++i) c[(size_t) i] *= raisedCos ((i + 0.5) / pre);
        for (int i = 0; i < fo; ++i) c[(size_t) (len - 1 - i)] *= raisedCos ((i + 0.5) / fo);
    }
}

void opFade (AudioBuffer& x, double inSec, double outSec, double curve)
{
    const int n = x.numSamples();
    const int fi = secToSamples (inSec, x.sampleRate, n), fo = secToSamples (outSec, x.sampleRate, n);
    const double p = std::pow (4.0, sanitize (curve, -1.0, 1.0, 0.0));
    for (auto& c : x.ch)
    {
        for (int i = 0; i < fi; ++i) c[(size_t) i] *= (float) std::pow ((double) raisedCos ((i + 0.5) / fi), p);
        for (int i = 0; i < fo; ++i) c[(size_t) (n - 1 - i)] *= (float) std::pow ((double) raisedCos ((i + 0.5) / fo), p);
    }
}

void opEnvelope (AudioBuffer& x, const std::vector<EnvelopePoint>& ptsIn)
{
    std::vector<EnvelopePoint> pts;
    for (auto& p : ptsIn)
    {
        if ((int) pts.size() >= kMaxEnvPoints) break;
        pts.push_back ({ sanitize (p.t, 0.0, kMaxIrSeconds, 0.0), sanitize (p.gainDb, -120.0, 24.0, 0.0) });
    }
    if (pts.empty()) return;
    std::stable_sort (pts.begin(), pts.end(), [] (const EnvelopePoint& a, const EnvelopePoint& b) { return a.t < b.t; });
    const int n = x.numSamples();
    std::vector<float> g ((size_t) n);
    size_t seg = 0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / x.sampleRate;
        while (seg + 1 < pts.size() && pts[seg + 1].t <= t) ++seg;
        double db;
        if (t <= pts.front().t) db = pts.front().gainDb;
        else if (seg + 1 >= pts.size()) db = pts.back().gainDb;
        else
        {
            const double span = pts[seg + 1].t - pts[seg].t;
            const double u = span > 1e-9 ? raisedCos ((t - pts[seg].t) / span) : 1.0;
            db = pts[seg].gainDb + u * (pts[seg + 1].gainDb - pts[seg].gainDb);
        }
        g[(size_t) i] = db <= -119.999 ? 0.0f : (float) dbToGain (db);
    }
    for (auto& c : x.ch) for (int i = 0; i < n; ++i) c[(size_t) i] *= g[(size_t) i];
}

void opDarken (AudioBuffer& x, double amount, double startSec)
{
    amount = sanitize (amount, 0.0, 1.0, 0.0);
    const int n = x.numSamples();
    if (amount <= 0 || n < 2) return;
    const double sr = x.sampleRate, start = sanitize (startSec, 0.0, kMaxIrSeconds, 0.0);
    const int W = nextPow2 ((int) (sr * 0.021)), hop = W / 4;
    FFTf fft (W);
    std::vector<float> win ((size_t) W), frame ((size_t) W), shape ((size_t) W / 2 + 1);
    for (int i = 0; i < W; ++i) win[(size_t) i] = (float) std::sqrt (0.5 - 0.5 * std::cos (kTwoPi * i / W));
    const double C = 160.0 * amount * amount;
    for (int k = 0; k <= W / 2; ++k) shape[(size_t) k] = (float) (C * std::pow (k * sr / W / 10000.0, 1.5));   // dB per second
    std::vector<std::complex<float>> spec ((size_t) W / 2 + 1);
    std::vector<float> out;
    for (auto& c : x.ch)
    {
        out.assign ((size_t) n + 2 * (size_t) W, 0.0f);
        for (int s = -W + hop; s < n; s += hop)
        {
            for (int i = 0; i < W; ++i) { const int j = s + i; frame[(size_t) i] = (j >= 0 && j < n) ? c[(size_t) j] * win[(size_t) i] : 0.0f; }
            const double dt = (s + W / 2) / sr - start;
            if (dt > 0)
            {
                fft.forwardReal (frame.data(), spec.data());
                for (int k = 0; k <= W / 2; ++k) spec[(size_t) k] *= (float) std::pow (10.0, -std::min (120.0, shape[(size_t) k] * dt) / 20.0);
                fft.inverseReal (spec.data(), frame.data());
            }
            float* o = out.data() + s + W;
            for (int i = 0; i < W; ++i) o[i] += frame[(size_t) i] * win[(size_t) i];
        }
        for (int i = 0; i < n; ++i) c[(size_t) i] = 0.5f * out[(size_t) (i + W)];
    }
}

void opReverse (AudioBuffer& x)
{
    const int n = x.numSamples();
    const int f = std::min (n / 10, (int) std::lround (0.005 * x.sampleRate));
    for (auto& c : x.ch)
    {
        std::reverse (c.begin(), c.end());
        for (int i = 0; i < f; ++i) c[(size_t) i] *= raisedCos ((i + 0.5) / f);
    }
}

void opPreDelay (AudioBuffer& x, double ms)
{
    const int n = x.numSamples(); if (n == 0) return;
    int d = (int) std::lround (sanitize (ms, 0.0, 1000.0, 0.0) * 0.001 * x.sampleRate);
    d = std::min (d, maxSamples (x.sampleRate) - n);
    if (d <= 0) return;
    const int onset = findOnset (x);
    const int pos = std::max (0, onset - (int) std::lround (0.0005 * x.sampleRate));
    for (auto& c : x.ch) c.insert (c.begin() + pos, (size_t) d, 0.0f);
}

void opStereoWidth (AudioBuffer& x, double width)
{
    const double w = sanitize (width, 0.0, 2.0, 1.0);
    const int nc = x.numChannels(), n = x.numSamples();
    if (w == 1.0 || (nc != 2 && nc != 4)) return;
    for (int p = 0; p + 1 < nc; p += 2)
    {
        auto& l = x.ch[(size_t) p]; auto& r = x.ch[(size_t) p + 1];
        for (int i = 0; i < n; ++i)
        {
            const double m = 0.5 * (l[(size_t) i] + r[(size_t) i]), s = 0.5 * (l[(size_t) i] - r[(size_t) i]) * w;
            l[(size_t) i] = (float) (m + s); r[(size_t) i] = (float) (m - s);
        }
    }
}

void opGate (AudioBuffer& x, double thrDb, double holdMs, double relMs)
{
    const int n = x.numSamples(); if (n < 2) return;
    const double sr = x.sampleRate;
    const int win = std::max (1, (int) std::lround (0.010 * sr));
    std::vector<double> env ((size_t) n);
    double acc = 0;
    // centred moving energy over all channels
    std::vector<double> e2 ((size_t) n, 0.0);
    for (auto& c : x.ch) for (int i = 0; i < n; ++i) e2[(size_t) i] += (double) c[(size_t) i] * c[(size_t) i];
    const int h = win / 2;
    for (int i = 0; i < std::min (n, h); ++i) acc += e2[(size_t) i];
    int ip = 0; double pk = 0;
    for (int i = 0; i < n; ++i)
    {
        if (i + h < n) acc += e2[(size_t) (i + h)];
        if (i - h - 1 >= 0) acc -= e2[(size_t) (i - h - 1)];
        env[(size_t) i] = std::max (acc, 0.0);
        if (env[(size_t) i] > pk) { pk = env[(size_t) i]; ip = i; }
    }
    if (! (pk > 0)) return;
    const double thr = pk * std::pow (10.0, sanitize (thrDb, -80.0, 0.0, -20.0) / 10.0);
    int tg = ip; while (tg < n && env[(size_t) tg] >= thr) ++tg;
    if (tg >= n) return;
    const int hold = (int) std::lround (sanitize (holdMs, 0.0, 5000.0, 0.0) * 0.001 * sr);
    const int rel = std::max (1, (int) std::lround (sanitize (relMs, 1.0, 5000.0, 30.0) * 0.001 * sr));
    const long long cs = (long long) tg + hold;
    for (auto& c : x.ch)
        for (long long i = cs; i < n; ++i)
            c[(size_t) i] = i - cs >= rel ? 0.0f : c[(size_t) i] * (1.0f - raisedCos ((i - cs + 0.5) / rel));
}

void opSwell (AudioBuffer& x, double amount, double timeSec)
{
    amount = sanitize (amount, 0.0, 1.0, 0.0);
    const int n = x.numSamples(); if (amount <= 0 || n < 2) return;
    double T = finiteOr (timeSec, 0.0); if (! (T > 0)) T = 0.3 * x.seconds();
    T = clampv (T, 0.005, kMaxIrSeconds) * x.sampleRate;
    const int onset = findOnset (x);
    for (auto& c : x.ch)
        for (int i = 0; i < n; ++i)
        {
            const double s = clampv ((i - onset) / T, 0.0, 1.0);
            if (s >= 1.0) break;
            c[(size_t) i] *= (float) ((1.0 - amount) + amount * s * s);
        }
}

void opBalance (AudioBuffer& x, double gd, double ge, double gl)
{
    if (gd == 1.0 && ge == 1.0 && gl == 1.0) return;
    IrSegments s = segmentIr (x);
    const int n = x.numSamples();
    for (size_t c = 0; c < x.ch.size(); ++c)
        for (int i = 0; i < n; ++i)
            x.ch[c][(size_t) i] = (float) (gd * s.direct.ch[c][(size_t) i] + ge * s.early.ch[c][(size_t) i] + gl * s.late.ch[c][(size_t) i]);
}

void opNormalize (AudioBuffer& x, double targetDb, double mode)
{
    const double t = sanitize (targetDb, -120.0, 24.0, 0.0);
    double cur;
    if (finiteOr (mode, 0.0) >= 0.5) cur = x.numChannels() > 0 ? 10.0 * std::log10 (x.energy() / x.numChannels() + 1e-300) : -3000.0;
    else cur = x.peak() > 0 ? gainToDb (x.peak()) : -3000.0;
    if (cur < -280.0) return;
    x.applyGain ((float) dbToGain (t - cur));
}

Biquad makeEqBiquad (const EqBand& b, double sr)
{
    const double hz = sanitize (b.hz, 10.0, 0.49 * sr, 1000.0), g = sanitize (b.gainDb, -36.0, 36.0, 0.0), q = sanitize (b.q, 0.1, 20.0, 0.7071);
    const double slope = clampv (q / 0.7071, 0.1, 1.0);
    switch (b.type)
    {
        case EqBand::LowShelf:  return Biquad::lowShelf (sr, hz, g, slope);
        case EqBand::HighShelf: return Biquad::highShelf (sr, hz, g, slope);
        case EqBand::LowCut:    return Biquad::highpass (sr, hz, q);
        case EqBand::HighCut:   return Biquad::lowpass (sr, hz, q);
        case EqBand::Peak:      break;
    }
    return Biquad::peak (sr, hz, q, g);
}

void opEq (AudioBuffer& x, const std::vector<EqBand>& bands)
{
    int used = 0;
    for (auto& b : bands)
    {
        if (used >= kMaxEqBands) break;
        if (! b.enabled) continue;
        ++used;
        const Biquad proto = makeEqBiquad (b, x.sampleRate);
        for (auto& c : x.ch) { Biquad q = proto; q.processBlock (c.data(), (int) c.size()); }
    }
}

void scrub (AudioBuffer& x)
{
    const size_t maxN = (size_t) maxSamples (x.sampleRate);
    for (auto& c : x.ch)
    {
        if (c.size() > maxN) c.resize (maxN);
        for (auto& v : c) if (! std::isfinite (v)) v = 0.0f; else v = clampv (v, -1.0e6f, 1.0e6f);
    }
}

} // namespace

// ---- public ---------------------------------------------------------------------------------
std::vector<double> eqResponseDb (const std::vector<EqBand>& bands, double sampleRate, const std::vector<double>& hz)
{
    const double sr = sanitize (sampleRate, kMinSampleRate, kMaxSampleRate, 48000.0);
    std::vector<double> out (hz.size(), 0.0);
    int used = 0;
    for (auto& b : bands)
    {
        if (used >= kMaxEqBands) break;
        if (! b.enabled) continue;
        ++used;
        const Biquad q = makeEqBiquad (b, sr);
        for (size_t i = 0; i < hz.size(); ++i)
            out[i] += gainToDb (q.magnitude (sanitize (hz[i], 0.0, 0.5 * sr, 1000.0), sr));
    }
    for (auto& v : out) v = sanitize (v, -300.0, 300.0, 0.0);
    return out;
}

double irLoudnessDb (const AudioBuffer& irIn)
{
    const double sr = sanitize (irIn.sampleRate, kMinSampleRate, kMaxSampleRate, 48000.0);
    const Biquad shelf = Biquad::highShelf (sr, 1500.0, 4.0), hp = Biquad::highpass (sr, 38.0, 0.5);
    const size_t maxN = (size_t) maxSamples (sr);
    double e = 0;
    for (int c = 0; c < std::min (irIn.numChannels(), kMaxChannels); ++c)
    {
        Biquad a = shelf, b = hp;
        const auto& x = irIn.ch[(size_t) c];
        const size_t n = std::min (x.size(), maxN);
        for (size_t i = 0; i < n; ++i)
        {
            const double v = std::isfinite (x[i]) ? x[i] : 0.0;
            const double y = b.process (a.process (v));
            e += y * y;
        }
        // ring-out of the weighting filters (matters for very short IRs)
        for (int i = 0; i < (int) (0.05 * sr); ++i) { const double y = b.process (a.process (0.0)); e += y * y; }
    }
    return e > 1e-20 ? 10.0 * std::log10 (e) : -200.0;
}

IrSegments segmentIr (const AudioBuffer& irIn)
{
    IrSegments s;
    const AudioBuffer x = sanitized (irIn);
    const int n = x.numSamples(), nc = x.numChannels();
    const double sr = x.sampleRate;
    s.direct = AudioBuffer (nc, n, sr); s.early = AudioBuffer (nc, n, sr); s.late = AudioBuffer (nc, n, sr);
    if (n == 0 || nc == 0) return s;
    const int onset = findOnset (x);

    // normalised echo density (Abel & Huang): fraction of samples outside one (Hann-weighted) standard
    // deviation, relative to the Gaussian expectation erfc(1/sqrt(2)).
    const int W = std::max (16, (int) std::lround (0.02 * sr)) | 1, hop = std::max (1, W / 8);
    const int lo = onset + (int) std::lround (0.020 * sr), hi = onset + (int) std::lround (0.200 * sr);
    std::vector<double> win ((size_t) W); double wsum = 0;
    for (int i = 0; i < W; ++i) { win[(size_t) i] = 0.5 - 0.5 * std::cos (kTwoPi * (i + 0.5) / W); wsum += win[(size_t) i]; }
    int mix = hi;
    for (int centre = onset + W / 2 + (int) std::lround (0.003 * sr); centre < hi && centre + W / 2 < n; centre += hop)
    {
        double eta = 0; int cnt = 0;
        for (auto& c : x.ch)
        {
            const float* p = c.data() + centre - W / 2;
            double var = 0; for (int i = 0; i < W; ++i) var += win[(size_t) i] * p[i] * p[i];
            var /= wsum;
            if (! (var > 0)) continue;
            const double sd = std::sqrt (var);
            double f = 0; for (int i = 0; i < W; ++i) if (std::abs (p[i]) > sd) f += win[(size_t) i];
            eta += f / wsum / 0.31731; ++cnt;
        }
        if (cnt > 0 && eta / cnt >= 0.9) { mix = centre; break; }
    }
    mix = clampv (mix, lo, hi);
    s.onsetSample = onset; s.mixingSample = std::min (mix, n);

    const double dEnd = onset + 0.0025 * sr, dFade = std::max (1.0, 0.001 * sr);
    const double mFade = clampv (0.25 * (mix - onset), 0.005 * sr, 0.020 * sr);
    for (int i = 0; i < n; ++i)
    {
        const float wd = 1.0f - raisedCos ((i - (dEnd - 0.5 * dFade)) / dFade);
        const float wl = raisedCos ((i - (mix - 0.5 * mFade)) / mFade);
        for (int c = 0; c < nc; ++c)
        {
            const float v = x.ch[(size_t) c][(size_t) i];
            const float d = v * wd, l = v * wl;
            s.direct.ch[(size_t) c][(size_t) i] = d; s.late.ch[(size_t) c][(size_t) i] = l;
            s.early.ch[(size_t) c][(size_t) i] = v - d - l;
        }
    }
    return s;
}

AudioBuffer applyEdits (const AudioBuffer& source, const EditChain& chain)
{
    AudioBuffer x = sanitized (source);
    if (x.numChannels() == 0 || x.numSamples() == 0) return x;
    const double srcLoud = chain.keepLoudness ? irLoudnessDb (x) : 0.0;
    int count = 0;
    for (const EditOp& op : chain.ops)
    {
        if (++count > kMaxOps) break;
        if (! op.enabled) continue;
        const double sr = x.sampleRate; const int n = x.numSamples();
        switch (op.kind)
        {
            case EditOp::Trim:
            {
                const int s0 = secToSamples (op.a, sr, n);
                const int e0 = (std::isfinite (op.b) && op.b > 0) ? secToSamples (op.b, sr, n) : n;
                cutRange (x, s0, e0); break;
            }
            case EditOp::Fade:      opFade (x, op.a, op.b, op.c); break;
            case EditOp::Envelope:  opEnvelope (x, op.envelope); break;
            case EditOp::Darken:    opDarken (x, op.a, op.b); break;
            case EditOp::Reverse:   opReverse (x); break;
            case EditOp::PreDelay:  opPreDelay (x, op.a); break;
            case EditOp::RemovePreDelay:
            {
                const int keep = (int) std::lround (sanitize (op.a, 0.0, 1000.0, 0.0) * 0.001 * sr);
                cutRange (x, std::max (0, findOnset (x) - keep), n); break;
            }
            case EditOp::DecayScale: opDecayScale (x, op.a); break;
            case EditOp::BandDecay:  opBandDecay (x, op.bands); break;
            case EditOp::Balance:    opBalance (x, dbGainMute (op.a), dbGainMute (op.b), dbGainMute (op.c)); break;
            case EditOp::Eq:         opEq (x, op.eq); break;
            case EditOp::Gate:       opGate (x, op.a, op.b, op.c); break;
            case EditOp::Tighten:
            {
                const double a = sanitize (op.a, 0.0, 1.0, 0.0);
                if (a > 0) { opDecayScale (x, 1.0 - 0.6 * a); opBalance (x, 1.0, 1.0, dbToGain (-4.0 * a)); }
                break;
            }
            case EditOp::Swell:      opSwell (x, op.a, op.b); break;
            case EditOp::LessEarly:
            {
                const double a = sanitize (op.a, 0.0, 1.0, 0.0);
                if (a > 0) opBalance (x, 1.0, a >= 0.999 ? 0.0 : dbToGain (-36.0 * a), 1.0);
                break;
            }
            case EditOp::Normalize:   opNormalize (x, op.a, op.b); break;
            case EditOp::StereoWidth: opStereoWidth (x, op.a); break;
            case EditOp::NoiseFloorTail: break;
            default: break;
        }
        scrub (x);
    }
    if (chain.keepLoudness)
    {
        const double now = irLoudnessDb (x);
        if (srcLoud > -190.0 && now > -190.0) x.applyGain ((float) dbToGain (clampv (srcLoud - now, -120.0, 120.0)));
        scrub (x);
    }
    return x;
}

std::vector<float> irEnvelopeDb (const AudioBuffer& ir, int channel, int points)
{
    points = clampv (points, 1, 65536);
    std::vector<float> out ((size_t) points, -144.0f);
    const int nc = std::min (ir.numChannels(), kMaxChannels);
    if (nc == 0) return out;
    const int c0 = channel < 0 ? 0 : std::min (channel, nc - 1), c1 = channel < 0 ? nc : c0 + 1;
    for (int c = c0; c < c1; ++c)
    {
        const auto& x = ir.ch[(size_t) c];
        const size_t n = x.size();
        if (n == 0) continue;
        for (int p = 0; p < points; ++p)
        {
            const size_t a = (size_t) ((double) p * n / points), b = std::max (a + 1, (size_t) ((double) (p + 1) * n / points));
            float pk = 0;
            for (size_t i = a; i < std::min (b, n); ++i) if (std::isfinite (x[i])) pk = std::max (pk, std::abs (x[i]));
            out[(size_t) p] = std::max (out[(size_t) p], (float) clampv (gainToDb (pk), -144.0, 240.0));
        }
    }
    return out;
}

std::vector<float> irSpectrogramDb (const AudioBuffer& ir, int channel, int timeBins, int freqBins, double minHz, double maxHz, double floorDb)
{
    timeBins = clampv (timeBins, 1, 4096); freqBins = clampv (freqBins, 1, 1024);
    const double fl = sanitize (floorDb, -200.0, -1.0, -100.0);
    std::vector<float> out ((size_t) timeBins * (size_t) freqBins, (float) fl);
    const double sr = sanitize (ir.sampleRate, kMinSampleRate, kMaxSampleRate, 48000.0);
    const int nc = std::min (ir.numChannels(), kMaxChannels);
    if (nc == 0) return out;
    size_t nAll = 0; for (int c = 0; c < nc; ++c) nAll = std::max (nAll, ir.ch[(size_t) c].size());
    const int n = (int) std::min (nAll, (size_t) maxSamples (sr));
    if (n == 0) return out;
    // mono signal to analyse
    std::vector<float> x ((size_t) n, 0.0f);
    const int c0 = channel < 0 ? 0 : std::min (channel, nc - 1), c1 = channel < 0 ? nc : c0 + 1;
    for (int c = c0; c < c1; ++c)
    {
        const auto& s = ir.ch[(size_t) c];
        for (int i = 0; i < std::min (n, (int) s.size()); ++i) if (std::isfinite (s[(size_t) i])) x[(size_t) i] += clampv (s[(size_t) i], -1.0e6f, 1.0e6f) / (float) (c1 - c0);
    }
    const double lo = sanitize (minHz, 5.0, 0.45 * sr, 20.0), hi = sanitize (maxHz, lo * 1.01, 0.5 * sr, 0.5 * sr);
    const int F = nextPow2 ((int) (sr * 0.043));
    FFTf fft (F);
    std::vector<float> win ((size_t) F), frame ((size_t) F), pw ((size_t) F / 2 + 1);
    for (int i = 0; i < F; ++i) win[(size_t) i] = (float) (0.5 - 0.5 * std::cos (kTwoPi * i / F));
    std::vector<std::complex<float>> spec ((size_t) F / 2 + 1);
    const double span = (double) n / timeBins;
    const int sub = span > F / 2 ? 2 : 1;
    std::vector<double> pwr ((size_t) timeBins * (size_t) freqBins, 0.0);
    double best = 0;
    for (int t = 0; t < timeBins; ++t)
    {
        std::fill (pw.begin(), pw.end(), 0.0f);
        for (int k = 0; k < sub; ++k)
        {
            const int centre = (int) ((t + (k + 0.5) / sub) * span);
            for (int i = 0; i < F; ++i) { const int j = centre - F / 2 + i; frame[(size_t) i] = (j >= 0 && j < n) ? x[(size_t) j] * win[(size_t) i] : 0.0f; }
            fft.forwardReal (frame.data(), spec.data());
            for (int b = 0; b <= F / 2; ++b) pw[(size_t) b] += std::norm (spec[(size_t) b]) / (float) sub;
        }
        for (int f = 0; f < freqBins; ++f)
        {
            const double f0 = lo * std::pow (hi / lo, (double) f / freqBins), f1 = lo * std::pow (hi / lo, (double) (f + 1) / freqBins);
            const double b0 = f0 * F / sr, b1 = f1 * F / sr;
            double p;
            if (b1 - b0 < 1.0)
            {
                const double bc = clampv (0.5 * (b0 + b1), 0.0, F / 2.0 - 1e-6); const int bi = (int) bc; const double fr = bc - bi;
                p = pw[(size_t) bi] * (1.0 - fr) + pw[(size_t) std::min (bi + 1, F / 2)] * fr;
            }
            else
            {
                const int i0 = clampv ((int) std::ceil (b0), 0, F / 2), i1 = clampv ((int) std::ceil (b1), i0 + 1, F / 2 + 1);
                p = 0; for (int b = i0; b < i1; ++b) p += pw[(size_t) b];
                p /= (i1 - i0);
            }
            pwr[(size_t) f * (size_t) timeBins + (size_t) t] = p; best = std::max (best, p);
        }
    }
    if (! (best > 0)) return out;
    for (size_t i = 0; i < pwr.size(); ++i)
        out[i] = (float) clampv (10.0 * std::log10 (pwr[i] / best + 1e-30), fl, 0.0);
    return out;
}

} // namespace cbr2
