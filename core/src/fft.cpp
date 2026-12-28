#include "cbr2/fft.h"
#include <cassert>

namespace cbr2 {

template <typename T> struct FFT<T>::Native {};

template <typename T>
FFT<T>::FFT (int size) : n (size)
{
    assert (n >= 1 && (n & (n - 1)) == 0);
    levels = 0; while ((1 << levels) < n) ++levels;
    twiddle.resize ((size_t) std::max (1, n / 2));
    for (int i = 0; i < n / 2; ++i)
    {
        const double a = -kTwoPi * i / n;
        twiddle[(size_t) i] = Cpx ((T) std::cos (a), (T) std::sin (a));
    }
    bitrev.resize ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        int r = 0;
        for (int b = 0; b < levels; ++b) if (i & (1 << b)) r |= 1 << (levels - 1 - b);
        bitrev[(size_t) i] = r;
    }
    if (n >= 4)
    {
        half = std::make_unique<FFT<T>> (n / 2);
        halfTw.resize ((size_t) n / 2);
        for (int k = 0; k < n / 2; ++k)
        {
            const double a = -kTwoPi * k / n;
            halfTw[(size_t) k] = Cpx ((T) std::cos (a), (T) std::sin (a));
        }
        work.resize ((size_t) n / 2);
    }
}

template <typename T> FFT<T>::~FFT() = default;

template <typename T>
void FFT<T>::transform (Cpx* d, bool inverse) const
{
    for (int i = 0; i < n; ++i) { const int j = bitrev[(size_t) i]; if (j > i) std::swap (d[i], d[j]); }
    // radix-2 first stage without multiplies
    if (n >= 2)
        for (int i = 0; i < n; i += 2) { const Cpx a = d[i], b = d[i + 1]; d[i] = a + b; d[i + 1] = a - b; }
    T* raw = reinterpret_cast<T*> (d);
    const T* tw = reinterpret_cast<const T*> (twiddle.data());
    const T sign = inverse ? (T) -1 : (T) 1;
    for (int len = 4; len <= n; len <<= 1)
    {
        const int halfLen = len >> 1, step = n / len;
        for (int i = 0; i < n; i += len)
        {
            T* a = raw + 2 * i;
            T* b = a + 2 * halfLen;
            for (int k = 0; k < halfLen; ++k)
            {
                const T wr = tw[2 * k * step], wi = sign * tw[2 * k * step + 1];
                const T br = b[2 * k], bi = b[2 * k + 1];
                const T tr = br * wr - bi * wi, ti = br * wi + bi * wr;
                const T ar = a[2 * k], ai = a[2 * k + 1];
                a[2 * k] = ar + tr; a[2 * k + 1] = ai + ti;
                b[2 * k] = ar - tr; b[2 * k + 1] = ai - ti;
            }
        }
    }
}

template <typename T>
void FFT<T>::forwardReal (const T* x, Cpx* spec) const
{
    if (n == 1) { spec[0] = x[0]; return; }
    if (n == 2) { spec[0] = x[0] + x[1]; spec[1] = x[0] - x[1]; return; }
    const int h = n / 2;
    Cpx* z = work.data();
    for (int i = 0; i < h; ++i) z[i] = Cpx (x[2 * i], x[2 * i + 1]);
    half->transform (z, false);
    // X[k] = (Z[k] + conj(Z[h-k]))/2 - j/2 * w^k * (Z[k] - conj(Z[h-k]))
    spec[0] = Cpx (z[0].real() + z[0].imag(), 0);
    spec[h] = Cpx (z[0].real() - z[0].imag(), 0);
    for (int k = 1; k < h; ++k)
    {
        const Cpx a = z[k], b = std::conj (z[h - k]);
        const Cpx e = (a + b) * (T) 0.5, o = (a - b) * (T) 0.5;
        spec[k] = e + Cpx (0, -1) * halfTw[(size_t) k] * o;
    }
}

template <typename T>
void FFT<T>::inverseReal (const Cpx* spec, T* x) const
{
    if (n == 1) { x[0] = spec[0].real(); return; }
    if (n == 2) { x[0] = (spec[0].real() + spec[1].real()) * (T) 0.5; x[1] = (spec[0].real() - spec[1].real()) * (T) 0.5; return; }
    const int h = n / 2;
    Cpx* z = work.data();
    // Z[k] = E[k] + j*O[k], E[k] = (X[k]+conj(X[h-k]))/2, O[k] = conj(w^k)*(X[k]-conj(X[h-k]))/2
    for (int k = 0; k < h; ++k)
    {
        const Cpx a = spec[k], b = std::conj (spec[h - k]);
        const Cpx e = (a + b) * (T) 0.5;
        const Cpx o = std::conj (halfTw[(size_t) k]) * (a - b) * (T) 0.5;
        z[k] = e + Cpx (0, 1) * o;
    }
    half->transform (z, true);
    const T s = (T) 1 / (T) h;
    for (int i = 0; i < h; ++i) { x[2 * i] = z[i].real() * s; x[2 * i + 1] = z[i].imag() * s; }
}

template class FFT<float>;
template class FFT<double>;

} // namespace cbr2
