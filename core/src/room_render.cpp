#include "cbr2/room.h"
#include "cbr2/fft.h"
#include "cbr2/spectral.h"

namespace cbr2 {

namespace {
inline double smooth01 (double x) { x = clampv (x, 0.0, 1.0); return x * x * (3 - 2 * x); }
using cf = std::complex<float>;
using cd = std::complex<double>;
}

RenderedIr renderRoom (const RoomResponse& rr, const Receiver& rx, double yawDeg, double pitchDeg, const RenderOptions& opt)
{
    RenderedIr out;
    const double sr = sanitize (opt.sampleRate, kMinSampleRate, kMaxSampleRate, 48000.0);
    auto cancelled = [&] { return opt.cancel != nullptr && opt.cancel->load (std::memory_order_relaxed); };
    const int rate = sr <= 56000 ? 1 : (sr <= 112000 ? 2 : (sr <= 224000 ? 4 : 8));
    const int N = 1024 * rate, nb = N / 2 + 1;          // per-reflection filter length
    const int P = 24 * rate;                            // pre-roll for fractional delays / anticipatory sinc lobes
    const double seconds = clampv (opt.maxSeconds > 0 ? opt.maxSeconds : rr.tailSeconds, 0.05, kMaxIrSeconds);
    const int len = (int) std::ceil (seconds * sr);
    const int C = rx.numChannels();
    const ListenerFrame frame = ListenerFrame::fromAngles (yawDeg, pitchDeg);
    const double c = rr.speedOfSound;

    std::vector<std::vector<float>> direct ((size_t) C, std::vector<float> ((size_t) len + N, 0.0f)), early = direct, late = direct;

    // ---------------------------------------------------------------- image-source part ------
    {
        // minimum-phase log-spectral bases: one per octave band, one for a metre of air
        const int G = 16 * N, gh = G / 2;
        std::vector<std::vector<cd>> CB ((size_t) kNumBands, std::vector<cd> ((size_t) nb));
        std::vector<cd> CA ((size_t) nb);
        std::vector<double> lm ((size_t) gh + 1);
        for (int b = 0; b < kNumBands; ++b)
        {
            for (int k = 0; k <= gh; ++k) { double w[kNumBands]; bandWeights (k * sr / G, w); lm[(size_t) k] = w[b]; }
            const auto mp = minimumPhaseLog (lm);
            for (int k = 0; k < nb; ++k) CB[(size_t) b][(size_t) k] = mp[(size_t) k * 16];
        }
        for (int k = 0; k <= gh; ++k) lm[(size_t) k] = -airAttenuationDbPerMetre (std::min (k * sr / G, 40000.0), rr.room.air) / 8.685889638;
        { const auto mp = minimumPhaseLog (lm); for (int k = 0; k < nb; ++k) CA[(size_t) k] = mp[(size_t) k * 16]; }
        std::vector<float> taper ((size_t) nb, 1.0f);
        for (int k = 0; k < nb; ++k) { const double x = (double) k / (nb - 1); if (x > 0.92) taper[(size_t) k] = (float) (0.5 * (1 + std::cos (kPi * (x - 0.92) / 0.08))); }

        FFTf fft (N);
        std::vector<cf> base ((size_t) nb), spec ((size_t) nb), gains ((size_t) C * (size_t) nb);
        std::vector<double> delays ((size_t) C);
        std::vector<float> td ((size_t) N);
        size_t count = 0;
        for (const auto& p : rr.paths)
        {
            if ((++count & 127) == 0 && cancelled()) return {};
            for (int k = 0; k < nb; ++k)
            {
                cd e = p.distance * CA[(size_t) k];
                for (int b = 0; b < kNumBands; ++b) e += (double) p.bandLog[(size_t) b] * CB[(size_t) b][(size_t) k];
                if (e.real() < -40.0) { base[(size_t) k] = 0; continue; }
                const cd v = std::exp (e) * (double) (p.amplitude * taper[(size_t) k]);
                base[(size_t) k] = cf ((float) v.real(), (float) v.imag());
            }
            rx.response (frame.toLocal (p.arrivalDir), sr, N, gains.data(), delays.data());
            auto& dst = p.order == 0 ? direct : early;
            for (int ch = 0; ch < C; ++ch)
            {
                const double pos = (p.distance / c + delays[(size_t) ch]) * sr;
                const double fl = std::floor (pos);
                const double shift = (pos - fl) + P;            // samples of delay realised inside the FIR
                const long long start = (long long) fl - P;
                if (start >= len) continue;
                const cd step = std::polar (1.0, -kTwoPi * shift / N); cd rot = 1.0;
                const cf* g = &gains[(size_t) ch * (size_t) nb];
                for (int k = 0; k < nb; ++k)
                {
                    spec[(size_t) k] = base[(size_t) k] * g[k] * cf ((float) rot.real(), (float) rot.imag());
                    rot *= step;
                }
                spec[(size_t) nb - 1] = cf (spec[(size_t) nb - 1].real(), 0.0f);
                fft.inverseReal (spec.data(), td.data());
                float* d = dst[(size_t) ch].data();
                const int i0 = (int) std::max (0LL, -start), i1 = (int) std::min ((long long) N, (long long) len + N - start);
                for (int i = i0; i < i1; ++i) d[start + i] += td[(size_t) i];
            }
        }
    }
    if (cancelled()) return {};

    // ---------------------------------------------------------------- stochastic part --------
    const bool haveModes = ! rr.modes.empty() && rr.modalCrossoverHz > 0;
    if (rr.histBins > 0 && ! rr.hist.empty())
    {
        Rng rng (opt.seed * 0x9E3779B97F4A7C15ull + 12345);
        // receiver tables on the STFT grid
        double maxDelay = 0;
        const int D = 192;
        const auto dirs = fibonacciSphere (D);
        int Ns = 512 * rate;
        {
            std::vector<cf> g ((size_t) C * (size_t) (Ns / 2 + 1)); std::vector<double> dl ((size_t) C);
            for (int d = 0; d < D; d += 16) { rx.response (dirs[(size_t) d], sr, Ns, g.data(), dl.data()); for (double v : dl) maxDelay = std::max (maxDelay, std::abs (v)); }
            if (maxDelay * sr > Ns / 10) Ns *= 2;
            if (maxDelay * sr > Ns / 10) Ns *= 2;
        }
        const int hop = Ns / 4, sb = Ns / 2 + 1;
        std::vector<cf> G ((size_t) D * (size_t) C * (size_t) sb);
        {
            std::vector<double> dl ((size_t) C);
            for (int d = 0; d < D; ++d)
            {
                cf* g = &G[(size_t) d * (size_t) C * (size_t) sb];
                rx.response (dirs[(size_t) d], sr, Ns, g, dl.data());
                for (int ch = 0; ch < C; ++ch)
                {
                    const cd step = std::polar (1.0, -kTwoPi * dl[(size_t) ch] * sr / Ns); cd rot = 1.0;
                    for (int k = 0; k < sb; ++k) { g[(size_t) ch * (size_t) sb + (size_t) k] *= cf ((float) rot.real(), (float) rot.imag()); rot *= step; }
                }
            }
        }
        // direction kernel: receiver direction x world bucket
        const int B = rr.dirBuckets;
        std::vector<float> K ((size_t) D * (size_t) B);
        for (int d = 0; d < D; ++d)
        {
            const Vec3 w = frame.toWorld (dirs[(size_t) d]);
            for (int j = 0; j < B; ++j) K[(size_t) d * (size_t) B + (size_t) j] = (float) std::pow (0.5 * (1.0 + w.dot (rr.bucketDirs[(size_t) j])), 10.0);
        }
        for (int j = 0; j < B; ++j)   // normalise: an isotropic field gives weight 1 everywhere
        {
            double s = 0; for (int d = 0; d < D; ++d) s += K[(size_t) d * (size_t) B + (size_t) j];
            for (int d = 0; d < D; ++d) K[(size_t) d * (size_t) B + (size_t) j] *= (float) (D / std::max (s, 1e-9));
        }
        // per-bin band weights, modal cross-over, window
        std::vector<float> W ((size_t) sb * kNumBands), lfKeep ((size_t) sb, 0.0f), win ((size_t) Ns), win2 ((size_t) Ns);
        for (int k = 0; k < sb; ++k)
        {
            const double f = k * sr / Ns; double w[kNumBands]; bandWeights (f, w);
            for (int b = 0; b < kNumBands; ++b) W[(size_t) k * kNumBands + (size_t) b] = (float) w[b];
            if (haveModes)
            {
                const double lo = 0.8 * rr.modalCrossoverHz, top = 1.25 * rr.modalCrossoverHz;
                const double wm = f <= lo ? 1.0 : (f >= top ? 0.0 : 0.5 * (1.0 + std::cos (kPi * std::log (f / lo) / std::log (top / lo))));
                lfKeep[(size_t) k] = (float) (wm * wm);   // share taken over by the modes once they have faded in
            }
        }
        for (int n = 0; n < Ns; ++n) { win[(size_t) n] = (float) (0.5 * (1.0 - std::cos (kTwoPi * (n + 0.5) / Ns))); win2[(size_t) n] = win[(size_t) n] * win[(size_t) n]; }
        const double olaGain = 1.5;      // sum of squared Hann windows at 75 % overlap

        const double binSamples = rr.histBinSec * sr;
        auto bandEnergyPerSample = [&] (int b, int bin) { return bin >= 0 && bin < rr.histBins ? (double) rr.hist[(size_t) b * (size_t) rr.histBins + (size_t) bin] / binSamples : 0.0; };

        FFTf fft (Ns);
        std::vector<std::vector<cf>> X ((size_t) C, std::vector<cf> ((size_t) sb));
        std::vector<float> td ((size_t) Ns), var ((size_t) sb), smoothEnv ((size_t) len + Ns, 0.0f), wd ((size_t) D);
        std::vector<double> pj ((size_t) B);
        const int frames = (len + Ns) / hop + 4;
        const int planeWaves = 3;
        const float invSqrt2 = 0.70710678f;
        for (int m = 0; m < frames; ++m)
        {
            if ((m & 31) == 0 && cancelled()) return {};
            const int s0 = (m - 3) * hop;
            if (s0 >= len) break;
            // band variances for this frame: histogram averaged with the squared window
            double v[kNumBands] {}; double wsum = 0, vtot = 0;
            const int b0 = (int) std::floor (std::max (0, s0) / binSamples), b1 = (int) std::floor ((s0 + Ns - 1) / binSamples);
            for (int bin = b0; bin <= b1; ++bin)
            {
                const int centre = (int) ((bin + 0.5) * binSamples) - s0;
                if (centre < 0 || centre >= Ns) continue;
                const double w2 = win2[(size_t) centre]; wsum += w2;
                for (int b = 0; b < kNumBands; ++b) v[b] += w2 * bandEnergyPerSample (b, bin);
            }
            if (wsum <= 0) continue;
            for (int b = 0; b < kNumBands; ++b) { v[b] /= wsum; vtot += v[b]; }
            if (! (vtot > 0)) continue;
            for (int n = std::max (0, -s0); n < Ns && s0 + n < len + Ns; ++n) smoothEnv[(size_t) (s0 + n)] += (float) (vtot * win2[(size_t) n] / olaGain);
            const double modalIn = smooth01 (((s0 + Ns / 2) / sr - rr.crossfadeStart) / std::max (1e-6, rr.crossfadeEnd - rr.crossfadeStart));
            for (int k = 0; k < sb; ++k)
            {
                double a = 0; const float* w = &W[(size_t) k * kNumBands];
                for (int b = 0; b < kNumBands; ++b) a += w[b] * v[b];
                var[(size_t) k] = (float) (a * (1.0 - modalIn * lfKeep[(size_t) k]) * Ns / (olaGain * planeWaves));
            }
            // directional weights
            {
                const int db = clampv ((int) ((s0 + Ns / 2) / sr / rr.dirBinSec), 0, rr.dirBins - 1);
                double tot = 0;
                for (int j = 0; j < B; ++j) { double e = 0; for (int q = std::max (0, db - 1); q <= std::min (rr.dirBins - 1, db + 1); ++q) e += rr.dirHist[(size_t) q * (size_t) B + (size_t) j]; pj[(size_t) j] = e; tot += e; }
                double mean = 0;
                for (int d = 0; d < D; ++d)
                {
                    double a = 0;
                    if (tot > 0) { const float* kr = &K[(size_t) d * (size_t) B]; for (int j = 0; j < B; ++j) a += kr[j] * pj[(size_t) j]; a /= tot; } else a = 1;
                    wd[(size_t) d] = (float) a; mean += a;
                }
                mean /= D;
                for (int d = 0; d < D; ++d) wd[(size_t) d] = std::sqrt (wd[(size_t) d] / (float) std::max (mean, 1e-12));
            }
            for (auto& x : X) std::fill (x.begin(), x.end(), cf (0, 0));
            for (int k = 1; k < sb - 1; ++k)
            {
                const float sd = std::sqrt (var[(size_t) k]);
                if (sd <= 0) continue;
                for (int pw = 0; pw < planeWaves; ++pw)
                {
                    const int d = (int) (rng.next() % (uint64_t) D);
                    const cf z = cf ((float) rng.gaussian(), (float) rng.gaussian()) * (invSqrt2 * sd * wd[(size_t) d]);
                    const cf* g = &G[(size_t) d * (size_t) C * (size_t) sb + (size_t) k];
                    for (int ch = 0; ch < C; ++ch) X[(size_t) ch][(size_t) k] += z * g[(size_t) ch * (size_t) sb];
                }
            }
            for (int ch = 0; ch < C; ++ch)
            {
                fft.inverseReal (X[(size_t) ch].data(), td.data());
                float* d = late[(size_t) ch].data();
                for (int n = std::max (0, -s0); n < Ns && s0 + n < len + N; ++n) d[s0 + n] += td[(size_t) n] * win[(size_t) n];
            }
        }
        // restore the fine temporal structure of the histogram (onsets, flutter) that the STFT frames smeared
        {
            std::vector<float> fine ((size_t) rr.histBins + 1, 0.0f);
            for (int i = 0; i < rr.histBins; ++i) { double e = 0; for (int b = 0; b < kNumBands; ++b) e += bandEnergyPerSample (b, i); fine[(size_t) i] = (float) e; }
            const int firstBin = (int) (rr.directTime / rr.histBinSec);
            for (int n = 0; n < len; ++n)
            {
                const double x = n / binSamples - 0.5; const int i = (int) std::floor (x); const double fr = x - i;
                double f = 0;
                if (i + 1 < firstBin) f = 0;
                else { const double a = i >= 0 && i < rr.histBins ? fine[(size_t) i] : 0.0, b = i + 1 >= 0 && i + 1 < rr.histBins ? fine[(size_t) i + 1] : 0.0; f = (1 - fr) * a + fr * b; }
                const double s = smoothEnv[(size_t) n];
                const float g = s > 1e-30 ? (float) clampv (std::sqrt (f / s), 0.0, 3.0) : 0.0f;
                for (int ch = 0; ch < C; ++ch) late[(size_t) ch][(size_t) n] *= g;
            }
        }
    }
    if (cancelled()) return {};

    // ---------------------------------------------------------------- modal part -------------
    if (haveModes)
    {
        const double top = 1.25 * rr.modalCrossoverHz;
        int dec = 1; while (dec < 64 && sr / (dec * 2) >= 10.0 * top) dec *= 2;
        const double fsL = sr / dec; const int nL = len / dec + 2;
        const Vec3 L = rr.room.size;
        std::vector<float> lowBuf ((size_t) nL);
        for (int ch = 0; ch < C; ++ch)
        {
            if ((ch & 3) == 0 && cancelled()) return {};
            const auto tap = rx.lfTap (ch);
            if (tap.omni == 0.0 && tap.fig8.length() == 0.0) continue;
            Vec3 pos = rr.listenerPos + frame.toWorld (tap.offset);
            for (int a = 0; a < 3; ++a) pos.at (a) = clampv (pos[a], 0.0, L[a]);
            const Vec3 fig = frame.toWorld (tap.fig8);
            std::vector<double> acc ((size_t) nL, 0.0);
            for (const auto& md : rr.modes)
            {
                const double ax = md.nx * kPi / L.x, ay = md.ny * kPi / L.y, az = md.nz * kPi / L.z;
                const double cx = std::cos (ax * pos.x), cy = std::cos (ay * pos.y), cz = std::cos (az * pos.z);
                const double sx = std::sin (ax * pos.x), sy = std::sin (ay * pos.y), sz = std::sin (az * pos.z);
                const double psi = cx * cy * cz;
                const double grad = fig.x * (-ax * sx * cy * cz) + fig.y * (-ay * cx * sy * cz) + fig.z * (-az * cx * cy * sz);
                const double aSin = tap.omni * psi * md.amp / sr, aCos = -c / md.omega * grad * md.amp / sr;
                if (std::abs (aSin) + std::abs (aCos) < 1e-12) continue;
                const cd step = std::exp (cd (-md.delta, md.omega) / fsL);
                const int n = std::min (nL, (int) (9.2 / std::max (md.delta, 1e-3) * fsL) + 1);
                cd s = 1.0;
                for (int i = 0; i < n; ++i) { acc[(size_t) i] += aSin * s.imag() + aCos * s.real(); s *= step; }
            }
            for (int i = 0; i < nL; ++i) lowBuf[(size_t) i] = (float) acc[(size_t) i];
            const auto up = upsampleInteger (lowBuf, dec);
            float* d = late[(size_t) ch].data();
            const double t1 = rr.crossfadeStart, t2 = rr.crossfadeEnd;
            for (int n = 0; n < len && n < (int) up.size(); ++n)
            {
                const double x = smooth01 ((n / sr - t1) / std::max (1e-6, t2 - t1));
                if (x > 0) d[n] += up[(size_t) n] * (float) std::sqrt (x);
            }
        }
    }

    // ---------------------------------------------------------------- finish -----------------
    const auto* mat = rx.outputMatrix();
    const int outs = rx.numOutputs();
    auto finish = [&] (std::vector<std::vector<float>>& src, AudioBuffer& dst)
    {
        dst = AudioBuffer (outs, len, sr);
        const int fade = std::min (len / 4, (int) (0.05 * len) + 16);
        for (int o = 0; o < outs; ++o)
        {
            float* d = dst.ch[(size_t) o].data();
            if (mat != nullptr && ! mat->empty())
            {
                for (int ch = 0; ch < C && ch < (int) (*mat)[(size_t) o].size(); ++ch)
                {
                    const float g = (*mat)[(size_t) o][(size_t) ch]; if (g == 0.0f) continue;
                    const float* s = src[(size_t) ch].data();
                    for (int n = 0; n < len; ++n) d[n] += g * s[n];
                }
            }
            else std::copy (src[(size_t) o].begin(), src[(size_t) o].begin() + len, d);
            for (int n = 0; n < fade; ++n) d[len - 1 - n] *= (float) (0.5 * (1.0 - std::cos (kPi * n / fade)));
            for (int n = 0; n < len; ++n) if (! std::isfinite (d[n])) d[n] = 0.0f;
        }
    };
    finish (direct, out.direct); finish (early, out.early); finish (late, out.late);
    out.directDelaySec = rr.directTime;
    return out;
}

AudioBuffer mixRendered (const RenderedIr& r, double dg, double eg, double lg)
{
    AudioBuffer o = r.direct;
    for (int ch = 0; ch < o.numChannels(); ++ch)
    {
        float* d = o.ch[(size_t) ch].data();
        const float* e = r.early.ch[(size_t) ch].data(); const float* l = r.late.ch[(size_t) ch].data();
        for (int n = 0; n < o.numSamples(); ++n) d[n] = (float) (dg * d[n] + eg * e[n] + lg * l[n]);
    }
    return o;
}

} // namespace cbr2
