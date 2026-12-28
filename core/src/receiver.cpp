#include "cbr2/receiver.h"
#include <map>

namespace cbr2 {

namespace {
// Realistic pattern drift over frequency (pressure capsules get directional at HF, gradient capsules
// open up slightly at LF). Values per octave band 63 Hz .. 16 kHz.
constexpr BandArray pOmni   { 1.00, 1.00, 1.00, 1.00, 0.99, 0.97, 0.92, 0.84, 0.76 };
constexpr BandArray pWide   { 0.72, 0.71, 0.70, 0.70, 0.70, 0.69, 0.67, 0.63, 0.58 };
constexpr BandArray pCard   { 0.58, 0.54, 0.51, 0.50, 0.50, 0.50, 0.49, 0.46, 0.42 };
constexpr BandArray pSuper  { 0.44, 0.40, 0.38, 0.37, 0.37, 0.37, 0.36, 0.34, 0.31 };
constexpr BandArray pHyper  { 0.32, 0.28, 0.26, 0.25, 0.25, 0.25, 0.25, 0.24, 0.22 };
constexpr BandArray pFig8   { 0.03, 0.01, 0.00, 0.00, 0.00, 0.00, 0.00, 0.00, 0.00 };

Vec3 azimuth (double deg) { const double a = deg * kPi / 180.0; return { std::cos (a), std::sin (a), 0.0 }; } // + = left
Capsule cap (const BandArray& p, double azDeg, Vec3 off = {}) { Capsule c; c.pattern = p; c.axis = azimuth (azDeg); c.offset = off; return c; }
}

const std::vector<MicArrayInfo>& micArrayList()
{
    static const std::vector<MicArrayInfo> list {
        { "binaural",   "Binaural (HRTF)",   "Dummy-head listening over headphones", 0, 0, false, false },
        { "ortf",       "ORTF",              "Two cardioids, 110 deg, 17 cm",        110, 0.17, true, true },
        { "xy",         "XY",                "Coincident cardioids, 90 deg",         90, 0, true, false },
        { "ab",         "AB spaced omnis",   "Two omnis, 40 cm apart",               0, 0.40, false, true },
        { "nos",        "NOS",               "Two cardioids, 90 deg, 30 cm",         90, 0.30, true, true },
        { "blumlein",   "Blumlein",          "Crossed figure-8s, 90 deg",            90, 0, true, false },
        { "ms",         "Mid/Side",          "Cardioid mid + figure-8 side",         0, 0, false, false },
        { "decca",      "Decca tree",        "Three omnis, 2 m wide, centre 1 m ahead", 0, 2.0, false, true },
        { "wide_ab",    "Wide AB",           "Two omnis, 1.5 m apart (hall outriggers)", 0, 1.5, false, true },
        { "mono_omni",  "Mono omni",         "Single omnidirectional microphone",    0, 0, false, false },
        { "mono_card",  "Mono cardioid",     "Single cardioid facing the source",    0, 0, false, false },
        { "mono_super", "Mono supercardioid","Single supercardioid",                 0, 0, false, false },
        { "mono_fig8",  "Mono figure-8",     "Single figure-8 (ribbon)",             0, 0, false, false },
        { "surround51", "5.0 surround array","L R C Ls Rs cardioid array (ITU angles)", 0, 0, false, false },
        { "ambi1",      "Ambisonics 1st order", "AmbiX, 4 channels",                 0, 0, false, false },
        { "ambi3",      "Ambisonics 3rd order", "AmbiX, 16 channels",                0, 0, false, false },
    };
    return list;
}

MicArray makeMicArray (const std::string& id, double angleDeg, double spacingM)
{
    MicArray m; m.id = id;
    const MicArrayInfo* info = nullptr;
    for (const auto& i : micArrayList()) if (i.id == id) info = &i;
    if (info == nullptr) { m.id = "mono_omni"; m.name = "Mono omni"; m.capsules = { cap (pOmni, 0) }; m.channelNames = { "M" }; return m; }
    m.name = info->name;
    const double ang = sanitize (angleDeg, 0.0, 180.0, info->defaultAngleDeg) * 0.5;
    const double sp = sanitize (spacingM, 0.0, 10.0, info->defaultSpacingM) * 0.5;
    const Vec3 L { 0, sp, 0 }, R { 0, -sp, 0 };
    if      (id == "ortf" || id == "nos") m.capsules = { cap (pCard, ang, L), cap (pCard, -ang, R) };
    else if (id == "xy")        m.capsules = { cap (pCard, ang), cap (pCard, -ang) };
    else if (id == "ab" || id == "wide_ab") m.capsules = { cap (pOmni, 0, L), cap (pOmni, 0, R) };
    else if (id == "blumlein")  m.capsules = { cap (pFig8, ang), cap (pFig8, -ang) };
    else if (id == "ms")        { m.capsules = { cap (pCard, 0), cap (pFig8, 90) }; m.matrix = { { 0.7071f, 0.7071f }, { 0.7071f, -0.7071f } }; }
    else if (id == "decca")     { m.capsules = { cap (pOmni, 0, L), cap (pOmni, 0, R), cap (pOmni, 0, { sp, 0, 0 }) }; m.matrix = { { 1, 0, 0.7071f }, { 0, 1, 0.7071f } }; }
    else if (id == "mono_omni") m.capsules = { cap (pOmni, 0) };
    else if (id == "mono_card") m.capsules = { cap (pCard, 0) };
    else if (id == "mono_super") m.capsules = { cap (pSuper, 0) };
    else if (id == "mono_fig8") m.capsules = { cap (pFig8, 0) };
    else if (id == "surround51")
    {
        m.capsules = { cap (pCard, 30, { 0.1, 0.2, 0 }), cap (pCard, -30, { 0.1, -0.2, 0 }), cap (pCard, 0, { 0.2, 0, 0 }),
                       cap (pCard, 110, { -0.3, 0.3, 0 }), cap (pCard, -110, { -0.3, -0.3, 0 }) };
        m.channelNames = { "L", "R", "C", "Ls", "Rs" };
    }
    else m.capsules = { cap (pOmni, 0) };
    if (m.channelNames.empty()) m.channelNames = m.numOutputs() == 2 ? std::vector<std::string> { "L", "R" } : std::vector<std::string> { "M" };
    return m;
}

namespace {

class MicReceiver final : public Receiver
{
public:
    explicit MicReceiver (MicArray a) : arr (std::move (a))
    {
        if (arr.capsules.empty()) arr.capsules.push_back ({});
        if (arr.capsules.size() > (size_t) kMaxChannels) arr.capsules.resize ((size_t) kMaxChannels);
        for (auto& c : arr.capsules)
        {
            c.axis = c.axis.normalized();
            c.gain = sanitize (c.gain, 0.0, 16.0, 1.0);
            for (auto& p : c.pattern) p = sanitize (p, 0.0, 1.0, 1.0);
            c.offset = { sanitize (c.offset.x, -20.0, 20.0, 0.0), sanitize (c.offset.y, -20.0, 20.0, 0.0), sanitize (c.offset.z, -20.0, 20.0, 0.0) };
        }
        for (auto& row : arr.matrix) row.resize (arr.capsules.size(), 0.0f);
    }
    int numChannels() const override { return (int) arr.capsules.size(); }
    std::string describe() const override { return arr.name; }
    void response (const Vec3& u, double sr, int fftSize, std::complex<float>* g, double* delay) const override
    {
        const int bins = fftSize / 2 + 1;
        const auto& a = patternTable (sr, fftSize);
        for (size_t c = 0; c < arr.capsules.size(); ++c)
        {
            const auto& cp = arr.capsules[c];
            const float cs = (float) cp.axis.dot (u), gn = (float) cp.gain;
            const float* ac = &a[c * (size_t) bins];
            for (int k = 0; k < bins; ++k) g[c * (size_t) bins + (size_t) k] = gn * (ac[k] + (1.0f - ac[k]) * cs);
            delay[c] = -cp.offset.dot (u) / 343.0;   // a capsule displaced towards the wave hears it earlier
        }
    }
    LfTap lfTap (int ch) const override
    {
        const auto& cp = arr.capsules[(size_t) ch];
        LfTap t; t.offset = cp.offset; t.omni = cp.gain * cp.pattern[1]; t.fig8 = cp.axis * (cp.gain * (1.0 - cp.pattern[1]));
        return t;
    }
    const std::vector<std::vector<float>>* outputMatrix() const override { return arr.matrix.empty() ? nullptr : &arr.matrix; }
private:
    const std::vector<float>& patternTable (double sr, int fftSize) const
    {
        std::lock_guard<std::mutex> lock (mutex);
        auto& t = tables[{ sr, fftSize }];
        if (t.empty())
        {
            const int bins = fftSize / 2 + 1;
            t.resize (arr.capsules.size() * (size_t) bins);
            for (size_t c = 0; c < arr.capsules.size(); ++c)
                for (int k = 0; k < bins; ++k) t[c * (size_t) bins + (size_t) k] = (float) interpolateBands (arr.capsules[c].pattern, k * sr / fftSize);
        }
        return t;
    }
    MicArray arr;
    mutable std::mutex mutex;
    mutable std::map<std::pair<double, int>, std::vector<float>> tables;
};

class AmbiReceiver final : public Receiver
{
public:
    explicit AmbiReceiver (int o) : order (clampv (o, 0, kMaxAmbiOrder)) {}
    int numChannels() const override { return ambiChannels (order); }
    std::string describe() const override { return "Ambisonics order " + std::to_string (order); }
    void response (const Vec3& u, double, int fftSize, std::complex<float>* g, double* delay) const override
    {
        double y[kMaxAmbiChannels]; sphericalHarmonicsN3D (u, order, y);
        const int bins = fftSize / 2 + 1, n = numChannels();
        for (int c = 0; c < n; ++c) { for (int k = 0; k < bins; ++k) g[(size_t) c * (size_t) bins + (size_t) k] = (float) y[c]; delay[c] = 0.0; }
    }
    LfTap lfTap (int ch) const override
    {
        LfTap t; t.omni = ch == 0 ? 1.0 : 0.0;
        const double s3 = std::sqrt (3.0);
        if (ch == 1) t.fig8 = { 0, s3, 0 }; else if (ch == 2) t.fig8 = { 0, 0, s3 }; else if (ch == 3) t.fig8 = { s3, 0, 0 };
        return t;
    }
private:
    int order;
};

class BinauralReceiver final : public Receiver
{
public:
    BinauralReceiver (std::shared_ptr<const HrtfSet> s, bool d) : set (std::move (s)), dfe (d)
    {
        if (set == nullptr || ! set->valid()) set = std::make_shared<HrtfSet> (makeSphericalHeadHrtf());
    }
    int numChannels() const override { return 2; }
    std::string describe() const override { return "Binaural (" + set->name + ")"; }
    void response (const Vec3& u, double sr, int fftSize, std::complex<float>* g, double* delay) const override
    {
        const auto& m = model (sr, fftSize);
        m.response (u, g, g + m.numBins(), delay[0], delay[1]);
    }
    LfTap lfTap (int ch) const override { LfTap t; t.offset = { 0, ch == 0 ? 0.0875 : -0.0875, 0 }; t.omni = 1.0; return t; }
private:
    const HrtfModel& model (double sr, int fftSize) const
    {
        std::lock_guard<std::mutex> lock (mutex);
        auto& m = models[{ sr, fftSize }];
        if (m == nullptr) m = std::make_unique<HrtfModel> (*set, sr, fftSize, dfe);
        return *m;
    }
    std::shared_ptr<const HrtfSet> set; bool dfe;
    mutable std::mutex mutex;
    mutable std::map<std::pair<double, int>, std::unique_ptr<HrtfModel>> models;
};
}

std::shared_ptr<Receiver> makeMicReceiver (const MicArray& a) { return std::make_shared<MicReceiver> (a); }
std::shared_ptr<Receiver> makeAmbisonicReceiver (int order) { return std::make_shared<AmbiReceiver> (order); }
std::shared_ptr<Receiver> makeBinauralReceiver (std::shared_ptr<const HrtfSet> set, bool dfe) { return std::make_shared<BinauralReceiver> (std::move (set), dfe); }

} // namespace cbr2
