#include "cbr2/acoustics.h"

namespace cbr2 {

namespace {
Material mk (const char* id, const char* name, const char* cat, BandArray a, BandArray s)
{
    Material m; m.id = id; m.name = name; m.category = cat; m.absorption = a; m.scattering = s; return m;
}
// scattering presets
constexpr BandArray sSmooth  { 0.03, 0.03, 0.04, 0.05, 0.06, 0.08, 0.10, 0.12, 0.14 };
constexpr BandArray sPlain   { 0.05, 0.05, 0.06, 0.08, 0.10, 0.13, 0.16, 0.20, 0.22 };
constexpr BandArray sRough   { 0.08, 0.10, 0.12, 0.16, 0.22, 0.30, 0.40, 0.48, 0.52 };
constexpr BandArray sFurnish { 0.20, 0.25, 0.35, 0.45, 0.55, 0.62, 0.68, 0.70, 0.72 };
constexpr BandArray sDiffuse { 0.10, 0.18, 0.35, 0.65, 0.82, 0.88, 0.90, 0.90, 0.90 };
constexpr BandArray sSeats   { 0.30, 0.40, 0.50, 0.60, 0.70, 0.72, 0.74, 0.75, 0.75 };
}

const std::vector<Material>& materialLibrary()
{
    static const std::vector<Material> lib {
        //                                                        63    125   250   500   1k    2k    4k    8k    16k
        mk ("concrete_painted", "Concrete, painted",    "Hard",   { 0.01, 0.01, 0.01, 0.02, 0.02, 0.02, 0.02, 0.03, 0.03 }, sSmooth),
        mk ("concrete_rough",   "Concrete, rough",      "Hard",   { 0.02, 0.02, 0.03, 0.03, 0.03, 0.04, 0.07, 0.08, 0.09 }, sRough),
        mk ("brick",            "Brick, unglazed",      "Hard",   { 0.02, 0.03, 0.03, 0.03, 0.04, 0.05, 0.07, 0.08, 0.09 }, sRough),
        mk ("plaster",          "Plaster on masonry",   "Hard",   { 0.01, 0.01, 0.02, 0.02, 0.03, 0.04, 0.05, 0.05, 0.06 }, sPlain),
        mk ("stone",            "Stone / marble",       "Hard",   { 0.01, 0.01, 0.01, 0.01, 0.02, 0.02, 0.02, 0.03, 0.03 }, sSmooth),
        mk ("rock",             "Natural rock",         "Hard",   { 0.02, 0.02, 0.03, 0.04, 0.05, 0.05, 0.05, 0.06, 0.07 }, { 0.30, 0.40, 0.55, 0.65, 0.75, 0.80, 0.80, 0.80, 0.80 }),
        mk ("masonry_ornate",   "Old masonry, ornate",  "Hard",   { 0.07, 0.06, 0.05, 0.05, 0.05, 0.06, 0.07, 0.08, 0.09 }, { 0.20, 0.30, 0.40, 0.50, 0.60, 0.62, 0.64, 0.65, 0.65 }),
        mk ("tiles",            "Ceramic tiles",        "Hard",   { 0.01, 0.01, 0.01, 0.01, 0.02, 0.02, 0.02, 0.03, 0.03 }, sSmooth),
        mk ("linoleum",         "Linoleum on concrete", "Floor",  { 0.02, 0.02, 0.03, 0.03, 0.03, 0.03, 0.02, 0.02, 0.02 }, sSmooth),
        mk ("wood_floor",       "Wooden floor",         "Floor",  { 0.18, 0.15, 0.11, 0.10, 0.07, 0.06, 0.07, 0.07, 0.08 }, sPlain),
        mk ("stage_floor",      "Stage floor, hollow",  "Floor",  { 0.40, 0.30, 0.20, 0.17, 0.15, 0.10, 0.08, 0.08, 0.08 }, sPlain),
        mk ("carpet",           "Carpet on concrete",   "Floor",  { 0.01, 0.02, 0.06, 0.14, 0.37, 0.60, 0.65, 0.68, 0.70 }, sPlain),
        mk ("carpet_thick",     "Thick carpet, underlay","Floor", { 0.05, 0.08, 0.24, 0.57, 0.69, 0.71, 0.73, 0.75, 0.75 }, sRough),
        mk ("plasterboard",     "Plasterboard on studs","Wall",   { 0.25, 0.29, 0.10, 0.05, 0.04, 0.07, 0.09, 0.10, 0.10 }, sPlain),
        mk ("wood_panel",       "Wood panelling",       "Wall",   { 0.35, 0.30, 0.25, 0.15, 0.10, 0.10, 0.10, 0.10, 0.10 }, sPlain),
        mk ("wood_heavy",       "Solid timber",         "Wall",   { 0.12, 0.10, 0.08, 0.07, 0.06, 0.06, 0.06, 0.07, 0.07 }, sPlain),
        mk ("glass",            "Window glass",         "Wall",   { 0.40, 0.35, 0.25, 0.18, 0.12, 0.07, 0.04, 0.03, 0.03 }, sSmooth),
        mk ("glass_heavy",      "Heavy glazing",        "Wall",   { 0.20, 0.18, 0.06, 0.04, 0.03, 0.02, 0.02, 0.02, 0.02 }, sSmooth),
        mk ("metal",            "Sheet metal",          "Wall",   { 0.12, 0.10, 0.07, 0.05, 0.04, 0.03, 0.03, 0.03, 0.03 }, sSmooth),
        mk ("curtain_light",    "Light curtain",        "Soft",   { 0.02, 0.03, 0.04, 0.11, 0.17, 0.24, 0.35, 0.40, 0.45 }, sPlain),
        mk ("curtain_heavy",    "Heavy curtain",        "Soft",   { 0.05, 0.07, 0.31, 0.49, 0.75, 0.70, 0.60, 0.60, 0.60 }, sRough),
        mk ("acoustic_panel",   "Acoustic panel",       "Soft",   { 0.15, 0.30, 0.60, 0.80, 0.90, 0.90, 0.85, 0.85, 0.80 }, sPlain),
        mk ("acoustic_ceiling", "Acoustic ceiling tile","Soft",   { 0.40, 0.45, 0.55, 0.65, 0.80, 0.88, 0.90, 0.88, 0.85 }, sPlain),
        mk ("absorber_thick",   "Broadband absorber",   "Soft",   { 0.35, 0.65, 0.95, 0.99, 0.99, 0.99, 0.98, 0.97, 0.95 }, sPlain),
        mk ("foam",             "Acoustic foam 5 cm",   "Soft",   { 0.05, 0.10, 0.25, 0.60, 0.85, 0.90, 0.92, 0.92, 0.90 }, sRough),
        mk ("upholstery",       "Upholstery / car trim","Soft",   { 0.20, 0.30, 0.45, 0.60, 0.70, 0.75, 0.78, 0.80, 0.80 }, sFurnish),
        mk ("bookshelf",        "Filled bookshelf",     "Furnished", { 0.25, 0.30, 0.40, 0.40, 0.35, 0.30, 0.30, 0.30, 0.30 }, sFurnish),
        mk ("furnished_wall",   "Furnished wall",       "Furnished", { 0.15, 0.18, 0.20, 0.22, 0.25, 0.28, 0.30, 0.32, 0.32 }, sFurnish),
        mk ("diffuser",         "Wooden diffuser",      "Furnished", { 0.10, 0.12, 0.15, 0.15, 0.12, 0.10, 0.10, 0.10, 0.10 }, sDiffuse),
        mk ("audience",         "Audience, seated",     "Seating", { 0.30, 0.50, 0.70, 0.82, 0.90, 0.93, 0.90, 0.88, 0.85 }, sSeats),
        mk ("seats_empty",      "Upholstered seats, empty", "Seating", { 0.25, 0.40, 0.58, 0.70, 0.78, 0.80, 0.78, 0.76, 0.74 }, sSeats),
        mk ("pews",             "Wooden pews",          "Seating", { 0.08, 0.10, 0.12, 0.15, 0.17, 0.18, 0.20, 0.20, 0.20 }, sSeats),
        mk ("water",            "Water surface",        "Outdoor", { 0.01, 0.01, 0.01, 0.01, 0.02, 0.02, 0.03, 0.03, 0.03 }, sSmooth),
        mk ("grass",            "Grass / soil",         "Outdoor", { 0.05, 0.11, 0.26, 0.60, 0.69, 0.92, 0.99, 0.99, 0.99 }, sFurnish),
        mk ("forest_edge",      "Trees / vegetation",   "Outdoor", { 0.10, 0.15, 0.25, 0.40, 0.55, 0.65, 0.75, 0.80, 0.80 }, { 0.50, 0.60, 0.70, 0.80, 0.85, 0.90, 0.90, 0.90, 0.90 }),
        mk ("open",             "Open (no surface)",    "Outdoor", { 1, 1, 1, 1, 1, 1, 1, 1, 1 }, sSmooth),
    };
    return lib;
}

const Material& findMaterial (const std::string& id)
{
    const auto& lib = materialLibrary();
    for (const auto& m : lib) if (m.id == id) return m;
    return lib[3];
}

Material sanitizeMaterial (Material m)
{
    if (m.id.size() > 64) m.id.resize (64);
    if (m.name.size() > 128) m.name.resize (128);
    if (m.category.size() > 64) m.category.resize (64);
    for (auto& a : m.absorption) a = sanitize (a, 0.001, 1.0, 0.1);
    for (auto& s : m.scattering) s = sanitize (s, 0.0, 0.99, 0.1);
    return m;
}

AirConditions sanitizeAir (AirConditions a)
{
    a.temperatureC = sanitize (a.temperatureC, -30.0, 50.0, 20.0);
    a.humidityPercent = sanitize (a.humidityPercent, 5.0, 100.0, 50.0);
    a.pressureKPa = sanitize (a.pressureKPa, 60.0, 110.0, 101.325);
    return a;
}

double speedOfSound (const AirConditions& a) { return 331.3 * std::sqrt ((a.temperatureC + 273.15) / 273.15); }

double airAttenuationDbPerMetre (double f, const AirConditions& air)
{
    const double T = air.temperatureC + 273.15, T0 = 293.15, T01 = 273.16;
    const double pr = air.pressureKPa / 101.325;
    const double psat = std::pow (10.0, -6.8346 * std::pow (T01 / T, 1.261) + 4.6151);
    const double h = air.humidityPercent * psat / pr;
    const double frO = pr * (24.0 + 4.04e4 * h * (0.02 + h) / (0.391 + h));
    const double frN = pr * std::pow (T / T0, -0.5) * (9.0 + 280.0 * h * std::exp (-4.170 * (std::pow (T / T0, -1.0 / 3.0) - 1.0)));
    const double f2 = f * f;
    return 8.686 * f2 * (1.84e-11 / pr * std::sqrt (T / T0)
                         + std::pow (T / T0, -2.5) * (0.01275 * std::exp (-2239.1 / T) / (frO + f2 / frO)
                                                      + 0.1068 * std::exp (-3352.0 / T) / (frN + f2 / frN)));
}

BandArray airEnergyCoefficients (const AirConditions& air)
{
    BandArray m {};
    for (int b = 0; b < kNumBands; ++b) m[(size_t) b] = airAttenuationDbPerMetre (kBandHz[(size_t) b], air) / 4.342944819;
    return m;
}

RoomStats shoeboxStats (const Vec3& size, const std::array<Material, kNumFaces>& faces, const AirConditions& air)
{
    RoomStats st;
    const double areas[kNumFaces] { size.y * size.z, size.y * size.z, size.x * size.z, size.x * size.z, size.x * size.y, size.x * size.y };
    st.volume = size.x * size.y * size.z;
    st.surface = 2 * (areas[0] + areas[2] + areas[4]);
    st.meanFreePath = 4 * st.volume / st.surface;
    const double c = speedOfSound (air);
    const double k = 24.0 * std::log (10.0) / c;
    const BandArray m = airEnergyCoefficients (air);
    for (int b = 0; b < kNumBands; ++b)
    {
        double A = 0;
        for (int f = 0; f < kNumFaces; ++f) A += areas[f] * faces[(size_t) f].absorption[(size_t) b];
        const double am = clampv (A / st.surface, 1e-4, 0.9999);
        st.meanAbsorption[(size_t) b] = am;
        const double airTerm = 4 * m[(size_t) b] * st.volume;
        st.sabineT60[(size_t) b] = k * st.volume / (st.surface * am + airTerm);
        st.eyringT60[(size_t) b] = k * st.volume / (-st.surface * std::log (1 - am) + airTerm);
    }
    st.t60Mid = 0.5 * (st.eyringT60[3] + st.eyringT60[4]);
    st.schroederHz = 2000.0 * std::sqrt (st.t60Mid / st.volume);
    st.mixingTimeSec = 0.001 * std::sqrt (st.volume);
    const double Amid = 0.5 * (-st.surface * std::log (1 - st.meanAbsorption[3]) - st.surface * std::log (1 - st.meanAbsorption[4]));
    st.criticalDistance = std::sqrt (Amid / (16.0 * kPi));
    return st;
}

} // namespace cbr2
