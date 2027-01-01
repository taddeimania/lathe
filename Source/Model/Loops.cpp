#include "Edit.h"

// The looper's model (docs/looper.md): a loop's layers and settings, in memory and in the file.

namespace lathe
{
bool LoopLayer::operator== (const LoopLayer& o) const noexcept
{
    return uid == o.uid && file == o.file && offset == o.offset && start == o.start && length == o.length && fade == o.fade
        && exactlyEqual (gainDb, o.gainDb) && muted == o.muted && undone == o.undone && half == o.half && reverse == o.reverse
        && exactlyEqual (bpm, o.bpm) && pass == o.pass;
}

bool LoopInfo::operator== (const LoopInfo& o) const noexcept
{
    return exactlyEqual (length, o.length) && samples == o.samples && bars == o.bars && beatsInBar == o.beatsInBar && half == o.half
        && reverse == o.reverse && exactlyEqual (fade, o.fade) && exactlyEqual (wear, o.wear);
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
    if (i.fade > 0.0f)       lo->setProperty ("fade", i.fade);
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
    i.fade = jlimit (0.0f, 1.0f, (float) (double) lo.getProperty ("fade", 0.0));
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
        c.layers.push_back (std::move (l));
    }
    if (c.layers.empty())
        c.loop = {};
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
} // namespace lathe
