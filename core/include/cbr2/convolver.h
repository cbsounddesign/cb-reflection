// Zero-latency, non-uniformly partitioned convolution engine (Gardner style).
//
// Stage layout (fixed, independent of sample rate):
//   head     direct time-domain FIR            IR [0, 64)
//   stage 0  FFT block   64, audio thread      IR [64, 512)
//   stage 1  FFT block  512, audio thread      IR [512, 8192)
//   stage 2  FFT block 4096, worker thread     IR [8192, 65536)
//   stage 3  FFT block 32768, worker thread    IR [65536, end)
// A stage with block size B that is computed on the audio thread starts at IR offset B, a stage
// computed on the worker starts at 2B, so the worker always has B samples of slack.
//
// The input side (FIR history, frequency-domain delay lines) is shared by all kernels. A newly
// set kernel therefore "sees" the complete past input: after the crossfade the output is exactly
// what it would have been had the new kernel been running forever (no tail drop-out on a swap).
#pragma once
#include "common.h"
#include <memory>

namespace cbr2 {

/// One IR from one input channel to one output channel. Routes with the same (input, output)
/// pair are summed. True stereo = 4 routes (LL, LR, RL, RR).
struct ConvolverRoute { int input = 0; int output = 0; std::vector<float> ir; };

struct ConvolverSetup
{
    int  numInputs = 2, numOutputs = 2;   // 1 .. kMaxChannels each
    int  maxBlockSize = 1024;             // informational, process() accepts any n
    bool useBackgroundThread = true;      // run the 4096 / 32768 stages on a worker thread
};

/// Immutable, prepared IR set: all partition spectra precomputed. Build it on a background
/// thread with makeConvolverKernel(). The members are implementation detail of the engine.
class ConvolverKernel
{
public:
    static constexpr int kNumStages = 4;
    int numInputs() const noexcept  { return numIn; }
    int numOutputs() const noexcept { return numOut; }
    /// Longest route IR in samples (after trimming trailing zeros).
    int irLength() const noexcept   { return length; }

    struct Route
    {
        int in = 0, out = 0;
        int headLen = 0;                         // used taps of `head`
        std::vector<float> head;                 // time-domain taps for the direct FIR
        int parts[kNumStages] = { 0, 0, 0, 0 };  // partitions per stage
        // per stage: parts * 2 * (B + 1) floats; per partition (B+1) real parts, then (B+1) imaginary parts
        std::vector<float> spec[kNumStages];
    };
    int numIn = 0, numOut = 0, length = 0;
    int maxParts[kNumStages] = { 0, 0, 0, 0 };
    std::vector<Route> routes;
    std::vector<std::vector<int>> byOutput;      // route indices per output channel
};

/// NOT realtime. Invalid routes (channel index out of range, empty) are ignored, non-finite
/// samples are replaced by 0, IRs are limited to kMaxIrSeconds at kMaxSampleRate.
std::shared_ptr<ConvolverKernel> makeConvolverKernel (const ConvolverSetup&, const std::vector<ConvolverRoute>& routes);

class Convolver
{
public:
    explicit Convolver (const ConvolverSetup&);
    ~Convolver();
    Convolver (const Convolver&) = delete;
    Convolver& operator= (const Convolver&) = delete;

    /// NOT realtime, not while process() is running: allocate everything needed for IRs up to
    /// maxIrSamples (longer kernels are truncated). Clears all audio state; a kernel that was
    /// set before stays set.
    void prepare (int maxIrSamples);

    /// Any thread, wait-free for the audio thread: schedule a new kernel. The audio thread picks
    /// it up at the next 64-sample boundary and crossfades (raised-cosine, gains sum to 1, each
    /// stage over ~fadeSamples) from the old kernel to the new one. nullptr fades to silence.
    /// If several kernels are set while a fade is running only the latest one is used.
    /// A kernel picked up before any audio was processed since prepare()/reset() starts
    /// immediately, without fade. Kernels with more channels than the setup are ignored.
    void setKernel (std::shared_ptr<ConvolverKernel> k, int fadeSamples = 2048);

    /// Audio thread. in/out: planar, numInputs / numOutputs channels. Does not allocate, lock
    /// or free. in and out may NOT alias. Before prepare() the output is silence.
    void process (const float* const* in, float* const* out, int n) noexcept;

    /// Clear all audio state (audio thread, or while not processing). Keeps the kernel; a
    /// running crossfade is completed immediately.
    void reset() noexcept;

    /// Offline bounce: the large stages are computed inline on the calling thread;
    /// deterministic, never drops the tail. May be toggled at any time.
    void setNonRealtime (bool) noexcept;

    /// True once a kernel is actually running on the audio thread.
    bool hasKernel() const noexcept;
    /// Number of large-stage blocks that were not ready in time (replaced by silence).
    int underruns() const noexcept;
    /// Added latency in samples: always 0.
    static constexpr int latencySamples() noexcept { return 0; }

    /// Frees retired kernels when no background thread is used (otherwise the worker does it).
    /// Called implicitly by setKernel(). Never call from the audio thread.
    void collectGarbage();
    /// True when the worker has finished everything handed to it so far. For tests / offline
    /// use; call from the thread that calls process().
    bool isBackgroundIdle() const noexcept;

    const ConvolverSetup& setup() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace cbr2
