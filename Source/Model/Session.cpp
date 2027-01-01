#include "Edit.h"

// The Launch view's model (docs/launch.md): scenes, slots, and the words for launch settings.
// The engine plays it (Engine.cpp, "Session"); this is the message-thread side.

namespace lathe
{
namespace session
{
String quantizeName (LaunchQuantize q)
{
    switch (q)
    {
        case LaunchQuantize::song:      return "song";
        case LaunchQuantize::none:      return "none";
        case LaunchQuantize::sixteenth: return "1/16";
        case LaunchQuantize::eighth:    return "1/8";
        case LaunchQuantize::quarter:   return "1/4";
        case LaunchQuantize::half:      return "1/2";
        case LaunchQuantize::bar:       return "1 bar";
        case LaunchQuantize::bars2:     return "2 bars";
        case LaunchQuantize::bars4:     return "4 bars";
        case LaunchQuantize::bars8:     return "8 bars";
    }
    return "1 bar";
}

std::optional<LaunchQuantize> parseQuantize (const String& text)
{
    const auto s = text.trim().toLowerCase().removeCharacters (" ");
    if (s == "song" || s == "global" || s == "default") return LaunchQuantize::song;
    if (s == "none" || s == "off" || s == "0" || s == "immediate") return LaunchQuantize::none;
    if (s == "1/16") return LaunchQuantize::sixteenth;
    if (s == "1/8")  return LaunchQuantize::eighth;
    if (s == "1/4" || s == "beat")  return LaunchQuantize::quarter;
    if (s == "1/2")  return LaunchQuantize::half;
    if (s == "1" || s == "bar" || s == "1bar") return LaunchQuantize::bar;
    if (s == "2" || s == "2bars") return LaunchQuantize::bars2;
    if (s == "4" || s == "4bars") return LaunchQuantize::bars4;
    if (s == "8" || s == "8bars") return LaunchQuantize::bars8;
    return std::nullopt;
}

double quantizeBeats (LaunchQuantize q, double beatsPerBar)
{
    switch (q)
    {
        case LaunchQuantize::sixteenth: return 0.25;
        case LaunchQuantize::eighth:    return 0.5;
        case LaunchQuantize::quarter:   return 1.0;
        case LaunchQuantize::half:      return 2.0;
        case LaunchQuantize::bar:       return beatsPerBar;
        case LaunchQuantize::bars2:     return beatsPerBar * 2.0;
        case LaunchQuantize::bars4:     return beatsPerBar * 4.0;
        case LaunchQuantize::bars8:     return beatsPerBar * 8.0;
        case LaunchQuantize::song:
        case LaunchQuantize::none:      break;
    }
    return 0.0;
}

String actionName (FollowAction a)
{
    switch (a)
    {
        case FollowAction::none:     return "none";
        case FollowAction::stop:     return "stop";
        case FollowAction::again:    return "again";
        case FollowAction::next:     return "next";
        case FollowAction::previous: return "previous";
        case FollowAction::first:    return "first";
        case FollowAction::last:     return "last";
        case FollowAction::clip:     return "clip";
    }
    return "none";
}

std::optional<FollowAction> parseAction (const String& text)
{
    const auto s = text.trim().toLowerCase();
    for (auto a : { FollowAction::none, FollowAction::stop, FollowAction::again, FollowAction::next, FollowAction::previous,
                    FollowAction::first, FollowAction::last, FollowAction::clip })
        if (s == actionName (a))
            return a;
    if (s == "prev") return FollowAction::previous;
    if (s == "play again" || s == "repeat") return FollowAction::again;
    if (s.isEmpty() || s == "nothing") return FollowAction::none;
    return std::nullopt;
}

namespace
{
String lengthWords (double beats, double beatsPerBar)
{
    auto num = [] (double v) { return String (v, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); };
    const double bars = beats / beatsPerBar;
    if (std::abs (bars - std::round (bars)) < 1.0e-6 && bars >= 1.0)
        return num (bars) + (std::abs (bars - 1.0) < 1.0e-6 ? " bar" : " bars");
    return num (beats) + (std::abs (beats - 1.0) < 1.0e-6 ? " beat" : " beats");
}

String actionWords (FollowAction a, int target)
{
    switch (a)
    {
        case FollowAction::none:     return "keep playing";
        case FollowAction::stop:     return "stop";
        case FollowAction::again:    return "play this one again";
        case FollowAction::next:     return "play the next clip";
        case FollowAction::previous: return "play the clip above";
        case FollowAction::first:    return "play the first clip";
        case FollowAction::last:     return "play the last clip";
        case FollowAction::clip:     return "play the clip in row " + String (target);
    }
    return {};
}
} // namespace

String describeFollow (const ClipLaunch& l, double lengthBeats, double beatsPerBar)
{
    if (! l.hasFollow())
        return l.loop ? "Loops until it's stopped." : "Plays once, then stops.";
    const double after = l.followAfter > 0.0 ? l.followAfter : lengthBeats;
    String s = "After " + lengthWords (after, beatsPerBar) + ", ";
    const bool both = l.actionB != FollowAction::none || l.chanceA < 100;
    if (! both || l.chanceA >= 100)
        return s + actionWords (l.actionA, l.targetA) + ".";
    s << actionWords (l.actionA, l.targetA) << " (" << l.chanceA << "%) or " << actionWords (l.actionB, l.targetB)
      << " (" << (100 - l.chanceA) << "%).";
    return s;
}
} // namespace session

//==============================================================================
void Edit::ensureScenes()
{
    while ((int) scenes.size() < kDefaultScenes)
        scenes.push_back ({ Scene::newUid(), {}, {} });
}

int Edit::sceneIndex (const String& uid) const
{
    for (size_t i = 0; i < scenes.size(); ++i)
        if (scenes[i].uid == uid)
            return (int) i;
    return -1;
}

Clip* Edit::slotClip (Track& t, int row)
{
    if (row < 0 || row >= (int) scenes.size())
        return nullptr;
    auto it = t.slots.find (scenes[(size_t) row].uid);
    return it != t.slots.end() ? &it->second : nullptr;
}

const Clip* Edit::slotClip (const Track& t, int row) const
{
    if (row < 0 || row >= (int) scenes.size())
        return nullptr;
    auto it = t.slots.find (scenes[(size_t) row].uid);
    return it != t.slots.end() ? &it->second : nullptr;
}

bool Edit::setSlotClip (Track& t, int row, Clip c)
{
    if (! t.holdsClips() || row < 0 || row >= (int) scenes.size())
        return false;
    if ((c.kind == ClipKind::midi) != t.isMidi())
        return false;
    c.id = newId();
    c.start = 0.0;
    if (c.isOwnSpeed() && c.seconds > 0.0)   // its beats count at the song's single tempo here
        if (const double length = c.seconds * tempo / 60.0; std::abs (length - c.length) > 1.0e-9)
            c.length = length;
    c.seconds = 0.0;
    c.length = jmax (0.01, c.length);
    t.slots[scenes[(size_t) row].uid] = std::move (c);
    return true;
}

bool Edit::clearSlot (Track& t, int row)
{
    if (row < 0 || row >= (int) scenes.size())
        return false;
    return t.slots.erase (scenes[(size_t) row].uid) > 0;
}

int Edit::addScene (int at, const String& name)
{
    if ((int) scenes.size() >= kMaxScenes)
        return -1;
    at = at < 0 ? (int) scenes.size() : jlimit (0, (int) scenes.size(), at);
    scenes.insert (scenes.begin() + at, Scene { Scene::newUid(), name, {} });
    changed();
    return at;
}

bool Edit::removeScene (int row)
{
    if (row < 0 || row >= (int) scenes.size())
        return false;
    const auto uid = scenes[(size_t) row].uid;
    for (auto& t : tracks)
        t->slots.erase (uid);
    scenes.erase (scenes.begin() + row);
    changed();
    return true;
}

bool Edit::moveScene (int row, int to)
{
    if (row < 0 || row >= (int) scenes.size())
        return false;
    to = jlimit (0, (int) scenes.size() - 1, to);
    if (to == row)
        return false;
    auto s = scenes[(size_t) row];
    scenes.erase (scenes.begin() + row);
    scenes.insert (scenes.begin() + to, s);
    changed();
    return true;
}

int Edit::duplicateScene (int row)
{
    if (row < 0 || row >= (int) scenes.size() || (int) scenes.size() >= kMaxScenes)
        return -1;
    Scene copy { Scene::newUid(), scenes[(size_t) row].name, scenes[(size_t) row].extras };
    const auto from = scenes[(size_t) row].uid;
    scenes.insert (scenes.begin() + row + 1, copy);
    for (auto& t : tracks)
        if (auto it = t->slots.find (from); it != t->slots.end())
        {
            auto c = it->second;
            c.id = newId();
            t->slots[copy.uid] = c;
        }
    changed();
    return row + 1;
}

String Edit::sceneName (int row) const
{
    if (row >= 0 && row < (int) scenes.size() && scenes[(size_t) row].name.isNotEmpty())
        return scenes[(size_t) row].name;
    return "Scene " + String (row + 1);
}

bool Edit::hasSessionClips() const
{
    for (auto& t : tracks)
        if (! t->slots.empty())
            return true;
    return false;
}

bool Edit::hasSession() const
{
    if (hasSessionClips() || launchQuantize != LaunchQuantize::bar || loopsStartOn != LaunchQuantize::bar || loopsThenAdd)
        return true;
    if (scenes.empty())
        return false;
    if ((int) scenes.size() != kDefaultScenes)
        return true;
    for (auto& s : scenes)
        if (s.name.isNotEmpty() || s.extras.size() > 0)
            return true;
    return false;
}

int Edit::copyClipToSlot (Track& t, int clipId, int row)
{
    auto* c = t.findClip (clipId);
    if (c == nullptr)
        return -1;
    auto copy = *c;
    liftClip (copy);
    if (! setSlotClip (t, row, copy))
        return -1;
    return slotClip (t, row)->id;
}

int Edit::copySlotToArrangement (Track& t, int row, double beat)
{
    auto* s = slotClip (t, row);
    if (s == nullptr)
        return -1;
    Clip c = *s;
    c.id = newId();
    liftSlotClip (c);
    placeClip (c, jmax (0.0, beat));
    clearRange (t, c.start, c.end());
    t.clips.push_back (c);
    return c.id;
}

//==============================================================================
std::vector<Edit::SessionItem> Edit::slotItems (const std::set<SlotRef>& refs, int& topTrack, int& topRow) const
{
    std::vector<SessionItem> items;
    topTrack = topRow = -1;
    for (int t = 0; t < (int) tracks.size(); ++t)
        for (int row = 0; row < (int) scenes.size(); ++row)
            if (refs.count ({ tracks[(size_t) t]->id, row }) > 0)
                if (const auto* c = slotClip (*tracks[(size_t) t], row))
                {
                    items.push_back ({ *c, t, row, tracks[(size_t) t]->kind });
                    liftSlotClip (items.back().clip);
                    topTrack = topTrack < 0 ? t : jmin (topTrack, t);
                    topRow = topRow < 0 ? row : jmin (topRow, row);
                }
    for (auto& i : items)
    {
        i.trackOffset -= topTrack;
        i.rowOffset -= topRow;
    }
    for (size_t i = 0; i < items.size(); ++i)   // in track order, then row order
        items[i].clip.start = i > 0 && items[i - 1].trackOffset == items[i].trackOffset ? items[i - 1].clip.end() : 0.0;
    return items;
}

std::vector<Edit::SessionItem> Edit::arrangementItems (const std::set<std::pair<int, int>>& picked, int& topTrack) const
{
    std::vector<SessionItem> items;
    topTrack = -1;
    for (int t = 0; t < (int) tracks.size(); ++t)
    {
        auto& track = *tracks[(size_t) t];
        std::vector<const Clip*> clips;
        for (auto& c : track.clips)
            if (picked.count ({ track.id, c.id }) > 0)
                clips.push_back (&c);
        std::sort (clips.begin(), clips.end(), [] (const Clip* a, const Clip* b) { return a->start < b->start; });
        if (! clips.empty() && topTrack < 0)
            topTrack = t;
        for (int row = 0; row < (int) clips.size(); ++row)
        {
            items.push_back ({ *clips[(size_t) row], t - topTrack, row, track.kind });
            liftClip (items.back().clip);
        }
    }
    double first = std::numeric_limits<double>::max();
    for (auto& i : items) first = jmin (first, i.clip.start);
    for (auto& i : items) i.clip.start -= first;
    return items;
}

bool Edit::fitsInSlots (const std::vector<SessionItem>& items, int topTrack, int topRow) const
{
    for (auto& i : items)
    {
        const int t = topTrack + i.trackOffset, row = topRow + i.rowOffset;
        if (t < 0 || t >= (int) tracks.size() || tracks[(size_t) t]->kind != i.kind || row < 0 || row >= kMaxScenes)
            return false;
    }
    return ! items.empty();
}

std::set<Edit::SlotRef> Edit::placeInSlots (const std::vector<SessionItem>& items, int topTrack, int topRow)
{
    std::set<SlotRef> placed;
    if (! fitsInSlots (items, topTrack, topRow))
        return placed;
    ensureScenes();
    for (auto& i : items)
    {
        const int row = topRow + i.rowOffset;
        while ((int) scenes.size() <= row)
            scenes.push_back ({ Scene::newUid(), {}, {} });
        auto& t = *tracks[(size_t) (topTrack + i.trackOffset)];
        if (setSlotClip (t, row, i.clip))
            placed.insert ({ t.id, row });
    }
    return placed;
}

std::set<Edit::SlotRef> Edit::moveSlots (const std::set<SlotRef>& refs, int tracksBy, int rowsBy)
{
    int topTrack = -1, topRow = -1;
    const auto items = slotItems (refs, topTrack, topRow);
    if ((tracksBy == 0 && rowsBy == 0) || ! fitsInSlots (items, topTrack + tracksBy, topRow + rowsBy))
        return {};
    for (auto& r : refs)
        if (auto t = findTrack (r.trackId))
            clearSlot (*t, r.row);
    const auto placed = placeInSlots (items, topTrack + tracksBy, topRow + rowsBy);
    for (auto& i : items)   // the same clips, somewhere else
        if (auto* c = slotClip (*tracks[(size_t) (topTrack + tracksBy + i.trackOffset)], topRow + rowsBy + i.rowOffset))
            c->id = i.clip.id;
    return placed;
}

std::set<Edit::SlotRef> Edit::duplicateSlots (const std::set<SlotRef>& refs)
{
    int topTrack = -1, topRow = -1;
    const auto items = slotItems (refs, topTrack, topRow);
    if (items.empty())
        return {};
    int height = 1;
    for (auto& i : items)
        height = jmax (height, i.rowOffset + 1);
    for (int row = topRow + height; row < kMaxScenes; ++row)
    {
        bool free = true;
        for (auto& i : items)
            free = free && slotClip (*tracks[(size_t) (topTrack + i.trackOffset)], row + i.rowOffset) == nullptr;
        if (free)
            return placeInSlots (items, topTrack, row);
    }
    return {};
}

std::set<std::pair<int, int>> Edit::placeOnArrangement (const std::vector<SessionItem>& source, int topTrack, double beat)
{
    std::set<std::pair<int, int>> placed;
    if (! fitsInSlots (source, topTrack, 0))
        return placed;
    auto items = source;
    std::stable_sort (items.begin(), items.end(), [] (const SessionItem& a, const SessionItem& b)
                      { return std::tie (a.trackOffset, a.rowOffset) < std::tie (b.trackOffset, b.rowOffset); });
    beat = jmax (0.0, beat);
    int onTrack = -1;
    double at = beat;
    for (auto& i : items)
    {
        if (i.trackOffset != onTrack)
        {
            onTrack = i.trackOffset;
            at = beat;
        }
        auto& t = *tracks[(size_t) (topTrack + i.trackOffset)];
        Clip c = i.clip;
        c.id = newId();
        placeClip (c, at);
        at = c.end();
        clearRange (t, c.start, c.end());
        t.clips.push_back (c);
        placed.insert ({ t.id, c.id });
    }
    return placed;
}

int Edit::newSlotClip (Track& t, int row)
{
    ensureScenes();
    Clip c;
    c.kind = ClipKind::midi;
    c.name = t.name;
    c.length = beatsPerBar();
    if (! t.isMidi() || ! setSlotClip (t, row, c))
        return -1;
    return slotClip (t, row)->id;
}

//==============================================================================
// Recording what you launch onto the arrangement (docs/launch.md). The engine logs, per track,
// what played when; this lays it out as ordinary arrangement clips that play back as it played.

namespace
{
    /** The beat a sample of the song is on. A beat plays on the sample it rounds to, so with a
        changing tempo it's the likely one that does: a 96th of a beat, if there is one. */
    double beatOnSample (const TempoMap& map, int64 sample)
    {
        const double beat = map.beatAt ((double) sample);
        if (map.isConstant())
            return beat;
        const double line = std::round (beat * 96.0) / 96.0;
        return map.samplesAt (line) == sample ? line : beat;
    }
}

/** What a launch clip played from one launch, onto the arrangement, when the song's tempo changes:
    notes and audio that follows the tempo go by the beat, audio at its own speed by the clock. */
void Edit::writeLaunchRun (std::vector<Clip>& made, const Clip& src, const TempoMap& map, int64 from, int64 to, int64 launchedAt, double launchedBeat) const
{
    const double start = beatOnSample (map, from), end = beatOnSample (map, to);
    const bool loops = src.launch.loop;
    if (src.isOwnSpeed())
    {
        const int64 pass = jmax ((int64) 1, (int64) std::llround (src.length * slotSamplesPerBeat (src, map.getSampleRate())));
        for (int64 k = jmax ((int64) 0, (from - launchedAt) / pass); launchedAt + k * pass < to && (k == 0 || loops); ++k)
        {
            const int64 at = launchedAt + k * pass, a = jmax (from, at), b = jmin (to, at + pass);
            if (b <= a)
                continue;
            Clip c = src;
            c.start = beatOnSample (map, a);
            c.length = beatOnSample (map, b) - c.start;
            c.sourceOffset = src.sourceOffset + (a - at);
            made.push_back (std::move (c));
        }
        return;
    }

    const auto firstPass = (int64) jmax (0.0, std::floor ((start - launchedBeat) / src.length + 1.0e-9));
    if (src.kind == ClipKind::audio)
    {
        const double perBeat = map.getSampleRate() * 60.0 / src.sourceBpm;
        for (int64 k = firstPass; launchedBeat + (double) k * src.length < end - 1.0e-9 && (k == 0 || loops); ++k)
        {
            const double at = launchedBeat + (double) k * src.length, a = jmax (start, at), b = jmin (end, at + src.length);
            if (b <= a + 1.0e-9)
                continue;
            Clip c = src;
            c.start = a;
            c.length = b - a;
            c.sourceOffset = src.sourceOffset + (int64) std::llround ((a - at) * perBeat);
            made.push_back (std::move (c));
        }
        return;
    }

    Clip c = src;
    c.start = start;
    c.length = end - start;
    c.notes.clear();
    c.events.clear();
    c.laneLoops.clear();   // its notes are written out: nothing repeats by itself
    for (int64 k = firstPass; launchedBeat + (double) k * src.length < end && (k == 0 || loops); ++k)
    {
        const double at = launchedBeat + (double) k * src.length;
        // Only what was heard (as writeLaunchRecording).
        auto heard = [&] (double beat)
        {
            const int64 s = map.samplesAt (at + beat);
            return beat >= 0.0 && beat < src.length && s >= from && s < to;
        };
        for (auto& n : src.notes)
            if (heard (n.start))
            {
                Note m = n;
                m.start = jmax (0.0, at + n.start - start);
                m.length = jmax (1.0e-6, jmin (jmin (n.start + n.length, src.length) - n.start, c.length - m.start));
                c.notes.push_back (m);
            }
        for (auto& e : src.events)
            if (e.size > 0 && heard (e.beat))
            {
                MidiEvent m = e;
                m.beat = jmax (0.0, at + e.beat - start);
                c.events.push_back (m);
            }
    }
    std::stable_sort (c.notes.begin(), c.notes.end(), [] (const Note& a, const Note& b) { return a.start < b.start; });
    std::stable_sort (c.events.begin(), c.events.end(), [] (const MidiEvent& a, const MidiEvent& b) { return a.beat < b.beat; });
    made.push_back (std::move (c));
}

std::vector<int> Edit::writeLaunchRecording (const std::vector<LaunchSpan>& spans, const TempoMap& map)
{
    const double spb = map.startSamplesPerBeat();
    std::vector<int> changedTracks;
    if (spb <= 0.0)
        return changedTracks;

    std::map<int, std::vector<const LaunchSpan*>> byTrack;
    for (auto& s : spans)
        if (s.to > s.from)
            byTrack[s.trackId].push_back (&s);

    for (auto& [id, list] : byTrack)
    {
        auto t = findTrack (id);
        if (t == nullptr || ! t->holdsClips())
            continue;
        std::stable_sort (list.begin(), list.end(), [] (const LaunchSpan* a, const LaunchSpan* b) { return a->from < b->from; });

        // Where the arrangement was silent.
        std::vector<std::pair<int64, int64>> silent;
        for (auto* s : list)
            if (s->overriding)
            {
                if (! silent.empty() && silent.back().second == s->from)
                    silent.back().second = s->to;
                else
                    silent.push_back ({ s->from, s->to });
            }

        // What played: runs of one launch (a launch clip from one launch to its stop or switch).
        struct Run { const Clip* clip; int64 from, to, launchedAt; double launchedBeat; };
        std::vector<Run> runs;
        const auto kind = t->isMidi() ? ClipKind::midi : ClipKind::audio;
        for (auto* s : list)
        {
            if (s->sceneUid.isEmpty() || ! s->overriding)
                continue;
            const int row = sceneIndex (s->sceneUid);
            const Clip* c = row >= 0 ? slotClip (*t, row) : nullptr;
            if (c == nullptr || c->kind != kind || c->length <= 0.0)
                continue;
            if (! runs.empty() && runs.back().clip == c && runs.back().to == s->from && runs.back().launchedAt == s->launchedAt)
                runs.back().to = s->to;
            else
                runs.push_back ({ c, s->from, s->to, s->launchedAt, s->launchedBeat });
        }
        if (silent.empty() && runs.empty())
            continue;

        std::vector<Clip> made;
        for (auto& r : runs)
        {
            const Clip& src = *r.clip;
            if (! map.isConstant())
            {
                writeLaunchRun (made, src, map, r.from, r.to, r.launchedAt, r.launchedBeat);
                continue;
            }
            // Passes as the engine plays them: every `pass` samples from the launch.
            const int64 pass = jmax ((int64) 1, (int64) std::llround (src.length * (src.isOwnSpeed() ? slotSamplesPerBeat (src, map.getSampleRate()) : spb)));
            const int64 firstPass = jmax ((int64) 0, (r.from - r.launchedAt) / pass);
            const bool loops = src.launch.loop;

            if (kind == ClipKind::midi)
            {
                Clip c = src;
                c.start = (double) r.from / spb;
                c.length = (double) (r.to - r.from) / spb;
                c.notes.clear();
                c.events.clear();
                c.laneLoops.clear();   // its notes are written out: nothing repeats by itself
                for (int64 k = firstPass; r.launchedAt + k * pass < r.to; ++k)
                {
                    if (k > 0 && ! loops)
                        break;   // played once: silent until its follow action
                    const int64 at = r.launchedAt + k * pass;
                    const double passBeat = (double) (at - r.from) / spb;
                    // Only what was heard: from the run's start (a note already sounding when the
                    // recording began isn't written) to where it stopped (notes are cut there).
                    auto heard = [&] (double beat)
                    {
                        const int64 s = (int64) std::llround (beat * spb);
                        return s < pass && at + s >= r.from && at + s < r.to;
                    };
                    for (auto& n : src.notes)
                    {
                        if (n.start < 0.0 || n.start >= src.length || ! heard (n.start))
                            continue;
                        Note m = n;
                        m.start = passBeat + n.start;
                        m.length = jmin (n.start + n.length, src.length) - n.start;   // a pass's end ends its notes
                        m.length = jmax (1.0e-6, jmin (m.length, c.length - m.start));
                        c.notes.push_back (m);
                    }
                    for (auto& e : src.events)
                    {
                        if (e.beat < 0.0 || e.beat >= src.length || e.size <= 0 || ! heard (e.beat))
                            continue;
                        MidiEvent m = e;
                        m.beat = passBeat + e.beat;
                        c.events.push_back (m);
                    }
                }
                std::stable_sort (c.notes.begin(), c.notes.end(), [] (const Note& a, const Note& b) { return a.start < b.start; });
                std::stable_sort (c.events.begin(), c.events.end(), [] (const MidiEvent& a, const MidiEvent& b) { return a.beat < b.beat; });
                made.push_back (std::move (c));
            }
            else
            {
                // A clip per pass, all playing the slot's file. Clips of one file that touch play
                // straight on (no fade between them), as the loop did.
                const bool stretched = src.needsStretch (map.startBpm());
                const double ratio = src.stretchRatio (map.startBpm());
                auto offsetFor = [&] (int64 phase) -> int64
                {
                    if (phase <= 0)
                        return src.sourceOffset;
                    if (! stretched)
                        return src.sourceOffset + phase;
                    // A stretched clip plays its render from sourceOffset * ratio: find the file
                    // offset that lands on the same sample of the render, or the nearest.
                    const int64 target = (int64) std::llround ((double) src.sourceOffset * ratio) + phase;
                    const auto guess = (int64) std::llround ((double) target / ratio);
                    for (int64 x : { guess, guess - 1, guess + 1 })
                        if (x >= 0 && (int64) std::llround ((double) x * ratio) == target)
                            return x;
                    return jmax ((int64) 0, guess);
                };
                // (A loop's passes each start on the nearest sample, so they don't drift: loops::Cycle.)
                const double exact = src.length * spb;
                auto startOf = [&] (int64 k) { return r.launchedAt + (src.isLoop() ? (int64) std::llround ((double) k * exact) : k * pass); };
                for (int64 k = jmax ((int64) 0, firstPass - (src.isLoop() ? 1 : 0)); startOf (k) < r.to; ++k)
                {
                    if (k > 0 && ! loops)
                        break;
                    const int64 at = startOf (k);
                    const int64 from = jmax (r.from, at), to = jmin (r.to, startOf (k + 1));
                    if (to <= from)
                        continue;
                    Clip c = src;
                    c.start = (double) from / spb;
                    c.length = (double) (to - from) / spb;
                    c.sourceOffset = offsetFor (from - at);
                    made.push_back (std::move (c));
                }
            }
        }

        for (auto& [a, b] : silent)
        {
            const double from = beatOnSample (map, a), to = beatOnSample (map, b);
            // An arrangement note that began before the track came back to its arrangement wasn't
            // heard after it (the arrangement only plays notes that start once it's back), so the
            // clip left after the cleared stretch leaves it out too.
            std::vector<std::pair<int, double>> carried;   // pitch, where it ends
            for (auto& c : t->clips)
                if (c.kind == ClipKind::midi && c.start < to && c.end() > to)
                    for (auto& n : c.notes)
                    {
                        const double s = c.start + n.start, e = c.start + jmin (n.start + n.length, c.length);
                        if (s < to && e > to)
                            carried.push_back ({ n.pitch, e });
                    }
            clearRange (*t, from, to);
            if (carried.empty())
                continue;
            for (auto& c : t->clips)
                if (c.kind == ClipKind::midi && std::abs (c.start - to) < 1.0e-9)
                    c.notes.erase (std::remove_if (c.notes.begin(), c.notes.end(), [&] (const Note& n)
                    {
                        if (std::abs (n.start) > 1.0e-9)
                            return false;
                        for (auto& [pitch, end] : carried)
                            if (pitch == n.pitch && std::abs (c.start + n.length - end) < 1.0e-6)
                                return true;
                        return false;
                    }), c.notes.end());
        }

        for (auto& c : made)
        {
            c.id = newId();
            t->clips.push_back (std::move (c));
        }
        changedTracks.push_back (id);
    }
    return changedTracks;
}
} // namespace lathe
