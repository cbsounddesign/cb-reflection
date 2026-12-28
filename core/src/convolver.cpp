#include "cbr2/convolver.h"
#include "cbr2/fft.h"
#include <atomic>
#include <cstring>
#include <mutex>
#include <semaphore>
#include <thread>

#if defined(__SSE2__) || defined(_M_X64)
 #include <xmmintrin.h>
#endif

#if defined(_MSC_VER)
 #define CBR2_RESTRICT __restrict
#else
 #define CBR2_RESTRICT __restrict__
#endif

namespace cbr2 {
namespace {

constexpr int  kHead = 64;                                   // direct FIR taps
constexpr int  kNumStages = ConvolverKernel::kNumStages;
constexpr int  kStageB[kNumStages]   = { 64, 512, 4096, 32768 };
constexpr int  kStageOff[kNumStages] = { 64, 512, 8192, 65536 };   // == B (inline) or 2B (background)
constexpr bool kStageBg[kNumStages]  = { false, false, true, true };
constexpr int  kChunk = 64;                                  // smallest block; all B are multiples
constexpr int  kRing = 4;                                    // ring slots (power of two), one is the write slot
constexpr int  kGarbage = 16;

/// Partitions stage t needs for an IR of `len` samples.
int partsFor (int t, int64_t len)
{
    const int64_t end = t + 1 < kNumStages ? std::min<int64_t> (len, kStageOff[t + 1]) : len;
    const int64_t seg = end - kStageOff[t];
    return seg > 0 ? (int) ((seg + kStageB[t] - 1) / kStageB[t]) : 0;
}

/// acc += x * h for split-complex arrays. Plain loops over independent arrays: auto-vectorises.
inline void mulAcc (float* CBR2_RESTRICT ar, float* CBR2_RESTRICT ai,
                    const float* CBR2_RESTRICT xr, const float* CBR2_RESTRICT xi,
                    const float* CBR2_RESTRICT hr, const float* CBR2_RESTRICT hi, int n) noexcept
{
    for (int i = 0; i < n; ++i)
    {
        ar[i] += xr[i] * hr[i] - xi[i] * hi[i];
        ai[i] += xr[i] * hi[i] + xi[i] * hr[i];
    }
}

struct ScopedNoDenormals
{
   #if defined(__SSE2__) || defined(_M_X64)
    unsigned int old;
    ScopedNoDenormals() noexcept : old (_mm_getcsr()) { _mm_setcsr (old | 0x8040u); }
    ~ScopedNoDenormals() noexcept { _mm_setcsr (old); }
   #elif defined(__aarch64__)
    uint64_t old;
    ScopedNoDenormals() noexcept { __asm__ volatile ("mrs %0, fpcr" : "=r" (old)); const uint64_t v = old | (1ull << 24); __asm__ volatile ("msr fpcr, %0" : : "r" (v)); }
    ~ScopedNoDenormals() noexcept { __asm__ volatile ("msr fpcr, %0" : : "r" (old)); }
   #else
    ScopedNoDenormals() noexcept {}
   #endif
};

/// Input side + arithmetic of one FFT stage: 2B window, frequency-domain delay line, MAC + IFFT.
/// Owned by exactly one thread at a time (audio thread, or whoever holds the job lock).
struct StageCore
{
    int t = 0, B = 0, n = 0, slots = 0, numIn = 0, numOut = 0, head = 0;
    std::vector<float> window;                 // numIn * 2B
    std::vector<float> fdl;                    // numIn * slots * 2n (re | im per slot)
    std::unique_ptr<FFTf> fft;
    std::vector<std::complex<float>> spec;     // n
    std::vector<float> time, acc;              // 2B, 2n

    void init (int stage, int maxParts, int nIn, int nOut)
    {
        t = stage; B = kStageB[t]; n = B + 1; slots = maxParts + 1; numIn = nIn; numOut = nOut; head = 0;
        window.assign ((size_t) numIn * 2 * B, 0.0f);
        fdl.assign ((size_t) numIn * slots * 2 * n, 0.0f);
        fft = std::make_unique<FFTf> (2 * B);
        spec.assign ((size_t) n, {});
        time.assign ((size_t) 2 * B, 0.0f);
        acc.assign ((size_t) 2 * n, 0.0f);
    }
    void clear() noexcept
    {
        std::fill (window.begin(), window.end(), 0.0f);
        std::fill (fdl.begin(), fdl.end(), 0.0f);
        head = 0;
    }
    /// Append one input block (numIn * B, planar); nullptr = a block of silence.
    void push (const float* block) noexcept
    {
        head = head + 1 == slots ? 0 : head + 1;
        for (int c = 0; c < numIn; ++c)
        {
            float* w = window.data() + (size_t) c * 2 * B;
            float* dst = fdl.data() + ((size_t) c * slots + head) * 2 * n;
            if (block) std::memcpy (w + B, block + (size_t) c * B, sizeof (float) * B);
            else       std::memset (w + B, 0, sizeof (float) * B);
            fft->forwardReal (w, spec.data());
            const float* s = reinterpret_cast<const float*> (spec.data());
            float* CBR2_RESTRICT re = dst; float* CBR2_RESTRICT im = dst + n;
            for (int i = 0; i < n; ++i) { re[i] = s[2 * i]; im[i] = s[2 * i + 1]; }
            std::memcpy (w, w + B, sizeof (float) * B);
        }
    }
    /// Output block (numOut * B, planar) of kernel k for the block pushed `shift` pushes ago.
    void compute (const ConvolverKernel& k, int shift, float* dst) noexcept
    {
        const int limit = slots - 1;
        float* ar = acc.data(); float* ai = ar + n;
        for (int o = 0; o < numOut; ++o)
        {
            float* d = dst + (size_t) o * B;
            bool any = false;
            if (o < (int) k.byOutput.size())
                for (int ri : k.byOutput[(size_t) o])
                {
                    const auto& rt = k.routes[(size_t) ri];
                    const int P = std::min (rt.parts[t], limit);
                    if (P <= 0 || rt.in >= numIn) continue;
                    if (! any) { std::memset (ar, 0, sizeof (float) * 2 * n); any = true; }
                    const float* H = rt.spec[t].data();
                    const float* X = fdl.data() + (size_t) rt.in * slots * 2 * n;
                    int slot = head - shift; if (slot < 0) slot += slots;
                    for (int p = 0; p < P; ++p)
                    {
                        const float* x = X + (size_t) slot * 2 * n;
                        const float* h = H + (size_t) p * 2 * n;
                        mulAcc (ar, ai, x, x + n, h, h + n, n);
                        if (--slot < 0) slot += slots;
                    }
                }
            if (! any) { std::memset (d, 0, sizeof (float) * B); continue; }
            float* s = reinterpret_cast<float*> (spec.data());
            for (int i = 0; i < n; ++i) { s[2 * i] = ar[i]; s[2 * i + 1] = ai[i]; }
            fft->inverseReal (spec.data(), time.data());
            std::memcpy (d, time.data() + B, sizeof (float) * B);
        }
    }
};

struct KernelNode
{
    std::shared_ptr<ConvolverKernel> kernel;
    int fade = 2048;
    uint32_t id = 0;       // activation id, written by the audio thread before publishing
};

struct BlockTag { int64_t seq = 0; uint32_t epoch = 0, act = 0; };

/// SPSC ring of audio blocks. Slot (w & mask) is always free for the producer to fill; the
/// consumer may keep reading the front slot until it advances r.
struct BlockRing
{
    BlockTag tag[kRing];
    std::vector<float> data;
    size_t blockFloats = 0;
    std::atomic<uint32_t> w { 0 }, r { 0 };

    void init (size_t floatsPerBlock) { blockFloats = floatsPerBlock; data.assign (floatsPerBlock * kRing, 0.0f); w = 0; r = 0; }
    bool full() const noexcept  { return w.load (std::memory_order_relaxed) - r.load (std::memory_order_acquire) >= (uint32_t) (kRing - 1); }
    bool empty() const noexcept { return r.load (std::memory_order_relaxed) == w.load (std::memory_order_acquire); }
    float* writeData() noexcept { return data.data() + (w.load (std::memory_order_relaxed) & (kRing - 1)) * blockFloats; }
    BlockTag& writeTag() noexcept { return tag[w.load (std::memory_order_relaxed) & (kRing - 1)]; }
    void publish() noexcept { w.store (w.load (std::memory_order_relaxed) + 1, std::memory_order_release); }
    const float* frontData() const noexcept { return data.data() + (r.load (std::memory_order_relaxed) & (kRing - 1)) * blockFloats; }
    const BlockTag& frontTag() const noexcept { return tag[r.load (std::memory_order_relaxed) & (kRing - 1)]; }
    void pop() noexcept { r.store (r.load (std::memory_order_relaxed) + 1, std::memory_order_release); }
};

} // namespace

// =========================================================================================
std::shared_ptr<ConvolverKernel> makeConvolverKernel (const ConvolverSetup& setup, const std::vector<ConvolverRoute>& routes)
{
    auto k = std::make_shared<ConvolverKernel>();
    k->numIn  = clampv (setup.numInputs, 1, kMaxChannels);
    k->numOut = clampv (setup.numOutputs, 1, kMaxChannels);
    k->byOutput.resize ((size_t) k->numOut);
    const int64_t maxLen = (int64_t) (kMaxIrSeconds * kMaxSampleRate);

    // merge routes per (in, out), sanitise, trim trailing zeros
    std::vector<int> index ((size_t) k->numIn * k->numOut, -1);
    std::vector<std::vector<float>> irs;
    for (const auto& r : routes)
    {
        if (r.input < 0 || r.input >= k->numIn || r.output < 0 || r.output >= k->numOut || r.ir.empty()) continue;
        int& ix = index[(size_t) r.input * k->numOut + r.output];
        if (ix < 0)
        {
            ix = (int) irs.size(); irs.emplace_back();
            ConvolverKernel::Route rt; rt.in = r.input; rt.out = r.output;
            k->routes.push_back (std::move (rt));
        }
        auto& dst = irs[(size_t) ix];
        const size_t len = (size_t) std::min<int64_t> ((int64_t) r.ir.size(), maxLen);
        if (dst.size() < len) dst.resize (len, 0.0f);
        for (size_t i = 0; i < len; ++i) { const float v = r.ir[i]; if (std::isfinite (v)) dst[i] += v; }
    }

    std::unique_ptr<FFTf> fft[kNumStages];
    std::vector<float> time;
    std::vector<std::complex<float>> spec;
    for (size_t ri = 0; ri < k->routes.size(); ++ri)
    {
        auto& rt = k->routes[ri];
        auto& ir = irs[ri];
        size_t len = ir.size();
        while (len > 0 && ir[len - 1] == 0.0f) --len;
        k->length = std::max (k->length, (int) len);
        rt.head.assign ((size_t) kHead, 0.0f);
        rt.headLen = (int) std::min<size_t> (len, (size_t) kHead);
        std::copy (ir.begin(), ir.begin() + rt.headLen, rt.head.begin());
        for (int t = 0; t < kNumStages; ++t)
        {
            const int B = kStageB[t], n = B + 1, P = partsFor (t, (int64_t) len);
            rt.parts[t] = P;
            k->maxParts[t] = std::max (k->maxParts[t], P);
            if (P == 0) continue;
            if (! fft[t]) fft[t] = std::make_unique<FFTf> (2 * B);
            time.assign ((size_t) 2 * B, 0.0f);
            spec.resize ((size_t) n);
            rt.spec[t].resize ((size_t) P * 2 * n);
            const size_t segEnd = t + 1 < kNumStages ? std::min (len, (size_t) kStageOff[t + 1]) : len;
            for (int p = 0; p < P; ++p)
            {
                const size_t a = (size_t) kStageOff[t] + (size_t) p * B, b = std::min (a + (size_t) B, segEnd);
                std::fill (time.begin(), time.begin() + B, 0.0f);
                std::copy (ir.begin() + (ptrdiff_t) a, ir.begin() + (ptrdiff_t) b, time.begin());
                fft[t]->forwardReal (time.data(), spec.data());
                float* re = rt.spec[t].data() + (size_t) p * 2 * n; float* im = re + n;
                for (int i = 0; i < n; ++i) { re[i] = spec[(size_t) i].real(); im[i] = spec[(size_t) i].imag(); }
            }
        }
        k->byOutput[(size_t) rt.out].push_back ((int) ri);
        std::vector<float>().swap (ir);
    }
    return k;
}

// =========================================================================================
struct Convolver::Impl
{
    // ---- one large stage: job side (worker, or audio thread in inline mode; guarded by jobLock)
    struct BgStage
    {
        StageCore core;
        BlockRing in;                      // audio -> job: input blocks (numIn * B)
        BlockRing out[2];                  // job -> audio: output blocks per kernel slot (numOut * B)
        int64_t lastSeq = -1;
        uint32_t epoch = 0;
        std::atomic<uint32_t> seenAct[2] { { 0 }, { 0 } };
    };
    struct InlineStage
    {
        StageCore core;
        std::vector<float> accum;          // numIn * B, block being filled
    };
    struct Slot                            // audio-thread view of one running kernel
    {
        KernelNode* node = nullptr;
        const ConvolverKernel* k = nullptr;
        uint32_t act = 0;
        std::vector<float> headOut;        // numOut * kChunk
        std::vector<float> inlineCur[kNumStages];
        bool inlineHave[kNumStages] = {};
        const float* bgCur[kNumStages] = {};
        bool bgHeld[kNumStages] = {};
    };

    ConvolverSetup setup;
    int numIn = 2, numOut = 2;
    bool prepared = false;
    int cap[kNumStages] = {};              // max partitions per stage (0 = stage unused)

    // audio-thread state
    int64_t pos = 0;
    uint32_t epoch = 1, actCounter = 0;
    std::vector<float> hist;               // numIn * (kHead - 1 + kChunk)
    InlineStage inl[kNumStages];
    std::unique_ptr<BgStage> bg[kNumStages];
    Slot slot[2];
    int curSlot = -1, oldSlot = -1;
    bool fading = false;
    int fadeLen = 1;
    int fadePos[kNumStages + 1] = {};      // [0] head, [t + 1] stage t; -1 = new kernel not started yet
    float ramp[kChunk] = {};

    // shared
    std::atomic<KernelNode*> pending { nullptr };
    std::atomic<KernelNode*> active[2] { { nullptr }, { nullptr } };
    KernelNode* garbage[kGarbage] = {};
    std::atomic<uint32_t> garbageW { 0 }, garbageR { 0 };
    std::atomic<bool> nonRealtime { false }, running { false }, quit { false };
    std::atomic<int> underrunCount { 0 };
    std::atomic_flag jobLock;
    std::counting_semaphore<> wake { 0 };
    std::thread worker;
    bool haveWorker = false;
    std::mutex apiMutex;                   // serialises non-audio API calls only

    explicit Impl (const ConvolverSetup& s) : setup (s)
    {
        setup.numInputs  = numIn  = clampv (s.numInputs, 1, kMaxChannels);
        setup.numOutputs = numOut = clampv (s.numOutputs, 1, kMaxChannels);
    }
    ~Impl()
    {
        stopWorker();
        delete pending.exchange (nullptr);
        for (auto& s : slot) delete s.node;
        drainGarbage();
    }

    // ---- threads -------------------------------------------------------------------------
    void startWorker()
    {
        if (! setup.useBackgroundThread) return;
        quit = false; haveWorker = true;
        worker = std::thread ([this] { workerLoop(); });
    }
    void stopWorker()
    {
        if (! haveWorker) return;
        quit = true; wake.release();
        worker.join(); haveWorker = false;
    }
    void lockJobs() noexcept   { while (jobLock.test_and_set (std::memory_order_acquire)) std::this_thread::yield(); }
    void unlockJobs() noexcept { jobLock.clear (std::memory_order_release); }

    void workerLoop()
    {
        ScopedNoDenormals nd;
        for (;;)
        {
            wake.acquire();
            if (quit.load()) break;
            lockJobs();
            for (int t = 0; t < kNumStages; ++t) if (bg[t]) runJobs (t);
            unlockJobs();
            drainGarbage();
        }
    }
    void drainGarbage()
    {
        uint32_t r = garbageR.load (std::memory_order_relaxed);
        while (r != garbageW.load (std::memory_order_acquire))
        {
            delete garbage[r % kGarbage];
            garbageR.store (++r, std::memory_order_release);
        }
    }
    int garbageFree() const noexcept
    {
        return kGarbage - (int) (garbageW.load (std::memory_order_relaxed) - garbageR.load (std::memory_order_acquire));
    }
    void retire (KernelNode* node) noexcept      // audio thread; space was checked at pick-up
    {
        const uint32_t w = garbageW.load (std::memory_order_relaxed);
        garbage[w % kGarbage] = node;
        garbageW.store (w + 1, std::memory_order_release);
        if (haveWorker) wake.release();
    }

    // ---- job side ------------------------------------------------------------------------
    void emit (BgStage& g, int j, const KernelNode* node, int64_t seq, int shift) noexcept
    {
        if (! node->kernel || node->kernel->maxParts[g.core.t] == 0) return;
        auto& ring = g.out[j];
        if (ring.full()) return;                 // consumer stalled: drop, it will count an underrun
        ring.writeTag() = { seq, g.epoch, node->id };
        g.core.compute (*node->kernel, shift, ring.writeData());
        ring.publish();
    }
    /// Newly activated kernels get the two most recent blocks recomputed ("catch-up"), so the
    /// audio thread can switch this stage over without waiting for up to 3 B samples.
    void syncActivations (BgStage& g) noexcept
    {
        for (int j = 0; j < 2; ++j)
        {
            const KernelNode* node = active[j].load (std::memory_order_acquire);
            const uint32_t id = node ? node->id : 0;
            if (id == g.seenAct[j].load (std::memory_order_relaxed)) continue;
            if (node && g.lastSeq >= 0)
            {
                if (g.lastSeq >= 1) emit (g, j, node, g.lastSeq - 1, 1);
                emit (g, j, node, g.lastSeq, 0);
            }
            g.seenAct[j].store (id, std::memory_order_release);
        }
    }
    void runJobs (int t) noexcept
    {
        BgStage& g = *bg[t];
        for (;;)
        {
            syncActivations (g);
            if (g.in.empty()) break;
            const BlockTag tag = g.in.frontTag();
            if (tag.epoch != g.epoch) { g.core.clear(); g.epoch = tag.epoch; g.lastSeq = tag.seq - 1; }
            const int64_t gap = tag.seq - g.lastSeq - 1;           // blocks the audio thread had to drop
            if (gap < 0 || gap >= g.core.slots) g.core.clear();
            else for (int64_t i = 0; i < gap; ++i) g.core.push (nullptr);
            g.core.push (g.in.frontData());
            g.lastSeq = tag.seq;
            for (int j = 0; j < 2; ++j)
                if (const KernelNode* node = active[j].load (std::memory_order_acquire))
                    if (node->id == g.seenAct[j].load (std::memory_order_relaxed))
                        emit (g, j, node, tag.seq, 0);
            g.in.pop();
        }
    }

    // ---- audio thread: kernel slots --------------------------------------------------------
    int partsOf (const ConvolverKernel* k, int t) const noexcept { return k && cap[t] > 0 ? std::min (k->maxParts[t], cap[t]) : 0; }

    void activate (int j, KernelNode* node) noexcept
    {
        Slot& s = slot[j];
        s.node = node; s.k = node->kernel.get();
        s.act = node->id = ++actCounter;
        for (int t = 0; t < kNumStages; ++t)
        {
            s.inlineHave[t] = false; s.bgCur[t] = nullptr; s.bgHeld[t] = false;
            if (bg[t]) { auto& ring = bg[t]->out[j]; while (! ring.empty()) ring.pop(); }   // stale blocks of an earlier kernel
        }
        active[j].store (node, std::memory_order_release);
    }
    void deactivate (int j) noexcept
    {
        Slot& s = slot[j];
        active[j].store (nullptr, std::memory_order_release);
        for (int t = 0; t < kNumStages; ++t)
        {
            if (s.bgHeld[t]) { bg[t]->out[j].pop(); s.bgHeld[t] = false; }
            s.bgCur[t] = nullptr; s.inlineHave[t] = false;
        }
        KernelNode* node = s.node;
        s.node = nullptr; s.k = nullptr;
        retire (node);
    }
    void finishFade() noexcept
    {
        fading = false;
        if (oldSlot >= 0) { deactivate (oldSlot); oldSlot = -1; }
        if (curSlot >= 0 && slot[curSlot].k == nullptr) { deactivate (curSlot); curSlot = -1; }
        running.store (curSlot >= 0, std::memory_order_release);
    }
    void runJobsInline() noexcept
    {
        lockJobs();
        for (int t = 0; t < kNumStages; ++t) if (bg[t]) runJobs (t);
        unlockJobs();
    }
    void tryPickup (bool inlineMode) noexcept
    {
        if (fading || pending.load (std::memory_order_relaxed) == nullptr || garbageFree() < 4) return;
        KernelNode* node = pending.exchange (nullptr, std::memory_order_acq_rel);
        if (node == nullptr) return;
        if (! node->kernel && curSlot < 0) { retire (node); return; }

        const int j = curSlot < 0 ? 0 : 1 - curSlot;
        activate (j, node);
        oldSlot = curSlot; curSlot = j;
        fading = true;
        if (pos == 0)        // nothing processed since reset: all history is silence, switch at once
        {
            finishFade();
        }
        else
        {
            fadeLen = std::max (1, node->fade);
            fadePos[0] = 0;
            for (int t = 0; t < kNumStages; ++t)
                fadePos[t + 1] = partsOf (slot[j].k, t) > 0 ? -1 : 0;
        }
        // let the job side see the new kernel now (catch-up blocks for the large stages)
        if (inlineMode) runJobsInline(); else wake.release();
    }
    /// Make the block with sequence number q the current block of slot j in large stage t.
    void fetchBg (int j, int t, int64_t q, bool advance) noexcept
    {
        Slot& s = slot[j];
        auto& ring = bg[t]->out[j];
        if (s.bgHeld[t])
        {
            if (! advance) return;
            ring.pop(); s.bgHeld[t] = false;
        }
        s.bgCur[t] = nullptr;
        while (! ring.empty())
        {
            const BlockTag& tag = ring.frontTag();
            if (tag.epoch != epoch || tag.act != s.act || tag.seq < q) { ring.pop(); continue; }
            if (tag.seq == q) { s.bgHeld[t] = true; s.bgCur[t] = ring.frontData(); }
            break;
        }
    }
    /// During a fade: switch stage t over to the new kernel as soon as its current block exists.
    void tryStartStage (int t) noexcept
    {
        const int B = kStageB[t];
        Slot& s = slot[curSlot];
        if (! kStageBg[t])
        {
            if (s.inlineHave[t] || pos < B) fadePos[t + 1] = 0;
            return;
        }
        const int64_t q = pos / B - 2;
        if (q < 0) { fadePos[t + 1] = 0; return; }
        fetchBg (curSlot, t, q, false);
        if (s.bgCur[t] != nullptr) fadePos[t + 1] = 0;
    }

    // ---- audio thread: block boundaries ----------------------------------------------------
    void boundaryStart (bool inlineMode) noexcept
    {
        tryPickup (inlineMode);
        if (fading)
            for (int t = 0; t < kNumStages; ++t)
                if (fadePos[t + 1] < 0) tryStartStage (t);
    }
    void boundaryEnd (bool inlineMode) noexcept
    {
        bool needWake = false;
        for (int t = 0; t < kNumStages; ++t)
        {
            const int B = kStageB[t];
            if (cap[t] == 0 || (pos & (B - 1)) != 0) continue;
            if (! kStageBg[t])
            {
                auto& st = inl[t];
                st.core.push (st.accum.data());
                for (int j = 0; j < 2; ++j)
                    if (slot[j].k != nullptr && partsOf (slot[j].k, t) > 0)
                    {
                        st.core.compute (*slot[j].k, 0, slot[j].inlineCur[t].data());
                        slot[j].inlineHave[t] = true;
                    }
                continue;
            }
            BgStage& g = *bg[t];
            if (inlineMode && g.in.full()) { lockJobs(); runJobs (t); unlockJobs(); }
            if (! g.in.full())
            {
                g.in.writeTag() = { pos / B - 1, epoch, 0 };
                g.in.publish();
            }
            else underrunCount.fetch_add (1, std::memory_order_relaxed);   // worker far behind: block lost
            if (inlineMode) { lockJobs(); runJobs (t); unlockJobs(); }
            else needWake = true;

            const int64_t q = pos / B - 2;
            for (int j = 0; j < 2; ++j)
            {
                if (slot[j].node == nullptr || partsOf (slot[j].k, t) == 0) continue;
                if (j == curSlot && fading && fadePos[t + 1] < 0) continue;      // not switched over yet
                fetchBg (j, t, q, true);
                if (slot[j].bgCur[t] == nullptr && q >= 0) underrunCount.fetch_add (1, std::memory_order_relaxed);
            }
        }
        if (needWake) wake.release();
    }

    // ---- audio thread: rendering -----------------------------------------------------------
    static void addScaled (float* CBR2_RESTRICT dst, const float* CBR2_RESTRICT src, const float* CBR2_RESTRICT g, int mode, int c) noexcept
    {
        if (mode == 0)      for (int i = 0; i < c; ++i) dst[i] += src[i];
        else if (mode == 1) for (int i = 0; i < c; ++i) dst[i] += g[i] * src[i];
        else                for (int i = 0; i < c; ++i) dst[i] += (1.0f - g[i]) * src[i];
    }
    void render (float* const* out, int done, int c) noexcept
    {
        for (int o = 0; o < numOut; ++o) std::memset (out[o] + done, 0, sizeof (float) * (size_t) c);
        if (curSlot < 0 && oldSlot < 0) return;

        // direct FIR head for every running kernel
        for (int j = 0; j < 2; ++j)
        {
            Slot& s = slot[j];
            if (s.k == nullptr) continue;
            std::memset (s.headOut.data(), 0, sizeof (float) * (size_t) numOut * kChunk);
            for (const auto& rt : s.k->routes)
            {
                if (rt.in >= numIn || rt.out >= numOut) continue;
                float* CBR2_RESTRICT d = s.headOut.data() + (size_t) rt.out * kChunk;
                const float* x = hist.data() + (size_t) rt.in * (kHead - 1 + kChunk) + (kHead - 1);
                const float* h = rt.head.data();
                for (int tap = 0; tap < rt.headLen; ++tap)
                {
                    const float hv = h[tap];
                    const float* CBR2_RESTRICT src = x - tap;
                    for (int i = 0; i < c; ++i) d[i] += hv * src[i];
                }
            }
        }
        // sum head + stages, each with its own crossfade position
        for (int si = 0; si <= kNumStages; ++si)
        {
            const int t = si - 1;
            if (t >= 0 && cap[t] == 0) { if (fading) fadePos[si] = fadeLen; continue; }
            int newMode = 0, oldMode = -1;                      // -1 = skip
            if (fading)
            {
                const int fp = fadePos[si];
                if (fp < 0) { newMode = -1; oldMode = 0; }
                else if (fp < fadeLen)
                {
                    const float inv = 1.0f / (float) fadeLen;
                    for (int i = 0; i < c; ++i)
                    {
                        const float x = std::min (1.0f, (float) (fp + i + 1) * inv);
                        ramp[i] = x * x * (3.0f - 2.0f * x);
                    }
                    newMode = 1; oldMode = 2;
                    fadePos[si] = std::min (fadeLen, fp + c);
                }
            }
            const size_t B = t >= 0 ? (size_t) kStageB[t] : (size_t) kChunk;
            const size_t rd = t >= 0 ? (size_t) (pos & (int64_t) (B - 1)) : 0;
            for (int pass = 0; pass < 2; ++pass)
            {
                const int j = pass == 0 ? curSlot : oldSlot;
                const int mode = pass == 0 ? newMode : oldMode;
                if (j < 0 || mode < 0 || slot[j].k == nullptr) continue;
                const float* src = t < 0 ? slot[j].headOut.data()
                                 : kStageBg[t] ? slot[j].bgCur[t]
                                 : (slot[j].inlineHave[t] ? slot[j].inlineCur[t].data() : nullptr);
                if (src == nullptr) continue;
                for (int o = 0; o < numOut; ++o)
                    addScaled (out[o] + done, src + (size_t) o * B + rd, ramp, mode, c);
            }
        }
        if (fading)
        {
            bool allDone = true;
            for (int si = 0; si <= kNumStages; ++si) allDone = allDone && fadePos[si] >= fadeLen;
            if (allDone) finishFade();
        }
    }

    void process (const float* const* in, float* const* out, int n) noexcept
    {
        if (! prepared)
        {
            for (int o = 0; o < numOut; ++o) std::memset (out[o], 0, sizeof (float) * (size_t) std::max (0, n));
            return;
        }
        ScopedNoDenormals nd;
        const bool inlineMode = ! haveWorker || nonRealtime.load (std::memory_order_relaxed);
        const int histLen = kHead - 1 + kChunk;
        int done = 0;
        while (done < n)
        {
            const int r = (int) (pos & (kChunk - 1));
            if (r == 0) boundaryStart (inlineMode);
            const int c = std::min (n - done, kChunk - r);
            for (int t = 0; t < kNumStages; ++t)
            {
                if (cap[t] == 0) continue;
                const size_t B = (size_t) kStageB[t], off = (size_t) (pos & (int64_t) (B - 1));
                float* dst = kStageBg[t] ? bg[t]->in.writeData() : inl[t].accum.data();
                for (int ch = 0; ch < numIn; ++ch)
                    std::memcpy (dst + (size_t) ch * B + off, in[ch] + done, sizeof (float) * (size_t) c);
            }
            for (int ch = 0; ch < numIn; ++ch)
                std::memcpy (hist.data() + (size_t) ch * histLen + (kHead - 1), in[ch] + done, sizeof (float) * (size_t) c);
            render (out, done, c);
            for (int ch = 0; ch < numIn; ++ch)
            {
                float* h = hist.data() + (size_t) ch * histLen;
                std::memmove (h, h + c, sizeof (float) * (kHead - 1));
            }
            pos += c; done += c;
            if ((pos & (kChunk - 1)) == 0) boundaryEnd (inlineMode);
        }
    }

    void reset() noexcept
    {
        if (! prepared) return;
        if (fading) finishFade();
        pos = 0; ++epoch;
        std::fill (hist.begin(), hist.end(), 0.0f);
        for (int t = 0; t < kNumStages; ++t)
        {
            if (cap[t] > 0 && ! kStageBg[t]) inl[t].core.clear();
            for (int j = 0; j < 2; ++j)
            {
                slot[j].inlineHave[t] = false;
                if (slot[j].bgHeld[t]) { bg[t]->out[j].pop(); slot[j].bgHeld[t] = false; }
                slot[j].bgCur[t] = nullptr;
            }
        }
    }

    void prepare (int maxIrSamples)
    {
        std::lock_guard<std::mutex> lock (apiMutex);
        stopWorker();
        // keep the most recent kernel across the re-allocation
        KernelNode* keep = pending.exchange (nullptr);
        if (keep == nullptr && curSlot >= 0) { keep = slot[curSlot].node; slot[curSlot].node = nullptr; }
        for (int j = 0; j < 2; ++j) { active[j] = nullptr; delete slot[j].node; slot[j] = Slot(); }
        drainGarbage();
        curSlot = oldSlot = -1; fading = false; running = false;
        pos = 0; ++epoch;

        const int64_t maxLen = clampv<int64_t> (maxIrSamples, 1, (int64_t) (kMaxIrSeconds * kMaxSampleRate));
        hist.assign ((size_t) numIn * (kHead - 1 + kChunk), 0.0f);
        for (int t = 0; t < kNumStages; ++t)
        {
            cap[t] = partsFor (t, maxLen);
            bg[t].reset();
            inl[t] = InlineStage();
            if (cap[t] == 0) continue;
            const size_t B = (size_t) kStageB[t];
            if (kStageBg[t])
            {
                bg[t] = std::make_unique<BgStage>();
                bg[t]->core.init (t, cap[t], numIn, numOut);
                bg[t]->in.init ((size_t) numIn * B);
                for (auto& ring : bg[t]->out) ring.init ((size_t) numOut * B);
            }
            else
            {
                inl[t].core.init (t, cap[t], numIn, numOut);
                inl[t].accum.assign ((size_t) numIn * B, 0.0f);
                for (auto& s : slot) s.inlineCur[t].assign ((size_t) numOut * B, 0.0f);
            }
        }
        for (auto& s : slot) s.headOut.assign ((size_t) numOut * kChunk, 0.0f);
        prepared = true;
        if (keep != nullptr) pending.store (keep);
        startWorker();
    }
};

// =========================================================================================
Convolver::Convolver (const ConvolverSetup& s) : impl (std::make_unique<Impl> (s)) {}
Convolver::~Convolver() = default;
void Convolver::prepare (int maxIrSamples) { impl->prepare (maxIrSamples); }
void Convolver::process (const float* const* in, float* const* out, int n) noexcept { impl->process (in, out, n); }
void Convolver::reset() noexcept { impl->reset(); }
void Convolver::setNonRealtime (bool b) noexcept { impl->nonRealtime.store (b, std::memory_order_relaxed); }
bool Convolver::hasKernel() const noexcept { return impl->running.load (std::memory_order_acquire); }
int Convolver::underruns() const noexcept { return impl->underrunCount.load (std::memory_order_relaxed); }
const ConvolverSetup& Convolver::setup() const noexcept { return impl->setup; }

void Convolver::setKernel (std::shared_ptr<ConvolverKernel> k, int fadeSamples)
{
    std::lock_guard<std::mutex> lock (impl->apiMutex);
    if (k && (k->numInputs() > impl->numIn || k->numOutputs() > impl->numOut)) return;
    auto* node = new KernelNode { std::move (k), clampv (fadeSamples, 1, 1 << 22), 0 };
    delete impl->pending.exchange (node, std::memory_order_acq_rel);
    if (! impl->haveWorker) impl->drainGarbage();
}

void Convolver::collectGarbage()
{
    std::lock_guard<std::mutex> lock (impl->apiMutex);
    if (! impl->haveWorker) impl->drainGarbage();
}

bool Convolver::isBackgroundIdle() const noexcept
{
    if (! impl->haveWorker) return true;
    for (int t = 0; t < kNumStages; ++t)
    {
        const auto* g = impl->bg[t].get();
        if (g == nullptr) continue;
        if (! g->in.empty()) return false;
        for (int j = 0; j < 2; ++j)
            if (g->seenAct[j].load (std::memory_order_acquire) != (impl->slot[j].node ? impl->slot[j].act : 0u)) return false;
    }
    return true;
}

} // namespace cbr2
