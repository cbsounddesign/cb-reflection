#include "cbr2/audiofile.h"

#include <cfloat>
#include <climits>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <numeric>

namespace cbr2 {

namespace {

constexpr size_t kMaxRecipeBytes = 8u << 20;
constexpr float kMaxFloatSample = 1.0e6f;   // +120 dBFS: anything beyond is corrupt data and would overflow later maths

// ---- byte helpers (callers guarantee the range is inside the buffer) -----------------------
inline uint16_t u16le (const uint8_t* p) { return (uint16_t) (p[0] | (p[1] << 8)); }
inline uint32_t u32le (const uint8_t* p) { return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24); }
inline uint64_t u64le (const uint8_t* p) { return (uint64_t) u32le (p) | ((uint64_t) u32le (p + 4) << 32); }
inline uint16_t u16be (const uint8_t* p) { return (uint16_t) ((p[0] << 8) | p[1]); }
inline uint32_t u32be (const uint8_t* p) { return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | (uint32_t) p[3]; }
inline uint64_t u64be (const uint8_t* p) { return ((uint64_t) u32be (p) << 32) | (uint64_t) u32be (p + 4); }
inline bool tagIs (const uint8_t* p, const char* id) { return std::memcmp (p, id, 4) == 0; }

/// IEEE 754 80-bit extended, big-endian (AIFF sample rate). Returns 0 for anything unusable.
double readExtended80 (const uint8_t* p)
{
    const int exponent = ((p[0] & 0x7F) << 8) | p[1];
    const uint64_t mantissa = u64be (p + 2);
    if (exponent == 0x7FFF || mantissa == 0) return 0.0;
    const double v = std::ldexp ((double) mantissa, exponent - 16383 - 63);
    return (p[0] & 0x80) ? -v : v;
}

struct Layout
{
    const char* format = "WAV";
    int channels = 0;
    double sampleRate = 0;
    int bits = 0;
    int bytes = 0;              // container bytes per sample
    bool isFloat = false;
    bool bigEndian = false;
    bool unsigned8 = false;
    uint64_t dataOffset = 0;
    uint64_t dataBytes = 0;     // already clipped to the buffer
    uint64_t frameLimit = UINT64_MAX;   // from the header (AIFF COMM), if any
};

bool fail (std::string* error, const char* msg)
{
    if (error != nullptr) *error = msg;
    return false;
}

bool decodeSamples (const uint8_t* d, const Layout& l, const AudioReadLimits& lim, AudioBuffer& out, AudioFileInfo* info, std::string* error)
{
    if (l.channels < 1 || l.channels > std::min (lim.maxChannels, 65535)) return fail (error, "unsupported channel count");
    if (! (l.sampleRate >= kMinSampleRate && l.sampleRate <= kMaxSampleRate)) return fail (error, "unsupported sample rate");
    if (l.isFloat ? (l.bits != 32 && l.bits != 64) : (l.bytes < 1 || l.bytes > 4)) return fail (error, "unsupported sample format");

    const uint64_t frameBytes = (uint64_t) l.bytes * (uint64_t) l.channels;
    const uint64_t frames = std::min (l.dataBytes / frameBytes, l.frameLimit);
    if (frames == 0) return fail (error, "file contains no audio data");
    if (! ((double) frames <= lim.maxSeconds * l.sampleRate) || frames > (uint64_t) INT_MAX) return fail (error, "audio is too long");

    out.sampleRate = l.sampleRate;
    out.ch.assign ((size_t) l.channels, std::vector<float>());
    const uint8_t* base = d + l.dataOffset;
    const size_t n = (size_t) frames, stride = (size_t) frameBytes;
    const int kind = l.isFloat ? (l.bytes == 4 ? 5 : 6) : l.bytes;   // 1..4 int, 5 f32, 6 f64
    const bool be = l.bigEndian;

    for (int c = 0; c < l.channels; ++c)
    {
        auto& dst = out.ch[(size_t) c];
        dst.resize (n);
        const uint8_t* p = base + (size_t) c * (size_t) l.bytes;
        for (size_t i = 0; i < n; ++i, p += stride)
        {
            float v = 0.0f;
            switch (kind)
            {
                case 1: v = l.unsigned8 ? (float) ((int) p[0] - 128) * (1.0f / 128.0f) : (float) (int8_t) p[0] * (1.0f / 128.0f); break;
                case 2: v = (float) (int16_t) (be ? u16be (p) : u16le (p)) * (1.0f / 32768.0f); break;
                case 3:
                {
                    const uint32_t u = be ? (((uint32_t) p[0] << 16) | ((uint32_t) p[1] << 8) | p[2]) : (((uint32_t) p[2] << 16) | ((uint32_t) p[1] << 8) | p[0]);
                    const int32_t s = (int32_t) (u ^ 0x800000u) - 0x800000;
                    v = (float) ((double) s * (1.0 / 8388608.0));
                    break;
                }
                case 4: v = (float) ((double) (int32_t) (be ? u32be (p) : u32le (p)) * (1.0 / 2147483648.0)); break;
                case 5:
                {
                    const uint32_t u = be ? u32be (p) : u32le (p);
                    std::memcpy (&v, &u, 4);
                    v = std::isfinite (v) ? clampv (v, -kMaxFloatSample, kMaxFloatSample) : 0.0f;
                    break;
                }
                default:
                {
                    const uint64_t u = be ? u64be (p) : u64le (p);
                    double dv; std::memcpy (&dv, &u, 8);
                    v = std::isfinite (dv) ? (float) clampv (dv, -(double) kMaxFloatSample, (double) kMaxFloatSample) : 0.0f;
                    break;
                }
            }
            dst[i] = v;
        }
    }

    if (info != nullptr)
    {
        info->sampleRate = l.sampleRate;
        info->channels = l.channels;
        info->frames = (long long) frames;
        info->bitsPerSample = l.bits;
        info->isFloat = l.isFloat;
        info->format = l.format;
    }
    return true;
}

void takeRecipe (const uint8_t* p, uint64_t len, std::string& recipe, bool& have)
{
    if (have || len == 0 || len > kMaxRecipeBytes) return;
    recipe.assign ((const char*) p, (size_t) len);
    while (! recipe.empty() && recipe.back() == '\0') recipe.pop_back();
    have = true;
}

bool decodeWav (const uint8_t* d, uint64_t n, const AudioReadLimits& lim, AudioBuffer& out, AudioFileInfo* info, std::string* error)
{
    Layout l;
    const bool rf64 = ! tagIs (d, "RIFF");
    l.format = rf64 ? "RF64" : "WAV";
    bool haveFmt = false, haveData = false, haveDs64 = false, haveRecipe = false;
    uint64_t ds64DataSize = 0;
    std::string recipe;

    uint64_t pos = 12;
    while (n - pos >= 8)
    {
        const uint8_t* id = d + pos;
        uint64_t size = u32le (d + pos + 4);
        const uint64_t body = pos + 8, avail = n - body;
        const bool isData = tagIs (id, "data");
        if (isData && size == 0xFFFFFFFFull && haveDs64) size = ds64DataSize;
        const uint64_t len = std::min (size, avail);

        if (tagIs (id, "ds64") && ! haveDs64 && len >= 16)
        {
            ds64DataSize = u64le (d + body + 8);
            haveDs64 = true;
        }
        else if (tagIs (id, "fmt ") && ! haveFmt)
        {
            if (len < 16) return fail (error, "WAV fmt chunk is too short");
            const uint8_t* f = d + body;
            unsigned tag = u16le (f);
            l.channels = u16le (f + 2);
            l.sampleRate = (double) u32le (f + 4);
            l.bits = u16le (f + 14);
            if (tag == 0xFFFE)
            {
                if (len < 40) return fail (error, "WAV extensible fmt chunk is too short");
                tag = u16le (f + 24);
            }
            if (tag != 1 && tag != 3) return fail (error, "unsupported WAV encoding (only PCM and IEEE float)");
            l.isFloat = tag == 3;
            if (l.bits < 1 || l.bits > 64) return fail (error, "unsupported bit depth");
            l.bytes = (l.bits + 7) / 8;
            l.unsigned8 = l.bytes == 1;
            haveFmt = true;
        }
        else if (isData && ! haveData)
        {
            l.dataOffset = body;
            l.dataBytes = len;
            haveData = true;
        }
        else if (tagIs (id, "cbr2"))
            takeRecipe (d + body, len, recipe, haveRecipe);

        if (size >= avail) break;
        pos = body + size + (size & 1);      // size < avail <= n: no overflow
        if (pos > n) break;
    }

    if (! haveFmt) return fail (error, "WAV file has no fmt chunk");
    if (! haveData) return fail (error, "WAV file has no data chunk");
    if (! decodeSamples (d, l, lim, out, info, error)) return false;
    if (info != nullptr) info->recipeJson = std::move (recipe);
    return true;
}

bool decodeAiff (const uint8_t* d, uint64_t n, const AudioReadLimits& lim, AudioBuffer& out, AudioFileInfo* info, std::string* error)
{
    Layout l;
    const bool aifc = tagIs (d + 8, "AIFC");
    l.format = aifc ? "AIFF-C" : "AIFF";
    l.bigEndian = true;
    bool haveComm = false, haveData = false, haveRecipe = false;
    std::string recipe;

    uint64_t pos = 12;
    while (n - pos >= 8)
    {
        const uint8_t* id = d + pos;
        const uint64_t size = u32be (d + pos + 4);
        const uint64_t body = pos + 8, avail = n - body;
        const uint64_t len = std::min (size, avail);

        if (tagIs (id, "COMM") && ! haveComm)
        {
            if (len < 18) return fail (error, "AIFF COMM chunk is too short");
            const uint8_t* f = d + body;
            l.channels = u16be (f);
            l.frameLimit = u32be (f + 2);
            l.bits = u16be (f + 6);
            l.sampleRate = readExtended80 (f + 8);
            if (l.bits < 1 || l.bits > 64) return fail (error, "unsupported bit depth");
            l.bytes = (l.bits + 7) / 8;
            if (aifc && len >= 22)
            {
                const uint8_t* ct = f + 18;
                if (tagIs (ct, "NONE") || tagIs (ct, "twos") || tagIs (ct, "in24") || tagIs (ct, "in32")) {}
                else if (tagIs (ct, "sowt")) l.bigEndian = false;
                else if (tagIs (ct, "raw ")) l.unsigned8 = true;
                else if (tagIs (ct, "fl32") || tagIs (ct, "FL32")) { l.isFloat = true; l.bytes = 4; l.bits = 32; }
                else if (tagIs (ct, "fl64") || tagIs (ct, "FL64")) { l.isFloat = true; l.bytes = 8; l.bits = 64; }
                else return fail (error, "unsupported AIFF-C compression");
            }
            haveComm = true;
        }
        else if (tagIs (id, "SSND") && ! haveData)
        {
            if (len < 8) return fail (error, "AIFF SSND chunk is too short");
            const uint64_t offset = u32be (d + body);
            if (offset > len - 8) return fail (error, "AIFF SSND offset is out of range");
            l.dataOffset = body + 8 + offset;
            l.dataBytes = len - 8 - offset;
            haveData = true;
        }
        else if (tagIs (id, "cbr2"))
            takeRecipe (d + body, len, recipe, haveRecipe);

        if (size >= avail) break;
        pos = body + size + (size & 1);
        if (pos > n) break;
    }

    if (! haveComm) return fail (error, "AIFF file has no COMM chunk");
    if (! haveData) return fail (error, "AIFF file has no SSND chunk");
    if (! decodeSamples (d, l, lim, out, info, error)) return false;
    if (info != nullptr) info->recipeJson = std::move (recipe);
    return true;
}

bool decodeImpl (const uint8_t* d, size_t size, AudioBuffer& out, AudioFileInfo* info, std::string* error, const AudioReadLimits& lim)
{
    if (d == nullptr || size == 0) return fail (error, "empty file");
    if (size > lim.maxBytes) return fail (error, "file is too large");
    if (size >= 4 && tagIs (d, "fLaC")) return fail (error, "FLAC is not supported yet");
    if (size < 12) return fail (error, "not a WAV or AIFF file");
    if ((tagIs (d, "RIFF") || tagIs (d, "RF64") || tagIs (d, "BW64")) && tagIs (d + 8, "WAVE"))
        return decodeWav (d, size, lim, out, info, error);
    if (tagIs (d, "FORM") && (tagIs (d + 8, "AIFF") || tagIs (d + 8, "AIFC")))
        return decodeAiff (d, size, lim, out, info, error);
    return fail (error, "not a WAV or AIFF file");
}

std::filesystem::path utf8Path (const std::string& path)
{
    return std::filesystem::path (std::u8string (path.begin(), path.end()));
}

// ---- writer helpers ------------------------------------------------------------------------
struct ByteWriter
{
    std::vector<uint8_t> b;
    void tag (const char* t) { b.insert (b.end(), t, t + 4); }
    void u16 (unsigned v) { b.push_back ((uint8_t) v); b.push_back ((uint8_t) (v >> 8)); }
    void u32 (uint64_t v) { for (int i = 0; i < 4; ++i) b.push_back ((uint8_t) (v >> (8 * i))); }
    void u64 (uint64_t v) { for (int i = 0; i < 8; ++i) b.push_back ((uint8_t) (v >> (8 * i))); }
    void bytes (const void* p, size_t n) { auto* s = (const uint8_t*) p; b.insert (b.end(), s, s + n); }
    void pad() { if (b.size() & 1) b.push_back (0); }
};

double besselI0 (double x)
{
    double sum = 1.0, term = 1.0;
    const double q = x * x * 0.25;
    for (int k = 1; k < 500; ++k)
    {
        term *= q / ((double) k * (double) k);
        sum += term;
        if (term < sum * 1.0e-17) break;
    }
    return sum;
}

} // namespace

// ---- reading ---------------------------------------------------------------------------------
bool decodeAudio (const uint8_t* data, size_t size, AudioBuffer& out, AudioFileInfo* info, std::string* error, const AudioReadLimits& limits)
{
    bool ok = false;
    try
    {
        if (info != nullptr) *info = AudioFileInfo();
        ok = decodeImpl (data, size, out, info, error, limits);
    }
    catch (const std::bad_alloc&) { try { fail (error, "out of memory"); } catch (...) {} }
    catch (...) { try { fail (error, "internal error"); } catch (...) {} }
    if (! ok)
    {
        out.ch.clear();
        try { if (info != nullptr) *info = AudioFileInfo(); } catch (...) {}
    }
    return ok;
}

bool readAudioFile (const std::string& path, AudioBuffer& out, AudioFileInfo* info, std::string* error, const AudioReadLimits& limits)
{
    try
    {
        out.ch.clear();
        if (info != nullptr) *info = AudioFileInfo();
        std::ifstream f (utf8Path (path), std::ios::binary);
        if (! f) return fail (error, "cannot open file");
        f.seekg (0, std::ios::end);
        const auto end = f.tellg();
        if (end < 0) return fail (error, "cannot read file");
        if ((uint64_t) end > (uint64_t) limits.maxBytes) return fail (error, "file is too large");
        std::vector<uint8_t> bytes ((size_t) end);
        f.seekg (0, std::ios::beg);
        if (! bytes.empty()) f.read ((char*) bytes.data(), (std::streamsize) bytes.size());
        if (! f || (size_t) f.gcount() != bytes.size()) return fail (error, "cannot read file");
        return decodeAudio (bytes.data(), bytes.size(), out, info, error, limits);
    }
    catch (const std::bad_alloc&) { try { fail (error, "out of memory"); } catch (...) {} }
    catch (...) { try { fail (error, "cannot read file"); } catch (...) {} }
    out.ch.clear();
    return false;
}

// ---- writing ---------------------------------------------------------------------------------
std::vector<uint8_t> encodeWav (const AudioBuffer& buffer, const WavWriteOptions& opt)
{
    try
    {
        const size_t channels = buffer.ch.size();
        if (channels == 0 || channels > 65535) return {};
        size_t frames = 0;
        for (auto& c : buffer.ch) frames = std::max (frames, c.size());

        const bool isFloat = opt.format == WavFormat::Float32;
        const unsigned bytes = isFloat ? 4u : (opt.format == WavFormat::Pcm24 ? 3u : 2u);
        const bool extensible = opt.ambisonicAmbiX || channels > 2;
        const uint64_t blockAlign = (uint64_t) bytes * channels;
        const uint64_t dataBytes = blockAlign * (uint64_t) frames;
        const double sr = std::isfinite (buffer.sampleRate) ? clampv (std::round (buffer.sampleRate), 1.0, 4294967295.0) : 48000.0;
        const uint32_t rate = (uint32_t) sr;

        const bool withRecipe = ! opt.recipeJson.empty() && opt.recipeJson.size() <= kMaxRecipeBytes;
        static const char software[] = "CB Reflection 2";   // 15 chars + NUL = 16 bytes
        const uint64_t fmtSize = extensible ? 40 : 16;
        const uint64_t recipeLen = opt.recipeJson.size();
        const uint64_t icmtLen = recipeLen + 1;
        uint64_t total = 12 + 8 + fmtSize + (isFloat ? 12 : 0) + 8 + dataBytes + (dataBytes & 1);
        if (withRecipe)
            total += 8 + recipeLen + (recipeLen & 1) + 8 + 4 + 8 + icmtLen + (icmtLen & 1) + 8 + sizeof (software);
        const bool rf64 = opt.forceRf64 || total > 0xFFFFFFFFull;
        if (rf64) total += 8 + 28;

        ByteWriter w;
        w.b.reserve ((size_t) total);
        w.tag (rf64 ? "RF64" : "RIFF");
        w.u32 (rf64 ? 0xFFFFFFFFull : total - 8);
        w.tag ("WAVE");
        if (rf64)
        {
            w.tag ("ds64"); w.u32 (28);
            w.u64 (total - 8); w.u64 (dataBytes); w.u64 ((uint64_t) frames); w.u32 (0);
        }
        w.tag ("fmt "); w.u32 (fmtSize);
        w.u16 (extensible ? 0xFFFEu : (isFloat ? 3u : 1u));
        w.u16 ((unsigned) channels);
        w.u32 (rate);
        w.u32 (std::min<uint64_t> ((uint64_t) rate * blockAlign, 0xFFFFFFFFull));
        w.u16 ((unsigned) std::min<uint64_t> (blockAlign, 0xFFFF));
        w.u16 (bytes * 8);
        if (extensible)
        {
            w.u16 (22); w.u16 (bytes * 8);
            w.u32 (0);   // channel mask 0: no speaker assignment (AmbiX / discrete channels)
            static const uint8_t guidTail[14] = { 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 };
            w.u16 (isFloat ? 3u : 1u);
            w.bytes (guidTail, sizeof (guidTail));
        }
        if (isFloat) { w.tag ("fact"); w.u32 (4); w.u32 (std::min<uint64_t> ((uint64_t) frames, 0xFFFFFFFFull)); }

        w.tag ("data"); w.u32 (rf64 ? 0xFFFFFFFFull : dataBytes);
        const size_t dataStart = w.b.size();
        w.b.resize (dataStart + (size_t) dataBytes);
        uint8_t* p = w.b.data() + dataStart;
        Rng rng (0xCB52D17Eull);
        const double scale = bytes == 3 ? 8388608.0 : 32768.0;
        for (size_t i = 0; i < frames; ++i)
            for (size_t c = 0; c < channels; ++c)
            {
                const auto& src = buffer.ch[c];
                float v = i < src.size() ? src[i] : 0.0f;
                if (! std::isfinite (v)) v = 0.0f;
                if (isFloat) { std::memcpy (p, &v, 4); p += 4; continue; }   // little-endian hosts only
                double s = (double) v * scale;
                if (opt.dither) s += rng.uniform() - rng.uniform();
                const int32_t q = (int32_t) clampv (std::floor (s + 0.5), -scale, scale - 1.0);
                *p++ = (uint8_t) q; *p++ = (uint8_t) (q >> 8);
                if (bytes == 3) *p++ = (uint8_t) (q >> 16);
            }
        w.pad();

        if (withRecipe)
        {
            w.tag ("cbr2"); w.u32 (recipeLen);
            w.bytes (opt.recipeJson.data(), opt.recipeJson.size());
            w.pad();
            w.tag ("LIST"); w.u32 (4 + 8 + icmtLen + (icmtLen & 1) + 8 + sizeof (software));
            w.tag ("INFO");
            w.tag ("ICMT"); w.u32 (icmtLen);
            w.bytes (opt.recipeJson.data(), opt.recipeJson.size());
            w.b.push_back (0);
            w.pad();
            w.tag ("ISFT"); w.u32 (sizeof (software));
            w.bytes (software, sizeof (software));
        }
        return std::move (w.b);
    }
    catch (...) { return {}; }
}

bool writeWavFile (const std::string& path, const AudioBuffer& buffer, const WavWriteOptions& options, std::string* error)
{
    try
    {
        const auto bytes = encodeWav (buffer, options);
        if (bytes.empty()) return fail (error, "nothing to write");
        std::ofstream f (utf8Path (path), std::ios::binary | std::ios::trunc);
        if (! f) return fail (error, "cannot create file");
        f.write ((const char*) bytes.data(), (std::streamsize) bytes.size());
        f.close();
        if (! f) return fail (error, "cannot write file");
        return true;
    }
    catch (...) { try { fail (error, "cannot write file"); } catch (...) {} }
    return false;
}

// ---- resampling ------------------------------------------------------------------------------
AudioBuffer resample (const AudioBuffer& in, double newSampleRate)
{
    const double inRate = in.sampleRate, outRate = newSampleRate;
    auto valid = [] (double r) { return std::isfinite (r) && r >= 1.0 && r <= 1.0e7; };
    if (! valid (inRate) || ! valid (outRate) || inRate == outRate) return in;
    const double ratio = outRate / inRate;
    if (ratio > 4096.0 || ratio < 1.0 / 4096.0) return in;

    // Kernel: Kaiser-windowed sinc, defined on the input sample grid.
    const double attenuation = 120.0;                          // dB
    const double beta = 0.1102 * (attenuation - 8.7);
    const double fc = std::min (1.0, ratio);                   // lower Nyquist relative to the input Nyquist
    const double transition = 0.04 * fc;                       // cycles / input sample = 8 % of the lower Nyquist
    const int half = (int) std::ceil ((attenuation - 7.95) / (14.36 * transition) * 0.5);
    const int taps = 2 * half;
    const double cutoff = fc * 0.96;                           // -6 dB point, centre of the transition band
    const double invI0 = 1.0 / besselI0 (beta);
    auto kernel = [&] (double x)
    {
        const double r = x / (double) half;
        if (r <= -1.0 || r >= 1.0) return 0.0;
        const double a = kPi * cutoff * x;
        const double sinc = std::abs (a) < 1.0e-9 ? 1.0 : std::sin (a) / a;
        return cutoff * sinc * besselI0 (beta * std::sqrt (1.0 - r * r)) * invI0;
    };

    // Rational ratio -> exact polyphase bank; otherwise an oversampled bank with linear interpolation.
    int64_t L = 0, M = 0;
    bool exact = false;
    if (inRate == std::floor (inRate) && outRate == std::floor (outRate))
    {
        const int64_t a = (int64_t) inRate, b = (int64_t) outRate, g = std::gcd (a, b);
        L = b / g; M = a / g;
        exact = L <= 4096 && L * (int64_t) taps <= (int64_t) 4 << 20;
    }
    const int phases = exact ? (int) L : std::max (1, (int) std::ceil (4096.0 * fc));
    const int rows = exact ? phases : phases + 1;

    AudioBuffer out;
    out.sampleRate = outRate;
    out.ch.resize (in.ch.size());
    size_t longest = 0;
    for (auto& c : in.ch) longest = std::max (longest, c.size());
    if (longest == 0) return out;

    std::vector<double> table ((size_t) rows * (size_t) taps);
    for (int p = 0; p < rows; ++p)
    {
        double* row = table.data() + (size_t) p * (size_t) taps;
        const double frac = (double) p / (double) phases;
        double sum = 0.0;
        for (int j = 0; j < taps; ++j) { row[j] = kernel (frac + (double) (half - 1 - j)); sum += row[j]; }
        if (sum > 0.5) for (int j = 0; j < taps; ++j) row[j] /= sum;   // exact unity DC gain for every phase
    }

    const int64_t maxOut = (int64_t) 1 << 27;
    for (size_t c = 0; c < in.ch.size(); ++c)
    {
        const auto& x = in.ch[c];
        const int64_t len = (int64_t) x.size();
        int64_t outLen = exact ? (len * L + M - 1) / M : (int64_t) std::ceil ((double) len * ratio - 1.0e-9);
        outLen = clampv (outLen, (int64_t) 0, maxOut);
        auto& y = out.ch[c];
        y.resize ((size_t) outLen);
        for (int64_t n = 0; n < outLen; ++n)
        {
            int64_t i0; const double* a; double w = 0.0;
            if (exact)
            {
                const int64_t num = n * M;
                i0 = num / L;
                a = table.data() + (size_t) (num % L) * (size_t) taps;
            }
            else
            {
                const double t = (double) n / ratio;
                i0 = (int64_t) std::floor (t);
                const double f = (t - (double) i0) * (double) phases;
                const int p = std::min ((int) f, phases - 1);
                w = f - (double) p;
                a = table.data() + (size_t) p * (size_t) taps;
            }
            const int64_t k0 = i0 - half + 1;
            const int64_t jlo = std::max<int64_t> (0, -k0), jhi = std::min<int64_t> (taps, len - k0);
            if (jhi <= jlo) { y[(size_t) n] = 0.0f; continue; }
            const float* xs = x.data() + (k0 + jlo);
            a += jlo;
            const int64_t cnt = jhi - jlo;
            double s0 = 0.0;
            for (int64_t j = 0; j < cnt; ++j) s0 += (double) xs[j] * a[j];
            if (w > 0.0)
            {
                const double* b = a + taps;
                double s1 = 0.0;
                for (int64_t j = 0; j < cnt; ++j) s1 += (double) xs[j] * b[j];
                s0 += w * (s1 - s0);
            }
            y[(size_t) n] = std::isfinite (s0) ? (float) clampv (s0, -(double) FLT_MAX, (double) FLT_MAX) : 0.0f;
        }
    }
    return out;
}

} // namespace cbr2
