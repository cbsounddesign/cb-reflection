// Prints the decay times of all room presets (for calibrating them against typical real rooms).
#include "cbr2/project.h"
#include <cstdio>
using namespace cbr2;
int main()
{
    std::printf ("%-18s %7s  furn |  T60: 125   250   500    1k    2k    4k | Eyring mid\n", "room", "V");
    for (const auto& r : roomPresets())
    {
        SpaceState s; s.source.position = { 0.5 * r.size.x, 0.8 * r.size.y, 1.4 }; s.listener.position = { 0.45 * r.size.x, 0.35 * r.size.y, 1.3 };
        applyRoomPreset (s, r);
        s.source.position = { 0.5 * r.size.x, 0.8 * r.size.y, std::min (1.4, 0.6 * r.size.z) }; s.listener.position = { 0.45 * r.size.x, 0.35 * r.size.y, std::min (1.3, 0.6 * r.size.z) };
        auto rr = simulateRoom (s.room, s.source, s.listener, {});
        std::printf ("%-18s %7.0f  %.2f |", r.name.c_str(), rr->stats.volume, r.furnishing);
        for (int b = 1; b <= 6; ++b) std::printf (" %5.2f", rr->measuredT60[(size_t) b]);
        std::printf (" | %5.2f\n", rr->stats.t60Mid);
    }
}
