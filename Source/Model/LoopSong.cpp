#include "Edit.h"
#include <numeric>

// Loops into songs (docs/looper-engine.md, "Into a song"): keeping what's playing as a scene, splitting a
// loop's layers onto rings of their own, folding several rings into one, and putting a clip on a ring.

namespace lathe
{
int64 newLoopUid()
{
    // As the rings number theirs (loops::Ring): by the clock, so a song never has the same one twice.
    static std::atomic<int64> last { 0 };
    const int64 now = Time::currentTimeMillis() * 1024 + 512;
    auto was = last.load();
    while (! last.compare_exchange_weak (was, jmax (now, was + 1))) {}
    return jmax (now, was + 1);
}

namespace
{
    using Kept = std::vector<std::pair<std::shared_ptr<Track>, Clip>>;
    Kept whatToKeep (const Edit& edit, const std::vector<Edit::SlotRef>& playing, int& lowest)
    {
        Kept copies;
        for (auto& ref : playing)
            if (auto t = edit.findTrack (ref.trackId); t != nullptr)
                if (const auto* c = edit.slotClip (*t, ref.row))
                {
                    copies.push_back ({ t, *c });
                    auto& l = copies.back().second.layers;
                    l.erase (std::remove_if (l.begin(), l.end(), [] (const LoopLayer& x) { return x.undone; }), l.end());
                    lowest = jmax (lowest, ref.row);
                }
        return copies;
    }
}

bool Edit::keepOverScene (int row, const std::vector<SlotRef>& playing)
{
    int lowest = -1;
    auto copies = whatToKeep (*this, playing, lowest);
    if (copies.empty() || ! isPositiveAndBelow (row, (int) scenes.size())
        || std::any_of (playing.begin(), playing.end(), [row] (const SlotRef& r) { return r.row == row; }))
        return false;
    for (auto& t : tracks)
        clearSlot (*t, row);
    for (auto& [t, c] : copies)
        setSlotClip (*t, row, std::move (c));
    return true;
}

int Edit::keepAsScene (const std::vector<SlotRef>& playing, const String& name)
{
    int lowest = -1;
    auto copies = whatToKeep (*this, playing, lowest);
    if (copies.empty())
        return -1;
    auto empty = [this] (int row) { return std::none_of (tracks.begin(), tracks.end(), [&] (auto& t) { return slotClip (*t, row) != nullptr; }); };
    int row = lowest + 1;
    while (row < (int) scenes.size() && ! empty (row))
        ++row;
    if (row >= (int) scenes.size() && (row = addScene()) < 0)
        return -1;
    for (auto& [t, c] : copies)
        setSlotClip (*t, row, std::move (c));
    if (name.isNotEmpty())
        scenes[(size_t) row].name = name;
    return row;
}

//==============================================================================
String Edit::whyNotSplit (const Track& t, int row) const
{
    const auto* c = slotClip (t, row);
    const auto name = "\"" + t.name + "\"";
    if (c == nullptr || ! c->isLoop())
        return name + " has no loop to split.";
    const int layers = (int) std::count_if (c->layers.begin(), c->layers.end(), [] (const LoopLayer& l) { return ! l.undone; });
    if (layers < 2)
        return "The loop on " + name + " has only one layer, so there's nothing to split.";
    const int room = loopview::kMaxRings - (int) rings().size();
    if (layers - 1 > room)
        return "Splitting the loop on " + name + " needs " + String (layers - 1) + (layers == 2 ? " more ring" : " more rings") + ", and there's room for "
               + (room <= 0 ? String ("none") : String (room)) + ": the Looper has at most " + String (loopview::kMaxRings)
               + ". Fold some rings together first, or take a layer off.";
    return {};
}

std::vector<std::shared_ptr<Track>> Edit::splitLayers (const std::shared_ptr<Track>& t, int row, const PluginFactory& makePlugin)
{
    std::vector<std::shared_ptr<Track>> made;
    if (t == nullptr || whyNotSplit (*t, row).isNotEmpty())
        return made;
    const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
    // Each as loud as it was under the ones after it.
    auto whole = *slotClip (*t, row);
    std::vector<LoopLayer> parts;
    for (size_t i = 0; i < whole.layers.size(); ++i)
        if (! whole.layers[i].undone)
        {
            auto l = whole.layers[i];
            l.gainDb = jmax (-100.0f, l.gainDb + Decibels::gainToDecibels (leftOfLayer (whole, i, rate), -100.0f));
            parts.push_back (std::move (l));
        }
    for (size_t i = 1; i < parts.size(); ++i)
    {
        auto copy = duplicateTrack (t->id, makePlugin);
        if (copy == nullptr)
            break;
        auto taken = [&] (const String& n) { return std::any_of (tracks.begin(), tracks.end(), [&] (auto& x) { return x != copy && x->name == n; }); };
        auto name = t->name + " layer " + String ((int) i + 1);
        for (int n = 2; taken (name); ++n)
            name = t->name + " layer " + String ((int) i + 1) + " (" + String (n) + ")";
        copy->name = name;
        copy->colour = nextColour();
        copy->clips.clear();
        copy->slots.clear();
        copy->looper = true;
        auto c = whole;
        c.name = name;
        c.layers = { parts[i] };
        updateLoopClip (c);
        setSlotClip (*copy, row, std::move (c));
        // After the other rings, so theirs keep their numbers.
        const auto all = rings();
        int last = 0;
        for (size_t k = 0; k < tracks.size(); ++k)
            if (tracks[k] != copy && std::find (all.begin(), all.end(), tracks[k]) != all.end())
                last = (int) k;
        const auto at = std::find (tracks.begin(), tracks.end(), copy);
        if (const auto index = (int) (at - tracks.begin()); index <= last)
            std::rotate (at, at + 1, tracks.begin() + last + 1);
        else
            std::rotate (tracks.begin() + last + 1, at, at + 1);
        made.push_back (copy);
    }
    if (auto* c = slotClip (*t, row); c != nullptr && ! made.empty())
    {
        c->layers = { parts.front() };
        updateLoopClip (*c);
    }
    return made;
}

//==============================================================================
std::optional<double> loopview::togetherEvery (const std::vector<double>& periods)
{
    constexpr double kGrid = 16.0;
    int64 step = 1;
    for (auto p : periods)
    {
        const auto period = (int64) std::llround (p * kGrid);
        if (period <= 0 || std::abs (p * kGrid - (double) period) > 0.01)
            return std::nullopt;
        step = step / std::gcd (step, period) * period;
        if (step > (int64) (1.0e6 * kGrid))
            return std::nullopt;
    }
    return periods.empty() ? std::nullopt : std::optional<double> ((double) step / kGrid);
}

void Edit::flatten (Track& t)
{
    for (auto& slot : t.plugins)
        slot->bypassed = true;
    t.eq.enabled = false;
    t.volumeDb = 0.0f;
    t.pan = 0.0f;
}

void Edit::placeFold (Track& into, int row, const File& file, int64 offset, int64 length, int fade, double beats, int beatsInBar, double bpm,
                      const std::vector<SlotRef>& from)
{
    for (auto& ref : from)
        if (auto t = findTrack (ref.trackId); t != nullptr && t.get() != &into)
            clearSlot (*t, ref.row);
    // Its effects, EQ and fader are in the recording now, so here they'd come twice.
    for (auto i = into.plugins.size(); i-- > 0;)
    {
        const auto slot = into.plugins[i];
        if (slot->description.fileOrIdentifier == "lathe:loopeffects")
        {
            removePluginLanes (into, *slot);
            into.plugins.erase (into.plugins.begin() + (std::ptrdiff_t) i);
            if (into.eqPosition > (int) i)
                --into.eqPosition;
        }
    }
    for (auto& target : { AutoTarget::volume(), AutoTarget::pan() })
        if (findLane (into, target) != nullptr)
            removeLane (into, target);

    Clip c;
    c.kind = ClipKind::audio;
    c.name = file.getFileNameWithoutExtension();
    c.loop.length = beats;
    c.loop.beatsInBar = jlimit (1, 32, beatsInBar);
    LoopLayer l;
    l.uid = newLoopUid();
    l.file = file;
    l.offset = offset;
    l.length = length;
    l.fade = fade;
    l.bpm = bpm;
    c.layers.push_back (std::move (l));
    updateLoopClip (c);
    setSlotClip (into, row, std::move (c));
}

//==============================================================================
std::optional<Clip> Edit::loopFrom (const Clip& c, bool onArrangement, int64 fileLength, double fileRate, String& why) const
{
    if (c.kind != ClipKind::audio)
    {
        why = "Only audio goes on a ring.";
        return {};
    }
    if (c.isLoop())
    {
        auto loop = c;
        loop.start = loop.seconds = 0.0;
        loop.layers.erase (std::remove_if (loop.layers.begin(), loop.layers.end(), [] (const LoopLayer& l) { return l.undone; }), loop.layers.end());
        for (auto& l : loop.layers)
            l.uid = newLoopUid();
        updateLoopClip (loop);
        return loop;
    }
    const auto there = fileLength - c.sourceOffset;
    if (there <= 64 || fileRate <= 0.0)
    {
        why = "The audio of \"" + c.name + "\" can't be found.";
        return {};
    }
    const double samples = onArrangement ? clipMap (c, fileRate).samplesBetween (c.start, c.end()) : c.length * slotSamplesPerBeat (c, fileRate);
    Clip loop;
    loop.kind = ClipKind::audio;
    loop.name = c.name;
    loop.gainDb = c.gainDb;
    loop.pitchSemitones = c.pitchSemitones;
    loop.pitchCents = c.pitchCents;
    loop.keyRoot = c.keyRoot;
    loop.keyScale = c.keyScale;
    loop.loop.beatsInBar = jlimit (1, 32, roundToInt (beatsPerBar()));
    LoopLayer l;
    l.uid = newLoopUid();
    l.file = c.file;
    double whole = samples;
    if (hasTempoLane())
    {
        if (c.isWarped())
        {
            why = "This song's tempo changes, so a loop on a ring can't follow it. Turn off Follow Tempo on \"" + c.name + "\" first, and it loops freely.";
            return {};
        }
        loop.loop.samples = jmax ((int64) 1, (int64) std::llround (samples));
    }
    else
    {
        // As long as the beats it covers: a clip cut a little short or long still goes round in time.
        l.bpm = c.isWarped() ? jlimit ((double) kMinTempo, (double) kMaxTempo, c.sourceBpm) : tempo;
        const double perBeat = 60.0 / l.bpm * fileRate, beats = samples / perBeat, near = std::round (beats);
        loop.loop.length = near >= 1.0 && std::abs (beats - near) < 0.06 ? near : jmax (1.0, std::ceil (beats));
        whole = loop.loop.length * perBeat;
        const double bars = loop.loop.length / loop.loop.beatsInBar;
        if (std::abs (bars - std::round (bars)) < 1.0e-6 && LoopSetup::barChoices().contains (roundToInt (bars)))
            loop.loop.bars = roundToInt (bars);
    }
    // With sound before it in the file, that fades in over the seam. A file that starts there keeps its attack.
    const auto plays = (int64) std::llround (jmin ((double) there, samples, whole));
    const int fade = (int) jmin (plays / 8, (int64) (c.sourceOffset >= 240 ? 240 : 16));
    const int64 skip = c.sourceOffset >= 240 ? 0 : fade;
    l.fade = fade;
    l.offset = c.sourceOffset + skip;
    l.start = skip;
    l.length = plays - skip - fade;
    if (l.length <= 0)
    {
        why = "\"" + c.name + "\" is too short to loop.";
        return {};
    }
    loop.layers.push_back (std::move (l));
    updateLoopClip (loop);
    return loop;
}
} // namespace lathe
