// Measurement: exponential sine sweep, deconvolution with harmonic separation (THD), averaging,
// latency calibration, noise-floor removal (Lundeby), microphone / loudspeaker calibration.
#pragma once
#include "common.h"

namespace cbr2 {

struct SweepSpec
{
    double sampleRate = 48000;
    double startHz = 20;
    double endHz = 20000;
    double seconds = 6;             // sweep duration (0.05 .. 60)
    double fadeInSeconds = 0.05;
    double fadeOutSeconds = 0.02;
    double levelDb = -6;            // peak level in dBFS
    double tailSeconds = 4;         // silence recorded after the sweep (= default IR length)
};

/// Exponential sine sweep (Farina), phase-continuous, followed by tailSeconds of silence - i.e.
/// the complete playback buffer of one take: round(seconds*sr) + round(tailSeconds*sr) samples.
/// The sweep rate is trimmed by < 0.1 % so that the sweep ends on a zero crossing.
/// All fields are sanitised (out-of-range / NaN values fall back to the defaults).
std::vector<float> makeSweep (const SweepSpec&);

struct DeconvolveOptions
{
    double irSeconds = 0;           // 0 = tailSeconds
    int harmonics = 5;              // highest harmonic to extract (2..harmonics); < 2 = none
    double regularisationDb = -60;  // out-of-band regularisation re max |X|^2 (in-band: none)
    bool bandlimit = true;          // zero the response outside the sweep range (smooth edges)
};

struct DeconvolveResult
{
    std::vector<float> ir;                              // linear IR, ir[0] = time 0 of the recording
    std::vector<std::vector<float>> harmonicIrs;        // [0] = 2nd harmonic, [1] = 3rd, ...
    std::vector<double> thdPercentPerHarmonic;          // same indexing; includes noise in the window
    double thdPercent = 0;                              // root sum of squares of the above
    double peakToNoiseDb = 0;                           // IR peak re RMS of the last 10 % of the IR
    int latencySamples = 0;                             // position of the IR peak
    bool clipped = false;
    bool tooQuiet = false;
    std::string warning;                                // empty = fine
};

/// Regularised frequency-domain deconvolution with the amplitude-compensated inverse of the sweep:
/// a unit-gain loopback yields a (band-limited) unit impulse. The k-th harmonic distortion product
/// appears T*ln(k)/ln(f2/f1) before the linear IR and is cut out separately.
DeconvolveResult deconvolveSweep (const std::vector<float>& recorded, const SweepSpec&, const DeconvolveOptions& = {});

/// Time-synchronous average. Takes whose length differs from the most common length, empty takes
/// and takes containing NaN/Inf are rejected. Empty result when nothing is usable.
std::vector<float> averageSweeps (const std::vector<std::vector<float>>& recordings);

/// Round-trip latency in samples from a loopback recording of the sweep (0 when not measurable).
int estimateLatency (const std::vector<float>& loopbackRecording, const SweepSpec&);

/// Noise-floor removal: per octave band the truncation point is detected (Lundeby) and the noisy
/// tail is replaced by band-limited Gaussian noise that follows the extrapolated late decay of that
/// band, with an equal-power crossfade. The result ends where every band has decayed to extendToDb
/// re the peak (it can be longer or shorter than the input, at most kMaxIrSeconds). Bands without a
/// noise floor are left untouched. Each channel gets its own noise sequence derived from `seed`
/// (same seed = same result, channels stay decorrelated).
AudioBuffer removeNoiseFloor (const AudioBuffer& ir, double extendToDb = -100.0, uint64_t seed = 1);

/// Frequency response of a microphone or loudspeaker.
struct CalibrationCurve
{
    std::vector<double> hz, db;     // strictly increasing frequencies
    double sensitivityDb = 0;       // "Sens Factor" header, if present (informational)
    bool valid() const;             // >= 2 points, finite, strictly increasing positive frequencies
    double dbAt (double hz) const;  // log-frequency interpolation, flat extrapolation
};

/// Parses "freqHz dB [phaseDeg]" lines with arbitrary separators (space, tab, comma, semicolon),
/// decimal point or decimal comma, comment lines (* # ; ") and header lines (miniDSP UMIK, Dayton,
/// Behringer, REW). Untrusted input: at most 65536 points, never throws.
CalibrationCurve parseCalibration (const std::string& text);

/// Divide the IR's spectrum by the calibration magnitude (minimum-phase or zero-phase), limited to
/// +-maxBoostDb. Outside the calibrated frequency range the correction fades to 0 dB within an octave.
void applyCalibration (AudioBuffer& ir, const CalibrationCurve&, bool minimumPhase = true, double maxBoostDb = 20.0);

/// Level check for the guided workflow.
struct LevelReport { double peakDb = -200, rmsDb = -200; bool clipped = false, tooQuiet = false; };
LevelReport checkLevel (const float* x, int n);    // clipped: |x| >= 0.999 or NaN/Inf; tooQuiet: peak < -40 dBFS

} // namespace cbr2
