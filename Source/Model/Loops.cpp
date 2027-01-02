#include "Edit.h"
#include <numeric>

// The looper's model (docs/looper-engine.md): a loop's layers and settings, in memory and in the file.

namespace lathe
{
namespace loopfade
{
float amountIn (const std::vector<LoopFade>& fades, int64 round) noexcept
{
    for (auto& f : fades)
        if ((round -= f.rounds) < 0)
            return f.amount;
    return fades.empty() ? 0.0f : fades.back().amount;
}

float leftAfter (const std::vector<LoopFade>& fades, double rounds) noexcept
{
    double log = 0.0;
    for (size_t i = 0; i < fades.size() && rounds > 0.0; ++i)
    {
        const double n = i + 1 < fades.size() ? jmin (rounds, (double) fades[i].rounds) : rounds;
        log += n * std::log (jmax (1.0e-6, 1.0 - (double) fades[i].amount));
        rounds -= n;
    }
    return (float) std::exp (log);
}

bool any (const std::vector<LoopFade>& fades) noexcept
{
    return std::any_of (fades.begin(), fades.end(), [] (const LoopFade& f) { return f.amount > 0.0f; });
}
} // namespace loopfade

bool LoopLayer::operator== (const LoopLayer& o) const noexcept
{
    return uid == o.uid && file == o.file && offset == o.offset && start == o.start && length == o.length && fade == o.fade
        && exactlyEqual (gainDb, o.gainDb) && muted == o.muted && undone == o.undone && half == o.half && reverse == o.reverse
        && exactlyEqual (bpm, o.bpm) && pass == o.pass && fades == o.fades;
}

bool LoopInfo::operator== (const LoopInfo& o) const noexcept
{
    return exactlyEqual (length, o.length) && samples == o.samples && bars == o.bars && beatsInBar == o.beatsInBar && half == o.half
        && reverse == o.reverse && exactlyEqual (wear, o.wear);
}

bool LoopSetup::operator== (const LoopSetup& o) const noexcept
{
    return bars == o.bars && beatsInBar == o.beatsInBar && free == o.free && once == o.once && onSound == o.onSound
        && exactlyEqual (sensitivityDb, o.sensitivityDb);
}

const Array<int>& LoopSetup::barChoices()
{
    static const Array<int> choices { 1, 2, 3, 4, 8, 16, 32 };
    return choices;
}

var LoopSetup::toVar() const
{
    DynamicObject::Ptr o = new DynamicObject();
    const LoopSetup usual;
    if (bars != usual.bars)              o->setProperty ("bars", bars);
    if (beatsInBar != usual.beatsInBar)  o->setProperty ("beats", beatsInBar);
    if (free)                            o->setProperty ("free", true);
    if (once)                            o->setProperty ("once", true);
    if (onSound)                         o->setProperty ("onSound", true);
    if (! exactlyEqual (sensitivityDb, usual.sensitivityDb)) o->setProperty ("sensitivity", sensitivityDb);
    return var (o.get());
}

LoopSetup LoopSetup::fromVar (const var& v)
{
    LoopSetup s;
    if (! v.isObject())
        return s;
    s.bars = jlimit (0, 32, (int) v.getProperty ("bars", 0));
    s.beatsInBar = jlimit (1, 32, (int) v.getProperty ("beats", 4));
    s.free = (bool) v.getProperty ("free", false);
    s.once = (bool) v.getProperty ("once", false);
    s.onSound = (bool) v.getProperty ("onSound", false);
    s.sensitivityDb = jlimit (-60.0f, 0.0f, (float) (double) v.getProperty ("sensitivity", s.sensitivityDb));
    return s;
}

String LoopSetup::describe() const
{
    if (free)
        return "Free";
    return (bars == 0 ? String ("Auto") : String (bars) + (bars == 1 ? " bar" : " bars")) + " of " + String (beatsInBar) + (beatsInBar == 1 ? " beat" : " beats");
}

//==============================================================================
void loopToVar (DynamicObject& o, const Clip& c, const std::function<String (const File&)>& path)
{
    DynamicObject::Ptr lo = new DynamicObject();
    const auto& i = c.loop;
    if (i.isFree())          lo->setProperty ("samples", i.samples);
    else                     lo->setProperty ("length", i.length);
    if (i.bars != 0)         lo->setProperty ("bars", i.bars);
    if (i.beatsInBar != 4)   lo->setProperty ("beats", i.beatsInBar);
    if (i.half)              lo->setProperty ("half", true);
    if (i.reverse)           lo->setProperty ("reverse", true);
    if (i.wear > 0.0f)       lo->setProperty ("wear", i.wear);
    o.setProperty ("loop", var (lo.get()));

    // Each layer's file is written as a clip's is ("file"), so Lathe Cloud hashes and shares it the same way.
    Array<var> list;
    for (auto& l : c.layers)
    {
        DynamicObject::Ptr v = new DynamicObject();
        v->setProperty ("id", l.uid);
        v->setProperty ("file", path (l.file));
        v->setProperty ("offset", l.offset);
        v->setProperty ("start", l.start);
        v->setProperty ("length", l.length);
        v->setProperty ("fade", l.fade);
        if (! exactlyEqual (l.gainDb, 0.0f)) v->setProperty ("gain", l.gainDb);
        if (l.muted)         v->setProperty ("muted", true);
        if (l.undone)        v->setProperty ("undone", true);
        if (l.half)          v->setProperty ("half", true);
        if (l.reverse)       v->setProperty ("reverse", true);
        if (l.bpm > 0.0)     v->setProperty ("bpm", l.bpm);
        if (l.pass != 0)     v->setProperty ("pass", l.pass);
        if (loopfade::any (l.fades))
        {
            // "fades": [times round, how much, times round, how much...]
            Array<var> fades;
            for (auto& f : l.fades)
            {
                fades.add (f.rounds);
                fades.add (std::round ((double) f.amount * 10000.0) / 10000.0);
            }
            v->setProperty ("fades", fades);
        }
        list.add (var (v.get()));
    }
    o.setProperty ("layers", list);
}

void loopFromVar (const var& v, Clip& c, const File& baseDir)
{
    auto* list = v["layers"].getArray();
    const auto lo = v["loop"];
    if (list == nullptr || list->isEmpty() || ! lo.isObject())
        return;
    auto& i = c.loop;
    i.samples = jmax ((int64) 0, (int64) lo.getProperty ("samples", 0));
    i.length = i.samples > 0 ? 0.0 : (double) lo.getProperty ("length", 0.0);
    if (i.samples == 0 && ! (i.length >= 0.01 && i.length < 1.0e6))
    {
        i = {};
        return;   // no length: it stays an ordinary clip
    }
    i.bars = jlimit (0, 1024, (int) lo.getProperty ("bars", 0));
    i.beatsInBar = jlimit (1, 32, (int) lo.getProperty ("beats", 4));
    i.half = (bool) lo.getProperty ("half", false);
    i.reverse = (bool) lo.getProperty ("reverse", false);
    i.wear = jlimit (0.0f, 1.0f, (float) (double) lo.getProperty ("wear", 0.0));

    for (auto& lv : *list)
    {
        const auto path = lv["file"].toString();
        if (path.isEmpty())
            continue;
        LoopLayer l;
        l.uid = (int64) lv["id"];
        l.file = File::isAbsolutePath (path) ? File (path) : baseDir.getChildFile (path);
        l.offset = jmax ((int64) 0, (int64) lv["offset"]);
        l.start = (int64) lv["start"];
        l.length = jmax ((int64) 1, (int64) lv["length"]);
        l.fade = jlimit (0, 1 << 20, (int) lv["fade"]);
        l.gainDb = (float) (double) lv.getProperty ("gain", 0.0);
        l.muted = (bool) lv.getProperty ("muted", false);
        l.undone = (bool) lv.getProperty ("undone", false);
        l.half = (bool) lv.getProperty ("half", false);
        l.reverse = (bool) lv.getProperty ("reverse", false);
        if (const auto bpm = (double) lv.getProperty ("bpm", 0.0); bpm > 0.0)
            l.bpm = jlimit (Clip::kMinSourceBpm, Clip::kMaxSourceBpm, bpm);
        l.pass = jmax (0, (int) lv.getProperty ("pass", 0));
        if (auto* fades = lv["fades"].getArray())
            for (int f = 0; f + 1 < fades->size(); f += 2)
                l.fades.push_back ({ jlimit (1, 1 << 30, (int) fades->getReference (f)), jlimit (0.0f, 1.0f, (float) (double) fades->getReference (f + 1)) });
        c.layers.push_back (std::move (l));
    }
    if (c.layers.empty())
        c.loop = {};
}

double roundsOf (const Clip& c, const LoopLayer& l, double sampleRate)
{
    double round = c.loop.isFree() ? (double) c.loop.samples : c.loop.length * 60.0 / (l.bpm > 0.0 ? l.bpm : 120.0) * sampleRate;
    if (l.half)
        round *= 2.0;
    return round > 0.0 ? (double) l.length / round : 0.0;
}

float leftOfLayer (const Clip& c, size_t index, double sampleRate)
{
    float left = 1.0f;
    for (size_t i = index + 1; i < c.layers.size(); ++i)
        if (! c.layers[i].undone && ! c.layers[i].fades.empty())
            left *= loopfade::leftAfter (c.layers[i].fades, roundsOf (c, c.layers[i], sampleRate));
    return left;
}

//==============================================================================
bool Edit::setLooper (Track& t, bool on)
{
    if (! t.isAudio())
        return false;
    if (on && ! t.looper)
    {
        t.monitor = (int) Monitor::off;   // you hear yourself on the track it listens to
        t.arm = false;
        ensureScenes();
    }
    t.looper = on;
    return true;
}

void Edit::updateLoopClip (Clip& c) const
{
    if (! c.isLoop())
        return;
    c.file = c.layers.front().file;
    c.sourceOffset = jmax ((int64) 0, c.loopOrigin());
    const double times = c.loop.half ? 2.0 : 1.0;
    c.warp = ! c.loop.isFree() && c.layers.front().bpm > 0.0;
    c.sourceBpm = c.warp ? c.layers.front().bpm : 0.0;
    const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
    c.length = times * (c.loop.isFree() ? (double) c.loop.samples / slotSamplesPerBeat (c, rate) : c.loop.length);
}

void Edit::setLoopSpeed (Clip& c, bool half, bool reverse) const
{
    if (! c.isLoop())
        return;
    if (half != c.loop.half)
        c.length *= half ? 2.0 : 0.5;
    c.loop.half = half;
    c.loop.reverse = reverse;
}

//==============================================================================
std::vector<std::shared_ptr<Track>> Edit::rings() const
{
    std::vector<std::shared_ptr<Track>> out;
    for (auto& t : tracks)
        if (t->looper && t->isAudio() && (int) out.size() < loopview::kMaxRings)
            out.push_back (t);
    return out;
}

std::shared_ptr<Track> Edit::loopSource() const
{
    for (auto& r : rings())
        for (auto& t : tracks)
            if (t->id == r->input.track)
                return t;
    return {};
}

std::shared_ptr<Track> Edit::addRing (int sourceTrackId)
{
    const auto now = rings();
    if ((int) now.size() >= loopview::kMaxRings)
        return {};
    // By its place, or the next number no track has.
    String name;
    for (int n = (int) now.size() + 1; name.isEmpty(); ++n)
        if (const auto tryName = "Loop " + String (n); std::none_of (tracks.begin(), tracks.end(), [&] (auto& t) { return t->name == tryName; }))
            name = tryName;
    auto t = now.empty() ? addTrack (TrackKind::audio, name) : addTrackBelow (*now.back(), name);
    if (! now.empty())
    {
        t->input = now.back()->input;
        t->loopSetup.onSound = now.back()->loopSetup.onSound;
        t->loopSetup.sensitivityDb = now.back()->loopSetup.sensitivityDb;
    }
    if (sourceTrackId >= 0)
        t->input.track = sourceTrackId;
    // A colour of its own among the rings and their Input, while there is one.
    auto used = [&]
    {
        const auto source = t->input.isTrack() ? findTrack (t->input.track) : nullptr;
        return (source != nullptr && source->colour == t->colour) || std::any_of (now.begin(), now.end(), [&] (auto& r) { return r->colour == t->colour; });
    };
    for (int tries = 0; tries < getTrackPalette().size() && used(); ++tries)
        t->colour = nextColour();
    setLooper (*t, true);
    return t;
}

std::shared_ptr<Track> Edit::setUpLooper (int count, int sourceTrackId, int channel, bool stereo)
{
    std::shared_ptr<Track> source;
    for (auto& t : tracks)
        if (t->id == sourceTrackId && t->holdsClips() && ! t->looper)
            source = t;
    if (source == nullptr)
    {
        source = addTrack (TrackKind::audio, "Input");
        source->input.channel = channel;
        source->input.stereo = stereo;
    }
    while ((int) rings().size() < jlimit (1, loopview::kMaxRings, count))
        addRing (source->id);
    for (auto& r : rings())
        r->input.track = source->id;
    return source;
}

//==============================================================================
namespace loopview
{
std::optional<double> togetherIn (const std::vector<Going>& loops)
{
    if (loops.size() < 2)
        return std::nullopt;
    // In sixteenths of a beat: loops by the bars are whole beats long, and start on them.
    constexpr double kGrid = 16.0;
    constexpr int64 kLongest = (int64) (20000.0 * kGrid);
    int64 at = 0, step = 1;   // every moment the loops so far start together is at + n * step
    const double first = loops.front().beats;
    for (auto& l : loops)
    {
        const auto period = (int64) std::llround (l.period * kGrid);
        if (period <= 0 || std::abs (l.period * kGrid - (double) period) > 0.01)
            return std::nullopt;
        // Their starts, measured from the first loop's own.
        const double offset = (first - l.beats) * kGrid;
        const auto start = (int64) std::llround (offset);
        if (std::abs (offset - (double) start) > 0.4)
            return std::nullopt;
        int tries = 0;
        while (((at - start) % period + period) % period != 0)
        {
            at += step;
            if (at > kLongest || ++tries > 100000)
                return std::nullopt;
        }
        step = step / std::gcd (step, period) * period;
        if (step > kLongest * 4)
            return std::nullopt;
    }
    // From the first loop's start to now, and on to the next time.
    double wait = (double) at / kGrid - first;
    const double every = (double) step / kGrid;
    wait -= std::floor (wait / every) * every;
    if (wait < 0.02)
        wait += every;
    if (wait * kGrid > (double) kLongest)
        return std::nullopt;
    return wait;
}

void addLayer (std::vector<float>& bins, const Clip& c, const LoopLayer& l, double sampleRate, const std::function<float (int64, int64)>& peak)
{
    const auto n = (int64) bins.size();
    if (n == 0 || l.length <= 0)
        return;
    // Once round, in the samples it was recorded at.
    double round = c.loop.isFree() ? (double) c.loop.samples : c.loop.length * 60.0 / (l.bpm > 0.0 ? l.bpm : 120.0) * sampleRate;
    if (l.half)
        round *= 2.0;
    const double bin = round / (double) n;
    if (! (bin > 0.0))
        return;
    const auto first = (int64) std::floor ((double) l.start / bin);
    // One left adding for an hour went round many times: the last few say what it looks like.
    const auto end = (int64) std::ceil ((double) (l.start + l.length) / bin);
    for (auto i = jmax (first, end - 8 * n); i < end; ++i)
    {
        const auto from = jmax ((int64) 0, (int64) ((double) i * bin) - l.start), to = jmin (l.length, (int64) ((double) (i + 1) * bin) - l.start);
        if (to <= from)
            continue;
        auto at = ((i % n) + n) % n;
        if (l.reverse)
            at = n - 1 - at;
        // (one left adding with Fade up: its earlier rounds have sunk under the later ones)
        float left = 1.0f;
        if (! l.fades.empty())
            for (auto next = i + n; next < end; next += n)
                left *= 1.0f - loopfade::amountIn (l.fades, (int64) ((double) (next - first) * bin / round));
        auto& v = bins[(size_t) at];
        v = jmax (v, left * peak (l.offset + from, l.offset + to) * Decibels::decibelsToGain (l.gainDb));
    }
}
} // namespace loopview
} // namespace lathe
