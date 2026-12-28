// Synthetic impulse responses "by design": eight synthesis methods that all take their decay from the
// same per-octave-band T60 description, a preset list and IR morphing.
//
// All parameters are untrusted and clamped; the result never exceeds kMaxDesignChannels channels and
// kMaxIrSeconds per channel. Rendering is deterministic for a given parameter set (incl. seed).
#pragma once
#include "common.h"
#include "filters.h"

namespace cbr2 {

inline constexpr int kMaxDesignChannels = 16;

enum class DesignMethod { Fdn, Noise, Modal, Spring, Plate, TapeEcho, Chamber, Impossible };

struct DesignParams
{
    DesignMethod method = DesignMethod::Fdn;
    double sampleRate = 48000; int channels = 2; uint64_t seed = 1;
    double seconds = 0;              // length of the IR body without pre-delay; 0 = automatic from the decay
    BandArray t60 { 1.2, 1.4, 1.5, 1.5, 1.4, 1.2, 0.9, 0.6, 0.35 };  // decay time per octave band (63 Hz .. 16 kHz), 0.05..30 s
    double preDelayMs = 0;           // 0..500
    double size = 0.5;               // 0..1  (delay lengths / room volume / plate area / spring length / echo time)
    double density = 0.7;            // 0..1  (echo density build-up, number of modes)
    double diffusion = 0.7;          // 0..1  (smearing of the early part / of the echo repeats)
    double modulation = 0.1;         // 0..1  (Fdn: delay modulation depth. Other methods: unused)
    double brightness = 0.5;         // 0..1  zero-phase spectral tilt of the result, +-3 dB/octave around 1 kHz (0.5 = neutral)
    double width = 1.0;              // 0..2  0 = all channels identical, 1 = decorrelated, > 1 = anti-correlated pairs
    double character = 0.5;          // method specific, see below
    double character2 = 0.5;         // method specific, see below
};

/// Renders the impulse response. The result has mean channel energy 1 (0 dB: the reverb is as loud as the
/// dry signal for white noise), reduced if necessary so that the peak stays <= 0.9.
///
/// Fdn        16-line feedback delay network (prime delay lengths, Hadamard mixing, per-line graphic-EQ
///            absorption fitted to t60, multi-stage input diffuser, optional modulation).
/// Noise      per-band exponentially decaying Gaussian noise with a sparse-to-dense (velvet) build-up; exact T60.
/// Modal      damped room modes of a shoebox (exact low modes + statistical high modes).
///            character = room proportions (0 = compact, 1 = long), character2 = source/receiver towards a corner.
/// Spring     dispersive spring tank (stretched-allpass chirp loops below ~4.5 kHz plus a high chirp path).
///            character = chirp amount (dispersion), character2 = level of the high-frequency chirps.
/// Plate      modal model of a thin steel plate (simply supported, all modes up to 20 kHz).
///            character = thickness (0.3..1 mm), character2 = distance of the pickups from the driver.
/// TapeEcho   feedback tape echo; the first repeat is at the echo time (60..600 ms from size), t60 sets
///            the decay of the repeats. character = wow/flutter & tape band-limiting, character2 = extra heads.
/// Chamber    small hard echo chamber: image-source early pattern crossfading into a dense band-noise tail.
/// Impossible non-physical decay shapes; character selects: [0,.2) reverse swell, [.2,.4) linear (gate-like)
///            decay, [.4,.6) two-stage decay, [.6,.8) bloom (grows, then cut), [.8,1] shimmer (tail moves up by
///            octaves (character2 < 1/3), octave+fifth, or fifths (character2 > 2/3)). character2 otherwise =
///            shape amount. t60 gives the time scale per band.
AudioBuffer designIr (const DesignParams& params);

struct DesignPreset { std::string name, category, description; DesignParams params; };
/// Factory presets covering all methods (rooms, halls, plates, springs, chambers, echoes, special fx).
const std::vector<DesignPreset>& designPresets();

/// Perceptually sensible morph between two IRs: onsets are time-aligned (the common onset moves from a's
/// to b's), both are matched to the interpolated loudness (irLoudnessDb) and blended with equal power.
/// amount 0 returns a, 1 returns b (exactly). Requires equal sample rates; otherwise returns a.
/// With different channel counts the smaller layout is repeated cyclically.
AudioBuffer morphIrs (const AudioBuffer& a, const AudioBuffer& b, double amount);

} // namespace cbr2
