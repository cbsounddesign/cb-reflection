// Spectral helpers used by the renderers.
#pragma once
#include "common.h"
#include <complex>

namespace cbr2 {
/// logMag: natural-log magnitude on the N/2+1 bins of an N-point FFT (N power of two).
/// Returns the complex minimum-phase log spectrum (log|H| + j*phase) on the same bins.
std::vector<std::complex<double>> minimumPhaseLog (const std::vector<double>& logMag);
/// Band-limited upsampling by an integer factor (Kaiser-windowed sinc). Output length = n * factor.
std::vector<float> upsampleInteger (const std::vector<float>& x, int factor);
}
