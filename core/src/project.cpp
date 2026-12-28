#include "cbr2/project.h"
#include "cbr2/audiofile.h"
#include "cbr2/capture.h"
#include <cstdio>

namespace cbr2 {

namespace {
const char* const kEditKinds[] { "trim", "fade", "envelope", "darken", "reverse", "preDelay", "removePreDelay", "decayScale", "bandDecay",
                                 "balance", "eq", "gate", "tighten", "swell", "lessEarly", "normalize", "stereoWidth", "noiseFloorTail" };
const char* const kEqTypes[] { "peak", "lowShelf", "highShelf", "lowCut", "highCut" };
const char* const kDesignMethods[] { "fdn", "noise", "modal", "spring", "plate", "tapeEcho", "chamber", "impossible" };
const char* const kSources[] { "space", "design", "file" };
template <size_t N> int indexOf (const char* const (&names)[N], const std::string& s, int fallback)
{
    for (size_t i = 0; i < N; ++i) if (s == names[i]) return (int) i;
    return fallback;
}
std::string limited (const std::string& s, size_t n) { return s.size() > n ? s.substr (0, n) : s; }

Json vecToJson (const Vec3& v) { Json a = Json::array(); a.push (v.x); a.push (v.y); a.push (v.z); return a; }
Vec3 vecFromJson (const Json& j, const Vec3& fb)
{
    if (! j.isArray() || j.size() < 3) return fb;
    return { j[(size_t) 0].asNumber (fb.x), j[(size_t) 1].asNumber (fb.y), j[(size_t) 2].asNumber (fb.z) };
}
Json bandsToJson (const BandArray& b) { Json a = Json::array(); for (double v : b) a.push (v); return a; }
BandArray bandsFromJson (const Json& j, const BandArray& fb, double lo, double hi)
{
    BandArray o = fb;
    if (j.isArray()) for (size_t i = 0; i < (size_t) kNumBands && i < j.size(); ++i) o[i] = sanitize (j[i].asNumber (fb[i]), lo, hi, fb[i]);
    return o;
}
Json optNumber (double v) { return std::isfinite (v) ? Json (v) : Json(); }
}

void sanitizeProject (ProjectState& p)
{
    p.engineVersion = clampv (p.engineVersion, 200, kEngineVersion);
    p.source = (IrSource) clampv ((int) p.source, 0, 2);
    sanitizeScene (p.space.room, p.space.source, p.space.listener);
    p.space.sourceWidth = sanitize (p.space.sourceWidth, 0.0, 30.0, 1.0);
    p.space.quality = clampv (p.space.quality, 0, 2);
    p.space.mic = limited (p.space.mic, 64); p.space.hrtf = limited (p.space.hrtf, 256);
    if (std::isfinite (p.space.micAngleDeg)) p.space.micAngleDeg = clampv (p.space.micAngleDeg, 0.0, 180.0);
    if (std::isfinite (p.space.micSpacingM)) p.space.micSpacingM = clampv (p.space.micSpacingM, 0.0, 10.0);
    auto& m = p.mix;
    m.directDb = sanitize (m.directDb, -120.0, 24.0, 0.0); m.earlyDb = sanitize (m.earlyDb, -120.0, 24.0, 0.0); m.lateDb = sanitize (m.lateDb, -120.0, 24.0, 0.0);
    m.preDelayMs = sanitize (m.preDelayMs, 0.0, 500.0, 0.0);
    m.stretch = sanitize (m.stretch, 0.25, 4.0, 1.0);
    m.lowCutHz = sanitize (m.lowCutHz, 10.0, 2000.0, 20.0); m.highCutHz = sanitize (m.highCutHz, 500.0, 22000.0, 20000.0);
    m.width = sanitize (m.width, 0.0, 2.0, 1.0);
    m.mixPercent = sanitize (m.mixPercent, 0.0, 100.0, 100.0); m.outputDb = sanitize (m.outputDb, -60.0, 24.0, 0.0);
    auto& d = p.design;
    d.method = (DesignMethod) clampv ((int) d.method, 0, 7);
    d.sampleRate = sanitize (d.sampleRate, kMinSampleRate, kMaxSampleRate, 48000.0);
    d.channels = clampv (d.channels, 1, 2);
    d.seconds = sanitize (d.seconds, 0.0, kMaxIrSeconds, 0.0);
    for (auto& t : d.t60) t = sanitize (t, 0.02, 30.0, 1.0);
    d.preDelayMs = sanitize (d.preDelayMs, 0.0, 500.0, 0.0);
    for (double* v : { &d.size, &d.density, &d.diffusion, &d.modulation, &d.brightness, &d.character, &d.character2 }) *v = sanitize (*v, 0.0, 1.0, 0.5);
    d.width = sanitize (d.width, 0.0, 2.0, 1.0);
    if (p.edit.ops.size() > 64) p.edit.ops.resize (64);
    for (auto& op : p.edit.ops)
    {
        op.kind = (EditOp::Kind) clampv ((int) op.kind, 0, (int) EditOp::NoiseFloorTail);
        for (double* v : { &op.a, &op.b, &op.c, &op.d }) *v = sanitize (*v, -1e6, 1e6, 0.0);
        for (auto& b : op.bands) b = sanitize (b, 0.05, 20.0, 1.0);
        if (op.envelope.size() > 4096) op.envelope.resize (4096);
        if (op.eq.size() > 32) op.eq.resize (32);
        for (auto& e : op.envelope) { e.t = sanitize (e.t, 0.0, kMaxIrSeconds, 0.0); e.gainDb = sanitize (e.gainDb, -120.0, 24.0, 0.0); }
        for (auto& e : op.eq) { e.type = (EqBand::Type) clampv ((int) e.type, 0, 4); e.hz = sanitize (e.hz, 10.0, 40000.0, 1000.0); e.gainDb = sanitize (e.gainDb, -36.0, 36.0, 0.0); e.q = sanitize (e.q, 0.1, 20.0, 0.7); }
    }
    p.name = limited (p.name, 200); p.notes = limited (p.notes, 4000); p.fileName = limited (p.fileName, 500);
}

Json projectToJson (const ProjectState& p)
{
    Json root = Json::object();
    root.set ("schema", "cb-reflection/2").set ("engineVersion", p.engineVersion).set ("name", p.name).set ("notes", p.notes)
        .set ("source", kSources[clampv ((int) p.source, 0, 2)]);
    {
        const auto& s = p.space;
        Json room = Json::object(), faces = Json::array();
        for (const auto& f : s.room.faces)
        {
            Json m = Json::object(); m.set ("id", f.id).set ("name", f.name).set ("absorption", bandsToJson (f.absorption)).set ("scattering", bandsToJson (f.scattering));
            faces.push (m);
        }
        Json air = Json::object(); air.set ("temperatureC", s.room.air.temperatureC).set ("humidityPercent", s.room.air.humidityPercent).set ("pressureKPa", s.room.air.pressureKPa);
        room.set ("size", vecToJson (s.room.size)).set ("faces", faces).set ("air", air).set ("decayTrim", bandsToJson (s.room.decayTrim)).set ("furnishing", s.room.furnishing);
        Json src = Json::object(); src.set ("position", vecToJson (s.source.position)).set ("yaw", s.source.yawDeg).set ("pitch", s.source.pitchDeg)
            .set ("directivity", s.source.directivity).set ("stereo", s.stereoSource).set ("width", s.sourceWidth);
        Json lis = Json::object(); lis.set ("position", vecToJson (s.listener.position)).set ("yaw", s.listener.yawDeg).set ("pitch", s.listener.pitchDeg);
        Json mic = Json::object(); mic.set ("id", s.mic).set ("angle", optNumber (s.micAngleDeg)).set ("spacing", optNumber (s.micSpacingM)).set ("hrtf", s.hrtf);
        Json sp = Json::object(); sp.set ("room", room).set ("source", src).set ("listener", lis).set ("mic", mic).set ("quality", s.quality).set ("modes", s.modes).set ("seed", (double) (s.seed & 0xFFFFFFFFull));
        root.set ("space", sp);
    }
    {
        const auto& d = p.design; Json j = Json::object();
        j.set ("method", kDesignMethods[clampv ((int) d.method, 0, 7)]).set ("seed", (double) (d.seed & 0xFFFFFFFFull)).set ("seconds", d.seconds).set ("t60", bandsToJson (d.t60))
         .set ("preDelayMs", d.preDelayMs).set ("size", d.size).set ("density", d.density).set ("diffusion", d.diffusion).set ("modulation", d.modulation)
         .set ("brightness", d.brightness).set ("width", d.width).set ("character", d.character).set ("character2", d.character2);
        root.set ("design", j);
    }
    { Json f = Json::object(); f.set ("name", p.fileName); root.set ("file", f); }
    {
        Json e = Json::object(), ops = Json::array();
        for (const auto& op : p.edit.ops)
        {
            Json o = Json::object();
            o.set ("kind", kEditKinds[clampv ((int) op.kind, 0, 17)]).set ("enabled", op.enabled).set ("a", op.a).set ("b", op.b).set ("c", op.c).set ("d", op.d);
            if (op.kind == EditOp::BandDecay) o.set ("bands", bandsToJson (op.bands));
            if (op.kind == EditOp::Envelope) { Json pts = Json::array(); for (const auto& pt : op.envelope) { Json q = Json::array(); q.push (pt.t); q.push (pt.gainDb); pts.push (q); } o.set ("envelope", pts); }
            if (op.kind == EditOp::Eq) { Json bands = Json::array(); for (const auto& b : op.eq) { Json q = Json::object(); q.set ("type", kEqTypes[clampv ((int) b.type, 0, 4)]).set ("hz", b.hz).set ("gainDb", b.gainDb).set ("q", b.q).set ("enabled", b.enabled); bands.push (q); } o.set ("eq", bands); }
            ops.push (o);
        }
        e.set ("keepLoudness", p.edit.keepLoudness).set ("ops", ops);
        root.set ("edit", e);
    }
    {
        const auto& m = p.mix; Json j = Json::object();
        j.set ("directDb", m.directDb).set ("earlyDb", m.earlyDb).set ("lateDb", m.lateDb).set ("preDelayMs", m.preDelayMs).set ("stretch", m.stretch)
         .set ("lowCutHz", m.lowCutHz).set ("highCutHz", m.highCutHz).set ("width", m.width).set ("autoLevel", m.autoLevel).set ("mixPercent", m.mixPercent).set ("outputDb", m.outputDb);
        root.set ("mix", j);
    }
    return root;
}

bool projectFromJson (const Json& root, ProjectState& out, std::string* error)
{
    auto fail = [&] (const char* m) { if (error) *error = m; return false; };
    if (! root.isObject()) return fail ("Recipe is not a JSON object");
    const std::string schema = root["schema"].asString();
    if (schema.rfind ("cb-reflection/", 0) != 0) return fail ("Not a CB Reflection recipe");
    if (schema != "cb-reflection/2") return fail ("Recipe was made with a newer or unknown schema");
    ProjectState p;
    p.engineVersion = root["engineVersion"].asInt (kEngineVersion);
    p.name = root["name"].asString(); p.notes = root["notes"].asString();
    p.source = (IrSource) indexOf (kSources, root["source"].asString(), 0);
    if (const Json& sp = root["space"]; sp.isObject())
    {
        auto& s = p.space;
        const Json& room = sp["room"];
        s.room.size = vecFromJson (room["size"], s.room.size);
        if (const Json& faces = room["faces"]; faces.isArray())
            for (size_t i = 0; i < (size_t) kNumFaces && i < faces.size(); ++i)
            {
                const Json& f = faces[i];
                Material m = findMaterial (f.isString() ? f.asString() : f["id"].asString());
                if (f.isObject())
                {
                    if (f.has ("id")) m.id = f["id"].asString();
                    if (f.has ("name")) m.name = f["name"].asString();
                    m.absorption = bandsFromJson (f["absorption"], m.absorption, 0.001, 1.0);
                    m.scattering = bandsFromJson (f["scattering"], m.scattering, 0.0, 0.99);
                }
                s.room.faces[i] = m;
            }
        const Json& air = room["air"];
        s.room.air.temperatureC = air.number ("temperatureC", 20, -30, 50); s.room.air.humidityPercent = air.number ("humidityPercent", 50, 5, 100); s.room.air.pressureKPa = air.number ("pressureKPa", 101.325, 60, 110);
        s.room.decayTrim = bandsFromJson (room["decayTrim"], s.room.decayTrim, 0.25, 4.0);
        s.room.furnishing = room.number ("furnishing", 0.0, 0.0, 1.0);
        const Json& src = sp["source"];
        s.source.position = vecFromJson (src["position"], s.source.position);
        s.source.yawDeg = src.number ("yaw", 180, -36000, 36000); s.source.pitchDeg = src.number ("pitch", 0, -90, 90);
        s.source.directivity = src["directivity"].asString ("omni");
        s.stereoSource = src["stereo"].asBool (false); s.sourceWidth = src.number ("width", 1.0, 0, 30);
        const Json& lis = sp["listener"];
        s.listener.position = vecFromJson (lis["position"], s.listener.position);
        s.listener.yawDeg = lis.number ("yaw", 0, -36000, 36000); s.listener.pitchDeg = lis.number ("pitch", 0, -90, 90);
        const Json& mic = sp["mic"];
        s.mic = mic["id"].asString ("ortf"); s.hrtf = mic["hrtf"].asString ("kemar");
        s.micAngleDeg = mic["angle"].isNumber() ? mic["angle"].asNumber() : std::nan ("");
        s.micSpacingM = mic["spacing"].isNumber() ? mic["spacing"].asNumber() : std::nan ("");
        s.quality = (int) sp.number ("quality", 1, 0, 2); s.modes = sp["modes"].asBool (true);
        s.seed = (uint64_t) sp.number ("seed", 1, 0, 4294967295.0);
    }
    if (const Json& j = root["design"]; j.isObject())
    {
        auto& d = p.design;
        d.method = (DesignMethod) indexOf (kDesignMethods, j["method"].asString(), 0);
        d.seed = (uint64_t) j.number ("seed", 1, 0, 4294967295.0); d.seconds = j.number ("seconds", 0, 0, kMaxIrSeconds);
        d.t60 = bandsFromJson (j["t60"], d.t60, 0.02, 30.0);
        d.preDelayMs = j.number ("preDelayMs", 0, 0, 500); d.size = j.number ("size", 0.5, 0, 1); d.density = j.number ("density", 0.7, 0, 1);
        d.diffusion = j.number ("diffusion", 0.7, 0, 1); d.modulation = j.number ("modulation", 0.1, 0, 1); d.brightness = j.number ("brightness", 0.5, 0, 1);
        d.width = j.number ("width", 1, 0, 2); d.character = j.number ("character", 0.5, 0, 1); d.character2 = j.number ("character2", 0.5, 0, 1);
    }
    p.fileName = root["file"]["name"].asString();
    if (const Json& e = root["edit"]; e.isObject())
    {
        p.edit.keepLoudness = e["keepLoudness"].asBool (false);
        const Json& ops = e["ops"];
        for (size_t i = 0; i < ops.size() && i < 64; ++i)
        {
            const Json& o = ops[i]; if (! o.isObject()) continue;
            const int kind = indexOf (kEditKinds, o["kind"].asString(), -1); if (kind < 0) continue;
            EditOp op; op.kind = (EditOp::Kind) kind; op.enabled = o["enabled"].asBool (true);
            op.a = o.number ("a", 0, -1e6, 1e6); op.b = o.number ("b", 0, -1e6, 1e6); op.c = o.number ("c", 0, -1e6, 1e6); op.d = o.number ("d", 0, -1e6, 1e6);
            op.bands = bandsFromJson (o["bands"], op.bands, 0.05, 20.0);
            const Json& env = o["envelope"];
            for (size_t k = 0; k < env.size() && k < 4096; ++k) if (env[k].isArray() && env[k].size() >= 2) op.envelope.push_back ({ env[k][(size_t) 0].asNumber(), env[k][(size_t) 1].asNumber() });
            const Json& eq = o["eq"];
            for (size_t k = 0; k < eq.size() && k < 32; ++k)
            {
                EqBand b; b.type = (EqBand::Type) indexOf (kEqTypes, eq[k]["type"].asString(), 0);
                b.hz = eq[k].number ("hz", 1000, 10, 40000); b.gainDb = eq[k].number ("gainDb", 0, -36, 36); b.q = eq[k].number ("q", 0.7, 0.1, 20); b.enabled = eq[k]["enabled"].asBool (true);
                op.eq.push_back (b);
            }
            p.edit.ops.push_back (std::move (op));
        }
    }
    if (const Json& j = root["mix"]; j.isObject())
    {
        auto& m = p.mix;
        m.directDb = j.number ("directDb", 0, -120, 24); m.earlyDb = j.number ("earlyDb", 0, -120, 24); m.lateDb = j.number ("lateDb", 0, -120, 24);
        m.preDelayMs = j.number ("preDelayMs", 0, 0, 500); m.stretch = j.number ("stretch", 1, 0.25, 4);
        m.lowCutHz = j.number ("lowCutHz", 20, 10, 2000); m.highCutHz = j.number ("highCutHz", 20000, 500, 22000);
        m.width = j.number ("width", 1, 0, 2); m.autoLevel = j["autoLevel"].asBool (true);
        m.mixPercent = j.number ("mixPercent", 100, 0, 100); m.outputDb = j.number ("outputDb", 0, -60, 24);
    }
    sanitizeProject (p);
    out = std::move (p);
    return true;
}

std::string projectToRecipe (const ProjectState& p) { return projectToJson (p).dump (2); }

bool projectFromRecipe (const std::string& text, ProjectState& out, std::string* error)
{
    Json j; std::string err;
    if (! parseJson (text, j, &err)) { if (error) *error = "Recipe is not valid JSON (" + err + ")"; return false; }
    if (j.isObject() && j["schema"].asString().rfind ("cb-reflection/", 0) == 0) return projectFromJson (j, out, error);
    return importLegacyRecipe (text, out, error);
}

bool importLegacyRecipe (const std::string& text, ProjectState& out, std::string* error)
{
    // CB Spaces / CB Reflection 1 recipes described a shoebox with one damping value, a source given by
    // distance / direction / height and a microphone name. Field names varied, so this reads the common
    // spellings and maps them onto the new model. The result is similar, not identical.
    Json j; std::string err;
    if (! parseJson (text, j, &err) || ! j.isObject()) { if (error) *error = "Not a recognisable recipe"; return false; }
    auto find = [&] (std::initializer_list<const char*> keys, const Json& scope) -> const Json&
    {
        static const Json none;
        for (auto* k : keys) if (scope.has (k)) return scope[k];
        return none;
    };
    const Json& roomJ = j["room"].isObject() ? j["room"] : j;
    const Json& w = find ({ "width", "w", "x", "roomWidth" }, roomJ), &d = find ({ "depth", "length", "d", "y", "roomDepth", "roomLength" }, roomJ), &h = find ({ "height", "h", "z", "roomHeight" }, roomJ);
    if (! (w.isNumber() && d.isNumber() && h.isNumber())) { if (error) *error = "Recipe has no room dimensions"; return false; }
    ProjectState p; auto& s = p.space;
    s.room.size = { w.asNumber(), d.asNumber(), h.asNumber() };
    const Json& damp = find ({ "damping", "absorption", "damp" }, roomJ.has ("damping") || roomJ.has ("absorption") || roomJ.has ("damp") ? roomJ : j);
    if (damp.isNumber())
    {
        const double a = clampv (damp.asNumber(), 0.01, 0.95);
        Material m = findMaterial ("plaster"); m.id = "legacy"; m.name = "Imported damping";
        // version 1 used one broadband value; give it the gentle high-frequency tilt of real rooms
        for (int b = 0; b < kNumBands; ++b) m.absorption[(size_t) b] = clampv (a * (0.75 + 0.07 * b), 0.01, 0.97);
        for (auto& f : s.room.faces) f = m;
    }
    const Json& srcJ = j["source"].isObject() ? j["source"] : j;
    const double dist = find ({ "distance", "dist" }, srcJ).asNumber (2.5), az = find ({ "azimuth", "angle", "direction", "pan" }, srcJ).asNumber (0.0);
    const double sh = find ({ "sourceHeight", "elevation" }, srcJ).asNumber (1.5);
    s.listener.position = { s.room.size.x * 0.5, s.room.size.y * 0.3, 1.5 };
    s.source.position = { s.listener.position.x + dist * std::sin (az * kPi / 180.0), s.listener.position.y + dist * std::cos (az * kPi / 180.0), sh };
    std::string mic = find ({ "mic", "microphone" }, j).asString ("ortf");
    for (auto& c : mic) c = (char) std::tolower ((unsigned char) c);
    s.mic = mic == "mono" ? "mono_omni" : mic;
    p.name = find ({ "name", "title" }, j).asString ("Imported");
    sanitizeProject (p);
    out = std::move (p);
    return true;
}

// ---------------------------------------------------------------------------------------------
IrBuilder::IrBuilder() = default;

void IrBuilder::setHrtf (const std::string& id, std::shared_ptr<const HrtfSet> set)
{
    std::lock_guard<std::mutex> lock (mutex);
    for (auto& h : hrtfs) if (h.first == id) { h.second = std::move (set); return; }
    hrtfs.emplace_back (id, std::move (set));
}

std::shared_ptr<const HrtfSet> IrBuilder::hrtf (const std::string& id) const
{
    std::lock_guard<std::mutex> lock (mutex);
    for (auto& h : hrtfs) if (h.first == id && h.second != nullptr) return h.second;
    for (auto& h : hrtfs) if (h.first == "kemar" && h.second != nullptr && id != "sphere") return h.second;
    for (auto& h : hrtfs) if (h.first == "sphere") return h.second;
    auto s = std::make_shared<HrtfSet> (makeSphericalHeadHrtf());
    const_cast<IrBuilder*> (this)->hrtfs.emplace_back ("sphere", s);
    return s;
}

std::shared_ptr<Receiver> IrBuilder::makeReceiver (const SpaceState& s) const
{
    // receivers hold prepared tables (HRTF models are expensive), so keep them between builds
    char key[256]; const auto set = s.mic == "binaural" ? hrtf (s.hrtf) : nullptr;
    std::snprintf (key, sizeof (key), "%.60s|%.4f|%.4f|%p", s.mic.c_str(), std::isfinite (s.micAngleDeg) ? s.micAngleDeg : -1.0, std::isfinite (s.micSpacingM) ? s.micSpacingM : -1.0, (const void*) set.get());
    {
        std::lock_guard<std::mutex> lock (mutex);
        for (auto& r : receivers) if (r.first == key) return r.second;
    }
    auto rx = createReceiver (s);
    std::lock_guard<std::mutex> lock (mutex);
    receivers.emplace_back (key, rx);
    if (receivers.size() > 8) receivers.erase (receivers.begin());
    return rx;
}

std::shared_ptr<Receiver> IrBuilder::createReceiver (const SpaceState& s) const
{
    if (s.mic == "binaural") return makeBinauralReceiver (hrtf (s.hrtf), true);
    if (s.mic == "ambi1") return makeAmbisonicReceiver (1);
    if (s.mic == "ambi3") return makeAmbisonicReceiver (3);
    return makeMicReceiver (makeMicArray (s.mic, s.micAngleDeg, s.micSpacingM));
}

std::shared_ptr<RoomResponse> IrBuilder::simulate (const SpaceState& s, const Vec3& sourcePos, double stretch, const std::atomic<bool>* cancel)
{
    RoomSpec room = s.room; SourceSpec src = s.source; ListenerSpec lis = s.listener;
    src.position = sourcePos;
    for (auto& t : room.decayTrim) t = clampv (t * stretch, 0.25, 4.0);
    sanitizeScene (room, src, lis);
    std::string key; key.reserve (2048);
    auto add = [&] (double v) { char b[32]; std::snprintf (b, sizeof (b), "%.6g,", v); key += b; };
    add (room.size.x); add (room.size.y); add (room.size.z);
    for (const auto& f : room.faces) { for (double v : f.absorption) add (v); for (double v : f.scattering) add (v); }
    add (room.air.temperatureC); add (room.air.humidityPercent); add (room.air.pressureKPa);
    for (double v : room.decayTrim) add (v);
    add (room.furnishing);
    add (src.position.x); add (src.position.y); add (src.position.z); add (src.yawDeg); add (src.pitchDeg); key += src.directivity;
    add (lis.position.x); add (lis.position.y); add (lis.position.z); add (s.quality); add (s.modes); add ((double) s.seed);
    {
        std::lock_guard<std::mutex> lock (mutex);
        for (auto& e : cache) if (e.key == key) return e.response;
    }
    SimOptions so; so.quality = (Quality) clampv (s.quality, 0, 2); so.modes = s.modes; so.seed = s.seed; so.cancel = cancel;
    auto rr = simulateRoom (room, src, lis, so);
    if (rr == nullptr || rr->cancelled) return nullptr;
    std::lock_guard<std::mutex> lock (mutex);
    cache.push_back ({ key, rr });
    if (cache.size() > 6) cache.erase (cache.begin());
    return rr;
}

namespace {
struct Parts { AudioBuffer direct, early, late; };

void shiftRight (std::vector<float>& x, int n)
{
    if (n <= 0) return;
    x.insert (x.begin(), (size_t) n, 0.0f);
}

/// Balance, pre-delay, filters and width for one input's set of output channels.
AudioBuffer mixParts (Parts& p, const MixState& m, bool stereoPairs)
{
    const double sr = p.direct.sampleRate;
    const int C = p.direct.numChannels();
    const float gd = m.directDb <= -90 ? 0.0f : (float) dbToGain (m.directDb), ge = m.earlyDb <= -90 ? 0.0f : (float) dbToGain (m.earlyDb), gl = m.lateDb <= -90 ? 0.0f : (float) dbToGain (m.lateDb);
    const int pre = (int) std::lround (m.preDelayMs * 0.001 * sr);
    const int n = std::max ({ p.direct.numSamples(), p.early.numSamples(), p.late.numSamples() });
    AudioBuffer rev (C, n, sr);
    for (int c = 0; c < C; ++c)
    {
        auto& r = rev.ch[(size_t) c];
        const auto& e = p.early.ch[(size_t) c]; const auto& l = p.late.ch[(size_t) c];
        for (size_t i = 0; i < e.size(); ++i) r[i] += ge * e[i];
        for (size_t i = 0; i < l.size(); ++i) r[i] += gl * l[i];
        if (m.lowCutHz > 21.0) { auto f1 = Biquad::highpass (sr, m.lowCutHz), f2 = f1; f1.processBlock (r.data(), n); f2.processBlock (r.data(), n); }
        if (m.highCutHz < 19900.0 && m.highCutHz < 0.45 * sr) { auto f1 = Biquad::lowpass (sr, m.highCutHz), f2 = f1; f1.processBlock (r.data(), n); f2.processBlock (r.data(), n); }
    }
    if (stereoPairs && C == 2 && std::abs (m.width - 1.0) > 1e-3)
    {
        const float w = (float) m.width;
        for (int i = 0; i < n; ++i)
        {
            const float mid = 0.5f * (rev.ch[0][(size_t) i] + rev.ch[1][(size_t) i]), side = 0.5f * (rev.ch[0][(size_t) i] - rev.ch[1][(size_t) i]) * w;
            rev.ch[0][(size_t) i] = mid + side; rev.ch[1][(size_t) i] = mid - side;
        }
    }
    AudioBuffer out (C, n + pre, sr);
    for (int c = 0; c < C; ++c)
    {
        auto& o = out.ch[(size_t) c];
        const auto& d = p.direct.ch[(size_t) c];
        for (size_t i = 0; i < d.size(); ++i) o[i] = gd * d[i];
        const auto& r = rev.ch[(size_t) c];
        for (int i = 0; i < n; ++i) o[(size_t) (i + pre)] += r[(size_t) i];
    }
    return out;
}
}

BuiltIr IrBuilder::build (const ProjectState& stateIn, double sampleRate, const AudioBuffer* fileIr, const std::atomic<bool>* cancel)
{
    ProjectState st = stateIn; sanitizeProject (st);
    const double sr = sanitize (sampleRate, kMinSampleRate, kMaxSampleRate, 48000.0);
    auto cancelled = [&] { return cancel != nullptr && cancel->load (std::memory_order_relaxed); };
    BuiltIr out;
    std::vector<AudioBuffer> perInput;

    if (st.source == IrSource::Space)
    {
        const auto& s = st.space;
        auto rx = makeReceiver (s);
        std::vector<Vec3> positions;
        if (s.stereoSource && s.sourceWidth > 0.01)
        {
            const Vec3 left = ListenerFrame::fromAngles (s.source.yawDeg, 0).left;
            // a source facing the listener has its own left on the listener's right
            positions = { s.source.position + left * (0.5 * s.sourceWidth), s.source.position - left * (0.5 * s.sourceWidth) };
        }
        else positions = { s.source.position };
        for (size_t i = 0; i < positions.size(); ++i)
        {
            auto rr = simulate (s, positions[i], st.mix.stretch, cancel);
            if (rr == nullptr || cancelled()) return {};
            RenderOptions ro; ro.sampleRate = sr; ro.seed = s.seed * 31 + i; ro.cancel = cancel;
            auto r = renderRoom (*rr, *rx, s.listener.yawDeg, s.listener.pitchDeg, ro);
            if (! r.valid() || cancelled()) return {};
            Parts p { std::move (r.direct), std::move (r.early), std::move (r.late) };
            if (s.mic == "ambi1" || s.mic == "ambi3")     // AmbiX output: SN3D
                for (auto* b : { &p.direct, &p.early, &p.late }) for (int c = 0; c < b->numChannels(); ++c) { const float g = (float) n3dToSn3d (c); for (auto& v : b->ch[(size_t) c]) v *= g; }
            perInput.push_back (mixParts (p, st.mix, true));
            if (i == 0) out.room = rr;
        }
        out.numOutputs = rx->numOutputs();
    }
    else
    {
        AudioBuffer src;
        if (st.source == IrSource::Design)
        {
            DesignParams d = st.design; d.sampleRate = sr; d.channels = 2;
            src = designIr (d);
        }
        else
        {
            if (fileIr == nullptr || fileIr->numSamples() < 1 || fileIr->numChannels() < 1) return {};
            src = std::abs (fileIr->sampleRate - sr) > 0.5 ? resample (*fileIr, sr) : *fileIr;
            const int maxLen = (int) (kMaxIrSeconds * sr);
            if (src.numChannels() > kMaxChannels) src.ch.resize ((size_t) kMaxChannels);
            if (src.numSamples() > maxLen) for (auto& c : src.ch) c.resize ((size_t) maxLen);
            for (const auto& op : st.edit.ops) if (op.enabled && op.kind == EditOp::NoiseFloorTail) { src = removeNoiseFloor (src, -100.0, 1); break; }
        }
        if (cancelled() || src.numSamples() < 1) return {};
        if (std::abs (st.mix.stretch - 1.0) > 1e-3) { EditChain ch; EditOp op; op.kind = EditOp::DecayScale; op.a = st.mix.stretch; ch.ops.push_back (op); src = applyEdits (src, ch); }
        const int C = src.numChannels();
        const int inputs = C == 4 ? 2 : 1, outs = C == 4 ? 2 : (C == 1 ? 2 : C);
        if (C == 1) src.ch.push_back (src.ch[0]);
        auto seg = segmentIr (src);
        for (int i = 0; i < inputs; ++i)
        {
            Parts p;
            for (auto [dst, from] : { std::pair<AudioBuffer*, AudioBuffer*> { &p.direct, &seg.direct }, { &p.early, &seg.early }, { &p.late, &seg.late } })
            {
                dst->sampleRate = sr;
                for (int o = 0; o < outs; ++o) dst->ch.push_back (from->ch[(size_t) (i * outs + o)]);
            }
            perInput.push_back (mixParts (p, st.mix, true));
        }
        out.numOutputs = outs;
    }
    if (cancelled()) return {};

    out.numInputs = (int) perInput.size();
    size_t len = 0; for (auto& b : perInput) len = std::max (len, (size_t) b.numSamples());
    out.ir.sampleRate = sr;
    for (auto& b : perInput) for (auto& c : b.ch) { c.resize (len, 0.0f); out.ir.ch.push_back (std::move (c)); }
    (void) shiftRight;

    if (! st.edit.ops.empty()) out.ir = applyEdits (out.ir, st.edit);
    if (cancelled()) return {};
    const int maxLen = (int) (kMaxIrSeconds * sr);
    if (out.ir.numSamples() > maxLen) for (auto& c : out.ir.ch) c.resize ((size_t) maxLen);

    if (st.mix.autoLevel)
    {
        const double loud = irLoudnessDb (out.ir);
        if (loud > -150.0)
        {
            // target: a wet signal about as loud as the dry one for a stereo output
            const double target = 10.0 * std::log10 ((double) std::max (1, out.numInputs) * std::min (2, out.numOutputs)) - 3.0;
            out.gainDb = clampv (target - loud, -60.0, 60.0);
            out.ir.applyGain ((float) dbToGain (out.gainDb));
        }
    }
    for (auto& c : out.ir.ch) for (auto& v : c) if (! std::isfinite (v)) v = 0.0f;
    // output names (for exports and displays)
    if (out.numOutputs == 1) out.channelNames = { "M" };
    else if (out.numOutputs == 2) out.channelNames = { "L", "R" };
    else if (st.source == IrSource::Space && st.space.mic == "surround51" && out.numOutputs == 5) out.channelNames = { "L", "R", "C", "Ls", "Rs" };
    else for (int i = 0; i < out.numOutputs; ++i) out.channelNames.push_back ((st.source == IrSource::Space && st.space.mic.rfind ("ambi", 0) == 0 ? "ACN " : "Ch ") + std::to_string (st.source == IrSource::Space && st.space.mic.rfind ("ambi", 0) == 0 ? i : i + 1));
    return out;
}

} // namespace cbr2
