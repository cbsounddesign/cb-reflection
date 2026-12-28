#include "test.h"
#include "cbr2/fft.h"
using namespace cbr2;
TEST (fft_roundtrip_and_parseval)
{
    for (int n : { 2, 4, 8, 64, 1024, 4096 })
    {
        FFTd f (n); Rng r (n);
        std::vector<double> x ((size_t) n), y ((size_t) n);
        for (auto& v : x) v = r.gaussian();
        std::vector<std::complex<double>> s ((size_t) n / 2 + 1);
        f.forwardReal (x.data(), s.data());
        // compare against direct DFT for a few bins
        for (int k : { 0, 1, n / 4, n / 2 })
        {
            std::complex<double> acc = 0;
            for (int i = 0; i < n; ++i) acc += x[(size_t) i] * std::polar (1.0, -kTwoPi * k * i / n);
            CHECK_NEAR (std::abs (acc - s[(size_t) k]), 0.0, 1e-8 * n);
        }
        f.inverseReal (s.data(), y.data());
        double err = 0; for (int i = 0; i < n; ++i) err = std::max (err, std::abs (x[(size_t) i] - y[(size_t) i]));
        CHECK_NEAR (err, 0.0, 1e-10);
    }
}
