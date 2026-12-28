// Edit page: display of the built impulse response (level envelope / spectrogram) and the
// non-destructive edit chain with generic controls for the selected operation.
#include "EditPage.h"
#include "cbr2/edit.h"

using namespace cbr2;

namespace {
// ---- parameter metadata of the edit operations --------------------------------------------------
enum Fmt { Plain, Time, TimeEnd, TimeAuto, DbOff, Db, Percent, Factor, Ms, Mode, Hz };
enum Field { FA = 0, FB, FC, FD, FBand0 = 10, FEqHz = 100, FEqGain, FEqQ, FEnvT = 200, FEnvGain };

struct Slot { const char* name; int field; double lo, hi, step, def, mid; Fmt fmt; };   // mid = 0: linear
struct KindInfo { EditOp::Kind kind; const char* name; const char* help; std::vector<Slot> slots; };

const std::vector<KindInfo>& kindTable()
{
    static const std::vector<KindInfo> t = []
    {
        std::vector<KindInfo> v;
        v.push_back ({ EditOp::Trim, "Trim", "Cuts away the start and the end, with short fades.",
                       { { "Start", FA, 0, 30, 0.0005, 0, 0.5, Time }, { "End", FB, 0, 30, 0.0005, 0, 1.0, TimeEnd } } });
        v.push_back ({ EditOp::Fade, "Fade", "Fades the response in and out.",
                       { { "Fade in", FA, 0, 10, 0.0005, 0, 0.1, Time }, { "Fade out", FB, 0, 30, 0.0005, 0.5, 1.0, Time }, { "Curve", FC, -1, 1, 0.01, 0, 0, Plain } } });
        v.push_back ({ EditOp::Envelope, "Envelope", "Free gain curve over time, smooth between the points.",
                       { { "Time", FEnvT, 0, 30, 0.001, 0, 1.0, Time }, { "Gain", FEnvGain, -90, 24, 0.1, 0, -12, DbOff } } });
        v.push_back ({ EditOp::Darken, "Darken", "Damps the highs progressively along the tail, like air does.",
                       { { "Amount", FA, 0, 1, 0.01, 0.3, 0, Percent }, { "Start", FB, 0, 10, 0.001, 0, 0.5, Time } } });
        v.push_back ({ EditOp::Reverse, "Reverse", "Plays the response backwards.", {} });
        v.push_back ({ EditOp::PreDelay, "Pre-delay", "Inserts silence before the onset.",
                       { { "Delay", FA, 0, 1000, 0.1, 20, 100, Ms } } });
        v.push_back ({ EditOp::RemovePreDelay, "Remove pre-delay", "Finds the onset and removes everything before it.",
                       { { "Keep", FA, 0, 1000, 0.1, 1, 50, Ms } } });
        v.push_back ({ EditOp::DecayScale, "Decay time", "Makes the whole decay shorter or longer.",
                       { { "Decay", FA, 0.05, 20, 0.01, 1, 1, Factor } } });
        {
            KindInfo k { EditOp::BandDecay, "Band decay", "Decay time factor per octave band.", {} };
            static const char* const names[kNumBands] { "63 Hz", "125 Hz", "250 Hz", "500 Hz", "1 kHz", "2 kHz", "4 kHz", "8 kHz", "16 kHz" };
            for (int i = 0; i < kNumBands; ++i) k.slots.push_back ({ names[i], FBand0 + i, 0.05, 20, 0.01, 1, 1, Factor });
            v.push_back (std::move (k));
        }
        v.push_back ({ EditOp::Balance, "Balance", "Levels of direct sound, early reflections and late reverb.",
                       { { "Direct", FA, -90, 24, 0.1, 0, -12, DbOff }, { "Early", FB, -90, 24, 0.1, 0, -12, DbOff }, { "Reverb", FC, -90, 24, 0.1, 0, -12, DbOff } } });
        v.push_back ({ EditOp::Eq, "Equalizer", "Drag the points, or use the controls of the selected band.",
                       { { "Freq", FEqHz, 20, 20000, 1, 1000, 1000, Hz }, { "Gain", FEqGain, -36, 36, 0.1, 0, 0, Db }, { "Q", FEqQ, 0.1, 20, 0.01, 0.7, 1.0, Plain } } });
        v.push_back ({ EditOp::Gate, "Gate", "Gated reverb: hold, then fade out below the threshold.",
                       { { "Threshold", FA, -80, 0, 0.1, -30, 0, Db }, { "Hold", FB, 0, 5000, 1, 100, 300, Ms }, { "Release", FC, 1, 5000, 1, 200, 300, Ms } } });
        v.push_back ({ EditOp::Tighten, "Tighten", "Shorter decay and less late reverb.",
                       { { "Amount", FA, 0, 1, 0.01, 0.5, 0, Percent } } });
        v.push_back ({ EditOp::Swell, "Swell", "Reversed-attack envelope: the response swells in.",
                       { { "Amount", FA, 0, 1, 0.01, 0.8, 0, Percent }, { "Time", FB, 0, 10, 0.001, 0, 0.5, TimeAuto } } });
        v.push_back ({ EditOp::LessEarly, "Less early", "Attenuates the early reflections only.",
                       { { "Amount", FA, 0, 1, 0.01, 0.5, 0, Percent } } });
        v.push_back ({ EditOp::Normalize, "Normalize", "Sets the peak or the energy to a target level.",
                       { { "Target", FA, -60, 24, 0.1, -1, 0, Db }, { "Mode", FB, 0, 1, 1, 0, 0, Mode } } });
        v.push_back ({ EditOp::StereoWidth, "Stereo width", "Mid/side width of stereo and true-stereo responses.",
                       { { "Width", FA, 0, 2, 0.01, 1, 0, Percent } } });
        v.push_back ({ EditOp::NoiseFloorTail, "Remove noise floor", "Replaces the noise floor of a loaded or measured response by a clean decay.", {} });
        return v;
    }();
    return t;
}

const KindInfo& kindInfo (int kind)
{
    for (auto& k : kindTable()) if ((int) k.kind == kind) return k;
    return kindTable().front();
}

double* slotPtr (EditOp& op, int field, int sub)
{
    if (field >= FA && field <= FD) return field == FA ? &op.a : (field == FB ? &op.b : (field == FC ? &op.c : &op.d));
    if (field >= FBand0 && field < FBand0 + kNumBands) return &op.bands[(size_t) (field - FBand0)];
    if (field >= FEqHz && field <= FEqQ)
    {
        if (sub < 0 || sub >= (int) op.eq.size()) return nullptr;
        auto& b = op.eq[(size_t) sub];
        return field == FEqHz ? &b.hz : (field == FEqGain ? &b.gainDb : &b.q);
    }
    if (field == FEnvT || field == FEnvGain)
    {
        if (sub < 0 || sub >= (int) op.envelope.size()) return nullptr;
        auto& p = op.envelope[(size_t) sub];
        return field == FEnvT ? &p.t : &p.gainDb;
    }
    return nullptr;
}

double toUi (const Slot& s, double v)   { return juce::jlimit (s.lo, s.hi, std::isfinite (v) ? v : s.def); }
double fromUi (const Slot& s, double v) { return s.fmt == DbOff && v <= -89.95 ? -120.0 : v; }

juce::String fmtTime (double v) { return v < 0.9995 ? juce::String (v * 1000.0, v < 0.1 ? 1 : 0) + " ms" : juce::String (v, 2) + " s"; }
juce::String fmtHz (double v)   { return v >= 1000.0 ? juce::String (v / 1000.0, v >= 10000.0 ? 1 : 2) + " kHz" : juce::String (v, 0) + " Hz"; }

juce::String fmtValue (Fmt f, double v)
{
    switch (f)
    {
        case Time:     return fmtTime (v);
        case TimeEnd:  return v <= 0 ? juce::String ("end") : fmtTime (v);
        case TimeAuto: return v <= 0 ? juce::String ("auto") : fmtTime (v);
        case DbOff:    return v <= -89.95 ? juce::String ("off") : juce::String (v, 1) + " dB";
        case Db:       return juce::String (v, 1) + " dB";
        case Percent:  return juce::String (juce::roundToInt (v * 100.0)) + " %";
        case Factor:   return juce::String (v, 2) + " x";
        case Ms:       return juce::String (v, v < 100.0 ? 1 : 0) + " ms";
        case Mode:     return v >= 0.5 ? "energy" : "peak";
        case Hz:       return fmtHz (v);
        case Plain:    break;
    }
    return juce::String (v, 2);
}

const char* eqTypeName (int t)
{
    static const char* const n[] { "Peak", "Low shelf", "High shelf", "Low cut", "High cut" };
    return n[juce::jlimit (0, 4, t)];
}
bool eqIsCut (const EqBand& b) { return b.type == EqBand::LowCut || b.type == EqBand::HighCut; }

juce::String opSummary (const EditOp& op)
{
    if (op.kind == EditOp::Eq) return juce::String ((int) op.eq.size()) + (op.eq.size() == 1 ? " band" : " bands");
    if (op.kind == EditOp::Envelope) return juce::String ((int) op.envelope.size()) + (op.envelope.size() == 1 ? " point" : " points");
    if (op.kind == EditOp::BandDecay) return {};
    juce::StringArray parts; EditOp copy = op;
    for (auto& s : kindInfo (op.kind).slots) if (auto* p = slotPtr (copy, s.field, 0)) parts.add (fmtValue (s.fmt, toUi (s, *p)));
    return parts.joinIntoString (" / ");
}

EditOp makeOp (EditOp::Kind kind, double irSeconds)
{
    EditOp op; op.kind = kind;
    if (kind == EditOp::Eq)
    {
        op.eq = { { EqBand::LowCut, 40.0, 0.0, 0.707, false }, { EqBand::LowShelf, 200.0, 0.0, 0.7, true },
                  { EqBand::Peak, 1000.0, 0.0, 0.7, true }, { EqBand::HighShelf, 6000.0, 0.0, 0.7, true } };
        return op;
    }
    if (kind == EditOp::Envelope)
    {
        const double len = irSeconds > 0.01 ? irSeconds : 1.0;
        op.envelope = { { 0.0, 0.0 }, { len * 0.5, 0.0 }, { len, 0.0 } };
        return op;
    }
    for (auto& s : kindInfo (kind).slots) if (auto* p = slotPtr (op, s.field, 0)) *p = fromUi (s, s.def);
    return op;
}

void drawPanelTitle (juce::Graphics& g, juce::Rectangle<int> row, const juce::String& title, juce::Colour c = theme::dim)
{
    g.setColour (c); g.setFont (theme::heading (14.0f)); g.drawText (title.toUpperCase(), row, juce::Justification::centredLeft);
}

/// Small square button with a drawn symbol (the fonts have no arrow glyphs).
class IconButton final : public juce::Button
{
public:
    enum Icon { Up, Down, Remove, Prev, Next };
    IconButton (Icon i, const juce::String& title) : juce::Button (title), icon (i) { setTitle (title); setTooltip (title); }
    void paintButton (juce::Graphics& g, bool hi, bool down) override
    {
        const auto r = getLocalBounds().toFloat().reduced (2.0f);
        if (frame || hi || down)
        {
            g.setColour (down ? theme::line.brighter (0.15f) : (hi ? theme::line : theme::panelHi)); g.fillRoundedRectangle (r, 5.0f);
            if (frame) { g.setColour (theme::line); g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f); }
        }
        const float cx = r.getCentreX(), cy = r.getCentreY(), s = 5.0f;
        juce::Path p;
        switch (icon)
        {
            case Up:     p.startNewSubPath (cx - s, cy + s * 0.5f); p.lineTo (cx, cy - s * 0.5f); p.lineTo (cx + s, cy + s * 0.5f); break;
            case Down:   p.startNewSubPath (cx - s, cy - s * 0.5f); p.lineTo (cx, cy + s * 0.5f); p.lineTo (cx + s, cy - s * 0.5f); break;
            case Prev:   p.startNewSubPath (cx + s * 0.5f, cy - s); p.lineTo (cx - s * 0.5f, cy); p.lineTo (cx + s * 0.5f, cy + s); break;
            case Next:   p.startNewSubPath (cx - s * 0.5f, cy - s); p.lineTo (cx + s * 0.5f, cy); p.lineTo (cx - s * 0.5f, cy + s); break;
            case Remove: p.startNewSubPath (cx - s, cy - s); p.lineTo (cx + s, cy + s); p.startNewSubPath (cx + s, cy - s); p.lineTo (cx - s, cy + s); break;
        }
        g.setColour ((icon == Remove && (hi || down) ? theme::warn : theme::text).withAlpha (isEnabled() ? 1.0f : 0.25f));
        g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        if (hasKeyboardFocus (false)) { g.setColour (theme::accent2); g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f); }
    }
    bool frame = false;
private:
    Icon icon;
};

// ---- analysis of the built IR for the display (background thread) ------------------------------
struct ViewData
{
    std::shared_ptr<const BuiltIr> built;
    double zoom = 0;                       // requested visible seconds (0 = everything)
    double shownSeconds = 0, totalSeconds = 0, sampleRate = 48000, maxHz = 20000;
    int channels = 0;
    std::vector<float> envelope; float peakDb = -144.0f;
    juce::Image spectrogram;
    double onset = 0, directEnd = 0, mixing = 0; bool hasSegments = false;
};

constexpr double kSpecMinHz = 30.0, kSpecFloorDb = -96.0, kLevelRangeDb = 100.0;

juce::Colour spectrogramColour (float t)
{
    static const juce::ColourGradient grad = []
    {
        juce::ColourGradient g (juce::Colour (0xff0b0d10), 0, 0, juce::Colour (0xfffff3d0), 1, 0, false);
        g.addColour (0.30, juce::Colour (0xff15343a));
        g.addColour (0.55, juce::Colour (0xff2a9c8e));
        g.addColour (0.80, juce::Colour (0xffff7a2f));
        return g;
    }();
    return grad.getColourAtPosition (juce::jlimit (0.0, 1.0, (double) t));
}

class Analyser final : private juce::Thread, private juce::AsyncUpdater
{
public:
    Analyser() : juce::Thread ("CB Reflection edit display") {}
    ~Analyser() override { cancelPendingUpdate(); signalThreadShouldExit(); notify(); stopThread (20000); }

    std::function<void()> onResult;

    void request (std::shared_ptr<const BuiltIr> built, double zoom, bool wantSpectrogram)
    {
        {
            const juce::ScopedLock l (lock);
            pending = std::make_unique<Job> (Job { std::move (built), zoom, wantSpectrogram });
        }
        if (! isThreadRunning()) startThread (juce::Thread::Priority::low);
        notify();
    }
    std::shared_ptr<const ViewData> result() const { const juce::ScopedLock l (lock); return latest; }
    void clear() { const juce::ScopedLock l (lock); pending.reset(); latest.reset(); }

private:
    struct Job { std::shared_ptr<const BuiltIr> built; double zoom; bool spectrogram; };

    void run() override
    {
        while (! threadShouldExit())
        {
            std::unique_ptr<Job> job;
            { const juce::ScopedLock l (lock); job = std::move (pending); }
            if (job == nullptr) { wait (-1); continue; }
            auto data = compute (*job);
            {
                const juce::ScopedLock l (lock);
                if (pending == nullptr || latest == nullptr) latest = std::move (data);   // skip stale results once something is shown
            }
            triggerAsyncUpdate();
        }
    }

    std::shared_ptr<const ViewData> compute (const Job& job)
    {
        auto d = std::make_shared<ViewData>();
        d->built = job.built; d->zoom = job.zoom;
        const AudioBuffer& ir = job.built->ir;
        const double sr = ir.sampleRate > 0 ? ir.sampleRate : 48000.0;
        const int total = ir.numSamples();
        d->sampleRate = sr; d->channels = ir.numChannels(); d->totalSeconds = total / sr;
        d->maxHz = juce::jmin (20000.0, 0.49 * sr);

        if (segBuilt != job.built)
        {   // the segmentation only depends on the IR, not on the zoom
            const auto seg = segmentIr (ir);
            segBuilt = job.built; segOnset = seg.onsetSample / sr; segMixing = seg.mixingSample / sr;
        }
        d->onset = segOnset; d->directEnd = segOnset + 0.0025; d->mixing = segMixing;
        d->hasSegments = segMixing > segOnset;

        const int shown = job.zoom > 0 ? juce::jlimit (1, total, (int) std::lround (job.zoom * sr)) : total;
        d->shownSeconds = shown / sr;
        AudioBuffer cropped; const AudioBuffer* src = &ir;
        if (shown < total)
        {
            cropped.sampleRate = sr; cropped.ch.reserve (ir.ch.size());
            for (auto& c : ir.ch) cropped.ch.emplace_back (c.begin(), c.begin() + shown);
            src = &cropped;
        }
        d->envelope = irEnvelopeDb (*src, -1, juce::jlimit (1, 1100, shown));
        for (float v : d->envelope) d->peakDb = juce::jmax (d->peakDb, v);
        if (job.spectrogram && ! threadShouldExit())
        {
            const int tb = 480, fb = 144;
            const auto cells = irSpectrogramDb (*src, -1, tb, fb, kSpecMinHz, d->maxHz, kSpecFloorDb);
            if ((int) cells.size() == tb * fb)
            {
                juce::Image img (juce::Image::RGB, tb, fb, false, juce::SoftwareImageType());
                juce::Image::BitmapData bm (img, juce::Image::BitmapData::writeOnly);
                for (int f = 0; f < fb; ++f)
                    for (int t = 0; t < tb; ++t)
                        bm.setPixelColour (t, fb - 1 - f, spectrogramColour (1.0f - cells[(size_t) (f * tb + t)] / (float) kSpecFloorDb));
                d->spectrogram = img;
            }
        }
        return d;
    }

    void handleAsyncUpdate() override { if (onResult) onResult(); }

    mutable juce::CriticalSection lock;
    std::unique_ptr<Job> pending;
    std::shared_ptr<const ViewData> latest;
    std::shared_ptr<const BuiltIr> segBuilt; double segOnset = 0, segMixing = 0;   // worker thread only
};

double niceStep (double range, int maxTicks)
{
    if (range <= 0) return 1.0;
    const double raw = range / juce::jmax (1, maxTicks), mag = std::pow (10.0, std::floor (std::log10 (raw)));
    for (double m : { 1.0, 2.0, 5.0, 10.0 }) if (mag * m >= raw) return mag * m;
    return mag * 10.0;
}
} // namespace

// =================================================================================================
struct EditPage::Impl
{
    // ---- the large IR display ---------------------------------------------------------------------
    struct DisplayView final : public juce::Component
    {
        explicit DisplayView (Impl& i) : impl (i) { setInterceptsMouseClicks (false, false); }

        void paint (juce::Graphics& g) override
        {
            const auto data = impl.view;
            auto r = getLocalBounds();
            auto axis = r.removeFromBottom (18);
            auto left = r.removeFromLeft (44); axis.removeFromLeft (44);
            r.removeFromRight (4); axis.removeFromRight (4);
            const auto plot = r.toFloat();
            g.setColour (theme::bg); g.fillRoundedRectangle (plot, 4.0f);
            if (data == nullptr || data->envelope.empty() || data->shownSeconds <= 0)
            {
                g.setColour (theme::dim); g.setFont (theme::mono (13.0f));
                g.drawText (impl.building ? "Building the impulse response..." : "No impulse response yet", r, juce::Justification::centred);
                return;
            }
            const double T = data->shownSeconds;
            auto xOf = [&] (double t) { return plot.getX() + (float) (t / T) * plot.getWidth(); };
            const bool spec = impl.spectrogramView && data->spectrogram.isValid();

            g.saveState();
            { juce::Path clip; clip.addRoundedRectangle (plot, 4.0f); g.reduceClipRegion (clip); }
            if (spec)
            {
                g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
                g.drawImage (data->spectrogram, plot, juce::RectanglePlacement::stretchToFit);
            }
            // time grid
            const double step = niceStep (T, juce::jmax (2, (int) plot.getWidth() / 90));
            g.setColour ((spec ? juce::Colours::white : theme::line).withAlpha (spec ? 0.10f : 0.55f));
            for (double t = step; t < T - step * 0.02; t += step) g.fillRect (xOf (t), plot.getY(), 1.0f, plot.getHeight());

            if (! spec)
            {
                auto yOf = [&] (float db) { return plot.getY() + 3.0f + (plot.getHeight() - 3.0f) * juce::jlimit (0.0f, 1.0f, -db / (float) kLevelRangeDb); };
                g.setColour (theme::line.withAlpha (0.55f));
                for (int db = -20; db > -(int) kLevelRangeDb; db -= 20) g.fillRect (plot.getX(), yOf ((float) db), plot.getWidth(), 1.0f);
                // early-reflection region
                if (data->hasSegments && data->directEnd < T)
                {
                    const float x0 = xOf (data->directEnd), x1 = juce::jmin (plot.getRight(), xOf (data->mixing));
                    g.setColour (theme::accent.withAlpha (0.10f)); g.fillRect (x0, plot.getY(), juce::jmax (1.0f, x1 - x0), plot.getHeight());
                }
                const auto& e = data->envelope; const float dx = plot.getWidth() / (float) e.size();
                juce::Path line;
                for (size_t i = 0; i < e.size(); ++i)
                {
                    const float x = plot.getX() + ((float) i + 0.5f) * dx, y = yOf (e[i] - data->peakDb);
                    if (i == 0) { line.startNewSubPath (plot.getX(), y); } line.lineTo (x, y);
                }
                line.lineTo (plot.getRight(), yOf (e.back() - data->peakDb));
                juce::Path fill (line); fill.lineTo (plot.getRight(), plot.getBottom()); fill.lineTo (plot.getX(), plot.getBottom()); fill.closeSubPath();
                g.setGradientFill (juce::ColourGradient (theme::accent2.withAlpha (0.55f), 0, plot.getY(), theme::accent2.withAlpha (0.12f), 0, plot.getBottom(), false));
                g.fillPath (fill);
                g.setColour (theme::accent2); g.strokePath (line, juce::PathStrokeType (1.3f));

                // gain curve of the selected envelope operation
                if (const auto* op = impl.selectedOp(); op != nullptr && op->kind == EditOp::Envelope && ! op->envelope.empty())
                {
                    std::vector<std::pair<EnvelopePoint, int>> pts;
                    for (size_t i = 0; i < op->envelope.size(); ++i) pts.push_back ({ op->envelope[i], (int) i });
                    std::stable_sort (pts.begin(), pts.end(), [] (auto& a, auto& b) { return a.first.t < b.first.t; });
                    juce::Path p; p.startNewSubPath (plot.getX(), yOf ((float) pts.front().first.gainDb));
                    for (size_t i = 0; i < pts.size(); ++i)
                    {
                        if (i > 0)
                            for (int k = 1; k <= 16; ++k)
                            {   // cosine interpolation in dB, like the engine
                                const double f = 0.5 - 0.5 * std::cos (kPi * k / 16.0);
                                p.lineTo (xOf (pts[i - 1].first.t + (pts[i].first.t - pts[i - 1].first.t) * k / 16.0),
                                          yOf ((float) (pts[i - 1].first.gainDb + (pts[i].first.gainDb - pts[i - 1].first.gainDb) * f)));
                            }
                        else p.lineTo (xOf (pts[i].first.t), yOf ((float) pts[i].first.gainDb));
                    }
                    p.lineTo (juce::jmax (plot.getRight(), xOf (pts.back().first.t)), yOf ((float) pts.back().first.gainDb));
                    g.setColour (theme::accent); g.strokePath (p, juce::PathStrokeType (1.6f));
                    for (auto& pt : pts)
                    {
                        const float x = xOf (pt.first.t), y = yOf ((float) pt.first.gainDb), rad = pt.second == impl.subSel ? 5.5f : 4.0f;
                        g.setColour (pt.second == impl.subSel ? theme::text : theme::accent); g.fillEllipse (x - rad, y - rad, rad * 2, rad * 2);
                        g.setColour (theme::bg); g.drawEllipse (x - rad, y - rad, rad * 2, rad * 2, 1.0f);
                    }
                }
            }
            // segment markers
            if (data->hasSegments)
            {
                g.setFont (theme::mono (10.0f));
                auto marker = [&] (double t, const juce::String& text, juce::Colour c, float yOff)
                {
                    if (t >= T) return;
                    const float x = xOf (t);
                    g.setColour (c.withAlpha (0.9f)); g.fillRect (x, plot.getY(), 1.0f, plot.getHeight());
                    const float tw = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), text) + 8.0f;
                    juce::Rectangle<float> box (x + 3.0f, plot.getY() + yOff, tw, 14.0f);
                    if (box.getRight() > plot.getRight() - 2.0f) box.setX (x - 3.0f - tw);
                    g.setColour (theme::bg.withAlpha (0.88f)); g.fillRoundedRectangle (box, 3.0f);
                    g.setColour (c); g.drawText (text, box, juce::Justification::centred);
                };
                marker (data->onset, "DIRECT " + fmtTime (data->onset), theme::text, 4.0f);
                marker (data->mixing, "LATE " + fmtTime (data->mixing), theme::accent, 21.0f);
            }
            g.restoreState();

            // axes
            g.setFont (theme::mono (10.0f)); g.setColour (theme::dim);
            for (double t = 0; t < T - step * 0.02; t += step)
            {
                const float x = xOf (t);
                const juce::String s = t <= 0 ? juce::String ("0") : (step < 1.0 && T < 10.0 ? juce::String (juce::roundToInt (t * 1000.0)) + " ms" : juce::String (t, step < 1.0 ? 1 : 0) + " s");
                g.drawText (s, juce::Rectangle<float> (x + (t <= 0 ? 0.0f : -30.0f), (float) axis.getY() + 2, 60.0f, 14.0f), t <= 0 ? juce::Justification::centredLeft : juce::Justification::centred);
            }
            if (spec)
            {
                for (double hz : { 100.0, 1000.0, 10000.0 })
                {
                    if (hz >= data->maxHz) continue;
                    const float y = plot.getBottom() - (float) (std::log (hz / kSpecMinHz) / std::log (data->maxHz / kSpecMinHz)) * plot.getHeight();
                    g.drawText (hz >= 1000.0 ? juce::String (juce::roundToInt (hz / 1000.0)) + " kHz" : juce::String (juce::roundToInt (hz)) + " Hz",
                                juce::Rectangle<float> ((float) left.getX(), y - 7.0f, (float) left.getWidth() - 5.0f, 14.0f), juce::Justification::centredRight);
                    g.setColour (juce::Colours::white.withAlpha (0.10f)); g.fillRect (plot.getX(), y, plot.getWidth(), 1.0f); g.setColour (theme::dim);
                }
            }
            else
            {
                for (int db = 0; db > -(int) kLevelRangeDb; db -= 20)
                {
                    const float y = plot.getY() + 3.0f + (plot.getHeight() - 3.0f) * (float) (-db / kLevelRangeDb);
                    g.drawText (juce::String (db) + (db == 0 ? " dB" : ""), juce::Rectangle<float> ((float) left.getX(), juce::jmax (plot.getY(), y - 7.0f), (float) left.getWidth() - 5.0f, 14.0f), juce::Justification::centredRight);
                }
            }
        }
        Impl& impl;
    };

    // ---- one row of the chain list ----------------------------------------------------------------
    struct Row final : public juce::Component
    {
        Row (Impl& i, int idx) : impl (i), index (idx), up (IconButton::Up, "Move up"), down (IconButton::Down, "Move down"), del (IconButton::Remove, "Remove this edit")
        {
            enable.setTitle ("Edit enabled"); enable.setTooltip ("Switch this edit on or off");
            enable.onClick = [this] { const bool on = enable.getToggleState(); impl.mutate ([this, on] (ProjectState& s) { if (index < (int) s.edit.ops.size()) s.edit.ops[(size_t) index].enabled = on; }); };
            up.onClick = [this] { impl.moveOp (index, -1); };
            down.onClick = [this] { impl.moveOp (index, 1); };
            del.onClick = [this] { impl.removeOp (index); };
            addAndMakeVisible (enable); addAndMakeVisible (up); addAndMakeVisible (down); addAndMakeVisible (del);
            setTitle ("Edit " + juce::String (idx + 1));
        }
        void resized() override
        {
            auto r = getLocalBounds();
            r.removeFromLeft (8); enable.setBounds (r.removeFromLeft (44));
            r.removeFromRight (2);
            del.setBounds (r.removeFromRight (36)); down.setBounds (r.removeFromRight (36)); up.setBounds (r.removeFromRight (36));
            textArea = r.reduced (4, 0);
        }
        void paint (juce::Graphics& g) override
        {
            const auto& ops = impl.st.edit.ops;
            if (index >= (int) ops.size()) return;
            const auto& op = ops[(size_t) index];
            const bool selected = index == impl.sel;
            const auto r = getLocalBounds().toFloat();
            g.setColour (selected ? theme::panelHi.brighter (0.06f) : theme::bg.withAlpha (0.55f)); g.fillRoundedRectangle (r, 5.0f);
            if (selected)
            {
                g.setColour (theme::accent); g.fillRoundedRectangle (r.withWidth (4.0f), 2.0f);
                g.setColour (theme::accent.withAlpha (0.55f)); g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
            }
            auto t = textArea;
            const juce::String summary = opSummary (op);
            g.setFont (theme::heading (15.0f));
            const juce::String name = juce::String (kindInfo (op.kind).name).toUpperCase();
            const int nameW = juce::jmin (t.getWidth(), (int) std::ceil (juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), name)) + 8);
            g.setColour (op.enabled ? theme::text : theme::dim); g.drawText (name, t.removeFromLeft (nameW), juce::Justification::centredLeft);
            if (summary.isNotEmpty() && t.getWidth() > 30)
            {
                g.setColour (theme::dim.withAlpha (op.enabled ? 1.0f : 0.6f)); g.setFont (theme::mono (11.0f));
                g.drawFittedText (summary, t, juce::Justification::centredRight, 1, 0.8f);
            }
        }
        void mouseDown (const juce::MouseEvent&) override { impl.select (index); }
        Impl& impl; int index;
        juce::ToggleButton enable; IconButton up, down, del;
        juce::Rectangle<int> textArea;
    };

    // ---- equalizer curve with draggable band handles ----------------------------------------------
    struct EqGraph final : public juce::Component
    {
        explicit EqGraph (Impl& i) : impl (i) { setTitle ("Equalizer curve"); }
        static constexpr double minHz = 20.0, maxHz = 20000.0, rangeDb = 24.0;
        juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().withTrimmedLeft (30.0f).withTrimmedBottom (16.0f); }
        float xOf (double hz) const { const auto p = plot(); return p.getX() + (float) (std::log (juce::jlimit (minHz, maxHz, hz) / minHz) / std::log (maxHz / minHz)) * p.getWidth(); }
        float yOf (double db) const { const auto p = plot(); return p.getCentreY() - (float) (juce::jlimit (-rangeDb, rangeDb, db) / rangeDb) * (p.getHeight() * 0.5f - 6.0f); }
        double hzAt (float x) const { const auto p = plot(); return minHz * std::pow (maxHz / minHz, juce::jlimit (0.0, 1.0, (double) ((x - p.getX()) / p.getWidth()))); }
        double dbAt (float y) const { const auto p = plot(); return juce::jlimit (-rangeDb, rangeDb, (double) (p.getCentreY() - y) / (p.getHeight() * 0.5 - 6.0) * rangeDb); }
        juce::Point<float> handle (const EqBand& b) const { return { xOf (b.hz), yOf (eqIsCut (b) ? 0.0 : b.gainDb) }; }

        void paint (juce::Graphics& g) override
        {
            const auto p = plot();
            g.setColour (theme::bg); g.fillRoundedRectangle (p, 4.0f);
            g.setFont (theme::mono (10.0f));
            for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
            {
                g.setColour (theme::line.withAlpha (0.55f)); g.fillRect (xOf (hz), p.getY(), 1.0f, p.getHeight());
                if (hz == 100.0 || hz == 1000.0 || hz == 10000.0)
                { g.setColour (theme::dim); g.drawText (hz >= 1000.0 ? juce::String ((int) (hz / 1000.0)) + "k" : juce::String ((int) hz), juce::Rectangle<float> (xOf (hz) - 20.0f, p.getBottom() + 2.0f, 40.0f, 13.0f), juce::Justification::centred); }
            }
            for (int db = -12; db <= 12; db += 12)
            {
                g.setColour (theme::line.withAlpha (db == 0 ? 1.0f : 0.55f)); g.fillRect (p.getX(), yOf (db), p.getWidth(), 1.0f);
                g.setColour (theme::dim); g.drawText ((db > 0 ? "+" : "") + juce::String (db), juce::Rectangle<float> (0.0f, yOf (db) - 7.0f, 26.0f, 14.0f), juce::Justification::centredRight);
            }
            const auto* op = impl.selectedOp();
            if (op == nullptr || op->kind != EditOp::Eq) return;
            g.saveState(); g.reduceClipRegion (p.toNearestInt());
            if (! impl.eqCurve.empty())
            {
                juce::Path line;
                for (size_t i = 0; i < impl.eqCurve.size(); ++i)
                {
                    const float x = xOf (impl.eqHz[i]), y = p.getCentreY() - (float) (impl.eqCurve[i] / rangeDb) * (p.getHeight() * 0.5f - 6.0f);
                    if (i == 0) line.startNewSubPath (x, y); else line.lineTo (x, y);
                }
                juce::Path fill (line); fill.lineTo (p.getRight(), yOf (0)); fill.lineTo (p.getX(), yOf (0)); fill.closeSubPath();
                g.setColour (theme::accent.withAlpha (op->enabled ? 0.16f : 0.06f)); g.fillPath (fill);
                g.setColour (op->enabled ? theme::accent : theme::dim); g.strokePath (line, juce::PathStrokeType (1.8f));
            }
            g.restoreState();
            g.setFont (theme::mono (10.0f, true));
            for (size_t i = 0; i < op->eq.size(); ++i)
            {
                const auto& b = op->eq[i]; const auto c = handle (b); const bool selected = (int) i == impl.subSel;
                const float rad = selected ? 9.0f : 8.0f;
                g.setColour (! b.enabled ? theme::line : (selected ? theme::accent : theme::panelHi)); g.fillEllipse (c.x - rad, c.y - rad, rad * 2, rad * 2);
                g.setColour (selected ? theme::text : (b.enabled ? theme::accent : theme::dim)); g.drawEllipse (c.x - rad, c.y - rad, rad * 2, rad * 2, 1.4f);
                g.setColour (selected && b.enabled ? juce::Colours::black : theme::text);
                g.drawText (juce::String ((int) i + 1), juce::Rectangle<float> (c.x - rad, c.y - rad, rad * 2, rad * 2), juce::Justification::centred);
            }
        }
        void mouseDown (const juce::MouseEvent& e) override
        {
            dragBand = -1;
            const auto* op = impl.selectedOp();
            if (op == nullptr || op->kind != EditOp::Eq) return;
            float best = 24.0f;      // generous for touch
            for (size_t i = 0; i < op->eq.size(); ++i) { const float d = handle (op->eq[i]).getDistanceFrom (e.position); if (d < best) { best = d; dragBand = (int) i; } }
            if (dragBand < 0) return;
            impl.subSel = dragBand; impl.refresh();
            impl.dragging = true; impl.proc.beginGesture();
        }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragBand < 0 || ! e.mouseWasDraggedSinceMouseDown()) return;
            const double hz = hzAt (e.position.x), db = dbAt (e.position.y); const int band = dragBand;
            impl.mutateSelected (EditOp::Eq, [band, hz, db] (EditOp& op)
            {
                if (band >= (int) op.eq.size()) return;
                auto& b = op.eq[(size_t) band]; b.hz = std::round (hz); if (! eqIsCut (b)) b.gainDb = std::round (db * 10.0) / 10.0;
            }, false);
        }
        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragBand < 0) return;
            dragBand = -1; impl.dragging = false; impl.proc.endGesture(); impl.refresh();
        }
        Impl& impl; int dragBand = -1;
    };

    // ---------------------------------------------------------------------------------------------
    Impl (EditPage& o, ReflectionProcessor& p)
        : owner (o), proc (p), displayView (*this), eqGraph (*this),
          subPrev (IconButton::Prev, "Previous"), subNext (IconButton::Next, "Next")
    {
        auto button = [this] (juce::TextButton& b, const char* text, const char* tip, std::function<void()> fn)
        { b.setButtonText (text); b.setTooltip (tip); b.setTitle (tip); b.onClick = std::move (fn); owner.addAndMakeVisible (b); };

        owner.addAndMakeVisible (displayView);
        button (levelBtn, "Level", "Show the level envelope in dB", [this] { setSpectrogramView (false); });
        button (specBtn, "Spectrogram", "Show the spectrogram", [this] { setSpectrogramView (true); });
        button (zoomBtn, "Full", "Visible time range", [this] { zoomMenu(); });

        button (addBtn, "Add", "Add an edit to the end of the chain", [this] { addMenu(); });
        button (resetBtn, "Reset chain", "Remove all edits", [this]
        {
            sel = -1; subSel = 0;
            mutate ([] (ProjectState& s) { s.edit.ops.clear(); s.edit.keepLoudness = false; });
        });
        addBtn.setColour (juce::TextButton::buttonColourId, theme::accent); addBtn.setColour (juce::TextButton::textColourOffId, juce::Colours::black);

        owner.addAndMakeVisible (listView);
        listView.setViewedComponent (&listContent, false);
        listView.setScrollBarsShown (true, false); listView.setScrollBarThickness (8);
        listView.setTitle ("Edit chain");

        auto toggle = [this] (juce::ToggleButton& b, const char* text, const char* tip, std::function<void()> fn)
        { b.setButtonText (text); b.setTooltip (tip); b.setTitle (text); b.onClick = std::move (fn); owner.addAndMakeVisible (b); };
        toggle (keepTog, "Keep loudness", "Compensate the loudness change of the edits", [this]
        { const bool on = keepTog.getToggleState(); mutate ([on] (ProjectState& s) { s.edit.keepLoudness = on; }); });
        toggle (noiseTog, "Remove noise floor", "Replace the noise floor of a loaded or measured response by a clean decay", [this] { setNoiseRemoval (noiseTog.getToggleState()); });

        // controls of list-like operations (equalizer bands, envelope points)
        subPrev.frame = subNext.frame = true;
        subPrev.onClick = [this] { stepSub (-1); }; subNext.onClick = [this] { stepSub (1); };
        owner.addChildComponent (subPrev); owner.addChildComponent (subNext);
        button (subAdd, "Add", "Add a band or point", [this] { addSub(); });
        button (subDel, "Remove", "Remove the selected band or point", [this] { removeSub(); });
        button (typeBtn, "Peak", "Filter type of the selected band", [this] { typeMenu(); });
        toggle (bandOn, "On", "Switch the selected band on or off", [this]
        {
            const bool on = bandOn.getToggleState(); const int b = subSel;
            mutateSelected (EditOp::Eq, [b, on] (EditOp& op) { if (b < (int) op.eq.size()) op.eq[(size_t) b].enabled = on; }, true);
        });
        for (juce::Component* c : { (juce::Component*) &subAdd, (juce::Component*) &subDel, (juce::Component*) &typeBtn, (juce::Component*) &bandOn }) c->setVisible (false);
        owner.addChildComponent (eqGraph);

        analyser.onResult = [this] { if (requestedBuilt == nullptr) return; view = analyser.result(); displayView.repaint(); owner.repaint (displayArea); };
    }

    // ---- state helpers ----------------------------------------------------------------------------
    const EditOp* selectedOp() const { return sel >= 0 && sel < (int) st.edit.ops.size() ? &st.edit.ops[(size_t) sel] : nullptr; }

    void mutate (const std::function<void (ProjectState&)>& fn, bool undoable = true)
    {
        auto s = proc.getState(); fn (s);
        proc.setState (s, undoable);
        refresh();
    }
    /// Changes the selected operation (only when it still is of the expected kind).
    void mutateSelected (EditOp::Kind kind, const std::function<void (EditOp&)>& fn, bool undoable)
    {
        const int index = sel;
        mutate ([index, kind, &fn] (ProjectState& s)
        {
            if (index >= 0 && index < (int) s.edit.ops.size() && s.edit.ops[(size_t) index].kind == kind) fn (s.edit.ops[(size_t) index]);
        }, undoable);
    }

    void select (int index) { if (index == sel) return; sel = index; subSel = 0; refresh(); }

    void moveOp (int index, int delta)
    {
        const int other = index + delta;
        if (index < 0 || other < 0 || index >= (int) st.edit.ops.size() || other >= (int) st.edit.ops.size()) return;
        if (sel == index) sel = other; else if (sel == other) sel = index;
        mutate ([index, other] (ProjectState& s) { if (juce::jmax (index, other) < (int) s.edit.ops.size()) std::swap (s.edit.ops[(size_t) index], s.edit.ops[(size_t) other]); });
        scrollToSelection();
    }
    void removeOp (int index)
    {
        if (index < 0 || index >= (int) st.edit.ops.size()) return;
        if (sel > index || (sel == index && sel == (int) st.edit.ops.size() - 1)) --sel;
        subSel = 0;
        mutate ([index] (ProjectState& s) { if (index < (int) s.edit.ops.size()) s.edit.ops.erase (s.edit.ops.begin() + index); });
    }
    void addOp (EditOp::Kind kind)
    {
        if (st.edit.ops.size() >= 64) { theme::showMessage (&owner, "Edit chain is full", "A chain can hold up to 64 edits."); return; }
        const double seconds = view != nullptr ? view->totalSeconds : 0.0;
        sel = (int) st.edit.ops.size(); subSel = kind == EditOp::Eq ? 2 : 0;
        mutate ([kind, seconds] (ProjectState& s) { s.edit.ops.push_back (makeOp (kind, seconds)); });
        scrollToSelection();
    }
    void setNoiseRemoval (bool on)
    {
        if (on)
        {
            bool have = false;
            for (auto& op : st.edit.ops) have = have || op.kind == EditOp::NoiseFloorTail;
            if (! have && sel >= 0) ++sel;          // inserted in front: it works on the source
            mutate ([] (ProjectState& s)
            {
                bool found = false;
                for (auto& op : s.edit.ops) if (op.kind == EditOp::NoiseFloorTail) { op.enabled = true; found = true; }
                if (! found) s.edit.ops.insert (s.edit.ops.begin(), makeOp (EditOp::NoiseFloorTail, 0.0));
            });
        }
        else
        {
            int before = 0; bool selIsNoise = false;
            for (int i = 0; i < (int) st.edit.ops.size(); ++i)
                if (st.edit.ops[(size_t) i].kind == EditOp::NoiseFloorTail) { if (i < sel) ++before; if (i == sel) selIsNoise = true; }
            sel -= before; if (selIsNoise) subSel = 0;
            mutate ([] (ProjectState& s) { std::erase_if (s.edit.ops, [] (const EditOp& op) { return op.kind == EditOp::NoiseFloorTail; }); });
        }
    }

    void addMenu()
    {
        juce::PopupMenu m;
        auto sub = [&m] (const char* title, std::initializer_list<EditOp::Kind> kinds)
        {
            juce::PopupMenu s;
            for (auto k : kinds) s.addItem (1 + (int) k, kindInfo (k).name);
            m.addSubMenu (title, s);
        };
        sub ("Time", { EditOp::Trim, EditOp::Fade, EditOp::PreDelay, EditOp::RemovePreDelay, EditOp::Reverse });
        sub ("Decay", { EditOp::DecayScale, EditOp::BandDecay, EditOp::Tighten, EditOp::Gate, EditOp::Swell, EditOp::Envelope });
        sub ("Tone and level", { EditOp::Eq, EditOp::Darken, EditOp::Balance, EditOp::LessEarly, EditOp::Normalize, EditOp::StereoWidth });
        bool haveNoise = false;
        for (auto& op : st.edit.ops) haveNoise = haveNoise || op.kind == EditOp::NoiseFloorTail;
        m.addSeparator();
        m.addItem (1 + (int) EditOp::NoiseFloorTail, kindInfo (EditOp::NoiseFloorTail).name, st.source == IrSource::File && ! haveNoise);
        theme::showMenu (m, &addBtn, [this] (int r)
        {
            if (r < 1 || r > 1 + (int) EditOp::NoiseFloorTail) return;
            if (r == 1 + (int) EditOp::NoiseFloorTail) setNoiseRemoval (true); else addOp ((EditOp::Kind) (r - 1));
        });
    }

    // ---- bands / points ---------------------------------------------------------------------------
    int subCount() const
    {
        const auto* op = selectedOp();
        return op == nullptr ? 0 : (op->kind == EditOp::Eq ? (int) op->eq.size() : (op->kind == EditOp::Envelope ? (int) op->envelope.size() : 0));
    }
    void stepSub (int delta) { const int n = subCount(); if (n < 1) return; subSel = (subSel + delta + n) % n; refresh(); }
    void addSub()
    {
        const auto* op = selectedOp(); if (op == nullptr) return;
        if (op->kind == EditOp::Eq)
        {
            if (op->eq.size() >= 32) return;
            subSel = (int) op->eq.size();
            mutateSelected (EditOp::Eq, [] (EditOp& o) { o.eq.push_back ({ EqBand::Peak, 1000.0, 0.0, 1.0, true }); }, true);
        }
        else if (op->kind == EditOp::Envelope)
        {
            if (op->envelope.size() >= 64) return;       // more than enough for knob editing
            EnvelopePoint p; const auto& e = op->envelope;
            if (e.empty()) p = { 0.0, 0.0 };
            else if (subSel + 1 < (int) e.size()) p = { 0.5 * (e[(size_t) subSel].t + e[(size_t) subSel + 1].t), 0.5 * (e[(size_t) subSel].gainDb + e[(size_t) subSel + 1].gainDb) };
            else p = { juce::jmin (kMaxIrSeconds, e.back().t + 0.25), e.back().gainDb };
            const int at = e.empty() ? 0 : subSel + 1; subSel = at;
            mutateSelected (EditOp::Envelope, [p, at] (EditOp& o) { o.envelope.insert (o.envelope.begin() + juce::jlimit (0, (int) o.envelope.size(), at), p); }, true);
        }
    }
    void removeSub()
    {
        const auto* op = selectedOp(); const int n = subCount(), at = subSel;
        if (op == nullptr || at < 0 || at >= n) return;
        const auto kind = op->kind;
        if (subSel >= n - 1) subSel = juce::jmax (0, n - 2);
        mutateSelected (kind, [at, kind] (EditOp& o)
        {
            if (kind == EditOp::Eq && at < (int) o.eq.size()) o.eq.erase (o.eq.begin() + at);
            if (kind == EditOp::Envelope && at < (int) o.envelope.size()) o.envelope.erase (o.envelope.begin() + at);
        }, true);
    }
    void typeMenu()
    {
        const auto* op = selectedOp();
        if (op == nullptr || op->kind != EditOp::Eq || subSel >= (int) op->eq.size()) return;
        juce::PopupMenu m;
        for (int i = 0; i < 5; ++i) m.addItem (i + 1, eqTypeName (i), true, (int) op->eq[(size_t) subSel].type == i);
        const int band = subSel;
        theme::showMenu (m, &typeBtn, [this, band] (int r)
        {
            if (r < 1 || r > 5) return;
            mutateSelected (EditOp::Eq, [band, r] (EditOp& o) { if (band < (int) o.eq.size()) o.eq[(size_t) band].type = (EqBand::Type) (r - 1); }, true);
        });
    }

    // ---- display ----------------------------------------------------------------------------------
    void setSpectrogramView (bool on) { spectrogramView = on; refresh(); }
    void zoomMenu()
    {
        static const double ranges[] { 0.0, 2.0, 1.0, 0.5, 0.2, 0.1, 0.05 };
        juce::PopupMenu m;
        for (int i = 0; i < 7; ++i) m.addItem (i + 1, ranges[i] <= 0 ? juce::String ("Full length") : "First " + fmtTime (ranges[i]), true, zoom == ranges[i]);
        theme::showMenu (m, &zoomBtn, [this] (int r) { if (r >= 1 && r <= 7) { zoom = ranges[r - 1]; refresh(); } });
    }
    void updateDisplay()
    {
        const auto d = proc.getDisplay();
        building = d.building;
        levelBtn.setToggleState (! spectrogramView, juce::dontSendNotification); specBtn.setToggleState (spectrogramView, juce::dontSendNotification);
        zoomBtn.setButtonText (zoom <= 0 ? juce::String ("Full") : fmtTime (zoom));
        if (d.built == nullptr || ! d.built->valid())
        {
            if (requestedBuilt != nullptr || view != nullptr) { analyser.clear(); view.reset(); requestedBuilt.reset(); }
        }
        else if (d.built != requestedBuilt || zoom != requestedZoom || (spectrogramView && ! requestedSpec))
        {
            requestedBuilt = d.built; requestedZoom = zoom; requestedSpec = spectrogramView;
            analyser.request (d.built, zoom, spectrogramView);
        }
        displayView.repaint();
    }

    // ---- controls of the selected operation -------------------------------------------------------
    void rebuildControls (int kind)
    {
        knobs.clear(); slots.clear(); builtKind = kind;
        const bool eq = kind == (int) EditOp::Eq, env = kind == (int) EditOp::Envelope;
        subPrev.setVisible (eq || env); subNext.setVisible (eq || env); subAdd.setVisible (eq || env); subDel.setVisible (eq || env);
        typeBtn.setVisible (eq); bandOn.setVisible (eq); eqGraph.setVisible (eq);
        subAdd.setButtonText (eq ? "Add band" : "Add point");
        if (kind < 0) { layoutOp(); return; }
        slots = kindInfo (kind).slots;
        for (size_t i = 0; i < slots.size(); ++i)
        {
            const Slot s = slots[i];
            auto* k = knobs.add (new Knob (s.name, s.lo, s.hi, s.step, {}, Knob::Style::Rotary));
            if (s.mid != 0 && s.mid > s.lo && s.mid < s.hi) k->setSkewMid (s.mid);
            k->setDefault (s.def);
            k->setFormatter ([f = s.fmt] (double v) { return fmtValue (f, v); });
            k->onDragStart = [this] { dragging = true; proc.beginGesture(); };
            k->onDragEnd = [this]
            {   // refresh later: it may replace the knob that is calling us
                dragging = false; proc.endGesture();
                juce::MessageManager::callAsync ([page = juce::Component::SafePointer<EditPage> (&owner)] { if (page != nullptr) page->refresh(); });
            };
            k->onChange = [this, s] (double v)
            {
                const int sub = subSel;
                // a drag is one undo step (committed by endGesture); single changes are undoable on their own
                mutateSelected ((EditOp::Kind) builtKind, [s, v, sub] (EditOp& op) { if (auto* p = slotPtr (op, s.field, sub)) *p = fromUi (s, v); }, ! dragging);
            };
            owner.addAndMakeVisible (k);
        }
        layoutOp();
    }

    void syncControls()
    {
        const auto* op = selectedOp();
        if (op == nullptr || (int) op->kind != builtKind) return;
        EditOp copy = *op;
        for (int i = 0; i < knobs.size(); ++i)
        {
            const auto& s = slots[(size_t) i];
            auto* p = slotPtr (copy, s.field, subSel);
            bool enabled = p != nullptr;
            if (s.field == FEqGain && subSel < (int) op->eq.size() && eqIsCut (op->eq[(size_t) subSel])) enabled = false;
            knobs[i]->slider.setEnabled (enabled); knobs[i]->setAlpha (enabled ? 1.0f : 0.45f);
            if (p != nullptr) knobs[i]->setValue (toUi (s, *p));
        }
        const int n = subCount();
        if (op->kind == EditOp::Eq)
        {
            const bool have = subSel < n;
            typeBtn.setEnabled (have); bandOn.setEnabled (have);
            typeBtn.setButtonText (have ? eqTypeName ((int) op->eq[(size_t) subSel].type) : "Type");
            bandOn.setToggleState (have && op->eq[(size_t) subSel].enabled, juce::dontSendNotification);
            subAdd.setEnabled (n < 32);
            eqHz.clear();
            for (int i = 0; i < 160; ++i) eqHz.push_back (EqGraph::minHz * std::pow (EqGraph::maxHz / EqGraph::minHz, i / 159.0));
            eqCurve = eqResponseDb (op->eq, proc.currentSampleRate(), eqHz);
            if (eqCurve.size() != eqHz.size()) eqCurve.clear();
            eqGraph.repaint();
        }
        if (op->kind == EditOp::Envelope) subAdd.setEnabled (n < 64);
        subDel.setEnabled (n > 0); subPrev.setEnabled (n > 1); subNext.setEnabled (n > 1);
    }

    // ---- refresh / layout -------------------------------------------------------------------------
    void refresh()
    {
        st = proc.getState();
        const int n = (int) st.edit.ops.size();
        sel = n == 0 ? -1 : juce::jlimit (0, n - 1, sel);
        const int kind = sel >= 0 ? (int) st.edit.ops[(size_t) sel].kind : -1;
        subSel = juce::jlimit (0, juce::jmax (0, subCount() - 1), subSel);
        if (! dragging && kind != builtKind) rebuildControls (kind);

        while (rows.size() < n) listContent.addChildComponent (rows.add (new Row (*this, rows.size())));
        for (int i = 0; i < rows.size(); ++i)
        {
            auto* r = rows[i]; r->setVisible (i < n);
            if (i >= n) continue;
            r->enable.setToggleState (st.edit.ops[(size_t) i].enabled, juce::dontSendNotification);
            r->up.setEnabled (i > 0); r->down.setEnabled (i < n - 1);
            r->repaint();
        }
        if (n != laidOutRows) layoutRows();

        bool noise = false;
        for (auto& op : st.edit.ops) noise = noise || (op.kind == EditOp::NoiseFloorTail && op.enabled);
        keepTog.setToggleState (st.edit.keepLoudness, juce::dontSendNotification);
        keepTog.setEnabled (n > 0 || st.edit.keepLoudness);
        noiseTog.setToggleState (noise, juce::dontSendNotification);
        noiseTog.setEnabled (st.source == IrSource::File || noise);
        resetBtn.setEnabled (n > 0 || st.edit.keepLoudness);

        syncControls();
        updateDisplay();
        owner.repaint();
    }

    void layoutRows()
    {
        const int n = (int) st.edit.ops.size(), rowH = 38;
        laidOutRows = n;
        const int w = listView.getWidth() - (n * rowH > listView.getHeight() ? listView.getScrollBarThickness() + 2 : 0);
        listContent.setSize (juce::jmax (10, w), juce::jmax (1, n * rowH));
        for (int i = 0; i < rows.size(); ++i) rows[i]->setBounds (0, i * rowH, listContent.getWidth(), rowH - 2);
    }
    void scrollToSelection()
    {
        if (sel < 0) return;
        const int rowH = 38, top = sel * rowH, y = listView.getViewPositionY();
        if (top < y) listView.setViewPosition (0, top);
        else if (top + rowH > y + listView.getHeight()) listView.setViewPosition (0, top + rowH - listView.getHeight());
    }

    void layout()
    {
        auto r = owner.getLocalBounds();
        const int gap = 8;
        displayArea = r.removeFromTop (juce::jmax (150, juce::roundToInt (r.getHeight() * 0.44f)));
        r.removeFromTop (gap);
        chainArea = r.removeFromLeft (juce::jlimit (300, 430, juce::roundToInt (r.getWidth() * 0.36f)));
        r.removeFromLeft (gap);
        opArea = r;

        // display
        auto d = displayArea.reduced (10, 8);
        displayHead = d.removeFromTop (36);
        auto h = displayHead;
        zoomBtn.setBounds (h.removeFromRight (84)); h.removeFromRight (14);
        specBtn.setBounds (h.removeFromRight (118)); h.removeFromRight (4);
        levelBtn.setBounds (h.removeFromRight (76)); h.removeFromRight (10);
        displayHead = h;
        d.removeFromTop (6);
        displayView.setBounds (d);

        // chain
        auto c = chainArea.reduced (10, 8);
        chainHead = c.removeFromTop (36);
        auto ch = chainHead;
        resetBtn.setBounds (ch.removeFromRight (108)); ch.removeFromRight (6);
        addBtn.setBounds (ch.removeFromRight (76)); ch.removeFromRight (6);
        chainHead = ch;
        c.removeFromTop (6);
        auto foot = c.removeFromBottom (36);
        keepTog.setBounds (foot.removeFromLeft (foot.getWidth() * 43 / 100)); noiseTog.setBounds (foot);
        c.removeFromBottom (6);
        listArea = c;
        listView.setBounds (c);
        layoutRows();
        layoutOp();
    }

    void layoutOp()
    {
        auto o = opArea.reduced (10, 8);
        opHead = o.removeFromTop (36);
        o.removeFromTop (6);
        opBody = o;
        if (o.getWidth() < 40 || o.getHeight() < 40) return;
        const bool eq = builtKind == (int) EditOp::Eq, env = builtKind == (int) EditOp::Envelope;
        if (eq || env)
        {
            const int colW = juce::jlimit (260, 330, o.getWidth() * 44 / 100);
            juce::Rectangle<int> col;
            if (eq) { col = o.removeFromRight (colW); o.removeFromRight (12); eqGraph.setBounds (o); }
            else col = o.withSizeKeepingCentre (colW, o.getHeight());
            auto row = col.removeFromTop (36);
            subPrev.setBounds (row.removeFromLeft (36)); subNext.setBounds (row.removeFromRight (36));
            subLabel = row; col.removeFromTop (6);
            row = col.removeFromTop (36);
            if (eq)
            {
                typeBtn.setBounds (row.removeFromLeft (row.getWidth() * 40 / 100)); row.removeFromLeft (8);
                bandOn.setBounds (row.removeFromLeft (64));
                // add / remove share the next row
                col.removeFromTop (6); row = col.removeFromTop (36);
            }
            const int half = (row.getWidth() - 6) / 2;
            subAdd.setBounds (row.removeFromLeft (half)); row.removeFromLeft (6); subDel.setBounds (row);
            col.removeFromTop (4);
            const int n = knobs.size();
            if (n > 0)
            {
                const int kw = col.getWidth() / n, kh = juce::jmin (col.getHeight(), 124);
                auto ks = col.withSizeKeepingCentre (kw * n, kh);
                for (auto* k : knobs) k->setBounds (ks.removeFromLeft (kw).reduced (3, 0));
            }
            return;
        }
        const int n = knobs.size();
        if (n == 0) return;
        const int kw = juce::jmin (132, o.getWidth() / n), kh = juce::jmin (o.getHeight(), n > 4 ? 124 : 150);
        auto ks = o.withSizeKeepingCentre (kw * n, kh);
        for (auto* k : knobs) k->setBounds (ks.removeFromLeft (kw).reduced (n > 4 ? 2 : 8, 0));
    }

    void paint (juce::Graphics& g)
    {
        theme::panelBackground (g, displayArea); theme::panelBackground (g, chainArea); theme::panelBackground (g, opArea);

        // display header
        auto h = displayHead;
        drawPanelTitle (g, h.removeFromLeft (150), "Impulse response");
        juce::String info;
        if (view != nullptr)
        {
            info = fmtTime (view->totalSeconds) + "   " + juce::String (view->channels) + " ch   " + juce::String (view->sampleRate / 1000.0, 1) + " kHz   peak " + juce::String (view->peakDb, 1) + " dBFS";
            if (! st.edit.ops.empty()) { int on = 0; for (auto& op : st.edit.ops) on += op.enabled ? 1 : 0; info << "   " << on << (on == 1 ? " edit" : " edits"); }
        }
        g.setFont (theme::mono (12.0f));
        if (building) { g.setColour (theme::accent); g.drawText ("building...", h.removeFromRight (90), juce::Justification::centredRight); }
        g.setColour (theme::dim); g.drawFittedText (info, h, juce::Justification::centredLeft, 1, 0.8f);

        // chain
        drawPanelTitle (g, chainHead, "Edit chain");
        if (st.edit.ops.empty())
        {
            g.setColour (theme::bg.withAlpha (0.55f)); g.fillRoundedRectangle (listArea.toFloat(), 5.0f);
            g.setColour (theme::dim); g.setFont (theme::mono (12.5f));
            g.drawFittedText ("No edits yet.\nThe impulse response is used as it is built.", listArea.reduced (12, 8), juce::Justification::centred, 4);
        }

        // selected operation
        const auto* op = selectedOp();
        if (op == nullptr)
        {
            drawPanelTitle (g, opHead, "Edit");
            g.setColour (theme::dim); g.setFont (theme::mono (13.0f));
            g.drawFittedText ("Press ADD to trim, fade, equalize or reshape the impulse response.\nEdits are non-destructive: they are applied in order, and can be switched off, reordered or removed at any time.",
                              opBody.reduced (30, 10), juce::Justification::centred, 6);
            return;
        }
        const auto& info2 = kindInfo (op->kind);
        auto oh = opHead;
        g.setFont (theme::heading (18.0f));
        const juce::String title = juce::String (info2.name).toUpperCase();
        const int tw = (int) std::ceil (juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), title)) + 14;
        g.setColour (op->enabled ? theme::text : theme::dim); g.drawText (title, oh.removeFromLeft (juce::jmin (tw, oh.getWidth())), juce::Justification::centredLeft);
        g.setColour (theme::dim); g.setFont (theme::mono (12.0f));
        g.drawFittedText (juce::String (info2.help) + (op->enabled ? "" : "  (switched off)"), oh, juce::Justification::centredLeft, 2, 0.85f);

        if ((int) op->kind != builtKind) return;
        if (op->kind == EditOp::Eq || op->kind == EditOp::Envelope)
        {
            const int n = subCount();
            g.setColour (theme::text); g.setFont (theme::heading (15.0f));
            g.drawText (n == 0 ? juce::String (op->kind == EditOp::Eq ? "NO BANDS" : "NO POINTS")
                               : juce::String (op->kind == EditOp::Eq ? "BAND " : "POINT ") + juce::String (subSel + 1) + " / " + juce::String (n), subLabel, juce::Justification::centred);
        }
        else if (knobs.isEmpty())
        {
            g.setColour (theme::dim); g.setFont (theme::mono (13.0f));
            juce::String text = "This edit has no settings.";
            if (op->kind == EditOp::NoiseFloorTail && st.source != IrSource::File) text = "Only works on loaded or measured impulse responses.";
            g.drawFittedText (text, opBody.reduced (30, 10), juce::Justification::centred, 3);
        }
    }

    EditPage& owner; ReflectionProcessor& proc;
    ProjectState st;
    int sel = -1, subSel = 0, builtKind = -1, laidOutRows = -1;
    bool dragging = false;

    // display
    DisplayView displayView;
    juce::TextButton levelBtn, specBtn, zoomBtn;
    bool spectrogramView = false, building = false, requestedSpec = false;
    double zoom = 0, requestedZoom = 0;
    std::shared_ptr<const BuiltIr> requestedBuilt;
    std::shared_ptr<const ViewData> view;

    // chain
    juce::TextButton addBtn, resetBtn;
    juce::Viewport listView; juce::Component listContent; juce::OwnedArray<Row> rows;
    juce::ToggleButton keepTog, noiseTog;

    // selected operation
    juce::OwnedArray<Knob> knobs; std::vector<Slot> slots;
    EqGraph eqGraph; std::vector<double> eqHz, eqCurve;
    IconButton subPrev, subNext; juce::TextButton subAdd, subDel, typeBtn; juce::ToggleButton bandOn;

    juce::Rectangle<int> displayArea, chainArea, opArea, displayHead, chainHead, listArea, opHead, opBody, subLabel;
    Analyser analyser;      // last member: its thread stops before anything else is destroyed
};

// =================================================================================================
EditPage::EditPage (ReflectionProcessor& p) : Page (p), impl (std::make_unique<Impl> (*this, p)) { setTitle ("Edit"); }
EditPage::~EditPage() = default;
void EditPage::refresh() { impl->refresh(); }
void EditPage::paint (juce::Graphics& g) { impl->paint (g); }
void EditPage::resized() { impl->layout(); }
