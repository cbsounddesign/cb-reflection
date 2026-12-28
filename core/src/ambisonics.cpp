#include "cbr2/ambisonics.h"

namespace cbr2 {

void sphericalHarmonicsN3D (const Vec3& u, int order, double* o)
{
    const double x = u.x, y = u.y, z = u.z;
    o[0] = 1.0;
    if (order < 1) return;
    const double s3 = std::sqrt (3.0);
    o[1] = s3 * y; o[2] = s3 * z; o[3] = s3 * x;
    if (order < 2) return;
    const double s15 = std::sqrt (15.0), s5 = std::sqrt (5.0);
    o[4] = s15 * x * y; o[5] = s15 * y * z; o[6] = 0.5 * s5 * (3 * z * z - 1); o[7] = s15 * x * z; o[8] = 0.5 * s15 * (x * x - y * y);
    if (order < 3) return;
    const double a = std::sqrt (35.0 / 8.0), b = std::sqrt (105.0), c = std::sqrt (21.0 / 8.0), d = 0.5 * std::sqrt (7.0);
    o[9]  = a * y * (3 * x * x - y * y);
    o[10] = b * x * y * z;
    o[11] = c * y * (5 * z * z - 1);
    o[12] = d * z * (5 * z * z - 3);
    o[13] = c * x * (5 * z * z - 1);
    o[14] = 0.5 * b * z * (x * x - y * y);
    o[15] = a * x * (x * x - 3 * y * y);
}

double n3dToSn3d (int acn)
{
    const int l = (int) std::floor (std::sqrt ((double) acn));
    return 1.0 / std::sqrt (2.0 * l + 1.0);
}

std::vector<Vec3> fibonacciSphere (int count)
{
    std::vector<Vec3> d ((size_t) std::max (1, count));
    const double ga = kPi * (3.0 - std::sqrt (5.0));
    for (size_t i = 0; i < d.size(); ++i)
    {
        const double z = 1.0 - (2.0 * i + 1.0) / d.size(), r = std::sqrt (std::max (0.0, 1 - z * z)), a = ga * i;
        d[i] = { r * std::cos (a), r * std::sin (a), z };
    }
    return d;
}

std::array<double, kMaxAmbiOrder + 1> maxReWeights (int order)
{
    std::array<double, kMaxAmbiOrder + 1> w { 1, 0, 0, 0 };
    const double x = std::cos (137.9 * kPi / 180.0 / (order + 1.51));
    const double P[4] { 1.0, x, 0.5 * (3 * x * x - 1), 0.5 * (5 * x * x * x - 3 * x) };
    for (int l = 0; l <= std::min (order, kMaxAmbiOrder); ++l) w[(size_t) l] = P[l];
    return w;
}

ListenerFrame ListenerFrame::fromAngles (double yawDeg, double pitchDeg)
{
    const double y = sanitize (yawDeg, -36000.0, 36000.0, 0.0) * kPi / 180.0, p = sanitize (pitchDeg, -90.0, 90.0, 0.0) * kPi / 180.0;
    ListenerFrame f;
    f.front = { std::sin (y) * std::cos (p), std::cos (y) * std::cos (p), std::sin (p) };
    f.left = { -std::cos (y), std::sin (y), 0.0 };
    f.up = f.front.cross (f.left);
    return f;
}

} // namespace cbr2
