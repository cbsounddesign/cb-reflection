// Command-line renderer: recipe -> impulse response WAV, without any plugin.
//   cbr2-render recipe.json out.wav [--rate 48000] [--hrtf file.sofa|file.cbhrtf] [--metrics]
//   cbr2-render --scene "Concert hall, stalls" out.wav
//   cbr2-render --list-scenes | --dump-scene NAME
#include "cbr2/project.h"
#include "cbr2/audiofile.h"
#include "cbr2/analysis.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
using namespace cbr2;

static std::vector<uint8_t> readAll (const std::string& p) { std::ifstream f (p, std::ios::binary); return { std::istreambuf_iterator<char> (f), std::istreambuf_iterator<char>() }; }

int main (int argc, char** argv)
{
    std::string recipePath, outPath, sceneName, hrtfPath; double rate = 48000; bool metrics = false, dump = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--list-scenes") { for (auto& s : factoryScenes()) std::printf ("%-28s [%s] %s\n", s.name.c_str(), s.category.c_str(), s.description.c_str()); return 0; }
        else if (a == "--scene" && i + 1 < argc) sceneName = argv[++i];
        else if (a == "--dump-scene" && i + 1 < argc) { sceneName = argv[++i]; dump = true; }
        else if (a == "--rate" && i + 1 < argc) rate = std::atof (argv[++i]);
        else if (a == "--hrtf" && i + 1 < argc) hrtfPath = argv[++i];
        else if (a == "--metrics") metrics = true;
        else if (recipePath.empty() && sceneName.empty()) recipePath = a;
        else outPath = a;
    }
    ProjectState st; std::string err;
    if (! sceneName.empty())
    {
        bool found = false;
        for (auto& s : factoryScenes()) if (s.name == sceneName) { st = s.state; found = true; }
        if (! found) { std::fprintf (stderr, "unknown scene\n"); return 1; }
        if (dump) { std::printf ("%s\n", projectToRecipe (st).c_str()); return 0; }
        if (outPath.empty() && ! recipePath.empty()) outPath = recipePath;
    }
    else if (! recipePath.empty())
    {
        const auto bytes = readAll (recipePath);
        if (! projectFromRecipe (std::string (bytes.begin(), bytes.end()), st, &err)) { std::fprintf (stderr, "error: %s\n", err.c_str()); return 1; }
    }
    else { std::printf ("usage: cbr2-render recipe.json out.wav [--rate N] [--hrtf file] [--metrics]\n       cbr2-render --scene NAME out.wav | --list-scenes | --dump-scene NAME\n"); return 2; }

    IrBuilder builder;
    if (! hrtfPath.empty())
    {
        auto set = std::make_shared<HrtfSet>(); const auto bytes = readAll (hrtfPath);
        if (deserializeHrtf (bytes.data(), bytes.size(), *set) || loadSofa (bytes.data(), bytes.size(), *set, &err)) builder.setHrtf ("kemar", set);
        else { std::fprintf (stderr, "error: cannot read HRTF: %s\n", err.c_str()); return 1; }
    }
    const auto t0 = std::chrono::steady_clock::now();
    const auto built = builder.build (st, rate);
    const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    if (! built.valid()) { std::fprintf (stderr, "error: nothing rendered\n"); return 1; }
    std::printf ("%s: %d in x %d out, %.2f s, peak %.3f, gain %+.1f dB, built in %.2f s\n", st.name.c_str(), built.numInputs, built.numOutputs, built.ir.seconds(), built.ir.peak(), built.gainDb, secs);
    if (built.room) { const auto& r = *built.room; std::printf ("  V %.0f m3, T60 mid %.2f s (Eyring %.2f), Schroeder %.0f Hz, critical distance %.2f m, %d paths, %d modes\n", r.stats.volume, 0.5 * (r.measuredT60[3] + r.measuredT60[4]), r.stats.t60Mid, r.stats.schroederHz, r.stats.criticalDistance, (int) r.paths.size(), (int) r.modes.size()); }
    if (metrics)
    {
        const auto m = analyseIr (built.ir, built.numOutputs >= 2 && built.numInputs == 1 ? -1 : 0);
        std::printf ("  band     EDT    T20    T30    C50    C80    D50\n");
        for (const auto& b : m.octave) std::printf ("  %5.0f  %5.2f  %5.2f  %5.2f  %5.1f  %5.1f  %5.2f\n", b.centreHz, b.edt, b.t20, b.t30, b.c50, b.c80, b.d50);
    }
    if (! outPath.empty())
    {
        WavWriteOptions wo; wo.recipeJson = projectToRecipe (st); wo.ambisonicAmbiX = st.space.mic.rfind ("ambi", 0) == 0;
        if (! writeWavFile (outPath, built.ir, wo, &err)) { std::fprintf (stderr, "error: %s\n", err.c_str()); return 1; }
        std::printf ("  wrote %s\n", outPath.c_str());
    }
    return 0;
}
