// Shared look, fonts and small widgets for all pages. Everything scales with the editor and is
// sized for touch (minimum hit target 36 px at 100 %).
#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <functional>

namespace theme {
const juce::Colour bg       { 0xff121418 };
const juce::Colour panel    { 0xff1b1e24 };
const juce::Colour panelHi  { 0xff242830 };
const juce::Colour line     { 0xff323844 };
const juce::Colour text     { 0xffecebe6 };
const juce::Colour dim      { 0xff8d94a1 };
const juce::Colour accent   { 0xffff7a2f };   // source, primary actions
const juce::Colour accent2  { 0xff3fc7b4 };   // listener, secondary
const juce::Colour warn     { 0xffe5484d };
const juce::Colour good     { 0xff5bd27a };

juce::Font heading (float size);              // Oswald
juce::Font mono (float size, bool bold = false);   // Space Mono
juce::Font body (float size);

/// Popup menus must stay inside the plugin window (required for AUv3).
void showMenu (juce::PopupMenu& menu, juce::Component* target, std::function<void (int)> onResult);
/// In-window text prompt (no native dialogs). Calls back with the entered text, or not at all on cancel.
void promptText (juce::Component* anyChildOfEditor, const juce::String& title, const juce::String& initial, std::function<void (juce::String)> onOk);
/// In-window message.
void showMessage (juce::Component* anyChildOfEditor, const juce::String& title, const juce::String& text);
void panelBackground (juce::Graphics&, juce::Rectangle<int> area, const juce::String& title = {});
}

class CbLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    CbLookAndFeel();
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos, float startAngle, float endAngle, juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float minPos, float maxPos, juce::Slider::SliderStyle, juce::Slider&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool, bool) override;
    void drawComboBox (juce::Graphics&, int w, int h, bool down, int, int, int, int, juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    juce::Font getPopupMenuFont() override;
    juce::Font getLabelFont (juce::Label&) override;
    juce::Font getTextButtonFont (juce::TextButton&, int) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool, bool) override;
    juce::Typeface::Ptr getTypefaceForFont (const juce::Font&) override;
};

/// Labelled parameter control: caption, rotary or horizontal slider, value read-out.
/// Reports drags as gestures so a whole drag becomes one undo step.
class Knob final : public juce::Component
{
public:
    enum class Style { Rotary, Bar };
    Knob (const juce::String& caption, double minValue, double maxValue, double step, const juce::String& suffix, Style = Style::Rotary);
    void setSkewMid (double midValue);
    void setValue (double v);                               // no callback
    double value() const { return slider.getValue(); }
    void setFormatter (std::function<juce::String (double)> f) { formatter = std::move (f); updateText(); }
    void setDefault (double v) { slider.setDoubleClickReturnValue (true, v); }
    std::function<void (double)> onChange;                  // during drags and on single changes
    std::function<void()> onDragStart, onDragEnd;
    void resized() override;
    void paint (juce::Graphics&) override;
    juce::Slider slider;
private:
    void updateText();
    juce::String caption, suffix; Style style;
    juce::String valueText;
    std::function<juce::String (double)> formatter;
};

class ReflectionProcessor;
/// Base class of the four pages.
class Page : public juce::Component
{
public:
    explicit Page (ReflectionProcessor& p) : proc (p) {}
    /// Called on the message thread whenever the project state, the built IR or capture status changed.
    virtual void refresh() = 0;
protected:
    ReflectionProcessor& proc;
};
