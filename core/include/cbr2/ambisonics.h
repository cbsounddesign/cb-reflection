// Ambisonics helpers: real spherical harmonics up to order 3 (ACN channel order, N3D normalisation
// internally; AmbiX files use SN3D), direction sets.
#pragma once
#include "common.h"

namespace cbr2 {

inline constexpr int kMaxAmbiOrder = 3;
inline constexpr int kMaxAmbiChannels = 16;
inline int ambiChannels (int order) { return (order + 1) * (order + 1); }

/// Evaluate real SH (ACN/N3D) for a unit direction in the listener frame (x front, y left, z up).
void sphericalHarmonicsN3D (const Vec3& u, int order, double* out);
/// N3D -> SN3D gain for an ACN channel index.
double n3dToSn3d (int acn);
/// Nearly uniform directions on the sphere (spherical Fibonacci lattice).
std::vector<Vec3> fibonacciSphere (int count);
/// max-rE weights per order for a given decoding order.
std::array<double, kMaxAmbiOrder + 1> maxReWeights (int order);

struct ListenerFrame
{
    Vec3 front { 0, 1, 0 }, left { -1, 0, 0 }, up { 0, 0, 1 };
    /// yaw: clockwise seen from above, 0 = facing +y (room "front"); pitch: up positive. Degrees.
    static ListenerFrame fromAngles (double yawDeg, double pitchDeg);
    Vec3 toLocal (const Vec3& world) const { return { world.dot (front), world.dot (left), world.dot (up) }; }
    Vec3 toWorld (const Vec3& local) const { return front * local.x + left * local.y + up * local.z; }
};

} // namespace cbr2
