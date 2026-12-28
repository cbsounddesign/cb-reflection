#pragma once
#include "Theme.h"
#include "Processor.h"

class EditPage final : public Page
{
public:
    explicit EditPage (ReflectionProcessor&);
    ~EditPage() override;
    void refresh() override;
    void paint (juce::Graphics&) override;
    void resized() override;
private:
    struct Impl; std::unique_ptr<Impl> impl;
};
