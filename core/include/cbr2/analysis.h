// Room-acoustic parameters after ISO 3382-1: onset, Lundeby truncation, Schroeder integration,
// EDT / T20 / T30, C50 / C80 / D50 / Ts, DRR - broadband, per octave and per third-octave band.
#pragma once
#include "common.h"

namespace cbr2 {

struct DecayFit { double t60 = 0; double correlation = 0; bool valid = false; };

/// One row of the result table. Times in seconds, C50/C80/DRR/SNR in dB, D50 as a fraction 0..1.
/// `valid` = the band is usable (signal present, filter fast enough, at least T20 available).
/// Individual decay times are 0 when the dynamic range does not allow them (ISO: the noise must
/// lie >= 10 dB below the lower evaluation limit, i.e. SNR >= 35 dB for T20, >= 45 dB for T30).
struct BandMetrics
{
    double centreHz = 0;
    double edt = 0, t20 = 0, t30 = 0;
    double c50 = 0, c80 = 0, d50 = 0, ts = 0;
    double drr = 0;
    double snrDb = 0;
    bool valid = false;
};

struct IrMetrics
{
    BandMetrics broadband;
    std::vector<BandMetrics> octave;        // 63 Hz .. 16 kHz, kNumBands entries
    std::vector<BandMetrics> thirdOctave;   // 50 Hz .. 20 kHz (27 entries) when requested
    double onsetSeconds = 0;
    double schroederHz = 0;                 // only with roomVolume > 0
    double criticalDistance = 0;            // metres, omnidirectional source, only with roomVolume > 0
};

struct AnalysisOptions
{
    bool thirdOctave = false;
    double roomVolume = 0;                  // m^3, optional - for Schroeder frequency & critical distance
};

/// Direct-sound onset after ISO 3382: first sample within -20 dB of the absolute peak.
/// Non-finite samples count as silence. Returns 0 for empty / silent input.
int findOnset (const float* ir, int n, double sr);

/// Lundeby et al. (1995) iterative noise-floor detection. Returns the truncation sample (crossing of
/// the late decay line and the noise level), or n when no noise floor could be determined (digital
/// silence at the end, or no usable decay). noiseLevelDbOut: 10*log10 of the mean noise power per
/// sample (-300 for silence). lateDecayDbPerSecOut: slope of the late decay (negative; 0 = unknown).
int lundebyTruncation (const float* ir, int n, double sr, double* noiseLevelDbOut = nullptr, double* lateDecayDbPerSecOut = nullptr);

/// Backward-integrated energy decay curve in dB relative to its first value; `truncation` entries.
/// With compensateTail the noise power is subtracted and the energy of the extrapolated decay
/// beyond the truncation point is added (Lundeby); otherwise it is the plain truncated integral.
std::vector<double> schroederDb (const float* ir, int n, double sr, int truncation, bool compensateTail = true);

/// channel -1 = mean energy of all channels.
IrMetrics analyseIr (const AudioBuffer& ir, int channel, const AnalysisOptions& = {});

/// Table with one row per band ("broadband", "oct", "third"), '.' decimal point regardless of locale.
std::string metricsToCsv (const IrMetrics&);

} // namespace cbr2
