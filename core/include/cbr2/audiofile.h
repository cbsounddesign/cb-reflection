// Reading / writing impulse responses (WAV, RF64/BW64, AIFF, AIFF-C) and high-quality resampling.
// All input is treated as untrusted.
#pragma once
#include "cbr2/common.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cbr2 {

struct AudioFileInfo
{
    double sampleRate = 0;
    int channels = 0;
    long long frames = 0;
    int bitsPerSample = 0;
    bool isFloat = false;
    std::string format;       ///< "WAV", "RF64", "AIFF" or "AIFF-C"
    std::string recipeJson;   ///< contents of the embedded 'cbr2' recipe chunk, if any (not validated)
};

struct AudioReadLimits
{
    double maxSeconds = 120.0;
    int maxChannels = kMaxChannels;
    size_t maxBytes = 1u << 30;
};

/// In-memory decode. WAV (RIFF + RF64/BW64 ds64; PCM 8/16/24/32 int, 32/64 float, WAVE_FORMAT_EXTENSIBLE,
/// chunks in any order, odd-size padding, truncated data chunk -> reads what is there), AIFF and AIFF-C
/// (big-endian PCM 8/16/24/32, 'sowt', 'fl32'/'fl64'; 80-bit extended sample rate).
/// The sample rate must be within [kMinSampleRate, kMaxSampleRate]. Non-finite float samples become 0,
/// float samples are clamped to +-1e6 (+120 dBFS).
/// Returns false + error text on failure (out is then empty). Never throws, never over-reads.
bool decodeAudio (const uint8_t* data, size_t size, AudioBuffer& out, AudioFileInfo* info = nullptr,
                  std::string* error = nullptr, const AudioReadLimits& limits = {});
/// path is UTF-8.
bool readAudioFile (const std::string& path, AudioBuffer& out, AudioFileInfo* info = nullptr,
                    std::string* error = nullptr, const AudioReadLimits& limits = {});

enum class WavFormat { Float32, Pcm24, Pcm16 };

struct WavWriteOptions
{
    WavFormat format = WavFormat::Float32;
    std::string recipeJson;        ///< stored in a custom 'cbr2' chunk AND as LIST/INFO ICMT (dropped if > 8 MB)
    bool ambisonicAmbiX = false;   ///< WAVE_FORMAT_EXTENSIBLE with channel mask 0 (also used automatically for > 2 channels)
    bool dither = true;            ///< TPDF for PCM formats (deterministic noise sequence)
    bool forceRf64 = false;        ///< RF64 is otherwise only used when the file would exceed 4 GB
};

/// Returns an empty vector if the buffer has no channels / more than 65535 channels.
std::vector<uint8_t> encodeWav (const AudioBuffer& buffer, const WavWriteOptions& options = {});
/// path is UTF-8.
bool writeWavFile (const std::string& path, const AudioBuffer& buffer, const WavWriteOptions& options = {}, std::string* error = nullptr);

/// High-quality sample-rate conversion for IRs: windowed-sinc polyphase (Kaiser, 120 dB design stopband,
/// passband up to 92 % of the lower Nyquist frequency), zero-phase: sample 0 stays at time 0.
/// Unity passband gain. Returns the input unchanged if either rate is not a finite value in [1, 1e7] Hz
/// or the ratio is beyond 1:4096; the output is capped at 2^27 frames.
AudioBuffer resample (const AudioBuffer& in, double newSampleRate);

} // namespace cbr2
