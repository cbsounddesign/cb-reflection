#include "cbr2/room.h"
#include <thread>

namespace cbr2 {

// ---------------------------------------------------------------------------------------------
namespace {
struct DirModel { const char* id; const char* name; BandArray rearDb; BandArray exponent; };
const DirModel kDirModels[] {
    { "omni",        "Omnidirectional", { 0, 0, 0, 0, 0, 0, 0, 0, 0 },                 { 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
    { "cardioid",    "Cardioid",        { -40, -40, -40, -40, -40, -40, -40, -40, -40 }, { 1, 1, 1, 1, 1, 1, 1, 1, 1 } },
    { "voice",       "Human voice",     { -1, -2, -4, -5, -7, -10, -14, -18, -22 },    { 0.6, 0.7, 0.8, 0.9, 1.0, 1.2, 1.6, 2.0, 2.4 } },
    { "loudspeaker", "Loudspeaker",     { 0, -2, -6, -10, -14, -18, -22, -26, -30 },   { 0.3, 0.6, 1.0, 1.2, 1.5, 2.0, 2.5, 3.5, 5.0 } },
    { "guitar_amp",  "Guitar amplifier",{ -1, -2, -4, -6, -10, -15, -20, -25, -30 },   { 0.5, 0.6, 0.8, 1.2, 2.0, 3.0, 5.0, 7.0, 9.0 } },
    { "trumpet",     "Trumpet / brass", { 0, -1, -2, -4, -8, -12, -17, -22, -26 },     { 0.2, 0.3, 0.5, 1.0, 2.0, 3.5, 5.0, 7.0, 9.0 } },
    { "piano",       "Grand piano",     { 0, -1, -2, -3, -5, -7, -9, -11, -13 },       { 0.3, 0.4, 0.5, 0.6, 0.8, 1.0, 1.2, 1.4, 1.6 } },
};
const DirModel& dirModel (const std::string& id)
{
    for (const auto& d : kDirModels) if (id == d.id) return d;
    return kDirModels[0];
}
inline double dirGain (const DirModel& m, double cosTheta, int b)
{
    const double floor = std::pow (10.0, m.rearDb[(size_t) b] / 20.0);
    if (floor >= 0.9999) return 1.0;
    return floor + (1.0 - floor) * std::pow (clampv (0.5 * (1.0 + cosTheta), 0.0, 1.0), m.exponent[(size_t) b]);
}
inline double smooth01 (double x) { x = clampv (x, 0.0, 1.0); return x * x * (3 - 2 * x); }
}

const std::vector<DirectivityInfo>& directivityList()
{
    static const std::vector<DirectivityInfo> list = [] { std::vector<DirectivityInfo> v; for (const auto& d : kDirModels) v.push_back ({ d.id, d.name }); return v; }();
    return list;
}
double directivityGain (const std::string& id, double cosTheta, int band) { return dirGain (dirModel (id), cosTheta, clampv (band, 0, kNumBands - 1)); }

RoomSpec::RoomSpec()
{
    faces = { findMaterial ("plaster"), findMaterial ("plaster"), findMaterial ("plaster"), findMaterial ("plaster"),
              findMaterial ("wood_floor"), findMaterial ("plaster") };
}

std::array<Material, kNumFaces> RoomSpec::effectiveFaces() const
{
    auto f = faces;
    const double amt = clampv (furnishing, 0.0, 1.0);
    // equivalent absorption / scattering of furniture, people and clutter in front of a surface
    static constexpr BandArray furnAbs  { 0.10, 0.16, 0.26, 0.36, 0.44, 0.50, 0.52, 0.54, 0.55 };
    static constexpr BandArray furnScat { 0.25, 0.35, 0.50, 0.65, 0.75, 0.80, 0.82, 0.84, 0.85 };
    static constexpr double share[kNumFaces] { 0.45, 0.45, 0.45, 0.45, 1.0, 0.12 };
    // No real building is rigid at low frequencies: doors, windows, light partitions and ceilings move
    // and leak. Textbook coefficients of hard finishes (tiles, concrete) ignore that, which makes small
    // rooms boom for seconds. The share of such elements shrinks as rooms get larger.
    static constexpr BandArray leak { 0.10, 0.07, 0.04, 0.015, 0, 0, 0, 0, 0 };
    const double leakAmt = 1.0 / (1.0 + sanitize (size.x * size.y * size.z, 1.0, 1e7, 100.0) / 200.0);
    for (int i = 0; i < kNumFaces; ++i)
        for (int b = 0; b < kNumBands; ++b)
        {
            const double k = amt * share[i];
            auto& a = f[(size_t) i].absorption[(size_t) b]; auto& sc = f[(size_t) i].scattering[(size_t) b];
            a = a + (1.0 - a) * k * furnAbs[(size_t) b];
            a = std::max (a, leak[(size_t) b] * leakAmt);
            sc = sc + (1.0 - sc) * k * furnScat[(size_t) b];
        }
    return f;
}

void sanitizeScene (RoomSpec& r, SourceSpec& s, ListenerSpec& l)
{
    r.furnishing = sanitize (r.furnishing, 0.0, 1.0, 0.0);
    r.size = { sanitize (r.size.x, kMinRoomDim, kMaxRoomDim, 5.0), sanitize (r.size.y, kMinRoomDim, kMaxRoomDim, 6.0), sanitize (r.size.z, kMinRoomDim, kMaxRoomDim, 2.8) };
    for (auto& f : r.faces) f = sanitizeMaterial (f);
    r.air = sanitizeAir (r.air);
    for (auto& t : r.decayTrim) t = sanitize (t, 0.25, 4.0, 1.0);
    auto inside = [&] (Vec3& p, const Vec3& fallback)
    {
        for (int a = 0; a < 3; ++a)
        {
            const double L = r.size[a], margin = std::min (0.1, 0.2 * L);
            p.at (a) = sanitize (p[a], margin, L - margin, clampv (fallback[a], margin, L - margin));
        }
    };
    inside (s.position, { r.size.x * 0.5, r.size.y * 0.7, 1.5 });
    inside (l.position, { r.size.x * 0.5, r.size.y * 0.3, 1.5 });
    if ((s.position - l.position).length() < 0.1)
    {
        // keep source and listener apart
        const int a = r.size.y >= r.size.x ? 1 : 0;
        s.position.at (a) = l.position[a] + (l.position[a] < r.size[a] * 0.5 ? 0.1 : -0.1);
    }
    s.yawDeg = sanitize (s.yawDeg, -36000.0, 36000.0, 180.0); s.pitchDeg = sanitize (s.pitchDeg, -90.0, 90.0, 0.0);
    l.yawDeg = sanitize (l.yawDeg, -36000.0, 36000.0, 0.0);   l.pitchDeg = sanitize (l.pitchDeg, -90.0, 90.0, 0.0);
    if (s.directivity.size() > 64) s.directivity = "omni";
}

// ---------------------------------------------------------------------------------------------
namespace {

struct Scene
{
    Vec3 L, src, rcv;
    double c = 343;
    BandArray m {};                                    // air energy coefficient per band
    double alpha[kNumFaces][kNumBands], scat[kNumFaces][kNumBands], scatMean[kNumFaces];
    const DirModel* dir = nullptr; Vec3 srcAxis;
    double t0 = 0, t1 = 0, t2 = 0;
    double specWeight (double t) const { return smooth01 ((t - t1) / std::max (1e-6, t2 - t1)); }
};

struct Histogram
{
    int bins = 0, dirBins = 0, buckets = 0;
    double binSec = 0.001, dirBinSec = 0.004;
    std::vector<double> e;      // [band][bin]
    std::vector<double> d;      // [dirBin][bucket]
    void init (int nb, int ndb, int nbk) { bins = nb; dirBins = ndb; buckets = nbk; e.assign ((size_t) kNumBands * (size_t) bins, 0.0); d.assign ((size_t) dirBins * (size_t) buckets, 0.0); }
};

// cube-map lookup: direction -> nearest bucket
struct BucketLut
{
    static constexpr int R = 12;
    std::vector<Vec3> dirs; std::vector<uint8_t> lut;
    explicit BucketLut (int count) : dirs (fibonacciSphere (count)), lut ((size_t) 6 * R * R)
    {
        for (int f = 0; f < 6; ++f) for (int i = 0; i < R; ++i) for (int j = 0; j < R; ++j)
        {
            const double a = (i + 0.5) / R * 2 - 1, b = (j + 0.5) / R * 2 - 1;
            Vec3 v; const int ax = f / 2; const double s = (f & 1) ? 1.0 : -1.0;
            v.at (ax) = s; v.at ((ax + 1) % 3) = a; v.at ((ax + 2) % 3) = b;
            v = v.normalized();
            int best = 0; double bd = -2;
            for (size_t k = 0; k < dirs.size(); ++k) { const double dp = v.dot (dirs[k]); if (dp > bd) { bd = dp; best = (int) k; } }
            lut[(size_t) (f * R + i) * R + (size_t) j] = (uint8_t) best;
        }
    }
    inline int lookup (const Vec3& v) const
    {
        const double ax = std::abs (v.x), ay = std::abs (v.y), az = std::abs (v.z);
        int a = ax >= ay && ax >= az ? 0 : (ay >= az ? 1 : 2);
        const double m = std::max (1e-12, std::abs (v[a]));
        const int f = a * 2 + (v[a] > 0 ? 1 : 0);
        const int i = clampv ((int) ((v[(a + 1) % 3] / m + 1) * 0.5 * R), 0, R - 1), j = clampv ((int) ((v[(a + 2) % 3] / m + 1) * 0.5 * R), 0, R - 1);
        return lut[(size_t) (f * R + i) * R + (size_t) j];
    }
};

void traceRays (const Scene& sc, const BucketLut& lut, Histogram& h, int rayBegin, int rayEnd, int rayTotal, uint64_t seed,
                double detRadius, double maxDist, const std::atomic<bool>* cancel)
{
    Rng rng (seed);
    const auto dirs = fibonacciSphere (rayTotal);
    const double rd2 = detRadius * detRadius, detVol = 4.0 / 3.0 * kPi * rd2 * detRadius;
    const double e0 = 4.0 * kPi / rayTotal, thresh = e0 * 1e-9;
    const Vec3 normals[kNumFaces] { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };

    auto deposit = [&] (const double* E, double scale, const double* perBand, double dist, const Vec3& arrival)
    {
        const double t = dist / sc.c;
        const int bin = (int) (t / h.binSec);
        if (bin < 0 || bin >= h.bins) return;
        double mean = 0;
        for (int b = 0; b < kNumBands; ++b)
        {
            const double v = E[b] * scale * (perBand ? perBand[b] : 1.0) * std::exp (-sc.m[(size_t) b] * dist);
            h.e[(size_t) b * (size_t) h.bins + (size_t) bin] += v; mean += v;
        }
        const int db = std::min (h.dirBins - 1, (int) (t / h.dirBinSec));
        h.d[(size_t) db * (size_t) h.buckets + (size_t) lut.lookup (arrival)] += mean;
    };

    for (int r = rayBegin; r < rayEnd; ++r)
    {
        if (cancel != nullptr && (r & 63) == 0 && cancel->load (std::memory_order_relaxed)) return;
        Vec3 d = dirs[(size_t) r], p = sc.src;
        double E[kNumBands];
        const double cosAxis = d.dot (sc.srcAxis);
        for (int b = 0; b < kNumBands; ++b) { const double g = dirGain (*sc.dir, cosAxis, b); E[b] = e0 * g * g; }
        double dist = 0; bool everDiffuse = false, lastDiffuse = true;   // first segment = direct sound, handled by the image sources
        for (int bounce = 0; bounce < 100000; ++bounce)
        {
            double tHit = 1e30; int face = 0;
            for (int a = 0; a < 3; ++a)
            {
                if (d[a] > 1e-12)       { const double t = (sc.L[a] - p[a]) / d[a]; if (t < tHit) { tHit = t; face = 2 * a + 1; } }
                else if (d[a] < -1e-12) { const double t = -p[a] / d[a];            if (t < tHit) { tHit = t; face = 2 * a; } }
            }
            if (! (tHit < 1e29)) break;
            tHit = std::max (tHit, 0.0);
            if (! lastDiffuse)
            {
                const Vec3 toR = sc.rcv - p; const double proj = toR.dot (d);
                if (proj > 0 && proj < tHit)
                {
                    const double perp2 = toR.dot (toR) - proj * proj;
                    if (perp2 < rd2)
                    {
                        const double dd = dist + proj, w = everDiffuse ? 1.0 : sc.specWeight (dd / sc.c);
                        if (w > 0) deposit (E, w * 2.0 * std::sqrt (rd2 - perp2) / detVol, nullptr, dd, d * -1.0);
                    }
                }
            }
            p = p + d * tHit; dist += tHit;
            for (int a = 0; a < 3; ++a) p.at (a) = clampv (p[a], 0.0, sc.L[a]);
            if (dist > maxDist) break;
            double maxE = 0;
            for (int b = 0; b < kNumBands; ++b) { E[b] *= 1.0 - sc.alpha[face][b]; maxE = std::max (maxE, E[b]); }
            if (maxE < thresh) break;
            const Vec3& n = normals[face];
            {   // diffuse rain: the scattered part of this reflection as seen from the listener
                const Vec3 toR = sc.rcv - p; const double d2 = toR.length();
                const double cs = toR.dot (n) / std::max (d2, 1e-9);
                if (cs > 0) { const double dc = std::max (d2, 0.3); deposit (E, cs / (kPi * dc * dc), sc.scat[face], dist + d2, toR * (-1.0 / std::max (d2, 1e-9))); }
            }
            const double sm = sc.scatMean[face];
            if (rng.uniform() < sm)
            {
                for (int b = 0; b < kNumBands; ++b) E[b] *= sc.scat[face][b] / sm;
                const double u1 = rng.uniform(), phi = kTwoPi * rng.uniform(), ct = std::sqrt (u1), st = std::sqrt (1 - u1);
                const int a = face / 2;
                Vec3 nd; nd.at (a) = n[a] * ct; nd.at ((a + 1) % 3) = st * std::cos (phi); nd.at ((a + 2) % 3) = st * std::sin (phi);
                d = nd; everDiffuse = lastDiffuse = true;
            }
            else
            {
                for (int b = 0; b < kNumBands; ++b) E[b] *= (1.0 - sc.scat[face][b]) / (1.0 - sm);
                d.at (face / 2) = -d[face / 2]; lastDiffuse = false;
            }
        }
    }
}

double fitT60 (const std::vector<double>& e, int bins, int band, double binSec, int startBin)
{
    const double* h = &e[(size_t) band * (size_t) bins];
    std::vector<double> edc ((size_t) bins + 1, 0.0);
    for (int i = bins - 1; i >= startBin; --i) edc[(size_t) i] = edc[(size_t) i + 1] + h[i];
    const double tot = edc[(size_t) startBin];
    if (! (tot > 0)) return 0;
    double sx = 0, sy = 0, sxx = 0, sxy = 0; int n = 0;
    for (int i = startBin; i < bins; ++i)
    {
        if (! (edc[(size_t) i] > 0)) break;
        const double db = 10 * std::log10 (edc[(size_t) i] / tot);
        if (db > -5) continue; if (db < -35) break;
        const double t = (i - startBin) * binSec;
        sx += t; sy += db; sxx += t * t; sxy += t * db; ++n;
    }
    if (n < 4) return 0;
    const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
    return slope < -1e-6 ? -60.0 / slope : 0;
}

} // namespace

// ---------------------------------------------------------------------------------------------
std::shared_ptr<RoomResponse> simulateRoom (RoomSpec room, SourceSpec source, ListenerSpec listener, const SimOptions& opt)
{
    sanitizeScene (room, source, listener);
    auto res = std::make_shared<RoomResponse>();
    res->room = room; res->source = source; res->listenerPos = listener.position;
    const auto faces = room.effectiveFaces();
    res->stats = shoeboxStats (room.size, faces, room.air);
    const double c = speedOfSound (room.air);
    res->speedOfSound = c;
    auto cancelled = [&] { return opt.cancel != nullptr && opt.cancel->load (std::memory_order_relaxed); };

    Scene sc; sc.L = room.size; sc.src = source.position; sc.rcv = listener.position; sc.c = c;
    sc.m = airEnergyCoefficients (room.air);
    sc.dir = &dirModel (source.directivity);
    sc.srcAxis = ListenerFrame::fromAngles (source.yawDeg, source.pitchDeg).front;
    for (int f = 0; f < kNumFaces; ++f)
    {
        double sm = 0;
        for (int b = 0; b < kNumBands; ++b)
        {
            sc.alpha[f][b] = clampv (faces[(size_t) f].absorption[(size_t) b], 0.001, 1.0);
            sc.scat[f][b] = clampv (faces[(size_t) f].scattering[(size_t) b], 0.0, 0.99);
            sm += sc.scat[f][b];
        }
        sc.scatMean[f] = clampv (sm / kNumBands, 1e-3, 0.99);
    }

    const double directDist = std::max (0.1, (source.position - listener.position).length());
    const int q = clampv ((int) opt.quality, 0, 2);
    const int imageBudget = q == 0 ? 600 : (q == 1 ? 5000 : 24000);
    const int numRays = q == 0 ? 3000 : (q == 1 ? 14000 : 60000);
    const double V = res->stats.volume, mfp = res->stats.meanFreePath;
    double radius = std::cbrt (3.0 * imageBudget * V / (4.0 * kPi));
    radius = std::max (radius, directDist + 2.5 * mfp);
    radius = std::min (radius, directDist + c * 1.0);
    sc.t0 = directDist / c; sc.t2 = radius / c; sc.t1 = sc.t0 + 0.6 * (sc.t2 - sc.t0);
    res->directTime = sc.t0; res->crossfadeStart = sc.t1; res->crossfadeEnd = sc.t2;

    double maxT = 0, maxTrim = 1;
    for (int b = 0; b < kNumBands; ++b) { maxT = std::max (maxT, res->stats.eyringT60[(size_t) b] * room.decayTrim[(size_t) b]); maxTrim = std::max (maxTrim, room.decayTrim[(size_t) b]); }
    const double maxSeconds = sanitize (opt.maxSeconds, 0.2, kMaxIrSeconds, 12.0);
    const double traceSeconds = clampv (sc.t2 + 3.0 * maxT + 0.3, 0.3, maxSeconds);

    // ---- image sources ---------------------------------------------------------------------
    {
        double lnR[kNumFaces][kNumBands];
        for (int f = 0; f < kNumFaces; ++f) for (int b = 0; b < kNumBands; ++b)
            lnR[f][b] = 0.5 * std::log (std::max (1e-12, (1.0 - sc.alpha[f][b]) * (1.0 - sc.scat[f][b])));
        const int Nx = (int) std::ceil (radius / (2 * sc.L.x)) + 1, Ny = (int) std::ceil (radius / (2 * sc.L.y)) + 1, Nz = (int) std::ceil (radius / (2 * sc.L.z)) + 1;
        for (int nx = -Nx; nx <= Nx && ! cancelled(); ++nx) for (int px = 0; px < 2; ++px)
        {
            const double ix = (1 - 2 * px) * sc.src.x + 2 * nx * sc.L.x, dx = ix - sc.rcv.x;
            if (std::abs (dx) > radius) continue;
            for (int ny = -Ny; ny <= Ny; ++ny) for (int py = 0; py < 2; ++py)
            {
                const double iy = (1 - 2 * py) * sc.src.y + 2 * ny * sc.L.y, dy = iy - sc.rcv.y;
                if (dx * dx + dy * dy > radius * radius) continue;
                for (int nz = -Nz; nz <= Nz; ++nz) for (int pz = 0; pz < 2; ++pz)
                {
                    const double iz = (1 - 2 * pz) * sc.src.z + 2 * nz * sc.L.z, dz = iz - sc.rcv.z;
                    const double dist = std::sqrt (dx * dx + dy * dy + dz * dz);
                    if (dist > radius) continue;
                    const int hits[kNumFaces] { std::abs (nx - px), std::abs (nx), std::abs (ny - py), std::abs (ny), std::abs (nz - pz), std::abs (nz) };
                    const int order = hits[0] + hits[1] + hits[2] + hits[3] + hits[4] + hits[5];
                    ReflectionPath p;
                    p.order = order; p.distance = std::max (dist, 0.1); p.imagePos = { ix, iy, iz };
                    const Vec3 toImg = (Vec3 { dx, dy, dz }) * (1.0 / std::max (dist, 1e-9));
                    p.arrivalDir = toImg;
                    // direction in which the real source radiated this path: un-mirror the image -> listener vector
                    const Vec3 dep { (px ? 1.0 : -1.0) * toImg.x, (py ? 1.0 : -1.0) * toImg.y, (pz ? 1.0 : -1.0) * toImg.z };
                    const double cosAxis = dep.dot (sc.srcAxis);
                    const double w = order == 0 ? 1.0 : std::sqrt (1.0 - sc.specWeight (dist / c));
                    if (w <= 0) continue;
                    p.amplitude = (float) (w / p.distance);
                    double peak = -1e9;
                    for (int b = 0; b < kNumBands; ++b)
                    {
                        double g = std::log (std::max (1e-4, dirGain (*sc.dir, cosAxis, b)));
                        for (int f = 0; f < kNumFaces; ++f) g += hits[f] * lnR[f][b];
                        p.bandLog[(size_t) b] = (float) g; peak = std::max (peak, g);
                    }
                    if (order > 0 && std::log (p.amplitude * directDist) + peak < -11.5) continue;   // below -100 dB re direct
                    res->paths.push_back (p);
                }
            }
        }
        std::sort (res->paths.begin(), res->paths.end(), [] (const ReflectionPath& a, const ReflectionPath& b) { return a.order == 0 ? b.order != 0 : (b.order != 0 && a.distance < b.distance); });
    }
    if (cancelled()) { res->cancelled = true; return res; }

    // ---- stochastic ray tracing --------------------------------------------------------------
    const int bins = (int) std::ceil (traceSeconds / res->histBinSec) + 1;
    const int dirBins = (int) std::ceil (traceSeconds / res->dirBinSec) + 1;
    const BucketLut lut (64);
    res->dirBuckets = 64; res->bucketDirs = lut.dirs;
    const double minDim = std::min ({ sc.L.x, sc.L.y, sc.L.z });
    const double detRadius = clampv (std::cbrt (15.0 * V / (kTwoPi * numRays)), 0.08, 0.45 * minDim);
    int threads = opt.threads > 0 ? opt.threads : (int) std::min (4u, std::max (1u, std::thread::hardware_concurrency()));
    threads = clampv (threads, 1, 16);
    std::vector<Histogram> hs ((size_t) threads);
    for (auto& h : hs) { h.binSec = res->histBinSec; h.dirBinSec = res->dirBinSec; h.init (bins, dirBins, 64); }
    {
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; ++t)
        {
            const int a = (int) ((long long) numRays * t / threads), b = (int) ((long long) numRays * (t + 1) / threads);
            auto job = [&, t, a, b] { traceRays (sc, lut, hs[(size_t) t], a, b, numRays, opt.seed * 7919 + (uint64_t) t * 104729 + 17, detRadius, traceSeconds * c, opt.cancel); };
            if (t == threads - 1) job(); else pool.emplace_back (job);
        }
        for (auto& th : pool) th.join();
    }
    if (cancelled()) { res->cancelled = true; return res; }
    Histogram& H = hs[0];
    for (int t = 1; t < threads; ++t)
    {
        for (size_t i = 0; i < H.e.size(); ++i) H.e[i] += hs[(size_t) t].e[i];
        for (size_t i = 0; i < H.d.size(); ++i) H.d[i] += hs[(size_t) t].d[i];
    }

    // ---- decay per band, user trim, smoothing -------------------------------------------------
    const int startBin = clampv ((int) (sc.t0 / res->histBinSec), 0, bins - 1);
    BandArray T {};
    for (int b = 0; b < kNumBands; ++b)
    {
        double t = fitT60 (H.e, bins, b, res->histBinSec, startBin);
        if (! (t > 0.01)) t = res->stats.eyringT60[(size_t) b];
        T[(size_t) b] = t;
        const double trim = room.decayTrim[(size_t) b];
        res->measuredT60[(size_t) b] = t * trim;
        if (std::abs (trim - 1.0) > 1e-6)
        {
            const double k = 6.0 * std::log (10.0) / t * (1.0 - 1.0 / trim);     // energy exponent per second
            double* h = &H.e[(size_t) b * (size_t) bins];
            for (int i = startBin; i < bins; ++i) h[i] *= std::exp (std::min (40.0, k * ((i + 0.5) * res->histBinSec - sc.t0)));
            for (auto& p : res->paths) if (p.order > 0)
                p.bandLog[(size_t) b] += (float) std::min (20.0, 0.5 * k * (p.distance / c - sc.t0));
        }
    }
    {   // Late smoothing. The tracer's estimate gets noisy with time: in rooms with little scattering the
        // late energy is carried by a few rays that kept missing the absorbing surfaces. Left alone this
        // makes the tail swell and fade by several dB – something real rooms do not do. So divide by the
        // fitted exponential decay, average the (slowly varying) remainder over a window that grows with
        // time, and multiply back: unbiased for any decay rate, and early structure stays untouched.
        std::vector<double> pre ((size_t) bins + 1), ratio ((size_t) bins);
        // "late" starts once the sound has crossed the room a few times (the field is mixed by then)
        const int from = clampv (startBin + 1, 0, bins);
        const int late = from + (int) (3.0 * mfp / c / res->histBinSec);
        auto halfWidth = [&] (int i) { return (int) (0.04 * (i - startBin) + 0.30 * std::max (0, i - late)); };
        for (int b = 0; b < kNumBands; ++b)
        {
            double* h = &H.e[(size_t) b * (size_t) bins];
            const double k = 6.0 * std::log (10.0) / std::max (0.02, res->measuredT60[(size_t) b]) * res->histBinSec;   // per bin
            pre[0] = 0;
            for (int i = 0; i < bins; ++i) { ratio[(size_t) i] = h[i] * std::exp (std::min (60.0, k * (i - from))); pre[(size_t) i + 1] = pre[(size_t) i] + ratio[(size_t) i]; }
            for (int i = from; i < bins; ++i)
            {
                const int w = halfWidth (i);
                if (w < 1) continue;
                const int lo = std::max (from, i - w), hi = std::min (bins - 1, i + w);
                h[i] = (pre[(size_t) hi + 1] - pre[(size_t) lo]) / (hi - lo + 1) * std::exp (-std::min (60.0, k * (i - from)));
            }
        }
        // the same for the direction statistics (only their distribution within a time slot matters)
        const int step = std::max (1, (int) std::lround (res->dirBinSec / res->histBinSec));
        std::vector<double> col ((size_t) dirBins + 1);
        for (int j = 0; j < 64; ++j)
        {
            col[0] = 0; for (int q = 0; q < dirBins; ++q) col[(size_t) q + 1] = col[(size_t) q] + H.d[(size_t) q * 64 + (size_t) j];
            for (int q = from / step; q < dirBins; ++q)
            {
                const int w = halfWidth (q * step) / step; if (w < 1) continue;
                const int lo = std::max (from / step, q - w), hi = std::min (dirBins - 1, q + w);
                H.d[(size_t) q * 64 + (size_t) j] = (col[(size_t) hi + 1] - col[(size_t) lo]) / (hi - lo + 1);
            }
        }
    }
    res->histBins = bins; res->dirBins = dirBins;
    res->hist.resize (H.e.size()); for (size_t i = 0; i < H.e.size(); ++i) res->hist[i] = (float) H.e[i];
    res->dirHist.resize (H.d.size()); for (size_t i = 0; i < H.d.size(); ++i) res->dirHist[i] = (float) H.d[i];

    // ---- suggested IR length: where the decay has dropped 85 dB below its start -----------------
    {
        std::vector<double> tot ((size_t) bins, 0.0); double peak = 0;
        for (int i = 0; i < bins; ++i) { for (int b = 0; b < kNumBands; ++b) tot[(size_t) i] += H.e[(size_t) b * (size_t) bins + (size_t) i]; }
        // 20 ms smoothed level
        std::vector<double> sm ((size_t) bins, 0.0); double acc = 0; const int w = 20;
        for (int i = 0; i < bins; ++i) { acc += tot[(size_t) i]; if (i >= w) acc -= tot[(size_t) (i - w)]; sm[(size_t) i] = acc / w; peak = std::max (peak, sm[(size_t) i]); }
        int last = startBin;
        for (int i = bins - 1; i > startBin; --i) if (sm[(size_t) i] > peak * 3e-9) { last = i; break; }
        res->tailSeconds = clampv ((last + 30) * res->histBinSec, sc.t2 + 0.05, maxSeconds);
    }

    // ---- room modes below the Schroeder frequency ----------------------------------------------
    if (opt.modes)
    {
        const double tMid = 0.5 * (res->measuredT60[3] + res->measuredT60[4]);
        double fx = clampv (2000.0 * std::sqrt (std::max (tMid, 0.02) / V), 0.0, 350.0);
        // keep the number of modes bounded
        auto countBelow = [&] (double f) { const double k = f / c; return 4.0 * kPi / 3.0 * V * k * k * k + kPi / 4.0 * res->stats.surface * k * k; };
        while (fx > 25.0 && countBelow (1.25 * fx) > 3000.0) fx *= 0.9;
        if (fx >= 28.0)
        {
            res->modalCrossoverHz = fx;
            const double top = 1.25 * fx, lo = 0.8 * fx;
            const double areas[kNumFaces] { sc.L.y * sc.L.z, sc.L.y * sc.L.z, sc.L.x * sc.L.z, sc.L.x * sc.L.z, sc.L.x * sc.L.y, sc.L.x * sc.L.y };
            const int mx = (int) (top * 2 * sc.L.x / c), my = (int) (top * 2 * sc.L.y / c), mz = (int) (top * 2 * sc.L.z / c);
            for (int nx = 0; nx <= mx; ++nx) for (int ny = 0; ny <= my; ++ny) for (int nz = 0; nz <= mz; ++nz)
            {
                if (nx + ny + nz == 0) continue;
                const double f = 0.5 * c * std::sqrt ((nx / sc.L.x) * (nx / sc.L.x) + (ny / sc.L.y) * (ny / sc.L.y) + (nz / sc.L.z) * (nz / sc.L.z));
                if (f > top) continue;
                const int n[3] { nx, ny, nz };
                double lambda = 1, A = 0;
                for (int a = 0; a < 3; ++a) if (n[a] != 0) lambda *= 0.5;
                for (int fc = 0; fc < kNumFaces; ++fc)
                    A += areas[fc] * interpolateBands (faces[(size_t) fc].absorption, f) * (n[fc / 2] != 0 ? 1.0 : 0.5);
                RoomMode m; m.nx = nx; m.ny = ny; m.nz = nz;
                m.omega = kTwoPi * f;
                m.delta = (c * A / (8.0 * V) + 0.5 * c * interpolateBands (sc.m, f)) / interpolateBands (room.decayTrim, f);
                const double psiS = std::cos (nx * kPi * sc.src.x / sc.L.x) * std::cos (ny * kPi * sc.src.y / sc.L.y) * std::cos (nz * kPi * sc.src.z / sc.L.z);
                const double wm = f <= lo ? 1.0 : 0.5 * (1.0 + std::cos (kPi * std::log (f / lo) / std::log (top / lo)));
                m.amp = 4.0 * kPi * c * c / (V * lambda * m.omega) * psiS * wm;
                if (std::abs (m.amp) > 0) res->modes.push_back (m);
            }
        }
    }
    return res;
}

} // namespace cbr2
