#pragma once
#include "Theme.h"
#include "Processor.h"

class ReflectionEditor final : public juce::AudioProcessorEditor, private juce::ChangeListener, private juce::Timer
{
public:
    explicit ReflectionEditor (ReflectionProcessor&);
    ~ReflectionEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void showPage (int index);          // 0 Space, 1 Edit, 2 Design, 3 Capture
    static constexpr int baseW = 1180, baseH = 760;
private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    struct Content; std::unique_ptr<Content> content;
    ReflectionProcessor& proc;
    CbLookAndFeel lnf;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReflectionEditor)
};
