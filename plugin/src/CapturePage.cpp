#include "CapturePage.h"
#include "cbr2/filters.h"

using namespace cbr2;

namespace {
juce::String toJ (const std::string& s) { return juce::String::fromUTF8 (s.c_str(), (int) s.size()); }
constexpr float kMeterFloorDb = -60.0f;
constexpr int kPlotPoints = 480;
constexpr double kPlotFloorDb = -100.0;

/// Everything derived from one measurement; computed once per result on a worker thread.
struct Analysis
{
    std::shared_ptr<const ReflectionProcessor::CaptureResult> source;
    AudioBuffer ir;                             // with the microphone calibration applied (if any)
    bool calibrated = false;
    IrMetrics metrics;
    double noiseDbRePeak = -200, peakDb = -200;
    std::vector<std::vector<float>> envelopeDb; // [channel][kPlotPoints], dB re the peak
    std::vector<float> decayDb;                 // Schroeder curve of the first channel, dB
};

std::shared_ptr<const Analysis> analyse (std::shared_ptr<const ReflectionProcessor::CaptureResult> src, const CalibrationCurve& cal)
{
    auto a = std::make_shared<Analysis>();
    a->source = src; a->ir = src->ir;
    if (cal.valid()) { applyCalibration (a->ir, cal); a->calibrated = true; }
    for (auto& c : a->ir.ch) for (auto& v : c) if (! std::isfinite (v)) v = 0.0f;
    const int n = a->ir.numSamples(); const double sr = a->ir.sampleRate;
    if (n < 16 || sr <= 0) return a;
    a->metrics = analyseIr (a->ir, -1);
    const double peak = juce::jmax (1.0e-12, (double) a->ir.peak());
    a->peakDb = gainToDb (peak);
    for (auto& c : a->ir.ch)
    {
        std::vector<float> env ((size_t) kPlotPoints, (float) kPlotFloorDb);
        for (int p = 0; p < kPlotPoints; ++p)
        {
            const int i0 = (int) ((juce::int64) p * n / kPlotPoints), i1 = juce::jmax (i0 + 1, (int) ((juce::int64) (p + 1) * n / kPlotPoints));
            float m = 0; for (int i = i0; i < i1 && i < n; ++i) m = juce::jmax (m, std::abs (c[(size_t) i]));
            env[(size_t) p] = (float) juce::jmax (kPlotFloorDb, gainToDb (m / peak));
        }
        a->envelopeDb.push_back (std::move (env));
    }
    double noiseDb = -300, slope = 0;
    const int trunc = juce::jlimit (0, n, lundebyTruncation (a->ir.ch[0].data(), n, sr, &noiseDb, &slope));
    a->noiseDbRePeak = src->noiseFloorDb > -199.0 ? src->noiseFloorDb : (noiseDb > -250.0 ? noiseDb - a->peakDb : -200.0);
    if (trunc > 16)
    {
        const auto edc = schroederDb (a->ir.ch[0].data(), n, sr, trunc, true);
        a->decayDb.assign ((size_t) kPlotPoints, std::numeric_limits<float>::quiet_NaN());
        for (int p = 0; p < kPlotPoints; ++p)
        {
            const size_t i = (size_t) ((juce::int64) p * n / kPlotPoints);
            if (i < edc.size() && std::isfinite (edc[i])) a->decayDb[(size_t) p] = (float) edc[i];
        }
    }
    return a;
}

juce::String timeStamp() { return juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S"); }
juce::String seconds (double v) { return v > 0 ? juce::String (v, v < 10 ? 2 : 1) : juce::String ("-"); }
juce::String signedDb (double v) { return (v > 0 ? "+" : "") + juce::String (v, 1); }
}

juce::File CapturePage::captureFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("CB Reflection 2").getChildFile ("Captures");
}

// =============================================================================================
struct CapturePage::Impl final : private juce::Timer
{
    using State = ReflectionProcessor::CaptureState;
    using Result = ReflectionProcessor::CaptureResult;

    Impl (CapturePage& pg, ReflectionProcessor& p) : page (pg), proc (p)
    {
        const SweepSpec def;
        length.setValue (def.seconds); length.setDefault (def.seconds); length.setSkewMid (8.0);
        startHz.setValue (def.startHz); startHz.setDefault (def.startHz); startHz.setSkewMid (60.0);
        endHz.setValue (def.endHz); endHz.setDefault (def.endHz);
        endHz.setFormatter ([] (double v) { return juce::String (v / 1000.0, 1) + " kHz"; });
        level.setValue (def.levelDb); level.setDefault (def.levelDb);
        tail.setValue (def.tailSeconds); tail.setDefault (def.tailSeconds); tail.setSkewMid (5.0);
        repeats.setValue (1); repeats.setDefault (1);
        repeats.setFormatter ([] (double v) { return v < 1.5 ? juce::String ("1 take") : juce::String ((int) v) + " takes"; });
        length.slider.setTooltip ("Sweep duration. Longer sweeps reject more noise.");
        startHz.slider.setTooltip ("Start frequency of the sweep. Raise it to protect small loudspeakers.");
        endHz.slider.setTooltip ("End frequency of the sweep (limited to the Nyquist frequency).");
        level.slider.setTooltip ("Peak level of the sweep at the plugin output.");
        tail.slider.setTooltip ("Silence recorded after each sweep = length of the impulse response. Must be longer than the reverberation.");
        repeats.slider.setTooltip ("Number of sweeps that are averaged (each doubling lowers the noise by 3 dB).");
        for (auto* k : knobs()) { page.addAndMakeVisible (*k); k->onChange = [this] (double) { settingsChanged(); }; }

        trueStereo.setButtonText ("True stereo: sweep left, then right");
        trueStereo.setTooltip ("Measures both loudspeakers one after the other. The result has one channel per loudspeaker / microphone pair.");
        stereoInput.setButtonText ("Stereo microphone (2 inputs)");
        stereoInput.setTooltip ("Record both plugin inputs instead of the first one only.");
        for (auto* t : { &trueStereo, &stereoInput }) { page.addAndMakeVisible (*t); t->onClick = [this] { settingsChanged(); }; }

        calibrate.setButtonText ("Calibrate"); calibrate.setTooltip ("Connect the output directly to the input with a cable, then measure the round-trip latency.");
        calibrate.onClick = [this] { startMeasurement (true); };
        resetLatency.setButtonText ("Reset"); resetLatency.setTooltip ("Forget the latency calibration (the arrival of the direct sound is then used as time zero).");
        resetLatency.onClick = [this] { proc.captureLatencySamples = 0; page.refresh(); };
        micCal.setButtonText ("Load"); micCal.setTooltip ("Microphone calibration file (frequency / dB text file, e.g. miniDSP UMIK, Dayton, REW).");
        micCal.onClick = [this] { calibrationMenu(); };
        start.setColour (juce::TextButton::buttonColourId, theme::accent); start.setColour (juce::TextButton::textColourOffId, juce::Colours::black);
        start.onClick = [this] { if (proc.captureState() == State::Running) proc.cancelCapture(); else startMeasurement (false); };
        useIr.setButtonText ("Use as impulse response"); useIr.setTooltip ("Load the measurement (with microphone calibration, if any) as the plugin's impulse response.");
        useIr.onClick = [this] { useResult(); };
        exportIr.setButtonText ("Export IR (WAV)"); exportIr.onClick = [this] { exportFiles (0); };
        exportRaw.setButtonText ("Export raw takes"); exportRaw.onClick = [this] { exportFiles (1); };
        exportCsv.setButtonText ("Export metrics CSV"); exportCsv.onClick = [this] { exportFiles (2); };
        for (auto* b : { &calibrate, &resetLatency, &micCal, &start, &useIr, &exportIr, &exportRaw, &exportCsv }) page.addAndMakeVisible (*b);
        settingsChanged();
    }
    ~Impl() override { stopTimer(); ++generation; pool.removeAllJobs (true, 30000); }

    std::array<Knob*, 6> knobs() { return { &length, &startHz, &endHz, &level, &tail, &repeats }; }

    // ---- settings -------------------------------------------------------------------------
    ReflectionProcessor::CaptureSettings settings() const
    {
        ReflectionProcessor::CaptureSettings s;
        const double sr = proc.currentSampleRate();
        s.sweep.sampleRate = sr;
        s.sweep.seconds = length.value(); s.sweep.startHz = startHz.value();
        s.sweep.endHz = juce::jmax (s.sweep.startHz * 2.0, juce::jmin (endHz.value(), sr * 0.48));
        s.sweep.levelDb = level.value(); s.sweep.tailSeconds = tail.value();
        s.repeats = juce::roundToInt (repeats.value()); s.trueStereo = trueStereo.getToggleState();
        s.inputChannels = stereoInput.getToggleState() ? 2 : 1;
        return s;
    }
    void settingsChanged()
    {
        const auto s = settings();
        const int sweeps = s.repeats * (s.trueStereo ? 2 : 1);
        totalText = juce::String (sweeps) + (sweeps == 1 ? " sweep" : " sweeps") + ", " + juce::String (sweeps * (s.sweep.seconds + s.sweep.tailSeconds), 1) + " s in total";
        if (s.sweep.endHz < endHz.value() - 1.0) totalText << " (end limited to " << juce::String (s.sweep.endHz / 1000.0, 1) << " kHz)";
        page.repaint (setupArea);
    }

    void startMeasurement (bool loopback)
    {
        auto s = settings();
        if (loopback) { s.loopbackCalibration = true; s.repeats = 1; s.trueStereo = false; s.inputChannels = 1; }
        if (proc.getTotalNumOutputChannels() < 2) s.trueStereo = false;
        if (! proc.startCapture (s))
        {
            theme::showMessage (&page, "Cannot start", "The audio engine is not running, or the measurement would be longer than 10 minutes. "
                                                         "Start playback / enable the audio device and try again.");
            return;
        }
        active = s; inClipHold = 0; runPeak = 0.0f;
        page.refresh();
    }

    // ---- microphone calibration -----------------------------------------------------------
    juce::Array<juce::File> calibrationFiles() const
    {
        auto files = captureFolder().getParentDirectory().getChildFile ("Calibration").findChildFiles (juce::File::findFiles, false, "*.txt;*.cal;*.frd;*.csv");
        files.sort(); if (files.size() > 40) files.removeRange (40, files.size() - 40);
        return files;
    }
    void calibrationMenu()
    {
        juce::PopupMenu m;
        m.addItem (1, "Browse for a file...");
        m.addItem (2, "Enter a file path...");
        const auto files = calibrationFiles();
        if (! files.isEmpty()) { m.addSeparator(); m.addSectionHeader ("Calibration folder"); for (int i = 0; i < files.size(); ++i) m.addItem (100 + i, files[i].getFileName()); }
        m.addSeparator();
        m.addItem (3, "Remove calibration", calibration.valid());
        theme::showMenu (m, &micCal, [this, files] (int r)
        {
            if (r == 1) browseCalibration();
            else if (r == 2)
                theme::promptText (&page, "Path of the microphone calibration file", lastCalPath, [this] (juce::String path)
                {
                    lastCalPath = path.trim().unquoted();
                    if (lastCalPath.isEmpty()) return;
                    if (! juce::File::isAbsolutePath (lastCalPath)) { theme::showMessage (&page, "Microphone calibration", "Please enter the complete path of the file."); return; }
                    loadCalibration (juce::URL (juce::File (lastCalPath)), juce::File (lastCalPath).getFileName());
                });
            else if (r == 3) { calibration = {}; calName.clear(); calibrationChanged(); }
            else if (r >= 100 && r - 100 < files.size()) loadCalibration (juce::URL (files[r - 100]), files[r - 100].getFileName());
        });
    }
    void browseCalibration()
    {
        auto folder = captureFolder().getParentDirectory().getChildFile ("Calibration");
        if (! folder.isDirectory()) folder = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
        chooser = std::make_unique<juce::FileChooser> ("Microphone calibration file", folder, "*.txt;*.cal;*.frd;*.csv", true, false,
                                                       page.findParentComponentOfClass<juce::AudioProcessorEditor>());
        juce::Component::SafePointer<CapturePage> safe (&page);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe] (const juce::FileChooser& fc)
        {
            if (safe == nullptr) return;
            const auto url = fc.getURLResult();
            if (! url.isEmpty()) safe->impl->loadCalibration (url, url.isLocalFile() ? url.getLocalFile().getFileName() : url.getFileName());
        });
    }
    void loadCalibration (const juce::URL& url, const juce::String& name)
    {   // untrusted text file, at most 4 MB (the URL keeps sandboxed documents readable on iOS)
        juce::MemoryBlock mb;
        if (url.isLocalFile() && url.getLocalFile().getSize() > (4 << 20)) { theme::showMessage (&page, "Microphone calibration", "The file is too large."); return; }
        if (auto in = url.createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress))) in->readIntoMemoryBlock (mb, 4 << 20);
        const auto curve = mb.getSize() > 0 ? parseCalibration (std::string ((const char*) mb.getData(), mb.getSize())) : CalibrationCurve();
        if (! curve.valid())
        {
            theme::showMessage (&page, "Microphone calibration", mb.getSize() == 0 ? "Cannot read \"" + name + "\"."
                                : "\"" + name + "\" does not contain a frequency response (expected lines with frequency in Hz and level in dB).");
            return;
        }
        calibration = curve; calName = name; calibrationChanged();
    }
    void calibrationChanged() { if (measurement != nullptr) launchAnalysis(); page.refresh(); }

    // ---- result ---------------------------------------------------------------------------
    void launchAnalysis()
    {
        analysis.reset();
        const int gen = ++generation;
        juce::Component::SafePointer<CapturePage> safe (&page);
        pool.addJob ([this, safe, gen, src = measurement, cal = calibration]
        {
            if (gen != generation.load()) return;
            auto a = analyse (src, cal);
            juce::MessageManager::callAsync ([safe, a, gen]
            {
                if (safe == nullptr || gen != safe->impl->generation.load()) return;
                safe->impl->analysis = a; safe->refresh();
            });
        });
    }
    const AudioBuffer* resultIr() const { return analysis != nullptr ? &analysis->ir : (measurement != nullptr ? &measurement->ir : nullptr); }
    bool calibratedResult() const { return analysis != nullptr && analysis->calibrated; }

    void useResult()
    {
        if (const auto* ir = resultIr(); ir != nullptr && ir->numSamples() > 0)
            proc.setFileIr (*ir, measurementName + (calibratedResult() ? " (calibrated)" : ""));
    }
    void exportFiles (int kind)
    {
        if (measurement == nullptr) return;
        static const char* const titles[] { "Export impulse response - file name", "Export raw takes - file name", "Export metrics - file name" };
        theme::promptText (&page, titles[kind], measurementName, [this, kind] (juce::String entered)
        {
            const auto name = juce::File::createLegalFileName (entered.trim()).substring (0, 80);
            if (name.isEmpty()) { theme::showMessage (&page, "Export", "Please enter a file name."); return; }
            if (measurement == nullptr) return;
            const auto dir = captureFolder();
            if (! dir.createDirectory()) { theme::showMessage (&page, "Export", "Cannot create the folder\n" + dir.getFullPathName()); return; }
            juce::StringArray written; bool ok = true;
            auto writeWav = [&] (const AudioBuffer& buf, const juce::String& fileName)
            {
                const auto bytes = encodeWav (buf);
                const auto f = dir.getChildFile (fileName).getNonexistentSibling();
                if (bytes.empty() || ! f.replaceWithData (bytes.data(), bytes.size())) ok = false; else written.add (f.getFileName());
            };
            if (kind == 0) { if (const auto* ir = resultIr()) writeWav (*ir, name + ".wav"); else ok = false; }
            else if (kind == 1)
            {
                const auto& takes = measurement->rawTakes;
                for (size_t i = 0; i < takes.size(); ++i) writeWav (takes[i], name + " raw " + juce::String ((int) i + 1) + ".wav");
                if (takes.empty()) ok = false;
            }
            else
            {
                const auto f = dir.getChildFile (name + ".csv").getNonexistentSibling();
                if (analysis == nullptr || ! f.replaceWithText (toJ (metricsToCsv (analysis->metrics)))) ok = false; else written.add (f.getFileName());
            }
            if (ok) theme::showMessage (&page, "Exported", written.joinIntoString (", ") + "\n\nFolder: " + dir.getFullPathName());
            else theme::showMessage (&page, "Export", "Cannot write into\n" + dir.getFullPathName());
        });
    }

    // ---- state ----------------------------------------------------------------------------
    void refresh()
    {
        const auto st = proc.captureState();
        const auto r = proc.captureResult();
        if (r != lastSeen)
        {
            lastSeen = r;
            if (r != nullptr && r->ir.numSamples() > 0)
            {
                measurement = r; measurementName = "Measurement " + timeStamp();
                launchAnalysis();
            }
        }
        const bool busy = st == State::Running || st == State::Processing || st == State::NoiseCheck;
        start.setButtonText (st == State::Running || st == State::NoiseCheck ? "Cancel" : (st == State::Processing ? "Calculating" : "Start measurement"));
        start.setEnabled (st != State::Processing);
        start.setColour (juce::TextButton::buttonColourId, st == State::Running || st == State::NoiseCheck ? theme::panelHi : theme::accent);
        start.setColour (juce::TextButton::textColourOffId, st == State::Running || st == State::NoiseCheck ? theme::text : juce::Colours::black);
        for (auto* k : knobs()) k->setEnabled (! busy);
        trueStereo.setEnabled (! busy && proc.getTotalNumOutputChannels() >= 2);
        stereoInput.setEnabled (! busy && proc.getTotalNumInputChannels() >= 2);
        calibrate.setEnabled (! busy); resetLatency.setEnabled (! busy && proc.captureLatencySamples.load() > 0);
        micCal.setEnabled (! busy);
        micCal.setButtonText (calibration.valid() ? "Change" : "Load");
        const bool have = measurement != nullptr;
        useIr.setEnabled (have && ! busy); exportIr.setEnabled (have); exportRaw.setEnabled (have && ! measurement->rawTakes.empty());
        exportCsv.setEnabled (have && analysis != nullptr);
        useIr.setButtonText (calibration.valid() ? "Use calibrated IR" : "Use as impulse response");

        // state line
        stateColour = theme::dim; stateDetail.clear();
        switch (st)
        {
            case State::Idle:       stateTitle = "Ready"; stateDetail = "Check the levels, keep the room quiet, then start."; break;
            case State::NoiseCheck: stateTitle = "Checking the noise floor"; stateDetail = "Please keep quiet."; break;
            case State::Running:    stateTitle = active.loopbackCalibration ? "Measuring the latency" : "Measuring"; break;
            case State::Processing: stateTitle = "Calculating the impulse response"; break;
            case State::Done:
                if (r != nullptr && r->ir.numSamples() == 0)
                {   // loopback calibration
                    const bool found = r->latencySamples > 0;
                    stateTitle = found ? "Latency calibrated" : "Latency not measurable";
                    stateDetail = found ? "The round-trip latency is removed from the following measurements."
                                        : "No sweep arrived at the input. Check the cable between output and input.";
                    stateColour = found ? theme::good : theme::warn;
                }
                else
                {
                    const bool bad = r != nullptr && (r->clipped || r->tooQuiet);
                    stateTitle = bad ? "Done - check the warning" : "Done";
                    stateDetail = "The measurement is loaded as the impulse response.";
                    stateColour = bad ? theme::warn : theme::good;
                }
                break;
            case State::Failed:     stateTitle = "Failed"; stateDetail = r != nullptr ? r->message.retainCharacters (" abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:;-()%/") : juce::String(); stateColour = theme::warn; break;
        }
        page.repaint();
    }

    void setPolling (bool on)
    {
        if (on && ! isTimerRunning()) { proc.inputPeak.exchange (0.0f); inLevel = outLevel = inHold = outHold = 0.0f; startTimerHz (30); }
        else if (! on) stopTimer();
    }
    void timerCallback() override
    {
        const auto st = proc.captureState();
        const float in = proc.inputPeak.exchange (0.0f);
        // The editor's own output meter consumes outputPeak, so it is only read here; while the sweep
        // plays the processor does not update it and the nominal sweep level is shown instead.
        const float out = st == State::Running ? (float) dbToGain (active.sweep.levelDb) : proc.outputPeak.load();
        inLevel = juce::jmax (in, inLevel * 0.86f); outLevel = juce::jmax (out, outLevel * 0.86f);
        inHold = juce::jmax (in, inHold * 0.985f); outHold = juce::jmax (out, outHold * 0.985f);
        if (! std::isfinite (in) || in >= 0.999f) inClipHold = 75; else if (inClipHold > 0) --inClipHold;
        if (st == State::Running) runPeak = juce::jmax (runPeak, in);
        page.repaint (levelArea);
    }

    // ---- layout ---------------------------------------------------------------------------
    void resized()
    {
        auto r = page.getLocalBounds();
        const int gap = 8, w = r.getWidth(), h = r.getHeight();
        setupArea = r.removeFromLeft (juce::jlimit (250, 380, juce::roundToInt (w * 0.295f))); r.removeFromLeft (gap);
        levelArea = r.removeFromLeft (juce::jlimit (210, 320, juce::roundToInt (w * 0.235f))); r.removeFromLeft (gap);
        resultArea = r;
        const int btnH = juce::jlimit (36, 44, h / 13);

        {   // setup
            auto a = setupArea.reduced (12, 8); a.removeFromTop (24);
            const int knobH = juce::jlimit (70, 96, (h - 300) / 2 + 8);
            auto ks = knobs();
            for (int row = 0; row < 2; ++row)
            {
                auto line = a.removeFromTop (knobH); const int kw = line.getWidth() / 3;
                for (int c = 0; c < 3; ++c) ks[(size_t) (row * 3 + c)]->setBounds (line.removeFromLeft (kw).reduced (3, 2));
                a.removeFromTop (4);
            }
            totalRect = a.removeFromTop (20); a.removeFromTop (4);
            trueStereo.setBounds (a.removeFromTop (36)); stereoInput.setBounds (a.removeFromTop (36));
            const int rest = juce::jmax (0, a.getHeight() - 2 * (btnH + 22));
            a.removeFromTop (rest / 3);
            latencyCaption = a.removeFromTop (20);
            auto row = a.removeFromTop (btnH);
            resetLatency.setBounds (row.removeFromRight (70)); row.removeFromRight (6); calibrate.setBounds (row.removeFromRight (96)); row.removeFromRight (8);
            latencyRect = row;
            a.removeFromTop (rest / 3);
            micCaption = a.removeFromTop (20);
            row = a.removeFromTop (btnH);
            micCal.setBounds (row.removeFromRight (96)); row.removeFromRight (8);
            micRect = row;
        }
        {   // level check + transport
            auto a = levelArea.reduced (12, 8); a.removeFromTop (24);
            for (auto* m : { &inMeter, &outMeter })
            {
                m->caption = a.removeFromTop (18); a.removeFromTop (2);
                m->bar = a.removeFromTop (16); a.removeFromTop (2);
                m->hint = a.removeFromTop (18); a.removeFromTop (6);
            }
            a.removeFromTop (4);
            start.setBounds (a.removeFromTop (juce::jlimit (44, 60, h / 9))); a.removeFromTop (10);
            progressRect = a.removeFromTop (10); a.removeFromTop (8);
            stateRect = a.removeFromTop (22);
            detailRect = a.removeFromTop (50); a.removeFromTop (6);
            hintRect = a;
        }
        {   // result
            auto a = resultArea.reduced (12, 8); a.removeFromTop (24);
            auto buttons = a.removeFromBottom (btnH); a.removeFromBottom (8);
            const int bw = (buttons.getWidth() - 18) / 4;
            useIr.setBounds (buttons.removeFromLeft (buttons.getWidth() - 3 * (bw - 14) - 18)); buttons.removeFromLeft (6);
            exportIr.setBounds (buttons.removeFromLeft (bw - 14)); buttons.removeFromLeft (6);
            exportRaw.setBounds (buttons.removeFromLeft (bw - 14)); buttons.removeFromLeft (6);
            exportCsv.setBounds (buttons);
            const int rowH = juce::jlimit (15, 19, h / 30);
            tableRect = a.removeFromBottom (rowH * 8 + 2); a.removeFromBottom (6);
            messageRect = a.removeFromBottom (30); a.removeFromBottom (2);
            readoutRect = a.removeFromBottom (40); a.removeFromBottom (6);
            plotRect = a;
        }
    }

    // ---- painting -------------------------------------------------------------------------
    struct Meter { juce::Rectangle<int> caption, bar, hint; };

    static float meterPos (float gain) { return juce::jlimit (0.0f, 1.0f, ((float) gainToDb (gain) - kMeterFloorDb) / -kMeterFloorDb); }
    void paintMeter (juce::Graphics& g, const Meter& m, const juce::String& name, float lv, float hold, bool clip, const juce::String& hint, juce::Colour hintColour) const
    {
        g.setColour (theme::dim); g.setFont (theme::heading (13.0f)); g.drawText (name, m.caption, juce::Justification::centredLeft);
        g.setColour (theme::text); g.setFont (theme::mono (12.0f));
        g.drawText (hold > 1.0e-3f ? juce::String (gainToDb (hold), 1) + " dBFS" : juce::String ("silent"), m.caption, juce::Justification::centredRight);
        const auto b = m.bar.toFloat();
        g.setColour (theme::bg); g.fillRoundedRectangle (b, 3.0f);
        const float p = meterPos (lv);
        if (p > 0.0f)
        {
            g.setColour (clip ? theme::warn : (gainToDb (lv) > -3.0 ? theme::accent : theme::good));
            g.fillRoundedRectangle (b.withWidth (juce::jmax (4.0f, p * b.getWidth())), 3.0f);
        }
        g.setColour (theme::panel.withAlpha (0.8f));
        for (float db : { -40.0f, -20.0f, -6.0f }) g.fillRect (b.getX() + b.getWidth() * (db - kMeterFloorDb) / -kMeterFloorDb, b.getY(), 1.0f, b.getHeight());
        if (hold > 1.0e-3f) { g.setColour (theme::text); g.fillRect (b.getX() + juce::jlimit (0.0f, b.getWidth() - 2.0f, meterPos (hold) * b.getWidth()), b.getY(), 2.0f, b.getHeight()); }
        g.setColour (hintColour); g.setFont (theme::body (12.0f)); g.drawFittedText (hint, m.hint, juce::Justification::centredLeft, 1);
    }

    void paintSetup (juce::Graphics& g) const
    {
        theme::panelBackground (g, setupArea, "Sweep setup");
        g.setFont (theme::body (12.0f)); g.setColour (theme::dim); g.drawFittedText (totalText, totalRect, juce::Justification::centred, 1);
        g.setFont (theme::heading (13.0f));
        g.drawText ("LOOPBACK LATENCY", latencyCaption, juce::Justification::centredLeft);
        g.drawText ("MICROPHONE CALIBRATION", micCaption, juce::Justification::centredLeft);
        const int lat = proc.captureLatencySamples.load();
        g.setFont (theme::mono (12.0f));
        g.setColour (lat > 0 ? theme::text : theme::dim);
        g.drawFittedText (lat > 0 ? juce::String (lat) + " samples\n" + juce::String (1000.0 * lat / juce::jmax (1.0, proc.currentSampleRate()), 2) + " ms"
                                  : juce::String ("not calibrated\n(direct sound = 0)"), latencyRect, juce::Justification::centredLeft, 2);
        g.setColour (calibration.valid() ? theme::text : theme::dim);
        g.drawFittedText (calibration.valid() ? calName + "\n" + juce::String ((int) calibration.hz.size()) + " points, "
                                                 + juce::String (calibration.hz.front(), 0) + " Hz - " + juce::String (calibration.hz.back() / 1000.0, 1) + " kHz"
                                              : juce::String ("none\n(flat response)"), micRect, juce::Justification::centredLeft, 2);
    }

    void paintLevels (juce::Graphics& g) const
    {
        theme::panelBackground (g, levelArea, "Level check");
        const auto st = proc.captureState();
        const bool running = st == State::Running;
        const double inDb = gainToDb (inHold);
        juce::String inHint; juce::Colour inCol = theme::dim;
        if (inClipHold > 0) { inHint = "Clipping - lower the input gain"; inCol = theme::warn; }
        else if (running && gainToDb (runPeak) < -40.0 && proc.captureProgress() > 0.05) { inHint = "Too quiet - raise gain or level"; inCol = theme::accent; }
        else if (running) { inHint = "Recording"; inCol = theme::good; }
        else if (inDb > -45.0) { inHint = "Noisy - wait for silence"; inCol = theme::accent; }
        else inHint = "Quiet room, ready";
        paintMeter (g, inMeter, "INPUT (MICROPHONE)", inLevel, inHold, inClipHold > 0, inHint, inCol);
        const bool outClip = outHold > 1.0f;
        paintMeter (g, outMeter, "OUTPUT (LOUDSPEAKER)", outLevel, outHold, outClip,
                    outClip ? juce::String ("Output above 0 dBFS") : (running ? "Sweep playing" : "Sweep will peak at " + juce::String (level.value(), 1) + " dBFS"),
                    outClip ? theme::warn : (running ? theme::good : theme::dim));

        // progress
        const auto pb = progressRect.toFloat();
        g.setColour (theme::bg); g.fillRoundedRectangle (pb, 4.0f);
        const bool busy = running || st == State::Processing;
        const double prog = busy ? (running ? proc.captureProgress() : 1.0) : (st == State::Done ? 1.0 : 0.0);
        if (prog > 0.0) { g.setColour (st == State::Done ? theme::good.withAlpha (0.55f) : theme::accent); g.fillRoundedRectangle (pb.withWidth (juce::jmax (8.0f, (float) prog * pb.getWidth())), 4.0f); }

        auto title = stateTitle; auto detail = stateDetail;
        if (running)
        {
            const int sweeps = active.repeats * (active.trueStereo ? 2 : 1);
            const double take = active.sweep.seconds + active.sweep.tailSeconds, total = take * sweeps, done = prog * total;
            const int idx = juce::jlimit (0, sweeps - 1, (int) (done / juce::jmax (0.01, take)));
            detail = "Sweep " + juce::String (idx + 1) + " of " + juce::String (sweeps);
            if (active.trueStereo) detail << ((idx & 1) ? ", right speaker" : ", left speaker");
            detail << (done - idx * take > active.sweep.seconds ? " (decay)" : "") << "\n" << juce::String (juce::jmax (0.0, total - done), 1) << " s remaining";
        }
        g.setColour (running ? theme::accent : (stateColour == theme::dim ? theme::text : stateColour));
        g.setFont (theme::heading (17.0f)); g.drawFittedText (title.toUpperCase(), stateRect, juce::Justification::centredLeft, 1);
        g.setColour (theme::dim); g.setFont (theme::body (12.0f)); g.drawFittedText (detail, detailRect, juce::Justification::topLeft, 3);

        if (hintRect.getHeight() >= 40)
        {
            auto hr = hintRect;
            g.setColour (theme::line); g.fillRect (hr.removeFromTop (1)); hr.removeFromTop (6);
            g.setColour (theme::dim); g.setFont (theme::heading (13.0f)); g.drawText ("WIRING", hr.removeFromTop (18), juce::Justification::centredLeft);
            g.setFont (theme::body (12.5f));
            g.drawFittedText ("Plugin output to the loudspeaker, measurement microphone to the plugin input. "
                              "In a DAW: put the plugin on an audio track that receives the microphone, with input monitoring on. "
                              "The standalone app uses the audio device of its settings. "
                              "The reverb is muted while the sweep plays.", hr, juce::Justification::topLeft, juce::jmax (1, hr.getHeight() / 16), 1.0f);
        }
    }

    void paintPlot (juce::Graphics& g, const Analysis& a) const
    {
        auto outer = plotRect;
        g.setColour (theme::bg); g.fillRoundedRectangle (outer.toFloat(), 4.0f);
        auto pr = outer.reduced (6, 4); pr.removeFromLeft (30); pr.removeFromBottom (16); pr.removeFromTop (4);
        const auto p = pr.toFloat();
        const double secs = juce::jmax (0.01, a.ir.seconds());
        auto yOf = [&] (double db) { return p.getY() + (float) (juce::jlimit (kPlotFloorDb, 0.0, db) / kPlotFloorDb) * p.getHeight(); };
        g.setFont (theme::mono (10.5f));
        for (int db = 0; db >= (int) kPlotFloorDb; db -= 20)
        {
            const float y = yOf (db);
            g.setColour (theme::line.withAlpha (db == 0 ? 0.9f : 0.5f)); g.fillRect (p.getX(), y, p.getWidth(), 1.0f);
            g.setColour (theme::dim); g.drawText (juce::String (db), juce::Rectangle<float> (p.getX() - 34.0f, y - 7.0f, 30.0f, 14.0f), juce::Justification::centredRight);
        }
        double step = 0.05; for (double s : { 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0 }) { step = s; if (secs / s <= 8.0) break; }
        for (double t = 0; t <= secs + 1.0e-6; t += step)
        {
            const float x = p.getX() + (float) (t / secs) * p.getWidth();
            g.setColour (theme::line.withAlpha (0.5f)); g.fillRect (x, p.getY(), 1.0f, p.getHeight());
            g.setColour (theme::dim);
            g.drawText (juce::String (t, step < 0.1 ? 2 : (step < 1.0 ? 1 : 0)) + (t == 0 ? " s" : ""), juce::Rectangle<float> (x - 24.0f, p.getBottom() + 2.0f, 48.0f, 13.0f), juce::Justification::centred);
        }
        g.saveState(); g.reduceClipRegion (pr.expanded (1));
        const juce::Colour colours[] { theme::accent, theme::accent2, theme::good, theme::dim };
        const int channels = (int) a.envelopeDb.size();
        for (int c = channels - 1; c >= 0; --c)
        {
            const auto& env = a.envelopeDb[(size_t) c]; if (env.empty()) continue;
            juce::Path path, fill;
            for (size_t i = 0; i < env.size(); ++i)
            {
                const float x = p.getX() + ((float) i + 0.5f) / (float) env.size() * p.getWidth(), y = yOf (env[i]);
                if (i == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
            }
            const auto col = colours[juce::jmin (c, 3)];
            if (c == 0) { fill = path; fill.lineTo (p.getRight(), p.getBottom()); fill.lineTo (p.getX(), p.getBottom()); fill.closeSubPath(); g.setColour (col.withAlpha (0.16f)); g.fillPath (fill); }
            g.setColour (col.withAlpha (c == 0 ? 0.95f : 0.7f)); g.strokePath (path, juce::PathStrokeType (1.2f));
        }
        if (! a.decayDb.empty())
        {
            juce::Path path; bool open = false;
            for (size_t i = 0; i < a.decayDb.size(); ++i)
            {
                if (! std::isfinite (a.decayDb[i]) || a.decayDb[i] < kPlotFloorDb) { open = false; continue; }
                const float x = p.getX() + ((float) i + 0.5f) / (float) a.decayDb.size() * p.getWidth(), y = yOf (a.decayDb[i]);
                if (! open) { path.startNewSubPath (x, y); open = true; } else path.lineTo (x, y);
            }
            g.setColour (theme::text); g.strokePath (path, juce::PathStrokeType (1.8f));
        }
        g.restoreState();
        // legend
        auto lg = juce::Rectangle<float> (p.getRight() - 236.0f, p.getY() + 4.0f, 232.0f, 14.0f);
        g.setFont (theme::mono (10.5f));
        g.setColour (theme::accent); g.fillRect (lg.removeFromLeft (14.0f).withSizeKeepingCentre (12.0f, 2.0f)); lg.removeFromLeft (4.0f);
        g.drawText (juce::String ("LEVEL dB") + (channels > 1 ? " (" + juce::String (channels) + " CH)" : ""), lg.removeFromLeft (104.0f), juce::Justification::centredLeft);
        g.setColour (theme::text); g.fillRect (lg.removeFromLeft (14.0f).withSizeKeepingCentre (12.0f, 2.0f)); lg.removeFromLeft (4.0f);
        g.drawText ("DECAY CURVE", lg, juce::Justification::centredLeft);
    }

    void paintResult (juce::Graphics& g) const
    {
        juce::String title = "Result";
        if (measurement != nullptr)
            title << "  -  " << measurementName << "  -  " << measurement->ir.numChannels() << (measurement->ir.numChannels() == 1 ? " channel, " : " channels, ")
                  << juce::String (measurement->ir.seconds(), 2) << " s, " << juce::String (measurement->ir.sampleRate / 1000.0, 1) << " kHz";
        theme::panelBackground (g, resultArea, title);
        if (measurement == nullptr)
        {
            auto box = plotRect.getUnion (tableRect);
            g.setColour (theme::bg); g.fillRoundedRectangle (box.toFloat(), 4.0f);
            g.setColour (theme::text); g.setFont (theme::heading (20.0f));
            g.drawText ("NO MEASUREMENT YET", box.withSizeKeepingCentre (box.getWidth(), 28).translated (0, -34), juce::Justification::centred);
            g.setColour (theme::dim); g.setFont (theme::body (13.0f));
            g.drawFittedText ("1  Set up the sweep on the left\n2  Check the input and output levels\n3  Press Start and keep the room quiet\n\n"
                              "The decay plot, distortion, noise and the ISO 3382 room-acoustic parameters appear here.",
                              box.withSizeKeepingCentre (juce::jmin (420, box.getWidth() - 24), 120).translated (0, 44), juce::Justification::centredTop, 7);
            return;
        }
        const auto& r = *measurement;
        if (analysis != nullptr) paintPlot (g, *analysis);
        else
        {
            g.setColour (theme::bg); g.fillRoundedRectangle (plotRect.toFloat(), 4.0f);
            g.setColour (theme::dim); g.setFont (theme::body (13.0f)); g.drawText ("Analysing...", plotRect, juce::Justification::centred);
        }

        // quality read-outs
        struct Item { juce::String caption, value; juce::Colour colour; };
        const double noise = analysis != nullptr ? analysis->noiseDbRePeak : r.noiseFloorDb;
        const Item items[] {
            { "THD", juce::String (r.thdPercent, r.thdPercent < 10 ? 2 : 1) + " %", r.thdPercent > 3.0 ? theme::accent : theme::text },
            { "PEAK / NOISE", juce::String (r.peakToNoiseDb, 1) + " dB", r.peakToNoiseDb < 45.0 ? theme::accent : theme::text },
            { "NOISE FLOOR", noise > -199.0 ? juce::String (noise, 1) + " dB" : juce::String ("-"), theme::text },
            { "TIME ZERO", juce::String (r.latencySamples) + " smp", theme::text },
            { "MIC CAL", calibratedResult() ? "applied" : (calibration.valid() ? "..." : "none"), calibratedResult() ? theme::good : theme::dim } };
        auto row = readoutRect; const int n = (int) std::size (items), iw = (row.getWidth() - (n - 1) * 6) / n;
        for (int i = 0; i < n; ++i)
        {
            auto cell = i == n - 1 ? row : row.removeFromLeft (iw); if (i < n - 1) row.removeFromLeft (6);
            g.setColour (theme::panelHi); g.fillRoundedRectangle (cell.toFloat(), 4.0f);
            cell = cell.reduced (8, 3);
            g.setColour (theme::dim); g.setFont (theme::heading (12.0f)); g.drawText (items[i].caption, cell.removeFromTop (15), juce::Justification::centredLeft);
            g.setColour (items[i].colour); g.setFont (theme::mono (14.0f, true)); g.drawFittedText (items[i].value, cell, juce::Justification::centredLeft, 1);
        }
        const bool bad = r.clipped || r.tooQuiet;
        // the font has no en dash (and the processor's literals may arrive as mis-decoded UTF-8)
        juce::String msg = r.message.replace (juce::String::charToString (0x2013), "-")
                                    .replace (juce::String::charToString (0xe2) + juce::String::charToString (0x80) + juce::String::charToString (0x93), "-");
        if (msg.isEmpty()) msg = r.thdPercent > 3.0 ? "High distortion - lower the sweep level." : (r.peakToNoiseDb < 45.0 ? "Low dynamic range - use a longer sweep, more takes or a higher level." : "The measurement looks good.");
        g.setColour (bad ? theme::warn : (r.message.isNotEmpty() || r.thdPercent > 3.0 || r.peakToNoiseDb < 45.0 ? theme::accent : theme::good));
        g.setFont (theme::body (12.0f)); g.drawFittedText ((bad ? (r.clipped ? "CLIPPED: " : "TOO QUIET: ") : juce::String()) + msg, messageRect, juce::Justification::centredLeft, 2);

        // ISO 3382 table: columns = bands, rows = parameters
        const auto t = tableRect;
        const int rows = 8, rowH = t.getHeight() / rows, labelW = 62, cols = kNumBands + 1;
        const float colW = (float) (t.getWidth() - labelW) / (float) cols;
        g.setColour (theme::panelHi); g.fillRoundedRectangle (t.withHeight (rowH).toFloat(), 3.0f);
        for (int rr = 2; rr < rows; rr += 2) { g.setColour (theme::panelHi.withAlpha (0.45f)); g.fillRect (t.getX(), t.getY() + rr * rowH, t.getWidth(), rowH); }
        auto cellRect = [&] (int col, int rowIdx) { return juce::Rectangle<float> ((float) (t.getX() + labelW) + colW * (float) col, (float) (t.getY() + rowIdx * rowH), colW - 4.0f, (float) rowH); };
        static const char* const names[] { "EDT s", "T20 s", "T30 s", "C50 dB", "C80 dB", "D50 %", "Ts ms" };
        g.setFont (theme::heading (12.5f)); g.setColour (theme::dim);
        g.drawText ("ISO 3382", juce::Rectangle<int> (t.getX() + 6, t.getY(), labelW, rowH), juce::Justification::centredLeft);
        for (int i = 0; i < 7; ++i) g.drawText (juce::String (names[i]).toUpperCase(), juce::Rectangle<int> (t.getX() + 6, t.getY() + (i + 1) * rowH, labelW, rowH), juce::Justification::centredLeft);
        for (int c = 0; c < cols; ++c)
        {
            const double hz = c == 0 ? 0.0 : kBandHz[(size_t) (c - 1)];
            g.setColour (c == 0 ? theme::accent : theme::dim); g.setFont (theme::heading (12.5f));
            g.drawText (c == 0 ? juce::String ("ALL") : (hz >= 1000.0 ? juce::String (juce::roundToInt (hz / 1000.0)) + "K" : juce::String (juce::roundToInt (hz + 0.4))), cellRect (c, 0), juce::Justification::centredRight);
            if (analysis == nullptr) continue;
            const auto& m = analysis->metrics;
            if (c > 0 && (size_t) (c - 1) >= m.octave.size()) continue;
            const BandMetrics& b = c == 0 ? m.broadband : m.octave[(size_t) (c - 1)];
            const juce::String dash ("-");
            const juce::String values[] { b.valid ? seconds (b.edt) : dash, b.valid ? seconds (b.t20) : dash, b.valid ? seconds (b.t30) : dash,
                                          b.valid ? signedDb (b.c50) : dash, b.valid ? signedDb (b.c80) : dash,
                                          b.valid ? juce::String (juce::roundToInt (b.d50 * 100.0)) : dash, b.valid ? juce::String (juce::roundToInt (b.ts * 1000.0)) : dash };
            g.setFont (theme::mono (11.5f, c == 0));
            for (int i = 0; i < 7; ++i) { g.setColour (values[i] == dash ? theme::dim : theme::text); g.drawText (values[i], cellRect (c, i + 1), juce::Justification::centredRight); }
        }
    }

    void paint (juce::Graphics& g) const
    {
        const auto clip = g.getClipBounds();
        if (clip.intersects (setupArea)) paintSetup (g);
        if (clip.intersects (levelArea)) paintLevels (g);
        if (clip.intersects (resultArea)) paintResult (g);
    }

    // ---- members --------------------------------------------------------------------------
    CapturePage& page; ReflectionProcessor& proc;
    Knob length { "Length", 1.0, 30.0, 0.5, "s" }, startHz { "Start", 10.0, 500.0, 1.0, "Hz" }, endHz { "End", 2000.0, 24000.0, 100.0, "Hz" },
         level { "Level", -40.0, 0.0, 0.5, "dB" }, tail { "Decay time", 0.5, 15.0, 0.5, "s" }, repeats { "Average", 1.0, 8.0, 1.0, "" };
    juce::ToggleButton trueStereo, stereoInput;
    juce::TextButton calibrate, resetLatency, micCal, start, useIr, exportIr, exportRaw, exportCsv;
    std::unique_ptr<juce::FileChooser> chooser;

    juce::Rectangle<int> setupArea, levelArea, resultArea, totalRect, latencyCaption, latencyRect, micCaption, micRect,
                         progressRect, stateRect, detailRect, hintRect, plotRect, readoutRect, messageRect, tableRect;
    Meter inMeter, outMeter;
    float inLevel = 0, outLevel = 0, inHold = 0, outHold = 0, runPeak = 0; int inClipHold = 0;
    juce::String totalText, stateTitle, stateDetail, calName, lastCalPath, measurementName;
    juce::Colour stateColour { theme::dim };

    ReflectionProcessor::CaptureSettings active;            // settings of the running / last measurement
    CalibrationCurve calibration;
    std::shared_ptr<const Result> lastSeen, measurement;    // measurement = last result that contains an IR
    std::shared_ptr<const Analysis> analysis;
    std::atomic<int> generation { 0 };
    juce::ThreadPool pool { 1 };
};

// =============================================================================================
CapturePage::CapturePage (ReflectionProcessor& p) : Page (p), impl (std::make_unique<Impl> (*this, p)) {}
CapturePage::~CapturePage() = default;
void CapturePage::refresh() { if (impl != nullptr) impl->refresh(); }
void CapturePage::paint (juce::Graphics& g) { impl->paint (g); }
void CapturePage::resized() { impl->resized(); }
void CapturePage::visibilityChanged() { if (impl != nullptr) impl->setPolling (isVisible()); }
