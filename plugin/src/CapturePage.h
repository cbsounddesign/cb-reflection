// Capture page: guided impulse-response measurement with exponential sine sweeps.
// Setup (sweep, repeats, true stereo, latency + microphone calibration) | level check + start |
// result (decay plot, quality, ISO 3382 table, export).
//
// Files are written without native dialogs (works in sandboxed AUv3 hosts) into
//   <user documents>/CB Reflection 2/Captures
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
    void visibilityChanged() override;
    /// Folder that receives exported impulse responses, raw takes and metric tables.
    static juce::File captureFolder();
private:
    struct Impl; std::unique_ptr<Impl> impl;
};
