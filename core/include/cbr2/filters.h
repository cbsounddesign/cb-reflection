// Shared filter building blocks: octave-band layout, perfect-reconstruction band splitter, biquads.
#pragma once
#include "common.h"

namespace cbr2 {

inline constexpr int kNumBands = 9;
/// Octave-band centre frequencies used throughout the engine (materials, air, directivity, decay).
inline constexpr std::array<double, kNumBands> kBandHz { 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
using BandArray = std::array<double, kNumBands>;

/// Smooth partition of unity over log-frequency: raised-cosine crossovers between neighbouring
/// octave centres, flat below the first / above the last centre. Sum over bands == 1 for any f.
void bandWeights (double freqHz, double* weightsOut /* kNumBands */);
/// Interpolate a per-band value (linear in the given domain) at an arbitrary frequency.
double interpolateBands (const BandArray& values, double freqHz);

/// Zero-phase, perfectly reconstructing split of a signal into the kNumBands octave bands
/// (sum of the returned bands == input, sample for sample, up to float rounding).
std::vector<std::vector<float>> splitOctaveBands (const float* x, int numSamples, double sampleRate);

/// Apply a zero-phase gain curve given per octave band (linear gains) to a signal, in place.
void applyBandGains (float* x, int numSamples, double sampleRate, const BandArray& linearGains);

/// RBJ cookbook biquad, transposed direct form II, double precision state.
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void reset() { z1 = z2 = 0; }
    inline double process (double x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void processBlock (float* x, int n) { for (int i = 0; i < n; ++i) x[i] = (float) process (x[i]); }
    /// |H(f)|
    double magnitude (double freqHz, double sampleRate) const;

    static Biquad lowpass   (double sr, double hz, double q = 0.7071);
    static Biquad highpass  (double sr, double hz, double q = 0.7071);
    static Biquad bandpass  (double sr, double hz, double q);            // constant 0 dB peak gain
    static Biquad peak      (double sr, double hz, double q, double gainDb);
    static Biquad lowShelf  (double sr, double hz, double gainDb, double slope = 1.0);
    static Biquad highShelf (double sr, double hz, double gainDb, double slope = 1.0);
    static Biquad allpass   (double sr, double hz, double q);
};

} // namespace cbr2
