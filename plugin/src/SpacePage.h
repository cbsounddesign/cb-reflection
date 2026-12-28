#pragma once
#include "Theme.h"
#include "Processor.h"

class SpacePage final : public Page
{
public:
    explicit SpacePage (ReflectionProcessor&);
    ~SpacePage() override;
    void refresh() override;
    void paint (juce::Graphics&) override;
    void resized() override;
private:
    struct Impl; std::unique_ptr<Impl> impl;
};
