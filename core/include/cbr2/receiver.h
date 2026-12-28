// Receivers: what "listens" at the listener position. Virtual microphone arrays, Ambisonics, binaural.
// The room simulation result is receiver-independent; switching the receiver only re-renders.
#pragma once
#include "filters.h"
#include "hrtf.h"
#include "ambisonics.h"
#include <mutex>

namespace cbr2 {

/// First-order capsule with frequency-dependent pattern: g(u) = a + (1 - a) * (axis . u), a per octave band
/// (1 = omni, 0.5 = cardioid, 0.37 = supercardioid, 0.25 = hypercardioid, 0 = figure-8).
struct Capsule
{
    Vec3 offset {};              // metres, listener frame (x front, y left, z up)
    Vec3 axis { 1, 0, 0 };
    BandArray pattern { 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    double gain = 1.0;
};

struct MicArray
{
    std::string id, name;
    std::vector<Capsule> capsules;
    std::vector<std::vector<float>> matrix;    // optional: outputs x capsules (e.g. M/S decoding, Decca centre)
    std::vector<std::string> channelNames;
    int numOutputs() const { return matrix.empty() ? (int) capsules.size() : (int) matrix.size(); }
};

struct MicArrayInfo { std::string id, name, description; double defaultAngleDeg, defaultSpacingM; bool hasAngle, hasSpacing; };
const std::vector<MicArrayInfo>& micArrayList();
/// angleDeg: full included angle between the capsules; spacingM: capsule distance. NaN = array default.
MicArray makeMicArray (const std::string& id, double angleDeg = std::nan (""), double spacingM = std::nan (""));

class Receiver
{
public:
    virtual ~Receiver() = default;
    virtual int numChannels() const = 0;
    virtual std::string describe() const = 0;
    /// Complex gain per channel and FFT bin (bins of an fftSize-point FFT at sampleRate) for a plane wave
    /// arriving from dirLocal, plus an extra arrival delay per channel in seconds (may be negative).
    virtual void response (const Vec3& dirLocal, double sampleRate, int fftSize, std::complex<float>* gains, double* delaySec) const = 0;
    /// Low-frequency (modal) pickup of a channel: out = omni * p(pos + offset) + fig8 . v(pos + offset)
    struct LfTap { Vec3 offset {}; double omni = 1.0; Vec3 fig8 {}; };
    virtual LfTap lfTap (int channel) const = 0;
    /// Optional output matrix applied after rendering (outputs x numChannels()).
    virtual const std::vector<std::vector<float>>* outputMatrix() const { return nullptr; }
    int numOutputs() const { auto* m = outputMatrix(); return m != nullptr && ! m->empty() ? (int) m->size() : numChannels(); }
};

std::shared_ptr<Receiver> makeMicReceiver (const MicArray&);
/// ACN channel order, N3D normalisation (convert with n3dToSn3d() for AmbiX export).
std::shared_ptr<Receiver> makeAmbisonicReceiver (int order);
std::shared_ptr<Receiver> makeBinauralReceiver (std::shared_ptr<const HrtfSet> set, bool diffuseFieldEq = true);

} // namespace cbr2
