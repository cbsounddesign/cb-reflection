#include "test.h"
#include "cbr2/project.h"
#include "cbr2/analysis.h"
using namespace cbr2;

TEST (recipe_round_trip_is_stable)
{
    for (auto& sc : factoryScenes())
    {
        const std::string a = projectToRecipe (sc.state);
        ProjectState back; std::string err;
        CHECK (projectFromRecipe (a, back, &err));
        CHECK (projectToRecipe (back) == a);
        CHECK (back.engineVersion == kEngineVersion);
    }
}

TEST (recipe_rejects_garbage_and_clamps)
{
    ProjectState s; std::string err;
    CHECK (! projectFromRecipe ("", s, &err));
    CHECK (! projectFromRecipe ("{\"schema\":\"something/else\"}", s, &err));
    CHECK (! projectFromRecipe ("[1,2,3]", s, &err));
    const char* wild = "{\"schema\":\"cb-reflection/2\",\"space\":{\"room\":{\"size\":[1e30,-5,\"x\"],\"furnishing\":99},"
                       "\"source\":{\"position\":[1e9,1e9,1e9]},\"quality\":77,\"mic\":\"no such mic\"},\"mix\":{\"stretch\":-3,\"preDelayMs\":1e12}}";
    CHECK (projectFromRecipe (wild, s, &err));
    CHECK (s.space.room.size.x <= 1000.0 && s.space.room.size.y >= 0.5 && std::isfinite (s.space.room.size.z));
    CHECK (s.space.source.position.x <= s.space.room.size.x);
    CHECK (s.space.quality >= 0 && s.space.quality <= 2);
    CHECK (s.mix.stretch > 0 && s.mix.preDelayMs <= 2000.0);
    IrBuilder b; const auto ir = b.build (s, 48000.0);
    CHECK (ir.valid());
}

TEST (every_factory_scene_builds_a_sane_ir)
{
    IrBuilder b;
    for (auto& sc : factoryScenes())
    {
        auto st = sc.state; st.space.quality = 0;      // draft: this is a smoke test
        const auto ir = b.build (st, 44100.0);
        CHECK (ir.valid());
        if (! ir.valid()) { std::printf ("    scene %s did not build\n", sc.name.c_str()); continue; }
        bool finite = true; for (auto& c : ir.ir.ch) for (float v : c) finite = finite && std::isfinite (v);
        CHECK (finite);
        CHECK (ir.ir.peak() > 1e-4f && ir.ir.peak() < 8.0f);
        CHECK (ir.ir.seconds() > 0.02 && ir.ir.seconds() <= kMaxIrSeconds + 1.0);
        CHECK ((int) ir.channelNames.size() == ir.numOutputs);
    }
}

TEST (builds_are_reproducible)
{
    // the same recipe must give the same samples: scenes travel between machines and versions
    IrBuilder a, b; auto st = factoryScenes()[3].state; st.space.quality = 0;
    const auto x = a.build (st, 48000.0), y = b.build (st, 48000.0);
    CHECK (x.valid() && y.valid() && x.ir.numSamples() == y.ir.numSamples());
    double diff = 0; if (x.ir.numSamples() == y.ir.numSamples()) for (int c = 0; c < x.ir.numChannels(); ++c) for (int i = 0; i < x.ir.numSamples(); ++i) diff = std::max (diff, (double) std::abs (x.ir.ch[(size_t) c][(size_t) i] - y.ir.ch[(size_t) c][(size_t) i]));
    CHECK (diff < 1e-6);
}

TEST (late_tail_is_smooth)
{
    // A reverberant tail must decay evenly: energy in 20 ms slots may only scatter like band-limited noise does.
    RoomSpec room; room.size = { 18, 30, 12 }; room.furnishing = 0.4;
    SourceSpec src; src.position = { 9, 24, 1.5 }; ListenerSpec lst; lst.position = { 8, 9, 1.2 };
    SimOptions so; so.modes = false;
    const auto rr = simulateRoom (room, src, lst, so);
    const auto rec = makeMicReceiver (makeMicArray ("mono_omni"));
    const auto ir = mixRendered (renderRoom (*rr, *rec, 0, 0));
    const auto bands = splitOctaveBands (ir.ch[0].data(), ir.numSamples(), ir.sampleRate);
    const int w = (int) (0.02 * ir.sampleRate), from = (int) (0.35 * ir.sampleRate), to = std::min (ir.numSamples() - w, (int) (1.2 * ir.sampleRate));
    for (int b : { 4, 6 })
    {
        std::vector<double> db; for (int i = from; i < to; i += w) { double e = 1e-30; for (int k = 0; k < w; ++k) e += (double) bands[(size_t) b][(size_t) (i + k)] * bands[(size_t) b][(size_t) (i + k)]; db.push_back (10 * std::log10 (e)); }
        CHECK (db.size() > 20);
        double var = 0; int n = 0;       // deviation from the local (+-5 slots) mean
        for (size_t i = 5; i + 5 < db.size(); ++i) { double m = 0; for (size_t k = i - 5; k <= i + 5; ++k) m += db[k] / 11.0; var += (db[i] - m) * (db[i] - m); ++n; }
        const double rough = std::sqrt (var / std::max (1, n));
        CHECK (rough < 1.6);
        if (rough >= 1.6) std::printf ("    band %d roughness %.2f dB\n", b, rough);
    }
}
