// End-to-end test of the processor without a host: audio path against the built impulse response,
// session save / restore, parameter automation and a complete loopback measurement.
#include "../src/Processor.h"

static int failures = 0;
#define EXPECT(cond) do { if (! (cond)) { ++failures; std::printf ("  FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

static void pump (ReflectionProcessor& p, int blocks, int n = 256)
{
    juce::AudioBuffer<float> b (2, n); juce::MidiBuffer m;
    for (int i = 0; i < blocks; ++i) { b.clear(); p.processBlock (b, m); }
}
static bool waitBuilt (ReflectionProcessor& p)
{
    for (int i = 0; i < 3000; ++i) { pump (p, 1); const auto d = p.getDisplay(); if (! d.building && d.built != nullptr && d.built->valid()) return true; juce::Thread::sleep (5); }
    return false;
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    const double sr = 48000.0; const int n = 256;
    {
        std::printf ("audio path\n");
        ReflectionProcessor p; p.setPlayConfigDetails (2, 2, sr, n); p.prepareToPlay (sr, n);
        EXPECT (waitBuilt (p));
        pump (p, 400);                                           // let the kernel fade in completely
        const auto built = p.getDisplay().built;
        const int len = juce::jmin (built->ir.numSamples(), (int) sr);
        // once paced like a sound card (the long partitions run on a worker thread), once as an offline bounce
        for (int offline = 0; offline < 2; ++offline)
        {
            p.setNonRealtime (offline == 1);
            juce::AudioBuffer<float> b (2, n); juce::MidiBuffer m; std::vector<float> out[2];
            pump (p, 400);
            for (int pos = 0; pos < len + n; pos += n)
            {
                b.clear(); if (pos == 0) { b.setSample (0, 0, 1.0f); b.setSample (1, 0, 1.0f); }
                p.processBlock (b, m);
                if (offline == 0) juce::Thread::sleep (5);
                for (int c = 0; c < 2; ++c) out[c].insert (out[c].end(), b.getReadPointer (c), b.getReadPointer (c) + n);
            }
            double err = 0, ref = 0; int errAt = 0;
            for (int c = 0; c < 2; ++c) for (int i = 0; i < len; ++i)
            {
                double want = 0;
                if (built->numInputs == 2) want = built->ir.ch[(size_t) c][(size_t) i] + built->ir.ch[(size_t) (built->numOutputs + c)][(size_t) i];
                else want = built->ir.ch[(size_t) c][(size_t) i];
                if (std::abs (want - out[c][(size_t) i]) > err) { err = std::abs (want - out[c][(size_t) i]); errAt = i; }
                ref = std::max (ref, std::abs (want));
            }
            std::printf ("  %s: IR %d x %d, %.2f s, peak %.3f, max deviation of the plugin output %.2e at sample %d\n", offline ? "offline " : "realtime", built->numInputs, built->numOutputs, built->ir.seconds(), ref, err, errAt);
            EXPECT (ref > 1e-3); EXPECT (err < 2e-6 * std::max (1.0, ref) + 2e-6);
        }
        p.setNonRealtime (false);
        EXPECT (p.getTailLengthSeconds() > 0.1);

        std::printf ("session save and restore\n");
        juce::MemoryBlock mb; p.getStateInformation (mb);
        ReflectionProcessor q; q.setPlayConfigDetails (2, 2, sr, n); q.prepareToPlay (sr, n);
        auto changed = p.getState(); changed.space.room.size.x += 1.0; changed.mix.preDelayMs = 20; p.setState (changed);
        p.getStateInformation (mb);
        q.setStateInformation (mb.getData(), (int) mb.getSize());
        EXPECT (cbr2::projectToRecipe (q.getState()) == cbr2::projectToRecipe (p.getState()));
        const char junk[] = "this is not a session"; q.setStateInformation (junk, (int) sizeof (junk));     // must be ignored
        EXPECT (cbr2::projectToRecipe (q.getState()) == cbr2::projectToRecipe (p.getState()));
        EXPECT (waitBuilt (q));

        std::printf ("undo, redo, A/B\n");
        const auto before = cbr2::projectToRecipe (p.getState());
        auto s2 = p.getState(); s2.space.room.furnishing = 0.1; p.setState (s2);
        EXPECT (p.canUndo()); p.undo(); EXPECT (cbr2::projectToRecipe (p.getState()) == before);
        EXPECT (p.canRedo()); p.redo(); EXPECT (std::abs (p.getState().space.room.furnishing - 0.1) < 1e-9);
        p.copyToOtherSlot(); auto s3 = p.getState(); s3.space.room.furnishing = 0.9; p.setState (s3); p.switchAB();
        EXPECT (std::abs (p.getState().space.room.furnishing - 0.1) < 1e-9);

        std::printf ("automation\n");
        if (auto* par = p.params.getParameter ("predelay")) { par->setValueNotifyingHost (par->convertTo0to1 (80.0f)); }
        for (int i = 0; i < 200 && std::abs (p.getState().mix.preDelayMs - 80.0) > 0.5; ++i) { pump (p, 1); juce::Thread::sleep (5); }
        EXPECT (std::abs (p.getState().mix.preDelayMs - 80.0) < 0.5);
        EXPECT (waitBuilt (p));
    }
    {
        std::printf ("loopback measurement\n");
        ReflectionProcessor p; p.setPlayConfigDetails (2, 2, sr, n); p.prepareToPlay (sr, n);
        ReflectionProcessor::CaptureSettings cs; cs.sweep.seconds = 1.5; cs.sweep.tailSeconds = 0.5; cs.repeats = 2;
        EXPECT (p.startCapture (cs));
        // the "room": 300 samples of delay, gain 0.5, plus an echo 1000 samples later at 0.1
        std::vector<float> line (4096, 0.0f); size_t w = 0;
        juce::AudioBuffer<float> b (2, n); juce::MidiBuffer m; int guard = 0;
        while (p.captureState() == ReflectionProcessor::CaptureState::Running && ++guard < 20000)
        {
            for (int i = 0; i < n; ++i) { const float v = 0.5f * line[(w + line.size() - 300 + (size_t) i) % line.size()] + 0.1f * line[(w + line.size() - 1300 + (size_t) i) % line.size()]; b.setSample (0, i, v); b.setSample (1, i, v); }
            p.processBlock (b, m);
            for (int i = 0; i < n; ++i) line[(w + (size_t) i) % line.size()] = b.getSample (0, i);
            w = (w + (size_t) n) % line.size();
        }
        for (int i = 0; i < 2000 && p.captureState() == ReflectionProcessor::CaptureState::Processing; ++i) juce::Thread::sleep (5);
        EXPECT (p.captureState() == ReflectionProcessor::CaptureState::Done);
        const auto r = p.captureResult();
        EXPECT (r != nullptr && r->ir.numSamples() > 2000);
        if (r != nullptr && r->ir.numSamples() > 2000)
        {
            const auto& ir = r->ir.ch[0]; int pk = 0; for (int i = 0; i < (int) ir.size(); ++i) if (std::abs (ir[(size_t) i]) > std::abs (ir[(size_t) pk])) pk = i;
            float echo = 0; for (int i = pk + 990; i < pk + 1010 && i < (int) ir.size(); ++i) echo = std::max (echo, std::abs (ir[(size_t) i]));
            std::printf ("  direct at sample %d (level %.3f, expected 0.5), echo %.3f (expected 0.1), latency %d, THD %.3f %%, peak/noise %.1f dB, %d raw takes\n",
                         pk, ir[(size_t) pk], echo, r->latencySamples, r->thdPercent, r->peakToNoiseDb, (int) r->rawTakes.size());
            // a 20 Hz - 20 kHz sweep at 48 kHz gives a band-limited impulse: its peak is 0.5 x the measured share of the band
            EXPECT (ir[(size_t) pk] > 0.39f && ir[(size_t) pk] < 0.47f); EXPECT (std::abs (echo / ir[(size_t) pk] - 0.2f) < 0.02f);
            EXPECT (pk < 200); EXPECT (r->rawTakes.size() == 2); EXPECT (! r->clipped);
        }
    }
    std::printf (failures == 0 ? "plugin test passed\n" : "plugin test: %d failure(s)\n", failures);
    return failures;
}
