// Room-acoustic building blocks: materials, air absorption (ISO 9613-1), statistical predictions.
#pragma once
#include "filters.h"

namespace cbr2 {

struct Material
{
    std::string id, name, category;
    BandArray absorption {};   // random-incidence absorption coefficient per octave band (63 Hz .. 16 kHz)
    BandArray scattering {};   // scattering coefficient per octave band
};

/// Built-in material library. Typical textbook values – see docs/materials.md for provenance notes.
const std::vector<Material>& materialLibrary();
/// Lookup by id; returns a neutral plaster-like material if the id is unknown.
const Material& findMaterial (const std::string& id);
Material sanitizeMaterial (Material m);

struct AirConditions
{
    double temperatureC = 20.0;
    double humidityPercent = 50.0;
    double pressureKPa = 101.325;
};
AirConditions sanitizeAir (AirConditions a);
double speedOfSound (const AirConditions&);
/// Pure-tone atmospheric attenuation in dB per metre (ISO 9613-1).
double airAttenuationDbPerMetre (double freqHz, const AirConditions&);
/// Energy attenuation constant m (1/m) per octave band, I(x) = I0 * exp(-m x).
BandArray airEnergyCoefficients (const AirConditions&);

/// Shoebox faces: 0 = x-min (left), 1 = x-max (right), 2 = y-min (back), 3 = y-max (front), 4 = floor, 5 = ceiling.
inline constexpr int kNumFaces = 6;
struct RoomStats
{
    double volume = 0, surface = 0, meanFreePath = 0;
    BandArray meanAbsorption {}, sabineT60 {}, eyringT60 {};
    double t60Mid = 0;              // mean of 500 Hz and 1 kHz Eyring
    double schroederHz = 0;
    double mixingTimeSec = 0;       // ~ sqrt(V) ms
    double criticalDistance = 0;    // for an omni source, mid bands
};
RoomStats shoeboxStats (const Vec3& size, const std::array<Material, kNumFaces>& faces, const AirConditions&);

} // namespace cbr2
