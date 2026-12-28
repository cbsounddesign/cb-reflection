// Convert a SOFA HRTF file into the compact .cbhrtf container and print a sanity report.
#include "cbr2/hrtf.h"
#include "cbr2/receiver.h"
#include <cstdio>
#include <fstream>
using namespace cbr2;
int main (int argc, char** argv)
{
    if (argc < 2) { std::printf ("usage: cbr2-hrtf in.sofa [out.cbhrtf]\n"); return 2; }
    HrtfSet set; std::string err;
    if (! loadSofaFile (argv[1], set, &err)) { std::printf ("error: %s\n", err.c_str()); return 1; }
    std::printf ("%s: %d directions, %d taps, %.0f Hz\n", set.name.c_str(), (int) set.dirs.size(), set.irLength, set.sampleRate);
    HrtfModel model (set, 48000.0, 1024, true);
    std::vector<std::complex<float>> L ((size_t) model.numBins()), R (L.size());
    for (double az : { 0.0, 30.0, 90.0, 180.0, -90.0 })
    {
        const double a = az * kPi / 180.0; double dl, dr;
        model.response ({ std::cos (a), std::sin (a), 0 }, L.data(), R.data(), dl, dr);
        auto lvl = [&] (const std::vector<std::complex<float>>& h, double f0, double f1) { double e = 0; int n = 0; for (int k = 0; k < model.numBins(); ++k) { const double f = k * 48000.0 / 1024; if (f >= f0 && f < f1) { e += std::norm (h[(size_t) k]); ++n; } } return 10 * std::log10 (e / std::max (1, n)); };
        std::printf ("  az %+5.0f (left +): ITD %+.0f us, ILD(1-4k) %+.1f dB, level L %.1f dB R %.1f dB (200-800 Hz: %.1f / %.1f)\n", az, (dr - dl) * 1e6, lvl (L, 1000, 4000) - lvl (R, 1000, 4000), lvl (L, 100, 16000), lvl (R, 100, 16000), lvl (L, 200, 800), lvl (R, 200, 800));
    }
    if (argc > 2) { const auto bytes = serializeHrtf (set); std::ofstream f (argv[2], std::ios::binary); f.write ((const char*) bytes.data(), (std::streamsize) bytes.size()); std::printf ("wrote %s (%zu bytes)\n", argv[2], bytes.size()); }
    return 0;
}
