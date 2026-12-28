#include "test.h"
#include "cbr2/acoustics.h"
using namespace cbr2;
TEST (acoustics_air_iso9613)
{
    AirConditions a; // 20 C, 50 %, 101.325 kPa
    // ISO 9613-1 table values (dB/km): 1 kHz: 4.66, 4 kHz: 28.0 (approx), 8 kHz: 105 (approx)
    CHECK_NEAR (airAttenuationDbPerMetre (1000, a) * 1000, 4.66, 0.3);
    CHECK_NEAR (airAttenuationDbPerMetre (4000, a) * 1000, 28.0, 2.0);
    CHECK_NEAR (airAttenuationDbPerMetre (8000, a) * 1000, 105.0, 8.0);
    CHECK_NEAR (speedOfSound (a), 343.2, 0.3);
}
TEST (acoustics_stats_and_materials)
{
    CHECK (materialLibrary().size() >= 30);
    for (auto& m : materialLibrary()) for (int b = 0; b < kNumBands; ++b) { CHECK (m.absorption[(size_t) b] > 0 && m.absorption[(size_t) b] <= 1.0); CHECK (m.scattering[(size_t) b] >= 0 && m.scattering[(size_t) b] < 1.0); }
    std::array<Material, kNumFaces> f; for (auto& m : f) m = findMaterial ("plaster");
    const auto st = shoeboxStats ({ 5, 4, 3 }, f, {});
    CHECK_NEAR (st.volume, 60, 1e-9); CHECK_NEAR (st.surface, 94, 1e-9);
    CHECK (st.eyringT60[4] < st.sabineT60[4]);
    CHECK_NEAR (st.sabineT60[4], 0.161 * 60 / (94 * 0.03 + 4 * airEnergyCoefficients ({})[4] * 60), 0.05);
}
