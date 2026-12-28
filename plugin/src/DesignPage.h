#pragma once
#include "Theme.h"
#include "Processor.h"

class DesignPage final : public Page
{
public:
    explicit DesignPage (ReflectionProcessor&);
    ~DesignPage() override;
    void refresh() override;
    void paint (juce::Graphics&) override;
    void resized() override;
private:
    struct Impl; std::unique_ptr<Impl> impl;
};
