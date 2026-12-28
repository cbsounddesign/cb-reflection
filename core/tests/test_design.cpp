#include "test.h"
#include "cbr2/design.h"
#include "cbr2/edit.h"
#include <limits>
#include <set>

using namespace cbr2;

namespace {

const DesignMethod kAllMethods[] = { DesignMethod::Fdn, DesignMethod::Noise, DesignMethod::Modal, DesignMethod::Spring,
                                     DesignMethod::Plate, DesignMethod::TapeEcho, DesignMethod::Chamber, DesignMethod::Impossible };

bool allFinite (const AudioBuffer& b) { for (auto& c : b.ch) for (float v : c) if (! std::isfinite (v)) return false; return true; }
bool same (const AudioBuffer& a, const AudioBuffer& b) { return a.sampleRate == b.sampleRate && a.ch == b.ch; }

/// Schroeder backward integration with a line fit between -5 and -25 dB.
double schroederT60 (const float* x, int n, double sr)
{
    std::vector<double> s ((size_t) n + 1, 0.0);
    for (int i = n - 1; i >= 0; --i) s[(size_t) i] = s[(size_t) i + 1] + (double) x[i] * x[i];
    if (! (s[0] > 0)) return 0;
    double sx = 0, sy = 0, sxx = 0, sxy = 0; int m = 0;
    for (int i = 0; i < n; ++i)
    {
        const double db = 10.0 * std::log10 (s[(size_t) i] / s[0] + 1e-300);
        if (db > -5.0) continue;
        if (db < -25.0) break;
        sx += i; sy += db; sxx += (double) i * i; sxy += i * db; ++m;
    }
    if (m < 2) return 0;
    return -60.0 / ((m * sxy - sx * sy) / (m * sxx - sx * sx)) / sr;
}
/// measured T60 per octave band (average over channels)
BandArray bandT60s (const AudioBuffer& ir)
{
    BandArray r {};
    for (auto& c : ir.ch)
    {
        auto bands = splitOctaveBands (c.data(), (int) c.size(), ir.sampleRate);
        const int skip = (int) (0.03 * ir.sampleRate);
        for (int b = 0; b < kNumBands; ++b) r[(size_t) b] += schroederT60 (bands[(size_t) b].data() + skip, (int) c.size() - skip, ir.sampleRate) / ir.numChannels();
    }
    return r;
}
double correlation (const std::vector<float>& a, const std::vector<float>& b)
{
    double ab = 0, aa = 0, bb = 0;
    for (size_t i = 0; i < std::min (a.size(), b.size()); ++i) { ab += (double) a[i] * b[i]; aa += (double) a[i] * a[i]; bb += (double) b[i] * b[i]; }
    return ab / std::sqrt (aa * bb + 1e-300);
}
double rangeEnergy (const AudioBuffer& b, double t0, double t1)
{
    double e = 0;
    for (auto& c : b.ch) for (int i = std::max (0, (int) (t0 * b.sampleRate)); i < std::min ((int) c.size(), (int) (t1 * b.sampleRate)); ++i) e += (double) c[(size_t) i] * c[(size_t) i];
    return e;
}
void checkSane (const AudioBuffer& ir, int channels, double sr)
{
    CHECK (ir.numChannels() == channels);
    CHECK (ir.sampleRate == sr);
    CHECK (ir.numSamples() > 0 && ir.seconds() <= kMaxIrSeconds + 1e-9);
    for (auto& c : ir.ch) CHECK (c.size() == ir.ch[0].size());
    CHECK (allFinite (ir));
    CHECK (ir.peak() <= 0.9001f);
    CHECK (ir.energy() / std::max (1, channels) > 1e-4);
    for (auto& c : ir.ch) { double e = 0; for (float v : c) e += (double) v * v; CHECK (e > 1e-5); }
}

} // namespace

TEST (design_all_methods_render)
{
    for (DesignMethod m : kAllMethods)
        for (int variant = 0; variant < 2; ++variant)
        {
            DesignParams p; p.method = m; p.seed = 11;
            if (variant == 1) { p.sampleRate = 44100; p.channels = 3; p.character = 0.95; p.character2 = 0.1; p.size = 0.2; p.preDelayMs = 10; p.brightness = 0.7; }
            const AudioBuffer a = designIr (p);
            checkSane (a, p.channels, p.sampleRate);
            CHECK (same (a, designIr (p)));                 // deterministic
            DesignParams q = p; q.seed = 12;
            CHECK (! same (a, designIr (q)));               // the seed matters
            if (variant == 1) CHECK (rangeEnergy (a, 0, 0.0099) == 0.0);     // pre-delay
        }
}

TEST (design_presets)
{
    const auto& presets = designPresets();
    CHECK (presets.size() >= 24);
    std::set<std::string> names, cats; std::set<int> methods;
    for (auto& pr : presets)
    {
        CHECK (! pr.name.empty() && ! pr.category.empty() && ! pr.description.empty());
        names.insert (pr.name); cats.insert (pr.category); methods.insert ((int) pr.params.method);
        const AudioBuffer ir = designIr (pr.params);
        checkSane (ir, 2, 48000);
        CHECK (std::abs (correlation (ir.ch[0], ir.ch[1])) < 0.5);
    }
    CHECK (names.size() == presets.size());
    CHECK (methods.size() == 8);
    CHECK (cats.size() >= 7);
    CHECK (&designPresets() == &presets);
}

TEST (design_fdn_band_t60)
{
    for (int variant = 0; variant < 3; ++variant)
    {
        DesignParams p; p.method = DesignMethod::Fdn; p.seed = 3 + variant;
        if (variant == 1) { p.t60 = { 2.4, 2.2, 2.0, 1.8, 1.8, 1.6, 1.3, 0.9, 0.5 }; p.size = 0.75; p.modulation = 0.0; }
        if (variant == 2) { p.t60 = { 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5 }; p.size = 0.15; p.modulation = 0.4; p.sampleRate = 44100; }
        const BandArray t = bandT60s (designIr (p));
        for (int b = 3; b <= 6; ++b) CHECK_NEAR (t[(size_t) b] / p.t60[(size_t) b], 1.0, 0.1);
    }
}

TEST (design_noise_band_t60)
{
    for (int variant = 0; variant < 2; ++variant)
    {
        DesignParams p; p.method = DesignMethod::Noise; p.seed = 5;
        if (variant == 1) { p.t60 = { 3.0, 2.8, 2.5, 2.2, 2.0, 1.8, 1.5, 1.0, 0.6 }; p.density = 0.2; }
        const BandArray t = bandT60s (designIr (p));
        for (int b = 3; b <= 6; ++b) CHECK_NEAR (t[(size_t) b] / p.t60[(size_t) b], 1.0, 0.1);
    }
}

TEST (design_modal_plate_decay)
{
    // the modal engine reproduces the requested decay as well
    for (DesignMethod m : { DesignMethod::Plate, DesignMethod::Modal })
    {
        DesignParams p; p.method = m; p.t60 = { 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0 };
        const BandArray t = bandT60s (designIr (p));
        for (int b = 3; b <= 5; ++b) CHECK_NEAR (t[(size_t) b] / 2.0, 1.0, 0.12);
    }
}

TEST (design_width)
{
    for (DesignMethod m : kAllMethods)
    {
        DesignParams p; p.method = m; p.seconds = 1.0; p.seed = 21;
        if (m == DesignMethod::Impossible) p.character = 0.5;
        const AudioBuffer wide = designIr (p);
        const double c1 = correlation (wide.ch[0], wide.ch[1]);
        if (m != DesignMethod::TapeEcho) CHECK (std::abs (c1) < 0.3);     // (a tape echo's repeats are coherent by nature)
        p.width = 0.0;
        const AudioBuffer mono = designIr (p);
        CHECK (mono.ch[0] == mono.ch[1]);
        p.width = 0.5;
        const double c05 = correlation (designIr (p).ch[0], designIr (p).ch[1]);
        if (m != DesignMethod::TapeEcho) CHECK (c05 > 0.3 && c05 < 0.75);
        p.width = 2.0;
        CHECK (correlation (designIr (p).ch[0], designIr (p).ch[1]) < c1 - 0.3);
    }
}

TEST (design_method_character)
{
    {   // tape echo: nothing before the first repeat, repeats spaced by the echo time, each one softer
        DesignParams p; p.method = DesignMethod::TapeEcho; p.size = 0.5; p.character2 = 0.0; p.diffusion = 0.2; p.t60 = { 3, 3, 3, 3, 3, 3, 3, 3, 3 };
        const AudioBuffer ir = designIr (p);
        const double T = 0.06 + 0.54 * 0.5;
        CHECK (rangeEnergy (ir, 0, T - 0.01) < 1e-9);
        const double e1 = rangeEnergy (ir, T - 0.01, T + 0.1), e2 = rangeEnergy (ir, 2 * T - 0.01, 2 * T + 0.1), gap = rangeEnergy (ir, T + 0.15, 2 * T - 0.02);
        CHECK_NEAR (10 * std::log10 (e2 / e1), -60.0 * T / 3.0, 2.0);      // repeat decay follows t60 (plus tape losses)
        CHECK (gap < 0.01 * e2);
    }
    {   // spring: dispersive - within the first echo low frequencies arrive before those near the transition frequency
        DesignParams p; p.method = DesignMethod::Spring; p.channels = 1; p.width = 1.0; p.size = 0.6;
        const AudioBuffer ir = designIr (p);
        auto centroid = [&] (double hz)
        {
            std::vector<float> x (ir.ch[0].begin(), ir.ch[0].begin() + 4800);
            Biquad f = Biquad::bandpass (48000, hz, 4.0); f.processBlock (x.data(), (int) x.size());
            double s = 0, st = 0; for (size_t i = 0; i < x.size(); ++i) { s += (double) x[i] * x[i]; st += i * (double) x[i] * x[i]; }
            return st / s / 48000.0;
        };
        CHECK (centroid (3000.0) > centroid (500.0) + 0.004);
    }
    {   // impossible shapes
        DesignParams p; p.method = DesignMethod::Impossible; p.t60 = { 1, 1, 1, 1, 1, 1, 1, 1, 1 };
        p.character = 0.1;      // reverse
        AudioBuffer ir = designIr (p);
        CHECK (rangeEnergy (ir, 0.8, 1.0) > 20.0 * rangeEnergy (ir, 0.0, 0.5));
        CHECK (rangeEnergy (ir, 1.03, 2.0) < 1e-6 * rangeEnergy (ir, 0.8, 1.0));
        p.character = 0.3;      // linear, ends completely
        ir = designIr (p);
        CHECK (rangeEnergy (ir, 0.0, 0.2) > rangeEnergy (ir, 0.4, 0.6) && rangeEnergy (ir, 0.4, 0.6) > rangeEnergy (ir, 0.8, 1.0));
        CHECK (rangeEnergy (ir, 1.001, 2.0) < 1e-9);
        p.character = 0.5;      // two-stage: early slope much steeper than late slope
        ir = designIr (p);
        const double early = 10 * std::log10 (rangeEnergy (ir, 0.0, 0.05) / rangeEnergy (ir, 0.1, 0.15));
        const double late = 10 * std::log10 (rangeEnergy (ir, 1.0, 1.05) / rangeEnergy (ir, 1.1, 1.15));
        CHECK (early > 12.0 && late < 5.0 && late > 1.0);
        p.character = 0.7;      // bloom
        ir = designIr (p);
        CHECK (rangeEnergy (ir, 0.8, 1.0) > 5.0 * rangeEnergy (ir, 0.2, 0.4));
        p.character = 0.9; p.character2 = 0.1; p.t60 = { 4, 4, 4, 4, 4, 4, 4, 4, 4 };     // shimmer: spectrum moves up over time
        ir = designIr (p);
        auto bands = splitOctaveBands (ir.ch[0].data(), ir.numSamples(), 48000);
        auto be = [&] (int b, double t0, double t1) { double e = 0; for (int i = (int) (t0 * 48000); i < (int) (t1 * 48000); ++i) e += (double) bands[(size_t) b][(size_t) i] * bands[(size_t) b][(size_t) i]; return e; };
        CHECK (be (3, 0.0, 0.3) > be (6, 0.0, 0.3) * 10.0);
        CHECK (be (6, 2.0, 3.0) > be (3, 2.0, 3.0));
    }
}

TEST (design_morph)
{
    DesignParams pa; pa.method = DesignMethod::Noise; pa.t60 = { 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5 };
    DesignParams pb; pb.method = DesignMethod::Fdn; pb.preDelayMs = 30; pb.channels = 1;
    const AudioBuffer a = designIr (pa), b = designIr (pb);
    CHECK (same (morphIrs (a, b, 0.0), a));
    CHECK (same (morphIrs (a, b, 1.0), b));
    CHECK (same (morphIrs (a, b, std::numeric_limits<double>::quiet_NaN()), a));
    CHECK (same (morphIrs (a, b, -3.0), a));
    CHECK (same (morphIrs (a, b, 7.0), b));
    const AudioBuffer h = morphIrs (a, b, 0.5);
    CHECK (h.numChannels() == 2 && allFinite (h));
    CHECK (h.numSamples() >= std::min (a.numSamples(), b.numSamples()));
    CHECK_NEAR (irLoudnessDb (h), 0.5 * (irLoudnessDb (a) + irLoudnessDb (b)), 0.05);
    // time alignment: the onset of the morph lies halfway (15 ms) and nothing precedes it
    CHECK (rangeEnergy (h, 0.0, 0.012) < 1e-4 * h.energy());
    CHECK (rangeEnergy (h, 0.012, 0.03) > 1e-3 * h.energy());
    // decay lies between both
    const double ta = bandT60s (a)[4], tb = bandT60s (b)[4], th = bandT60s (h)[4];
    CHECK (th > ta * 1.05 && th < tb * 1.02);
    AudioBuffer other = b; other.sampleRate = 44100;
    CHECK (same (morphIrs (a, other, 0.5), a));
    CHECK (morphIrs (AudioBuffer(), b, 0.5).numChannels() == 0);
    CHECK (same (morphIrs (a, AudioBuffer(), 0.5), a));
}

TEST (design_limits_and_garbage)
{
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    {   // channel and length limits (cheap settings)
        DesignParams p; p.method = DesignMethod::Noise; p.sampleRate = 8000; p.channels = 1000; p.seconds = 1e9; p.preDelayMs = 1e9;
        const AudioBuffer ir = designIr (p);
        CHECK (ir.numChannels() == kMaxDesignChannels);
        CHECK_NEAR (ir.seconds(), kMaxIrSeconds, 1e-3);
        CHECK (allFinite (ir));
        p.channels = -4; p.seconds = 0.2; p.preDelayMs = -1;
        CHECK (designIr (p).numChannels() == 1);
        CHECK_NEAR (designIr (p).seconds(), 0.2, 1e-3);
    }
    const double vals[] = { nan, inf, -inf, 1e300, -1e300, -1.0, 0.0, 1e-300, 0.37 };
    for (DesignMethod m : kAllMethods)
        for (int vi = 0; vi < 9; ++vi)
        {
            auto v = [&] (int k) { return vals[(vi + k) % 9]; };
            DesignParams p; p.method = m; p.sampleRate = vi == 3 ? 16000.0 : v (0); p.channels = vi % 3 == 0 ? -7 : 2; p.seed = (uint64_t) vi * 77;
            if (! std::isfinite (p.sampleRate) || p.sampleRate > 16000 || p.sampleRate < 8000) p.sampleRate = vi & 1 ? 8000 : 11025;
            p.seconds = vi < 3 ? 0.6 : v (1) * (vi == 8 ? 1.0 : 1e-3);
            if (std::isfinite (p.seconds) && p.seconds > 2.0) p.seconds = 2.0;
            for (int b = 0; b < kNumBands; ++b) p.t60[(size_t) b] = v (b);
            p.preDelayMs = v (2); p.size = v (3); p.density = v (4); p.diffusion = v (5); p.modulation = v (6);
            p.brightness = v (7); p.width = v (8); p.character = v (9); p.character2 = v (10);
            if (! std::isfinite (p.seconds) || p.seconds <= 0) for (auto& t : p.t60) if (! (t < 1.0)) t = 0.4;   // keep automatic lengths short
            const AudioBuffer ir = designIr (p);
            CHECK (ir.numChannels() >= 1 && ir.numChannels() <= kMaxDesignChannels);
            CHECK (ir.numSamples() > 0 && ir.seconds() <= kMaxIrSeconds + 1e-9);
            CHECK (allFinite (ir));
            CHECK (ir.peak() <= 0.9001f);
            (void) morphIrs (ir, ir, v (0));
        }
    {   // out-of-range enum, extreme rates
        DesignParams p; p.method = (DesignMethod) 99; p.seconds = 0.1; p.sampleRate = 1e9;
        CHECK (designIr (p).sampleRate == kMaxSampleRate);
        p.method = (DesignMethod) -5; p.sampleRate = -1;
        CHECK (designIr (p).sampleRate == kMinSampleRate);
        for (DesignMethod m : kAllMethods)
        {
            p.method = m; p.sampleRate = 8000; p.seconds = 0.001; p.channels = 16;
            CHECK (allFinite (designIr (p)));
            p.sampleRate = 192000; p.seconds = 0.3; p.channels = 1;
            CHECK (allFinite (designIr (p)));
        }
    }
}

TEST (design_long_decay_is_stable)
{
    // feedback structures with the longest allowed decay must still decay (loop gain < 1 at every frequency)
    for (DesignMethod m : { DesignMethod::Fdn, DesignMethod::Spring, DesignMethod::TapeEcho })
        for (double size : { 0.0, 1.0 })
        {
            DesignParams p; p.method = m; p.sampleRate = 16000; p.seconds = 12.0; p.size = size; p.character = 1.0; p.diffusion = 1.0; p.modulation = 1.0;
            p.t60 = { 30, 30, 30, 30, 30, 30, 30, 30, 30 };
            const AudioBuffer ir = designIr (p);
            CHECK (allFinite (ir));
            const double first = rangeEnergy (ir, 1.0, 3.0), last = rangeEnergy (ir, 9.0, 11.0);
            CHECK (first > 0 && last < first);
            CHECK (last > first * 1e-4);        // ... and it is still a long decay (8 s later: -16 dB nominal)
        }
}

TEST (design_late_field_is_dense)
{
    // the late part of the reverberant methods is Gaussian-like (no sparse or ringing tail): kurtosis ~ 3
    for (DesignMethod m : { DesignMethod::Fdn, DesignMethod::Noise, DesignMethod::Plate, DesignMethod::Chamber, DesignMethod::Modal })
    {
        DesignParams p; p.method = m; p.channels = 1; p.modulation = 0.0;
        const AudioBuffer ir = designIr (p);
        const int w = 960; double k = 0; int cnt = 0;
        for (int s = (int) (0.15 * 48000); s + w < (int) (0.75 * 48000); s += w)
        {
            double m2 = 0, m4 = 0;
            for (int i = s; i < s + w; ++i) { const double v = ir.ch[0][(size_t) i]; m2 += v * v; m4 += v * v * v * v; }
            k += (m4 / w) / ((m2 / w) * (m2 / w)); ++cnt;
        }
        CHECK_NEAR (k / cnt, 3.0, 0.5);
    }
}
