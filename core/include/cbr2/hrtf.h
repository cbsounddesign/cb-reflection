// HRTF data sets (from SOFA files or the analytic fallback) and the prepared model used for rendering.
#pragma once
#include "common.h"
#include <complex>
#include <memory>

namespace cbr2 {

struct HrtfSet
{
    std::string name;
    double sampleRate = 0;
    int irLength = 0;
    std::vector<Vec3> dirs;                        // unit vectors, listener frame: x front, y left, z up
    std::vector<std::vector<float>> left, right;   // one HRIR per direction
    bool valid() const { return sampleRate > 0 && irLength > 0 && ! dirs.empty() && left.size() == dirs.size() && right.size() == dirs.size(); }
};

/// Parse a SOFA (AES69, SimpleFreeFieldHRIR) file from memory. Untrusted input.
bool loadSofa (const uint8_t* data, size_t size, HrtfSet& out, std::string* error = nullptr);
bool loadSofaFile (const std::string& path, HrtfSet& out, std::string* error = nullptr);
/// Analytic rigid-sphere head (head shadow + Woodworth ITD). No pinna cues; used when no data set is available.
HrtfSet makeSphericalHeadHrtf (double sampleRate = 48000.0);
/// Compact binary container (".cbhrtf") so products can embed a set without a SOFA parser.
std::vector<uint8_t> serializeHrtf (const HrtfSet&);
bool deserializeHrtf (const uint8_t* data, size_t size, HrtfSet& out);

/// HRTF set prepared for one engine sample rate / FFT size: per direction and ear a minimum-phase
/// complex log spectrum plus a pure delay. Interpolation between measured directions happens in the
/// log-spectral domain (smooth, no comb filtering), delays are interpolated separately.
class HrtfModel
{
public:
    HrtfModel (const HrtfSet&, double sampleRate, int fftSize, bool diffuseFieldEq = true);
    int numBins() const { return bins; }
    /// out: numBins() complex gains per ear (minimum phase, no bulk delay); delays in seconds.
    void response (const Vec3& dirLocal, std::complex<float>* left, std::complex<float>* right, double& delayL, double& delayR) const;
private:
    int bins = 0;
    std::vector<Vec3> dirs;
    std::vector<std::complex<float>> logSpec;   // [dir][ear][bin]
    std::vector<double> delay;                  // [dir][ear]
};

} // namespace cbr2
