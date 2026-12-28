// Built-in, fully synthesised audition sounds (no samples, no licences to track).
#pragma once
#include "common.h"

namespace cbr2 {
struct PreviewSoundInfo { std::string id, name; };
const std::vector<PreviewSoundInfo>& previewSounds();
/// Stereo buffer, peak below -3 dBFS. Unknown ids return the click.
AudioBuffer makePreviewSound (const std::string& id, double sampleRate);
}
