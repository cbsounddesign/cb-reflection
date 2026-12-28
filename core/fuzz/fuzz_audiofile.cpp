// libFuzzer target: decodeAudio must never crash / over-read; a decoded buffer must be sane and re-encodable.
#include "cbr2/audiofile.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput (const uint8_t* data, size_t size)
{
    using namespace cbr2;
    AudioBuffer buf;
    AudioFileInfo info;
    std::string err;
    if (! decodeAudio (data, size, buf, &info, &err))
    {
        if (err.empty() || buf.numChannels() != 0) std::abort();
        return 0;
    }
    if (buf.numChannels() < 1 || buf.numChannels() > kMaxChannels || buf.numSamples() < 1) std::abort();
    if (! (buf.sampleRate >= kMinSampleRate && buf.sampleRate <= kMaxSampleRate)) std::abort();
    if (info.channels != buf.numChannels() || info.frames != buf.numSamples()) std::abort();
    if ((size_t) buf.numChannels() * (size_t) buf.numSamples() > size) std::abort();
    for (auto& c : buf.ch)
    {
        if (c.size() != buf.ch[0].size()) std::abort();
        for (float v : c) if (! std::isfinite (v)) std::abort();
    }
    WavWriteOptions opt;
    opt.format = (size & 1) ? WavFormat::Pcm24 : WavFormat::Float32;
    opt.recipeJson = info.recipeJson;
    const auto bytes = encodeWav (buf, opt);
    AudioBuffer again;
    AudioFileInfo info2;
    if (! decodeAudio (bytes.data(), bytes.size(), again, &info2, &err)) std::abort();
    if (again.numChannels() != buf.numChannels() || again.numSamples() != buf.numSamples()) std::abort();
    if (info2.recipeJson.size() > info.recipeJson.size()) std::abort();
    if (size % 32 == 7 && buf.numSamples() <= 256 && buf.numChannels() <= 2)   // occasionally: the filter design is slow
    {
        const AudioBuffer r = resample (buf, (size & 2) ? 44100.0 : 96000.0);
        for (auto& c : r.ch) for (float v : c) if (! std::isfinite (v)) std::abort();
    }
    return 0;
}
