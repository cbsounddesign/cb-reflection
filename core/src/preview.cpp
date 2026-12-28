// Fully synthesised audition sounds. Dry, close and fairly bright on purpose: the room is what is auditioned.
#include "cbr2/preview.h"
#include "cbr2/filters.h"

namespace cbr2 {
namespace {

struct Mix
{
    AudioBuffer buf; double sr;
    Mix (double seconds, double rate) : buf (2, (int) (seconds * rate), rate), sr (rate) {}
    /// Add a mono voice at a time with equal-power pan (-1..1).
    void add (const std::vector<float>& v, double t, double gain, double pan = 0.0)
    {
        const int start = (int) (t * sr), n = buf.numSamples();
        const double a = (pan + 1.0) * 0.25 * kPi; const float gl = (float) (gain * std::cos (a) * std::sqrt (2.0)), gr = (float) (gain * std::sin (a) * std::sqrt (2.0));
        for (size_t i = 0; i < v.size(); ++i)
        {
            const int k = start + (int) i; if (k < 0) continue; if (k >= n) break;
            buf.ch[0][(size_t) k] += gl * v[i]; buf.ch[1][(size_t) k] += gr * v[i];
        }
    }
    AudioBuffer finish (double peakDb = -3.5)
    {
        // short fades so loops never click, then normalise
        const int n = buf.numSamples(), f = std::min (n / 2, (int) (0.003 * sr));
        for (auto& c : buf.ch) for (int i = 0; i < f; ++i) { const float w = (float) i / (float) f; c[(size_t) i] *= w; c[(size_t) (n - 1 - i)] *= w; }
        const float p = buf.peak(); if (p > 0) buf.applyGain ((float) dbToGain (peakDb) / p);
        return std::move (buf);
    }
};

std::vector<float> noiseBurst (Rng& rng, double sr, double seconds, double decaySec, double hpHz, double lpHz)
{
    std::vector<float> v ((size_t) (seconds * sr));
    auto hp = Biquad::highpass (sr, hpHz), lp = Biquad::lowpass (sr, std::min (lpHz, 0.45 * sr));
    for (size_t i = 0; i < v.size(); ++i) v[i] = (float) (lp.process (hp.process (rng.gaussian())) * std::exp (-(double) i / (decaySec * sr)));
    return v;
}

std::vector<float> click (double sr)
{   // band-limited pulse (windowed sinc), flat to ~18 kHz
    const int half = (int) (0.0008 * sr); std::vector<float> v ((size_t) (2 * half + 1));
    const double fc = std::min (18000.0, 0.42 * sr) / sr;
    for (int i = -half; i <= half; ++i)
    {
        const double x = kTwoPi * fc * i, w = 0.5 + 0.5 * std::cos (kPi * i / (double) (half + 1));
        v[(size_t) (i + half)] = (float) ((i == 0 ? 1.0 : std::sin (x) / x) * w);
    }
    return v;
}

std::vector<float> clap (Rng& rng, double sr)
{   // several hands: 4 fast bursts, then the body
    std::vector<float> v ((size_t) (0.28 * sr));
    auto bp = Biquad::bandpass (sr, 1500, 1.1), bp2 = Biquad::bandpass (sr, 2900, 1.6);
    const double starts[] { 0.0, 0.009, 0.019, 0.031 };
    for (size_t i = 0; i < v.size(); ++i)
    {
        const double t = (double) i / sr; double env = 0;
        for (int k = 0; k < 4; ++k) if (t >= starts[k]) env = std::max (env, std::exp (-(t - starts[k]) / (k == 3 ? 0.045 : 0.006)) * (k == 3 ? 1.0 : 0.8));
        const double n = rng.gaussian();
        v[i] = (float) ((bp.process (n) + 0.6 * bp2.process (n)) * env);
    }
    return v;
}

std::vector<float> kick (double sr)
{
    std::vector<float> v ((size_t) (0.35 * sr)); double ph = 0;
    for (size_t i = 0; i < v.size(); ++i)
    {
        const double t = (double) i / sr, f = 48.0 + 130.0 * std::exp (-t / 0.022);
        ph += kTwoPi * f / sr;
        v[i] = (float) (std::sin (ph) * std::exp (-t / 0.11) + 0.35 * std::exp (-t / 0.0015) * std::sin (kTwoPi * 3200 * t));
    }
    return v;
}

std::vector<float> snare (Rng& rng, double sr, double level = 1.0)
{
    auto v = noiseBurst (rng, sr, 0.3, 0.055, 1400, 11000);
    double p1 = 0, p2 = 0;
    for (size_t i = 0; i < v.size(); ++i)
    {
        const double t = (double) i / sr;
        p1 += kTwoPi * (185.0 + 60.0 * std::exp (-t / 0.01)) / sr; p2 += kTwoPi * 331.0 / sr;
        v[i] = (float) (level * (0.75 * v[i] + 0.9 * std::sin (p1) * std::exp (-t / 0.06) + 0.45 * std::sin (p2) * std::exp (-t / 0.035)));
    }
    return v;
}

std::vector<float> hat (Rng& rng, double sr, bool open)
{
    auto v = noiseBurst (rng, sr, open ? 0.3 : 0.07, open ? 0.09 : 0.016, 7000, 16000);
    // metallic partials
    const double fs[] { 5210, 6830, 8160, 9340, 11020 };
    for (size_t i = 0; i < v.size(); ++i)
    {
        const double t = (double) i / sr; double m = 0;
        for (double f : fs) m += (std::sin (kTwoPi * f * t) > 0 ? 1.0 : -1.0);
        v[i] = (float) (0.7 * v[i] + 0.05 * m * std::exp (-t / (open ? 0.08 : 0.014)));
    }
    return v;
}

/// Karplus-Strong string with pick position comb, loss filter tuned for a steel-string decay.
std::vector<float> pluck (Rng& rng, double sr, double hz, double seconds, double brightness = 0.5)
{
    const double period = sr / hz; const int len = (int) period; const double frac = period - len;
    std::vector<double> line ((size_t) len + 2);
    double lp = 0;
    for (auto& s : line) { lp += (0.25 + 0.7 * brightness) * (rng.uniform (-1, 1) - lp); s = lp; }
    const int pick = std::max (1, (int) (len * 0.13));
    for (int i = len - 1; i >= pick; --i) line[(size_t) i] -= 0.8 * line[(size_t) (i - pick)];
    std::vector<float> v ((size_t) (seconds * sr));
    const double loss = std::pow (10.0, -3.0 / (hz * std::min (seconds * 1.4, 4.0))) ;   // -60 dB over the note length (fundamental)
    double z = 0, ap = 0; int pos = 0; const double c = (1.0 - frac) / (1.0 + frac);
    for (size_t i = 0; i < v.size(); ++i)
    {
        const double x = line[(size_t) pos];
        const double avg = 0.5 * (x + z) * 0.25 + x * 0.75; z = x;       // gentle low-pass in the loop
        const double y = c * avg + ap; ap = avg - c * y;                  // fractional delay all-pass
        line[(size_t) pos] = y * loss;
        pos = (pos + 1) % len;
        v[i] = (float) x;
    }
    // body: two broad resonances
    auto b1 = Biquad::peak (sr, 110, 2.0, 4.0), b2 = Biquad::peak (sr, 220, 2.5, 3.0), hp = Biquad::highpass (sr, 70);
    for (auto& s : v) s = (float) hp.process (b2.process (b1.process (s)));
    const int fade = (int) (0.02 * sr);
    for (int i = 0; i < fade && i < (int) v.size(); ++i) v[v.size() - 1 - (size_t) i] *= (float) i / (float) fade;
    return v;
}

/// Sung vowels: band-limited glottal pulse train through five formants.
std::vector<float> voice (Rng& rng, double sr)
{
    struct Note { double start, dur, hz; int vowel; };
    //            a                e                 i                 o                 u
    static const double F[5][5] { { 800, 1150, 2900, 3900, 4950 }, { 400, 1700, 2600, 3200, 3580 }, { 290, 1870, 2800, 3250, 3540 }, { 450, 800, 2830, 3800, 4950 }, { 325, 700, 2700, 3800, 4950 } };
    static const double A[5][5] { { 1, 0.5, 0.45, 0.25, 0.1 }, { 1, 0.3, 0.25, 0.2, 0.08 }, { 1, 0.18, 0.2, 0.2, 0.06 }, { 1, 0.4, 0.12, 0.1, 0.03 }, { 1, 0.25, 0.06, 0.05, 0.01 } };
    const Note notes[] { { 0.0, 0.42, 196.0, 0 }, { 0.5, 0.42, 220.0, 1 }, { 1.0, 0.42, 246.9, 2 }, { 1.5, 0.9, 293.7, 3 }, { 2.75, 0.3, 246.9, 0 }, { 3.1, 0.3, 220.0, 4 }, { 3.5, 1.1, 196.0, 0 } };
    std::vector<float> out ((size_t) (5.0 * sr));
    for (auto& n : notes)
    {
        const int len = (int) (n.dur * sr), start = (int) (n.start * sr);
        std::vector<double> src ((size_t) len); double ph = 0, vibPh = rng.uniform (0, kTwoPi), prev = 0;
        for (int i = 0; i < len; ++i)
        {
            const double t = (double) i / sr;
            const double vib = 1.0 + 0.012 * std::min (1.0, t / 0.25) * std::sin (vibPh + kTwoPi * 5.3 * t) + 0.002 * rng.gaussian();
            ph += n.hz * vib / sr; if (ph >= 1.0) ph -= 1.0;
            // Rosenberg-like pulse: open 60 %, smooth closing; differentiated for lip radiation
            const double g = ph < 0.4 ? 0.5 - 0.5 * std::cos (kPi * ph / 0.4) : (ph < 0.56 ? std::cos (0.5 * kPi * (ph - 0.4) / 0.16) : 0.0);
            const double env = std::min (1.0, t / 0.035) * std::min (1.0, (n.dur - t) / 0.07);
            src[(size_t) i] = ((g - prev) * 9.0 + 0.012 * rng.gaussian() * g) * env; prev = g;
        }
        for (int f = 0; f < 5; ++f)
        {
            auto bp = Biquad::bandpass (sr, F[n.vowel][f], F[n.vowel][f] / (60.0 + 25.0 * f));
            for (int i = 0; i < len && start + i < (int) out.size(); ++i) out[(size_t) (start + i)] += (float) (A[n.vowel][f] * bp.process (src[(size_t) i]));
        }
    }
    return out;
}

AudioBuffer drums (double sr)
{
    Rng rng (11); const double beat = 60.0 / 96.0, s16 = beat / 4; Mix m (8 * beat, sr);
    const auto k = kick (sr), sn = snare (rng, sr), gh = snare (rng, sr, 0.25), hc = hat (rng, sr, false), ho = hat (rng, sr, true);
    //                 1 e + a 2 e + a 3 e + a 4 e + a
    const char* K  = "x.......x.x.....x.....x.x.......";
    const char* S  = "....x..g....x.......x..g....x.g.";
    const char* H  = "x.x.x.x.x.x.x.o.x.x.x.x.x.x.x.o.";
    for (int i = 0; i < 32; ++i)
    {
        const double t = i * s16 + ((i & 1) ? 0.004 : 0.0);
        if (K[i] == 'x') m.add (k, t, 1.0);
        if (S[i] == 'x') m.add (sn, t, 0.8, 0.05); else if (S[i] == 'g') m.add (gh, t, 0.8, 0.05);
        if (H[i] == 'x') m.add (hc, t, (i % 4 == 0) ? 0.3 : 0.2, 0.3); else if (H[i] == 'o') m.add (ho, t, 0.24, 0.3);
    }
    return m.finish();
}

AudioBuffer guitar (double sr)
{
    Rng rng (5); Mix m (6.4, sr);
    // Am – F – C – G, arpeggiated
    const double chords[4][4] { { 110.0, 164.81, 220.0, 261.63 }, { 87.31, 174.61, 220.0, 261.63 }, { 130.81, 164.81, 196.0, 261.63 }, { 98.0, 146.83, 196.0, 246.94 } };
    const int order[8] { 0, 1, 2, 3, 2, 1, 2, 3 };
    for (int c = 0; c < 4; ++c) for (int i = 0; i < 8; ++i)
    {
        const double t = c * 1.6 + i * 0.2, hz = chords[c][order[i]];
        m.add (pluck (rng, sr, hz, i == 0 ? 1.5 : 0.9, 0.45 + 0.1 * rng.uniform()), t, i == 0 ? 1.0 : 0.7, -0.15 + 0.1 * order[i]);
    }
    return m.finish();
}

} // namespace

const std::vector<PreviewSoundInfo>& previewSounds()
{
    static const std::vector<PreviewSoundInfo> v { { "drums", "Drums" }, { "guitar", "Guitar" }, { "voice", "Voice" }, { "snare", "Snare" }, { "clap", "Clap" }, { "click", "Click" } };
    return v;
}

AudioBuffer makePreviewSound (const std::string& id, double sr)
{
    sr = clampv (sr, 8000.0, 384000.0);
    if (id == "drums") return drums (sr);
    if (id == "guitar") return guitar (sr);
    Rng rng (3);
    if (id == "voice") { Mix m (5.0, sr); m.add (voice (rng, sr), 0.0, 1.0); return m.finish(); }
    if (id == "snare") { Mix m (1.5, sr); m.add (snare (rng, sr), 0.01, 1.0); return m.finish(); }
    if (id == "clap")  { Mix m (1.5, sr); m.add (clap (rng, sr), 0.01, 1.0); return m.finish(); }
    Mix m (1.5, sr); m.add (click (sr), 0.01, 1.0); return m.finish (-1.0);
}

} // namespace cbr2
