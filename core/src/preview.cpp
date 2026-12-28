#include "cbr2/preview.h"
namespace cbr2 {
const std::vector<PreviewSoundInfo>& previewSounds() { static const std::vector<PreviewSoundInfo> v { { "click", "Click" } }; return v; }
AudioBuffer makePreviewSound (const std::string&, double sr)
{
    AudioBuffer b (2, (int) sr, sr); b.ch[0][10] = b.ch[1][10] = 0.7f; return b;
}
}
