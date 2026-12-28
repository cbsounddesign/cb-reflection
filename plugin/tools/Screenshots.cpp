// Renders all editor pages at several sizes into PNG files (UI regression / smoke test).
//   cbr-screenshots <output-dir> [scene name]
#include "../src/Processor.h"
#include "../src/Editor.h"

class App final : public juce::JUCEApplication, private juce::Timer
{
public:
    const juce::String getApplicationName() override { return "cbr-screenshots"; }
    const juce::String getApplicationVersion() override { return "1.0"; }
    void initialise (const juce::String& cmd) override
    {
        const auto args = juce::StringArray::fromTokens (cmd, true);
        dir = juce::File::getCurrentWorkingDirectory().getChildFile (args.size() > 0 ? args[0].unquoted() : "screenshots");
        dir.createDirectory();
        proc = std::make_unique<ReflectionProcessor>();
        proc->setPlayConfigDetails (2, 2, 48000.0, 512);
        proc->prepareToPlay (48000.0, 512);
        if (args.size() > 1) for (auto& s : cbr2::factoryScenes()) if (juce::String (s.name) == args[1].unquoted()) proc->setState (s.state);
        for (auto& sz : { std::tuple<int, int, const char*> { 1180, 760, "base" }, { 760, 490, "small" }, { 1770, 1140, "large" } })
            for (int p = 0; p < 4; ++p) if (std::get<0> (sz) == 1180 || p == 0) shots.push_back ({ std::get<0> (sz), std::get<1> (sz), std::get<2> (sz), p });
        shots.push_back ({ 1180, 760, "source", 0, "Source" }); shots.push_back ({ 1180, 760, "listener", 0, "Listener" }); shots.push_back ({ 1180, 760, "air", 0, "Air + decay" });
        startTimer (20);
    }
    void timerCallback() override
    {
        juce::AudioBuffer<float> buf (2, 512); juce::MidiBuffer midi;
        buf.clear(); if (ticks == 0) buf.setSample (0, 0, 1.0f);
        proc->processBlock (buf, midi);
        ++ticks;
        if (ed == nullptr)
        {   // wait for the first impulse response
            if (proc->getDisplay().building && ticks < 1500) return;
            ed.reset (dynamic_cast<ReflectionEditor*> (proc->createEditor()));
            index = 0; settle = 0; prepareShot(); return;
        }
        if (++settle < 12) return;
        static const char* const pages[] { "space", "edit", "design", "capture" };
        const auto& s = shots[(size_t) index];
        const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
        const auto file = dir.getChildFile (juce::String (pages[s.page]) + "-" + s.tag + ".png");
        file.deleteFile();
        { juce::FileOutputStream out (file); if (! out.openedOk() || ! juce::PNGImageFormat().writeImageToStream (img, out)) ++failures; }
        std::printf ("%s  %dx%d\n", file.getFileName().toRawUTF8(), img.getWidth(), img.getHeight());
        if (++index < (int) shots.size()) { settle = 0; prepareShot(); return; }
        stopTimer();
        const auto d = proc->getDisplay();
        std::printf ("ir valid: %d, %.2f s\n", d.built != nullptr && d.built->valid(), d.built ? d.built->ir.seconds() : 0.0);
        if (d.built == nullptr || ! d.built->valid()) ++failures;
        ed.reset(); proc.reset();
        setApplicationReturnValue (failures);
        quit();
    }
    void prepareShot()
    {
        const auto& s = shots[(size_t) index]; ed->setSize (s.w, s.h); ed->showPage (s.page);
        if (s.click != nullptr) clickButton (*ed, s.click);
    }
    static bool clickButton (juce::Component& c, const juce::String& text)
    {
        if (auto* b = dynamic_cast<juce::Button*> (&c); b != nullptr && b->isVisible() && b->getButtonText().equalsIgnoreCase (text)) { b->triggerClick(); return true; }
        for (auto* child : c.getChildren()) if (clickButton (*child, text)) return true;
        return false;
    }
    void shutdown() override { ed.reset(); proc.reset(); }
private:
    struct Shot { int w, h; const char* tag; int page; const char* click = nullptr; };
    std::vector<Shot> shots; juce::File dir;
    std::unique_ptr<ReflectionProcessor> proc; std::unique_ptr<ReflectionEditor> ed;
    int ticks = 0, index = 0, settle = 0, failures = 0;
};
START_JUCE_APPLICATION (App)
