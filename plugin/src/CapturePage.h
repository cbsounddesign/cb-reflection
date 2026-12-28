#pragma once
#include "Theme.h"
#include "Processor.h"

class CapturePage final : public Page
{
public:
    explicit CapturePage (ReflectionProcessor&);
    ~CapturePage() override;
    void refresh() override;
    void paint (juce::Graphics&) override;
    void resized() override;
private:
    struct Impl; std::unique_ptr<Impl> impl;
};
