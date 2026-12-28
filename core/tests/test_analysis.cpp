#include "test.h"
#include "cbr2/analysis.h"
#include "cbr2/filters.h"
#include <limits>

using namespace cbr2;

namespace {
/// Exponentially decaying Gaussian noise (T60 = t60), optional stationary noise floor (dB re the
/// initial RMS), optional leading silence.
AudioBuffer decayingNoise (int channels, double seconds, double sr, double t60, uint64_t seed, double noiseFloorDb = -1000.0, double leadSeconds = 0.0)
{
    const int lead = (int) (leadSeconds * sr), n = (int) (seconds * sr) + lead;
    AudioBuffer b (channels, n, sr);
    const double nf = noiseFloorDb > -500 ? dbToGain (noiseFloorDb) : 0.0;
    for (int c = 0; c < channels; ++c)
    {
        Rng rng (seed + 977 * (uint64_t) c), rng2 (seed * 31 + 7 + (uint64_t) c);
        for (int i = 0; i < n; ++i)
        {
            double v = nf * rng2.gaussian();
            if (i >= lead) v += rng.gaussian() * std::exp (-6.907755 * (i - lead) / sr / t60);
            b.ch[(size_t) c][(size_t) i] = (float) (0.1 * v);
        }
    }
    return b;
}
double relErr (double a, double ref) { return std::abs (a - ref) / ref; }
}

TEST (analysis_t60_short)
{
    const double T = 0.4;
    const auto m = analyseIr (decayingNoise (16, 1.2, 48000, T, 11), -1);
    CHECK (m.broadband.valid);
    CHECK (relErr (m.broadband.t30, T) < 0.05);
    CHECK (relErr (m.broadband.t20, T) < 0.05);
    CHECK (relErr (m.broadband.edt, T) < 0.07);
    CHECK ((int) m.octave.size() == kNumBands);
    for (int b = 0; b < kNumBands; ++b)
    {
        const auto& o = m.octave[(size_t) b];
        CHECK (o.valid);
        // 63/125 Hz with B*T of 18/35: statistically limited (ISO 3382-1: sigma ~ 0.55 / sqrt(B*N*T))
        const double tol = b < 2 ? 0.15 : 0.05;
        if (relErr (o.t30, T) >= tol || relErr (o.t20, T) >= tol) std::printf ("  band %g: T20 %g T30 %g\n", o.centreHz, o.t20, o.t30);
        CHECK (relErr (o.t30, T) < tol);
        CHECK (relErr (o.t20, T) < tol);
    }
}

TEST (analysis_t60_medium_third_octave)
{
    const double T = 1.5;
    AnalysisOptions opt; opt.thirdOctave = true; opt.roomVolume = 200.0;
    const auto m = analyseIr (decayingNoise (8, 3.5, 48000, T, 22), -1, opt);
    CHECK (relErr (m.broadband.t30, T) < 0.05);
    for (const auto& o : m.octave)
    {
        if (relErr (o.t30, T) >= 0.05) std::printf ("  band %g: T30 %g\n", o.centreHz, o.t30);
        CHECK (o.valid);
        CHECK (relErr (o.t30, T) < 0.05);
        if (relErr (o.t20, T) >= 0.05) std::printf ("  band %g: T20 %g\n", o.centreHz, o.t20);
        CHECK (relErr (o.t20, T) < (o.centreHz < 200 ? 0.10 : 0.05));   // T20 at low B*T: sigma ~ 1 / sqrt(B*N*T)
        CHECK (relErr (o.edt, T) < 0.12);
    }
    CHECK ((int) m.thirdOctave.size() == 27);
    for (const auto& o : m.thirdOctave)
    {
        const double tol = o.centreHz < 200 ? 0.15 : 0.06;
        if (relErr (o.t30, T) >= tol) std::printf ("  third %g: T30 %g\n", o.centreHz, o.t30);
        CHECK (o.valid);
        CHECK (relErr (o.t30, T) < tol);
    }
    CHECK_NEAR (m.schroederHz, 2000.0 * std::sqrt (T / 200.0), 10.0);
    CHECK_NEAR (m.criticalDistance, 0.057 * std::sqrt (200.0 / T), 0.03);
}

TEST (analysis_t60_long)
{
    const double T = 4.0;
    const auto m = analyseIr (decayingNoise (4, 6.0, 48000, T, 33), -1);
    CHECK (relErr (m.broadband.t30, T) < 0.05);
    for (const auto& o : m.octave)
    {
        if (relErr (o.t30, T) >= 0.05) std::printf ("  band %g: T30 %g\n", o.centreHz, o.t30);
        CHECK (o.valid);
        CHECK (relErr (o.t30, T) < 0.05);
        CHECK (relErr (o.t20, T) < 0.05);
    }
}

TEST (analysis_noise_floor_lundeby)
{
    const double T = 1.5, sr = 48000;
    const auto ir = decayingNoise (8, 4.0, sr, T, 44, -50.0);
    const auto m = analyseIr (ir, -1);
    CHECK (m.broadband.valid);
    CHECK (relErr (m.broadband.t30, T) < 0.07);
    CHECK_NEAR (m.broadband.snrDb, 50.0, 4.0);
    for (int b = 1; b < kNumBands; ++b)
    {
        const auto& o = m.octave[(size_t) b];
        if (relErr (o.t30, T) >= 0.07) std::printf ("  band %g: T30 %g snr %g\n", o.centreHz, o.t30, o.snrDb);
        CHECK (o.valid);
        CHECK (relErr (o.t30, T) < 0.07);
    }
    // single channel: truncation point where the decay meets the noise (-50 dB -> 1.25 s)
    double noiseDb = 0, slope = 0;
    const int tr = lundebyTruncation (ir.ch[0].data(), ir.numSamples(), sr, &noiseDb, &slope);
    CHECK_NEAR (tr / sr, 1.25, 0.12);
    CHECK_NEAR (slope, -60.0 / T, 4.0);
    CHECK_NEAR (noiseDb, -20.0 - 50.0, 1.0);
    // insufficient dynamic range: -30 dB noise -> no T30, and T20 flagged as unavailable as well
    const auto m2 = analyseIr (decayingNoise (2, 3.0, sr, T, 45, -30.0), -1);
    CHECK (m2.broadband.t30 == 0.0);
    CHECK (m2.broadband.t20 == 0.0);
    CHECK (! m2.broadband.valid);
    CHECK (m2.broadband.edt > 0.0);
    // noise-free decay cut off by digital silence: no truncation
    AudioBuffer clean = decayingNoise (1, 1.0, sr, 0.3, 46);
    clean.resize (1, (int) (1.5 * sr));
    CHECK (lundebyTruncation (clean.ch[0].data(), clean.numSamples(), sr) == clean.numSamples());
}

TEST (analysis_schroeder_curve)
{
    const double T = 1.0, sr = 48000;
    const auto ir = decayingNoise (1, 3.0, sr, T, 55, -60.0);
    const int n = ir.numSamples();
    const int tr = lundebyTruncation (ir.ch[0].data(), n, sr);
    const auto comp = schroederDb (ir.ch[0].data(), n, sr, tr, true);
    const auto plain = schroederDb (ir.ch[0].data(), n, sr, n, false);
    CHECK ((int) comp.size() == tr);
    CHECK ((int) plain.size() == n);
    CHECK_NEAR (comp[0], 0.0, 1e-9);
    bool mono = true;
    for (size_t i = 1; i < comp.size(); ++i) mono = mono && comp[i] <= comp[i - 1] + 1e-9;
    CHECK (mono);
    // compensated curve follows the ideal -60 dB/s line down to -50 dB, the plain one bends away
    for (double t : { 0.2, 0.4, 0.6, 0.8 })
        CHECK_NEAR (comp[(size_t) (t * sr)], -60.0 * t / T, 1.5);
    CHECK (plain[(size_t) (0.9 * sr)] > -60.0 * 0.9 + 3.0);
}

TEST (analysis_clarity_definition_analytic)
{
    const double T = 0.8, sr = 48000;
    const auto m = analyseIr (decayingNoise (16, 2.5, sr, T, 66), -1);
    const double k = 13.815511 / T;
    const double d50 = 1.0 - std::exp (-k * 0.05), d80 = 1.0 - std::exp (-k * 0.08);
    CHECK_NEAR (m.broadband.d50, d50, 0.02);
    CHECK_NEAR (m.broadband.c50, 10.0 * std::log10 (d50 / (1.0 - d50)), 0.4);
    CHECK_NEAR (m.broadband.c80, 10.0 * std::log10 (d80 / (1.0 - d80)), 0.4);
    CHECK_NEAR (m.broadband.ts, 1.0 / k, 0.004);
    for (int b = 3; b < 8; ++b)
    {
        const auto& o = m.octave[(size_t) b];
        CHECK_NEAR (o.d50, d50, 0.04);
        CHECK_NEAR (o.c80, 10.0 * std::log10 (d80 / (1.0 - d80)), 0.8);
        CHECK_NEAR (o.ts, 1.0 / k, 0.008);
    }
}

TEST (analysis_onset_and_drr)
{
    const double sr = 48000;
    const int n = (int) sr, onset = 4800;
    AudioBuffer ir (1, n, sr);
    Rng rng (5);
    auto& x = ir.ch[0];
    for (int i = 0; i < n; ++i) x[(size_t) i] = (float) (1.0e-4 * rng.gaussian());      // -80 dB pre-noise
    x[(size_t) onset - 1] = 0.05f;                                                       // below -20 dB: not the onset
    x[(size_t) onset] = 0.5f; x[(size_t) onset + 1] = -1.0f;                             // within -20 dB of the peak
    double tailE = 0;
    for (int i = onset + 480; i < n; ++i)
    {
        const double v = 0.05 * rng.gaussian() * std::exp (-6.907755 * (i - onset) / sr / 0.5);
        x[(size_t) i] += (float) v; tailE += v * v;
    }
    CHECK (findOnset (x.data(), n, sr) == onset);
    const auto m = analyseIr (ir, 0);
    CHECK_NEAR (m.onsetSeconds, onset / sr, 1e-9);
    CHECK_NEAR (m.broadband.drr, 10.0 * std::log10 (1.25 / tailE), 0.3);
    CHECK (findOnset (nullptr, 0, sr) == 0);
    std::vector<float> zeros (100, 0.0f);
    CHECK (findOnset (zeros.data(), 100, sr) == 0);
}

TEST (analysis_single_channel_and_csv)
{
    const auto ir = decayingNoise (2, 2.0, 44100, 0.7, 77);
    const auto m0 = analyseIr (ir, 0), m1 = analyseIr (ir, 1);
    CHECK (relErr (m0.broadband.t30, 0.7) < 0.06);
    CHECK (relErr (m1.broadband.t30, 0.7) < 0.06);
    CHECK (m0.broadband.t30 != m1.broadband.t30);
    CHECK (m0.octave[4].valid);
    const std::string csv = metricsToCsv (m0);
    CHECK (csv.find ("band,centre_hz") == 0);
    CHECK (csv.find ("oct,1000,") != std::string::npos);
    int lines = 0; for (char c : csv) lines += c == '\n';
    CHECK (lines == 1 + 1 + kNumBands + 3);
}

TEST (analysis_garbage_input)
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    AudioBuffer empty;
    CHECK (! analyseIr (empty, 0).broadband.valid);
    CHECK (! analyseIr (empty, -1).broadband.valid);
    AudioBuffer a (2, 48000, 48000);
    CHECK (! analyseIr (a, 0).broadband.valid);                 // silence
    CHECK (! analyseIr (a, 5).broadband.valid);                 // channel out of range
    CHECK (! analyseIr (a, -7).broadband.valid);
    for (auto& v : a.ch[0]) v = nan;
    for (size_t i = 0; i < a.ch[1].size(); ++i) a.ch[1][i] = (i % 3 == 0) ? inf : ((i % 3 == 1) ? -inf : 3.0e38f);
    AnalysisOptions opt; opt.thirdOctave = true; opt.roomVolume = nan;
    for (int c = -1; c < 2; ++c)
    {
        const auto m = analyseIr (a, c, opt);
        CHECK ((int) m.octave.size() == kNumBands);
        CHECK (std::isfinite (m.broadband.t30) && std::isfinite (m.broadband.c50) && std::isfinite (m.broadband.ts));
        CHECK (! metricsToCsv (m).empty());
    }
    a.sampleRate = 0;        CHECK (! analyseIr (a, 0).broadband.valid);
    a.sampleRate = nan;      CHECK (! analyseIr (a, 0).broadband.valid);
    a.sampleRate = 1.0e12;   CHECK (! analyseIr (a, 0).broadband.valid);
    AudioBuffer ragged; ragged.sampleRate = 48000; ragged.ch = { std::vector<float> (5000, 0.1f), std::vector<float> (3, 1.0f), {} };
    analyseIr (ragged, -1); analyseIr (ragged, 0); analyseIr (ragged, 2);
    AudioBuffer constant (1, 20000, 8000);
    for (auto& v : constant.ch[0]) v = 1.0f;                    // no decay at all
    const auto mc = analyseIr (constant, 0, opt);
    CHECK (! mc.broadband.valid);
    CHECK (std::isfinite (mc.broadband.c50));
    std::vector<float> g (1000, nan);
    double nd = 0, sl = 0;
    CHECK (lundebyTruncation (g.data(), 1000, 48000, &nd, &sl) == 1000);
    CHECK (lundebyTruncation (nullptr, 10, 48000) == 0);
    CHECK (lundebyTruncation (g.data(), 1000, nan) == 1000);
    CHECK (schroederDb (g.data(), 1000, 48000, 5000).size() == 1000);
    CHECK (schroederDb (nullptr, 0, 48000, 0).empty());
    CHECK (schroederDb (g.data(), 1000, 48000, -5).empty());
    IrMetrics weird; weird.broadband.t30 = nan; weird.octave.resize (3); weird.octave[1].c50 = inf;
    CHECK (metricsToCsv (weird).find ("nan") == std::string::npos);
}
