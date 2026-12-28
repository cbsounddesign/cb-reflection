#include "EditPage.h"
struct EditPage::Impl {};
EditPage::EditPage (ReflectionProcessor& p) : Page (p), impl (std::make_unique<Impl>()) {}
EditPage::~EditPage() = default;
void EditPage::refresh() {}
void EditPage::paint (juce::Graphics& g) { theme::panelBackground (g, getLocalBounds(), "Edit"); }
void EditPage::resized() {}
