#include "cbr2/spectral.h"
#include "cbr2/fft.h"

namespace cbr2 {

std::vector<std::complex<double>> minimumPhaseLog (const std::vector<double>& logMag)
{
    const int half = (int) logMag.size() - 1, N = 2 * half;
    std::vector<std::complex<double>> out ((size_t) half + 1);
    if (half < 1 || (N & (N - 1)) != 0) { for (size_t i = 0; i < out.size(); ++i) out[i] = logMag[i]; return out; }
    FFTd fft (N);
    std::vector<std::complex<double>> spec ((size_t) half + 1);
    for (int k = 0; k <= half; ++k) spec[(size_t) k] = logMag[(size_t) k];
    std::vector<double> cep ((size_t) N);
    fft.inverseReal (spec.data(), cep.data());
    for (int n = 1; n < half; ++n) cep[(size_t) n] *= 2.0;
    for (int n = half + 1; n < N; ++n) cep[(size_t) n] = 0.0;
    fft.forwardReal (cep.data(), out.data());
    return out;
}

static double besselI0 (double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 40; ++k) { term *= (x / (2.0 * k)) * (x / (2.0 * k)); sum += term; if (term < 1e-12 * sum) break; }
    return sum;
}

std::vector<float> upsampleInteger (const std::vector<float>& x, int L)
{
    if (L <= 1) return x;
    const int n = (int) x.size(), taps = 24; // per side, in input samples
    const double beta = 9.0, cutoff = 0.9;
    std::vector<float> y ((size_t) n * (size_t) L, 0.0f);
    // polyphase table
    std::vector<float> table ((size_t) L * (size_t) (2 * taps));
    for (int p = 0; p < L; ++p)
        for (int j = 0; j < 2 * taps; ++j)
        {
            const double t = (j - taps + 1) - (double) p / L;   // distance in input samples from tap j to output point
            const double w = std::abs (t) < taps ? besselI0 (beta * std::sqrt (1 - (t / taps) * (t / taps))) / besselI0 (beta) : 0.0;
            const double a = kPi * t * cutoff;
            table[(size_t) p * (size_t) (2 * taps) + (size_t) j] = (float) (cutoff * (std::abs (a) < 1e-9 ? 1.0 : std::sin (a) / a) * w);
        }
    for (int i = 0; i < n; ++i)
        for (int p = 0; p < L; ++p)
        {
            double acc = 0;
            const float* tb = &table[(size_t) p * (size_t) (2 * taps)];
            for (int j = 0; j < 2 * taps; ++j)
            {
                const int idx = i + j - taps + 1;
                if (idx >= 0 && idx < n) acc += (double) x[(size_t) idx] * tb[j];
            }
            y[(size_t) i * (size_t) L + (size_t) p] = (float) acc;
        }
    return y;
}

} // namespace cbr2
