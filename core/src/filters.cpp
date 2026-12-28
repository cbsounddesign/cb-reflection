#include "cbr2/filters.h"
#include "cbr2/fft.h"

namespace cbr2 {

void bandWeights (double f, double* w)
{
    for (int b = 0; b < kNumBands; ++b) w[b] = 0.0;
    if (! (f > kBandHz[0])) { w[0] = 1.0; return; }
    if (f >= kBandHz[kNumBands - 1]) { w[kNumBands - 1] = 1.0; return; }
    const double u = std::log2 (f / kBandHz[0]);
    const int b = clampv ((int) std::floor (u), 0, kNumBands - 2);
    const double x = u - b;
    const double hi = 0.5 * (1.0 - std::cos (kPi * x));
    w[b] = 1.0 - hi; w[b + 1] = hi;
}

double interpolateBands (const BandArray& v, double f)
{
    double w[kNumBands]; bandWeights (f, w);
    double s = 0; for (int b = 0; b < kNumBands; ++b) s += w[b] * v[(size_t) b];
    return s;
}

std::vector<std::vector<float>> splitOctaveBands (const float* x, int n, double sr)
{
    std::vector<std::vector<float>> out ((size_t) kNumBands, std::vector<float> ((size_t) std::max (0, n), 0.0f));
    if (n <= 0) return out;
    // pad so that the (short) zero-phase kernels do not wrap around audibly
    const int pad = (int) (0.05 * sr);
    const int N = nextPow2 (n + 2 * pad);
    FFTf fft (N);
    std::vector<float> buf ((size_t) N, 0.0f);
    std::copy (x, x + n, buf.begin() + pad);
    std::vector<std::complex<float>> spec ((size_t) N / 2 + 1), tmp ((size_t) N / 2 + 1);
    fft.forwardReal (buf.data(), spec.data());
    std::vector<float> wts ((size_t) (N / 2 + 1) * kNumBands);
    for (int k = 0; k <= N / 2; ++k)
    {
        double w[kNumBands]; bandWeights (k * sr / N, w);
        for (int b = 0; b < kNumBands; ++b) wts[(size_t) k * kNumBands + (size_t) b] = (float) w[b];
    }
    for (int b = 0; b < kNumBands; ++b)
    {
        for (int k = 0; k <= N / 2; ++k) tmp[(size_t) k] = spec[(size_t) k] * wts[(size_t) k * kNumBands + (size_t) b];
        fft.inverseReal (tmp.data(), buf.data());
        std::copy (buf.begin() + pad, buf.begin() + pad + n, out[(size_t) b].begin());
    }
    return out;
}

void applyBandGains (float* x, int n, double sr, const BandArray& g)
{
    if (n <= 0) return;
    const int pad = (int) (0.05 * sr);
    const int N = nextPow2 (n + 2 * pad);
    FFTf fft (N);
    std::vector<float> buf ((size_t) N, 0.0f);
    std::copy (x, x + n, buf.begin() + pad);
    std::vector<std::complex<float>> spec ((size_t) N / 2 + 1);
    fft.forwardReal (buf.data(), spec.data());
    for (int k = 0; k <= N / 2; ++k) spec[(size_t) k] *= (float) interpolateBands (g, k * sr / N);
    fft.inverseReal (spec.data(), buf.data());
    std::copy (buf.begin() + pad, buf.begin() + pad + n, x);
}

double Biquad::magnitude (double f, double sr) const
{
    const std::complex<double> z = std::polar (1.0, -kTwoPi * f / sr);
    return std::abs ((b0 + b1 * z + b2 * z * z) / (1.0 + a1 * z + a2 * z * z));
}

namespace {
struct Rbj { double w0, cs, sn, alpha; };
Rbj rbj (double sr, double hz, double q)
{
    hz = clampv (hz, 1.0, 0.499 * sr); q = std::max (q, 1e-3);
    Rbj r; r.w0 = kTwoPi * hz / sr; r.cs = std::cos (r.w0); r.sn = std::sin (r.w0); r.alpha = r.sn / (2 * q); return r;
}
Biquad norm (double b0, double b1, double b2, double a0, double a1, double a2)
{
    Biquad q; q.b0 = b0 / a0; q.b1 = b1 / a0; q.b2 = b2 / a0; q.a1 = a1 / a0; q.a2 = a2 / a0; return q;
}
}

Biquad Biquad::lowpass (double sr, double hz, double q)  { auto r = rbj (sr, hz, q); return norm ((1 - r.cs) / 2, 1 - r.cs, (1 - r.cs) / 2, 1 + r.alpha, -2 * r.cs, 1 - r.alpha); }
Biquad Biquad::highpass (double sr, double hz, double q) { auto r = rbj (sr, hz, q); return norm ((1 + r.cs) / 2, -(1 + r.cs), (1 + r.cs) / 2, 1 + r.alpha, -2 * r.cs, 1 - r.alpha); }
Biquad Biquad::bandpass (double sr, double hz, double q) { auto r = rbj (sr, hz, q); return norm (r.alpha, 0, -r.alpha, 1 + r.alpha, -2 * r.cs, 1 - r.alpha); }
Biquad Biquad::allpass (double sr, double hz, double q)  { auto r = rbj (sr, hz, q); return norm (1 - r.alpha, -2 * r.cs, 1 + r.alpha, 1 + r.alpha, -2 * r.cs, 1 - r.alpha); }
Biquad Biquad::peak (double sr, double hz, double q, double gainDb)
{
    auto r = rbj (sr, hz, q); const double A = std::pow (10.0, gainDb / 40.0);
    return norm (1 + r.alpha * A, -2 * r.cs, 1 - r.alpha * A, 1 + r.alpha / A, -2 * r.cs, 1 - r.alpha / A);
}
Biquad Biquad::lowShelf (double sr, double hz, double gainDb, double slope)
{
    auto r = rbj (sr, hz, 1.0); const double A = std::pow (10.0, gainDb / 40.0);
    const double al = r.sn / 2 * std::sqrt ((A + 1 / A) * (1 / slope - 1) + 2), k = 2 * std::sqrt (A) * al;
    return norm (A * ((A + 1) - (A - 1) * r.cs + k), 2 * A * ((A - 1) - (A + 1) * r.cs), A * ((A + 1) - (A - 1) * r.cs - k),
                 (A + 1) + (A - 1) * r.cs + k, -2 * ((A - 1) + (A + 1) * r.cs), (A + 1) + (A - 1) * r.cs - k);
}
Biquad Biquad::highShelf (double sr, double hz, double gainDb, double slope)
{
    auto r = rbj (sr, hz, 1.0); const double A = std::pow (10.0, gainDb / 40.0);
    const double al = r.sn / 2 * std::sqrt ((A + 1 / A) * (1 / slope - 1) + 2), k = 2 * std::sqrt (A) * al;
    return norm (A * ((A + 1) + (A - 1) * r.cs + k), -2 * A * ((A - 1) + (A + 1) * r.cs), A * ((A + 1) + (A - 1) * r.cs - k),
                 (A + 1) - (A - 1) * r.cs + k, 2 * ((A - 1) - (A + 1) * r.cs), (A + 1) - (A - 1) * r.cs - k);
}

} // namespace cbr2
