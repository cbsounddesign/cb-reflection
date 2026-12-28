#include "Theme.h"
#include "BinaryData.h"

namespace {
juce::Typeface::Ptr oswald()   { static auto t = juce::Typeface::createSystemTypefaceFor (BinaryData::Oswald_ttf, BinaryData::Oswald_ttfSize); return t; }
juce::Typeface::Ptr monoReg()  { static auto t = juce::Typeface::createSystemTypefaceFor (BinaryData::SpaceMonoRegular_ttf, BinaryData::SpaceMonoRegular_ttfSize); return t; }
juce::Typeface::Ptr monoBold() { static auto t = juce::Typeface::createSystemTypefaceFor (BinaryData::SpaceMonoBold_ttf, BinaryData::SpaceMonoBold_ttfSize); return t; }

juce::Component* editorOf (juce::Component* c)
{
    while (c != nullptr) { if (dynamic_cast<juce::AudioProcessorEditor*> (c) != nullptr) return c; c = c->getParentComponent(); }
    return nullptr;
}

/// Modal overlay living inside the editor.
class Overlay final : public juce::Component
{
public:
    Overlay (juce::String t, juce::String msg, bool withEditor, juce::String initial, std::function<void (juce::String)> cb)
        : title (std::move (t)), message (std::move (msg)), onOk (std::move (cb)), hasEditor (withEditor)
    {
        setInterceptsMouseClicks (true, true); setWantsKeyboardFocus (true);
        if (hasEditor)
        {
            addAndMakeVisible (editor); editor.setText (initial); editor.setFont (theme::mono (15.0f)); editor.selectAll();
            editor.setColour (juce::TextEditor::backgroundColourId, theme::bg); editor.setColour (juce::TextEditor::textColourId, theme::text);
            editor.setColour (juce::TextEditor::outlineColourId, theme::line); editor.setColour (juce::TextEditor::focusedOutlineColourId, theme::accent);
            editor.onReturnKey = [this] { finish (true); }; editor.onEscapeKey = [this] { finish (false); };
            addAndMakeVisible (cancel); cancel.setButtonText ("Cancel"); cancel.onClick = [this] { finish (false); };
        }
        addAndMakeVisible (ok); ok.setButtonText ("OK"); ok.onClick = [this] { finish (true); };
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colours::black.withAlpha (0.6f));
        g.setColour (theme::panelHi); g.fillRoundedRectangle (box.toFloat(), 8.0f);
        g.setColour (theme::line); g.drawRoundedRectangle (box.toFloat(), 8.0f, 1.0f);
        g.setColour (theme::text); g.setFont (theme::heading (20.0f)); g.drawText (title, box.reduced (18, 12).removeFromTop (28), juce::Justification::centredLeft);
        if (message.isNotEmpty()) { g.setFont (theme::body (14.0f)); g.setColour (theme::dim); g.drawFittedText (message, box.reduced (18, 0).withTrimmedTop (46).withTrimmedBottom (56), juce::Justification::topLeft, 12); }
    }
    void resized() override
    {
        const int h = hasEditor ? 170 : juce::jlimit (150, 360, 120 + message.length() / 2);
        box = getLocalBounds().withSizeKeepingCentre (juce::jmin (460, getWidth() - 40), h);
        auto r = box.reduced (18, 14);
        auto buttons = r.removeFromBottom (36);
        ok.setBounds (buttons.removeFromRight (100)); buttons.removeFromRight (10);
        if (hasEditor) { cancel.setBounds (buttons.removeFromRight (100)); editor.setBounds (r.withTrimmedTop (44).removeFromTop (34)); editor.grabKeyboardFocus(); }
    }
    bool keyPressed (const juce::KeyPress& k) override { if (k == juce::KeyPress::escapeKey) { finish (false); return true; } if (k == juce::KeyPress::returnKey) { finish (true); return true; } return false; }
private:
    void finish (bool accept)
    {
        auto cb = std::move (onOk); const auto txt = editor.getText();
        juce::Component::SafePointer<Overlay> self (this);
        juce::MessageManager::callAsync ([self] { if (self != nullptr) delete self.getComponent(); });
        setVisible (false);
        if (accept && cb) cb (txt);
    }
    juce::String title, message; std::function<void (juce::String)> onOk; bool hasEditor;
    juce::TextEditor editor; juce::TextButton ok, cancel; juce::Rectangle<int> box;
};

void showOverlay (juce::Component* c, Overlay* o)
{
    if (auto* ed = editorOf (c)) { ed->addAndMakeVisible (o); o->setBounds (ed->getLocalBounds()); o->toFront (true); }
    else delete o;
}
}

namespace theme {
juce::Font heading (float size) { return juce::Font (juce::FontOptions (oswald()).withHeight (size)); }
juce::Font mono (float size, bool bold) { return juce::Font (juce::FontOptions (bold ? monoBold() : monoReg()).withHeight (size)); }
juce::Font body (float size) { return juce::Font (juce::FontOptions (monoReg()).withHeight (size)); }

void showMenu (juce::PopupMenu& menu, juce::Component* target, std::function<void (int)> onResult)
{
    auto opts = juce::PopupMenu::Options().withMinimumWidth (160).withStandardItemHeight (34);
    if (target != nullptr) { opts = opts.withTargetComponent (target); if (auto* ed = editorOf (target)) opts = opts.withParentComponent (ed); }
    menu.showMenuAsync (opts, [cb = std::move (onResult)] (int r) { if (r != 0 && cb) cb (r); });
}
void promptText (juce::Component* c, const juce::String& title, const juce::String& initial, std::function<void (juce::String)> onOk) { showOverlay (c, new Overlay (title, {}, true, initial, std::move (onOk))); }
void showMessage (juce::Component* c, const juce::String& title, const juce::String& text) { showOverlay (c, new Overlay (title, text, false, {}, {})); }
void panelBackground (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title)
{
    g.setColour (panel); g.fillRoundedRectangle (area.toFloat(), 6.0f);
    g.setColour (line); g.drawRoundedRectangle (area.toFloat().reduced (0.5f), 6.0f, 1.0f);
    if (title.isNotEmpty()) { g.setColour (dim); g.setFont (heading (14.0f)); g.drawText (title.toUpperCase(), area.reduced (12, 6).removeFromTop (18), juce::Justification::centredLeft); }
}
}

CbLookAndFeel::CbLookAndFeel()
{
    setColour (juce::ResizableWindow::backgroundColourId, theme::bg);
    setColour (juce::PopupMenu::backgroundColourId, theme::panelHi); setColour (juce::PopupMenu::textColourId, theme::text);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, theme::accent); setColour (juce::PopupMenu::highlightedTextColourId, juce::Colours::black);
    setColour (juce::PopupMenu::headerTextColourId, theme::dim);
    setColour (juce::ComboBox::backgroundColourId, theme::panelHi); setColour (juce::ComboBox::textColourId, theme::text); setColour (juce::ComboBox::outlineColourId, theme::line); setColour (juce::ComboBox::arrowColourId, theme::dim);
    setColour (juce::Label::textColourId, theme::text);
    setColour (juce::TextButton::buttonColourId, theme::panelHi); setColour (juce::TextButton::buttonOnColourId, theme::accent);
    setColour (juce::TextButton::textColourOffId, theme::text); setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    setColour (juce::Slider::thumbColourId, theme::accent); setColour (juce::Slider::trackColourId, theme::accent); setColour (juce::Slider::backgroundColourId, theme::line);
    setColour (juce::ToggleButton::textColourId, theme::text); setColour (juce::ToggleButton::tickColourId, theme::accent);
    setColour (juce::ScrollBar::thumbColourId, theme::line);
    setColour (juce::ListBox::backgroundColourId, theme::panel);
    setColour (juce::TextEditor::backgroundColourId, theme::bg); setColour (juce::TextEditor::textColourId, theme::text); setColour (juce::TextEditor::outlineColourId, theme::line);
}

juce::Typeface::Ptr CbLookAndFeel::getTypefaceForFont (const juce::Font& f) { return f.getTypefaceName() == juce::Font::getDefaultSansSerifFontName() ? (f.isBold() ? monoBold() : monoReg()) : LookAndFeel_V4::getTypefaceForFont (f); }
juce::Font CbLookAndFeel::getComboBoxFont (juce::ComboBox&) { return theme::body (14.0f); }
juce::Font CbLookAndFeel::getPopupMenuFont() { return theme::body (14.0f); }
juce::Font CbLookAndFeel::getLabelFont (juce::Label& l) { auto f = l.getFont(); return f.getHeight() > 0 ? theme::body (f.getHeight()) : theme::body (14.0f); }
juce::Font CbLookAndFeel::getTextButtonFont (juce::TextButton&, int h) { return theme::heading (juce::jmin (16.0f, h * 0.5f)); }

void CbLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s)
{
    const auto b = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (3.0f);
    const float r = juce::jmin (b.getWidth(), b.getHeight()) * 0.5f, cx = b.getCentreX(), cy = b.getCentreY(), ang = a0 + pos * (a1 - a0), th = juce::jmax (2.5f, r * 0.16f);
    juce::Path track; track.addCentredArc (cx, cy, r - th, r - th, 0, a0, a1, true);
    g.setColour (theme::line); g.strokePath (track, juce::PathStrokeType (th, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    // bipolar controls fill from the centre
    const bool bipolar = s.getMinimum() < 0 && s.getMaximum() > 0;
    const float from = bipolar ? a0 + (float) s.valueToProportionOfLength (0.0) * (a1 - a0) : a0;
    juce::Path val; val.addCentredArc (cx, cy, r - th, r - th, 0, juce::jmin (from, ang), juce::jmax (from, ang), true);
    g.setColour (s.isEnabled() ? s.findColour (juce::Slider::trackColourId) : theme::dim); g.strokePath (val, juce::PathStrokeType (th, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (theme::panelHi); g.fillEllipse (cx - (r - th * 2.1f), cy - (r - th * 2.1f), 2 * (r - th * 2.1f), 2 * (r - th * 2.1f));
    juce::Path p; p.addRoundedRectangle (-1.5f, -(r - th * 2.1f), 3.0f, (r - th * 2.1f) * 0.6f, 1.5f);
    g.setColour (theme::text); g.fillPath (p, juce::AffineTransform::rotation (ang).translated (cx, cy));
    if (s.hasKeyboardFocus (false)) { g.setColour (theme::accent2); g.drawEllipse (cx - r, cy - r, 2 * r, 2 * r, 1.0f); }
}

void CbLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float, float, juce::Slider::SliderStyle style, juce::Slider& s)
{
    if (style == juce::Slider::LinearVertical)
    {
        const float cx = x + w * 0.5f; g.setColour (theme::line); g.fillRoundedRectangle (cx - 2, (float) y, 4, (float) h, 2);
        const float zero = s.getMinimum() < 1.0 && s.getMaximum() > 1.0 ? (float) (y + h - s.valueToProportionOfLength (1.0) * h) : (float) (y + h);
        g.setColour (s.findColour (juce::Slider::trackColourId)); g.fillRoundedRectangle (cx - 2, juce::jmin (pos, zero), 4, std::abs (zero - pos), 2);
        g.setColour (theme::text); g.fillRoundedRectangle (cx - 9, pos - 4, 18, 8, 3);
        return;
    }
    const float cy = y + h * 0.5f;
    g.setColour (theme::line); g.fillRoundedRectangle ((float) x, cy - 2, (float) w, 4, 2);
    g.setColour (s.isEnabled() ? s.findColour (juce::Slider::trackColourId) : theme::dim); g.fillRoundedRectangle ((float) x, cy - 2, pos - x, 4, 2);
    g.setColour (theme::text); g.fillEllipse (pos - 7, cy - 7, 14, 14);
    if (s.hasKeyboardFocus (false)) { g.setColour (theme::accent2); g.drawEllipse (pos - 9, cy - 9, 18, 18, 1.0f); }
}

void CbLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool hi, bool down)
{
    const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    auto c = b.getToggleState() ? b.findColour (juce::TextButton::buttonOnColourId) : b.findColour (juce::TextButton::buttonColourId);
    if (down) c = c.brighter (0.2f); else if (hi) c = c.brighter (0.08f);
    if (! b.isEnabled()) c = c.withAlpha (0.4f);
    g.setColour (c); g.fillRoundedRectangle (r, 5.0f);
    g.setColour (b.hasKeyboardFocus (false) ? theme::accent2 : theme::line); g.drawRoundedRectangle (r, 5.0f, 1.0f);
}
void CbLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool)
{
    g.setFont (getTextButtonFont (b, b.getHeight()));
    g.setColour ((b.getToggleState() ? b.findColour (juce::TextButton::textColourOnId) : b.findColour (juce::TextButton::textColourOffId)).withAlpha (b.isEnabled() ? 1.0f : 0.4f));
    g.drawFittedText (b.getButtonText().toUpperCase(), b.getLocalBounds().reduced (6, 2), juce::Justification::centred, 1);
}
void CbLookAndFeel::drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& c)
{
    const juce::Rectangle<float> r (0.5f, 0.5f, w - 1.0f, h - 1.0f);
    g.setColour (theme::panelHi); g.fillRoundedRectangle (r, 5.0f);
    g.setColour (c.hasKeyboardFocus (true) ? theme::accent2 : theme::line); g.drawRoundedRectangle (r, 5.0f, 1.0f);
    juce::Path p; const float ax = w - 16.0f, ay = h * 0.5f; p.addTriangle (ax - 5, ay - 3, ax + 5, ay - 3, ax, ay + 4);
    g.setColour (theme::dim); g.fillPath (p);
}
void CbLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool, bool)
{
    const float h = (float) b.getHeight(), s = juce::jmin (20.0f, h - 6.0f);
    const juce::Rectangle<float> box (2.0f, (h - s) * 0.5f, s * 1.8f, s);
    g.setColour (b.getToggleState() ? theme::accent : theme::line); g.fillRoundedRectangle (box, s * 0.5f);
    g.setColour (theme::text); const float kx = b.getToggleState() ? box.getRight() - s + 2 : box.getX() + 2; g.fillEllipse (kx, box.getY() + 2, s - 4, s - 4);
    g.setColour (theme::text.withAlpha (b.isEnabled() ? 1.0f : 0.4f)); g.setFont (theme::body (13.5f));
    g.drawFittedText (b.getButtonText(), b.getLocalBounds().withTrimmedLeft ((int) (s * 1.8f) + 10), juce::Justification::centredLeft, 1);
    if (b.hasKeyboardFocus (false)) { g.setColour (theme::accent2); g.drawRoundedRectangle (box.expanded (2), s * 0.5f + 2, 1.0f); }
}

// ---------------------------------------------------------------------------------------------
Knob::Knob (const juce::String& c, double lo, double hi, double step, const juce::String& sfx, Style st) : caption (c), suffix (sfx), style (st)
{
    slider.setSliderStyle (st == Style::Rotary ? juce::Slider::RotaryHorizontalVerticalDrag : juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    slider.setRange (lo, hi, step);
    slider.setTitle (c); slider.setWantsKeyboardFocus (true);
    slider.onValueChange = [this] { updateText(); if (onChange) onChange (slider.getValue()); };
    slider.onDragStart = [this] { if (onDragStart) onDragStart(); };
    slider.onDragEnd = [this] { if (onDragEnd) onDragEnd(); };
    addAndMakeVisible (slider);
    updateText();
}
void Knob::setSkewMid (double mid) { slider.setSkewFactorFromMidPoint (mid); }
void Knob::setValue (double v) { slider.setValue (v, juce::dontSendNotification); updateText(); }
void Knob::updateText()
{
    const double v = slider.getValue();
    if (formatter) valueText = formatter (v);
    else
    {
        const double step = slider.getInterval();
        const int dec = step >= 1.0 ? 0 : (step >= 0.1 ? 1 : 2);
        valueText = juce::String (v, dec) + (suffix.isNotEmpty() ? " " + suffix : juce::String());
    }
    repaint();
}
void Knob::resized()
{
    auto r = getLocalBounds();
    if (style == Style::Rotary) { r.removeFromTop (16); r.removeFromBottom (16); slider.setBounds (r); }
    else { r.removeFromTop (r.getHeight() / 2); slider.setBounds (r); }
}
void Knob::paint (juce::Graphics& g)
{
    auto r = getLocalBounds();
    if (style == Style::Rotary)
    {
        g.setColour (theme::dim); g.setFont (theme::heading (13.0f)); g.drawText (caption.toUpperCase(), r.removeFromTop (16), juce::Justification::centred);
        g.setColour (theme::text); g.setFont (theme::mono (12.0f)); g.drawText (valueText, r.removeFromBottom (16), juce::Justification::centred);
    }
    else
    {
        auto top = r.removeFromTop (r.getHeight() / 2);
        g.setColour (theme::dim); g.setFont (theme::heading (13.0f)); g.drawText (caption.toUpperCase(), top, juce::Justification::centredLeft);
        g.setColour (theme::text); g.setFont (theme::mono (12.0f)); g.drawText (valueText, top, juce::Justification::centredRight);
    }
}
