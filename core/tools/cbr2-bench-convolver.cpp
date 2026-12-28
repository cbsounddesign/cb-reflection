// Benchmark of the partitioned convolver: true-stereo IRs at 48 kHz, 64-sample blocks.
// usage: cbr2-bench-convolver [seconds of audio to process, default 20]
#include "cbr2/convolver.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <thread>

using namespace cbr2;
using Clock = std::chrono::steady_clock;

static double seconds (Clock::duration d) { return std::chrono::duration<double> (d).count(); }

static void bench (double irSeconds, bool background, double audioSeconds)
{
    const double sr = 48000.0;
    const int block = 64, irLen = (int) (irSeconds * sr);
    ConvolverSetup setup; setup.numInputs = 2; setup.numOutputs = 2; setup.maxBlockSize = block; setup.useBackgroundThread = background;

    Rng rng (1);
    std::vector<ConvolverRoute> routes;
    for (int i = 0; i < 2; ++i)
        for (int o = 0; o < 2; ++o)
        {
            ConvolverRoute r; r.input = i; r.output = o; r.ir.resize ((size_t) irLen);
            for (int s = 0; s < irLen; ++s) r.ir[(size_t) s] = (float) (rng.uniform (-1, 1) * std::exp (-6.9 * s / irLen) * 0.01);
            routes.push_back (std::move (r));
        }
    const auto t0 = Clock::now();
    auto kernel = makeConvolverKernel (setup, routes);
    const double buildMs = 1000.0 * seconds (Clock::now() - t0);

    Convolver conv (setup);
    conv.prepare (irLen);
    conv.setKernel (kernel);

    const int numBlocks = (int) (audioSeconds * sr / block);
    std::vector<float> inL ((size_t) block), inR ((size_t) block), outL ((size_t) block), outR ((size_t) block);
    const float* in[2] = { inL.data(), inR.data() };
    float* out[2] = { outL.data(), outR.data() };
    double audioThread = 0, worst = 0, checksum = 0;
    const std::clock_t cpu0 = std::clock();
    for (int b = 0; b < numBlocks; ++b)
    {
        for (int s = 0; s < block; ++s) { inL[(size_t) s] = (float) rng.uniform (-1, 1); inR[(size_t) s] = (float) rng.uniform (-1, 1); }
        const auto a = Clock::now();
        conv.process (in, out, block);
        const double dt = seconds (Clock::now() - a);
        audioThread += dt; worst = std::max (worst, dt);
        checksum += outL[0] + outR[block - 1];
        // we run faster than realtime: give the worker the time it would have in real life
        if (background) while (! conv.isBackgroundIdle()) std::this_thread::yield();
    }
    const double cpu = (double) (std::clock() - cpu0) / CLOCKS_PER_SEC;
    const double audio = numBlocks * block / sr, blockMs = 1000.0 * block / sr;
    std::printf ("%4.0f s IR  %-10s  audio thread %5.2f %% of realtime   worst block %7.3f ms (%5.1f %% of %.2f ms)",
                 irSeconds, background ? "background" : "inline", 100.0 * audioThread / audio, 1000.0 * worst, 100.0 * 1000.0 * worst / blockMs, blockMs);
    if (background) std::printf ("   all threads %5.2f %%", 100.0 * cpu / audio);   // includes generating the test noise and the idle polling
    std::printf ("   underruns %d   kernel build %.0f ms   [%g]\n", conv.underruns(), buildMs, checksum);
}

int main (int argc, char** argv)
{
    const double audioSeconds = argc > 1 ? std::max (1.0, std::atof (argv[1])) : 20.0;
    std::printf ("cbr2 convolver benchmark: true stereo (4 IRs), 48 kHz, 64-sample blocks, %.0f s of audio\n", audioSeconds);
    for (double ir : { 10.0, 30.0 })
        for (bool bg : { false, true })
            bench (ir, bg, audioSeconds);
    return 0;
}
