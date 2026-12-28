// Design page: synthetic reverbs "by design" - method, presets, per-band decay graph and parameters.
#include "DesignPage.h"

using namespace cbr2;

namespace {
constexpr double kMinT60 = 0.05, kMaxT60 = 30.0;
constexpr int kNumMethods = 8;

struct MethodInfo { const char* name; const char* tagline; };
const MethodInfo kMethods[kNumMethods] {
    { "FDN",        "16-line feedback delay network with modulation" },
    { "Noise",      "Decaying band noise with an exact decay per band" },
    { "Modal",      "Damped resonances of a shoebox room" },
    { "Spring",     "Dispersive spring tank with chirps and drip" },
    { "Plate",      "Modal model of a thin steel plate" },
    { "Tape Echo",  "Feedback tape echo, the repeats follow the decay" },
    { "Chamber",    "Hard echo chamber: early pattern into a dense tail" },
    { "Impossible", "Non-physical shapes: reverse, gated, bloom, shimmer" } };

constexpr unsigned mFdn = 1, mNoise = 2, mModal = 4, mSpring = 8, mPlate = 16, mTape = 32, mChamber = 64, mImpossible = 128, mAll = 255;

enum class Field { Seconds, PreDelay, Size, Density, Diffusion, Modulation, Character, Character2, Brightness, Width };

double& fieldRef (DesignParams& d, Field f)
{
    switch (f)
    {
        case Field::Seconds:    return d.seconds;
        case Field::PreDelay:   return d.preDelayMs;
        case Field::Size:       return d.size;
        case Field::Density:    return d.density;
        case Field::Diffusion:  return d.diffusion;
        case Field::Modulation: return d.modulation;
        case Field::Character:  return d.character;
        case Field::Character2: return d.character2;
        case Field::Brightness: return d.brightness;
        case Field::Width:      break;
    }
    return d.width;
}

juce::String percent (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; }
juce::String fmtT60 (double t) { return juce::String (t, t < 9.995 ? 2 : 1); }
int impossibleShape (double character) { return juce::jlimit (0, 4, (int) (character * 5.0)); }

bool sameDesign (const DesignParams& a, const DesignParams& b)
{   // the seed is deliberately ignored: a preset with a new seed is still that preset
    auto eq = [] (double x, double y) { return std::abs (x - y) < 1.0e-6; };
    if (a.method != b.method) return false;
    for (int i = 0; i < kNumBands; ++i) if (! eq (a.t60[(size_t) i], b.t60[(size_t) i])) return false;
    return eq (a.seconds, b.seconds) && eq (a.preDelayMs, b.preDelayMs) && eq (a.size, b.size) && eq (a.density, b.density) && eq (a.diffusion, b.diffusion)
        && eq (a.modulation, b.modulation) && eq (a.brightness, b.brightness) && eq (a.width, b.width) && eq (a.character, b.character) && eq (a.character2, b.character2);
}

// ---------------------------------------------------------------------------------------------
/// Decay time per octave band: nine draggable points on a log time axis.
class DecayGraph final : public juce::Component
{
public:
    DecayGraph() { setTitle ("Decay time per octave band"); setMouseCursor (juce::MouseCursor::UpDownResizeCursor); }

    std::function<void()> onDragStart, onDragEnd;
    std::function<void (const BandArray&)> onChange;
    bool moveAll = false;

    bool isDragging() const { return dragBand >= 0; }
    void setValues (const BandArray& v) { if (v != values) { values = v; repaint(); } }
    void setMeasured (const BandArray& m, bool available) { if (available != hasMeasured || m != measured) { measured = m; hasMeasured = available; repaint(); } }

    void paint (juce::Graphics& g) override
    {
        const auto p = plot();
        g.setColour (theme::bg); g.fillRoundedRectangle (p.expanded (0.0f, 4.0f), 4.0f);

        static const double ticks[] { 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 30 };
        for (double t : ticks)
        {
            const float y = yOf (t);
            const bool major = t == 0.1 || t == 1 || t == 10;
            g.setColour (theme::line.withAlpha (major ? 0.9f : 0.45f)); g.drawHorizontalLine (juce::roundToInt (y), p.getX(), p.getRight());
            if (t == 0.05 || t == 30) continue;
            g.setColour (theme::dim); g.setFont (theme::mono (11.0f));
            g.drawText ((t < 1 ? juce::String (t, 1) : juce::String ((int) t)) + (t == 1 ? " s" : ""), juce::Rectangle<float> (0.0f, y - 8.0f, p.getX() - 6.0f, 16.0f), juce::Justification::centredRight);
        }
        static const char* const names[kNumBands] { "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k" };
        for (int b = 0; b < kNumBands; ++b)
        {
            const float x = xOf (b);
            g.setColour (theme::line.withAlpha (b == hoverBand || b == dragBand ? 1.0f : 0.45f)); g.drawVerticalLine (juce::roundToInt (x), p.getY(), p.getBottom());
            g.setColour (b == hoverBand || b == dragBand ? theme::text : theme::dim); g.setFont (theme::mono (11.0f));
            g.drawText (juce::String (names[b]) + (b == kNumBands - 1 ? " Hz" : ""), juce::Rectangle<float> (x - 34.0f, p.getBottom() + 7.0f, 68.0f, 14.0f), juce::Justification::centred);
        }

        if (hasMeasured)
        {   // what the analysis finds in the rendered impulse response
            juce::Path m; bool open = false;
            for (int b = 0; b < kNumBands; ++b)
            {
                const double t = measured[(size_t) b];
                if (t < kMinT60 || t > kMaxT60) { open = false; continue; }
                const juce::Point<float> pt (xOf (b), yOf (t));
                if (open) m.lineTo (pt); else m.startNewSubPath (pt);
                open = true;
                g.setColour (theme::accent2); g.fillEllipse (pt.x - 3.0f, pt.y - 3.0f, 6.0f, 6.0f);
            }
            g.setColour (theme::accent2.withAlpha (0.8f)); g.strokePath (m, juce::PathStrokeType (1.5f));
        }

        juce::Path curve;
        for (int b = 0; b < kNumBands; ++b) { const juce::Point<float> pt (xOf (b), yOf (values[(size_t) b])); if (b == 0) curve.startNewSubPath (pt); else curve.lineTo (pt); }
        juce::Path fill (curve);
        fill.lineTo (xOf (kNumBands - 1), p.getBottom()); fill.lineTo (xOf (0), p.getBottom()); fill.closeSubPath();
        g.setColour (theme::accent.withAlpha (0.13f)); g.fillPath (fill);
        g.setColour (theme::accent); g.strokePath (curve, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        for (int b = 0; b < kNumBands; ++b)
        {
            const float x = xOf (b), y = yOf (values[(size_t) b]);
            const bool hot = b == dragBand || b == hoverBand || (moveAll && (dragBand >= 0 || hoverBand >= 0));
            const float r = hot ? 9.0f : 7.0f;
            g.setColour (theme::panel); g.fillEllipse (x - r - 2.0f, y - r - 2.0f, 2.0f * r + 4.0f, 2.0f * r + 4.0f);
            g.setColour (theme::accent); g.fillEllipse (x - r, y - r, 2.0f * r, 2.0f * r);
            if (hot) { g.setColour (theme::text); g.drawEllipse (x - r, y - r, 2.0f * r, 2.0f * r, 1.5f); }
            const bool below = y - 28.0f < p.getY() - 4.0f;
            g.setColour (hot ? theme::text : theme::text.withAlpha (0.85f)); g.setFont (theme::mono (12.0f, hot));
            g.drawText (fmtT60 (values[(size_t) b]), juce::Rectangle<float> (x - 30.0f, below ? y + 12.0f : y - 28.0f, 60.0f, 16.0f), juce::Justification::centred);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override { setHover (plot().expanded (20.0f).contains (e.position) ? bandAt (e.position.x) : -1); }
    void mouseExit (const juce::MouseEvent&) override { setHover (-1); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        dragBand = bandAt (e.position.x);
        dragAll = moveAll || e.mods.isShiftDown();
        startValues = values; startY = e.position.y;
        // grabbing a point keeps it under the finger; a tap elsewhere in the column moves the point there
        const float py = yOf (values[(size_t) dragBand]);
        grabOffset = std::abs (py - e.position.y) <= 24.0f ? py - e.position.y : 0.0f;
        if (onDragStart) onDragStart();
        if (! dragAll && grabOffset == 0.0f) applyDrag (e);
        repaint();
    }
    void mouseDrag (const juce::MouseEvent& e) override { if (dragBand >= 0) applyDrag (e); }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragBand < 0) return;
        dragBand = -1;
        if (onDragEnd) onDragEnd();
        repaint();
    }

private:
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().withTrimmedLeft (46.0f).withTrimmedRight (10.0f).withTrimmedTop (10.0f).withTrimmedBottom (28.0f); }
    float xOf (int band) const { const auto p = plot(); return p.getX() + p.getWidth() * ((float) band + 0.5f) / (float) kNumBands; }
    float yOf (double t) const
    {
        const auto p = plot();
        const double n = std::log (juce::jlimit (kMinT60, kMaxT60, t) / kMinT60) / std::log (kMaxT60 / kMinT60);
        return p.getBottom() - (float) n * p.getHeight();
    }
    double timeAt (float y) const
    {
        const auto p = plot();
        const double n = juce::jlimit (0.0, 1.0, (double) (p.getBottom() - y) / juce::jmax (1.0f, p.getHeight()));
        return kMinT60 * std::pow (kMaxT60 / kMinT60, n);
    }
    int bandAt (float x) const { const auto p = plot(); return juce::jlimit (0, kNumBands - 1, (int) std::floor ((x - p.getX()) / juce::jmax (1.0f, p.getWidth()) * kNumBands)); }
    static double tidy (double t) { t = juce::jlimit (kMinT60, kMaxT60, t); return std::round (t * (t < 10.0 ? 100.0 : 10.0)) / (t < 10.0 ? 100.0 : 10.0); }
    void setHover (int b) { if (b != hoverBand) { hoverBand = b; repaint(); } }
    void applyDrag (const juce::MouseEvent& e)
    {
        BandArray v = values;
        if (dragAll)
        {   // the whole curve keeps its shape
            const double ratio = timeAt (e.position.y) / timeAt (startY);
            for (int b = 0; b < kNumBands; ++b) v[(size_t) b] = tidy (startValues[(size_t) b] * ratio);
        }
        else v[(size_t) dragBand] = tidy (timeAt (e.position.y + grabOffset));
        if (v == values) return;
        values = v; repaint();
        if (onChange) onChange (values);
    }

    BandArray values { 1, 1, 1, 1, 1, 1, 1, 1, 1 }, startValues {}, measured {};
    bool hasMeasured = false, dragAll = false;
    int dragBand = -1, hoverBand = -1;
    float startY = 0, grabOffset = 0;
};
} // namespace

// ---------------------------------------------------------------------------------------------
struct DesignPage::Impl final : public juce::ListBoxModel
{
    struct Param { Field field; unsigned methods; std::unique_ptr<Knob> knob; };

    Impl (DesignPage& pg, ReflectionProcessor& pr) : page (pg), proc (pr)
    {
        auto button = [this] (juce::TextButton& b, const juce::String& text, const juce::String& tip, std::function<void()> fn)
        {
            b.setButtonText (text); b.setTooltip (tip); b.setTitle (tip); b.onClick = std::move (fn); page.addAndMakeVisible (b);
        };
        button (spaceBtn, "Space simulation", "Back to the simulated space (the design is kept)", [this] { auto s = proc.getState(); if (s.source != IrSource::Space) { s.source = IrSource::Space; proc.setState (s); } });
        button (designBtn, "Use designed reverb", "Play the reverb designed on this page", [this] { if (proc.getState().source != IrSource::Design) edit ([] (ProjectState&) {}); });

        for (int i = 0; i < kNumMethods; ++i)
            button (methodBtn[i], kMethods[i].name, kMethods[i].tagline, [this, i] { edit ([i] (ProjectState& s) { s.design.method = (DesignMethod) i; }); });

        presetList.setModel (this); presetList.setRowHeight (36); presetList.setTitle ("Presets");
        presetList.setColour (juce::ListBox::backgroundColourId, theme::bg); presetList.setColour (juce::ListBox::outlineColourId, theme::line);
        presetList.getViewport()->setScrollBarThickness (10); presetList.getViewport()->setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::nonHover);
        page.addAndMakeVisible (presetList);

        graph.onDragStart = [this] { proc.beginGesture(); };
        graph.onDragEnd = [this] { proc.endGesture(); };
        graph.onChange = [this] (const BandArray& v) { edit ([v] (ProjectState& s) { s.design.t60 = v; }, false); };
        page.addAndMakeVisible (graph);
        button (allBtn, "All bands", "Drag the whole curve at once (or hold Shift)", [this] { graph.moveAll = ! graph.moveAll; allBtn.setToggleState (graph.moveAll, juce::dontSendNotification); });
        button (curveBtn, "Curve", "Set the shape of the decay curve", [this] { curveMenu(); });

        const DesignParams def;
        auto add = [this, &def] (Field f, unsigned methods, const char* caption, double lo, double hi, double step, std::function<juce::String (double)> fmt = percent)
        {
            Param p { f, methods, std::make_unique<Knob> (caption, lo, hi, step, "") };
            auto* k = p.knob.get();
            DesignParams d = def; k->setDefault (fieldRef (d, f)); k->setFormatter (std::move (fmt));
            k->onDragStart = [this] { proc.beginGesture(); };
            k->onDragEnd = [this] { proc.endGesture(); };
            k->onChange = [this, f] (double v)
            {
                if (f == Field::Seconds && v < kMinT60) v = 0.0;      // 0 = automatic
                if (f == Field::Character) character = v;
                edit ([f, v] (ProjectState& s) { fieldRef (s.design, f) = v; });
                if (f == Field::Character) for (auto& o : params) if (o.field == Field::Character2) o.knob->setValue (o.knob->value());   // its read-out depends on the shape
            };
            page.addChildComponent (*k);
            params.push_back (std::move (p));
            return k;
        };
        add (Field::Seconds, mAll, "Length", 0, kMaxIrSeconds, 0.01, [] (double v) { return v < kMinT60 ? juce::String ("auto") : juce::String (v, 2) + " s"; })->setSkewMid (3.0);
        add (Field::PreDelay, mAll, "Pre-delay", 0, 500, 0.1, [] (double v) { return juce::String (v, 1) + " ms"; })->setSkewMid (60.0);
        add (Field::Size, mFdn | mNoise | mChamber, "Size", 0, 1, 0.01);
        add (Field::Size, mModal, "Room size", 0, 1, 0.01, [] (double v) { return juce::String (juce::roundToInt (30.0 * std::pow (20000.0 / 30.0, v))) + juce::String::fromUTF8 (" m\xc2\xb3"); });
        add (Field::Size, mSpring, "Spring length", 0, 1, 0.01);
        add (Field::Size, mPlate, "Plate size", 0, 1, 0.01);
        add (Field::Size, mTape, "Echo time", 0, 1, 0.01, [] (double v) { return juce::String (juce::roundToInt (60.0 + 540.0 * v)) + " ms"; });
        add (Field::Density, mFdn | mNoise | mChamber, "Density", 0, 1, 0.01);
        add (Field::Density, mModal | mPlate, "Modes", 0, 1, 0.01);
        add (Field::Diffusion, mFdn | mNoise | mChamber, "Diffusion", 0, 1, 0.01);
        add (Field::Diffusion, mTape, "Smear", 0, 1, 0.01);
        add (Field::Modulation, mFdn, "Modulation", 0, 1, 0.01);
        add (Field::Character, mModal, "Proportions", 0, 1, 0.01, [] (double v) { return v < 0.34 ? juce::String ("compact") : (v < 0.67 ? juce::String ("medium") : juce::String ("long")); });
        add (Field::Character, mSpring, "Dispersion", 0, 1, 0.01);
        add (Field::Character, mPlate, "Thickness", 0, 1, 0.01, [] (double v) { return juce::String (0.3 * std::pow (1.0 / 0.3, v), 2) + " mm"; });
        add (Field::Character, mTape, "Wow & wear", 0, 1, 0.01);
        add (Field::Character, mImpossible, "Shape", 0, 1, 0.01, [] (double v)
        {
            static const char* const names[] { "reverse", "gated", "2-stage", "bloom", "shimmer" };
            return juce::String (names[impossibleShape (v)]);
        });
        add (Field::Character2, mModal, "To corner", 0, 1, 0.01);
        add (Field::Character2, mSpring, "High chirps", 0, 1, 0.01);
        add (Field::Character2, mPlate, "Pickup dist.", 0, 1, 0.01);
        add (Field::Character2, mTape, "Extra heads", 0, 1, 0.01);
        add (Field::Character2, mImpossible, "Amount", 0, 1, 0.01, [this] (double v)
        {
            if (impossibleShape (character) != 4) return percent (v);
            return v < 1.0 / 3.0 ? juce::String ("octaves") : (v > 2.0 / 3.0 ? juce::String ("fifths") : juce::String ("oct+5th"));
        });
        add (Field::Brightness, mAll, "Brightness", 0, 1, 0.01, [] (double v) { const double t = (v - 0.5) * 6.0; return (t > 0.004 ? "+" : "") + juce::String (t, 1) + " dB/oct"; });
        add (Field::Width, mAll, "Width", 0, 2, 0.01);

        button (seedBtn, "1", "Seed of the random pattern - tap to enter a number", [this]
        {
            theme::promptText (&page, "Seed (0 - 4294967295)", juce::String ((juce::int64) proc.getState().design.seed), [this] (juce::String text)
            {
                const auto t = text.trim();
                if (t.isEmpty() || ! t.containsOnly ("0123456789")) { theme::showMessage (&page, "Seed", "Please enter a whole number."); return; }
                const auto v = (uint64_t) juce::jlimit ((juce::int64) 0, (juce::int64) 0xFFFFFFFFll, t.substring (0, 12).getLargeIntValue());
                edit ([v] (ProjectState& s) { s.design.seed = v; });
            });
        });
        button (newSeedBtn, "New seed", "Another random pattern with the same settings", [this]
        {
            const auto cur = proc.getState().design.seed;
            uint64_t v = cur;
            while (v == cur) v = (uint64_t) juce::Random::getSystemRandom().nextInt (juce::Range<int> (1, 1000000));
            edit ([v] (ProjectState& s) { s.design.seed = v; });
        });
    }
    ~Impl() override { presetList.setModel (nullptr); }

    /// Every edit on this page also selects the designed reverb as the source.
    void edit (const std::function<void (ProjectState&)>& fn, bool undoable = true)
    {
        auto s = proc.getState();
        fn (s); s.source = IrSource::Design;
        proc.setState (s, undoable);
    }

    void curveMenu()
    {
        juce::PopupMenu m;
        m.addSectionHeader ("Shape around the 1 kHz decay");
        m.addItem (1, "Flat"); m.addItem (2, "Natural room"); m.addItem (3, "Warm (long bass)"); m.addItem (4, "Bright (plate-like)");
        m.addSeparator(); m.addItem (10, "All bands x 2"); m.addItem (11, "All bands x 0.5");
        theme::showMenu (m, &curveBtn, [this] (int r)
        {
            static const BandArray shapes[] { { 1, 1, 1, 1, 1, 1, 1, 1, 1 }, { 1.1, 1.1, 1.05, 1.0, 1.0, 0.9, 0.7, 0.48, 0.28 },
                                              { 1.9, 1.7, 1.4, 1.15, 1.0, 0.85, 0.62, 0.4, 0.22 }, { 0.9, 0.95, 1.0, 1.0, 1.0, 0.98, 0.92, 0.8, 0.62 } };
            edit ([r] (ProjectState& s)
            {
                auto& t = s.design.t60;
                const double mid = t[4], f = r == 10 ? 2.0 : 0.5;
                for (int b = 0; b < kNumBands; ++b)
                {
                    const double v = r >= 10 ? t[(size_t) b] * f : mid * shapes[juce::jlimit (0, 3, r - 1)][(size_t) b];
                    t[(size_t) b] = std::round (juce::jlimit (kMinT60, kMaxT60, v) * 100.0) / 100.0;
                }
            });
        });
    }

    // ---- presets of the current method -----------------------------------------------------
    int getNumRows() override { return (int) presetIdx.size(); }
    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool) override
    {
        if (row < 0 || row >= (int) presetIdx.size()) return;
        const auto& p = designPresets()[presetIdx[(size_t) row]];
        const bool current = row == currentPreset;
        if (current) { g.setColour (theme::panelHi); g.fillRect (0, 0, w, h - 1); g.setColour (theme::accent); g.fillRect (0, 0, 4, h - 1); }
        g.setColour (theme::line.withAlpha (0.6f)); g.fillRect (0, h - 1, w, 1);
        auto r = juce::Rectangle<int> (0, 0, w, h).reduced (12, 0);
        g.setColour (theme::dim); g.setFont (theme::mono (11.0f));
        g.drawText (juce::String (p.category), r.removeFromRight (76), juce::Justification::centredRight);
        g.setColour (current ? theme::accent : theme::text); g.setFont (theme::heading (16.0f));
        g.drawText (juce::String (p.name), r, juce::Justification::centredLeft);
    }
    void listBoxItemClicked (int row, const juce::MouseEvent&) override { applyPreset (row); }
    void returnKeyPressed (int row) override { applyPreset (row); }
    juce::String getNameForRow (int row) override { return row >= 0 && row < (int) presetIdx.size() ? juce::String (designPresets()[presetIdx[(size_t) row]].name) : juce::String(); }
    void applyPreset (int row)
    {
        if (row < 0 || row >= (int) presetIdx.size()) return;
        const auto preset = designPresets()[presetIdx[(size_t) row]];
        edit ([&preset] (ProjectState& s)
        {
            const double sr = s.design.sampleRate; const int ch = s.design.channels;
            s.design = preset.params; s.design.sampleRate = sr; s.design.channels = ch;
            s.name = preset.name; s.notes = preset.description;
        });
    }

    // ---- sync ------------------------------------------------------------------------------
    void refresh()
    {
        const auto s = proc.getState();
        const auto& d = s.design;
        const int m = juce::jlimit (0, kNumMethods - 1, (int) d.method);
        source = s.source; fileName = juce::String (s.fileName);
        spaceBtn.setToggleState (s.source == IrSource::Space, juce::dontSendNotification);
        designBtn.setToggleState (s.source == IrSource::Design, juce::dontSendNotification);
        designBtn.setButtonText (s.source == IrSource::Design ? "Designed reverb" : "Use designed reverb");
        for (int i = 0; i < kNumMethods; ++i) methodBtn[i].setToggleState (i == m, juce::dontSendNotification);

        if (m != method)
        {
            method = m;
            presetIdx.clear();
            const auto& all = designPresets();
            for (size_t i = 0; i < all.size(); ++i) if ((int) all[i].params.method == m) presetIdx.push_back (i);
            presetList.updateContent(); presetList.setVerticalPosition (0.0);
            layoutKnobs();
        }
        int cur = -1;
        for (size_t i = 0; i < presetIdx.size(); ++i) if (sameDesign (designPresets()[presetIdx[i]].params, d)) { cur = (int) i; break; }
        if (cur != currentPreset) { currentPreset = cur; if (cur >= 0 && presetList.getHeight() > 0) presetList.scrollToEnsureRowIsOnscreen (cur); }
        description = cur >= 0 ? juce::String (designPresets()[presetIdx[(size_t) cur]].description) : juce::String (kMethods[m].tagline) + ".";
        presetList.repaint();

        character = d.character;
        DesignParams copy = d;
        for (auto& p : params)
            if (! p.knob->slider.isMouseButtonDown())          // never fight the finger
                p.knob->setValue (fieldRef (copy, p.field));
        seedBtn.setButtonText (juce::String ((juce::int64) d.seed));

        if (! graph.isDragging()) graph.setValues (d.t60);
        const auto disp = proc.getDisplay();
        BandArray meas {}; bool have = false;
        if (s.source == IrSource::Design && ! disp.building && disp.metrics.octave.size() >= (size_t) kNumBands)
            for (int b = 0; b < kNumBands; ++b)
            {
                const auto& bm = disp.metrics.octave[(size_t) b];
                const double t = ! bm.valid ? 0.0 : (bm.t30 > 0 ? bm.t30 : bm.t20);
                meas[(size_t) b] = t; have = have || (t >= kMinT60 && t <= kMaxT60);
            }
        graph.setMeasured (meas, have);
        showMeasured = have;
        page.repaint();
    }

    // ---- layout ----------------------------------------------------------------------------
    void layoutKnobs()
    {
        std::vector<Knob*> visible;
        for (auto& p : params)
        {
            const bool on = method >= 0 && (p.methods & (1u << method)) != 0;
            p.knob->setVisible (on);
            if (on) visible.push_back (p.knob.get());
        }
        if (visible.empty() || knobArea.isEmpty()) return;
        auto r = knobArea;
        const int w = juce::jmin (118, r.getWidth() / (int) visible.size());
        for (auto* k : visible) k->setBounds (r.removeFromLeft (w).reduced (2, 0));
    }

    void resized()
    {
        auto r = page.getLocalBounds();
        const int gap = 8;
        modeArea = r.removeFromTop (52); r.removeFromTop (gap);
        {
            auto row = modeArea.reduced (8, 7);
            const int bw = juce::jlimit (120, 190, row.getWidth() / 6);
            spaceBtn.setBounds (row.removeFromLeft (bw)); row.removeFromLeft (6);
            designBtn.setBounds (row.removeFromLeft (bw + 20)); row.removeFromLeft (16);
            statusArea = row;
        }
        auto left = r.removeFromLeft (juce::jlimit (230, 300, r.getWidth() / 4)); r.removeFromLeft (gap);
        {
            const int rowH = juce::jlimit (36, 38, (left.getHeight() - 250) / 4);
            methodArea = left.removeFromTop (30 + 4 * rowH + 3 * 5 + 10); left.removeFromTop (gap);
            auto g = methodArea.reduced (10, 0).withTrimmedTop (30);
            const int cw = (g.getWidth() - 6) / 2;
            for (int i = 0; i < kNumMethods; ++i)
                methodBtn[i].setBounds (g.getX() + (i % 2) * (cw + 6), g.getY() + (i / 2) * (rowH + 5), cw, rowH);
            presetArea = left;
            auto p = presetArea.reduced (10, 0).withTrimmedTop (30).withTrimmedBottom (10);
            descriptionArea = p.removeFromBottom (44); p.removeFromBottom (4);
            presetList.setBounds (p);
            if (currentPreset >= 0) presetList.scrollToEnsureRowIsOnscreen (currentPreset);
        }
        paramArea = r.removeFromBottom (juce::jlimit (146, 176, r.getHeight() * 3 / 10)); r.removeFromBottom (gap);
        {
            auto p = paramArea.reduced (10, 0).withTrimmedTop (30).withTrimmedBottom (8);
            seedArea = p.removeFromRight (124); p.removeFromRight (10);
            auto sa = seedArea.withTrimmedLeft (12); sa.removeFromTop (18);
            const int bh = juce::jlimit (36, 40, (sa.getHeight() - 6) / 2);
            seedBtn.setBounds (sa.removeFromTop (bh)); sa.removeFromTop (6); newSeedBtn.setBounds (sa.removeFromTop (bh));
            knobArea = p;
            layoutKnobs();
        }
        graphArea = r;
        {
            auto g = graphArea.reduced (10, 0).withTrimmedTop (6).withTrimmedBottom (6);
            auto head = g.removeFromTop (38);
            curveBtn.setBounds (head.removeFromRight (86).withSizeKeepingCentre (86, 36)); head.removeFromRight (6);
            allBtn.setBounds (head.removeFromRight (104).withSizeKeepingCentre (104, 36)); head.removeFromRight (12);
            legendArea = head.withTrimmedLeft (190);
            graph.setBounds (g);
        }
    }

    void paint (juce::Graphics& g)
    {
        theme::panelBackground (g, modeArea);
        theme::panelBackground (g, methodArea, "Method");
        theme::panelBackground (g, presetArea, "Presets");
        theme::panelBackground (g, graphArea);
        theme::panelBackground (g, paramArea, "Parameters");

        // which source is playing
        const bool active = source == IrSource::Design;
        auto st = statusArea;
        const auto dot = st.removeFromLeft (12).withSizeKeepingCentre (10, 10).toFloat();
        g.setColour (active ? theme::good : theme::dim);
        if (active) g.fillEllipse (dot); else g.drawEllipse (dot.reduced (0.5f), 1.5f);
        st.removeFromLeft (8);
        auto top = st.removeFromTop (st.getHeight() / 2);
        g.setColour (active ? theme::text : theme::dim); g.setFont (theme::heading (16.0f));
        g.drawText (active ? "DESIGN MODE IS ACTIVE" : "DESIGN MODE IS OFF", top, juce::Justification::bottomLeft);
        g.setColour (theme::dim); g.setFont (theme::body (13.0f));
        const juce::String hint = active ? "The plugin plays the reverb designed on this page."
                                : (source == IrSource::File ? "Playing the loaded impulse response" + (fileName.isNotEmpty() ? " \"" + fileName + "\"" : juce::String()) + ". Any change here switches to the designed reverb."
                                                            : juce::String ("Playing the simulated space. Any change here switches to the designed reverb."));
        g.drawFittedText (hint, st, juce::Justification::topLeft, 1, 0.8f);

        // graph header
        auto gh = graphArea.reduced (12, 6).removeFromTop (38);
        g.setColour (theme::dim); g.setFont (theme::heading (14.0f)); g.drawText ("DECAY TIME PER BAND (T60)", gh, juce::Justification::centredLeft);
        auto lg = legendArea;
        g.setFont (theme::mono (11.0f));
        if (showMeasured && lg.getWidth() >= 190)
        {
            auto item = lg.removeFromRight (92);
            g.setColour (theme::accent2); g.fillEllipse (item.removeFromLeft (10).withSizeKeepingCentre (7, 7).toFloat());
            g.setColour (theme::dim); g.drawText ("measured", item.withTrimmedLeft (5), juce::Justification::centredLeft);
        }
        if (lg.getWidth() >= 80)
        {
            auto item = lg.removeFromRight (72);
            g.setColour (theme::accent); g.fillEllipse (item.removeFromLeft (10).withSizeKeepingCentre (9, 9).toFloat());
            g.setColour (theme::dim); g.drawText ("target", item.withTrimmedLeft (5), juce::Justification::centredLeft);
        }

        // parameters header: what the method is
        if (method >= 0)
        {
            g.setColour (theme::dim); g.setFont (theme::mono (11.0f));
            g.drawText (juce::String (kMethods[method].name).toUpperCase() + " - " + kMethods[method].tagline, paramArea.reduced (12, 6).removeFromTop (18).withTrimmedLeft (110), juce::Justification::centredRight);
        }
        g.setColour (theme::line); g.fillRect (seedArea.getX(), seedArea.getY() + 4, 1, seedArea.getHeight() - 8);
        g.setColour (theme::dim); g.setFont (theme::heading (13.0f));
        g.drawText ("SEED", seedArea.withTrimmedLeft (12).removeFromTop (16), juce::Justification::centred);

        g.setColour (currentPreset >= 0 ? theme::text.withAlpha (0.85f) : theme::dim); g.setFont (theme::body (13.0f));
        g.drawFittedText (description, descriptionArea, juce::Justification::topLeft, 3, 0.85f);
    }

    DesignPage& page; ReflectionProcessor& proc;
    juce::TextButton spaceBtn, designBtn, methodBtn[kNumMethods], allBtn, curveBtn, seedBtn, newSeedBtn;
    juce::ListBox presetList;
    DecayGraph graph;
    std::vector<Param> params;
    std::vector<size_t> presetIdx;
    int method = -1, currentPreset = -1;
    double character = 0.5;
    IrSource source = IrSource::Space; juce::String fileName, description;
    bool showMeasured = false;
    juce::Rectangle<int> modeArea, statusArea, methodArea, presetArea, descriptionArea, graphArea, legendArea, paramArea, knobArea, seedArea;
};

// ---------------------------------------------------------------------------------------------
DesignPage::DesignPage (ReflectionProcessor& p) : Page (p), impl (std::make_unique<Impl> (*this, p)) { impl->refresh(); }
DesignPage::~DesignPage() = default;
void DesignPage::refresh() { impl->refresh(); }
void DesignPage::paint (juce::Graphics& g) { impl->paint (g); }
void DesignPage::resized() { impl->resized(); }
