#include "test.h"
#include "cbr2/convolver.h"
#include "cbr2/fft.h"
#include <atomic>
#include <chrono>
#include <thread>

using namespace cbr2;

namespace {

using Chans = std::vector<std::vector<float>>;

std::vector<float> noise (int n, uint64_t seed, double decaySamples = 0.0)
{
    Rng rng (seed);
    std::vector<float> v ((size_t) n);
    for (int i = 0; i < n; ++i)
        v[(size_t) i] = (float) (rng.uniform (-1, 1) * (decaySamples > 0 ? std::exp (-i / decaySamples) : 1.0));
    return v;
}

/// Brute-force time-domain convolution, truncated to x.size().
std::vector<float> bruteConvolve (const std::vector<float>& x, const std::vector<float>& h)
{
    std::vector<double> y (x.size(), 0.0);
    for (size_t i = 0; i < x.size(); ++i)
        for (size_t j = 0; j < h.size() && i + j < x.size(); ++j)
            y[i + j] += (double) x[i] * h[j];
    return std::vector<float> (y.begin(), y.end());
}

/// Independent reference for long signals: one big double-precision FFT. Truncated to x.size().
std::vector<float> refConvolve (const std::vector<float>& x, const std::vector<float>& h)
{
    const int n = nextPow2 ((int) (x.size() + h.size()));
    FFTd fft (n);
    std::vector<double> a ((size_t) n, 0.0), b ((size_t) n, 0.0);
    std::copy (x.begin(), x.end(), a.begin());
    std::copy (h.begin(), h.end(), b.begin());
    std::vector<std::complex<double>> A ((size_t) n / 2 + 1), B ((size_t) n / 2 + 1);
    fft.forwardReal (a.data(), A.data());
    fft.forwardReal (b.data(), B.data());
    for (size_t i = 0; i < A.size(); ++i) A[i] *= B[i];
    fft.inverseReal (A.data(), a.data());
    return std::vector<float> (a.begin(), a.begin() + (ptrdiff_t) x.size());
}

void add (std::vector<float>& a, const std::vector<float>& b) { for (size_t i = 0; i < a.size(); ++i) a[i] += b[i]; }
float peakOf (const std::vector<float>& v) { float p = 0; for (float s : v) p = std::max (p, std::abs (s)); return p; }
float maxDiff (const std::vector<float>& a, const std::vector<float>& b, size_t from = 0, size_t to = (size_t) -1)
{
    float d = 0;
    for (size_t i = from; i < std::min (to, a.size()); ++i) d = std::max (d, std::abs (a[i] - b[i]));
    return d;
}

/// Feeds `in` through the convolver, block sizes taken cyclically from `blocks`.
/// `between` is called before every block with the current sample position.
template <typename Fn>
Chans run (Convolver& c, const Chans& in, int numOut, const std::vector<int>& blocks, Fn&& between)
{
    const int total = (int) in[0].size();
    Chans out ((size_t) numOut, std::vector<float> ((size_t) total, 0.0f));
    std::vector<const float*> ip (in.size());
    std::vector<float*> op ((size_t) numOut);
    int pos = 0; size_t bi = 0;
    while (pos < total)
    {
        const int n = std::min (blocks[bi++ % blocks.size()], total - pos);
        between (pos);
        for (size_t i = 0; i < in.size(); ++i) ip[i] = in[i].data() + pos;
        for (int o = 0; o < numOut; ++o) op[(size_t) o] = out[(size_t) o].data() + pos;
        c.process (ip.data(), op.data(), n);
        pos += n;
    }
    return out;
}
Chans run (Convolver& c, const Chans& in, int numOut, const std::vector<int>& blocks)
{
    return run (c, in, numOut, blocks, [] (int) {});
}

ConvolverSetup inlineSetup (int ins, int outs)
{
    ConvolverSetup s; s.numInputs = ins; s.numOutputs = outs; s.useBackgroundThread = false;
    return s;
}

void waitIdle (Convolver& c)
{
    for (int i = 0; i < 200000 && ! c.isBackgroundIdle(); ++i) std::this_thread::sleep_for (std::chrono::microseconds (50));
}

} // namespace

TEST (convolver_mono_bruteforce)
{
    const auto setup = inlineSetup (1, 1);
    for (int irLen : { 1, 37, 64, 65, 513, 1237 })
    {
        const auto h = noise (irLen, 100 + (uint64_t) irLen);
        const Chans x { noise (5000, 7) };
        Convolver c (setup);
        c.prepare (irLen);
        c.setKernel (makeConvolverKernel (setup, { { 0, 0, h } }));
        const auto y = run (c, x, 1, { 64 });
        const auto ref = bruteConvolve (x[0], h);
        CHECK (c.hasKernel());
        CHECK (maxDiff (y[0], ref) <= 1.0e-4f * peakOf (ref));
        // the FFT reference used by the long tests agrees with brute force
        CHECK (maxDiff (refConvolve (x[0], h), ref) <= 1.0e-5f * peakOf (ref));
    }
}

TEST (convolver_long_ir_all_stages)
{
    const auto setup = inlineSetup (1, 1);
    const int irLen = 150001;                       // reaches the 32768 stage (3 partitions)
    const auto h = noise (irLen, 11, 40000.0);
    const Chans x { noise (260000, 12) };
    Convolver c (setup);
    c.prepare (irLen);
    c.setNonRealtime (true);
    auto k = makeConvolverKernel (setup, { { 0, 0, h } });
    CHECK (k->irLength() == irLen);
    c.setKernel (k);
    const auto y = run (c, x, 1, { 480, 64, 1024, 17, 333 });
    const auto ref = refConvolve (x[0], h);
    CHECK (maxDiff (y[0], ref) <= 1.0e-4f * peakOf (ref));
    CHECK (c.underruns() == 0);
}

TEST (convolver_block_sizes)
{
    const auto setup = inlineSetup (1, 1);
    const int irLen = 9001;                         // head + 64 + 512 + 4096 stages
    const auto h = noise (irLen, 21, 3000.0);
    const Chans x { noise (30000, 22) };
    const auto ref = refConvolve (x[0], h);
    auto k = makeConvolverKernel (setup, { { 0, 0, h } });
    Rng rng (5);
    std::vector<int> random;
    for (int i = 0; i < 97; ++i) random.push_back (1 + (int) (rng.uniform() * 1024));
    const std::vector<std::vector<int>> patterns { { 1 }, { 17 }, { 64 }, { 480 }, { 1024 }, random };
    for (const auto& blocks : patterns)
    {
        Convolver c (setup);
        c.prepare (irLen);
        c.setKernel (k);
        const auto y = run (c, x, 1, blocks);
        CHECK (maxDiff (y[0], ref) <= 1.0e-4f * peakOf (ref));
    }
}

TEST (convolver_true_stereo)
{
    const auto setup = inlineSetup (2, 2);
    const int lens[2][2] = { { 20001, 12345 }, { 777, 70003 } };      // [in][out]
    const Chans x { noise (120000, 31), noise (120000, 32) };
    std::vector<ConvolverRoute> routes;
    Chans ref (2, std::vector<float> (x[0].size(), 0.0f));
    for (int i = 0; i < 2; ++i)
        for (int o = 0; o < 2; ++o)
        {
            auto h = noise (lens[i][o], 40 + (uint64_t) (i * 2 + o), lens[i][o] / 4.0);
            add (ref[(size_t) o], refConvolve (x[(size_t) i], h));
            routes.push_back ({ i, o, std::move (h) });
        }
    routes.push_back ({ 5, 0, { 1.0f } });          // invalid route: ignored
    Convolver c (setup);
    c.prepare (70003);
    c.setNonRealtime (true);
    c.setKernel (makeConvolverKernel (setup, routes));
    const auto y = run (c, x, 2, { 64, 480 });
    for (size_t o = 0; o < 2; ++o) CHECK (maxDiff (y[o], ref[o]) <= 1.0e-4f * peakOf (ref[o]));
}

TEST (convolver_one_in_sixteen_out)
{
    const auto setup = inlineSetup (1, 16);
    const Chans x { noise (24000, 51) };
    std::vector<ConvolverRoute> routes;
    Chans ref;
    for (int o = 0; o < 16; ++o)
    {
        if (o == 7) { ref.emplace_back (x[0].size(), 0.0f); continue; }      // one output without route
        auto h = noise (30 + o * 631, 60 + (uint64_t) o, 2000.0);
        ref.push_back (refConvolve (x[0], h));
        routes.push_back ({ 0, o, std::move (h) });
    }
    Convolver c (setup);
    c.prepare (16 * 631);
    c.setKernel (makeConvolverKernel (setup, routes));
    const auto y = run (c, x, 16, { 256 });
    for (size_t o = 0; o < 16; ++o) CHECK (maxDiff (y[o], ref[o]) <= 1.0e-4f * std::max (1.0e-3f, peakOf (ref[o])));
}

TEST (convolver_kernel_swap)
{
    const auto setup = inlineSetup (1, 1);
    const int irLen = 90001, total = 220000, swapAt = 100000;
    const auto hA = noise (irLen, 71, 20000.0), hB = noise (irLen - 2222, 72, 15000.0);
    const Chans x { noise (total, 73) };
    const auto refA = refConvolve (x[0], hA), refB = refConvolve (x[0], hB);
    auto kA = makeConvolverKernel (setup, { { 0, 0, hA } }), kB = makeConvolverKernel (setup, { { 0, 0, hB } });
    const float tol = 1.0e-4f * std::max (peakOf (refA), peakOf (refB));

    {   // A -> B: A before the swap, exactly B once every stage has faded (shared input history)
        Convolver c (setup);
        c.prepare (irLen);
        c.setKernel (kA);
        const auto y = run (c, x, 1, { 480 }, [&] (int pos) { if (pos == swapAt + 320) c.setKernel (kB, 2048); });
        CHECK (maxDiff (y[0], refA, 0, (size_t) swapAt) <= tol);
        CHECK (maxDiff (y[0], refB, (size_t) swapAt + 4096) <= tol);
        // inside the fade the output is a mix of both: never louder than both together
        bool bounded = true;
        for (int i = swapAt; i < swapAt + 4096; ++i)
            bounded = bounded && std::abs (y[0][(size_t) i]) <= std::abs (refA[(size_t) i]) + std::abs (refB[(size_t) i]) + 3.0f * peakOf (refA);
        CHECK (bounded);
        CHECK (c.hasKernel());
    }
    {   // A -> A (rebuilt): gains sum to one and history is shared, so the swap is inaudible
        Convolver c (setup);
        c.prepare (irLen);
        c.setKernel (kA);
        auto kA2 = makeConvolverKernel (setup, { { 0, 0, hA } });
        const auto y = run (c, x, 1, { 64 }, [&] (int pos) { if (pos == swapAt) c.setKernel (kA2, 1000); });
        CHECK (maxDiff (y[0], refA) <= tol);
    }
}

TEST (convolver_kernel_swap_no_click)
{
    // sine through two different smooth IRs: the largest sample-to-sample step during the swap
    // must not exceed what the two steady-state signals contain themselves
    const auto setup = inlineSetup (1, 1);
    const int irLen = 20000, total = 60000, swapAt = 235 * 128;
    std::vector<float> hA ((size_t) irLen), hB ((size_t) irLen);
    for (int i = 0; i < irLen; ++i)
    {
        hA[(size_t) i] = (float) (0.002 * std::exp (-i / 4000.0) * std::cos (0.01 * i));
        hB[(size_t) i] = (float) (-0.003 * std::exp (-i / 2500.0) * std::cos (0.013 * i + 1.0));
    }
    Chans x (1, std::vector<float> ((size_t) total));
    for (int i = 0; i < total; ++i) x[0][(size_t) i] = (float) std::sin (kTwoPi * 220.0 * i / 48000.0);
    const auto refA = refConvolve (x[0], hA), refB = refConvolve (x[0], hB);
    auto step = [] (const std::vector<float>& v, int from, int to) { float d = 0; for (int i = from + 1; i < to; ++i) d = std::max (d, std::abs (v[(size_t) i] - v[(size_t) i - 1])); return d; };
    const float allowed = std::max (step (refA, swapAt - 2000, swapAt + 8000), step (refB, swapAt - 2000, swapAt + 8000));

    Convolver c (setup);
    c.prepare (irLen);
    c.setKernel (makeConvolverKernel (setup, { { 0, 0, hA } }));
    const auto y = run (c, x, 1, { 128 }, [&] (int pos) { if (pos == swapAt) c.setKernel (makeConvolverKernel (setup, { { 0, 0, hB } }), 2048); });
    CHECK (step (y[0], swapAt - 2000, swapAt + 8000) <= 1.5f * allowed);
    CHECK (maxDiff (y[0], refB, (size_t) swapAt + 4096) <= 1.0e-4f * peakOf (refB));

    // head-only IRs: the fade is exactly the documented raised-cosine mix, starting at the pick-up
    const std::vector<float> gA { 0.5f, 0.25f }, gB { -0.4f, 0.0f, 0.3f };
    const auto rA = bruteConvolve (x[0], gA), rB = bruteConvolve (x[0], gB);
    Convolver d (setup);
    d.prepare (64);
    d.setKernel (makeConvolverKernel (setup, { { 0, 0, gA } }));
    const int fade = 1000;
    const auto z = run (d, x, 1, { 64 }, [&] (int pos) { if (pos == 6400) d.setKernel (makeConvolverKernel (setup, { { 0, 0, gB } }), fade); });
    float err = 0;
    for (int i = 0; i < 12000; ++i)
    {
        const float t = clampv ((float) (i - 6400 + 1) / (float) fade, 0.0f, 1.0f), g = t * t * (3.0f - 2.0f * t);
        err = std::max (err, std::abs (z[0][(size_t) i] - ((1.0f - g) * rA[(size_t) i] + g * rB[(size_t) i])));
    }
    CHECK (err <= 1.0e-5f);
}

TEST (convolver_null_kernel_silence)
{
    const auto setup = inlineSetup (2, 2);
    const Chans x { noise (40000, 81), noise (40000, 82) };
    Convolver c (setup);
    c.prepare (10000);
    CHECK (! c.hasKernel());
    auto silent = run (c, x, 2, { 100 });           // no kernel at all
    CHECK (peakOf (silent[0]) == 0.0f && peakOf (silent[1]) == 0.0f);

    c.reset();
    c.setKernel (makeConvolverKernel (setup, { { 0, 0, noise (10000, 83, 3000.0) }, { 1, 1, noise (9000, 84, 3000.0) } }));
    const auto y = run (c, x, 2, { 100 }, [&] (int pos) { if (pos == 20000) c.setKernel (nullptr, 512); });
    CHECK (peakOf (std::vector<float> (y[0].begin() + 10000, y[0].begin() + 20000)) > 0.1f);
    float tail = 0;
    for (size_t i = 20000 + 64 + 512; i < y[0].size(); ++i) tail = std::max ({ tail, std::abs (y[0][i]), std::abs (y[1][i]) });
    CHECK (tail == 0.0f);
    CHECK (! c.hasKernel());

    // and back in again: fades in, then exact
    Convolver d (setup);
    d.prepare (10000);
    const auto h = noise (5000, 85, 1500.0);
    const auto z = run (d, x, 2, { 100 }, [&] (int pos) { if (pos == 10000) d.setKernel (makeConvolverKernel (setup, { { 1, 0, h } }), 256); });
    const auto ref = refConvolve (x[1], h);
    CHECK (peakOf (std::vector<float> (z[0].begin(), z[0].begin() + 10000)) == 0.0f);
    CHECK (maxDiff (z[0], ref, 10000 + 1024) <= 1.0e-4f * peakOf (ref));
    CHECK (peakOf (z[1]) == 0.0f);
}

TEST (convolver_reset_and_prepare)
{
    const auto setup = inlineSetup (1, 1);
    const auto h = noise (12000, 91, 4000.0);
    const Chans x { noise (30000, 92) };
    const auto ref = refConvolve (x[0], h);
    Convolver c (setup);
    c.prepare (12000);
    c.setKernel (makeConvolverKernel (setup, { { 0, 0, h } }));
    run (c, x, 1, { 300 });
    c.reset();                                      // keeps the kernel, forgets the audio
    const auto y = run (c, x, 1, { 300 });
    CHECK (maxDiff (y[0], ref) <= 1.0e-4f * peakOf (ref));
    c.prepare (12000);                              // keeps the kernel as well
    const auto z = run (c, x, 1, { 300 });
    CHECK (maxDiff (z[0], ref) <= 1.0e-4f * peakOf (ref));

    // IR longer than prepared: truncated to the prepared stages, no crash
    Convolver d (setup);
    d.prepare (500);
    d.setKernel (makeConvolverKernel (setup, { { 0, 0, h } }));
    const auto w = run (d, x, 1, { 300 });
    const auto refShort = refConvolve (x[0], std::vector<float> (h.begin(), h.begin() + 512));
    CHECK (maxDiff (w[0], refShort) <= 1.0e-4f * peakOf (refShort));
}

TEST (convolver_background_matches_inline)
{
    ConvolverSetup bgSetup; bgSetup.numInputs = 2; bgSetup.numOutputs = 2; bgSetup.useBackgroundThread = true;
    const int irLen = 100001, total = 200000;
    const Chans x { noise (total, 101), noise (total, 102) };
    std::vector<ConvolverRoute> routes;
    for (int i = 0; i < 2; ++i) for (int o = 0; o < 2; ++o) routes.push_back ({ i, o, noise (irLen - 1000 * (i + o), 110 + (uint64_t) (2 * i + o), 30000.0) });
    auto k = makeConvolverKernel (bgSetup, routes);

    Convolver a (inlineSetup (2, 2));
    a.prepare (irLen); a.setKernel (k);
    const auto ya = run (a, x, 2, { 256 });

    Convolver b (bgSetup);                          // worker thread, we wait for it after every block
    b.prepare (irLen); b.setKernel (k);
    const auto yb = run (b, x, 2, { 256 }, [&] (int) { waitIdle (b); });
    CHECK (b.underruns() == 0);

    Convolver n (bgSetup);                          // worker exists, but offline mode computes inline
    n.prepare (irLen); n.setNonRealtime (true); n.setKernel (k);
    const auto yn = run (n, x, 2, { 256 });
    CHECK (n.underruns() == 0);

    for (size_t o = 0; o < 2; ++o)
    {
        CHECK (peakOf (ya[o]) > 1.0f);
        CHECK (maxDiff (ya[o], yb[o]) <= 1.0e-6f * peakOf (ya[o]));
        CHECK (maxDiff (ya[o], yn[o]) <= 1.0e-6f * peakOf (ya[o]));
    }

    // switching realtime -> offline -> realtime mid-stream keeps the tail intact
    Convolver m (bgSetup);
    m.prepare (irLen); m.setKernel (k);
    const auto ym = run (m, x, 2, { 256 }, [&] (int pos)
    {
        if (pos == 60160) m.setNonRealtime (true);
        if (pos == 130048) m.setNonRealtime (false);
        waitIdle (m);
    });
    CHECK (m.underruns() == 0);
    for (size_t o = 0; o < 2; ++o) CHECK (maxDiff (ya[o], ym[o]) <= 1.0e-6f * peakOf (ya[o]));
}

TEST (convolver_background_swap)
{
    // kernel swap with the worker thread: after the fade the output is exactly the new kernel
    ConvolverSetup setup; setup.numInputs = 1; setup.numOutputs = 1;
    const int irLen = 90001, total = 220000, swapAt = 782 * 128;
    const auto hA = noise (irLen, 121, 20000.0), hB = noise (irLen, 122, 15000.0);
    const Chans x { noise (total, 123) };
    const auto refA = refConvolve (x[0], hA), refB = refConvolve (x[0], hB);
    Convolver c (setup);
    c.prepare (irLen);
    c.setKernel (makeConvolverKernel (setup, { { 0, 0, hA } }));
    bool swapped = false;
    const auto y = run (c, x, 1, { 128 }, [&] (int pos)
    {
        if (pos == swapAt) { c.setKernel (makeConvolverKernel (setup, { { 0, 0, hB } }), 2048); swapped = true; }
        waitIdle (c);
    });
    CHECK (swapped);
    CHECK (c.underruns() == 0);
    CHECK (maxDiff (y[0], refA, 0, (size_t) swapAt) <= 1.0e-4f * peakOf (refA));
    CHECK (maxDiff (y[0], refB, (size_t) swapAt + 4096) <= 1.0e-4f * peakOf (refB));
}

TEST (convolver_swap_stress)
{
    ConvolverSetup setup; setup.numInputs = 2; setup.numOutputs = 2;
    const int irLen = 70001, stress = 150000, settle = 180000, total = stress + settle;
    const Chans x { noise (total, 131), noise (total, 132) };
    std::vector<std::shared_ptr<ConvolverKernel>> kernels;
    std::vector<std::vector<float>> irs;
    for (int v = 0; v < 3; ++v)
    {
        irs.push_back (noise (irLen - 5000 * v, 140 + (uint64_t) v, 15000.0));
        kernels.push_back (makeConvolverKernel (setup, { { 0, 0, irs.back() }, { 1, 1, irs.back() }, { 0, 1, irs.back() } }));
    }
    kernels.push_back (nullptr);
    double absSum = 0; for (float v : irs[0]) absSum += std::abs (v);

    Convolver c (setup);
    c.prepare (irLen);
    c.setKernel (kernels[0]);
    std::atomic<bool> stop { false };
    std::atomic<int> swaps { 0 };
    std::thread swapper ([&]
    {
        Rng rng (9);
        while (! stop.load())
        {
            c.setKernel (kernels[(size_t) (rng.next() % kernels.size())], 64 + (int) (rng.next() % 3000));
            ++swaps;
            std::this_thread::sleep_for (std::chrono::microseconds (100 + rng.next() % 400));
        }
    });
    const auto y = run (c, x, 2, { 64, 256, 31 }, [&] (int pos)
    {
        if (pos < stress) { if ((pos & 1023) < 64) std::this_thread::sleep_for (std::chrono::microseconds (150)); return; }
        if (! stop.load())
        {
            stop = true; swapper.join();
            c.setKernel (kernels[1], 500);          // final kernel
        }
        waitIdle (c);
    });
    CHECK (swaps.load() > 20);
    bool finite = true; float peak = 0;
    for (const auto& ch : y) for (float v : ch) { finite = finite && std::isfinite (v); peak = std::max (peak, std::abs (v)); }
    CHECK (finite);
    CHECK (peak <= 4.0f * (float) absSum);          // never more than two kernels, two inputs each
    CHECK (c.hasKernel());
    // long after the last swap (more than one IR length, so blocks the worker may have lost
    // during the stress phase have left the history) the output is exactly the final kernel
    auto ref0 = refConvolve (x[0], irs[1]);
    auto ref1 = ref0; add (ref1, refConvolve (x[1], irs[1]));
    const size_t from = (size_t) total - 60000;
    CHECK (maxDiff (y[0], ref0, from) <= 1.0e-4f * peakOf (ref0));
    CHECK (maxDiff (y[1], ref1, from) <= 1.0e-4f * peakOf (ref1));
}

TEST (convolver_sixty_four_outputs)
{
    ConvolverSetup setup; setup.numInputs = 1; setup.numOutputs = 64;     // 7th-order Ambisonics, with worker
    const Chans x { noise (20000, 151) };
    std::vector<ConvolverRoute> routes;
    std::vector<std::vector<float>> irs;
    for (int o = 0; o < 64; ++o) { irs.push_back (noise (8300 + 7 * o, 160 + (uint64_t) o, 2500.0)); routes.push_back ({ 0, o, irs.back() }); }
    Convolver c (setup);
    c.prepare (9000);
    c.setKernel (makeConvolverKernel (setup, routes));
    const auto y = run (c, x, 64, { 512 }, [&] (int) { waitIdle (c); });
    CHECK (c.underruns() == 0);
    for (int o : { 0, 31, 63 })
    {
        const auto ref = refConvolve (x[0], irs[(size_t) o]);
        CHECK (maxDiff (y[(size_t) o], ref) <= 1.0e-4f * peakOf (ref));
    }
}
