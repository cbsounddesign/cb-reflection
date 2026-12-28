// The complete, serialisable state of CB Reflection ("project") and the builder that turns it into
// the impulse responses the convolver runs. No UI / plugin framework here.
#pragma once
#include "room.h"
#include "edit.h"
#include "design.h"
#include "json.h"
#include <mutex>

namespace cbr2 {

enum class IrSource { Space = 0, Design = 1, File = 2 };     // File = loaded or measured IR

struct SpaceState
{
    RoomSpec room;
    SourceSpec source;
    bool stereoSource = false;       // true: left/right input are two sources -> true-stereo IR
    double sourceWidth = 1.0;        // metres between the two sources
    ListenerSpec listener;
    std::string mic = "ortf";        // see micArrayList()
    double micAngleDeg = std::nan (""), micSpacingM = std::nan ("");   // NaN = array default
    std::string hrtf = "kemar";      // "kemar", "sphere" or a user set registered with the builder
    int quality = 1;                 // 0 draft, 1 normal, 2 high
    bool modes = true;
    uint64_t seed = 1;
};

struct MixState
{
    double directDb = 0, earlyDb = 0, lateDb = 0;    // <= -90 = off
    double preDelayMs = 0;                           // delays reflections + reverb against the direct sound
    double stretch = 1.0;                            // decay time multiplier
    double lowCutHz = 20, highCutHz = 20000;         // on reflections + reverb
    double width = 1.0;                              // M/S width of reflections + reverb (stereo outputs)
    bool autoLevel = true;                           // loudness-normalise the IR so scenes are comparable
    double mixPercent = 100.0, outputDb = 0.0;       // realtime parameters, stored for recipes
};

struct ProjectState
{
    int engineVersion = kEngineVersion;
    IrSource source = IrSource::Space;
    SpaceState space;
    DesignParams design;
    std::string fileName;            // display name of the loaded / measured IR (the audio lives outside the state)
    EditChain edit;
    MixState mix;
    std::string name, notes;
};

void sanitizeProject (ProjectState&);
Json projectToJson (const ProjectState&);
/// Accepts "cb-reflection/2" recipes; unknown keys are ignored, every value is clamped.
bool projectFromJson (const Json&, ProjectState& out, std::string* error = nullptr);
std::string projectToRecipe (const ProjectState&);
bool projectFromRecipe (const std::string& text, ProjectState& out, std::string* error = nullptr);
/// Best-effort import of CB Spaces / CB Reflection 1 recipes (similar sound, not bit-exact).
bool importLegacyRecipe (const std::string& text, ProjectState& out, std::string* error = nullptr);

struct Scene { std::string name, category, description; ProjectState state; };
const std::vector<Scene>& factoryScenes();
struct RoomPreset { std::string id, name; Vec3 size; std::array<const char*, kNumFaces> materials; double furnishing = 0; };
const std::vector<RoomPreset>& roomPresets();
void applyRoomPreset (SpaceState&, const RoomPreset&);

/// Result of a build: channel index = input * numOutputs + output.
struct BuiltIr
{
    AudioBuffer ir;
    int numInputs = 1, numOutputs = 2;
    std::shared_ptr<const RoomResponse> room;        // Space mode: for the path display and the read-outs
    std::vector<std::string> channelNames;
    double gainDb = 0;                               // auto-level gain that was applied
    bool valid() const { return ir.numSamples() > 0 && ir.numChannels() == numInputs * numOutputs; }
};

/// Builds IRs from project states. Caches the (expensive) room simulations so that changing the
/// microphone, head rotation, balance or edits only re-renders. Thread-safe; one build at a time per instance.
class IrBuilder
{
public:
    IrBuilder();
    void setHrtf (const std::string& id, std::shared_ptr<const HrtfSet> set);
    std::shared_ptr<const HrtfSet> hrtf (const std::string& id) const;
    /// fileIr: the loaded / measured IR for IrSource::File (may be null otherwise).
    BuiltIr build (const ProjectState&, double sampleRate, const AudioBuffer* fileIr = nullptr, const std::atomic<bool>* cancel = nullptr);
    /// The receiver a state asks for (also used by the UI for channel counts).
    std::shared_ptr<Receiver> makeReceiver (const SpaceState&) const;
private:
    struct CacheEntry { std::string key; std::shared_ptr<RoomResponse> response; };
    std::shared_ptr<RoomResponse> simulate (const SpaceState&, const Vec3& sourcePos, double stretch, const std::atomic<bool>* cancel);
    mutable std::mutex mutex;
    std::vector<CacheEntry> cache;
    std::vector<std::pair<std::string, std::shared_ptr<const HrtfSet>>> hrtfs;
    std::shared_ptr<Receiver> createReceiver (const SpaceState&) const;
    mutable std::vector<std::pair<std::string, std::shared_ptr<Receiver>>> receivers;
};

} // namespace cbr2
