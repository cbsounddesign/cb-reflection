#include "test.h"
#include "cbr2/edit.h"
#include <limits>

using namespace cbr2;

namespace {

/// Exponentially decaying Gaussian noise with a unit impulse (direct sound) at `onsetSec`.
AudioBuffer makeIr (double t60, double seconds, int channels = 2, double sr = 48000, double onsetSec = 0, uint64_t seed = 7)
{
    AudioBuffer b (channels, (int) (seconds * sr), sr);
    Rng rng (seed);
    const int on = (int) (onsetSec * sr);
    for (auto& c : b.ch)
    {
        for (int i = on; i < (int) c.size(); ++i)
            c[(size_t) i] = (float) (0.2 * rng.gaussian() * std::exp (-std::log (1000.0) * (i - on) / (t60 * sr)));
        if (on < (int) c.size()) c[(size_t) on] = 1.0f;
    }
    return b;
}

/// Schroeder backward integration, fit between -5 and -25 dB.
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
    const double slope = (m * sxy - sx * sy) / (m * sxx - sx * sx);
    return -60.0 / slope / sr;
}
double t60Of (const AudioBuffer& b) { return schroederT60 (b.ch[0].data() + 64, b.numSamples() - 64, b.sampleRate); }
double bandT60 (const AudioBuffer& b, int band)
{
    auto bands = splitOctaveBands (b.ch[0].data(), b.numSamples(), b.sampleRate);
    return schroederT60 (bands[(size_t) band].data() + 480, b.numSamples() - 480, b.sampleRate);
}
/// decay time in a narrow band (two cascaded Q = 12 band-passes) around a frequency, energy averaged over all channels
double narrowT60 (const AudioBuffer& b, double hz)
{
    std::vector<float> e ((size_t) b.numSamples(), 0.0f);      // sqrt of the summed energy
    std::vector<double> acc ((size_t) b.numSamples(), 0.0);
    for (auto& c : b.ch)
    {
        std::vector<float> x = c;
        Biquad f1 = Biquad::bandpass (b.sampleRate, hz, 12.0), f2 = f1;
        f1.processBlock (x.data(), (int) x.size()); f2.processBlock (x.data(), (int) x.size());
        for (size_t i = 0; i < x.size(); ++i) acc[i] += (double) x[i] * x[i];
    }
    for (size_t i = 0; i < e.size(); ++i) e[i] = (float) std::sqrt (acc[i]);
    const int skip = (int) (0.02 * b.sampleRate);
    return schroederT60 (e.data() + skip, (int) e.size() - skip, b.sampleRate);
}
double maxDiff (const AudioBuffer& a, const AudioBuffer& b)
{
    if (a.numChannels() != b.numChannels() || a.numSamples() != b.numSamples()) return 1e9;
    double d = 0;
    for (size_t c = 0; c < a.ch.size(); ++c) for (size_t i = 0; i < a.ch[c].size(); ++i) d = std::max (d, (double) std::abs (a.ch[c][i] - b.ch[c][i]));
    return d;
}
AudioBuffer run (const AudioBuffer& src, EditOp op, bool keep = false)
{
    EditChain c; c.ops.push_back (std::move (op)); c.keepLoudness = keep;
    return applyEdits (src, c);
}
EditOp mk (EditOp::Kind k, double a = 0, double b = 0, double c = 0) { EditOp o; o.kind = k; o.a = a; o.b = b; o.c = c; return o; }
bool allFinite (const AudioBuffer& b) { for (auto& c : b.ch) for (float v : c) if (! std::isfinite (v)) return false; return true; }
double rangeEnergy (const AudioBuffer& b, double t0, double t1)
{
    double e = 0;
    for (auto& c : b.ch) for (int i = (int) (t0 * b.sampleRate); i < std::min ((int) c.size(), (int) (t1 * b.sampleRate)); ++i) e += (double) c[(size_t) i] * c[(size_t) i];
    return e;
}

} // namespace

TEST (edit_empty_chain_is_identity)
{
    const AudioBuffer ir = makeIr (1.0, 2.0);
    const AudioBuffer out = applyEdits (ir, {});
    CHECK (maxDiff (ir, out) == 0.0);
    EditChain c; c.ops.push_back (mk (EditOp::DecayScale, 0.5)); c.ops.back().enabled = false;
    c.ops.push_back (mk (EditOp::NoiseFloorTail, 1, 2, 3));
    CHECK (maxDiff (ir, applyEdits (ir, c)) == 0.0);
}

TEST (edit_decay_scale)
{
    const AudioBuffer ir = makeIr (1.2, 4.0);
    CHECK_NEAR (t60Of (ir), 1.2, 0.04);
    const AudioBuffer half = run (ir, mk (EditOp::DecayScale, 0.5));
    CHECK_NEAR (t60Of (half), 0.6, 0.03);
    const AudioBuffer longer = run (ir, mk (EditOp::DecayScale, 1.5));
    CHECK_NEAR (t60Of (longer), 1.8, 0.09);
    CHECK (half.numSamples() == ir.numSamples());
    CHECK (half.ch[0][0] == ir.ch[0][0]);      // direct sound untouched
}

TEST (edit_decay_scale_does_not_boost_noise_floor)
{
    AudioBuffer ir = makeIr (0.5, 4.0);
    Rng rng (3);
    for (auto& c : ir.ch) for (auto& v : c) v += (float) (1e-4 * rng.gaussian());   // floor ~ -66 dB re. tail start
    const AudioBuffer out = run (ir, mk (EditOp::DecayScale, 3.0));
    CHECK (allFinite (out));
    // T60 1.5 s requested; the knee of the source is at about 0.5 s -> the boost freezes near +40 dB at most
    const double gainEnd = std::sqrt (rangeEnergy (out, 3.5, 4.0) / rangeEnergy (ir, 3.5, 4.0));
    const double unguarded = std::exp (std::log (1000.0) / 0.5 * (1.0 - 1.0 / 3.0) * 3.5);
    CHECK (gainEnd < 400.0);
    CHECK (gainEnd < unguarded * 1e-6);
    CHECK (gainEnd > 3.0);
}

TEST (edit_band_decay_only_changes_target_band)
{
    const AudioBuffer ir = makeIr (1.0, 3.0, 12);
    EditOp op; op.kind = EditOp::BandDecay; op.bands[4] = 0.5;      // 1 kHz
    const AudioBuffer out = run (ir, op);
    CHECK_NEAR (narrowT60 (out, 1000.0), 0.5, 0.04);   // at the band centre the band weight is 1
    CHECK_NEAR (narrowT60 (out, 250.0), 1.0, 0.08);
    CHECK_NEAR (narrowT60 (out, 4000.0), 1.0, 0.08);
    CHECK_NEAR (bandT60 (out, 2), 1.0, 0.06);
    CHECK_NEAR (bandT60 (out, 6), 1.0, 0.06);
    CHECK_NEAR (bandT60 (out, 7), 1.0, 0.06);
    // spectral content of the untouched bands is bit-near identical
    auto a = splitOctaveBands (ir.ch[0].data(), ir.numSamples(), ir.sampleRate);
    auto b = splitOctaveBands (out.ch[0].data(), out.numSamples(), out.sampleRate);
    double d = 0; for (size_t i = 0; i < a[7].size(); ++i) d = std::max (d, (double) std::abs (a[7][i] - b[7][i]));
    CHECK (d < 1e-3);
    EditOp unity; unity.kind = EditOp::BandDecay;
    CHECK (maxDiff (ir, run (ir, unity)) == 0.0);
    EditOp longer; longer.kind = EditOp::BandDecay; longer.bands[2] = 1.6;   // "more bass reverb"
    CHECK_NEAR (narrowT60 (run (ir, longer), 250.0), 1.6, 0.16);
}

TEST (edit_band_decay_many_channels)
{
    // large layout: takes the bounded-memory path (band split recomputed instead of cached)
    const AudioBuffer ir = makeIr (1.0, 7.0, 64, 8000);
    EditOp op; op.kind = EditOp::BandDecay; op.bands[3] = 0.5;      // 500 Hz
    const AudioBuffer out = run (ir, op);
    CHECK (out.numChannels() == 64 && allFinite (out));
    CHECK_NEAR (narrowT60 (out, 500.0), 0.5, 0.04);
    CHECK_NEAR (narrowT60 (out, 2000.0), 1.0, 0.06);
}

TEST (edit_segments_sum_to_input)
{
    for (int variant = 0; variant < 2; ++variant)
    {
        AudioBuffer ir = makeIr (0.8, 1.5, 2, 48000, 0.03);
        if (variant == 1)
        {   // sparse early part: a few discrete reflections, the dense tail starts at 80 ms after the onset
            const int on = (int) (0.03 * 48000), dense = on + (int) (0.08 * 48000);
            for (auto& c : ir.ch) { for (int i = on + 1; i < dense; ++i) c[(size_t) i] = 0; for (int k = 1; k < 6; ++k) c[(size_t) (on + k * 600)] = 0.5f / k; }
        }
        const IrSegments s = segmentIr (ir);
        CHECK (s.onsetSample == (int) (0.03 * 48000));
        CHECK (s.mixingSample >= s.onsetSample + (int) (0.02 * 48000) && s.mixingSample <= s.onsetSample + (int) (0.2 * 48000));
        if (variant == 0) CHECK (s.mixingSample < s.onsetSample + (int) (0.04 * 48000));
        if (variant == 1) CHECK (s.mixingSample > s.onsetSample + (int) (0.07 * 48000));
        double d = 0;
        for (size_t c = 0; c < ir.ch.size(); ++c)
            for (size_t i = 0; i < ir.ch[c].size(); ++i)
                d = std::max (d, (double) std::abs (s.direct.ch[c][i] + s.early.ch[c][i] + s.late.ch[c][i] - ir.ch[c][i]));
        CHECK (d < 1e-6);
        CHECK (s.direct.ch[0][(size_t) s.onsetSample] == 1.0f);
        CHECK (rangeEnergy (s.direct, 0.04, 1.5) == 0.0);
        CHECK (rangeEnergy (s.late, 0.0, 0.04) == 0.0);
        CHECK (rangeEnergy (s.early, 0.3, 1.5) == 0.0);
        CHECK (rangeEnergy (s.late, 0.3, 1.5) == rangeEnergy (ir, 0.3, 1.5));
    }
}

TEST (edit_balance)
{
    const AudioBuffer ir = makeIr (0.8, 1.5, 2, 48000, 0.01);
    CHECK (maxDiff (ir, run (ir, mk (EditOp::Balance, 0, 0, 0))) == 0.0);
    const AudioBuffer noDirect = run (ir, mk (EditOp::Balance, -120, 0, 0));
    CHECK (noDirect.ch[0][480] == 0.0f);
    CHECK_NEAR (rangeEnergy (noDirect, 0.5, 1.5), rangeEnergy (ir, 0.5, 1.5), 1e-9);
    const AudioBuffer late = run (ir, mk (EditOp::Balance, 0, 0, -6));
    CHECK_NEAR (10 * std::log10 (rangeEnergy (late, 0.5, 1.5) / rangeEnergy (ir, 0.5, 1.5)), -6.0, 0.01);
    CHECK (late.ch[0][480] == 1.0f);
    const AudioBuffer less = run (ir, mk (EditOp::LessEarly, 0.5));
    CHECK (less.ch[0][480] == 1.0f);
    CHECK_NEAR (10 * std::log10 (rangeEnergy (less, 0.015, 0.02) / rangeEnergy (ir, 0.015, 0.02)), -18.0, 0.01);
    CHECK_NEAR (rangeEnergy (less, 0.5, 1.5), rangeEnergy (ir, 0.5, 1.5), 1e-9);
}

TEST (edit_reverse_twice)
{
    const AudioBuffer ir = makeIr (0.8, 1.0);
    const AudioBuffer r = run (ir, mk (EditOp::Reverse));
    CHECK (r.ch[0].back() == ir.ch[0].front());
    CHECK (std::abs (r.ch[0].front()) < 1e-6);
    EditChain c; c.ops = { mk (EditOp::Reverse), mk (EditOp::Reverse) };
    const AudioBuffer rr = applyEdits (ir, c);
    const int f = (int) (0.005 * 48000);
    double d = 0;
    for (size_t ch = 0; ch < 2; ++ch) for (int i = f; i < ir.numSamples() - f; ++i) d = std::max (d, (double) std::abs (rr.ch[ch][(size_t) i] - ir.ch[ch][(size_t) i]));
    CHECK (d == 0.0);
}

TEST (edit_trim_fade_envelope)
{
    const AudioBuffer ir = makeIr (1.0, 2.0);
    const AudioBuffer t = run (ir, mk (EditOp::Trim, 0.5, 1.5));
    const int pre = 24;
    CHECK (t.numSamples() == 48000 + pre);
    CHECK (t.ch[0][(size_t) pre] == ir.ch[0][24000]);
    CHECK (std::abs (t.ch[0].back()) < std::abs (ir.ch[0][71999]) * 0.01 + 1e-9);
    { const int k = run (ir, mk (EditOp::Trim, 5.0, 1.0)).numSamples(); CHECK (k >= 1 && k <= 25); }
    CHECK (maxDiff (ir, run (ir, mk (EditOp::Trim, 0, 0))) == 0.0);

    AudioBuffer ones (1, 48000, 48000); for (auto& v : ones.ch[0]) v = 1.0f;
    const AudioBuffer f = run (ones, mk (EditOp::Fade, 0.1, 0.2, 0));
    CHECK (f.ch[0][0] < 0.001f && f.ch[0][47999] < 0.001f);
    CHECK_NEAR (f.ch[0][2400], 0.5, 0.01);
    CHECK (f.ch[0][4800] == 1.0f && f.ch[0][38000] == 1.0f);
    CHECK_NEAR (f.ch[0][48000 - 4800], 0.5, 0.01);
    CHECK (run (ones, mk (EditOp::Fade, 0.1, 0.2, 1)).ch[0][2400] < 0.1f);
    CHECK (run (ones, mk (EditOp::Fade, 0.1, 0.2, -1)).ch[0][2400] > 0.8f);

    EditOp e; e.kind = EditOp::Envelope; e.envelope = { { 0.5, -6.0 }, { 0.25, 0.0 }, { 0.75, -200.0 } };   // unsorted on purpose
    const AudioBuffer env = run (ones, e);
    CHECK (env.ch[0][0] == 1.0f && env.ch[0][12000] == 1.0f);
    CHECK_NEAR (env.ch[0][24000], dbToGain (-6.0), 1e-4);
    CHECK_NEAR (env.ch[0][18000], dbToGain (-3.0), 1e-3);
    CHECK (env.ch[0][47000] == 0.0f);
    for (int i = 1; i < 48000; ++i) if (env.ch[0][(size_t) i] > env.ch[0][(size_t) i - 1] + 1e-6f) { CHECK (false); break; }
}

TEST (edit_predelay)
{
    const AudioBuffer ir = makeIr (0.5, 1.0, 2, 48000, 0.05);
    const AudioBuffer rem = run (ir, mk (EditOp::RemovePreDelay, 0));
    CHECK (rem.numSamples() == 48000 - 2400 + 24);
    CHECK (rem.ch[0][24] == 1.0f);
    const AudioBuffer keep = run (ir, mk (EditOp::RemovePreDelay, 10));
    CHECK (keep.ch[0][480 + 24] == 1.0f);
    const AudioBuffer pd = run (ir, mk (EditOp::PreDelay, 20));
    CHECK (pd.numSamples() == 48000 + 960);
    CHECK (pd.ch[0][2400 + 960] == 1.0f);
    CHECK (rangeEnergy (pd, 0, 0.0699) == 0.0);
    CHECK_NEAR (pd.energy(), ir.energy(), 1e-9);
}

TEST (edit_darken)
{
    const AudioBuffer ir = makeIr (2.0, 2.0, 1);
    const AudioBuffer d = run (ir, mk (EditOp::Darken, 0.7, 0.2));
    CHECK (d.numSamples() == ir.numSamples());
    double early = 0; for (int i = 0; i < 8000; ++i) early = std::max (early, (double) std::abs (d.ch[0][(size_t) i] - ir.ch[0][(size_t) i]));
    CHECK (early < 1e-5);
    auto a = splitOctaveBands (ir.ch[0].data(), ir.numSamples(), 48000);
    auto b = splitOctaveBands (d.ch[0].data(), d.numSamples(), 48000);
    auto e = [] (const std::vector<float>& v, int i0, int i1) { double s = 0; for (int i = i0; i < i1; ++i) s += (double) v[(size_t) i] * v[(size_t) i]; return s; };
    const double hfLate = 10 * std::log10 (e (b[7], 60000, 70000) / e (a[7], 60000, 70000));
    const double hfMid  = 10 * std::log10 (e (b[7], 20000, 30000) / e (a[7], 20000, 30000));
    const double lfLate = 10 * std::log10 (e (b[2], 60000, 70000) / e (a[2], 60000, 70000));
    CHECK (hfLate < -30.0);
    CHECK (hfMid < -5.0 && hfMid > hfLate + 15.0);     // progressive
    CHECK (std::abs (lfLate) < 1.0);
    CHECK (maxDiff (ir, run (ir, mk (EditOp::Darken, 0.0, 0.0))) == 0.0);
}

TEST (edit_eq)
{
    std::vector<EqBand> eq (3);
    eq[0].type = EqBand::Peak; eq[0].hz = 1000; eq[0].gainDb = 6; eq[0].q = 1.0;
    eq[1].type = EqBand::LowCut; eq[1].hz = 100; eq[1].q = 0.7071;
    eq[2].type = EqBand::HighShelf; eq[2].hz = 8000; eq[2].gainDb = -9; eq[2].enabled = false;
    const auto r = eqResponseDb (eq, 48000, { 1000.0, 100.0, 25.0, 16000.0 });
    CHECK_NEAR (r[0], 6.0, 0.1);
    CHECK_NEAR (r[1], -3.0, 0.2);
    CHECK_NEAR (r[2], -24.0, 1.0);
    CHECK_NEAR (r[3], 0.0, 0.1);
    eq[2].enabled = true;
    CHECK_NEAR (eqResponseDb (eq, 48000, { 20000.0 })[0], -9.0, 0.3);
    // the processed IR shows the displayed response: a unit impulse becomes the filter's impulse response
    AudioBuffer imp (1, 16384, 48000); imp.ch[0][0] = 1.0f;
    EditOp op; op.kind = EditOp::Eq; op.eq = eq;
    const AudioBuffer out = run (imp, op);
    double re = 0, im = 0;
    for (int i = 0; i < 16384; ++i) { re += out.ch[0][(size_t) i] * std::cos (kTwoPi * 1000.0 * i / 48000); im -= out.ch[0][(size_t) i] * std::sin (kTwoPi * 1000.0 * i / 48000); }
    CHECK_NEAR (gainToDb (std::hypot (re, im)), eqResponseDb (eq, 48000, { 1000.0 })[0], 0.05);
    CHECK (eqResponseDb ({}, 48000, { 100.0, 1000.0 }) == std::vector<double> ({ 0.0, 0.0 }));
}

TEST (edit_gate_tighten_swell)
{
    const AudioBuffer ir = makeIr (1.5, 3.0);
    // envelope hits -20 dB at T60/3 = 0.5 s
    const AudioBuffer g = run (ir, mk (EditOp::Gate, -20, 100, 50));
    CHECK (rangeEnergy (g, 0.8, 3.0) == 0.0);
    CHECK_NEAR (rangeEnergy (g, 0.01, 0.4), rangeEnergy (ir, 0.01, 0.4), 1e-9);
    CHECK (rangeEnergy (g, 0.45, 0.8) > 0.0);

    const AudioBuffer t = run (ir, mk (EditOp::Tighten, 0.5));
    CHECK_NEAR (t60Of (t), 1.5 * 0.7, 0.06);
    CHECK (t.ch[0][0] == 1.0f);

    const AudioBuffer s = run (ir, mk (EditOp::Swell, 1.0, 0.5));
    CHECK (s.ch[0][0] == 0.0f);
    CHECK_NEAR (10 * std::log10 (rangeEnergy (s, 0.24, 0.26) / rangeEnergy (ir, 0.24, 0.26)), 20 * std::log10 (0.25), 0.5);
    CHECK_NEAR (rangeEnergy (s, 0.5, 3.0), rangeEnergy (ir, 0.5, 3.0), 1e-9);
    // the energy maximum has moved away from the start
    CHECK (rangeEnergy (s, 0.2, 0.4) > rangeEnergy (s, 0.0, 0.2));
}

TEST (edit_normalize_width_loudness)
{
    const AudioBuffer ir = makeIr (1.0, 2.0);
    CHECK_NEAR (run (ir, mk (EditOp::Normalize, -6, 0)).peak(), dbToGain (-6.0), 1e-5);
    const AudioBuffer en = run (ir, mk (EditOp::Normalize, -3, 1));
    CHECK_NEAR (10 * std::log10 (en.energy() / 2), -3.0, 1e-3);

    const AudioBuffer mono = run (ir, mk (EditOp::StereoWidth, 0));
    CHECK (maxDiff (mono, mono) == 0.0);
    double d = 0; for (size_t i = 0; i < mono.ch[0].size(); ++i) d = std::max (d, (double) std::abs (mono.ch[0][i] - mono.ch[1][i]));
    CHECK (d == 0.0);
    CHECK (maxDiff (ir, run (ir, mk (EditOp::StereoWidth, 1))) == 0.0);
    const AudioBuffer wide = run (ir, mk (EditOp::StereoWidth, 2));
    CHECK_NEAR (wide.ch[0][100] - wide.ch[1][100], 2.0 * (ir.ch[0][100] - ir.ch[1][100]), 1e-6);
    CHECK_NEAR (wide.ch[0][100] + wide.ch[1][100], ir.ch[0][100] + ir.ch[1][100], 1e-6);
    // true stereo: per input pair
    AudioBuffer ts (4, 1000, 48000); Rng rng (5); for (auto& c : ts.ch) for (auto& v : c) v = (float) rng.gaussian();
    const AudioBuffer tsm = run (ts, mk (EditOp::StereoWidth, 0));
    CHECK (tsm.ch[0] == tsm.ch[1] && tsm.ch[2] == tsm.ch[3] && tsm.ch[0] != tsm.ch[2]);
    AudioBuffer three (3, 100, 48000); three.ch[1][3] = 1.0f;
    CHECK (maxDiff (three, run (three, mk (EditOp::StereoWidth, 0))) == 0.0);

    // loudness: gain changes map 1:1, keepLoudness restores the source loudness after heavy edits
    AudioBuffer quiet = ir; quiet.applyGain (0.5f);
    CHECK_NEAR (irLoudnessDb (ir) - irLoudnessDb (quiet), 6.0206, 1e-3);
    CHECK (irLoudnessDb (AudioBuffer (2, 100, 48000)) == -200.0);
    EditChain c; c.keepLoudness = true;
    c.ops = { mk (EditOp::DecayScale, 0.4), mk (EditOp::Darken, 0.8, 0.0), mk (EditOp::Balance, -12, -3, 0) };
    const AudioBuffer kept = applyEdits (ir, c);
    CHECK_NEAR (irLoudnessDb (kept), irLoudnessDb (ir), 0.01);
    c.keepLoudness = false;
    CHECK (irLoudnessDb (applyEdits (ir, c)) < irLoudnessDb (ir) - 2.0);
}

TEST (edit_display_helpers)
{
    AudioBuffer ir (1, 48000, 48000);
    for (int i = 0; i < 48000; ++i) ir.ch[0][(size_t) i] = (float) (0.5 * std::sin (kTwoPi * 1000.0 * i / 48000) * (i < 24000 ? 1.0 : 0.0));
    const int T = 20, F = 40;
    const auto sp = irSpectrogramDb (ir, 0, T, F, 20, 20000, -90);
    CHECK ((int) sp.size() == T * F);
    int bestF = 0; float best = -1e9f;
    for (int f = 0; f < F; ++f) if (sp[(size_t) (f * T + 5)] > best) { best = sp[(size_t) (f * T + 5)]; bestF = f; }
    const double hz = 20.0 * std::pow (1000.0, (bestF + 0.5) / F);
    CHECK_NEAR (hz, 1000.0, 120.0);
    CHECK (best > -1.0f);
    CHECK (sp[(size_t) (bestF * T + 15)] == -90.0f);      // silent second half
    for (float v : sp) if (! (v >= -90.0f && v <= 0.0f)) { CHECK (false); break; }

    const auto env = irEnvelopeDb (ir, 0, 10);
    CHECK ((int) env.size() == 10);
    CHECK_NEAR (env[2], -6.02, 0.01);
    CHECK (env[8] == -144.0f);
    CHECK (irEnvelopeDb ({}, 0, 5).size() == 5);
    CHECK (irSpectrogramDb ({}, 0, 3, 4, 20, 20000, -90).size() == 12);
}

TEST (edit_garbage_does_not_crash)
{
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    const double vals[] = { nan, inf, -inf, 1e300, -1e300, -1.0, 0.0, 1e-300, 5.0 };
    std::vector<AudioBuffer> bufs;
    bufs.push_back (AudioBuffer());
    bufs.push_back (AudioBuffer (0, 0, 48000));
    bufs.push_back (AudioBuffer (2, 0, 48000));
    bufs.push_back (AudioBuffer (1, 1, 48000)); bufs.back().ch[0][0] = 1.0f;
    bufs.push_back (makeIr (0.2, 0.05, 64, 8000));
    bufs.push_back (makeIr (0.3, 0.4, 2, 44100, 0.01));
    { AudioBuffer b = makeIr (0.3, 0.2, 3); b.sampleRate = nan; b.ch[1].resize (17); b.ch[2][5] = std::numeric_limits<float>::infinity(); b.ch[0][9] = std::numeric_limits<float>::quiet_NaN(); bufs.push_back (b); }
    { AudioBuffer b = makeIr (0.3, 0.1, 2); b.sampleRate = -5; bufs.push_back (b); }
    { AudioBuffer b (70, 10, 1e12); bufs.push_back (b); }

    for (auto& buf : bufs)
    {
        for (int kind = 0; kind <= (int) EditOp::NoiseFloorTail + 2; ++kind)
            for (int vi = 0; vi < 9; ++vi)
            {
                EditOp op; op.kind = (EditOp::Kind) kind;
                op.a = vals[vi]; op.b = vals[(vi + 1) % 9]; op.c = vals[(vi + 2) % 9]; op.d = vals[(vi + 3) % 9];
                for (int b = 0; b < kNumBands; ++b) op.bands[(size_t) b] = vals[(vi + b) % 9];
                op.envelope = { { vals[vi], vals[(vi + 4) % 9] }, { nan, inf }, { 0.01, -3.0 } };
                EqBand e; e.type = (EqBand::Type) (vi % 5); e.hz = vals[vi]; e.gainDb = vals[(vi + 1) % 9]; e.q = vals[(vi + 2) % 9];
                op.eq.assign (40, e);
                EditChain c; c.ops = { op, op }; c.keepLoudness = (vi & 1) != 0;
                const AudioBuffer out = applyEdits (buf, c);
                CHECK (allFinite (out));
                CHECK (out.numChannels() <= kMaxChannels);
                CHECK (out.sampleRate >= kMinSampleRate && out.sampleRate <= kMaxSampleRate);
                CHECK (out.seconds() <= kMaxIrSeconds + 1e-9);
                for (auto& ch : out.ch) CHECK (ch.size() == out.ch[0].size());
            }
        const IrSegments s = segmentIr (buf);
        CHECK (allFinite (s.direct) && allFinite (s.early) && allFinite (s.late));
        CHECK (std::isfinite (irLoudnessDb (buf)));
        for (int vi = 0; vi < 9; ++vi)
        {
            const auto sp = irSpectrogramDb (buf, vi - 2, 7, 5, vals[vi], vals[(vi + 1) % 9], vals[(vi + 2) % 9]);
            CHECK (sp.size() == 35);
            for (float v : sp) CHECK (std::isfinite (v));
            for (float v : irEnvelopeDb (buf, vi - 2, 9)) CHECK (std::isfinite (v));
            for (double v : eqResponseDb ({ EqBand { EqBand::Peak, vals[vi], vals[(vi + 1) % 9], vals[(vi + 2) % 9], true } }, vals[(vi + 3) % 9], { vals[vi], 100.0 })) CHECK (std::isfinite (v));
        }
    }
    CHECK (irSpectrogramDb (bufs[5], 0, -5, 1 << 30, 20, 20000, -90).size() == 1024);
    CHECK (irEnvelopeDb (bufs[5], 99, -1).size() == 1);
    // a long pre-delay cannot grow the IR beyond the hard limit
    AudioBuffer longIr (1, (int) (29.9 * 8000), 8000); longIr.ch[0][100] = 1.0f;
    CHECK (run (longIr, mk (EditOp::PreDelay, 1000)).seconds() <= kMaxIrSeconds);
}

TEST (edit_speed_5s_stereo)
{
    // not a benchmark, just a guard against accidental quadratic behaviour
    const AudioBuffer ir = makeIr (2.0, 5.0);
    EditChain c;
    c.ops = { mk (EditOp::DecayScale, 0.8), mk (EditOp::Darken, 0.5, 0.1), mk (EditOp::Balance, 0, -3, 1), mk (EditOp::Gate, -40, 50, 50) };
    EditOp bd; bd.kind = EditOp::BandDecay; bd.bands = { 1.2, 1.2, 1.1, 1, 1, 0.9, 0.8, 0.7, 0.6 }; c.ops.push_back (bd);
    const AudioBuffer out = applyEdits (ir, c);
    CHECK (allFinite (out) && out.numSamples() == ir.numSamples());
}
