#include "SpacePage.h"
struct SpacePage::Impl {};
SpacePage::SpacePage (ReflectionProcessor& p) : Page (p), impl (std::make_unique<Impl>()) {}
SpacePage::~SpacePage() = default;
void SpacePage::refresh() {}
void SpacePage::paint (juce::Graphics& g) { theme::panelBackground (g, getLocalBounds(), "Space"); }
void SpacePage::resized() {}
