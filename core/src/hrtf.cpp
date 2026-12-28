#include "cbr2/hrtf.h"
#include "cbr2/fft.h"
#include "cbr2/spectral.h"
#include "cbr2/ambisonics.h"
#include <cstring>
#include <fstream>
#if CBR2_HAVE_SOFA
extern "C" {
#include "mysofa.h"
}
#endif

namespace cbr2 {

namespace { constexpr int kMaxHrtfDirs = 20000, kMaxHrtfLen = 8192; }

bool loadSofa (const uint8_t* data, size_t size, HrtfSet& out, std::string* error)
{
    auto fail = [&] (const char* m) { if (error) *error = m; return false; };
#if CBR2_HAVE_SOFA
    if (data == nullptr || size < 16 || size > (256u << 20)) return fail ("Not a SOFA file");
    int err = 0;
    MYSOFA_HRTF* h = mysofa_load_data ((const char*) data, size, &err);
    if (h == nullptr) return fail ("Could not read SOFA file");
    struct Guard { MYSOFA_HRTF* h; ~Guard() { mysofa_free (h); } } guard { h };
    if (mysofa_check (h) != MYSOFA_OK) return fail ("Unsupported SOFA convention (need SimpleFreeFieldHRIR)");
    if (h->R != 2 || h->M < 4 || h->M > (unsigned) kMaxHrtfDirs || h->N < 8 || h->N > (unsigned) kMaxHrtfLen) return fail ("Unsupported SOFA dimensions");
    if (h->DataIR.elements < h->M * h->R * h->N || h->SourcePosition.elements < h->M * 3 || h->DataSamplingRate.elements < 1) return fail ("Truncated SOFA data");
    const double sr = h->DataSamplingRate.values[0];
    if (! (sr >= 8000 && sr <= 384000)) return fail ("Unsupported SOFA sample rate");
    mysofa_tocartesian (h);
    HrtfSet s; s.sampleRate = sr; s.irLength = (int) h->N; s.name = "SOFA";
    const bool haveDelay = h->DataDelay.elements >= h->M * h->R;
    const bool haveCommonDelay = ! haveDelay && h->DataDelay.elements >= h->R;
    for (unsigned m = 0; m < h->M; ++m)
    {
        Vec3 d { h->SourcePosition.values[m * 3], h->SourcePosition.values[m * 3 + 1], h->SourcePosition.values[m * 3 + 2] };
        if (! (std::isfinite (d.x) && std::isfinite (d.y) && std::isfinite (d.z)) || d.length() < 1e-6) continue;
        s.dirs.push_back (d.normalized());
        for (int ear = 0; ear < 2; ++ear)
        {
            double dl = haveDelay ? h->DataDelay.values[m * 2 + (unsigned) ear] : (haveCommonDelay ? h->DataDelay.values[ear] : 0.0);
            const int shift = (int) clampv (std::isfinite (dl) ? dl : 0.0, 0.0, 4096.0);
            std::vector<float> ir ((size_t) s.irLength + (size_t) shift, 0.0f);
            const float* src = h->DataIR.values + ((size_t) m * 2 + (size_t) ear) * h->N;
            for (int i = 0; i < s.irLength; ++i) ir[(size_t) (i + shift)] = std::isfinite (src[i]) ? src[i] : 0.0f;
            (ear == 0 ? s.left : s.right).push_back (std::move (ir));
        }
    }
    // equalise lengths (delays may differ per measurement)
    size_t maxLen = 0; for (auto& v : s.left) maxLen = std::max (maxLen, v.size()); for (auto& v : s.right) maxLen = std::max (maxLen, v.size());
    maxLen = std::min (maxLen, (size_t) kMaxHrtfLen);
    for (auto& v : s.left) v.resize (maxLen, 0.0f); for (auto& v : s.right) v.resize (maxLen, 0.0f);
    s.irLength = (int) maxLen;
    if (! s.valid() || s.dirs.size() < 4) return fail ("SOFA file contains no usable measurements");
    out = std::move (s);
    return true;
#else
    (void) data; (void) size; (void) out;
    return fail ("SOFA support was not compiled in");
#endif
}

bool loadSofaFile (const std::string& path, HrtfSet& out, std::string* error)
{
    std::ifstream f (path, std::ios::binary);
    if (! f) { if (error) *error = "Cannot open file"; return false; }
    std::vector<uint8_t> bytes ((std::istreambuf_iterator<char> (f)), std::istreambuf_iterator<char>());
    if (! loadSofa (bytes.data(), bytes.size(), out, error)) return false;
    const auto slash = path.find_last_of ("/\\");
    out.name = path.substr (slash == std::string::npos ? 0 : slash + 1);
    return true;
}

HrtfSet makeSphericalHeadHrtf (double sr)
{
    sr = sanitize (sr, 8000.0, 384000.0, 48000.0);
    HrtfSet s; s.name = "Spherical head"; s.sampleRate = sr;
    const int N = nextPow2 ((int) (sr * 0.006));
    s.irLength = N;
    s.dirs = fibonacciSphere (400);
    const double a = 0.0875, c = 343.0, w0 = c / a;
    FFTd fft (N);
    std::vector<std::complex<double>> spec ((size_t) N / 2 + 1);
    std::vector<double> ir ((size_t) N);
    for (const auto& d : s.dirs)
        for (int ear = 0; ear < 2; ++ear)
        {
            const Vec3 earAxis { 0, ear == 0 ? 1.0 : -1.0, 0 };
            const double theta = std::acos (clampv (d.dot (earAxis), -1.0, 1.0));   // 0 = source on the ear side
            const double alpha = 1.05 + 0.95 * std::cos (theta * 180.0 / 150.0 * 1.0); // Brown & Duda head-shadow
            // Woodworth-style arrival delay relative to head centre
            const double delay = (theta < kPi / 2 ? -a / c * std::cos (theta) : a / c * (theta - kPi / 2)) + a / c + 4.0 / sr;
            for (int k = 0; k <= N / 2; ++k)
            {
                const double w = kTwoPi * k * sr / N;
                const std::complex<double> H = (1.0 + std::complex<double> (0, alpha * w / (2 * w0))) / (1.0 + std::complex<double> (0, w / (2 * w0)));
                const double taper = k > 0.9 * N / 2 ? 0.5 * (1 + std::cos (kPi * (k - 0.9 * N / 2) / (0.1 * N / 2))) : 1.0;
                spec[(size_t) k] = H * std::polar (taper, -w * delay);
            }
            fft.inverseReal (spec.data(), ir.data());
            std::vector<float> f (ir.begin(), ir.end());
            (ear == 0 ? s.left : s.right).push_back (std::move (f));
        }
    return s;
}

std::vector<uint8_t> serializeHrtf (const HrtfSet& s)
{
    std::vector<uint8_t> o;
    auto put = [&] (const void* p, size_t n) { const auto* b = (const uint8_t*) p; o.insert (o.end(), b, b + n); };
    const char magic[8] { 'C', 'B', 'H', 'R', 'T', 'F', '0', '1' };
    put (magic, 8);
    const double sr = s.sampleRate; const uint32_t nd = (uint32_t) s.dirs.size(), len = (uint32_t) s.irLength;
    put (&sr, 8); put (&nd, 4); put (&len, 4);
    for (const auto& d : s.dirs) { const float v[3] { (float) d.x, (float) d.y, (float) d.z }; put (v, 12); }
    for (uint32_t i = 0; i < nd; ++i) { put (s.left[i].data(), len * 4); put (s.right[i].data(), len * 4); }
    return o;
}

bool deserializeHrtf (const uint8_t* data, size_t size, HrtfSet& out)
{
    if (data == nullptr || size < 24 || std::memcmp (data, "CBHRTF01", 8) != 0) return false;
    double sr; uint32_t nd, len;
    std::memcpy (&sr, data + 8, 8); std::memcpy (&nd, data + 16, 4); std::memcpy (&len, data + 20, 4);
    if (! (sr >= 8000 && sr <= 384000) || nd < 4 || nd > (uint32_t) kMaxHrtfDirs || len < 8 || len > (uint32_t) kMaxHrtfLen) return false;
    const size_t need = 24 + (size_t) nd * 12 + (size_t) nd * 2 * (size_t) len * 4;
    if (size < need) return false;
    HrtfSet s; s.sampleRate = sr; s.irLength = (int) len; s.name = "Embedded";
    const uint8_t* p = data + 24;
    for (uint32_t i = 0; i < nd; ++i) { float v[3]; std::memcpy (v, p, 12); p += 12; Vec3 d { v[0], v[1], v[2] }; if (! std::isfinite (d.length())) return false; s.dirs.push_back (d.normalized()); }
    for (uint32_t i = 0; i < nd; ++i)
    {
        std::vector<float> l (len), r (len);
        std::memcpy (l.data(), p, (size_t) len * 4); p += (size_t) len * 4;
        std::memcpy (r.data(), p, (size_t) len * 4); p += (size_t) len * 4;
        for (auto& v : l) if (! std::isfinite (v)) v = 0; for (auto& v : r) if (! std::isfinite (v)) v = 0;
        s.left.push_back (std::move (l)); s.right.push_back (std::move (r));
    }
    out = std::move (s);
    return true;
}

// ---------------------------------------------------------------------------------------------
HrtfModel::HrtfModel (const HrtfSet& set, double sr, int fftSize, bool dfe)
{
    bins = fftSize / 2 + 1;
    dirs = set.dirs;
    const int nd = (int) dirs.size();
    const int M = nextPow2 (std::max (2048, 2 * set.irLength));      // analysis grid at the set's sample rate
    const int mh = M / 2;
    FFTd fa (M);
    std::vector<std::vector<double>> mag ((size_t) nd * 2, std::vector<double> ((size_t) mh + 1));
    std::vector<double> buf ((size_t) M);
    std::vector<std::complex<double>> spec ((size_t) mh + 1);
    delay.assign ((size_t) nd * 2, 0.0);
    const double binHz = set.sampleRate / M;
    const int lfBin = std::max (2, (int) std::ceil (220.0 / binHz)), lfBin2 = std::max (lfBin + 1, (int) std::ceil (440.0 / binHz));

    for (int d = 0; d < nd; ++d)
        for (int ear = 0; ear < 2; ++ear)
        {
            const auto& h = ear == 0 ? set.left[(size_t) d] : set.right[(size_t) d];
            std::fill (buf.begin(), buf.end(), 0.0);
            for (int i = 0; i < set.irLength && i < M; ++i) buf[(size_t) i] = h[(size_t) i];
            fa.forwardReal (buf.data(), spec.data());
            auto& m = mag[(size_t) d * 2 + (size_t) ear];
            for (int k = 0; k <= mh; ++k) m[(size_t) k] = std::max (std::abs (spec[(size_t) k]), 1e-7);
            // low-frequency extension: measured HRTFs are unreliable below ~200 Hz (loudspeaker roll-off)
            double ref = 0; for (int k = lfBin; k < lfBin2; ++k) ref += std::log (m[(size_t) k]);
            ref = std::exp (ref / (lfBin2 - lfBin));
            for (int k = 0; k < lfBin; ++k) { const double x = (double) k / lfBin; const double w = x * x * (3 - 2 * x); m[(size_t) k] = std::exp ((1 - w) * std::log (ref) + w * std::log (m[(size_t) k])); }

            // onset delay: cross-correlate the HRIR with its minimum-phase version
            std::vector<double> lm ((size_t) mh + 1); for (int k = 0; k <= mh; ++k) lm[(size_t) k] = std::log (m[(size_t) k]);
            auto mp = minimumPhaseLog (lm);
            for (auto& v : mp) v = std::exp (v);
            std::vector<double> minIr ((size_t) M);
            fa.inverseReal (mp.data(), minIr.data());
            const int L = std::min (set.irLength, M), span = std::min (L, 96);
            double best = -1; int bestLag = 0; std::vector<double> cc ((size_t) L, 0.0);
            for (int lag = 0; lag < L; ++lag)
            {
                double acc = 0; for (int i = 0; i < span && i + lag < L; ++i) acc += minIr[(size_t) i] * h[(size_t) (i + lag)];
                cc[(size_t) lag] = acc; if (acc > best) { best = acc; bestLag = lag; }
            }
            double frac = 0;
            if (bestLag > 0 && bestLag < L - 1)
            {
                const double a = cc[(size_t) bestLag - 1], b = cc[(size_t) bestLag], c = cc[(size_t) bestLag + 1], den = a - 2 * b + c;
                if (std::abs (den) > 1e-20) frac = clampv (0.5 * (a - c) / den, -0.5, 0.5);
            }
            delay[(size_t) d * 2 + (size_t) ear] = (bestLag + frac) / set.sampleRate;
        }
    double minDelay = 1e9; for (double v : delay) minDelay = std::min (minDelay, v);
    for (auto& v : delay) v = std::min (v - minDelay, 0.003);

    // solid-angle weights from nearest-neighbour spacing (for the diffuse-field average)
    std::vector<double> wgt ((size_t) nd, 1.0); double wsum = 0;
    for (int d = 0; d < nd; ++d)
    {
        double b[3] { 4, 4, 4 };
        for (int e = 0; e < nd; ++e) if (e != d)
        {
            double dist = 2 - 2 * dirs[(size_t) d].dot (dirs[(size_t) e]);
            for (int i = 0; i < 3; ++i) if (dist < b[i]) std::swap (dist, b[i]);
        }
        wgt[(size_t) d] = (b[0] + b[1] + b[2]) / 3.0 + 1e-6; wsum += wgt[(size_t) d];
    }
    std::vector<double> eq ((size_t) mh + 1, 1.0);
    {
        std::vector<double> avg ((size_t) mh + 1, 0.0);
        for (int d = 0; d < nd; ++d) for (int ear = 0; ear < 2; ++ear) for (int k = 0; k <= mh; ++k)
            avg[(size_t) k] += wgt[(size_t) d] / wsum * 0.5 * mag[(size_t) d * 2 + (size_t) ear][(size_t) k] * mag[(size_t) d * 2 + (size_t) ear][(size_t) k];
        // 1/3-octave smoothing of the average, limited correction range
        std::vector<double> pre ((size_t) mh + 2, 0.0); for (int k = 0; k <= mh; ++k) pre[(size_t) k + 1] = pre[(size_t) k] + avg[(size_t) k];
        double level = 0; int cnt = 0;
        for (int k = 0; k <= mh; ++k)
        {
            const int lo = std::max (0, (int) std::floor (k / 1.122)), hi = std::min (mh, (int) std::ceil (k * 1.122));
            const double sm = (pre[(size_t) hi + 1] - pre[(size_t) lo]) / (hi - lo + 1);
            eq[(size_t) k] = 1.0 / std::sqrt (std::max (sm, 1e-12));
            const double f = k * binHz; if (f > 300 && f < 3000) { level += std::log (eq[(size_t) k]); ++cnt; }
        }
        level = std::exp (level / std::max (1, cnt));
        if (dfe) for (auto& e : eq) e = level * clampv (e / level, 0.18, 5.6);   // +-15 dB around the mid level
        else     for (auto& e : eq) e = level;                                    // level normalisation only
    }

    // resample magnitudes to the engine grid (dense, 4x) and compute min-phase log spectra there
    const int G = fftSize * 4, gh = G / 2;
    std::vector<double> lm ((size_t) gh + 1);
    logSpec.resize ((size_t) nd * 2 * (size_t) bins);
    const double topHz = 0.47 * set.sampleRate;
    for (int d = 0; d < nd; ++d)
        for (int ear = 0; ear < 2; ++ear)
        {
            const auto& m = mag[(size_t) d * 2 + (size_t) ear];
            for (int k = 0; k <= gh; ++k)
            {
                const double f = std::min (k * sr / G, topHz), x = f / binHz;
                const int i = std::min ((int) x, mh - 1); const double fr = x - i;
                lm[(size_t) k] = (1 - fr) * std::log (m[(size_t) i] * eq[(size_t) i]) + fr * std::log (m[(size_t) i + 1] * eq[(size_t) i + 1]);
            }
            const auto mp = minimumPhaseLog (lm);
            auto* dst = &logSpec[((size_t) d * 2 + (size_t) ear) * (size_t) bins];
            for (int k = 0; k < bins; ++k) dst[k] = std::complex<float> ((float) mp[(size_t) k * 4].real(), (float) mp[(size_t) k * 4].imag());
        }
}

void HrtfModel::response (const Vec3& u, std::complex<float>* L, std::complex<float>* R, double& dL, double& dR) const
{
    // 4 nearest measured directions, inverse-distance weights
    int idx[4] { 0, 0, 0, 0 }; double best[4] { -2, -2, -2, -2 };
    const int nd = (int) dirs.size();
    for (int d = 0; d < nd; ++d)
    {
        double c = u.dot (dirs[(size_t) d]); int id = d;
        for (int i = 0; i < 4; ++i) if (c > best[i]) { std::swap (c, best[i]); std::swap (id, idx[i]); }
    }
    double w[4], ws = 0;
    for (int i = 0; i < 4; ++i) { const double ang = std::acos (clampv (best[i], -1.0, 1.0)); w[i] = 1.0 / (ang * ang + 1e-6); ws += w[i]; }
    for (int i = 0; i < 4; ++i) w[i] /= ws;
    dL = dR = 0;
    for (int k = 0; k < bins; ++k) { L[k] = 0; R[k] = 0; }
    for (int i = 0; i < 4; ++i)
    {
        if (w[i] < 1e-4) continue;
        const float wf = (float) w[i];
        const auto* l = &logSpec[((size_t) idx[i] * 2) * (size_t) bins];
        const auto* r = l + bins;
        for (int k = 0; k < bins; ++k) { L[k] += wf * l[k]; R[k] += wf * r[k]; }
        dL += w[i] * delay[(size_t) idx[i] * 2]; dR += w[i] * delay[(size_t) idx[i] * 2 + 1];
    }
    for (int k = 0; k < bins; ++k) { L[k] = std::exp (L[k]); R[k] = std::exp (R[k]); }
}

} // namespace cbr2
