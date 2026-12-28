#include "Processor.h"
#include "Editor.h"
#include "cbr2/audiofile.h"
#include "BinaryData.h"

using namespace cbr2;

namespace {
constexpr const char* kSessionMagic = "CBR2SES1";
juce::String toJ (const std::string& s) { return juce::String::fromUTF8 (s.c_str(), (int) s.size()); }
std::string toS (const juce::String& s) { return s.toStdString(); }
}

juce::AudioProcessorValueTreeState::ParameterLayout ReflectionProcessor::createLayout()
{
    using P = juce::AudioParameterFloat; using R = juce::NormalisableRange<float>;
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    l.add (std::make_unique<P> (juce::ParameterID { "mix", 1 }, "Mix", R (0, 100, 0.1f), 100.0f, juce::AudioParameterFloatAttributes().withLabel ("%")));
    l.add (std::make_unique<P> (juce::ParameterID { "output", 1 }, "Output", R (-60, 24, 0.1f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    l.add (std::make_unique<P> (juce::ParameterID { "direct", 1 }, "Direct", R (-90, 12, 0.1f, 3.0f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    l.add (std::make_unique<P> (juce::ParameterID { "early", 1 }, "Early reflections", R (-90, 12, 0.1f, 3.0f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    l.add (std::make_unique<P> (juce::ParameterID { "late", 1 }, "Reverb", R (-90, 12, 0.1f, 3.0f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    l.add (std::make_unique<P> (juce::ParameterID { "predelay", 1 }, "Pre-delay", R (0, 500, 0.1f, 0.4f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("ms")));
    l.add (std::make_unique<P> (juce::ParameterID { "stretch", 1 }, "Decay", R (0.25f, 4.0f, 0.001f, 0.5f), 1.0f, juce::AudioParameterFloatAttributes().withLabel ("x")));
    l.add (std::make_unique<P> (juce::ParameterID { "lowcut", 1 }, "Low cut", R (20, 2000, 1.0f, 0.3f), 20.0f, juce::AudioParameterFloatAttributes().withLabel ("Hz")));
    l.add (std::make_unique<P> (juce::ParameterID { "highcut", 1 }, "High cut", R (500, 20000, 1.0f, 0.3f), 20000.0f, juce::AudioParameterFloatAttributes().withLabel ("Hz")));
    l.add (std::make_unique<P> (juce::ParameterID { "width", 1 }, "Width", R (0, 2, 0.01f), 1.0f));
    l.add (std::make_unique<P> (juce::ParameterID { "srcx", 1 }, "Source X", R (0, 1, 0.0001f), 0.5f));
    l.add (std::make_unique<P> (juce::ParameterID { "srcy", 1 }, "Source Y", R (0, 1, 0.0001f), 0.75f));
    l.add (std::make_unique<P> (juce::ParameterID { "srcz", 1 }, "Source height", R (0, 1, 0.0001f), 0.5f));
    l.add (std::make_unique<P> (juce::ParameterID { "srcyaw", 1 }, "Source direction", R (-180, 180, 0.1f), 180.0f, juce::AudioParameterFloatAttributes().withLabel ("deg")));
    l.add (std::make_unique<P> (juce::ParameterID { "lstyaw", 1 }, "Listener direction", R (-180, 180, 0.1f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("deg")));
    l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "bypass", 1 }, "Bypass", false));
    return l;
}

static const char* const kStateParams[] { "direct", "early", "late", "predelay", "stretch", "lowcut", "highcut", "width", "srcx", "srcy", "srcz", "srcyaw", "lstyaw", "mix", "output" };

ReflectionProcessor::ReflectionProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true).withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      juce::Thread ("CB Reflection IR builder"),
      params (*this, nullptr, "params", createLayout())
{
    pMix = params.getRawParameterValue ("mix"); pOutput = params.getRawParameterValue ("output"); pBypass = params.getRawParameterValue ("bypass");
    {
        auto set = std::make_shared<HrtfSet>();
        if (deserializeHrtf ((const uint8_t*) BinaryData::mit_kemar_cbhrtf, (size_t) BinaryData::mit_kemar_cbhrtfSize, *set)) { set->name = "MIT KEMAR"; builder.setHrtf ("kemar", set); }
    }
    if (! factoryScenes().empty()) state = factoryScenes()[3].state;
    sanitizeProject (state); otherState = state;
    undoStack.push_back (state); undoIndex = 0;
    pushParamsFromState();
    for (auto* id : kStateParams) params.addParameterListener (id, this);
    startThread();
    requestBuild();
}

ReflectionProcessor::~ReflectionProcessor()
{
    for (auto* id : kStateParams) params.removeParameterListener (id, this);
    cancelBuild = true;
    signalThreadShouldExit(); notify();
    stopThread (10000);
}

bool ReflectionProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto in = l.getMainInputChannelSet(), out = l.getMainOutputChannelSet();
    if (in != juce::AudioChannelSet::mono() && in != juce::AudioChannelSet::stereo()) return false;
    if (out == juce::AudioChannelSet::stereo()) return true;
    if (out == juce::AudioChannelSet::create5point0() || out == juce::AudioChannelSet::ambisonic (1) || out == juce::AudioChannelSet::ambisonic (3)) return true;
    return false;
}

void ReflectionProcessor::prepareToPlay (double sr, int block)
{
    prepared = false;
    cancelCapture();                  // a sweep made for another sample rate is worthless
    sampleRate = sr; maxBlock = juce::jmax (16, block);
    convSetup.numInputs = 2; convSetup.numOutputs = juce::jmax (2, getTotalNumOutputChannels()); convSetup.maxBlockSize = maxBlock; convSetup.useBackgroundThread = true;
    convolver = std::make_unique<Convolver> (convSetup);
    convolver->prepare ((int) (kMaxIrSeconds * sr));
    convIn.setSize (2, maxBlock); convOut.setSize (convSetup.numOutputs, maxBlock); dryBuf.setSize (2, maxBlock);
    wetGain.reset (sr, 0.03); dryGain.reset (sr, 0.03); outGain.reset (sr, 0.03);
    wetGain.setCurrentAndTargetValue (pMix->load() * 0.01f); dryGain.setCurrentAndTargetValue (1.0f - pMix->load() * 0.01f); outGain.setCurrentAndTargetValue ((float) dbToGain (pOutput->load()));
    previewFrac = 0;
    prepared = true;
    requestBuild();
}

void ReflectionProcessor::releaseResources() {}

// ============================================================================================
void ReflectionProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int numIn = getTotalNumInputChannels(), numOut = getTotalNumOutputChannels(), total = buffer.getNumSamples();
    if (convolver == nullptr || ! prepared.load()) { buffer.clear(); return; }

    if (isNonRealtime())
    {   // offline bounce: wait for the room instead of rendering without it
        convolver->setNonRealtime (true);
        for (int i = 0; i < 30000 && builtRevision.load() != requestedRevision.load(); ++i) juce::Thread::sleep (1);
    }
    else convolver->setNonRealtime (false);

    float inPk = 0;
    for (int c = 0; c < juce::jmin (numIn, 2); ++c) inPk = juce::jmax (inPk, buffer.getMagnitude (c, 0, total));
    if (inPk > inputPeak.load (std::memory_order_relaxed)) inputPeak.store (inPk, std::memory_order_relaxed);

    // ---- capture: play the sweep, record the input, nothing else ------------------------------
    if (capState.load() == CaptureState::Running)
    {
        juce::SpinLock::ScopedTryLockType lock (captureLock);
        if (lock.isLocked())
        {
            int pos = capPos.load();
            const float* in0 = numIn > 0 ? buffer.getReadPointer (0) : nullptr; const float* in1 = numIn > 1 ? buffer.getReadPointer (1) : in0;
            const int recCh = (int) capRecord.size();
            for (int i = 0; i < total; ++i, ++pos)
            {
                float s = 0.0f; int take = 0;
                if (pos < capTotal)
                {
                    take = pos / capTakeLen;
                    if (recCh > 0 && in0 != nullptr) capRecord[0][(size_t) pos] = in0[i];
                    if (recCh > 1 && in1 != nullptr) capRecord[1][(size_t) pos] = in1[i];
                    s = capSweep[(size_t) (pos % capTakeLen)];
                }
                const bool right = capSettings.trueStereo && (take & 1);
                // inputs were read above; now overwrite with the sweep
                for (int c = 0; c < numOut; ++c) buffer.getWritePointer (c)[i] = (capSettings.trueStereo ? ((c == 0 && ! right) || (c == 1 && right)) : c < 2) ? s : 0.0f;
            }
            capPos.store (pos);
            if (pos >= capTotal) { auto expected = CaptureState::Running; if (capState.compare_exchange_strong (expected, CaptureState::Processing)) { captureFinished.store (true); notify(); } }
            return;
        }
    }

    for (int offset = 0; offset < total; offset += maxBlock)
    {
        const int n = juce::jmin (maxBlock, total - offset);
        // input (mono is duplicated)
        float* dl = dryBuf.getWritePointer (0); float* dr = dryBuf.getWritePointer (1);
        if (numIn > 0) juce::FloatVectorOperations::copy (dl, buffer.getReadPointer (0, offset), n); else juce::FloatVectorOperations::clear (dl, n);
        if (numIn > 1) juce::FloatVectorOperations::copy (dr, buffer.getReadPointer (1, offset), n); else juce::FloatVectorOperations::copy (dr, dl, n);

        // ---- preview player ---------------------------------------------------------------
        if (previewPlaying.load (std::memory_order_relaxed))
        {
            juce::SpinLock::ScopedTryLockType lock (previewLock);
            if (lock.isLocked() && previewSound != nullptr && previewSound->numSamples() > 1)
            {
                const auto& snd = *previewSound; const int len = snd.numSamples();
                const float* sl = snd.ch[0].data(); const float* srp = snd.numChannels() > 1 ? snd.ch[1].data() : sl;
                int pos = previewPos.load (std::memory_order_relaxed); double frac = previewFrac; const double ratio = snd.sampleRate / sampleRate.load();
                for (int i = 0; i < n; ++i)
                {
                    if (pos >= len - 1) { if (previewLoop.load (std::memory_order_relaxed)) { pos = 0; frac = 0; } else { previewPlaying.store (false); break; } }
                    const float f = (float) frac;
                    dl[i] += sl[pos] + f * (sl[pos + 1] - sl[pos]); dr[i] += srp[pos] + f * (srp[pos + 1] - srp[pos]);
                    frac += ratio; const int adv = (int) frac; pos += adv; frac -= adv;
                }
                previewPos.store (pos, std::memory_order_relaxed); previewFrac = frac;
            }
        }

        // ---- convolution ------------------------------------------------------------------
        float* ci0 = convIn.getWritePointer (0); float* ci1 = convIn.getWritePointer (1);
        if (stereoSourceActive.load (std::memory_order_relaxed)) { juce::FloatVectorOperations::copy (ci0, dl, n); juce::FloatVectorOperations::copy (ci1, dr, n); }
        else { for (int i = 0; i < n; ++i) ci0[i] = 0.5f * (dl[i] + dr[i]); juce::FloatVectorOperations::clear (ci1, n); }
        const float* cin[2] { ci0, ci1 };
        float* cout[kMaxChannels];
        for (int c = 0; c < convSetup.numOutputs; ++c) cout[c] = convOut.getWritePointer (c);
        convolver->process (cin, cout, n);

        // ---- mix --------------------------------------------------------------------------
        const bool bypass = pBypass->load() > 0.5f, dryOnly = previewDry.load (std::memory_order_relaxed);
        const float mix = pMix->load() * 0.01f;
        wetGain.setTargetValue (bypass || dryOnly ? 0.0f : mix * (loudnessMatch.load (std::memory_order_relaxed) ? matchGain.load (std::memory_order_relaxed) : 1.0f));
        dryGain.setTargetValue (bypass || dryOnly ? 1.0f : 1.0f - mix);
        outGain.setTargetValue (bypass ? 1.0f : (float) dbToGain (pOutput->load()));
        float pk = 0;
        for (int i = 0; i < n; ++i)
        {
            const float w = wetGain.getNextValue(), d = dryGain.getNextValue(), g = outGain.getNextValue();
            for (int c = 0; c < numOut; ++c)
            {
                const float dry = c == 0 ? dl[i] : (c == 1 ? dr[i] : 0.0f);
                const float v = g * (d * dry + w * (c < convSetup.numOutputs ? cout[c][i] : 0.0f));
                buffer.getWritePointer (c, offset)[i] = v; pk = juce::jmax (pk, std::abs (v));
            }
        }
        if (pk > outputPeak.load (std::memory_order_relaxed)) outputPeak.store (pk, std::memory_order_relaxed);
    }
}

// ============================================================================================
void ReflectionProcessor::requestBuild()
{
    {
        const juce::ScopedLock l (displayLock);
        display.building = true;
    }
    ++requestedRevision; cancelBuild = true; notify();
}

void ReflectionProcessor::run()
{
    while (! threadShouldExit())
    {
        wait (15);
        if (threadShouldExit()) break;
        if (paramsDirty.exchange (false)) applyParamsToState();
        if (captureFinished.exchange (false)) finishCapture();
        const int rev = requestedRevision.load();
        if (rev == builtRevision.load() || ! prepared.load() || convolver == nullptr) continue;
        ProjectState st; std::shared_ptr<const AudioBuffer> file;
        { const juce::ScopedLock l (stateLock); st = state; file = fileIr; }
        cancelBuild = false;
        const double sr = sampleRate.load();
        auto built = std::make_shared<BuiltIr> (builder.build (st, sr, file.get(), &cancelBuild));
        if (threadShouldExit()) break;
        if (requestedRevision.load() != rev) continue;                 // superseded while building
        std::shared_ptr<ConvolverKernel> kernel;
        if (built->valid())
        {
            std::vector<ConvolverRoute> routes;
            const int outs = juce::jmin (built->numOutputs, convSetup.numOutputs);
            for (int i = 0; i < juce::jmin (2, built->numInputs); ++i) for (int o = 0; o < outs; ++o)
                routes.push_back ({ i, o, built->ir.ch[(size_t) (i * built->numOutputs + o)] });
            if (built->numOutputs == 1) routes.push_back ({ 0, 1, built->ir.ch[0] });
            kernel = makeConvolverKernel (convSetup, routes);
            // loudness-matched comparison against the dry signal
            const double loud = irLoudnessDb (built->ir);
            matchGain = loud > -150 ? (float) dbToGain (clampv (10.0 * std::log10 (2.0 * built->numInputs) - 3.0 - loud, -40.0, 40.0)) : 1.0f;
        }
        stereoSourceActive = built->valid() && built->numInputs >= 2;
        convolver->setKernel (kernel, 4096);
        tailSeconds = built->valid() ? built->ir.seconds() : 0.0;
        IrMetrics metrics;
        if (built->valid()) { AnalysisOptions ao; if (built->room) ao.roomVolume = built->room->stats.volume; metrics = analyseIr (built->ir, built->numInputs == 1 ? -1 : 0, ao); }
        {
            const juce::ScopedLock l (displayLock);
            display.built = built; display.metrics = metrics; display.revision = rev; display.building = requestedRevision.load() != rev;
        }
        builtRevision = rev;
        changes.sendChangeMessage();
    }
}

ReflectionProcessor::Display ReflectionProcessor::getDisplay() const { const juce::ScopedLock l (displayLock); return display; }

// ============================================================================================
ProjectState ReflectionProcessor::getState() const { const juce::ScopedLock l (stateLock); return state; }

void ReflectionProcessor::setState (const ProjectState& s, bool undoable)
{
    ProjectState n = s; sanitizeProject (n);
    bool rebuild = true;
    {
        const juce::ScopedLock l (stateLock);
        ProjectState cmp = n; cmp.mix.mixPercent = state.mix.mixPercent; cmp.mix.outputDb = state.mix.outputDb;
        rebuild = projectToRecipe (cmp) != projectToRecipe (state) || forceRebuild.exchange (false);
        state = n;
        if (undoable && ! inGesture)
        {
            undoStack.resize ((size_t) (undoIndex + 1)); undoStack.push_back (n);
            if (undoStack.size() > 200) undoStack.erase (undoStack.begin());
            undoIndex = (int) undoStack.size() - 1;
        }
        else gestureDirty = true;
    }
    pushParamsFromState();
    if (rebuild) requestBuild();
    changes.sendChangeMessage();
}

void ReflectionProcessor::beginGesture() { const juce::ScopedLock l (stateLock); inGesture = true; gestureDirty = false; }
void ReflectionProcessor::endGesture()
{
    const juce::ScopedLock l (stateLock);
    if (inGesture && gestureDirty)
    {
        undoStack.resize ((size_t) (undoIndex + 1)); undoStack.push_back (state);
        if (undoStack.size() > 200) undoStack.erase (undoStack.begin());
        undoIndex = (int) undoStack.size() - 1;
    }
    inGesture = false; gestureDirty = false;
}
bool ReflectionProcessor::canUndo() const { const juce::ScopedLock l (stateLock); return undoIndex > 0; }
bool ReflectionProcessor::canRedo() const { const juce::ScopedLock l (stateLock); return undoIndex + 1 < (int) undoStack.size(); }
void ReflectionProcessor::undo()
{
    { const juce::ScopedLock l (stateLock); if (undoIndex <= 0) return; state = undoStack[(size_t) --undoIndex]; }
    pushParamsFromState(); requestBuild(); changes.sendChangeMessage();
}
void ReflectionProcessor::redo()
{
    { const juce::ScopedLock l (stateLock); if (undoIndex + 1 >= (int) undoStack.size()) return; state = undoStack[(size_t) ++undoIndex]; }
    pushParamsFromState(); requestBuild(); changes.sendChangeMessage();
}
void ReflectionProcessor::switchAB()
{
    { const juce::ScopedLock l (stateLock); std::swap (state, otherState); std::swap (fileIr, otherFileIr); slot = 1 - slot; undoStack.resize ((size_t) (undoIndex + 1)); undoStack.push_back (state); undoIndex = (int) undoStack.size() - 1; }
    pushParamsFromState(); requestBuild(); changes.sendChangeMessage();
}
void ReflectionProcessor::copyToOtherSlot() { const juce::ScopedLock l (stateLock); otherState = state; otherFileIr = fileIr; }

void ReflectionProcessor::pushParamsFromState()
{
    ProjectState s; { const juce::ScopedLock l (stateLock); s = state; }
    pushingParams = true;
    auto set = [&] (const char* id, double v) { if (auto* p = params.getParameter (id)) { const float nv = p->convertTo0to1 ((float) v); if (std::abs (nv - p->getValue()) > 1e-6f) p->setValueNotifyingHost (nv); } };
    const auto& sz = s.space.room.size;
    set ("direct", juce::jmax (-90.0, s.mix.directDb)); set ("early", juce::jmax (-90.0, s.mix.earlyDb)); set ("late", juce::jmax (-90.0, s.mix.lateDb));
    set ("predelay", s.mix.preDelayMs); set ("stretch", s.mix.stretch); set ("lowcut", s.mix.lowCutHz); set ("highcut", s.mix.highCutHz); set ("width", s.mix.width);
    set ("srcx", s.space.source.position.x / sz.x); set ("srcy", s.space.source.position.y / sz.y); set ("srcz", s.space.source.position.z / sz.z);
    auto wrap = [] (double d) { d = std::fmod (d + 180.0, 360.0); if (d < 0) d += 360.0; return d - 180.0; };
    set ("srcyaw", wrap (s.space.source.yawDeg)); set ("lstyaw", wrap (s.space.listener.yawDeg));
    set ("mix", s.mix.mixPercent); set ("output", s.mix.outputDb);
    pushingParams = false;
}

void ReflectionProcessor::parameterChanged (const juce::String&, float)
{   // host automation may call this on the audio thread: only raise a flag, the builder thread does the work
    if (! pushingParams.load (std::memory_order_relaxed)) paramsDirty.store (true, std::memory_order_relaxed);
}

void ReflectionProcessor::applyParamsToState()
{
    auto get = [&] (const char* id) { return (double) params.getRawParameterValue (id)->load(); };
    bool rebuild = false;
    {
        const juce::ScopedLock l (stateLock);
        ProjectState n = state; auto& m = n.mix; auto& sp = n.space;
        auto db = [&] (const char* id) { const double v = get (id); return v <= -89.9 ? -120.0 : v; };
        m.directDb = db ("direct"); m.earlyDb = db ("early"); m.lateDb = db ("late");
        m.preDelayMs = get ("predelay"); m.stretch = get ("stretch"); m.lowCutHz = get ("lowcut"); m.highCutHz = get ("highcut"); m.width = get ("width");
        sp.source.position = { get ("srcx") * sp.room.size.x, get ("srcy") * sp.room.size.y, get ("srcz") * sp.room.size.z };
        sp.source.yawDeg = get ("srcyaw"); sp.listener.yawDeg = get ("lstyaw");
        m.mixPercent = get ("mix"); m.outputDb = get ("output");
        sanitizeProject (n);
        const std::string before = projectToRecipe (state);
        ProjectState cmp = n; cmp.mix.mixPercent = state.mix.mixPercent; cmp.mix.outputDb = state.mix.outputDb;
        rebuild = projectToRecipe (cmp) != before;
        state = n;
    }
    if (rebuild) requestBuild();
    changes.sendChangeMessage();
}

// ============================================================================================
std::shared_ptr<const AudioBuffer> ReflectionProcessor::getFileIr() const { const juce::ScopedLock l (stateLock); return fileIr; }

void ReflectionProcessor::setFileIr (AudioBuffer ir, const juce::String& name)
{
    auto p = std::make_shared<const AudioBuffer> (std::move (ir));
    ProjectState s;
    { const juce::ScopedLock l (stateLock); fileIr = p; s = state; }
    forceRebuild = true;
    s.source = IrSource::File; s.fileName = toS (name);
    setState (s, true);
}

bool ReflectionProcessor::loadIrFile (const juce::File& f, juce::String& error)
{
    juce::MemoryBlock mb;
    if (f.getSize() > (juce::int64) (1 << 30) || ! f.loadFileAsData (mb)) { error = "Cannot read the file"; return false; }
    AudioBuffer buf; AudioFileInfo info; std::string err;
    if (! decodeAudio ((const uint8_t*) mb.getData(), mb.getSize(), buf, &info, &err)) { error = toJ (err); return false; }
    if (buf.seconds() > kMaxIrSeconds) for (auto& c : buf.ch) c.resize ((size_t) (kMaxIrSeconds * buf.sampleRate));
    setFileIr (std::move (buf), f.getFileNameWithoutExtension());
    return true;
}

bool ReflectionProcessor::exportIr (const juce::File& f, WavFormat fmt, juce::String& error) const
{
    const auto d = getDisplay();
    if (d.built == nullptr || ! d.built->valid()) { error = "There is no impulse response yet"; return false; }
    WavWriteOptions wo; wo.format = fmt; wo.recipeJson = projectToRecipe (getState()); wo.ambisonicAmbiX = getState().source == IrSource::Space && getState().space.mic.rfind ("ambi", 0) == 0;
    const auto bytes = encodeWav (d.built->ir, wo);
    if (bytes.empty() || ! f.replaceWithData (bytes.data(), bytes.size())) { error = "Cannot write the file"; return false; }
    return true;
}

bool ReflectionProcessor::loadHrtf (const juce::File& f, juce::String& error)
{
    juce::MemoryBlock mb;
    if (f.getSize() > (juce::int64) (256 << 20) || ! f.loadFileAsData (mb)) { error = "Cannot read the file"; return false; }
    auto set = std::make_shared<HrtfSet>(); std::string err;
    if (! loadSofa ((const uint8_t*) mb.getData(), mb.getSize(), *set, &err)) { error = toJ (err); return false; }
    set->name = toS (f.getFileNameWithoutExtension());
    builder.setHrtf ("user", set); forceRebuild = true;
    auto s = getState(); s.space.hrtf = "user"; s.space.mic = "binaural"; s.space.seed += 1; setState (s);
    return true;
}

// ---- scenes -----------------------------------------------------------------------------------
juce::File ReflectionProcessor::userSceneFolder() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("CB Sounddesign").getChildFile ("CB Reflection 2").getChildFile ("Scenes");
}
juce::Array<juce::File> ReflectionProcessor::userScenes() const
{
    auto files = userSceneFolder().findChildFiles (juce::File::findFiles, false, "*.cbrecipe");
    files.sort(); return files;
}
bool ReflectionProcessor::saveUserScene (const juce::String& name, juce::String& error)
{
    const auto clean = juce::File::createLegalFileName (name.trim()).substring (0, 80);
    if (clean.isEmpty()) { error = "Please enter a name"; return false; }
    auto s = getState(); s.name = toS (name.trim());
    const auto dir = userSceneFolder();
    if (! dir.createDirectory() || ! dir.getChildFile (clean + ".cbrecipe").replaceWithText (toJ (projectToRecipe (s)))) { error = "Cannot write the scene"; return false; }
    return true;
}
bool ReflectionProcessor::loadSceneFile (const juce::File& f, juce::String& error)
{
    if (f.getSize() > (8 << 20)) { error = "File is too large"; return false; }
    ProjectState s; std::string err;
    if (! projectFromRecipe (toS (f.loadFileAsString()), s, &err)) { error = toJ (err); return false; }
    if (s.source == IrSource::File && getFileIr() == nullptr) s.source = IrSource::Space;
    setState (s);
    return true;
}

// ---- preview ----------------------------------------------------------------------------------
void ReflectionProcessor::setPreviewSound (std::shared_ptr<const AudioBuffer> sound, const juce::String& name)
{
    std::shared_ptr<const AudioBuffer> old;
    {
        const juce::SpinLock::ScopedLockType l (previewLock);
        old = std::move (previewSound); previewSound = std::move (sound); previewPos = 0; previewFrac = 0;
    }
    previewSoundName = name;     // the old buffer is released here, on the calling (message) thread
}
void ReflectionProcessor::setPreviewPlaying (bool p) { if (p) { previewPos = 0; } previewPlaying = p; }
double ReflectionProcessor::previewProgress() const
{
    const juce::SpinLock::ScopedLockType l (const_cast<juce::SpinLock&> (previewLock));
    return previewSound != nullptr && previewSound->numSamples() > 0 ? (double) previewPos.load() / previewSound->numSamples() : 0.0;
}

// ---- capture ----------------------------------------------------------------------------------
bool ReflectionProcessor::startCapture (const CaptureSettings& cs)
{
    if (! prepared.load() || capState.load() == CaptureState::Running || capState.load() == CaptureState::Processing) return false;
    CaptureSettings s = cs; s.sweep.sampleRate = sampleRate.load();
    s.repeats = juce::jlimit (1, 16, s.repeats); s.inputChannels = juce::jlimit (1, 2, juce::jmin (s.inputChannels, juce::jmax (1, getTotalNumInputChannels())));
    if (getTotalNumOutputChannels() < 2) s.trueStereo = false;
    if (s.loopbackCalibration) { s.repeats = 1; s.trueStereo = false; s.inputChannels = 1; }
    auto sweep = makeSweep (s.sweep);
    if (sweep.size() < 64) return false;
    const int takes = s.repeats * (s.trueStereo ? 2 : 1);
    const size_t total = sweep.size() * (size_t) takes;
    if (total > (size_t) (sampleRate.load() * 600.0)) return false;
    std::vector<std::vector<float>> rec ((size_t) s.inputChannels, std::vector<float> (total, 0.0f));
    {
        const juce::SpinLock::ScopedLockType l (captureLock);
        capSettings = s; capSweep.swap (sweep); capRecord.swap (rec);
        capTakeLen = (int) capSweep.size(); capTakes = takes; capTotal = (int) total; capPos = 0;
    }
    setPreviewPlaying (false);
    capState = CaptureState::Running;
    changes.sendChangeMessage();
    return true;
}
void ReflectionProcessor::cancelCapture() { if (capState.load() == CaptureState::Running) { capState = CaptureState::Idle; changes.sendChangeMessage(); } }
double ReflectionProcessor::captureProgress() const { return capTotal > 0 ? juce::jlimit (0.0, 1.0, (double) capPos.load() / capTotal) : 0.0; }
std::shared_ptr<const ReflectionProcessor::CaptureResult> ReflectionProcessor::captureResult() const { const juce::ScopedLock l (capResultLock); return capResult; }

void ReflectionProcessor::finishCapture()
{   // builder thread
    CaptureSettings s; std::vector<std::vector<float>> rec; int takeLen = 0;
    { const juce::SpinLock::ScopedLockType l (captureLock); s = capSettings; rec = capRecord; takeLen = capTakeLen; }
    auto res = std::make_shared<CaptureResult>();
    const int speakers = s.trueStereo ? 2 : 1, ins = (int) rec.size();
    const double sr = s.sweep.sampleRate;
    bool ok = takeLen > 0 && ins > 0;
    if (ok && s.loopbackCalibration)
    {
        const std::vector<float> first (rec[0].begin(), rec[0].begin() + takeLen);
        const int lat = estimateLatency (first, s.sweep);
        // keep the last measurement: a calibration run only adds its message
        { const juce::ScopedLock l (capResultLock); if (capResult != nullptr) *res = *capResult; }
        res->latencySamples = lat;
        if (lat > 0) { captureLatencySamples = lat; res->message = "Loopback latency: " + juce::String (lat) + " samples (" + juce::String (1000.0 * lat / sr, 2) + " ms)"; }
        else res->message = "No loopback signal found. Connect an output directly to an input and try again.";
        { const juce::ScopedLock l (capResultLock); capResult = res; }
        capState = lat > 0 ? CaptureState::Done : CaptureState::Failed; changes.sendChangeMessage(); return;
    }
    std::vector<std::vector<float>> irs; double thd = 0, pnr = 1e9; juce::StringArray warnings;
    const int latency = captureLatencySamples.load(), keep = (int) (0.002 * sr);
    for (int sp = 0; ok && sp < speakers; ++sp)
        for (int in = 0; in < ins; ++in)
        {
            std::vector<std::vector<float>> takes;
            for (int r = 0; r < s.repeats; ++r)
            {
                const size_t start = (size_t) (r * speakers + sp) * (size_t) takeLen;
                takes.emplace_back (rec[(size_t) in].begin() + (long) start, rec[(size_t) in].begin() + (long) (start + (size_t) takeLen));
            }
            for (auto& t : takes)
            {
                const auto lv = checkLevel (t.data(), (int) t.size());
                res->clipped = res->clipped || lv.clipped; res->tooQuiet = res->tooQuiet || lv.tooQuiet;
                AudioBuffer raw (1, takeLen, sr); raw.ch[0] = t; res->rawTakes.push_back (std::move (raw));
            }
            const auto avg = takes.size() > 1 ? averageSweeps (takes) : takes[0];
            auto d = deconvolveSweep (avg, s.sweep);
            if (d.ir.empty()) { ok = false; break; }
            thd = juce::jmax (thd, d.thdPercent); pnr = juce::jmin (pnr, d.peakToNoiseDb);
            if (d.warning.size()) warnings.addIfNotAlreadyThere (toJ (d.warning));
            // remove the system latency (calibrated, or the detected arrival of the first channel) but keep a short lead-in
            const int cut = juce::jlimit (0, (int) d.ir.size() - 1, (latency > 0 ? latency : (irs.empty() ? d.latencySamples : res->latencySamples)) - keep);
            if (irs.empty()) res->latencySamples = cut + keep;
            irs.emplace_back (d.ir.begin() + cut, d.ir.end());
        }
    if (! ok || irs.empty())
    {
        res->message = "The measurement could not be evaluated.";
        { const juce::ScopedLock l (capResultLock); capResult = res; }
        capState = CaptureState::Failed; changes.sendChangeMessage(); return;
    }
    size_t len = 0; for (auto& v : irs) len = juce::jmax (len, v.size());
    res->ir.sampleRate = sr; for (auto& v : irs) { v.resize (len, 0.0f); res->ir.ch.push_back (std::move (v)); }
    res->thdPercent = thd; res->peakToNoiseDb = pnr;
    res->message = res->clipped ? "The recording clipped - lower the input gain or the sweep level and measure again."
                 : res->tooQuiet ? "The recording is very quiet - raise the playback level or the input gain."
                 : warnings.joinIntoString (" ");
    { const juce::ScopedLock l (capResultLock); capResult = res; }
    capState = CaptureState::Done;
    changes.sendChangeMessage();      // the Capture page offers "Use as impulse response" (message thread, with calibration)
}

// ---- session ----------------------------------------------------------------------------------
void ReflectionProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::MemoryOutputStream o (dest, false);
    ProjectState a, b; std::shared_ptr<const AudioBuffer> fa, fb; int sl;
    { const juce::ScopedLock l (stateLock); a = state; b = otherState; fa = fileIr; fb = otherFileIr; sl = slot; }
    o.write (kSessionMagic, 8);
    auto writeBlob = [&] (const void* d, size_t n) { o.writeInt64 ((juce::int64) n); if (n > 0) o.write (d, n); };
    const std::string ja = projectToRecipe (a), jb = projectToRecipe (b);
    o.writeInt (sl); writeBlob (ja.data(), ja.size()); writeBlob (jb.data(), jb.size());
    for (auto* f : { &fa, &fb })
    {
        std::vector<uint8_t> wav; if (*f != nullptr && (*f)->numSamples() > 0) wav = encodeWav (**f, {});
        writeBlob (wav.data(), wav.size());
    }
    o.writeInt (captureLatencySamples.load());
}

void ReflectionProcessor::setStateInformation (const void* data, int size)
{   // untrusted input
    if (data == nullptr || size < 12 || std::memcmp (data, kSessionMagic, 8) != 0) return;
    juce::MemoryInputStream in (data, (size_t) size, false);
    in.skipNextBytes (8);
    const int sl = in.readInt();
    auto readBlob = [&] (std::vector<uint8_t>& out, juce::int64 limit) -> bool
    {
        const juce::int64 n = in.readInt64();
        if (n < 0 || n > limit || n > in.getNumBytesRemaining()) return false;
        out.resize ((size_t) n); if (n > 0) in.read (out.data(), (int) n);
        return true;
    };
    std::vector<uint8_t> ja, jb, wa, wb;
    if (! readBlob (ja, 8 << 20) || ! readBlob (jb, 8 << 20) || ! readBlob (wa, juce::int64 (1) << 30) || ! readBlob (wb, juce::int64 (1) << 30)) return;
    ProjectState a, b;
    if (! projectFromRecipe (std::string (ja.begin(), ja.end()), a)) return;
    if (! projectFromRecipe (std::string (jb.begin(), jb.end()), b)) b = a;
    std::shared_ptr<const AudioBuffer> fa, fb;
    for (auto [bytes, dst] : { std::pair<std::vector<uint8_t>*, std::shared_ptr<const AudioBuffer>*> { &wa, &fa }, { &wb, &fb } })
    {
        AudioBuffer buf;
        if (! bytes->empty() && decodeAudio (bytes->data(), bytes->size(), buf) && buf.numSamples() > 0) *dst = std::make_shared<const AudioBuffer> (std::move (buf));
    }
    if (a.source == IrSource::File && fa == nullptr) a.source = IrSource::Space;
    if (b.source == IrSource::File && fb == nullptr) b.source = IrSource::Space;
    if (in.getNumBytesRemaining() >= 4) captureLatencySamples = juce::jlimit (0, 1 << 20, in.readInt());
    {
        const juce::ScopedLock l (stateLock);
        state = a; otherState = b; fileIr = fa; otherFileIr = fb; slot = sl == 1 ? 1 : 0;
        undoStack.clear(); undoStack.push_back (state); undoIndex = 0;
    }
    pushParamsFromState(); requestBuild(); changes.sendChangeMessage();
}

juce::AudioProcessorEditor* ReflectionProcessor::createEditor() { return new ReflectionEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ReflectionProcessor(); }
