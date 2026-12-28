// The room engine.
//
//   simulateRoom()  geometry + materials + source + listener position  ->  RoomResponse
//                   (receiver independent: specular paths, stochastic energy histograms, room modes)
//   renderRoom()    RoomResponse + Receiver (mics / Ambisonics / binaural) -> impulse responses
//
// Three complementary models are combined:
//   * image sources (exact specular paths, per-band wall filters, exact air absorption, source directivity)
//     for everything that arrives before the cross-over window,
//   * stochastic ray tracing with diffuse rain for scattered sound and for the late field (per band,
//     with direction-of-arrival statistics), realised as shaped noise,
//   * room modes (damped resonances) below the Schroeder frequency.
#pragma once
#include "acoustics.h"
#include "receiver.h"
#include <atomic>

namespace cbr2 {

struct DirectivityInfo { std::string id, name; };
const std::vector<DirectivityInfo>& directivityList();
/// Amplitude gain of a source directivity for the angle between its axis and the radiation direction.
double directivityGain (const std::string& id, double cosTheta, int band);

struct SourceSpec
{
    Vec3 position { 2.5, 4.5, 1.5 };
    double yawDeg = 180.0, pitchDeg = 0.0;     // same convention as the listener: 0 = facing +y
    std::string directivity = "omni";
};
struct ListenerSpec
{
    Vec3 position { 2.5, 1.5, 1.5 };
    double yawDeg = 0.0, pitchDeg = 0.0;
};
struct RoomSpec
{
    Vec3 size { 5.0, 6.0, 2.8 };                       // x = width, y = depth, z = height (metres)
    std::array<Material, kNumFaces> faces;             // see kNumFaces for the order
    AirConditions air;
    BandArray decayTrim { 1, 1, 1, 1, 1, 1, 1, 1, 1 }; // user T60 multiplier per band on top of the physics
    /// 0 = bare surfaces, 1 = densely furnished / occupied. Furniture, people and clutter add absorption
    /// and, above all, scattering to the floor and (less) to the walls – the difference between an
    /// empty shell and a room somebody lives in.
    double furnishing = 0.0;
    /// The surfaces as the simulation sees them (materials with furnishing applied).
    std::array<Material, kNumFaces> effectiveFaces() const;
    RoomSpec();
};

enum class Quality { Draft = 0, Normal = 1, High = 2 };
struct SimOptions
{
    Quality quality = Quality::Normal;
    uint64_t seed = 1;
    bool modes = true;
    int threads = 0;                                   // 0 = automatic
    double maxSeconds = 12.0;
    const std::atomic<bool>* cancel = nullptr;         // set to true to abandon the job
};

struct ReflectionPath
{
    double distance = 0;                 // metres travelled
    Vec3 arrivalDir {};                  // world frame, unit, pointing from the listener towards the image
    Vec3 imagePos {};
    float amplitude = 0;                 // 1/r and cross-fade weight (band independent part)
    std::array<float, kNumBands> bandLog {};   // natural-log amplitude gain per band (walls, directivity, trim)
    int order = 0;
};

struct RoomMode { double omega = 0, delta = 0, amp = 0; int nx = 0, ny = 0, nz = 0; };

struct RoomResponse
{
    RoomSpec room; SourceSpec source; Vec3 listenerPos {};
    RoomStats stats;
    double speedOfSound = 343.0;
    double directTime = 0, crossfadeStart = 0, crossfadeEnd = 0;
    std::vector<ReflectionPath> paths;                 // sorted by arrival; paths[0] is the direct sound
    double histBinSec = 0.001; int histBins = 0;
    std::vector<float> hist;                           // [band][bin] energy
    int dirBuckets = 0; double dirBinSec = 0.004; int dirBins = 0;
    std::vector<float> dirHist;                        // [bin][bucket]
    std::vector<Vec3> bucketDirs;                      // world frame
    BandArray measuredT60 {};                          // from the traced decay (after decayTrim)
    double modalCrossoverHz = 0;
    std::vector<RoomMode> modes;
    double tailSeconds = 0;
    bool cancelled = false;
};

/// Clamp everything into a valid range (positions inside the room etc.). All inputs are untrusted.
void sanitizeScene (RoomSpec&, SourceSpec&, ListenerSpec&);
std::shared_ptr<RoomResponse> simulateRoom (RoomSpec, SourceSpec, ListenerSpec, const SimOptions& = {});

struct RenderOptions
{
    double sampleRate = 48000.0;
    uint64_t seed = 1;
    double maxSeconds = 0;                             // 0 = RoomResponse::tailSeconds
    const std::atomic<bool>* cancel = nullptr;
};
struct RenderedIr
{
    AudioBuffer direct, early, late;                   // same length, same channel layout, time aligned
    double directDelaySec = 0;
    bool valid() const { return direct.numChannels() > 0 && direct.numSamples() > 0; }
};
/// yaw/pitch of the listener are applied here, so head rotation does not need a new simulation.
RenderedIr renderRoom (const RoomResponse&, const Receiver&, double listenerYawDeg, double listenerPitchDeg, const RenderOptions& = {});
AudioBuffer mixRendered (const RenderedIr&, double directGain = 1.0, double earlyGain = 1.0, double lateGain = 1.0);

} // namespace cbr2
