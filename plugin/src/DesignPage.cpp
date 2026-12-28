#include "DesignPage.h"
struct DesignPage::Impl {};
DesignPage::DesignPage (ReflectionProcessor& p) : Page (p), impl (std::make_unique<Impl>()) {}
DesignPage::~DesignPage() = default;
void DesignPage::refresh() {}
void DesignPage::paint (juce::Graphics& g) { theme::panelBackground (g, getLocalBounds(), "Design"); }
void DesignPage::resized() {}
