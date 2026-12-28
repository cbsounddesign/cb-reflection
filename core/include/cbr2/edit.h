// Non-destructive editing of impulse responses: an ordered chain of edit operations that is applied
// to an (immutable) source IR, plus IR segmentation, loudness and display helpers.
//
// All inputs are untrusted: every parameter is clamped (NaN/Inf fall back to a neutral value), buffers
// are limited to kMaxChannels channels and kMaxIrSeconds per channel, non-finite samples become 0.
// Everything is deterministic.
#pragma once
#include "common.h"
#include "filters.h"

namespace cbr2 {

struct EnvelopePoint { double t = 0; double gainDb = 0; };          // t in seconds from IR start

struct EqBand
{
    enum Type { Peak, LowShelf, HighShelf, LowCut, HighCut } type = Peak;
    double hz = 1000, gainDb = 0, q = 0.7;   // hz 10..0.49*sr, gainDb +-36 (ignored by the cuts), q 0.1..20
    bool enabled = true;                     // shelves: q <= 0.707 maps to the shelf slope (0.707 = steepest monotonic)
};                                           // cuts: 12 dB/oct, q = resonance (0.707 = Butterworth)

struct EditOp
{
    /// Parameter slots per kind (everything not listed is ignored). Times are seconds unless noted.
    enum Kind
    {
        Trim,            ///< a = start [s], b = end [s] (b <= 0: keep to the end). The cut starts up to 0.5 ms *before*
                         ///< `a` with a raised-cosine fade-in (so the sample at `a` is untouched); a cut end gets a 2 ms
                         ///< fade-out. Never produces an empty buffer (at least 1 sample remains).
        Fade,            ///< a = fade-in length [s], b = fade-out length [s], c = curve -1..1 (0 = raised cosine,
                         ///< > 0 = later/steeper "exponential" rise, < 0 = faster "logarithmic" rise).
        Envelope,        ///< `envelope` = gain points (t [s], gainDb -120..+24; <= -120 dB is silence). Points are
                         ///< sorted by t; gain is interpolated in dB with a smooth (cosine) segment between
                         ///< neighbouring points and held constant before the first / after the last point.
        Darken,          ///< a = amount 0..1, b = start [s]. Progressive, zero-phase (STFT) high-frequency damping of
                         ///< the tail like air absorption: attenuation(f, t) = 160 dB/s * a^2 * (f/10 kHz)^1.5 *
                         ///< (t - b). Nothing before `b` is changed.
        Reverse,         ///< Time-reverses the IR and applies a 5 ms (max 10 % of the length) fade-in.
        PreDelay,        ///< a = milliseconds (0..1000) of silence inserted just before the onset.
        RemovePreDelay,  ///< Onset detection (first sample within 20 dB of the peak); removes everything before the
                         ///< onset except a = keepMs (0..1000) of lead-in (same fade rule as Trim).
        DecayScale,      ///< a = factor 0.05..20: multiplies the decay time (T60) of the whole IR. The decay time is
                         ///< estimated, then exp(k (t - onset)) is applied after the onset. When lengthening, the
                         ///< gain stops growing at the estimated noise-floor knee (and at +80 dB).
        BandDecay,       ///< `bands` = T60 factor per octave band (0.05..20, 1 = unchanged); DecayScale per octave band
                         ///< on the perfect-reconstruction band split. Bands with factor 1 are bit-transparent.
        Balance,         ///< a = direct dB, b = early dB, c = late dB (each -120..+24, <= -120 = mute), on segmentIr().
        Eq,              ///< `eq` = up to 32 bands, minimum-phase biquad cascade (see eqResponseDb).
        Gate,            ///< a = threshold dB re. the peak of the 10 ms RMS envelope (-80..0), b = hold ms (0..5000),
                         ///< c = release ms (1..5000). Classic gated reverb: once the envelope falls below the
                         ///< threshold the IR is held for b, faded out over c and silent afterwards.
        Tighten,         ///< a = amount 0..1: decay time * (1 - 0.6 a) and late reverb -4 a dB.
        Swell,           ///< a = amount 0..1, b = swell time [s] (<= 0: 30 % of the IR length). Reversed-attack
                         ///< envelope: gain rises quadratically from (1 - a) at the onset to 1 at onset + b.
        LessEarly,       ///< a = amount 0..1: early reflections (segmentIr) attenuated by 36 a dB (a = 1: removed).
                         ///< Direct sound and late reverb are untouched.
        Normalize,       ///< b < 0.5: peak mode, a = target peak in dBFS (-120..+24).
                         ///< b >= 0.5: energy mode, a = target of 10 log10 (total energy / channels) in dB.
        StereoWidth,     ///< a = width 0..2 (1 = unchanged, 0 = mono) as M/S on 2-channel IRs. 4-channel true stereo
                         ///< (L>L, L>R, R>L, R>R) is processed per input pair (0,1) and (2,3). Other layouts: no-op.
        NoiseFloorTail   ///< reserved (implemented by the capture module); no-op here.
    } kind = Trim;
    bool enabled = true;
    double a = 0, b = 0, c = 0, d = 0;
    BandArray bands { 1, 1, 1, 1, 1, 1, 1, 1, 1 };   // BandDecay
    std::vector<EnvelopePoint> envelope;             // Envelope (max 4096 points)
    std::vector<EqBand> eq;                          // Eq (max 32 bands)
};

struct EditChain
{
    std::vector<EditOp> ops;       // applied in order; at most 256 are used
    bool keepLoudness = false;     // after the chain: scale so that irLoudnessDb() equals that of the source
};

/// Applies the chain to a copy of the source (the source is never modified).
AudioBuffer applyEdits (const AudioBuffer& source, const EditChain& chain);

/// Magnitude response in dB of the Eq cascade at the given frequencies (for the UI curve).
std::vector<double> eqResponseDb (const std::vector<EqBand>& bands, double sampleRate, const std::vector<double>& hz);

/// Segmentation of any IR (also measured ones) into direct sound / early reflections / late reverb.
/// direct = everything up to onset + 2.5 ms (1 ms crossfade), early ends at the estimated mixing time
/// (normalised echo density after Abel & Huang 2006 reaching 0.9, clamped to 20..200 ms after the onset;
/// crossfade 5..20 ms), late = the rest. The crossfades are amplitude-complementary raised cosines, so
/// direct + early + late == input (to float rounding). All three have the layout of the input.
struct IrSegments { AudioBuffer direct, early, late; int onsetSample = 0; int mixingSample = 0; };
IrSegments segmentIr (const AudioBuffer& ir);

/// Loudness of an IR used as a reverb: 10 log10 of the K-weighted (ITU-R BS.1770 style shelf + high-pass)
/// energy summed over all channels. -200 for silence. Used by keepLoudness and loudness-matched A/B.
double irLoudnessDb (const AudioBuffer& ir);

/// Log-frequency spectrogram for the UI, row-major [freqBin][timeBin] (index = f * timeBins + t, freqBin 0 =
/// minHz), in dB relative to the strongest cell, limited to [floorDb, 0]. channel < 0 = mean of all channels.
/// timeBins is clamped to 1..4096, freqBins to 1..1024.
std::vector<float> irSpectrogramDb (const AudioBuffer& ir, int channel, int timeBins, int freqBins,
                                    double minHz, double maxHz, double floorDb);

/// Peak envelope in dBFS (>= -144) of `points` (1..65536) equal time slices, for the waveform display.
/// channel < 0 = maximum over all channels.
std::vector<float> irEnvelopeDb (const AudioBuffer& ir, int channel, int points);

} // namespace cbr2
