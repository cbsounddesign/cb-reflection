#include "Editor.h"
#include "SpacePage.h"
#include "EditPage.h"
#include "DesignPage.h"
#include "CapturePage.h"
#include "cbr2/preview.h"
#include "cbr2/audiofile.h"

using namespace cbr2;

namespace {
juce::String fmtTime (double s) { return s <= 0 ? juce::String ("--") : (s < 1.0 ? juce::String (juce::roundToInt (s * 1000.0)) + " ms" : juce::String (s, 2) + " s"); }
juce::String fmtDb (double d) { return std::isfinite (d) ? juce::String (d, 1) + " dB" : juce::String ("--"); }
}

struct ReflectionEditor::Content final : public juce::Component
{
    Content (ReflectionEditor& e, ReflectionProcessor& p)
        : editor (e), proc (p),
          kDirect ("Direct", -90, 12, 0.1, "dB"), kEarly ("Early", -90, 12, 0.1, "dB"), kLate ("Reverb", -90, 12, 0.1, "dB"),
          kPre ("Pre-delay", 0, 500, 0.1, "ms"), kDecay ("Decay", 0.25, 4.0, 0.01, "x"), kLow ("Low cut", 20, 2000, 1, "Hz"),
          kHigh ("High cut", 500, 20000, 1, "Hz"), kWidth ("Width", 0, 2, 0.01, ""), kMix ("Mix", 0, 100, 0.1, "%"), kOut ("Output", -60, 24, 0.1, "dB")
    {
        pages[0] = std::make_unique<SpacePage> (p); pages[1] = std::make_unique<EditPage> (p);
        pages[2] = std::make_unique<DesignPage> (p); pages[3] = std::make_unique<CapturePage> (p);
        static const char* const names[] { "Space", "Edit", "Design", "Capture" };
        for (int i = 0; i < 4; ++i)
        {
            addChildComponent (*pages[i]);
            tabs[i].setButtonText (names[i]); tabs[i].setClickingTogglesState (false); tabs[i].setTitle (juce::String (names[i]) + " page");
            tabs[i].onClick = [this, i] { editor.showPage (i); };
            addAndMakeVisible (tabs[i]);
        }
        auto btn = [this] (juce::TextButton& b, const char* text, const char* tip, std::function<void()> fn) { b.setButtonText (text); b.setTooltip (tip); b.setTitle (tip); b.onClick = std::move (fn); addAndMakeVisible (b); };
        btn (sceneBtn, "Scene", "Scenes and recipes", [this] { sceneMenu(); });
        btn (undoBtn, "Undo", "Undo (Cmd/Ctrl+Z)", [this] { proc.undo(); });
        btn (redoBtn, "Redo", "Redo (Shift+Cmd/Ctrl+Z)", [this] { proc.redo(); });
        btn (abBtn, "A", "Switch between the A and B settings", [this] { proc.switchAB(); });
        btn (abCopy, "A > B", "Copy the current settings to the other slot", [this] { proc.copyToOtherSlot(); });
        btn (fileBtn, "File", "Load or export impulse responses", [this] { fileMenu(); });
        btn (playBtn, "Play", "Play the audition sound through the room (Space bar)", [this] { togglePlay(); });
        btn (soundBtn, "Sound", "Choose the audition sound", [this] { soundMenu(); });
        auto tog = [this] (juce::ToggleButton& b, const char* text, const char* tip, std::atomic<bool>& flag) { b.setButtonText (text); b.setTooltip (tip); b.setTitle (tip); b.setToggleState (flag.load(), juce::dontSendNotification); b.onClick = [&b, &flag] { flag = b.getToggleState(); }; addAndMakeVisible (b); };
        tog (loopTog, "Loop", "Repeat the audition sound", proc.previewLoop);
        tog (dryTog, "Dry", "Hear the audition sound without the room", proc.previewDry);
        tog (matchTog, "Match", "Loudness-matched comparison: wet and dry equally loud", proc.loudnessMatch);

        kDecay.setSkewMid (1.0); kLow.setSkewMid (150); kHigh.setSkewMid (5000); kPre.setSkewMid (60);
        kDirect.setSkewMid (-12); kEarly.setSkewMid (-12); kLate.setSkewMid (-12);
        auto offDb = [] (double v) { return v <= -89.9 ? juce::String ("off") : juce::String (v, 1) + " dB"; };
        kDirect.setFormatter (offDb); kEarly.setFormatter (offDb); kLate.setFormatter (offDb);
        kDirect.setDefault (0); kEarly.setDefault (0); kLate.setDefault (0); kPre.setDefault (0); kDecay.setDefault (1); kLow.setDefault (20); kHigh.setDefault (20000); kWidth.setDefault (1); kMix.setDefault (100); kOut.setDefault (0);
        bind (kDirect, [] (ProjectState& s, double v) { s.mix.directDb = v <= -89.9 ? -120.0 : v; });
        bind (kEarly,  [] (ProjectState& s, double v) { s.mix.earlyDb = v <= -89.9 ? -120.0 : v; });
        bind (kLate,   [] (ProjectState& s, double v) { s.mix.lateDb = v <= -89.9 ? -120.0 : v; });
        bind (kPre,    [] (ProjectState& s, double v) { s.mix.preDelayMs = v; });
        bind (kDecay,  [] (ProjectState& s, double v) { s.mix.stretch = v; });
        bind (kLow,    [] (ProjectState& s, double v) { s.mix.lowCutHz = v; });
        bind (kHigh,   [] (ProjectState& s, double v) { s.mix.highCutHz = v; });
        bind (kWidth,  [] (ProjectState& s, double v) { s.mix.width = v; });
        bind (kMix,    [] (ProjectState& s, double v) { s.mix.mixPercent = v; });
        bind (kOut,    [] (ProjectState& s, double v) { s.mix.outputDb = v; });
        setSize (baseW, baseH);
        if (proc.previewName().isEmpty()) choosePreview ("drums");
        refresh();
    }

    void bind (Knob& k, std::function<void (ProjectState&, double)> apply)
    {
        addAndMakeVisible (k);
        k.onDragStart = [this] { proc.beginGesture(); };
        k.onDragEnd = [this] { proc.endGesture(); };
        k.onChange = [this, apply] (double v) { auto s = proc.getState(); apply (s, v); proc.setState (s, true); };
    }

    void choosePreview (const juce::String& id)
    {
        juce::String name = "Click";
        for (auto& i : previewSounds()) if (id == juce::String (i.id)) name = i.name;
        proc.setPreviewSound (std::make_shared<const AudioBuffer> (makePreviewSound (id.toStdString(), 48000.0)), name);
    }
    void togglePlay() { proc.setPreviewPlaying (! proc.isPreviewPlaying()); }

    void soundMenu()
    {
        juce::PopupMenu m; int id = 1;
        for (auto& i : previewSounds()) m.addItem (id++, i.name, true, proc.previewName() == juce::String (i.name));
        m.addSeparator(); m.addItem (1000, "Load your own file...");
        theme::showMenu (m, &soundBtn, [this] (int r)
        {
            if (r == 1000)
            {
                chooser = std::make_unique<juce::FileChooser> ("Audition sound", juce::File(), "*.wav;*.aif;*.aiff");
                chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
                {
                    const auto f = fc.getResult(); if (f == juce::File()) return;
                    AudioBuffer buf; std::string err; AudioReadLimits lim; lim.maxSeconds = 120.0;
                    if (! readAudioFile (f.getFullPathName().toStdString(), buf, nullptr, &err, lim)) { theme::showMessage (this, "Cannot load the sound", err); return; }
                    if (buf.numChannels() > 2) buf.ch.resize (2);
                    proc.setPreviewSound (std::make_shared<const AudioBuffer> (std::move (buf)), f.getFileNameWithoutExtension());
                    refresh();
                });
            }
            else if (r >= 1 && r <= (int) previewSounds().size()) { choosePreview (previewSounds()[(size_t) (r - 1)].id); refresh(); }
        });
    }

    void sceneMenu()
    {
        juce::PopupMenu m; std::map<std::string, juce::PopupMenu> cats; std::vector<std::string> order;
        const auto& scenes = factoryScenes();
        for (size_t i = 0; i < scenes.size(); ++i)
        {
            if (! cats.count (scenes[i].category)) order.push_back (scenes[i].category);
            cats[scenes[i].category].addItem ((int) i + 1, scenes[i].name);
        }
        for (auto& c : order) m.addSubMenu (c, cats[c]);
        const auto user = proc.userScenes();
        if (! user.isEmpty()) { juce::PopupMenu um; for (int i = 0; i < user.size(); ++i) um.addItem (5000 + i, user[i].getFileNameWithoutExtension()); m.addSubMenu ("My scenes", um); }
        m.addSeparator();
        m.addItem (9001, "Save as my scene..."); m.addItem (9002, "Copy recipe to clipboard"); m.addItem (9003, "Paste recipe from clipboard"); m.addItem (9004, "Open recipe file...");
        theme::showMenu (m, &sceneBtn, [this, user] (int r)
        {
            juce::String err;
            if (r >= 1 && r <= (int) factoryScenes().size()) { auto s = factoryScenes()[(size_t) (r - 1)].state; const auto cur = proc.getState(); s.mix.mixPercent = cur.mix.mixPercent; s.mix.outputDb = cur.mix.outputDb; proc.setState (s); }
            else if (r >= 5000 && r < 5000 + user.size()) { if (! proc.loadSceneFile (user[r - 5000], err)) theme::showMessage (this, "Cannot load the scene", err); }
            else if (r == 9001) theme::promptText (this, "Save scene", juce::String (proc.getState().name), [this] (juce::String name) { juce::String e; if (! proc.saveUserScene (name, e)) theme::showMessage (this, "Cannot save the scene", e); });
            else if (r == 9002) juce::SystemClipboard::copyTextToClipboard (juce::String (projectToRecipe (proc.getState())));
            else if (r == 9003)
            {
                ProjectState s; std::string e;
                const auto text = juce::SystemClipboard::getTextFromClipboard();
                if (text.length() > (8 << 20) || ! projectFromRecipe (text.toStdString(), s, &e)) theme::showMessage (this, "Cannot read the recipe", e.empty() ? "The clipboard does not contain a recipe." : juce::String (e));
                else { if (s.source == IrSource::File && proc.getFileIr() == nullptr) s.source = IrSource::Space; proc.setState (s); }
            }
            else if (r == 9004)
            {
                chooser = std::make_unique<juce::FileChooser> ("Open recipe", proc.userSceneFolder(), "*.cbrecipe;*.json;*.txt;*.wav");
                chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
                {
                    const auto f = fc.getResult(); if (f == juce::File()) return; juce::String e;
                    if (f.hasFileExtension ("wav"))
                    {   // recipe embedded in an exported impulse response
                        AudioBuffer b; AudioFileInfo info; std::string se; ProjectState s;
                        if (readAudioFile (f.getFullPathName().toStdString(), b, &info, &se) && projectFromRecipe (info.recipeJson, s, &se)) { if (s.source == IrSource::File) s.source = IrSource::Space; proc.setState (s); }
                        else theme::showMessage (this, "No recipe found", "This file does not contain a CB Reflection recipe.");
                    }
                    else if (! proc.loadSceneFile (f, e)) theme::showMessage (this, "Cannot read the recipe", e);
                });
            }
        });
    }

    void fileMenu()
    {
        juce::PopupMenu m;
        m.addItem (1, "Load impulse response..."); m.addSeparator();
        m.addItem (2, "Export impulse response (32-bit float WAV)..."); m.addItem (3, "Export impulse response (24-bit WAV)...");
        m.addSeparator(); m.addItem (4, "Load HRTF set (SOFA)...");
        theme::showMenu (m, &fileBtn, [this] (int r)
        {
            if (r == 1 || r == 4)
            {
                chooser = std::make_unique<juce::FileChooser> (r == 1 ? "Load impulse response" : "Load HRTF set", juce::File(), r == 1 ? "*.wav;*.aif;*.aiff" : "*.sofa");
                chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, r] (const juce::FileChooser& fc)
                {
                    const auto f = fc.getResult(); if (f == juce::File()) return; juce::String e;
                    if (r == 1 ? ! proc.loadIrFile (f, e) : ! proc.loadHrtf (f, e)) theme::showMessage (this, "Cannot load the file", e);
                    else if (r == 1) editor.showPage (1);
                });
            }
            else
            {
                chooser = std::make_unique<juce::FileChooser> ("Export impulse response", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (juce::File::createLegalFileName (juce::String (proc.getState().name).isEmpty() ? "CB Reflection IR" : juce::String (proc.getState().name)) + ".wav"), "*.wav");
                chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting, [this, r] (const juce::FileChooser& fc)
                {
                    auto f = fc.getResult(); if (f == juce::File()) return; juce::String e;
                    if (! proc.exportIr (f.withFileExtension ("wav"), r == 2 ? WavFormat::Float32 : WavFormat::Pcm24, e)) theme::showMessage (this, "Export failed", e);
                });
            }
        });
    }

    void refresh()
    {
        const auto s = proc.getState();
        kDirect.setValue (juce::jmax (-90.0, s.mix.directDb)); kEarly.setValue (juce::jmax (-90.0, s.mix.earlyDb)); kLate.setValue (juce::jmax (-90.0, s.mix.lateDb));
        kPre.setValue (s.mix.preDelayMs); kDecay.setValue (s.mix.stretch); kLow.setValue (s.mix.lowCutHz); kHigh.setValue (s.mix.highCutHz);
        kWidth.setValue (s.mix.width); kMix.setValue (s.mix.mixPercent); kOut.setValue (s.mix.outputDb);
        undoBtn.setEnabled (proc.canUndo()); redoBtn.setEnabled (proc.canRedo());
        abBtn.setButtonText (proc.abSlot() == 0 ? "A" : "B"); abCopy.setButtonText (proc.abSlot() == 0 ? "A > B" : "B > A");
        sceneBtn.setButtonText (s.name.empty() ? "Scenes" : juce::String (s.name));
        soundBtn.setButtonText (proc.previewName().isEmpty() ? "Sound" : proc.previewName());
        display = proc.getDisplay();
        envelope.clear();
        if (display.built != nullptr && display.built->valid()) envelope = irEnvelopeDb (display.built->ir, -1, 420);
        for (auto& p : pages) if (p->isVisible()) p->refresh();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::bg);
        g.setColour (theme::text); g.setFont (theme::heading (26.0f)); g.drawText ("CB REFLECTION", 18, 10, 190, 34, juce::Justification::centredLeft);
        g.setColour (theme::accent); g.setFont (theme::mono (11.0f, true)); g.drawText ("2", 172, 8, 20, 14, juce::Justification::centredLeft);

        theme::panelBackground (g, auditionArea, "Audition");
        theme::panelBackground (g, mixArea, "Balance");
        theme::panelBackground (g, meterArea, "Response");
        // read-outs
        auto r = meterArea.reduced (12, 8); r.removeFromTop (20);
        auto wave = r.removeFromTop (54);
        g.setColour (theme::bg); g.fillRoundedRectangle (wave.toFloat(), 4.0f);
        if (! envelope.empty())
        {
            juce::Path p; const float w = (float) wave.getWidth() / envelope.size();
            p.startNewSubPath ((float) wave.getX(), (float) wave.getBottom());
            for (size_t i = 0; i < envelope.size(); ++i) p.lineTo (wave.getX() + i * w, juce::jmap (juce::jlimit (-90.0f, 0.0f, envelope[i] - peakDb()), -90.0f, 0.0f, (float) wave.getBottom(), (float) wave.getY() + 2));
            p.lineTo ((float) wave.getRight(), (float) wave.getBottom()); p.closeSubPath();
            g.setColour (theme::accent2.withAlpha (0.55f)); g.fillPath (p);
        }
        if (display.building) { g.setColour (theme::accent); g.setFont (theme::mono (11.0f)); g.drawText ("building...", wave.reduced (6, 2), juce::Justification::topRight); }
        const auto& m = display.metrics.broadband;
        const double t60 = m.t30 > 0 ? m.t30 : m.t20;
        struct Row { const char* k; juce::String v; };
        const Row rows[] { { "RT60", fmtTime (t60) }, { "EDT", fmtTime (m.edt) }, { "C80", m.valid ? fmtDb (m.c80) : "--" }, { "DRR", m.valid ? fmtDb (m.drr) : "--" },
                           { "Length", display.built && display.built->valid() ? fmtTime (display.built->ir.seconds()) : "--" },
                           { "Crit. dist.", display.built && display.built->room ? juce::String (display.built->room->stats.criticalDistance, 2) + " m" : "--" } };
        r.removeFromTop (6);
        const int colW = r.getWidth() / 3;
        for (int i = 0; i < 6; ++i)
        {
            juce::Rectangle<int> cell (r.getX() + (i % 3) * colW, r.getY() + (i / 3) * 30, colW, 30);
            g.setColour (theme::dim); g.setFont (theme::heading (12.0f)); g.drawText (juce::String (rows[i].k).toUpperCase(), cell.removeFromTop (13), juce::Justification::centredLeft);
            g.setColour (theme::text); g.setFont (theme::mono (13.0f, true)); g.drawText (rows[i].v, cell, juce::Justification::centredLeft);
        }
        // output meter
        auto mb = juce::Rectangle<int> (meterArea.getRight() - 16, meterArea.getY() + 30, 6, meterArea.getHeight() - 40);
        g.setColour (theme::bg); g.fillRoundedRectangle (mb.toFloat(), 3.0f);
        const float lv = juce::jlimit (0.0f, 1.0f, (float) (gainToDb (meter) + 60.0) / 60.0f);
        g.setColour (meter > 1.0f ? theme::warn : theme::good); g.fillRoundedRectangle (mb.withTop (mb.getBottom() - (int) (lv * mb.getHeight())).toFloat(), 3.0f);
    }
    float peakDb() const { float p = -144.0f; for (float v : envelope) p = juce::jmax (p, v); return p; }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 8);
        auto head = r.removeFromTop (40);
        head.removeFromLeft (200);
        for (auto& t : tabs) { t.setBounds (head.removeFromLeft (96).reduced (2, 3)); }
        fileBtn.setBounds (head.removeFromRight (64).reduced (2, 3));
        abCopy.setBounds (head.removeFromRight (70).reduced (2, 3)); abBtn.setBounds (head.removeFromRight (44).reduced (2, 3));
        redoBtn.setBounds (head.removeFromRight (64).reduced (2, 3)); undoBtn.setBounds (head.removeFromRight (64).reduced (2, 3));
        sceneBtn.setBounds (head.reduced (10, 3));
        r.removeFromTop (6);
        auto bottom = r.removeFromBottom (150);
        r.removeFromBottom (8);
        for (auto& p : pages) p->setBounds (r);
        auditionArea = bottom.removeFromLeft (200); bottom.removeFromLeft (8);
        meterArea = bottom.removeFromRight (270); bottom.removeFromRight (8);
        mixArea = bottom;
        auto a = auditionArea.reduced (12, 8); a.removeFromTop (22);
        auto row = a.removeFromTop (36); playBtn.setBounds (row.removeFromLeft (70)); row.removeFromLeft (6); soundBtn.setBounds (row);
        a.removeFromTop (6);
        loopTog.setBounds (a.removeFromTop (24)); dryTog.setBounds (a.removeFromTop (24)); matchTog.setBounds (a.removeFromTop (24));
        auto mx = mixArea.reduced (10, 8); mx.removeFromTop (22);
        Knob* ks[] { &kDirect, &kEarly, &kLate, &kPre, &kDecay, &kLow, &kHigh, &kWidth, &kMix, &kOut };
        const int kw = mx.getWidth() / 10;
        for (auto* k : ks) k->setBounds (mx.removeFromLeft (kw).reduced (2, 0));
    }

    ReflectionEditor& editor; ReflectionProcessor& proc;
    std::unique_ptr<Page> pages[4];
    juce::TextButton tabs[4], sceneBtn, undoBtn, redoBtn, abBtn, abCopy, fileBtn, playBtn, soundBtn;
    juce::ToggleButton loopTog, dryTog, matchTog;
    Knob kDirect, kEarly, kLate, kPre, kDecay, kLow, kHigh, kWidth, kMix, kOut;
    juce::Rectangle<int> auditionArea, mixArea, meterArea;
    ReflectionProcessor::Display display; std::vector<float> envelope; float meter = 0;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::TooltipWindow tooltips { this, 700 };
};

ReflectionEditor::ReflectionEditor (ReflectionProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&lnf); juce::LookAndFeel::setDefaultLookAndFeel (&lnf);
    content = std::make_unique<Content> (*this, p);
    addAndMakeVisible (*content);
    setResizable (true, true);
    setResizeLimits (590, 380, 2360, 1520);
    getConstrainer()->setFixedAspectRatio ((double) baseW / baseH);
    setSize (baseW, baseH);
    setWantsKeyboardFocus (true);
    showPage (proc.getState().source == IrSource::Design ? 2 : (proc.getState().source == IrSource::File ? 1 : 0));
    proc.changes.addChangeListener (this);
    startTimerHz (24);
}

ReflectionEditor::~ReflectionEditor()
{
    proc.changes.removeChangeListener (this);
    stopTimer(); content.reset();
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr); setLookAndFeel (nullptr);
}

void ReflectionEditor::paint (juce::Graphics& g) { g.fillAll (theme::bg); }

void ReflectionEditor::resized()
{   // the layout is designed for baseW x baseH and scaled as a whole
    if (content == nullptr) return;
    const float s = juce::jmin ((float) getWidth() / baseW, (float) getHeight() / baseH);
    content->setTransform (juce::AffineTransform::scale (s));
    content->setBounds (0, 0, baseW, baseH);
    for (auto* c : getChildren()) if (c != content.get()) c->setBounds (getLocalBounds());
}

void ReflectionEditor::showPage (int index)
{
    index = juce::jlimit (0, 3, index);
    for (int i = 0; i < 4; ++i) { content->pages[i]->setVisible (i == index); content->tabs[i].setToggleState (i == index, juce::dontSendNotification); }
    content->pages[index]->refresh();
}

bool ReflectionEditor::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) { proc.undo(); return true; }
    if (k == juce::KeyPress ('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0)) { proc.redo(); return true; }
    if (k == juce::KeyPress::spaceKey) { content->togglePlay(); return true; }
    return false;
}

void ReflectionEditor::changeListenerCallback (juce::ChangeBroadcaster*) { content->refresh(); }

void ReflectionEditor::timerCallback()
{
    const float pk = proc.outputPeak.exchange (0.0f);
    content->meter = juce::jmax (pk, content->meter * 0.82f);
    content->playBtn.setButtonText (proc.isPreviewPlaying() ? "Stop" : "Play");
    content->playBtn.setToggleState (proc.isPreviewPlaying(), juce::dontSendNotification);
    content->repaint (content->meterArea);
}
