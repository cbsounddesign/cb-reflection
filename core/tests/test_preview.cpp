#include "test.h"
#include "cbr2/preview.h"
using namespace cbr2;
TEST (preview_sounds_are_sane)
{
    for (auto& info : previewSounds()) for (double sr : { 44100.0, 96000.0 })
    {
        const auto b = makePreviewSound (info.id, sr);
        CHECK (b.numChannels() == 2); CHECK (b.numSamples() > (int) sr);
        CHECK (b.peak() > 0.3f && b.peak() < 0.95f);
        bool finite = true; double dc = 0;
        for (float v : b.ch[0]) { finite = finite && std::isfinite (v); dc += v; }
        CHECK (finite); CHECK (std::abs (dc / b.numSamples()) < 0.01);
        CHECK (std::abs (b.ch[0].front()) < 1e-3f && std::abs (b.ch[0].back()) < 1e-3f);   // loops without clicks
    }
    CHECK (makePreviewSound ("no such sound", 48000.0).numSamples() > 0);
}
