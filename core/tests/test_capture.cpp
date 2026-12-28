#include "test.h"
#include "cbr2/capture.h"
#include "cbr2/analysis.h"
#include "cbr2/fft.h"
#include "cbr2/filters.h"
#include <limits>

using namespace cbr2;

namespace {
std::vector<float> delayed (const std::vector<float>& x, int d)
{
    std::vector<float> y (x.size(), 0.0f);
    for (size_t i = (size_t) d; i < x.size(); ++i) y[i] = x[i - (size_t) d];
    return y;
}
std::vector<float> convolve (const std::vector<float>& x, const std::vector<std::pair<int, double>>& taps)
{
    std::vector<double> acc (x.size(), 0.0);
    for (const auto& [d, g] : taps)
        for (size_t i = (size_t) d; i < x.size(); ++i) acc[i] += g * x[i - (size_t) d];
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = (float) acc[i];
    return y;
}
/// Zero-phase "audio band" weighting: Blackman window over linear frequency between lo and hi.
std::vector<double> audioBand (const std::vector<float>& x, double sr, double lo, double hi, int N)
{
    FFTd fft (N);
    std::vector<double> buf ((size_t) N, 0.0);
    for (size_t i = 0; i < x.size() && i < buf.size(); ++i) buf[i] = x[i];
    std::vector<std::complex<double>> s ((size_t) N / 2 + 1);
    fft.forwardReal (buf.data(), s.data());
    for (int k = 0; k <= N / 2; ++k)
    {
        const double f = k * sr / N, u = (f - lo) / (hi - lo);
        const double w = (u <= 0 || u >= 1) ? 0.0 : 0.42 - 0.5 * std::cos (kTwoPi * u) + 0.08 * std::cos (2 * kTwoPi * u);
        s[(size_t) k] *= w;
    }
    fft.inverseReal (s.data(), buf.data());
    return buf;
}
SweepSpec testSpec()
{
    SweepSpec s; s.seconds = 3.0; s.tailSeconds = 1.0;
    return s;
}
}

TEST (capture_sweep_shape)
{
    SweepSpec s = testSpec();
    const auto x = makeSweep (s);
    CHECK ((int) x.size() == 4 * 48000);
    float pk = 0, maxStep = 0;
    for (size_t i = 0; i < x.size(); ++i) { pk = std::max (pk, std::abs (x[i])); if (i > 0) maxStep = std::max (maxStep, std::abs (x[i] - x[i - 1])); }
    CHECK_NEAR (pk, dbToGain (-6.0), 1e-3);
    CHECK (maxStep <= dbToGain (-6.0) * kTwoPi * 20000.0 / 48000.0 * 1.01);     // phase-continuous, never faster than f2
    for (int i = 3 * 48000; i < 4 * 48000; ++i) if (x[(size_t) i] != 0.0f) { CHECK (false); break; }
    // without fades: starts at zero phase and ends on a zero crossing
    s.fadeInSeconds = 0; s.fadeOutSeconds = 0;
    const auto y = makeSweep (s);
    CHECK (y[0] == 0.0f);
    const double lastStep = dbToGain (-6.0) * kTwoPi * 20000.0 / 48000.0;
    CHECK (std::abs (y[(size_t) 3 * 48000 - 1]) < 1.05 * lastStep);
    CHECK (y[(size_t) 3 * 48000 - 1] < 0.0f);                                   // rising towards the zero crossing
    // frequency doubles every seconds / log2(f2/f1): count zero crossings in the octave 1k..2k
    const double tOct = 3.0 / std::log2 (1000.0), t1k = tOct * std::log2 (1000.0 / 20.0);
    int zc = 0;
    for (int i = (int) (t1k * 48000); i < (int) ((t1k + tOct) * 48000); ++i) zc += (y[(size_t) i] < 0) != (y[(size_t) i + 1] < 0);
    CHECK_NEAR (zc, 2.0 * 1000.0 * tOct / std::log (2.0), 4.0);
}

TEST (capture_identity_impulse)
{
    const SweepSpec s = testSpec();
    const double sr = s.sampleRate;
    const int d = 24000;
    const auto r = deconvolveSweep (delayed (makeSweep (s), d), s);
    CHECK (r.warning.empty());
    CHECK (! r.clipped && ! r.tooQuiet);
    CHECK ((int) r.ir.size() == 48000);
    CHECK (r.latencySamples == d);
    CHECK (r.peakToNoiseDb > 80.0);
    CHECK ((int) r.harmonicIrs.size() == 4);
    CHECK (r.thdPercent < 0.01);
    // (a) the transfer function is 1 (unit gain, pure delay) inside the audio band
    const int N = 65536;
    FFTd fft (N);
    std::vector<double> buf ((size_t) N, 0.0);
    for (size_t i = 0; i < r.ir.size(); ++i) buf[i] = r.ir[i];
    std::vector<std::complex<double>> H ((size_t) N / 2 + 1);
    fft.forwardReal (buf.data(), H.data());
    auto worstFrom = [&] (double loHz)
    {
        double worst = 0;
        for (int k = (int) (loHz * N / sr) + 1; k < (int) (19000.0 * N / sr); ++k)
            worst = std::max (worst, std::abs (H[(size_t) k] * std::polar (1.0, kTwoPi * k * d / N) - 1.0));
        return worst;
    };
    std::printf ("  identity: max |H-1| up to 19 kHz: from 30 Hz %.1f dB, from 60 Hz %.1f dB, from 150 Hz %.1f dB\n",
                 gainToDb (worstFrom (30.0)), gainToDb (worstFrom (60.0)), gainToDb (worstFrom (150.0)));
    // (what remains near 20 Hz is the ringing of the band edge that the +-0.5 s IR window cuts off)
    CHECK (worstFrom (30.0) < 1.0e-3);
    CHECK (worstFrom (60.0) < 1.0e-4);
    // (b) impulse with > 80 dB peak-to-sidelobe outside +-2 ms in the audio band
    const auto w = audioBand (r.ir, sr, 100.0, 20000.0, N);
    int pkIdx = 0; double pk = 0, side = 0;
    for (int i = 0; i < 48000; ++i) if (std::abs (w[(size_t) i]) > pk) { pk = std::abs (w[(size_t) i]); pkIdx = i; }
    CHECK (pkIdx == d);
    for (int i = 0; i < 48000; ++i) if (std::abs (i - d) > 96) side = std::max (side, std::abs (w[(size_t) i]));
    std::printf ("  identity: peak-to-sidelobe = %.1f dB\n", gainToDb (pk / std::max (side, 1e-30)));
    CHECK (pk > side * 1.0e4);
}

TEST (capture_known_fir)
{
    const SweepSpec s = testSpec();
    const double sr = s.sampleRate;
    Rng rng (99);
    std::vector<std::pair<int, double>> taps;
    std::vector<float> ref (48000, 0.0f);
    const int d0 = 9600;                             // system latency (keeps the band-limit pre-ringing inside the IR)
    for (int i = 0; i < 200; ++i) { const double g = 0.2 * rng.gaussian() * std::exp (-i / 60.0); taps.push_back ({ d0 + i, g }); ref[(size_t) (d0 + i)] += (float) g; }
    taps.push_back ({ d0 + 1440, 0.5 }); ref[(size_t) d0 + 1440] += 0.5f;      // 30 ms echo
    const auto r = deconvolveSweep (convolve (makeSweep (s), taps), s);
    const int N = 65536;
    const auto a = audioBand (r.ir, sr, 100.0, 20000.0, N), b = audioBand (ref, sr, 100.0, 20000.0, N);
    double err = 0, pk = 0;
    for (int i = 0; i < N; ++i) { err = std::max (err, std::abs (a[(size_t) i] - b[(size_t) i])); pk = std::max (pk, std::abs (b[(size_t) i])); }
    std::printf ("  FIR: max error = %.1f dB re peak\n", gainToDb (err / pk));
    CHECK (err < pk * 1.0e-3);
    CHECK (r.latencySamples == d0 + 1440);                                     // strongest tap
}

TEST (capture_thd)
{
    // memoryless y = x + a2 x^2 + a3 x^3 with a sine of amplitude A:
    //   fundamental A + 3/4 a3 A^3, 2nd harmonic a2 A^2 / 2, 3rd harmonic a3 A^3 / 4
    SweepSpec s = testSpec();
    s.endHz = 7000.0;                                // 3rd harmonic stays below Nyquist: no aliasing products
    s.levelDb = 20.0 * std::log10 (0.5);
    const double A = 0.5, a2 = 0.05, a3 = 0.02;
    auto x = makeSweep (s);
    for (auto& v : x) v = (float) (v + a2 * v * v + a3 * v * v * v);
    const auto r = deconvolveSweep (x, s);
    const double fund = A + 0.75 * a3 * A * A * A;
    const double e2 = 100.0 * (a2 * A * A / 2.0) / fund, e3 = 100.0 * (a3 * A * A * A / 4.0) / fund;
    CHECK ((int) r.thdPercentPerHarmonic.size() == 4);
    if (r.thdPercentPerHarmonic.size() == 4)
    {
        std::printf ("  THD: h2 %.4f %% (expected %.4f), h3 %.4f %% (expected %.4f), h4 %.5f, h5 %.5f\n",
                     r.thdPercentPerHarmonic[0], e2, r.thdPercentPerHarmonic[1], e3, r.thdPercentPerHarmonic[2], r.thdPercentPerHarmonic[3]);
        CHECK (r.thdPercentPerHarmonic[0] > e2 / 1.3 && r.thdPercentPerHarmonic[0] < e2 * 1.3);
        CHECK (r.thdPercentPerHarmonic[1] > e3 / 1.3 && r.thdPercentPerHarmonic[1] < e3 * 1.3);
        CHECK (r.thdPercentPerHarmonic[2] < 0.1 * e3);
        CHECK (r.thdPercentPerHarmonic[3] < 0.1 * e3);
        CHECK_NEAR (r.thdPercent, std::sqrt (e2 * e2 + e3 * e3), 0.3 * e2);
    }
    // linear part: gain of the fundamental
    float pk = 0; for (float v : r.ir) pk = std::max (pk, std::abs (v));
    const auto lin = deconvolveSweep (makeSweep (s), s);
    float pkLin = 0; for (float v : lin.ir) pkLin = std::max (pkLin, std::abs (v));
    CHECK_NEAR (pk / pkLin, fund / A, 0.002);
    // full-range sweep (harmonics alias above 8 kHz): the estimate must still be in the right region
    SweepSpec f = testSpec(); f.levelDb = s.levelDb;
    auto y = makeSweep (f);
    for (auto& v : y) v = (float) (v + a2 * v * v + a3 * v * v * v);
    const auto rf = deconvolveSweep (y, f);
    CHECK (rf.thdPercentPerHarmonic.size() == 4 && rf.thdPercentPerHarmonic[0] > e2 / 1.5 && rf.thdPercentPerHarmonic[0] < e2 * 1.5);
}

TEST (capture_averaging_snr)
{
    SweepSpec s; s.seconds = 0.5; s.tailSeconds = 0.25;
    const auto clean = makeSweep (s);
    const int takesN = 16;
    Rng rng (3);
    std::vector<std::vector<float>> takes;
    for (int t = 0; t < takesN; ++t)
    {
        auto x = clean;
        for (auto& v : x) v += (float) (0.1 * rng.gaussian());
        takes.push_back (std::move (x));
    }
    auto noiseDb = [&] (const std::vector<float>& x)
    {
        double e = 0; for (size_t i = 0; i < x.size(); ++i) e += ((double) x[i] - clean[i]) * ((double) x[i] - clean[i]);
        return 10.0 * std::log10 (e / x.size());
    };
    const double single = noiseDb (takes[0]);
    // rejected takes: wrong length, NaN, empty
    takes.insert (takes.begin() + 3, std::vector<float> (clean.size() + 7, 100.0f));
    auto bad = clean; bad[10] = std::numeric_limits<float>::quiet_NaN();
    takes.push_back (bad);
    takes.push_back ({});
    const auto avg = averageSweeps (takes);
    CHECK (avg.size() == clean.size());
    if (avg.size() == clean.size())
        CHECK_NEAR (single - noiseDb (avg), 10.0 * std::log10 ((double) takesN), 0.5);
    CHECK (averageSweeps ({}).empty());
    CHECK (averageSweeps ({ {}, {} }).empty());
    CHECK (averageSweeps ({ bad }).empty());
}

TEST (capture_latency)
{
    SweepSpec s; s.seconds = 1.0; s.tailSeconds = 0.5;
    const auto x = makeSweep (s);
    Rng rng (8);
    for (int d : { 0, 1, 37, 1000, 4801, 20000 })
    {
        auto y = delayed (x, d);
        for (auto& v : y) v = (float) (0.3 * v + 0.001 * rng.gaussian());
        CHECK (estimateLatency (y, s) == d);
    }
    CHECK (estimateLatency ({}, s) == 0);
}

TEST (capture_remove_noise_floor)
{
    const double sr = 48000, T = 1.0;
    const int n = (int) (2.5 * sr);
    AudioBuffer ir (2, n, sr);
    for (int c = 0; c < 2; ++c)
    {
        Rng rng (100 + (uint64_t) c), rn (200 + (uint64_t) c);
        for (int i = 0; i < n; ++i)
            ir.ch[(size_t) c][(size_t) i] = (float) (0.2 * (rng.gaussian() * std::exp (-6.907755 * i / sr / T) + dbToGain (-55.0) * rn.gaussian()));
    }
    const auto before = analyseIr (ir, -1);
    CHECK_NEAR (before.broadband.snrDb, 55.0, 4.0);
    const AudioBuffer out = removeNoiseFloor (ir, -100.0, 5);
    CHECK (out.numChannels() == 2);
    CHECK (out.sampleRate == sr);
    // decays to -100 dB re peak: at least -100 dB of the -60 dB/s decay (peak is ~12 dB above the RMS)
    CHECK (out.seconds() > 1.3 && out.seconds() < 2.3);
    const auto after = analyseIr (out, -1);
    CHECK (after.broadband.valid);
    CHECK_NEAR (after.broadband.t30, T, 0.05 * T);
    CHECK_NEAR (after.broadband.t20, T, 0.05 * T);
    std::printf ("  cleaned: snr %.1f dB, T30 %.3f\n", after.broadband.snrDb, after.broadband.t30);
    CHECK (after.broadband.snrDb > 70.0);
    for (int b = 1; b < kNumBands; ++b)
    {
        if (std::abs (after.octave[(size_t) b].t30 - T) >= 0.08 * T) std::printf ("  band %g: T30 %g\n", after.octave[(size_t) b].centreHz, after.octave[(size_t) b].t30);
        CHECK_NEAR (after.octave[(size_t) b].t30, T, 0.08 * T);
    }
    // level follows the -60 dB/s line monotonically down to -90 dB (100 ms blocks)
    const int bl = (int) (0.1 * sr);
    double prev = 1e9; bool mono = true; double worst = 0;
    for (int k = 0; (k + 1) * bl <= out.numSamples(); ++k)
    {
        double e = 0;
        for (int c = 0; c < 2; ++c) for (int i = k * bl; i < (k + 1) * bl; ++i) e += (double) out.ch[(size_t) c][(size_t) i] * out.ch[(size_t) c][(size_t) i];
        const double t = (k + 0.5) * 0.1;
        const double lev = 10.0 * std::log10 (e / (2.0 * bl) + 1e-300) - 20.0 * std::log10 (0.2);
        const double expect = -60.0 * t / T + 10.0 * std::log10 (std::sinh (0.69078) / 0.69078);   // block average of an exponential
        if (expect < -90.0) break;
        worst = std::max (worst, std::abs (lev - expect));
        mono = mono && lev < prev; prev = lev;
    }
    std::printf ("  cleaned decay: max deviation from the ideal line down to -90 dB = %.2f dB\n", worst);
    CHECK (mono);
    CHECK (worst < 3.0);
    // the early part is untouched, the synthetic tails of the two channels are decorrelated
    double diff = 0;
    for (int i = 0; i < (int) (0.4 * sr); ++i) diff = std::max (diff, (double) std::abs (out.ch[0][(size_t) i] - ir.ch[0][(size_t) i]));
    CHECK (diff < 1.0e-5);
    double xy = 0, xx = 0, yy = 0;
    for (int i = (int) (1.2 * sr); i < out.numSamples(); ++i) { const double a = out.ch[0][(size_t) i], b = out.ch[1][(size_t) i]; xy += a * b; xx += a * a; yy += b * b; }
    CHECK (std::abs (xy) / std::sqrt (xx * yy) < 0.1);
    // deterministic for a given seed, different for another one
    const AudioBuffer again = removeNoiseFloor (ir, -100.0, 5), other = removeNoiseFloor (ir, -100.0, 6);
    CHECK (again.ch == out.ch);
    CHECK (other.ch != out.ch);
    // clean IR ending in digital silence: nothing to do
    AudioBuffer clean (1, n, sr);
    Rng rng (1);
    for (int i = 0; i < (int) sr; ++i) clean.ch[0][(size_t) i] = (float) (0.2 * rng.gaussian() * std::exp (-6.907755 * i / sr / 0.25));
    const AudioBuffer same = removeNoiseFloor (clean);
    CHECK (same.numSamples() == n);
    double d2 = 0; for (int i = 0; i < n; ++i) d2 = std::max (d2, (double) std::abs (same.ch[0][(size_t) i] - clean.ch[0][(size_t) i]));
    CHECK (d2 < 1.0e-5);
}

TEST (capture_calibration_parser)
{
    // miniDSP UMIK-1
    const auto umik = parseCalibration ("\"Sens Factor =-1.378dB, SERNO: 7001234\"\n10.054\t-4.3956\n10.179\t-4.2613\n1000.0\t0.0\n20016.816\t1.2\n");
    CHECK (umik.valid());
    CHECK (umik.hz.size() == 4);
    CHECK_NEAR (umik.sensitivityDb, -1.378, 1e-9);
    CHECK_NEAR (umik.dbAt (10.054), -4.3956, 1e-9);
    CHECK_NEAR (umik.dbAt (5.0), -4.3956, 1e-9);            // flat extrapolation
    CHECK_NEAR (umik.dbAt (30000.0), 1.2, 1e-9);
    CHECK_NEAR (umik.dbAt (std::sqrt (10.179 * 1000.0)), 0.5 * -4.2613, 1e-6);   // log-frequency interpolation
    // REW export (comments, phase column, CRLF)
    const auto rew = parseCalibration ("* Measurement data measured by REW V5.20\r\n* Freq(Hz) SPL(dB) Phase(degrees)\r\n20.000 -1.50 12.0\r\n100.000 0.25 3.0\r\n20000.000 -3.00 -45.0\r\n");
    CHECK (rew.valid() && rew.hz.size() == 3);
    CHECK_NEAR (rew.db[1], 0.25, 1e-12);
    // Dayton / Behringer style: header lines, comma or semicolon separated, exponent notation, unsorted, duplicates
    const auto csv = parseCalibration ("*1000Hz\t-39.2\nFreq,dB\n# comment\n; another\n2.0e3,+1.5\n20,-2\n20,-9\n500;0.5;10\n\n   \n1e4 , -1\n");
    CHECK (csv.valid() && csv.hz.size() == 4);
    CHECK_NEAR (csv.hz[0], 20.0, 1e-12); CHECK_NEAR (csv.db[0], -2.0, 1e-12);
    CHECK_NEAR (csv.hz[2], 2000.0, 1e-9); CHECK_NEAR (csv.db[2], 1.5, 1e-12);
    CHECK_NEAR (csv.db[3], -1.0, 1e-12);
    // decimal comma
    const auto de = parseCalibration ("20,5\t-1,25\n1000,0\t0,5\n");
    CHECK (de.valid());
    CHECK_NEAR (de.hz[0], 20.5, 1e-12); CHECK_NEAR (de.db[0], -1.25, 1e-12); CHECK_NEAR (de.db[1], 0.5, 1e-12);
    // garbage
    CHECK (! parseCalibration ("").valid());
    CHECK (! parseCalibration ("hello world\n\n\n").valid());
    CHECK (! parseCalibration ("1000 0\n").valid());                            // a single point is no curve
    CHECK (! parseCalibration ("-5 1\n0 2\nnan 3\ninf 4\n1e999 5\n10 nan\n").valid());
    CHECK (parseCalibration ("20 1e999\n30 -1e999\n40 0\n50 1").hz.size() == 2);
    std::string big;
    for (int i = 0; i < 100000; ++i) big += std::to_string (10 + i) + " 0.5\n";
    const auto capped = parseCalibration (big);
    CHECK (capped.valid() && capped.hz.size() == 65536);
    Rng rng (4);
    for (int round = 0; round < 200; ++round)
    {
        std::string junk ((size_t) (rng.uniform() * 3000), '\0');
        const char alphabet[] = "0123456789+-.eE,;\t \n\r*#\"xyz\0\xff";
        for (auto& ch : junk) ch = round % 2 ? (char) (rng.next() & 0xff) : alphabet[rng.next() % (sizeof alphabet)];
        const auto c = parseCalibration (junk);
        CHECK (c.hz.size() == c.db.size());
        CHECK (c.hz.size() < 2 || c.valid());
        CHECK (std::isfinite (c.dbAt (1000.0)));
    }
    CalibrationCurve manual;
    CHECK (! manual.valid());
    CHECK (manual.dbAt (100.0) == 0.0);
    manual.hz = { 100, 50 }; manual.db = { 0, 1 };
    CHECK (! manual.valid());
    manual.hz = { 50, 100 }; manual.db = { 0 };
    CHECK (! manual.valid());
    CHECK (std::isfinite (manual.dbAt (70.0)));
    CHECK (std::isfinite (umik.dbAt (std::numeric_limits<double>::quiet_NaN())));
}

TEST (capture_apply_calibration)
{
    const double sr = 48000;
    const int n = 4096;
    Biquad pk = Biquad::peak (sr, 1000.0, 1.0, 6.0), sh = Biquad::highShelf (sr, 6000.0, -4.0);
    CalibrationCurve cal;
    for (int i = 0; i <= 400; ++i)
    {
        const double f = 10.0 * std::pow (2400.0, i / 400.0);
        cal.hz.push_back (f);
        cal.db.push_back (gainToDb (pk.magnitude (f, sr) * sh.magnitude (f, sr)));
    }
    CHECK (cal.valid());
    auto coloured = [&]
    {
        AudioBuffer b (2, n, sr);
        Biquad a = pk, c = sh; a.reset(); c.reset();
        for (int i = 0; i < n; ++i) b.ch[0][(size_t) i] = (float) c.process (a.process (i == 0 ? 1.0 : 0.0));
        b.ch[1] = b.ch[0];
        return b;
    };
    auto maxDevDb = [&] (const std::vector<float>& x)
    {
        const int N = 8192;
        FFTd fft (N);
        std::vector<double> buf ((size_t) N, 0.0);
        for (int i = 0; i < n; ++i) buf[(size_t) i] = x[(size_t) i];
        std::vector<std::complex<double>> s ((size_t) N / 2 + 1);
        fft.forwardReal (buf.data(), s.data());
        double worst = 0;
        for (int k = (int) (30.0 * N / sr) + 1; k < (int) (20000.0 * N / sr); ++k) worst = std::max (worst, std::abs (gainToDb (std::abs (s[(size_t) k]))));
        return worst;
    };
    AudioBuffer ir = coloured();
    CHECK (maxDevDb (ir.ch[0]) > 5.5);
    // minimum phase: the (minimum-phase) coloration is undone completely -> unit impulse
    applyCalibration (ir, cal, true);
    CHECK (maxDevDb (ir.ch[0]) < 0.05);
    CHECK_NEAR (ir.ch[0][0], 1.0, 0.01);
    float rest = 0; for (int i = 1; i < n; ++i) rest = std::max (rest, std::abs (ir.ch[0][(size_t) i]));
    CHECK (rest < 0.01f);
    CHECK (ir.ch[1] == ir.ch[0]);
    // zero phase: magnitude flat as well
    // (the correction is symmetric in time, so the IR needs some pre-delay to keep its pre-ringing)
    AudioBuffer zp = coloured();
    for (auto& c : zp.ch) { c.insert (c.begin(), 1024, 0.0f); c.resize ((size_t) n); }
    applyCalibration (zp, cal, false);
    CHECK (maxDevDb (zp.ch[0]) < 0.05);
    // boost limit: a 40 dB hole in the calibration is only filled up to maxBoostDb
    CalibrationCurve hole; hole.hz = { 20, 500, 1000, 2000, 20000 }; hole.db = { 0, 0, -40, 0, 0 };
    AudioBuffer imp (1, n, sr); imp.ch[0][100] = 1.0f;
    applyCalibration (imp, hole, false, 12.0);
    {
        double re = 0, im = 0;
        for (int i = 0; i < n; ++i) { re += imp.ch[0][(size_t) i] * std::cos (kTwoPi * 1000.0 * i / sr); im += imp.ch[0][(size_t) i] * std::sin (kTwoPi * 1000.0 * i / sr); }
        CHECK_NEAR (gainToDb (std::sqrt (re * re + im * im)), 12.0, 0.3);
    }
    // invalid input leaves the IR alone
    AudioBuffer keep = coloured(); const auto ref = keep.ch;
    applyCalibration (keep, CalibrationCurve {});
    CHECK (keep.ch == ref);
    keep.sampleRate = std::numeric_limits<double>::quiet_NaN();
    applyCalibration (keep, cal);
    CHECK (keep.ch == ref);
    AudioBuffer none; applyCalibration (none, cal);
    AudioBuffer nanIr (1, 100, sr); nanIr.ch[0][5] = std::numeric_limits<float>::quiet_NaN();
    applyCalibration (nanIr, cal, true, std::numeric_limits<double>::infinity());
    for (float v : nanIr.ch[0]) CHECK (std::isfinite (v));
}

TEST (capture_level_and_garbage)
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::vector<float> x (1000, 0.0f);
    CHECK (checkLevel (x.data(), 1000).tooQuiet);
    CHECK (checkLevel (nullptr, 0).tooQuiet);
    x[10] = 0.5f;
    auto l = checkLevel (x.data(), 1000);
    CHECK_NEAR (l.peakDb, -6.0206, 1e-3);
    CHECK_NEAR (l.rmsDb, -6.0206 - 30.0, 1e-3);
    CHECK (! l.clipped && ! l.tooQuiet);
    x[11] = -1.0f; CHECK (checkLevel (x.data(), 1000).clipped);
    x[11] = nan;   CHECK (checkLevel (x.data(), 1000).clipped);
    x[11] = 0.005f; x[10] = 0.0f; CHECK (checkLevel (x.data(), 1000).tooQuiet);

    // hostile sweep specs are sanitised
    SweepSpec bad;
    bad.sampleRate = nan; bad.startHz = -5; bad.endHz = 1e12; bad.seconds = 1e9; bad.fadeInSeconds = nan; bad.fadeOutSeconds = -1;
    bad.levelDb = 400; bad.tailSeconds = -3;
    bad.seconds = 0.2;
    const auto sw = makeSweep (bad);
    CHECK (! sw.empty() && sw.size() < 48000u * 40u);
    float pk = 0; for (float v : sw) { CHECK (std::isfinite (v)); pk = std::max (pk, std::abs (v)); }
    CHECK (pk <= 1.0f);
    SweepSpec tiny; tiny.seconds = 0; tiny.startHz = 30000; tiny.endHz = 1; tiny.sampleRate = 1; tiny.tailSeconds = nan;
    CHECK (! makeSweep (tiny).empty());

    // deconvolution of nonsense
    SweepSpec s; s.seconds = 0.25; s.tailSeconds = 0.1;
    auto r = deconvolveSweep ({}, s);
    CHECK (r.ir.empty() && ! r.warning.empty());
    r = deconvolveSweep (std::vector<float> (10, nan), s);
    CHECK (r.clipped);
    for (float v : r.ir) CHECK (std::isfinite (v));
    r = deconvolveSweep (std::vector<float> (30000, 0.0f), s);
    CHECK (r.tooQuiet && ! r.warning.empty());
    DeconvolveOptions o; o.harmonics = 1000000; o.irSeconds = nan; o.regularisationDb = nan;
    auto loud = makeSweep (s); for (auto& v : loud) v *= 3.0f;
    r = deconvolveSweep (loud, s, o);
    CHECK (r.clipped);
    CHECK (r.harmonicIrs.size() <= 15);
    o.irSeconds = 1e9; o.harmonics = -4;
    r = deconvolveSweep (loud, tiny, o);
    for (float v : r.ir) CHECK (std::isfinite (v));
    CHECK (estimateLatency (std::vector<float> (5, nan), bad) >= 0);

    // noise-floor removal of nonsense
    AudioBuffer e;
    CHECK (removeNoiseFloor (e).numChannels() == 0);
    AudioBuffer g (2, 5000, 48000);
    for (auto& v : g.ch[0]) v = nan;
    g.ch[1].resize (17, 1.0f);
    g.sampleRate = nan;
    for (double ext : { -100.0, 0.0, 1e9, (double) nan })
    {
        const auto out = removeNoiseFloor (g, ext, 0);
        CHECK (out.numChannels() == 2);
        for (const auto& c : out.ch) for (float v : c) CHECK (std::isfinite (v));
    }
    AudioBuffer steady (1, 48000, 48000);                                       // stationary noise only
    Rng rng (2);
    for (auto& v : steady.ch[0]) v = (float) (0.1 * rng.gaussian());
    const auto so = removeNoiseFloor (steady);
    for (float v : so.ch[0]) CHECK (std::isfinite (v));
}
