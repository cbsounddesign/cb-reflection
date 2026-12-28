// Power-of-two FFT. Portable scalar implementation; on Apple platforms the same interface can be
// backed by Accelerate/vDSP (see fft.cpp). Complex data is interleaved (re, im).
#pragma once
#include "common.h"
#include <complex>
#include <memory>

namespace cbr2 {

template <typename T>
class FFT
{
public:
    using Cpx = std::complex<T>;
    explicit FFT (int size);
    ~FFT();
    int size() const { return n; }
    /// In-place complex transform of n values. inverse is unscaled (caller divides by n).
    void transform (Cpx* data, bool inverse) const;
    /// real[n] -> spec[n/2+1]
    void forwardReal (const T* real, Cpx* spec) const;
    /// spec[n/2+1] -> real[n], scaled by 1/n (so inverse(forward(x)) == x)
    void inverseReal (const Cpx* spec, T* real) const;
private:
    int n, levels;
    std::vector<Cpx> twiddle;      // n/2 forward twiddles
    std::vector<Cpx> halfTw;       // for the real transform
    std::vector<int> bitrev;
    std::unique_ptr<FFT<T>> half;  // n/2 complex FFT used by the real transform
    mutable std::vector<Cpx> work;
    struct Native; std::unique_ptr<Native> native;
};

extern template class FFT<float>;
extern template class FFT<double>;
using FFTf = FFT<float>;
using FFTd = FFT<double>;

} // namespace cbr2
