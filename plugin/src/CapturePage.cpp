#include "CapturePage.h"
struct CapturePage::Impl {};
CapturePage::CapturePage (ReflectionProcessor& p) : Page (p), impl (std::make_unique<Impl>()) {}
CapturePage::~CapturePage() = default;
void CapturePage::refresh() {}
void CapturePage::paint (juce::Graphics& g) { theme::panelBackground (g, getLocalBounds(), "Capture"); }
void CapturePage::resized() {}
