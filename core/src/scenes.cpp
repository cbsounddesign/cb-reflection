#include "cbr2/project.h"

namespace cbr2 {

const std::vector<RoomPreset>& roomPresets()
{
    //                                                    left              right             back              front             floor            ceiling
    static const std::vector<RoomPreset> rooms {
        { "booth",       "Vocal booth",      { 1.8, 2.2, 2.3 },  { "acoustic_panel", "acoustic_panel", "foam", "glass_heavy", "carpet_thick", "acoustic_ceiling" }, 0.30 },
        { "bathroom",    "Bathroom",         { 2.4, 3.2, 2.5 },  { "tiles", "tiles", "tiles", "tiles", "tiles", "plaster" }, 0.45 },
        { "bedroom",     "Bedroom",          { 3.6, 4.2, 2.5 },  { "plaster", "curtain_light", "furnished_wall", "plaster", "carpet", "plaster" }, 0.80 },
        { "living",      "Living room",      { 5.2, 6.5, 2.6 },  { "plasterboard", "glass", "bookshelf", "plaster", "wood_floor", "plaster" }, 0.60 },
        { "kitchen",     "Kitchen",          { 3.5, 4.5, 2.5 },  { "tiles", "plaster", "wood_panel", "glass", "linoleum", "plaster" }, 0.45 },
        { "car",         "Car",              { 1.5, 2.6, 1.2 },  { "glass", "glass", "upholstery", "glass", "carpet_thick", "upholstery" }, 0.70 },
        { "control",     "Control room",     { 4.5, 5.8, 2.8 },  { "acoustic_panel", "acoustic_panel", "diffuser", "absorber_thick", "carpet", "acoustic_ceiling" }, 0.50 },
        { "live",        "Studio live room", { 6.5, 8.5, 3.8 },  { "wood_panel", "diffuser", "brick", "glass_heavy", "wood_floor", "acoustic_ceiling" }, 0.35 },
        { "stone",       "Stone drum room",  { 5.0, 7.0, 4.5 },  { "brick", "brick", "stone", "wood_panel", "concrete_painted", "wood_heavy" }, 0.30 },
        { "lecture",     "Lecture room",     { 9.0, 12.0, 3.5 }, { "plaster", "glass", "plaster", "wood_panel", "linoleum", "acoustic_ceiling" }, 0.40 },
        { "stairwell",   "Stairwell",        { 3.0, 6.0, 12.0 }, { "concrete_painted", "concrete_painted", "concrete_painted", "concrete_painted", "stone", "plaster" }, 0.12 },
        { "garage",      "Parking garage",   { 16.0, 30.0, 2.6 },{ "concrete_painted", "concrete_painted", "concrete_rough", "concrete_painted", "concrete_painted", "concrete_painted" }, 0.22 },
        { "club",        "Club",             { 12.0, 18.0, 5.0 },{ "brick", "curtain_heavy", "concrete_rough", "wood_panel", "concrete_painted", "metal" }, 0.45 },
        { "gym",         "Sports hall",      { 24.0, 40.0, 9.0 },{ "brick", "glass", "brick", "brick", "linoleum", "metal" }, 0.30 },
        { "chamber",     "Chamber hall",     { 11.0, 18.0, 8.0 },{ "wood_panel", "wood_panel", "plaster", "wood_panel", "seats_empty", "plaster" }, 0.20 },
        { "concert",     "Concert hall",     { 21.0, 42.0, 17.0 },{ "plaster", "plaster", "wood_panel", "wood_panel", "audience", "plaster" }, 0.45 },
        { "church",      "Church",           { 14.0, 32.0, 16.0 },{ "masonry_ornate", "masonry_ornate", "masonry_ornate", "masonry_ornate", "pews", "plaster" }, 0.45 },
        { "cathedral",   "Cathedral",        { 30.0, 90.0, 30.0 },{ "masonry_ornate", "masonry_ornate", "masonry_ornate", "masonry_ornate", "pews", "masonry_ornate" }, 0.45 },
        { "warehouse",   "Warehouse",        { 30.0, 50.0, 10.0 },{ "metal", "metal", "concrete_rough", "metal", "concrete_painted", "metal" }, 0.32 },
        { "tunnel",      "Tunnel",           { 5.0, 120.0, 4.5 }, { "concrete_rough", "concrete_rough", "concrete_painted", "concrete_painted", "concrete_painted", "concrete_rough" }, 0.05 },
        { "courtyard",   "Courtyard",        { 15.0, 20.0, 15.0 },{ "brick", "brick", "brick", "glass", "stone", "open" }, 0.10 },
        { "forest",      "Forest clearing",  { 40.0, 40.0, 20.0 },{ "forest_edge", "forest_edge", "forest_edge", "forest_edge", "grass", "open" }, 0.20 },
        { "canyon",      "Canyon",           { 30.0, 150.0, 60.0 },{ "rock", "rock", "open", "rock", "rock", "open" }, 0.10 },
        { "cave",        "Cave",             { 9.0, 20.0, 5.0 },  { "rock", "rock", "rock", "rock", "rock", "rock" }, 0.20 },
    };
    return rooms;
}

void applyRoomPreset (SpaceState& s, const RoomPreset& r)
{
    const Vec3 old = s.room.size;
    s.room.size = r.size; s.room.furnishing = r.furnishing;
    for (int f = 0; f < kNumFaces; ++f) s.room.faces[(size_t) f] = findMaterial (r.materials[(size_t) f]);
    // keep relative positions
    for (Vec3* p : { &s.source.position, &s.listener.position })
        for (int a = 0; a < 2; ++a) p->at (a) = (*p)[a] / std::max (old[a], 1e-6) * r.size[a];
    s.source.position.z = std::min (s.source.position.z, r.size.z * 0.8);
    s.listener.position.z = std::min (s.listener.position.z, r.size.z * 0.8);
    sanitizeScene (s.room, s.source, s.listener);
}

namespace {
struct SceneDef
{
    const char* name; const char* category; const char* description; const char* room;
    double sx, sy, sz;      // source, relative (0..1) in x / y, metres in z
    double lx, ly, lz;      // listener
    const char* mic; const char* directivity; bool stereo; double width;
    double earlyDb, lateDb, preDelayMs;
};
const SceneDef kScenes[] {
    { "Vocal booth, close",        "Small",   "Dry, intimate voice-over booth",                      "booth",     0.50, 0.70, 1.5,  0.50, 0.35, 1.5, "mono_card", "voice", false, 0, 0, 0, 0 },
    { "Tiled bathroom",            "Small",   "Hard, bright, ringing – the classic bathroom",        "bathroom",  0.35, 0.75, 1.5,  0.60, 0.30, 1.6, "binaural", "voice", false, 0, 0, 0, 0 },
    { "Bedroom, next to you",      "Small",   "Soft furnished room, source at arm's length",         "bedroom",   0.40, 0.60, 1.2,  0.55, 0.35, 1.2, "binaural", "voice", false, 0, 0, 0, 0 },
    { "Living room stereo",        "Small",   "Speakers in a normal living room, listener on the sofa", "living", 0.50, 0.85, 1.0,  0.50, 0.30, 1.1, "binaural", "loudspeaker", true, 2.2, 0, 0, 0 },
    { "Kitchen conversation",      "Small",   "Reflective kitchen, speaker across the table",        "kitchen",   0.60, 0.70, 1.4,  0.40, 0.30, 1.3, "ortf", "voice", false, 0, 0, 0, 0 },
    { "Inside the car",            "Small",   "Dashboard speakers heard from the driver's seat",     "car",       0.50, 0.90, 0.7,  0.30, 0.45, 0.95, "binaural", "loudspeaker", true, 1.1, 0, 0, 0 },
    { "Control room monitors",     "Studio",  "Treated control room, near-field monitors",           "control",   0.50, 0.78, 1.3,  0.50, 0.45, 1.25, "binaural", "loudspeaker", true, 1.6, 0, 0, 0 },
    { "Live room, drum overheads", "Studio",  "Wooden live room, ORTF pair above the kit",           "live",      0.50, 0.65, 0.9,  0.50, 0.55, 2.2, "ortf", "omni", false, 0, 0, 0, 0 },
    { "Live room, room mics",      "Studio",  "Spaced omnis at the far end of the live room",        "live",      0.50, 0.80, 1.0,  0.50, 0.18, 2.0, "ab", "omni", true, 2.0, 0, 0, 0 },
    { "Stone room drums",          "Studio",  "Explosive drum ambience from a stone room",           "stone",     0.50, 0.75, 0.9,  0.50, 0.20, 2.5, "ab", "omni", false, 0, 0, 2, 0 },
    { "Guitar cab, room mic",      "Studio",  "Amp in the live room, cardioid at three metres",      "live",      0.35, 0.75, 0.5,  0.55, 0.40, 1.2, "mono_card", "guitar_amp", false, 0, 0, 0, 0 },
    { "Lecture hall, back row",    "Speech",  "A voice from the lectern heard at the back",          "lecture",   0.50, 0.90, 1.6,  0.60, 0.15, 1.2, "binaural", "voice", false, 0, 0, 0, 0 },
    { "Stairwell shout",           "Speech",  "Tall concrete stairwell with long flutter",           "stairwell", 0.40, 0.70, 1.6,  0.60, 0.25, 4.5, "ortf", "voice", false, 0, 0, 0, 0 },
    { "Parking garage",            "Large",   "Low concrete ceiling, long dark tail",                "garage",    0.50, 0.75, 1.5,  0.45, 0.30, 1.6, "ortf", "omni", false, 0, 0, 0, 0 },
    { "Club PA from the floor",    "Large",   "Club sound system heard from the dance floor",        "club",      0.50, 0.92, 2.5,  0.50, 0.45, 1.7, "binaural", "loudspeaker", true, 7.0, 0, 0, 0 },
    { "Sports hall announcer",     "Large",   "Boomy gymnasium with a horn loudspeaker",             "gym",       0.50, 0.95, 5.0,  0.45, 0.35, 1.7, "ortf", "loudspeaker", false, 0, 0, 0, 0 },
    { "Chamber hall, row 5",       "Halls",   "String quartet in a small wooden hall",               "chamber",   0.50, 0.85, 1.2,  0.50, 0.50, 1.2, "ortf", "omni", true, 3.0, 0, 0, 0 },
    { "Concert hall, stalls",      "Halls",   "Shoebox concert hall, good seat in the stalls",       "concert",   0.50, 0.88, 1.2,  0.48, 0.55, 1.2, "ortf", "omni", true, 8.0, 0, 0, 0 },
    { "Concert hall, Decca tree",  "Halls",   "Orchestra recorded with a Decca tree above the conductor", "concert", 0.50, 0.90, 1.2, 0.50, 0.80, 3.2, "decca", "omni", true, 10.0, 0, 0, 0 },
    { "Concert hall, balcony",     "Halls",   "Far seat: more hall, less detail",                    "concert",   0.50, 0.90, 1.2,  0.45, 0.10, 9.0, "binaural", "omni", true, 8.0, 0, 0, 0 },
    { "Church, choir",             "Sacred",  "Stone church, choir heard from the nave",             "church",    0.50, 0.90, 1.6,  0.50, 0.40, 1.5, "ab", "voice", true, 5.0, 0, 0, 0 },
    { "Cathedral",                 "Sacred",  "Vast stone cathedral, seven-second tail",             "cathedral", 0.50, 0.85, 1.6,  0.50, 0.55, 1.6, "wide_ab", "omni", true, 6.0, 0, 0, 0 },
    { "Warehouse rave",            "Large",   "Empty metal warehouse",                               "warehouse", 0.50, 0.90, 3.0,  0.50, 0.40, 1.7, "ortf", "loudspeaker", true, 10.0, 0, 0, 0 },
    { "Tunnel",                    "Outdoor", "Long concrete tunnel, source far ahead",              "tunnel",    0.50, 0.60, 1.5,  0.50, 0.35, 1.6, "ortf", "omni", false, 0, 0, 0, 0 },
    { "Courtyard",                 "Outdoor", "Brick courtyard open to the sky",                     "courtyard", 0.45, 0.80, 1.5,  0.55, 0.30, 1.6, "binaural", "voice", false, 0, 0, 0, 0 },
    { "Forest clearing",           "Outdoor", "Open air with soft scattered returns from the trees", "forest",    0.50, 0.65, 1.5,  0.50, 0.45, 1.6, "ortf", "voice", false, 0, 0, 0, 0 },
    { "Canyon call",               "Outdoor", "Rock walls far apart: distinct echoes",               "canyon",    0.40, 0.55, 1.6,  0.60, 0.45, 1.6, "ab", "voice", false, 0, 0, 0, 0 },
    { "Cave",                      "Outdoor", "Rough rock, dense and dark",                          "cave",      0.45, 0.80, 1.4,  0.55, 0.30, 1.5, "binaural", "omni", false, 0, 0, 0, 0 },
    { "Ambisonics, concert hall",  "Immersive", "Third-order AmbiX response for immersive mixes",    "concert",   0.50, 0.88, 1.2,  0.50, 0.55, 1.2, "ambi3", "omni", false, 0, 0, 0, 0 },
    { "5.0 surround, church",      "Immersive", "Five-channel cardioid array in the nave",           "church",    0.50, 0.90, 1.6,  0.50, 0.45, 1.8, "surround51", "omni", false, 0, 0, 0, 0 },
};
}

const std::vector<Scene>& factoryScenes()
{
    static const std::vector<Scene> scenes = []
    {
        std::vector<Scene> v;
        for (const auto& d : kScenes)
        {
            Scene sc; sc.name = d.name; sc.category = d.category; sc.description = d.description;
            auto& p = sc.state; p.name = d.name; p.notes = d.description; p.source = IrSource::Space;
            auto& s = p.space;
            for (const auto& r : roomPresets()) if (r.id == d.room) { s.room.size = r.size; s.room.furnishing = r.furnishing; for (int f = 0; f < kNumFaces; ++f) s.room.faces[(size_t) f] = findMaterial (r.materials[(size_t) f]); }
            s.source.position = { d.sx * s.room.size.x, d.sy * s.room.size.y, d.sz };
            s.listener.position = { d.lx * s.room.size.x, d.ly * s.room.size.y, d.lz };
            // listener looks at the source, source looks at the listener
            const Vec3 to = s.source.position - s.listener.position;
            s.listener.yawDeg = std::atan2 (to.x, to.y) * 180.0 / kPi;
            s.source.yawDeg = std::atan2 (-to.x, -to.y) * 180.0 / kPi;
            s.mic = d.mic; s.source.directivity = d.directivity; s.stereoSource = d.stereo; s.sourceWidth = d.stereo ? d.width : 1.0;
            p.mix.earlyDb = d.earlyDb; p.mix.lateDb = d.lateDb; p.mix.preDelayMs = d.preDelayMs;
            sanitizeProject (p);
            v.push_back (std::move (sc));
        }
        for (const auto& dp : designPresets())
        {
            Scene sc; sc.name = dp.name; sc.category = "Design: " + dp.category; sc.description = dp.description;
            sc.state.name = dp.name; sc.state.notes = dp.description; sc.state.source = IrSource::Design; sc.state.design = dp.params;
            sanitizeProject (sc.state);
            v.push_back (std::move (sc));
        }
        return v;
    }();
    return scenes;
}

} // namespace cbr2
