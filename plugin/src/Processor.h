// CB Reflection 2 – audio processor. Owns the project state (with undo and A/B), the background IR
// builder and the realtime convolution. The audio thread never allocates, locks or frees.
#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "cbr2/project.h"
#include "cbr2/convolver.h"
#include "cbr2/analysis.h"
#include "cbr2/capture.h"
#include "cbr2/audiofile.h"

class ReflectionProcessor final : public juce::AudioProcessor, private juce::Thread, private juce::AudioProcessorValueTreeState::Listener
{
public:
    ReflectionProcessor();
    ~ReflectionProcessor() override;

    // ---- juce::AudioProcessor -------------------------------------------------------------
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "CB Reflection 2"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return tailSeconds.load(); }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // ---- project state (message thread) ---------------------------------------------------
    cbr2::ProjectState getState() const;
    /// Replace the state and rebuild. undoable = false while dragging (call commitGesture() at the end).
    void setState (const cbr2::ProjectState&, bool undoable = true);
    void beginGesture();
    void endGesture();
    bool canUndo() const; bool canRedo() const;
    void undo(); void redo();
    int abSlot() const { return slot; }
    void switchAB();
    void copyToOtherSlot();

    // ---- impulse responses ----------------------------------------------------------------
    struct Display
    {
        std::shared_ptr<const cbr2::BuiltIr> built;
        cbr2::IrMetrics metrics;
        bool building = false;
        int revision = 0;
    };
    Display getDisplay() const;
    bool loadIrFile (const juce::File&, juce::String& error);
    void setFileIr (cbr2::AudioBuffer ir, const juce::String& name);
    std::shared_ptr<const cbr2::AudioBuffer> getFileIr() const;
    bool exportIr (const juce::File&, cbr2::WavFormat, juce::String& error) const;
    cbr2::IrBuilder& getBuilder() { return builder; }
    bool loadHrtf (const juce::File&, juce::String& error);

    // ---- scenes ---------------------------------------------------------------------------
    juce::File userSceneFolder() const;
    juce::Array<juce::File> userScenes() const;
    bool saveUserScene (const juce::String& name, juce::String& error);
    bool loadSceneFile (const juce::File&, juce::String& error);

    // ---- preview player -------------------------------------------------------------------
    void setPreviewSound (std::shared_ptr<const cbr2::AudioBuffer> sound, const juce::String& name);
    juce::String previewName() const { return previewSoundName; }
    void setPreviewPlaying (bool);
    bool isPreviewPlaying() const { return previewPlaying.load(); }
    std::atomic<bool> previewLoop { true }, previewDry { false }, loudnessMatch { false };
    double previewProgress() const;

    // ---- capture --------------------------------------------------------------------------
    enum class CaptureState { Idle, NoiseCheck, Running, Processing, Done, Failed };
    struct CaptureSettings { cbr2::SweepSpec sweep; int repeats = 1; bool trueStereo = false; bool loopbackCalibration = false; int inputChannels = 1; };
    bool startCapture (const CaptureSettings&);
    void cancelCapture();
    CaptureState captureState() const { return capState.load(); }
    double captureProgress() const;
    struct CaptureResult { cbr2::AudioBuffer ir; std::vector<cbr2::AudioBuffer> rawTakes; double thdPercent = 0, peakToNoiseDb = 0, noiseFloorDb = -200; bool clipped = false, tooQuiet = false; juce::String message; int latencySamples = 0; };
    std::shared_ptr<const CaptureResult> captureResult() const;
    std::atomic<int> captureLatencySamples { 0 };     // from loopback calibration, subtracted from results
    std::atomic<float> inputPeak { 0.0f }, outputPeak { 0.0f };

    juce::AudioProcessorValueTreeState params;
    juce::ChangeBroadcaster changes;          // state, display or capture changed (message thread)
    double currentSampleRate() const { return sampleRate.load(); }

private:
    void run() override;
    void parameterChanged (const juce::String&, float) override;
    void requestBuild();
    void pushParamsFromState();
    void finishCapture();
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    mutable juce::CriticalSection stateLock;
    cbr2::ProjectState state, otherState;
    std::shared_ptr<const cbr2::AudioBuffer> fileIr, otherFileIr;
    int slot = 0;
    std::vector<cbr2::ProjectState> undoStack; int undoIndex = -1; bool inGesture = false, gestureDirty = false;
    std::atomic<bool> pushingParams { false }, paramsDirty { false }, forceRebuild { false };
    void applyParamsToState();

    cbr2::IrBuilder builder;
    std::unique_ptr<cbr2::Convolver> convolver;
    cbr2::ConvolverSetup convSetup;
    std::atomic<int> requestedRevision { 0 }, builtRevision { 0 };
    std::atomic<bool> cancelBuild { false };
    mutable juce::CriticalSection displayLock;
    Display display;
    std::atomic<double> sampleRate { 48000.0 }, tailSeconds { 0.0 };
    std::atomic<bool> stereoSourceActive { false }, prepared { false };
    std::atomic<float> matchGain { 1.0f };
    int maxBlock = 512;
    juce::AudioBuffer<float> convIn, convOut, dryBuf;
    juce::SmoothedValue<float> wetGain, dryGain, outGain;
    std::atomic<float>* pMix = nullptr; std::atomic<float>* pOutput = nullptr; std::atomic<float>* pBypass = nullptr;

    // preview (audio thread reads under a try-lock)
    juce::SpinLock previewLock;
    std::shared_ptr<const cbr2::AudioBuffer> previewSound;
    juce::String previewSoundName;
    std::atomic<bool> previewPlaying { false };
    std::atomic<int> previewPos { 0 };
    double previewRatio = 1.0; double previewFrac = 0.0;

    // capture
    juce::SpinLock captureLock;
    std::atomic<CaptureState> capState { CaptureState::Idle };
    CaptureSettings capSettings;
    std::vector<float> capSweep; std::vector<std::vector<float>> capRecord;   // [input channel][samples]
    std::atomic<int> capPos { 0 }; int capTotal = 0, capTakeLen = 0, capTakes = 0;
    mutable juce::CriticalSection capResultLock;
    std::shared_ptr<const CaptureResult> capResult;
    std::atomic<bool> captureFinished { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReflectionProcessor)
};
