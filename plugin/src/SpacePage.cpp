// Space page: the room seen from above and from the side. Source and listener are dragged directly,
// surfaces are clicked to choose their material, the first reflections are drawn as rays.
#include "SpacePage.h"

using namespace cbr2;

namespace {

const char* const kFaceNames[kNumFaces] { "Left wall", "Right wall", "Back wall", "Front wall", "Floor", "Ceiling" };
juce::String J (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); }

juce::Colour materialColour (const Material& m)
{   // absorbent = warm and dark, reflective = cool and light; rough surfaces a little greener
    double a = 0, sc = 0; for (int b = 2; b <= 6; ++b) { a += m.absorption[(size_t) b] / 5.0; sc += m.scattering[(size_t) b] / 5.0; }
    const float t = (float) std::sqrt (clampv (a, 0.0, 1.0));
    return juce::Colour (0xffaab4c4).interpolatedWith (juce::Colour (0xff8a4a2a), t).interpolatedWith (juce::Colour (0xff6fae7a), (float) clampv (sc * 0.35, 0.0, 0.35));
}

/// Bounce points of an image-source path, from the listener back to the source.
std::vector<Vec3> unfoldPath (const Vec3& size, const Vec3& listener, Vec3 image, int order)
{
    std::vector<Vec3> pts { listener }; Vec3 p = listener;
    for (int i = 0; i < order + 1; ++i)
    {
        const Vec3 d = image - p; double best = 1.0; int axis = -1; double plane = 0;
        for (int a = 0; a < 3; ++a)
        {
            if (std::abs (d[a]) < 1e-12) continue;
            const double wall = d[a] > 0 ? size[a] : 0.0, t = (wall - p[a]) / d[a];
            if (t > 1e-9 && t < best - 1e-9) { best = t; axis = a; plane = wall; }
        }
        if (axis < 0) break;
        p = p + d * best; pts.push_back (p);
        image.at (axis) = 2.0 * plane - image[axis];
    }
    pts.push_back (image);
    return pts;
}

} // namespace

// =====================================================================================================
class RoomView final : public juce::Component
{
public:
    enum class Kind { Top, Side };
    RoomView (Kind k, ReflectionProcessor& p) : kind (k), proc (p) { setTitle (k == Kind::Top ? "Room from above" : "Room from the side"); }

    std::function<void (int face)> onSurface;
    ProjectState state; std::shared_ptr<const RoomResponse> response; bool showPaths = true;

    void paint (juce::Graphics& g) override
    {
        theme::panelBackground (g, getLocalBounds(), kind == Kind::Top ? "Top view" : "Side view");
        layout();
        const auto& room = state.space.room; const auto faces = room.faces;
        const auto rr = roomRect();
        g.setColour (juce::Colour (0xff15181d)); g.fillRect (rr);
        // metre grid
        const double hm = horizontalMetres(), vm = verticalMetres();
        const double step = std::max (hm, vm) > 60 ? 10.0 : (std::max (hm, vm) > 24 ? 5.0 : 1.0);
        g.setColour (theme::line.withAlpha (0.45f));
        for (double x = step; x < hm; x += step) g.drawVerticalLine ((int) (rr.getX() + x * scale), rr.getY(), rr.getBottom());
        for (double y = step; y < vm; y += step) g.drawHorizontalLine ((int) (rr.getBottom() - y * scale), rr.getX(), rr.getRight());

        // surfaces: left, right, bottom, top edge of this view
        const int edgeFace[4] { kind == Kind::Top ? 0 : 2, kind == Kind::Top ? 1 : 3, kind == Kind::Top ? 2 : 4, kind == Kind::Top ? 3 : 5 };
        for (int e = 0; e < 4; ++e)
        {
            const auto strip = edgeRect (e); const auto& m = faces[(size_t) edgeFace[e]];
            g.setColour (materialColour (m).withAlpha (hoverEdge == e ? 1.0f : 0.85f)); g.fillRect (strip);
            g.setColour (theme::dim); g.setFont (theme::mono (10.5f));
            const auto label = J (m.name);
            if (e >= 2) g.drawText (label, strip.withHeight (14.0f).translated (0.0f, e == 2 ? 7.0f : -15.0f), juce::Justification::centred, true);
            else
            {
                juce::Graphics::ScopedSaveState ss (g);
                const auto c = strip.getCentre();
                g.addTransform (juce::AffineTransform::rotation (-juce::MathConstants<float>::halfPi, c.x, c.y));
                g.drawText (label, juce::Rectangle<float> (rr.getHeight(), 14.0f).withCentre ({ c.x, c.y + (e == 0 ? -11.0f : 11.0f) }), juce::Justification::centred, true);
            }
        }

        // reflection rays (from the last finished simulation)
        if (showPaths && response != nullptr && state.source == IrSource::Space && response->paths.size() > 1)
        {
            juce::Graphics::ScopedSaveState ss (g); g.reduceClipRegion (rr.toNearestInt());
            const auto& ps = response->paths; const double ref = std::max (1e-9, (double) ps[0].amplitude);
            int drawn = 0;
            for (size_t i = 1; i < ps.size() && drawn < 46; ++i)
            {
                const auto& p = ps[i]; if (p.order < 1 || p.order > 2) continue;
                double gain = p.amplitude / ref; for (int b = 3; b <= 5; ++b) gain *= std::exp (p.bandLog[(size_t) b] / 3.0);
                const float alpha = (float) clampv (gain * (p.order == 1 ? 1.1 : 0.6), 0.08, 0.85);
                const auto pts = unfoldPath (response->room.size, response->listenerPos, p.imagePos, p.order);
                juce::Path path; for (size_t k = 0; k < pts.size(); ++k) { const auto s = toScreen (pts[k]); if (k == 0) path.startNewSubPath (s); else path.lineTo (s); }
                g.setColour ((p.order == 1 ? theme::accent : theme::accent2).withAlpha (alpha));
                g.strokePath (path, juce::PathStrokeType (p.order == 1 ? 1.2f : 0.8f));
                ++drawn;
            }
            g.setColour (theme::text.withAlpha (0.8f));
            g.drawLine (juce::Line<float> (toScreen (response->source.position), toScreen (response->listenerPos)), 1.6f);
        }

        drawActor (g, false); drawActor (g, true);

        g.setColour (theme::dim); g.setFont (theme::mono (11.0f));
        const auto dims = kind == Kind::Top ? juce::String (room.size.x, 1) + " x " + juce::String (room.size.y, 1) + " m" : juce::String (room.size.y, 1) + " x " + juce::String (room.size.z, 1) + " m";
        g.drawText (dims, getLocalBounds().reduced (12, 8).removeFromTop (14), juce::Justification::centredRight);
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        layout(); const int h = hitActor (e.position) != None ? -1 : hitEdge (e.position);
        if (h != hoverEdge) { hoverEdge = h; repaint(); }
        setMouseCursor (hitActor (e.position) != None ? juce::MouseCursor::DraggingHandCursor : (h >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor));
    }
    void mouseExit (const juce::MouseEvent&) override { if (hoverEdge != -1) { hoverEdge = -1; repaint(); } }
    void mouseDown (const juce::MouseEvent& e) override
    {
        layout(); drag = hitActor (e.position);
        if (drag != None) { proc.beginGesture(); const auto c = toScreen (drag == Source || drag == SourceAim ? state.space.source.position : state.space.listener.position); grab = e.position - c; }
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (drag == None) return;
        auto s = proc.getState(); s.source = IrSource::Space;
        auto& pos = (drag == Source || drag == SourceAim) ? s.space.source.position : s.space.listener.position;
        if (drag == Source || drag == Listener)
        {
            const auto p = e.position - grab; const auto rr = roomRect(); const auto& sz = s.space.room.size;
            const double h = clampv ((double) (p.x - rr.getX()) / scale, 0.1, horizontalMetres() - 0.1), v = clampv ((double) (rr.getBottom() - p.y) / scale, 0.1, verticalMetres() - 0.1);
            if (kind == Kind::Top) { pos.x = std::min (h, sz.x - 0.1); pos.y = std::min (v, sz.y - 0.1); } else { pos.y = std::min (h, sz.y - 0.1); pos.z = std::min (v, sz.z - 0.1); }
        }
        else
        {
            const auto d = e.position - toScreen (pos);
            if (d.getDistanceFromOrigin() > 4.0f)
            {
                if (kind == Kind::Top)
                {
                    double yaw = std::atan2 ((double) d.x, (double) -d.y) * 180.0 / kPi;
                    if (! e.mods.isShiftDown()) yaw = std::round (yaw / 5.0) * 5.0;
                    (drag == SourceAim ? s.space.source.yawDeg : s.space.listener.yawDeg) = yaw;
                }
                else
                {
                    const double pitch = clampv (std::round (std::atan2 ((double) -d.y, (double) std::abs (d.x)) * 180.0 / kPi / 5.0) * 5.0, -90.0, 90.0);
                    (drag == SourceAim ? s.space.source.pitchDeg : s.space.listener.pitchDeg) = pitch;
                }
            }
        }
        proc.setState (s, true);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (drag != None) { proc.endGesture(); drag = None; return; }
        if (e.mouseWasClicked()) { const int edge = hitEdge (e.position); if (edge >= 0 && onSurface) onSurface (kind == Kind::Top ? edge : (edge == 0 ? 2 : edge == 1 ? 3 : edge == 2 ? 4 : 5)); }
    }

private:
    enum Hit { None, Source, Listener, SourceAim, ListenerAim };
    double horizontalMetres() const { return kind == Kind::Top ? state.space.room.size.x : state.space.room.size.y; }
    double verticalMetres() const { return kind == Kind::Top ? state.space.room.size.y : state.space.room.size.z; }
    void layout()
    {
        auto area = getLocalBounds().toFloat().reduced (30.0f); area.removeFromTop (16.0f);
        scale = std::max (1e-3, std::min (area.getWidth() / horizontalMetres(), area.getHeight() / verticalMetres()));
        const float w = (float) (horizontalMetres() * scale), h = (float) (verticalMetres() * scale);
        rect = { area.getCentreX() - w * 0.5f, area.getCentreY() - h * 0.5f, w, h };
    }
    juce::Rectangle<float> roomRect() const { return rect; }
    juce::Rectangle<float> edgeRect (int e) const
    {
        const float t = 6.0f;
        switch (e) { case 0: return { rect.getX() - t, rect.getY() - t, t, rect.getHeight() + 2 * t }; case 1: return { rect.getRight(), rect.getY() - t, t, rect.getHeight() + 2 * t };
                     case 2: return { rect.getX(), rect.getBottom(), rect.getWidth(), t }; default: return { rect.getX(), rect.getY() - t, rect.getWidth(), t }; }
    }
    int hitEdge (juce::Point<float> p) const
    {
        for (int e = 0; e < 4; ++e) { auto r = edgeRect (e); r = e < 2 ? r.expanded (12.0f, 0.0f) : r.expanded (0.0f, 12.0f); if (r.contains (p)) return e; }
        return -1;
    }
    juce::Point<float> toScreen (const Vec3& p) const
    {
        return kind == Kind::Top ? juce::Point<float> (rect.getX() + (float) (p.x * scale), rect.getBottom() - (float) (p.y * scale))
                                 : juce::Point<float> (rect.getX() + (float) (p.y * scale), rect.getBottom() - (float) (p.z * scale));
    }
    juce::Point<float> aimDir (bool listener) const
    {
        const double yaw = (listener ? state.space.listener.yawDeg : state.space.source.yawDeg) * kPi / 180.0, pitch = (listener ? state.space.listener.pitchDeg : state.space.source.pitchDeg) * kPi / 180.0;
        const Vec3 d { std::sin (yaw) * std::cos (pitch), std::cos (yaw) * std::cos (pitch), std::sin (pitch) };
        auto v = kind == Kind::Top ? juce::Point<float> ((float) d.x, (float) -d.y) : juce::Point<float> ((float) d.y, (float) -d.z);
        const float l = v.getDistanceFromOrigin(); return l > 0.05f ? v / std::max (l, 0.35f) : juce::Point<float>();
    }
    juce::Point<float> aimHandle (bool listener) const { return toScreen (listener ? state.space.listener.position : state.space.source.position) + aimDir (listener) * 34.0f; }
    Hit hitActor (juce::Point<float> p) const
    {
        if (p.getDistanceFrom (toScreen (state.space.source.position)) < 17.0f) return Source;
        if (p.getDistanceFrom (toScreen (state.space.listener.position)) < 17.0f) return Listener;
        if (p.getDistanceFrom (aimHandle (false)) < 14.0f) return SourceAim;
        if (p.getDistanceFrom (aimHandle (true)) < 14.0f) return ListenerAim;
        return None;
    }
    void drawActor (juce::Graphics& g, bool listener)
    {
        const auto col = listener ? theme::accent2 : theme::accent;
        const auto c = toScreen (listener ? state.space.listener.position : state.space.source.position);
        const auto d = aimDir (listener), h = aimHandle (listener);
        if (kind == Kind::Top)
        {   // radiation / pickup fan
            const float a = std::atan2 (d.x, -d.y), spread = listener ? 0.9f : 0.6f;
            juce::Path fan; fan.addPieSegment (c.x - 44.0f, c.y - 44.0f, 88.0f, 88.0f, a - spread, a + spread, 0.0f);
            g.setColour (col.withAlpha (0.13f)); g.fillPath (fan);
            if (! listener && state.space.stereoSource)
            {
                const double yaw = state.space.source.yawDeg * kPi / 180.0; const Vec3 right { std::cos (yaw), -std::sin (yaw), 0 };
                for (double sgn : { -1.0, 1.0 }) { const auto q = toScreen (state.space.source.position + right * (sgn * 0.5 * state.space.sourceWidth)); g.setColour (col); g.drawEllipse (q.x - 5.0f, q.y - 5.0f, 10.0f, 10.0f, 1.5f); }
            }
        }
        g.setColour (col); g.drawLine (juce::Line<float> (c, h), 2.0f);
        g.fillEllipse (h.x - 4.5f, h.y - 4.5f, 9.0f, 9.0f);
        g.setColour (theme::bg); g.fillEllipse (c.x - 12.0f, c.y - 12.0f, 24.0f, 24.0f);
        g.setColour (col); g.drawEllipse (c.x - 12.0f, c.y - 12.0f, 24.0f, 24.0f, 2.5f);
        g.setFont (theme::heading (13.0f)); g.drawText (listener ? "L" : "S", juce::Rectangle<float> (24.0f, 24.0f).withCentre (c), juce::Justification::centred);
    }

    Kind kind; ReflectionProcessor& proc;
    juce::Rectangle<float> rect; double scale = 10.0;
    Hit drag = None; juce::Point<float> grab; int hoverEdge = -1;
};

// =====================================================================================================
/// Nine bars: decay-time multiplier per octave band.
class DecayTrim final : public juce::Component
{
public:
    explicit DecayTrim (ReflectionProcessor& p) : proc (p) { setTitle ("Decay time per frequency band"); }
    BandArray values { 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat(); const float w = r.getWidth() / kNumBands;
        g.setFont (theme::mono (10.0f));
        static const char* const names[kNumBands] { "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k" };
        const float top = 14.0f, bottom = r.getHeight() - 14.0f, mid = (top + bottom) * 0.5f;
        for (int b = 0; b < kNumBands; ++b)
        {
            const auto col = r.withX (b * w).withWidth (w).reduced (3.0f, 0.0f);
            g.setColour (theme::panelHi); g.fillRoundedRectangle (col.withTop (top).withBottom (bottom), 3.0f);
            const float y = mid - (float) (std::log2 (values[(size_t) b]) / 2.0) * (bottom - top) * 0.5f;
            g.setColour (theme::accent.withAlpha (0.85f)); g.fillRoundedRectangle (col.withTop (std::min (y, mid)).withBottom (std::max (y, mid) + 2.0f), 2.0f);
            g.setColour (theme::dim); g.drawText (names[b], col.withTop (bottom).withHeight (14.0f), juce::Justification::centred);
            g.setColour (theme::text); g.drawText (juce::String (values[(size_t) b], 2), col.withHeight (top), juce::Justification::centred);
        }
        g.setColour (theme::line); g.drawHorizontalLine ((int) mid, 0.0f, r.getWidth());
    }
    void mouseDown (const juce::MouseEvent& e) override { proc.beginGesture(); mouseDrag (e); }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        const int b = clampv ((int) (e.position.x / (getWidth() / (float) kNumBands)), 0, kNumBands - 1);
        const float top = 14.0f, bottom = getHeight() - 14.0f, mid = (top + bottom) * 0.5f;
        double v = std::pow (2.0, clampv ((double) (mid - e.position.y) / ((bottom - top) * 0.5), -1.0, 1.0) * 2.0);
        if (std::abs (std::log2 (v)) < 0.06) v = 1.0;
        auto s = proc.getState(); s.source = IrSource::Space; s.space.room.decayTrim[(size_t) b] = v; proc.setState (s, true);
    }
    void mouseUp (const juce::MouseEvent&) override { proc.endGesture(); }
    void mouseDoubleClick (const juce::MouseEvent&) override { auto s = proc.getState(); s.space.room.decayTrim.fill (1.0); proc.setState (s); }
private:
    ReflectionProcessor& proc;
};

// =====================================================================================================
struct SpacePage::Impl
{
    Impl (SpacePage& o, ReflectionProcessor& p)
        : owner (o), proc (p), top (RoomView::Kind::Top, p), side (RoomView::Kind::Side, p), trim (p),
          kW ("Width", 1.5, 120, 0.1, "m", Knob::Style::Bar), kD ("Depth", 1.5, 120, 0.1, "m", Knob::Style::Bar), kH ("Height", 2.0, 40, 0.1, "m", Knob::Style::Bar),
          kFurn ("Furnishing", 0, 100, 1, "%", Knob::Style::Bar),
          kSrcZ ("Height", 0.1, 40, 0.05, "m", Knob::Style::Bar), kSrcYaw ("Direction", -180, 180, 1, "deg", Knob::Style::Bar), kSrcPitch ("Tilt", -90, 90, 1, "deg", Knob::Style::Bar),
          kSrcWidth ("Stereo width", 0.1, 20, 0.05, "m", Knob::Style::Bar),
          kLstZ ("Height", 0.1, 40, 0.05, "m", Knob::Style::Bar), kLstYaw ("Direction", -180, 180, 1, "deg", Knob::Style::Bar), kLstPitch ("Tilt", -90, 90, 1, "deg", Knob::Style::Bar),
          kAngle ("Mic angle", 0, 180, 1, "deg", Knob::Style::Bar), kSpacing ("Mic spacing", 0.0, 10.0, 0.01, "m", Knob::Style::Bar),
          kTemp ("Temperature", -20, 50, 0.5, "C", Knob::Style::Bar), kHum ("Humidity", 5, 100, 1, "%", Knob::Style::Bar)
    {
        o.addAndMakeVisible (top); o.addAndMakeVisible (side);
        top.onSurface = side.onSurface = [this] (int f) { materialMenu (f, nullptr); };
        static const char* const tabNames[4] { "Room", "Source", "Listener", "Air + decay" };
        for (int i = 0; i < 4; ++i) { tabs[i].setButtonText (tabNames[i]); tabs[i].onClick = [this, i] { section = i; owner.resized(); owner.refresh(); }; o.addAndMakeVisible (tabs[i]); }

        auto btn = [this] (juce::TextButton& b, const char* tip, std::function<void()> fn) { b.setTooltip (tip); b.setTitle (tip); b.onClick = std::move (fn); owner.addChildComponent (b); };
        btn (presetBtn, "Room type: size and materials of a typical room", [this] { presetMenu(); });
        for (int f = 0; f < kNumFaces; ++f) btn (faceBtn[f], kFaceNames[f], [this, f] { materialMenu (f, &faceBtn[f]); });
        btn (dirBtn, "How the source radiates sound", [this] { directivityMenu(); });
        btn (micBtn, "Microphone technique or binaural head", [this] { micMenu(); });
        btn (hrtfBtn, "Head used for binaural listening", [this] { hrtfMenu(); });
        btn (qualityBtn, "Simulation detail", [this] { qualityMenu(); });
        auto tog = [this] (juce::ToggleButton& b, const char* text, const char* tip, std::function<void (ProjectState&, bool)> fn) { b.setButtonText (text); b.setTooltip (tip); b.setTitle (tip); b.onClick = [this, &b, fn] { edit ([&] (ProjectState& s) { fn (s, b.getToggleState()); }); }; owner.addChildComponent (b); };
        tog (stereoTog, "Stereo source", "Left and right input are two sources in the room (true stereo)", [] (ProjectState& s, bool v) { s.space.stereoSource = v; });
        tog (modesTog, "Room modes", "Model the resonances of the room at low frequencies", [] (ProjectState& s, bool v) { s.space.modes = v; });
        tog (pathsTog, "Show reflections", "Draw the first reflections", [] (ProjectState&, bool) {});
        pathsTog.onClick = [this] { top.showPaths = side.showPaths = pathsTog.getToggleState(); top.repaint(); side.repaint(); };
        pathsTog.setToggleState (true, juce::dontSendNotification);

        kW.setSkewMid (10); kD.setSkewMid (10); kH.setSkewMid (6); kSrcZ.setSkewMid (2.5); kLstZ.setSkewMid (2.5); kSrcWidth.setSkewMid (2.0); kSpacing.setSkewMid (0.6);
        auto resize = [] (int axis) { return [axis] (ProjectState& s, double v)
        {   // keep source and listener at the same relative place
            auto& sz = s.space.room.size; const double k = v / std::max (0.1, sz[axis]);
            s.space.source.position.at (axis) *= k; s.space.listener.position.at (axis) *= k; sz.at (axis) = v;
        }; };
        bind (kW, resize (0)); bind (kD, resize (1)); bind (kH, resize (2));
        bind (kFurn, [] (ProjectState& s, double v) { s.space.room.furnishing = v / 100.0; });
        bind (kSrcZ, [] (ProjectState& s, double v) { s.space.source.position.z = v; });
        bind (kSrcYaw, [] (ProjectState& s, double v) { s.space.source.yawDeg = v; });
        bind (kSrcPitch, [] (ProjectState& s, double v) { s.space.source.pitchDeg = v; });
        bind (kSrcWidth, [] (ProjectState& s, double v) { s.space.sourceWidth = v; });
        bind (kLstZ, [] (ProjectState& s, double v) { s.space.listener.position.z = v; });
        bind (kLstYaw, [] (ProjectState& s, double v) { s.space.listener.yawDeg = v; });
        bind (kLstPitch, [] (ProjectState& s, double v) { s.space.listener.pitchDeg = v; });
        bind (kAngle, [] (ProjectState& s, double v) { s.space.micAngleDeg = v; });
        bind (kSpacing, [] (ProjectState& s, double v) { s.space.micSpacingM = v; });
        bind (kTemp, [] (ProjectState& s, double v) { s.space.room.air.temperatureC = v; });
        bind (kHum, [] (ProjectState& s, double v) { s.space.room.air.humidityPercent = v; });
        o.addChildComponent (trim);
        useRoomBtn.setButtonText ("Use this room"); useRoomBtn.onClick = [this] { edit ([] (ProjectState&) {}); }; o.addChildComponent (useRoomBtn);
    }

    void bind (Knob& k, std::function<void (ProjectState&, double)> apply)
    {
        owner.addChildComponent (k);
        k.onDragStart = [this] { proc.beginGesture(); };
        k.onDragEnd = [this] { proc.endGesture(); };
        k.onChange = [this, apply] (double v) { edit ([&] (ProjectState& s) { apply (s, v); }); };
    }
    /// Every change made on this page also selects the room as the sound source.
    void edit (const std::function<void (ProjectState&)>& fn) { auto s = proc.getState(); s.source = IrSource::Space; fn (s); proc.setState (s, true); }

    void presetMenu()
    {
        juce::PopupMenu m; int id = 1; for (auto& p : roomPresets()) m.addItem (id++, J (p.name));
        theme::showMenu (m, &presetBtn, [this] (int r)
        {
            if (r < 1 || r > (int) roomPresets().size()) return;
            const auto& p = roomPresets()[(size_t) (r - 1)];
            edit ([&] (ProjectState& s)
            {   // keep source and listener at the same relative place in the new room
                const Vec3 old = s.space.room.size; applyRoomPreset (s.space, p);
                for (int a = 0; a < 3; ++a) { const double k = s.space.room.size[a] / std::max (0.1, old[a]); if (a < 2) { s.space.source.position.at (a) *= k; s.space.listener.position.at (a) *= k; } }
                s.space.source.position.z = std::min (s.space.source.position.z, std::max (1.2, s.space.room.size.z * 0.6)); s.space.listener.position.z = std::min (s.space.listener.position.z, std::max (1.2, s.space.room.size.z * 0.6));
            });
            presetName = J (p.name);
        });
    }
    void materialMenu (int face, juce::Component* target)
    {
        const auto current = proc.getState().space.room.faces[(size_t) face].id;
        juce::PopupMenu m; m.addSectionHeader (kFaceNames[face]);
        std::vector<std::string> order; std::map<std::string, juce::PopupMenu> cats; const auto& lib = materialLibrary();
        for (size_t i = 0; i < lib.size(); ++i) { if (! cats.count (lib[i].category)) order.push_back (lib[i].category); cats[lib[i].category].addItem ((int) i + 1, J (lib[i].name), true, lib[i].id == current); }
        for (auto& c : order) m.addSubMenu (J (c), cats[c]);
        if (face < 4) { m.addSeparator(); m.addItem (9000, "Same material on all four walls"); }
        theme::showMenu (m, target != nullptr ? target : (juce::Component*) (face >= 4 ? &side : &top), [this, face] (int r)
        {
            const auto& lib2 = materialLibrary();
            if (r == 9000) edit ([&] (ProjectState& s) { for (int f = 0; f < 4; ++f) s.space.room.faces[(size_t) f] = s.space.room.faces[(size_t) face]; });
            else if (r >= 1 && r <= (int) lib2.size()) edit ([&] (ProjectState& s) { s.space.room.faces[(size_t) face] = lib2[(size_t) (r - 1)]; });
        });
    }
    void directivityMenu()
    {
        juce::PopupMenu m; int id = 1; const auto cur = proc.getState().space.source.directivity;
        for (auto& d : directivityList()) m.addItem (id++, J (d.name), true, d.id == cur);
        theme::showMenu (m, &dirBtn, [this] (int r) { if (r >= 1 && r <= (int) directivityList().size()) edit ([&] (ProjectState& s) { s.space.source.directivity = directivityList()[(size_t) (r - 1)].id; }); });
    }
    void micMenu()
    {
        juce::PopupMenu m; int id = 1; const auto cur = proc.getState().space.mic;
        for (auto& d : micArrayList()) m.addItem (id++, J (d.name), true, d.id == cur);
        theme::showMenu (m, &micBtn, [this] (int r)
        {
            if (r >= 1 && r <= (int) micArrayList().size()) edit ([&] (ProjectState& s) { s.space.mic = micArrayList()[(size_t) (r - 1)].id; s.space.micAngleDeg = s.space.micSpacingM = std::nan (""); });
        });
    }
    void hrtfMenu()
    {
        juce::PopupMenu m; const auto cur = proc.getState().space.hrtf; const auto user = proc.getBuilder().hrtf ("user");
        m.addItem (1, "KEMAR dummy head (measured)", true, cur == "kemar"); m.addItem (2, "Spherical head (model)", true, cur == "sphere");
        if (user != nullptr) m.addItem (3, J (user->name), true, cur == "user");
        m.addSeparator(); m.addItem (10, "Load your own head (SOFA file)...");
        theme::showMenu (m, &hrtfBtn, [this] (int r)
        {
            if (r >= 1 && r <= 3) edit ([&] (ProjectState& s) { s.space.hrtf = r == 1 ? "kemar" : (r == 2 ? "sphere" : "user"); });
            else if (r == 10)
            {
                chooser = std::make_unique<juce::FileChooser> ("SOFA file with head-related impulse responses", juce::File(), "*.sofa");
                chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
                {
                    const auto f = fc.getResult(); if (f == juce::File()) return;
                    juce::String err; if (! proc.loadHrtf (f, err)) theme::showMessage (&owner, "Cannot use this SOFA file", err);
                });
            }
        });
    }
    void qualityMenu()
    {
        juce::PopupMenu m; const int q = proc.getState().space.quality;
        m.addItem (1, "Draft (fastest)", true, q == 0); m.addItem (2, "Normal", true, q == 1); m.addItem (3, "High (slow, for the final result)", true, q == 2);
        theme::showMenu (m, &qualityBtn, [this] (int r) { if (r >= 1 && r <= 3) edit ([&] (ProjectState& s) { s.space.quality = r - 1; }); });
    }

    void layout (juce::Rectangle<int> area)
    {
        const int colW = juce::jlimit (330, 420, area.getWidth() * 36 / 100), gap = 8;
        auto col = area.removeFromRight (colW); area.removeFromRight (gap);
        const int sideH = juce::jlimit (120, 220, area.getHeight() * 34 / 100);
        side.setBounds (area.removeFromBottom (sideH)); area.removeFromBottom (gap); top.setBounds (area);
        panel = col;
        col.reduce (12, 10);
        auto tabRow = col.removeFromTop (36); const int tw = tabRow.getWidth() / 4;
        for (int i = 0; i < 4; ++i) tabs[i].setBounds (tabRow.removeFromLeft (i == 3 ? tabRow.getWidth() : tw).reduced (1, 0));
        col.removeFromTop (10);
        juce::Component* all[] { &presetBtn, &dirBtn, &micBtn, &hrtfBtn, &qualityBtn, &stereoTog, &modesTog, &pathsTog, &kW, &kD, &kH, &kFurn, &kSrcZ, &kSrcYaw, &kSrcPitch, &kSrcWidth, &kLstZ, &kLstYaw, &kLstPitch, &kAngle, &kSpacing, &kTemp, &kHum, &trim, &useRoomBtn };
        for (auto* c : all) c->setVisible (false);
        for (auto& b : faceBtn) b.setVisible (false);
        const int rowH = 44, btnH = 36;
        auto place = [] (juce::Component& c, juce::Rectangle<int> r) { c.setBounds (r); c.setVisible (true); };
        auto pair = [&] (juce::Component& a, juce::Component* b) { auto r = col.removeFromTop (rowH); col.removeFromTop (6); place (a, r.removeFromLeft ((r.getWidth() - 12) / 2)); r.removeFromLeft (12); if (b != nullptr) place (*b, r); };
        textArea = {};
        if (section == 0)
        {
            place (presetBtn, col.removeFromTop (btnH)); col.removeFromTop (8);
            pair (kW, &kD); pair (kH, &kFurn);
            labelY = col.getY(); col.removeFromTop (18);
            for (int row = 0; row < 3; ++row)
            {
                auto r = col.removeFromTop (btnH); col.removeFromTop (5);
                const int order[3][2] { { 0, 1 }, { 2, 3 }, { 4, 5 } };
                place (faceBtn[order[row][0]], r.removeFromLeft ((r.getWidth() - 8) / 2)); r.removeFromLeft (8); place (faceBtn[order[row][1]], r);
            }
            col.removeFromTop (4); textArea = col;
        }
        else if (section == 1)
        {
            place (dirBtn, col.removeFromTop (btnH)); col.removeFromTop (8);
            pair (kSrcYaw, &kSrcPitch); pair (kSrcZ, nullptr);
            auto r = col.removeFromTop (rowH); place (stereoTog, r.removeFromLeft ((r.getWidth() - 12) / 2)); r.removeFromLeft (12); place (kSrcWidth, r);
            col.removeFromTop (10); place (pathsTog, col.removeFromTop (btnH)); col.removeFromTop (6); textArea = col;
        }
        else if (section == 2)
        {
            place (micBtn, col.removeFromTop (btnH)); col.removeFromTop (8);
            pair (kAngle, &kSpacing); place (hrtfBtn, col.removeFromTop (btnH)); col.removeFromTop (8);
            pair (kLstYaw, &kLstPitch); pair (kLstZ, nullptr); textArea = col;
        }
        else
        {
            pair (kTemp, &kHum);
            auto r = col.removeFromTop (btnH); place (qualityBtn, r.removeFromLeft ((r.getWidth() - 12) / 2)); r.removeFromLeft (12); place (modesTog, r); col.removeFromTop (8);
            labelY = col.getY(); col.removeFromTop (18);
            place (trim, col.removeFromTop (juce::jmin (150, col.getHeight() - 40))); col.removeFromTop (6); textArea = col;
        }
        if (proc.getState().source != IrSource::Space && textArea.getHeight() > btnH) place (useRoomBtn, textArea.removeFromBottom (btnH));
    }

    void sync()
    {
        const auto s = proc.getState(); const auto d = proc.getDisplay(); const auto& sp = s.space;
        top.state = side.state = s; top.response = side.response = d.built != nullptr ? d.built->room : nullptr; top.repaint(); side.repaint();
        for (int i = 0; i < 4; ++i) tabs[i].setToggleState (i == section, juce::dontSendNotification);
        presetBtn.setButtonText (presetName.isEmpty() ? juce::String ("Room type...") : "Room type: " + presetName);
        kW.setValue (sp.room.size.x); kD.setValue (sp.room.size.y); kH.setValue (sp.room.size.z); kFurn.setValue (sp.room.furnishing * 100.0);
        static const char* const shortNames[kNumFaces] { "Left", "Right", "Back", "Front", "Floor", "Ceiling" };
        for (int f = 0; f < kNumFaces; ++f) faceBtn[f].setButtonText (juce::String (shortNames[f]) + ": " + J (sp.room.faces[(size_t) f].name));
        for (auto& dinfo : directivityList()) if (dinfo.id == sp.source.directivity) dirBtn.setButtonText ("Source: " + J (dinfo.name));
        kSrcZ.setValue (sp.source.position.z); kSrcYaw.setValue (wrapDeg (sp.source.yawDeg)); kSrcPitch.setValue (sp.source.pitchDeg); kSrcWidth.setValue (sp.sourceWidth);
        stereoTog.setToggleState (sp.stereoSource, juce::dontSendNotification); kSrcWidth.setEnabled (sp.stereoSource); kSrcWidth.setAlpha (sp.stereoSource ? 1.0f : 0.4f);
        kLstZ.setValue (sp.listener.position.z); kLstYaw.setValue (wrapDeg (sp.listener.yawDeg)); kLstPitch.setValue (sp.listener.pitchDeg);
        micDescription.clear();
        for (auto& m : micArrayList()) if (m.id == sp.mic)
        {
            micBtn.setButtonText ("Listener: " + J (m.name)); micDescription = J (m.description);
            kAngle.setValue (std::isfinite (sp.micAngleDeg) ? sp.micAngleDeg : m.defaultAngleDeg); kSpacing.setValue (std::isfinite (sp.micSpacingM) ? sp.micSpacingM : m.defaultSpacingM);
            kAngle.setEnabled (m.hasAngle); kAngle.setAlpha (m.hasAngle ? 1.0f : 0.4f); kSpacing.setEnabled (m.hasSpacing); kSpacing.setAlpha (m.hasSpacing ? 1.0f : 0.4f);
        }
        const bool bin = sp.mic == "binaural"; hrtfBtn.setEnabled (bin); hrtfBtn.setAlpha (bin ? 1.0f : 0.4f);
        const auto user = proc.getBuilder().hrtf ("user");
        hrtfBtn.setButtonText ("Head: " + (sp.hrtf == "sphere" ? juce::String ("Spherical model") : (sp.hrtf == "user" && user != nullptr ? J (user->name) : juce::String ("KEMAR"))));
        kTemp.setValue (sp.room.air.temperatureC); kHum.setValue (sp.room.air.humidityPercent);
        static const char* const qn[3] { "Draft", "Normal", "High" };
        qualityBtn.setButtonText (juce::String ("Quality: ") + qn[clampv (sp.quality, 0, 2)]); modesTog.setToggleState (sp.modes, juce::dontSendNotification);
        trim.values = sp.room.decayTrim; trim.repaint();

        // read-outs from the physics
        const auto st = shoeboxStats (sp.room.size, sp.room.effectiveFaces(), sp.room.air);
        const double dist = (sp.source.position - sp.listener.position).length();
        info.clear();
        if (s.source != IrSource::Space) info << (s.source == IrSource::Design ? "A designed reverb is playing." : "A loaded impulse response is playing.") << "\n";
        if (section == 0 || section == 3)
        {
            info << "Volume " << (st.volume < 100 ? juce::String (st.volume, 1) : juce::String (juce::roundToInt (st.volume))) << " m3   Surface " << juce::String (juce::roundToInt (st.surface)) << " m2\n";
            info << "RT60 (Eyring) " << juce::String (st.t60Mid, 2) << " s";
            if (d.built != nullptr && d.built->room != nullptr && s.source == IrSource::Space) info << "   traced " << juce::String (0.5 * (d.built->room->measuredT60[3] + d.built->room->measuredT60[4]), 2) << " s";
            info << "\nModes below " << juce::String (juce::roundToInt (st.schroederHz)) << " Hz   Critical distance " << juce::String (st.criticalDistance, 2) << " m";
        }
        else if (section == 1) info << "Distance to the listener " << juce::String (dist, 2) << " m (" << juce::String (dist / speedOfSound (sp.room.air) * 1000.0, 1) << " ms)\nDrag S in the views. Drag the small dot to aim.";
        else info << micDescription << "\nDrag L in the views. Drag the small dot to turn.";
        owner.repaint();
    }
    static double wrapDeg (double d) { d = std::fmod (d + 180.0, 360.0); if (d < 0) d += 360.0; return d - 180.0; }

    SpacePage& owner; ReflectionProcessor& proc;
    RoomView top, side; DecayTrim trim;
    juce::TextButton tabs[4], presetBtn, faceBtn[kNumFaces], dirBtn, micBtn, hrtfBtn, qualityBtn, useRoomBtn;
    juce::ToggleButton stereoTog, modesTog, pathsTog;
    Knob kW, kD, kH, kFurn, kSrcZ, kSrcYaw, kSrcPitch, kSrcWidth, kLstZ, kLstYaw, kLstPitch, kAngle, kSpacing, kTemp, kHum;
    int section = 0, labelY = 0; juce::Rectangle<int> panel, textArea; juce::String info, presetName, micDescription;
    std::unique_ptr<juce::FileChooser> chooser;
};

SpacePage::SpacePage (ReflectionProcessor& p) : Page (p) { impl = std::make_unique<Impl> (*this, p); refresh(); }
SpacePage::~SpacePage() = default;
void SpacePage::refresh() { impl->sync(); }
void SpacePage::resized() { impl->layout (getLocalBounds()); }
void SpacePage::paint (juce::Graphics& g)
{
    theme::panelBackground (g, impl->panel);
    g.setColour (theme::dim); g.setFont (theme::heading (13.0f));
    if (impl->section == 0) g.drawText ("SURFACES", impl->panel.reduced (12, 0).withY (impl->labelY).withHeight (16), juce::Justification::centredLeft);
    if (impl->section == 3) g.drawText ("DECAY TIME PER BAND (DOUBLE-CLICK TO RESET)", impl->panel.reduced (12, 0).withY (impl->labelY).withHeight (16), juce::Justification::centredLeft);
    g.setColour (theme::text.withAlpha (0.85f)); g.setFont (theme::mono (11.5f));
    g.drawFittedText (impl->info, impl->textArea, juce::Justification::topLeft, 6, 1.0f);
}
