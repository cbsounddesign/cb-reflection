#include "test.h"
#include "cbr2/room.h"
#include <chrono>
using namespace cbr2;

static double nowSec() { return std::chrono::duration<double> (std::chrono::steady_clock::now().time_since_epoch()).count(); }

static RoomSpec uniformRoom (Vec3 size, const char* mat)
{
    RoomSpec r; r.size = size; for (auto& f : r.faces) f = findMaterial (mat); return r;
}

// band-limited energy decay time from a rendered IR (octave band via splitOctaveBands)
static double measureT60 (const std::vector<float>& x, double sr, int startSample)
{
    const int n = (int) x.size();
    std::vector<double> edc ((size_t) n + 1, 0.0);
    for (int i = n - 1; i >= startSample; --i) edc[(size_t) i] = edc[(size_t) i + 1] + (double) x[(size_t) i] * x[(size_t) i];
    const double tot = edc[(size_t) startSample];
    double sx = 0, sy = 0, sxx = 0, sxy = 0; int cnt = 0;
    for (int i = startSample; i < n; ++i)
    {
        if (edc[(size_t) i] <= 0) break;
        const double db = 10 * std::log10 (edc[(size_t) i] / tot);
        if (db > -5) continue; if (db < -30) break;
        const double t = (i - startSample) / sr; sx += t; sy += db; sxx += t * t; sxy += t * db; ++cnt;
    }
    if (cnt < 10) return 0;
    return -60.0 / ((cnt * sxy - sx * sy) / (cnt * sxx - sx * sx));
}

TEST (room_direct_sound_time_and_level)
{
    RoomSpec r = uniformRoom ({ 6, 8, 3 }, "plaster");
    SourceSpec s; s.position = { 3, 6, 1.5 }; ListenerSpec l; l.position = { 3, 2, 1.5 };
    SimOptions so; so.quality = Quality::Draft;
    auto rr = simulateRoom (r, s, l, so);
    CHECK (! rr->paths.empty()); CHECK (rr->paths[0].order == 0);
    CHECK_NEAR (rr->paths[0].distance, 4.0, 1e-9);
    auto rx = makeMicReceiver (makeMicArray ("mono_omni"));
    auto ir = renderRoom (*rr, *rx, 0, 0);
    CHECK (ir.valid());
    // peak of the direct sound at distance / c, amplitude ~ 1/r (slightly reduced by air absorption band-limiting)
    const auto& d = ir.direct.ch[0];
    int pk = 0; for (int i = 0; i < (int) d.size(); ++i) if (std::abs (d[(size_t) i]) > std::abs (d[(size_t) pk])) pk = i;
    CHECK_NEAR (pk / 48000.0, 4.0 / rr->speedOfSound, 2.5 / 48000.0);
    double e = 0; for (float v : d) e += (double) v * v;
    CHECK (std::sqrt (e) > 0.20 && std::sqrt (e) < 0.251);   // 1/r, minus air absorption at the very top
    // first-order floor reflection arrives at the geometric time
    const double dFloor = std::sqrt (16.0 + 9.0);
    bool found = false;
    for (auto& p : rr->paths) if (p.order == 1 && std::abs (p.distance - dFloor) < 1e-6) found = true;
    CHECK (found);
    // nothing arrives before the direct sound
    double pre = 0; for (int i = 0; i < pk - 40; ++i) pre = std::max (pre, (double) std::abs (ir.early.ch[0][(size_t) i]) + std::abs (ir.late.ch[0][(size_t) i]));
    CHECK (pre < 1e-4);
}

TEST (room_decay_matches_eyring_in_diffuse_room)
{
    // evenly absorbing, well scattering room: statistical theory should hold
    RoomSpec r; r.size = { 7, 9, 4 };
    Material m = findMaterial ("plaster");
    for (int b = 0; b < kNumBands; ++b) { m.absorption[(size_t) b] = 0.15; m.scattering[(size_t) b] = 0.5; }
    for (auto& f : r.faces) f = m;
    SourceSpec s; s.position = { 2.1, 6.3, 1.7 }; ListenerSpec l; l.position = { 4.4, 2.2, 1.4 };
    SimOptions so; so.quality = Quality::Normal;
    const double t0 = nowSec();
    auto rr = simulateRoom (r, s, l, so);
    const double t1 = nowSec();
    auto rx = makeMicReceiver (makeMicArray ("mono_omni"));
    auto ir = renderRoom (*rr, *rx, 0, 0);
    const double t2 = nowSec();
    std::printf ("  simulate %.2f s, render %.2f s, %d paths, %d modes, tail %.2f s, fx %.0f Hz\n", t1 - t0, t2 - t1, (int) rr->paths.size(), (int) rr->modes.size(), rr->tailSeconds, rr->modalCrossoverHz);
    const auto mix = mixRendered (ir);
    const auto bands = splitOctaveBands (mix.ch[0].data(), mix.numSamples(), 48000.0);
    const int start = (int) (rr->directTime * 48000);
    for (int b = 2; b <= 7; ++b)
    {
        const double t = measureT60 (bands[(size_t) b], 48000.0, start), ey = rr->stats.eyringT60[(size_t) b];
        std::printf ("  %6.0f Hz  T60 rendered %.3f  traced %.3f  Eyring %.3f  Sabine %.3f\n", kBandHz[(size_t) b], t, rr->measuredT60[(size_t) b], ey, rr->stats.sabineT60[(size_t) b]);
        CHECK_NEAR (t / ey, 1.0, b == 7 ? 0.2 : 0.12);   // 8 kHz: air absorption varies strongly inside the band
    }
    // reverberant vs direct energy against diffuse-field theory, per band: E_rev / E_dir = r^2 * 16 pi (1 - a) / A
    std::vector<float> rev ((size_t) mix.numSamples());
    for (int i = 0; i < mix.numSamples(); ++i) rev[(size_t) i] = ir.early.ch[0][(size_t) i] + ir.late.ch[0][(size_t) i];
    const auto rb = splitOctaveBands (rev.data(), (int) rev.size(), 48000.0);
    const auto db = splitOctaveBands (ir.direct.ch[0].data(), mix.numSamples(), 48000.0);
    const double r2 = rr->paths[0].distance * rr->paths[0].distance;
    for (int b = 1; b <= 7; ++b)
    {
        double eR = 0, eD = 0; for (float v : rb[(size_t) b]) eR += (double) v * v; for (float v : db[(size_t) b]) eD += (double) v * v;
        const double A = -rr->stats.surface * std::log (1 - 0.15) + 4 * airEnergyCoefficients (r.air)[(size_t) b] * rr->stats.volume;
        const double theory = r2 * 16 * kPi / A * (1 - 0.15);
        std::printf ("  %6.0f Hz  reverberant/direct %.2f dB re diffuse-field theory\n", kBandHz[(size_t) b], 10 * std::log10 (eR / eD / theory));
        CHECK_NEAR (10 * std::log10 (eR / eD / theory), 0.0, b >= 6 || b <= 1 ? 2.5 : 1.5);
    }
}

TEST (room_receivers_render)
{
    RoomSpec r; SourceSpec s; ListenerSpec l;
    SimOptions so; so.quality = Quality::Draft;
    auto rr = simulateRoom (r, s, l, so);
    for (const auto& info : micArrayList())
    {
        std::shared_ptr<Receiver> rx;
        if (info.id == "binaural") rx = makeBinauralReceiver (nullptr);
        else if (info.id == "ambi1") rx = makeAmbisonicReceiver (1);
        else if (info.id == "ambi3") rx = makeAmbisonicReceiver (3);
        else rx = makeMicReceiver (makeMicArray (info.id));
        auto ir = renderRoom (*rr, *rx, 20, 0);
        CHECK (ir.valid());
        CHECK (ir.direct.numChannels() == rx->numOutputs());
        const auto mix = mixRendered (ir);
        CHECK (mix.peak() > 1e-3 && mix.peak() < 10.0);
        for (auto& c : mix.ch) for (float v : c) if (! std::isfinite (v)) { CHECK (false); break; }
    }
}

TEST (room_garbage_input_is_safe)
{
    RoomSpec r; r.size = { std::nan (""), -5, 1e9 };
    r.faces[0].absorption = { -1, 2, std::nan (""), 1e9, 0, 0, 0, 0, 0 };
    r.decayTrim = { 0, 1e9, std::nan (""), 1, 1, 1, 1, 1, 1 };
    SourceSpec s; s.position = { 1e12, -1e12, std::nan ("") }; s.directivity = std::string (1000, 'x');
    ListenerSpec l; l.position = s.position;
    SimOptions so; so.quality = Quality::Draft; so.maxSeconds = 1.0;
    auto rr = simulateRoom (r, s, l, so);
    auto rx = makeMicReceiver (makeMicArray ("no_such_array"));
    RenderOptions ro; ro.sampleRate = std::nan ("");
    auto ir = renderRoom (*rr, *rx, std::nan (""), 1e9, ro);
    CHECK (ir.valid());
}
