#include "test.h"
#include "cbr2/audiofile.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>

using namespace cbr2;

namespace {

using Bytes = std::vector<uint8_t>;

void tag (Bytes& b, const char* t) { b.insert (b.end(), t, t + 4); }
void le16 (Bytes& b, unsigned v) { b.push_back ((uint8_t) v); b.push_back ((uint8_t) (v >> 8)); }
void le32 (Bytes& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back ((uint8_t) (v >> (8 * i))); }
void le64 (Bytes& b, uint64_t v) { for (int i = 0; i < 8; ++i) b.push_back ((uint8_t) (v >> (8 * i))); }
void be16 (Bytes& b, unsigned v) { b.push_back ((uint8_t) (v >> 8)); b.push_back ((uint8_t) v); }
void be32 (Bytes& b, uint32_t v) { for (int i = 3; i >= 0; --i) b.push_back ((uint8_t) (v >> (8 * i))); }
void append (Bytes& b, const Bytes& o) { b.insert (b.end(), o.begin(), o.end()); }

Bytes chunkLE (const char* id, const Bytes& body, bool pad = true)
{
    Bytes b; tag (b, id); le32 (b, (uint32_t) body.size()); append (b, body);
    if (pad && (body.size() & 1)) b.push_back (0);
    return b;
}
Bytes chunkBE (const char* id, const Bytes& body)
{
    Bytes b; tag (b, id); be32 (b, (uint32_t) body.size()); append (b, body);
    if (body.size() & 1) b.push_back (0);
    return b;
}
Bytes fmtBody (unsigned tagv, unsigned channels, uint32_t rate, unsigned bits, int blockAlign = -1)
{
    Bytes b;
    const unsigned ba = blockAlign >= 0 ? (unsigned) blockAlign : channels * ((bits + 7) / 8);
    le16 (b, tagv); le16 (b, channels); le32 (b, rate); le32 (b, rate * ba); le16 (b, ba); le16 (b, bits);
    return b;
}
Bytes riff (const std::vector<Bytes>& chunks, const char* form = "RIFF")
{
    Bytes body; tag (body, "WAVE");
    for (auto& c : chunks) append (body, c);
    Bytes b; tag (b, form); le32 (b, (uint32_t) body.size()); append (b, body);
    return b;
}
Bytes form (const char* type, const std::vector<Bytes>& chunks)
{
    Bytes body; tag (body, type);
    for (auto& c : chunks) append (body, c);
    Bytes b; tag (b, "FORM"); be32 (b, (uint32_t) body.size()); append (b, body);
    return b;
}
Bytes ext80 (double rate)   // integer rates only
{
    Bytes b (10, 0);
    uint64_t m = (uint64_t) rate; int e = 16383 + 63;
    while (! (m & 0x8000000000000000ull)) { m <<= 1; --e; }
    b[0] = (uint8_t) (e >> 8); b[1] = (uint8_t) e;
    for (int i = 0; i < 8; ++i) b[(size_t) (2 + i)] = (uint8_t) (m >> (56 - 8 * i));
    return b;
}
Bytes comm (unsigned channels, uint32_t frames, unsigned bits, double rate, const char* comp = nullptr)
{
    Bytes b; be16 (b, channels); be32 (b, frames); be16 (b, bits); append (b, ext80 (rate));
    if (comp != nullptr) { tag (b, comp); b.push_back (0); b.push_back (0); }
    return b;
}
Bytes ssnd (const Bytes& data, uint32_t offset = 0)
{
    Bytes b; be32 (b, offset); be32 (b, 0);
    for (uint32_t i = 0; i < offset; ++i) b.push_back (0xEE);
    append (b, data);
    return b;
}

bool decode (const Bytes& b, AudioBuffer& out, AudioFileInfo* info = nullptr, std::string* err = nullptr)
{
    return decodeAudio (b.data(), b.size(), out, info, err);
}

AudioBuffer testSignal (int channels, int frames, double sr)
{
    AudioBuffer b (channels, frames, sr);
    Rng rng (42);
    for (auto& c : b.ch) for (auto& v : c) v = (float) rng.uniform (-0.9, 0.9);
    return b;
}

double rms (const std::vector<float>& v, size_t from, size_t to)
{
    double e = 0; for (size_t i = from; i < to; ++i) e += (double) v[i] * v[i];
    return std::sqrt (e / (double) (to - from));
}

} // namespace

TEST (audiofile_roundtrip_formats_channels)
{
    const std::string recipe = "{\"engine\":200,\"room\":\"Gr\xC3\xB6\xC3\x9F" "e\"}";
    for (WavFormat fmt : { WavFormat::Float32, WavFormat::Pcm24, WavFormat::Pcm16 })
        for (int channels : { 1, 2, 4, 16 })
            for (bool withRecipe : { false, true })
            {
                const AudioBuffer src = testSignal (channels, 301, 44100.0);
                WavWriteOptions opt; opt.format = fmt; opt.dither = false;
                if (withRecipe) opt.recipeJson = recipe;
                const auto bytes = encodeWav (src, opt);
                CHECK (! bytes.empty() && (bytes.size() & 1) == 0);
                CHECK (uint32_t (bytes[4] | (bytes[5] << 8) | (bytes[6] << 16) | ((uint32_t) bytes[7] << 24)) == bytes.size() - 8);
                AudioBuffer got; AudioFileInfo info; std::string err;
                CHECK (decodeAudio (bytes.data(), bytes.size(), got, &info, &err));
                CHECK (got.numChannels() == channels && got.numSamples() == 301 && got.sampleRate == 44100.0);
                CHECK (info.channels == channels && info.frames == 301 && info.sampleRate == 44100.0 && info.format == "WAV");
                CHECK (info.isFloat == (fmt == WavFormat::Float32));
                CHECK (info.bitsPerSample == (fmt == WavFormat::Float32 ? 32 : fmt == WavFormat::Pcm24 ? 24 : 16));
                CHECK (info.recipeJson == (withRecipe ? recipe : std::string()));
                const double tol = fmt == WavFormat::Float32 ? 0.0 : fmt == WavFormat::Pcm24 ? 0.5 / 8388608.0 + 1e-9 : 0.5 / 32768.0 + 1e-9;
                double worst = 0;
                for (int c = 0; c < got.numChannels(); ++c)
                    for (int i = 0; i < got.numSamples(); ++i)
                        worst = std::max (worst, (double) std::abs (got.ch[(size_t) c][(size_t) i] - src.ch[(size_t) c][(size_t) i]));
                CHECK (worst <= tol);
            }
}

TEST (audiofile_write_details)
{
    // dither: deterministic, within 1.5 LSB, and not identical to the undithered output
    const AudioBuffer src = testSignal (2, 2000, 48000.0);
    WavWriteOptions opt; opt.format = WavFormat::Pcm16;
    const auto a = encodeWav (src, opt), b = encodeWav (src, opt);
    CHECK (a == b);
    opt.dither = false;
    CHECK (encodeWav (src, opt) != a);
    AudioBuffer got;
    CHECK (decodeAudio (a.data(), a.size(), got));
    double worst = 0;
    for (int i = 0; i < 2000; ++i) worst = std::max (worst, (double) std::abs (got.ch[1][(size_t) i] - src.ch[1][(size_t) i]));
    CHECK (worst <= 1.5 / 32768.0 + 1e-9 && worst > 0.5 / 32768.0);

    // clipping + non-finite input
    AudioBuffer hot (1, 4, 48000.0);
    hot.ch[0] = { 2.0f, -2.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() };
    for (WavFormat f : { WavFormat::Pcm16, WavFormat::Pcm24, WavFormat::Float32 })
    {
        WavWriteOptions o; o.format = f; o.dither = false;
        const auto bytes = encodeWav (hot, o);
        CHECK (decodeAudio (bytes.data(), bytes.size(), got));
        if (f == WavFormat::Float32) { CHECK (got.ch[0][0] == 2.0f && got.ch[0][1] == -2.0f); }
        else { CHECK_NEAR (got.ch[0][0], 1.0, 1e-4); CHECK (got.ch[0][1] == -1.0f); }
        CHECK (got.ch[0][2] == 0.0f && got.ch[0][3] == 0.0f);
    }

    // format tags: plain for mono/stereo, extensible + mask 0 for ambisonics / multichannel
    auto fmtTag = [] (const Bytes& w) { return (unsigned) (w[20] | (w[21] << 8)); };
    WavWriteOptions o;
    CHECK (fmtTag (encodeWav (testSignal (2, 8, 48000.0), o)) == 3);
    o.format = WavFormat::Pcm24;
    CHECK (fmtTag (encodeWav (testSignal (2, 8, 48000.0), o)) == 1);
    const auto multi = encodeWav (testSignal (4, 8, 48000.0), o);
    CHECK (fmtTag (multi) == 0xFFFE && multi[40] == 0 && multi[41] == 0 && multi[42] == 0 && multi[43] == 0 && multi[44] == 1);
    o.ambisonicAmbiX = true;
    CHECK (fmtTag (encodeWav (testSignal (1, 8, 48000.0), o)) == 0xFFFE);

    // recipe is also visible as LIST/INFO ICMT
    o = {}; o.recipeJson = "{\"odd\":1}";   // odd length -> padding
    const auto withRecipe = encodeWav (testSignal (1, 3, 48000.0), o);
    const std::string all ((const char*) withRecipe.data(), withRecipe.size());
    CHECK (all.find ("LIST") != std::string::npos && all.find ("INFOICMT") != std::string::npos && all.find ("cbr2") < all.find ("LIST"));
    CHECK (all.find ("data") < all.find ("cbr2"));
    AudioFileInfo info;
    CHECK (decodeAudio (withRecipe.data(), withRecipe.size(), got, &info) && info.recipeJson == o.recipeJson && info.frames == 3);

    // RF64
    o.forceRf64 = true; o.format = WavFormat::Pcm24; o.dither = false;
    const AudioBuffer s3 = testSignal (3, 77, 96000.0);
    const auto rf = encodeWav (s3, o);
    CHECK (std::memcmp (rf.data(), "RF64", 4) == 0);
    CHECK (decodeAudio (rf.data(), rf.size(), got, &info) && info.format == "RF64" && info.frames == 77 && info.channels == 3 && info.recipeJson == o.recipeJson);
    CHECK_NEAR (got.ch[2][76], s3.ch[2][76], 1e-6);

    // nothing to write
    CHECK (encodeWav (AudioBuffer()).empty());
    AudioBuffer ragged (2, 4, 48000.0); ragged.ch[1].resize (2);
    const auto rg = encodeWav (ragged);
    CHECK (decodeAudio (rg.data(), rg.size(), got) && got.numSamples() == 4 && got.ch[1].size() == 4);
}

TEST (audiofile_file_io)
{
    std::error_code ec;
    const auto dir = std::filesystem::temp_directory_path (ec);
    const std::string path = (dir / "cbr2_audiofile_test_\xC3\xA4.wav").string();
    const AudioBuffer src = testSignal (2, 1000, 48000.0);
    WavWriteOptions opt; opt.recipeJson = "{\"a\":1}";
    std::string err;
    CHECK (writeWavFile (path, src, opt, &err));
    AudioBuffer got; AudioFileInfo info;
    CHECK (readAudioFile (path, got, &info, &err));
    CHECK (got.ch == src.ch && info.recipeJson == "{\"a\":1}");
    AudioReadLimits lim; lim.maxBytes = 100;
    CHECK (! readAudioFile (path, got, &info, &err, lim) && err == "file is too large" && got.numChannels() == 0);
    std::filesystem::remove (std::filesystem::path (std::u8string (path.begin(), path.end())), ec);
    CHECK (! readAudioFile (path, got, &info, &err) && err == "cannot open file");
    CHECK (! writeWavFile ((dir / "cbr2_no_such_dir" / "x.wav").string(), src, opt, &err));
    CHECK (! writeWavFile (path, AudioBuffer(), opt, &err));
}

TEST (audiofile_wav_handbuilt_pcm)
{
    AudioBuffer out; AudioFileInfo info; std::string err;
    // 8-bit unsigned, mono, odd data size + padding, unknown chunks before/after, data before fmt
    Bytes w = riff ({ chunkLE ("JUNK", { 1, 2, 3 }), chunkLE ("data", { 0, 128, 255 }), chunkLE ("fmt ", fmtBody (1, 1, 8000, 8)), chunkLE ("zzzz", { 9 }) });
    CHECK (decode (w, out, &info, &err));
    CHECK (out.numChannels() == 1 && out.numSamples() == 3 && out.sampleRate == 8000.0 && info.bitsPerSample == 8 && ! info.isFloat);
    CHECK (out.ch[0][0] == -1.0f && out.ch[0][1] == 0.0f);
    CHECK_NEAR (out.ch[0][2], 127.0 / 128.0, 1e-7);

    // 16-bit stereo
    w = riff ({ chunkLE ("fmt ", fmtBody (1, 2, 44100, 16)), chunkLE ("data", { 0x00, 0x40, 0x00, 0x80, 0xFF, 0x7F, 0xFF, 0xFF }) });
    CHECK (decode (w, out, &info, &err));
    CHECK (out.numChannels() == 2 && out.numSamples() == 2);
    CHECK (out.ch[0][0] == 0.5f && out.ch[1][0] == -1.0f);
    CHECK_NEAR (out.ch[0][1], 32767.0 / 32768.0, 1e-9);
    CHECK_NEAR (out.ch[1][1], -1.0 / 32768.0, 1e-9);

    // 24-bit mono
    w = riff ({ chunkLE ("fmt ", fmtBody (1, 1, 48000, 24)), chunkLE ("data", { 0x00, 0x00, 0x40, 0x00, 0x00, 0x80, 0xFF, 0xFF, 0x7F, 0xFF, 0xFF, 0xFF }) });
    CHECK (decode (w, out, &info, &err));
    CHECK (out.numSamples() == 4 && out.ch[0][0] == 0.5f && out.ch[0][1] == -1.0f);
    CHECK_NEAR (out.ch[0][2], 8388607.0 / 8388608.0, 1e-7);
    CHECK_NEAR (out.ch[0][3], -1.0 / 8388608.0, 1e-12);

    // 32-bit int mono
    w = riff ({ chunkLE ("fmt ", fmtBody (1, 1, 96000, 32)), chunkLE ("data", { 0, 0, 0, 0x40, 0, 0, 0, 0x80, 0, 0, 0, 0xE0 }) });
    CHECK (decode (w, out, &info, &err));
    CHECK (out.numSamples() == 3 && out.ch[0][0] == 0.5f && out.ch[0][1] == -1.0f && out.ch[0][2] == -0.25f && info.bitsPerSample == 32);
}

TEST (audiofile_wav_handbuilt_float_extensible)
{
    AudioBuffer out; AudioFileInfo info; std::string err;
    // float64 incl. NaN / Inf / huge
    Bytes data;
    for (double v : { 0.25, -1.5, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), 1e300 })
    { uint64_t u; std::memcpy (&u, &v, 8); le64 (data, u); }
    Bytes w = riff ({ chunkLE ("fmt ", fmtBody (3, 1, 48000, 64)), chunkLE ("data", data) });
    CHECK (decode (w, out, &info, &err));
    CHECK (info.isFloat && info.bitsPerSample == 64 && out.numSamples() == 5);
    CHECK (out.ch[0][0] == 0.25f && out.ch[0][1] == -1.5f && out.ch[0][2] == 0.0f && out.ch[0][3] == 0.0f && std::isfinite (out.ch[0][4]));

    // float32 with NaN
    data.clear();
    for (float v : { 0.5f, std::numeric_limits<float>::quiet_NaN(), -3.0f }) { uint32_t u; std::memcpy (&u, &v, 4); le32 (data, u); }
    w = riff ({ chunkLE ("fmt ", fmtBody (3, 1, 48000, 32)), chunkLE ("data", data) });
    CHECK (decode (w, out, &info, &err) && out.ch[0][0] == 0.5f && out.ch[0][1] == 0.0f && out.ch[0][2] == -3.0f);

    // extensible, 24-bit PCM, 3 channels
    auto extFmt = [] (unsigned sub, unsigned channels, unsigned bits)
    {
        Bytes f = fmtBody (0xFFFE, channels, 48000, bits);
        le16 (f, 22); le16 (f, bits); le32 (f, 0); le16 (f, sub);
        for (uint8_t g : { 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 }) f.push_back (g);
        return f;
    };
    w = riff ({ chunkLE ("fmt ", extFmt (1, 3, 24)), chunkLE ("data", { 0, 0, 0x40, 0, 0, 0xC0, 0, 0, 0x20, 0, 0, 0x80, 0, 0, 0, 0, 0, 0x10 }) });
    CHECK (decode (w, out, &info, &err));
    CHECK (out.numChannels() == 3 && out.numSamples() == 2 && out.ch[0][0] == 0.5f && out.ch[1][0] == -0.5f && out.ch[2][0] == 0.25f && out.ch[0][1] == -1.0f && out.ch[2][1] == 0.125f);
    // extensible float
    w = riff ({ chunkLE ("fmt ", extFmt (3, 1, 32)), chunkLE ("data", data) });
    CHECK (decode (w, out, &info, &err) && info.isFloat && out.ch[0][2] == -3.0f);
    // extensible with unknown sub format / short fmt
    CHECK (! decode (riff ({ chunkLE ("fmt ", extFmt (2, 1, 16)), chunkLE ("data", data) }), out, &info, &err));
    CHECK (! decode (riff ({ chunkLE ("fmt ", fmtBody (0xFFFE, 1, 48000, 16)), chunkLE ("data", data) }), out, &info, &err));

    // RF64 with ds64 and data size 0xFFFFFFFF
    Bytes ds; le64 (ds, 0); le64 (ds, 4); le64 (ds, 2); le32 (ds, 0);
    Bytes dataChunk; tag (dataChunk, "data"); le32 (dataChunk, 0xFFFFFFFFu); for (uint8_t v : { 0x00, 0x40, 0x00, 0xC0 }) dataChunk.push_back (v);
    w = riff ({ chunkLE ("ds64", ds), chunkLE ("fmt ", fmtBody (1, 1, 48000, 16)), dataChunk, chunkLE ("cbr2", { '{', '}' }) }, "RF64");
    CHECK (decode (w, out, &info, &err));
    CHECK (info.format == "RF64" && out.numSamples() == 2 && out.ch[0][0] == 0.5f && out.ch[0][1] == -0.5f && info.recipeJson == "{}");
    w = riff ({ chunkLE ("ds64", ds), chunkLE ("fmt ", fmtBody (1, 1, 48000, 16)), dataChunk }, "BW64");
    CHECK (decode (w, out, &info, &err) && out.numSamples() == 2);
}

TEST (audiofile_aiff)
{
    AudioBuffer out; AudioFileInfo info; std::string err;
    // AIFF 16-bit stereo big-endian, SSND before COMM, with an SSND offset
    Bytes a = form ("AIFF", { chunkBE ("SSND", ssnd ({ 0x40, 0x00, 0x80, 0x00, 0x7F, 0xFF, 0xFF, 0xFF }, 3)), chunkBE ("COMM", comm (2, 2, 16, 44100)) });
    CHECK (decode (a, out, &info, &err));
    CHECK (info.format == "AIFF" && out.sampleRate == 44100.0 && out.numChannels() == 2 && out.numSamples() == 2);
    CHECK (out.ch[0][0] == 0.5f && out.ch[1][0] == -1.0f);
    CHECK_NEAR (out.ch[1][1], -1.0 / 32768.0, 1e-9);
    // 8-bit signed
    a = form ("AIFF", { chunkBE ("COMM", comm (1, 3, 8, 8000)), chunkBE ("SSND", ssnd ({ 0x40, 0x80, 0x7F })) });
    CHECK (decode (a, out, &info, &err) && out.numSamples() == 3 && out.ch[0][0] == 0.5f && out.ch[0][1] == -1.0f);
    // 24-bit and 32-bit
    a = form ("AIFF", { chunkBE ("COMM", comm (1, 2, 24, 96000)), chunkBE ("SSND", ssnd ({ 0x40, 0, 0, 0xFF, 0xFF, 0xFF })) });
    CHECK (decode (a, out, &info, &err) && out.sampleRate == 96000.0 && out.ch[0][0] == 0.5f);
    CHECK_NEAR (out.ch[0][1], -1.0 / 8388608.0, 1e-12);
    a = form ("AIFF", { chunkBE ("COMM", comm (1, 1, 32, 48000)), chunkBE ("SSND", ssnd ({ 0xC0, 0, 0, 0 })) });
    CHECK (decode (a, out, &info, &err) && out.ch[0][0] == -0.5f);
    // COMM frame count smaller than the data / larger than the data
    a = form ("AIFF", { chunkBE ("COMM", comm (1, 1, 16, 48000)), chunkBE ("SSND", ssnd ({ 0x40, 0, 0x20, 0 })) });
    CHECK (decode (a, out, &info, &err) && out.numSamples() == 1);
    a = form ("AIFF", { chunkBE ("COMM", comm (1, 1000000, 16, 48000)), chunkBE ("SSND", ssnd ({ 0x40, 0, 0x20, 0 })) });
    CHECK (decode (a, out, &info, &err) && out.numSamples() == 2);

    // AIFF-C sowt (little-endian)
    a = form ("AIFC", { chunkBE ("FVER", { 0xA2, 0x80, 0x51, 0x40 }), chunkBE ("COMM", comm (1, 2, 16, 48000, "sowt")), chunkBE ("SSND", ssnd ({ 0x00, 0x40, 0x00, 0xC0 })) });
    CHECK (decode (a, out, &info, &err));
    CHECK (info.format == "AIFF-C" && out.ch[0][0] == 0.5f && out.ch[0][1] == -0.5f);
    // AIFF-C NONE, fl32, fl64
    a = form ("AIFC", { chunkBE ("COMM", comm (1, 1, 16, 48000, "NONE")), chunkBE ("SSND", ssnd ({ 0x40, 0x00 })) });
    CHECK (decode (a, out, &info, &err) && out.ch[0][0] == 0.5f);
    a = form ("AIFC", { chunkBE ("COMM", comm (1, 2, 32, 48000, "fl32")), chunkBE ("SSND", ssnd ({ 0x3F, 0x00, 0x00, 0x00, 0xBF, 0x80, 0x00, 0x00 })) });
    CHECK (decode (a, out, &info, &err) && info.isFloat && out.ch[0][0] == 0.5f && out.ch[0][1] == -1.0f);
    a = form ("AIFC", { chunkBE ("COMM", comm (1, 1, 64, 48000, "fl64")), chunkBE ("SSND", ssnd ({ 0x3F, 0xD0, 0, 0, 0, 0, 0, 0 })) });
    CHECK (decode (a, out, &info, &err) && info.bitsPerSample == 64 && out.ch[0][0] == 0.25f);
    // unsupported compression, bad rate, bad SSND offset
    a = form ("AIFC", { chunkBE ("COMM", comm (1, 1, 16, 48000, "ulaw")), chunkBE ("SSND", ssnd ({ 0x40, 0x00 })) });
    CHECK (! decode (a, out, &info, &err) && err.find ("compression") != std::string::npos);
    Bytes badComm = comm (1, 1, 16, 48000);
    for (size_t i = 8; i < 18; ++i) badComm[i] = 0xFF;
    CHECK (! decode (form ("AIFF", { chunkBE ("COMM", badComm), chunkBE ("SSND", ssnd ({ 0x40, 0x00 })) }), out, &info, &err));
    for (size_t i = 8; i < 18; ++i) badComm[i] = 0;
    CHECK (! decode (form ("AIFF", { chunkBE ("COMM", badComm), chunkBE ("SSND", ssnd ({ 0x40, 0x00 })) }), out, &info, &err));
    Bytes s = ssnd ({ 0x40, 0x00 }); s[3] = 200;
    CHECK (! decode (form ("AIFF", { chunkBE ("COMM", comm (1, 1, 16, 48000)), chunkBE ("SSND", s) }), out, &info, &err));
    CHECK (! decode (form ("AIFF", { chunkBE ("COMM", comm (1, 1, 16, 48000)) }), out, &info, &err));
}

TEST (audiofile_truncated)
{
    const AudioBuffer src = testSignal (2, 100, 48000.0);
    WavWriteOptions opt; opt.format = WavFormat::Pcm16; opt.recipeJson = "{\"x\":true}"; opt.dither = false;
    const auto full = encodeWav (src, opt);
    const size_t dataStart = 44, dataEnd = 44 + 400;
    for (size_t n = 0; n <= full.size(); ++n)
    {
        AudioBuffer out; AudioFileInfo info; std::string err;
        const bool ok = decodeAudio (full.data(), n, out, &info, &err);
        const size_t expectFrames = n <= dataStart ? 0 : (std::min (n, dataEnd) - dataStart) / 4;
        CHECK (ok == (expectFrames > 0));
        if (ok) { CHECK ((size_t) out.numSamples() == expectFrames && out.numChannels() == 2); CHECK_NEAR (out.ch[1][expectFrames - 1], src.ch[1][expectFrames - 1], 1.0 / 32768.0); }
        else    { CHECK (! err.empty() && out.numChannels() == 0); }
    }
    // truncated AIFF
    const Bytes a = form ("AIFF", { chunkBE ("COMM", comm (1, 4, 16, 48000)), chunkBE ("SSND", ssnd ({ 0x40, 0, 0x20, 0, 0x10, 0, 0x08, 0 })) });
    for (size_t n = 0; n <= a.size(); ++n)
    {
        AudioBuffer out;
        const bool ok = decodeAudio (a.data(), n, out);
        if (ok) CHECK (out.numSamples() == (int) (n - (a.size() - 8)) / 2);
    }
    AudioBuffer out; std::string err;
    CHECK (! decodeAudio (nullptr, 0, out, nullptr, &err));
    CHECK (! decodeAudio (nullptr, 100, out, nullptr, &err));
    const uint8_t flac[] = { 'f', 'L', 'a', 'C', 0, 0, 0, 34 };
    CHECK (! decodeAudio (flac, sizeof (flac), out, nullptr, &err) && err == "FLAC is not supported yet");
    const std::string junk = "this is definitely not an audio file";
    CHECK (! decodeAudio ((const uint8_t*) junk.data(), junk.size(), out, nullptr, &err) && err == "not a WAV or AIFF file");
}

TEST (audiofile_absurd_headers)
{
    AudioBuffer out; AudioFileInfo info; std::string err;
    const Bytes data16 = { 0x00, 0x40, 0x00, 0xC0, 0x00, 0x20, 0x00, 0xE0 };
    auto wav = [&] (Bytes fmt, Bytes data = {}) { return riff ({ chunkLE ("fmt ", fmt), chunkLE ("data", data.empty() ? data16 : data) }); };
    auto failsWith = [&] (const Bytes& w, const char* what)
    {
        const bool ok = decode (w, out, &info, &err);
        CHECK (! ok);
        CHECK (err.find (what) != std::string::npos);
        CHECK (out.numChannels() == 0 && info.frames == 0);
    };

    failsWith (wav (fmtBody (1, 0, 48000, 16)), "channel");
    failsWith (wav (fmtBody (1, 65535, 48000, 16)), "channel");
    failsWith (wav (fmtBody (1, 65, 48000, 16)), "channel");
    failsWith (wav (fmtBody (1, 1, 0, 16)), "sample rate");
    failsWith (wav (fmtBody (1, 1, 0xFFFFFFFFu, 16)), "sample rate");
    failsWith (wav (fmtBody (1, 1, 7999, 16)), "sample rate");
    failsWith (wav (fmtBody (1, 1, 48000, 0)), "bit depth");
    failsWith (wav (fmtBody (1, 1, 48000, 40)), "sample format");
    failsWith (wav (fmtBody (1, 1, 48000, 65535)), "bit depth");
    failsWith (wav (fmtBody (3, 1, 48000, 16)), "sample format");
    failsWith (wav (fmtBody (2, 1, 48000, 4)), "encoding");
    failsWith (wav (fmtBody (0x55, 2, 44100, 0)), "encoding");
    failsWith (riff ({ chunkLE ("fmt ", { 1, 0, 1, 0 }), chunkLE ("data", data16) }), "fmt");
    failsWith (riff ({ chunkLE ("data", data16) }), "fmt");
    failsWith (riff ({ chunkLE ("fmt ", fmtBody (1, 1, 48000, 16)) }), "data");
    failsWith (riff ({ chunkLE ("fmt ", fmtBody (1, 1, 48000, 16)), chunkLE ("data", { 7 }) }), "no audio");
    failsWith (riff ({}), "fmt");

    // 2^31 channels in AIFF is not representable (16 bit field) -> use the largest values instead
    failsWith (form ("AIFF", { chunkBE ("COMM", comm (65535, 0xFFFFFFFFu, 16, 48000)), chunkBE ("SSND", ssnd (data16)) }), "channel");
    failsWith (form ("AIFF", { chunkBE ("COMM", comm (0, 1, 16, 48000)), chunkBE ("SSND", ssnd (data16)) }), "channel");
    failsWith (form ("AIFF", { chunkBE ("COMM", comm (1, 0, 16, 48000)), chunkBE ("SSND", ssnd (data16)) }), "no audio");

    // block align 0 / nonsense: derived from the bit depth instead
    CHECK (decode (wav (fmtBody (1, 1, 48000, 16, 0)), out, &info, &err) && out.numSamples() == 4 && out.ch[0][0] == 0.5f);
    CHECK (decode (wav (fmtBody (1, 2, 48000, 16, 0xFFFF)), out, &info, &err) && out.numSamples() == 2 && out.ch[1][0] == -0.5f);

    // data size 0xFFFFFFFF (streamed) and RIFF size lies: reads what is there
    Bytes w = wav (fmtBody (1, 1, 48000, 16));
    for (size_t i = w.size() - 12; i < w.size() - 8; ++i) w[i] = 0xFF;
    CHECK (decode (w, out, &info, &err) && out.numSamples() == 4);
    for (size_t i = 4; i < 8; ++i) w[i] = 0xFF;
    CHECK (decode (w, out, &info, &err) && out.numSamples() == 4);
    for (size_t i = 4; i < 8; ++i) w[i] = 0;
    CHECK (decode (w, out, &info, &err) && out.numSamples() == 4);

    // an oversized chunk before data swallows the rest
    Bytes junk; tag (junk, "JUNK"); le32 (junk, 0xFFFFFFF0u);
    failsWith (riff ({ chunkLE ("fmt ", fmtBody (1, 1, 48000, 16)), junk, chunkLE ("data", data16) }), "data");
    // RF64 with an absurd ds64 data size
    Bytes ds; le64 (ds, ~0ull); le64 (ds, ~0ull); le64 (ds, ~0ull); le32 (ds, 0xFFFFFFFFu);
    Bytes dataChunk; tag (dataChunk, "data"); le32 (dataChunk, 0xFFFFFFFFu); append (dataChunk, data16);
    CHECK (decode (riff ({ chunkLE ("ds64", ds), chunkLE ("fmt ", fmtBody (1, 1, 48000, 16)), dataChunk }, "RF64"), out, &info, &err) && out.numSamples() == 4);

    // nested / overlapping chunks: a LIST that contains fake fmt/data chunks is skipped as a whole,
    // duplicate fmt/data chunks are ignored (first wins), unpadded odd chunk at the very end is fine
    Bytes nested; tag (nested, "INFO"); append (nested, chunkLE ("fmt ", fmtBody (1, 9, 8000, 8))); append (nested, chunkLE ("data", { 1, 2, 3, 4 }));
    w = riff ({ chunkLE ("LIST", nested), chunkLE ("fmt ", fmtBody (1, 1, 48000, 16)), chunkLE ("data", data16),
                chunkLE ("fmt ", fmtBody (3, 2, 96000, 32)), chunkLE ("data", { 1, 2 }), chunkLE ("odd ", { 1 }, false) });
    CHECK (decode (w, out, &info, &err));
    CHECK (out.numChannels() == 1 && out.numSamples() == 4 && out.sampleRate == 48000.0 && out.ch[0][3] == -0.25f);
    // a chunk whose odd size claims the padding byte that does not exist
    w = riff ({ chunkLE ("fmt ", fmtBody (1, 1, 48000, 16)), chunkLE ("data", { 0x00, 0x40, 0x7F }, false) });
    CHECK (decode (w, out, &info, &err) && out.numSamples() == 1);
    // recipe chunk: oversized claims are clipped, embedded zero padding is trimmed
    Bytes rc; tag (rc, "cbr2"); le32 (rc, 0x7FFFFFFFu); for (char c : std::string ("{\"a\":1}")) rc.push_back ((uint8_t) c); rc.push_back (0);
    w = riff ({ chunkLE ("fmt ", fmtBody (1, 1, 48000, 16)), chunkLE ("data", data16), rc });
    CHECK (decode (w, out, &info, &err) && info.recipeJson == "{\"a\":1}");

    // limits
    AudioReadLimits lim; lim.maxChannels = 1;
    w = wav (fmtBody (1, 2, 48000, 16));
    CHECK (! decodeAudio (w.data(), w.size(), out, &info, &err, lim));
    lim = {}; lim.maxSeconds = 3.0 / 48000.0;
    w = wav (fmtBody (1, 1, 48000, 16));
    CHECK (! decodeAudio (w.data(), w.size(), out, &info, &err, lim) && err == "audio is too long");
    lim.maxSeconds = 4.0 / 48000.0;
    CHECK (decodeAudio (w.data(), w.size(), out, &info, &err, lim));
    lim.maxSeconds = std::numeric_limits<double>::quiet_NaN();
    CHECK (! decodeAudio (w.data(), w.size(), out, &info, &err, lim));
    lim = {}; lim.maxBytes = w.size() - 1;
    CHECK (! decodeAudio (w.data(), w.size(), out, &info, &err, lim) && err == "file is too large");
}

TEST (audiofile_resample_sine_amplitude)
{
    const int n = 48000;
    AudioBuffer in (1, n, 48000.0);
    for (int i = 0; i < n; ++i) in.ch[0][(size_t) i] = (float) (0.5 * std::sin (kTwoPi * 1000.0 * i / 48000.0));
    const AudioBuffer mid = resample (in, 44100.0);
    CHECK (mid.sampleRate == 44100.0 && mid.numSamples() == 44100);
    const AudioBuffer back = resample (mid, 48000.0);
    CHECK (back.sampleRate == 48000.0 && back.numSamples() == n);
    const double ref = rms (in.ch[0], 4800, 43200);
    CHECK_NEAR (gainToDb (rms (mid.ch[0], 4410, 39690) / ref), 0.0, 0.01);
    CHECK_NEAR (gainToDb (rms (back.ch[0], 4800, 43200) / ref), 0.0, 0.01);
    // and the waveform itself is preserved (phase / timing), far better than the 0.01 dB requirement
    double worst = 0;
    for (int i = 4800; i < 43200; ++i) worst = std::max (worst, (double) std::abs (back.ch[0][(size_t) i] - in.ch[0][(size_t) i]));
    CHECK (worst < 1.0e-5);
    // 19 kHz survives a 48k -> 44.1k -> 48k trip as well
    for (int i = 0; i < n; ++i) in.ch[0][(size_t) i] = (float) (0.5 * std::sin (kTwoPi * 19000.0 * i / 48000.0));
    const AudioBuffer back19 = resample (resample (in, 44100.0), 48000.0);
    CHECK_NEAR (gainToDb (rms (back19.ch[0], 4800, 43200) / rms (in.ch[0], 4800, 43200)), 0.0, 0.01);
    // DC gain is exactly one
    AudioBuffer dc (1, 4000, 48000.0);
    for (auto& v : dc.ch[0]) v = 1.0f;
    const AudioBuffer dcOut = resample (dc, 44100.0);
    for (int i = 500; i < 3000; ++i) CHECK_NEAR (dcOut.ch[0][(size_t) i], 1.0, 2e-6);
}

TEST (audiofile_resample_impulse_timing)
{
    AudioBuffer in (2, 9600, 48000.0);
    in.ch[0][4800] = 1.0f;     // t = 0.1 s
    in.ch[1][0] = 1.0f;        // t = 0
    struct Case { double rate; int at; };
    for (Case c : { Case { 44100.0, 4410 }, Case { 96000.0, 9600 }, Case { 24000.0, 2400 }, Case { 47999.5, -1 }, Case { 32000.0, 3200 } })
    {
        const AudioBuffer out = resample (in, c.rate);
        CHECK (out.numChannels() == 2 && out.sampleRate == c.rate);
        CHECK (std::abs (out.numSamples() - 9600 * c.rate / 48000.0) < 1.0);
        int peak = 0;
        for (int i = 0; i < out.numSamples(); ++i) if (std::abs (out.ch[0][(size_t) i]) > std::abs (out.ch[0][(size_t) peak])) peak = i;
        if (c.at >= 0)
        {
            CHECK (peak == c.at);
            // symmetric (zero-phase) around the peak
            for (int k = 1; k < 50; ++k) CHECK_NEAR (out.ch[0][(size_t) (peak + k)], out.ch[0][(size_t) (peak - k)], 1e-6);
        }
        else CHECK (std::abs (peak - 4800) <= 1);
        int peak0 = 0;
        for (int i = 0; i < out.numSamples(); ++i) if (std::abs (out.ch[1][(size_t) i]) > std::abs (out.ch[1][(size_t) peak0])) peak0 = i;
        CHECK (peak0 == 0);
        // band-limited impulse height = cutoff ratio
        const double expect = 0.96 * std::min (1.0, c.rate / 48000.0);
        CHECK_NEAR (out.ch[0][(size_t) peak], expect, c.at >= 0 ? 1e-3 : 0.02);
    }
    // upsampling keeps the original samples' energy scaling: 48k -> 96k -> 48k restores the impulse
    const AudioBuffer rt = resample (resample (in, 96000.0), 48000.0);
    CHECK_NEAR (rt.ch[0][4800], 0.96, 0.01);
}

TEST (audiofile_resample_stopband)
{
    const int n = 96000;
    AudioBuffer in (1, n, 96000.0);
    for (int i = 0; i < n; ++i) in.ch[0][(size_t) i] = (float) std::sin (kTwoPi * 30000.0 * i / 96000.0);
    const AudioBuffer out = resample (in, 48000.0);
    CHECK (out.numSamples() == 48000);
    const double att = gainToDb (rms (out.ch[0], 4800, 43200) / rms (in.ch[0], 9600, 86400));
    std::printf ("  96k->48k, 30 kHz tone: %.1f dB\n", att);
    CHECK (att < -100.0);
    // right at the edge of the stopband (24.5 kHz) and through the non-rational path too
    for (int i = 0; i < n; ++i) in.ch[0][(size_t) i] = (float) std::sin (kTwoPi * 24500.0 * i / 96000.0);
    CHECK (gainToDb (rms (resample (in, 48000.0).ch[0], 4800, 43200) / rms (in.ch[0], 9600, 86400)) < -100.0);
    for (int i = 0; i < n; ++i) in.ch[0][(size_t) i] = (float) std::sin (kTwoPi * 30000.0 * i / 96000.0);
    const AudioBuffer irr = resample (in, 48000.25);
    const double attIrr = gainToDb (rms (irr.ch[0], 4800, 43200) / rms (in.ch[0], 9600, 86400));
    std::printf ("  96k->48000.25: %.1f dB\n", attIrr);
    CHECK (attIrr < -100.0);
    // upsampling images: 20 kHz at 44.1k -> 96k must not leave an image at 24.1 kHz
    AudioBuffer lo (1, 44100, 44100.0);
    for (int i = 0; i < 44100; ++i) lo.ch[0][(size_t) i] = (float) std::sin (kTwoPi * 20000.0 * i / 44100.0);
    const AudioBuffer up = resample (lo, 96000.0);
    double re = 0, im = 0, re0 = 0, im0 = 0; int cnt = 0;
    for (int i = 9600; i < 86400; ++i, ++cnt)
    {
        const double w = 0.5 - 0.5 * std::cos (kTwoPi * (i - 9600) / 76800.0), v = up.ch[0][(size_t) i] * w;
        re += v * std::cos (kTwoPi * 24100.0 * i / 96000.0); im += v * std::sin (kTwoPi * 24100.0 * i / 96000.0);
        re0 += v * std::cos (kTwoPi * 20000.0 * i / 96000.0); im0 += v * std::sin (kTwoPi * 20000.0 * i / 96000.0);
    }
    const double image = gainToDb (std::hypot (re, im) / std::hypot (re0, im0));
    std::printf ("  44.1k->96k image: %.1f dB\n", image);
    CHECK (image < -100.0);
}

TEST (audiofile_resample_edge_cases)
{
    AudioBuffer in (2, 100, 48000.0);
    in.ch[0][10] = 1.0f;
    CHECK (resample (in, 48000.0).ch == in.ch);
    for (double bad : { 0.0, -44100.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), 1e12, 1.0 })
    {
        const AudioBuffer r = resample (in, bad);
        CHECK (r.ch == in.ch && r.sampleRate == 48000.0);
    }
    AudioBuffer weird = in; weird.sampleRate = 0;
    CHECK (resample (weird, 48000.0).ch == in.ch);
    AudioBuffer empty; empty.sampleRate = 44100.0;
    CHECK (resample (empty, 48000.0).numChannels() == 0);
    AudioBuffer zero (2, 0, 44100.0);
    const AudioBuffer z = resample (zero, 48000.0);
    CHECK (z.numChannels() == 2 && z.numSamples() == 0 && z.sampleRate == 48000.0);
    // extreme but allowed ratios stay bounded and finite
    const AudioBuffer down = resample (in, 8000.0 / 64);   // 384:1
    CHECK (down.numChannels() == 2 && down.numSamples() == 1 && std::isfinite (down.ch[0][0]));
    AudioBuffer tiny (1, 3, 8000.0); tiny.ch[0] = { 1, 1, 1 };
    const AudioBuffer upx = resample (tiny, 384000.0);
    CHECK (upx.numSamples() == 144);
    for (float v : upx.ch[0]) CHECK (std::isfinite (v) && std::abs (v) < 2.0f);
    AudioBuffer ragged (2, 50, 48000.0); ragged.ch[1].resize (20);
    const AudioBuffer rr = resample (ragged, 96000.0);
    CHECK (rr.ch[0].size() == 100 && rr.ch[1].size() == 40);
}
