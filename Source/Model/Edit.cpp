#include "Edit.h"
#include "PluginFiles.h"

namespace lathe
{
int Track::eqEarliest() const
{
    if (isMidi())
        for (size_t i = 0; i < plugins.size(); ++i)
            if (plugins[i]->isInstrument())
                return (int) i + 1;
    return 0;
}

int Track::eqIndex() const
{
    const int n = (int) plugins.size();
    const int at = eqPosition < 0 ? n : jmin (eqPosition, n);
    return jmax (at, jmin (eqEarliest(), n));
}

static void settleEq (Track& t, int at)
{
    at = jlimit (0, (int) t.plugins.size(), at);
    at = jmax (at, t.eqEarliest());
    t.eqPosition = at >= (int) t.plugins.size() ? -1 : at;   // last: stays last as plug-ins are added
}

void insertPluginAt (Track& t, int index, std::shared_ptr<PluginSlot> slot, bool afterEq)
{
    // Tags are unique on a track (a copy of a plug-in already there gets its own).
    for (bool clash = true; clash && slot != nullptr;)
    {
        clash = false;
        for (auto& p : t.plugins)
            if (p != slot && p->uid == slot->uid)
                clash = true;
        if (clash)
            slot->uid = PluginSlot::newUid();
    }
    const int n = (int) t.plugins.size();
    index = index < 0 ? n : jmin (index, n);
    if (t.eqPosition >= 0)
    {
        const int eq = t.eqIndex();
        t.plugins.insert (t.plugins.begin() + index, std::move (slot));
        settleEq (t, (index < eq || (index == eq && ! afterEq)) ? eq + 1 : eq);
        return;
    }
    t.plugins.insert (t.plugins.begin() + index, std::move (slot));
    if (afterEq && index == n)
        settleEq (t, n);   // after an EQ that was last: the EQ stays where it was
}

void removePluginSlot (Track& t, const std::shared_ptr<PluginSlot>& slot)
{
    auto it = std::find (t.plugins.begin(), t.plugins.end(), slot);
    if (it == t.plugins.end())
        return;
    const int index = (int) std::distance (t.plugins.begin(), it);
    const int eq = t.eqIndex();
    const bool wasLast = t.eqPosition < 0;
    t.plugins.erase (it);
    if (! wasLast)
        settleEq (t, index < eq ? eq - 1 : eq);
}

int chainIndexOf (const Track& t, const std::shared_ptr<PluginSlot>& slot)
{
    auto it = std::find (t.plugins.begin(), t.plugins.end(), slot);
    if (it == t.plugins.end())
        return -1;
    const int i = (int) std::distance (t.plugins.begin(), it);
    return i < t.eqIndex() ? i : i + 1;
}

bool moveInChain (Track& t, int from, int to)
{
    const int count = (int) t.plugins.size() + 1;
    if (! isPositiveAndBelow (from, count))
        return false;
    to = jlimit (0, count - 1, to);
    const int eq = t.eqIndex();
    std::vector<std::shared_ptr<PluginSlot>> chain;   // nullptr = the EQ
    for (int i = 0, p = 0; i < count; ++i)
        chain.push_back (i == eq ? nullptr : t.plugins[(size_t) p++]);
    auto item = chain[(size_t) from];
    chain.erase (chain.begin() + from);
    chain.insert (chain.begin() + to, item);

    const auto oldPlugins = t.plugins;
    const int oldPosition = t.eqPosition;
    t.plugins.clear();
    int newEq = 0;
    for (size_t i = 0; i < chain.size(); ++i)
    {
        if (chain[i] == nullptr) newEq = (int) i;
        else                     t.plugins.push_back (chain[i]);
    }
    settleEq (t, newEq);
    return t.plugins != oldPlugins || t.eqIndex() != eq || t.eqPosition != oldPosition;
}

const Array<Colour>& getTrackPalette()
{
    static const Array<Colour> palette {
        Colour (0xffc9805c), Colour (0xffd2aa5e), Colour (0xffa4b968), Colour (0xff66b08f),
        Colour (0xff5f9fc6), Colour (0xff8c80c6), Colour (0xffc479a1), Colour (0xffa59a8c)
    };
    return palette;
}

//==============================================================================
std::shared_ptr<Send> Track::getSend (int busId, bool create)
{
    for (auto& s : sends)
        if (s->busId == busId)
            return s;

    if (! create)
        return {};

    auto s = std::make_shared<Send>();
    s->busId = busId;
    sends.push_back (s);
    return s;
}

Clip* Track::findClip (int clipId)
{
    for (auto& c : clips)
        if (c.id == clipId)
            return &c;
    return nullptr;
}

Clip* Track::findAnyClip (int clipId)
{
    if (auto* c = findClip (clipId))
        return c;
    for (auto& s : slots)
        if (s.second.id == clipId)
            return &s.second;
    return nullptr;
}

bool Track::isSlotClip (int clipId) const
{
    for (auto& s : slots)
        if (s.second.id == clipId)
            return true;
    return false;
}

int Track::indexOfClip (int clipId) const
{
    for (size_t i = 0; i < clips.size(); ++i)
        if (clips[i].id == clipId)
            return (int) i;
    return -1;
}

PluginSlot* Track::drumSamplerSlot() const
{
    for (auto& p : plugins)
        if (p->isInstrument())
            return isDrumSamplerSlot (*p) ? p.get() : nullptr;
    return nullptr;
}

NoteView Track::effectiveNoteView() const
{
    if (noteView != NoteView::automatic)
        return noteView;
    return drumSamplerSlot() != nullptr ? NoteView::drums : NoteView::pianoRoll;
}

//==============================================================================
Edit::Edit()
{
    reset();
}

void Edit::reset()
{
    tempo = 120.0;
    tempoLane = emptyTempoLane();
    timeSigNum = timeSigDen = 4;
    keys.clear();
    loopEnabled = false;
    loopStart = 0.0;
    loopEnd = 16.0;
    insertMarker = 0.0;
    tracks.clear();
    buses.clear();
    groups.clear();
    cues.clear();
    localNotes.clear();
    extras.clear();
    scenes.clear();
    loopsStartOn = LaunchQuantize::bar;
    loopsThenAdd = false;
    launchQuantize = LaunchQuantize::bar;
    songMappings.clear();
    loadedFormat = kFormatVersion;
    clickInMain = true;
    projectFile = File();
    workDir = File();
    lastId = 0;
    colourIndex = 0;
    dirty = false;
    needsRebuild = true;

    master = std::make_shared<Track>();
    master->id = newId();
    master->uid = newTrackUid();
    master->kind = TrackKind::master;
    master->name = "Master";
    master->colour = Colour (0xff9a9a9a);
    master->output.kind = OutputRoute::Kind::hardware;
    master->output.channel = 0;

    clearUndo();
}

void Edit::ensureWorkDir()
{
    if (workDir == File())
        workDir = getUnsavedDir().getChildFile ("Untitled " + Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S"));

    if (! isAway())   // or a folder left behind would pass for the song's own
        getAudioDir().createDirectory();
}

File Edit::safetyCopyFor (const File& project)
{
    return getUnsavedDir().getChildFile (project.getFileNameWithoutExtension() + " "
                                         + String::toHexString (project.getFullPathName().hashCode64()) + ".lathe-autosave");
}

void Edit::removeAutosave() const
{
    if (projectFile != File())
        safetyCopyFor (projectFile).deleteFile();
    if (const auto f = autosaveFile(); f != File())
        f.deleteFile();
    if (projectFile == File() && workDir != File())
    {
        getAudioDir().deleteFile();   // (a folder only goes if it's empty)
        workDir.deleteFile();
    }
}

Colour Edit::nextColour()
{
    auto& p = getTrackPalette();
    return p[colourIndex++ % p.size()];
}

std::shared_ptr<Track> Edit::addTrack (TrackKind kind, const String& name)
{
    auto t = std::make_shared<Track>();
    t->id = newId();
    t->uid = newTrackUid();
    t->kind = kind;
    t->colour = nextColour();

    if (kind == TrackKind::bus)
    {
        const auto letter = String::charToString ((juce_wchar) ('A' + (int) (buses.size() % 26)));
        t->name = name.isNotEmpty() ? name : letter + " Return";
        buses.push_back (t);
    }
    else
    {
        int count = 1;
        for (auto& other : tracks)
            if (other->kind == kind)
                ++count;

        t->name = name.isNotEmpty() ? name : (kind == TrackKind::midi ? "MIDI " : "Audio ") + String (count);

        if (kind == TrackKind::audio)
        {
            // Default to the next unused mono input, so adding tracks on a
            // multi-input interface just walks across the inputs.
            int used = -1;
            for (auto& other : tracks)
                if (other->isAudio() && other->input.channel >= 0)
                    used = jmax (used, other->input.channel + (other->input.stereo ? 1 : 0));
            t->input.channel = used + 1;

            // Past the last one: the first that's free, or the first when all are taken (a
            // one-input interface records every track from it).
            if (const int inputs = interfaceInputs != nullptr ? interfaceInputs->load() : 0; inputs > 0 && t->input.channel >= inputs)
            {
                BigInteger taken;
                for (auto& other : tracks)
                    if (other->isAudio() && other->input.channel >= 0)
                        taken.setRange (other->input.channel, other->input.stereo ? 2 : 1, true);
                const int free = taken.findNextClearBit (0);
                t->input.channel = free < inputs ? free : 0;
            }
        }

        tracks.push_back (t);
    }

    changed();
    return t;
}

void Edit::removeTrack (int trackId)
{
    auto removeFrom = [trackId] (std::vector<std::shared_ptr<Track>>& list)
    {
        list.erase (std::remove_if (list.begin(), list.end(), [trackId] (auto& t) { return t->id == trackId; }), list.end());
    };

    removeFrom (tracks);
    removeFrom (buses);
    removeEmptyGroups();

    // Anything routed to a deleted bus falls back to the master; its sends go away.
    auto fixRouting = [trackId] (Track& t)
    {
        if (t.output.kind == OutputRoute::Kind::bus && t.output.busId == trackId)
            t.output = {};
        t.sends.erase (std::remove_if (t.sends.begin(), t.sends.end(), [trackId] (auto& s) { return s->busId == trackId; }), t.sends.end());
        if (t.input.track == trackId)
            t.input.track = -1;   // took its input from the deleted track
    };

    for (auto& t : tracks) fixRouting (*t);
    for (auto& t : buses)  fixRouting (*t);
    for (auto& g : groups)
        if (g->busId == trackId)
            g->busId = -1;

    changed();
}

std::shared_ptr<Track> Edit::addTrackBelow (const Track& above, const String& name)
{
    auto t = addTrack (above.kind, name);
    t->groupId = above.groupId;
    t->output = above.output;
    const auto it = std::find_if (tracks.begin(), tracks.end(), [&above] (auto& x) { return x.get() == &above; });
    if (it != tracks.end() && tracks.back() == t)
        std::rotate (it + 1, tracks.end() - 1, tracks.end());
    return t;
}

void Edit::moveTrack (int trackId, int newIndex)
{
    for (auto* list : { &tracks, &buses })
    {
        for (size_t i = 0; i < list->size(); ++i)
        {
            if ((*list)[i]->id == trackId)
            {
                auto t = (*list)[i];
                list->erase (list->begin() + (long) i);
                newIndex = jlimit (0, (int) list->size(), newIndex);
                list->insert (list->begin() + newIndex, t);
                changed();
                return;
            }
        }
    }
}

std::shared_ptr<Track> Edit::duplicateTrack (int trackId, const PluginFactory& makePlugin)
{
    auto it = std::find_if (tracks.begin(), tracks.end(), [trackId] (auto& t) { return t->id == trackId; });
    if (it == tracks.end() || ! (*it)->holdsClips())
        return {};
    const auto source = *it;

    // Through the same path as saving and opening a song, so everything the file keeps comes
    // along (a Drum Sampler's pads too: their files are shared, as clips' audio is).
    ensureWorkDir();
    auto copy = trackFromVar (trackToVar (*source, false), workDir, makePlugin);
    copy->id = newId();
    copy->uid = newTrackUid();
    copy->arm = false;   // two armed tracks would record the same input twice
    for (auto& c : copy->clips)
        c.id = newId();
    for (auto& [uid, c] : copy->slots)
        c.id = newId();

    auto taken = [this] (const String& n)
    {
        for (auto* list : { &tracks, &buses })
            for (auto& t : *list)
                if (t->name.equalsIgnoreCase (n))
                    return true;
        return false;
    };
    auto name = source->name + " Copy";
    for (int n = 2; taken (name); ++n)
        name = source->name + " Copy " + String (n);
    copy->name = name;

    tracks.insert (it + 1, copy);
    changed();
    return copy;
}

//==============================================================================
std::shared_ptr<TrackGroup> Edit::findGroup (int groupId) const
{
    for (auto& g : groups)
        if (g->id == groupId)
            return g;
    return {};
}

std::vector<std::shared_ptr<Track>> Edit::groupMembers (int groupId) const
{
    std::vector<std::shared_ptr<Track>> members;
    for (auto& t : tracks)
        if (t->groupId == groupId)
            members.push_back (t);
    return members;
}

void Edit::removeEmptyGroups()
{
    groups.erase (std::remove_if (groups.begin(), groups.end(), [this] (auto& g) { return groupMembers (g->id).empty(); }), groups.end());
}

std::shared_ptr<TrackGroup> Edit::createGroup (const std::vector<int>& trackIds, const String& name)
{
    auto g = std::make_shared<TrackGroup>();
    g->id = newId();
    g->name = name.isNotEmpty() ? name : "Group " + String ((int) groups.size() + 1);
    g->colour = nextColour();

    // Members sit together, where the first of them was.
    std::vector<std::shared_ptr<Track>> members;
    int firstIndex = -1;
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        if (std::find (trackIds.begin(), trackIds.end(), tracks[i]->id) != trackIds.end() && tracks[i]->holdsClips())
        {
            if (firstIndex < 0)
                firstIndex = (int) i;
            members.push_back (tracks[i]);
        }
    }
    if (members.empty())
        return {};

    tracks.erase (std::remove_if (tracks.begin(), tracks.end(), [&] (auto& t)
    {
        return std::find (members.begin(), members.end(), t) != members.end();
    }), tracks.end());
    tracks.insert (tracks.begin() + jmin (firstIndex, (int) tracks.size()), members.begin(), members.end());

    for (auto& t : members)
        t->groupId = g->id;

    groups.push_back (g);
    removeEmptyGroups();
    changed();
    return g;
}

void Edit::setTrackGroup (int trackId, int groupId)
{
    auto t = findTrack (trackId);
    if (t == nullptr || ! t->holdsClips())
        return;

    // Leaving a group with a bus: stop playing through it.
    if (auto oldBus = findGroupBus (t->groupId); oldBus != nullptr && t->groupId != groupId
        && t->output.kind == OutputRoute::Kind::bus && t->output.busId == oldBus->id)
        t->output = {};
    // Joining one: play through its bus (unless it was sent somewhere on purpose).
    if (auto newBus = findGroupBus (groupId); newBus != nullptr && t->output.kind == OutputRoute::Kind::master)
    {
        t->output.kind = OutputRoute::Kind::bus;
        t->output.busId = newBus->id;
    }

    if (groupId >= 0 && findGroup (groupId) != nullptr)
    {
        // Move it next to the other members.
        auto members = groupMembers (groupId);
        t->groupId = groupId;
        if (! members.empty() && members.back() != t)
        {
            tracks.erase (std::find (tracks.begin(), tracks.end(), t));
            auto after = std::find (tracks.begin(), tracks.end(), members.back());
            tracks.insert (after + 1, t);
        }
    }
    else
    {
        t->groupId = -1;
    }

    removeEmptyGroups();
    changed();
}

std::shared_ptr<Track> Edit::findGroupBus (int groupId) const
{
    if (auto g = findGroup (groupId); g != nullptr && g->busId >= 0)
        for (auto& b : buses)
            if (b->id == g->busId)
                return b;
    return {};
}

std::shared_ptr<Track> Edit::makeGroupBus (int groupId)
{
    auto g = findGroup (groupId);
    if (g == nullptr)
        return {};
    if (auto existing = findGroupBus (groupId))
        return existing;

    auto bus = addTrack (TrackKind::bus, g->name + " Bus");
    bus->colour = g->colour;
    g->busId = bus->id;
    for (auto& t : groupMembers (groupId))
    {
        if (t->output.kind == OutputRoute::Kind::master)
        {
            t->output.kind = OutputRoute::Kind::bus;
            t->output.busId = bus->id;
        }
    }
    changed();
    return bus;
}

void Edit::renameGroup (int groupId, const String& newName)
{
    auto g = findGroup (groupId);
    const auto name = newName.trim();
    if (g == nullptr || name.isEmpty() || name == g->name)
        return;
    if (auto bus = findGroupBus (groupId); bus != nullptr && bus->name == g->name + " Bus")
        bus->name = name + " Bus";
    g->name = name;
    changed();
}

void Edit::removeGroupBus (int groupId)
{
    auto g = findGroup (groupId);
    auto bus = findGroupBus (groupId);
    if (g == nullptr || bus == nullptr)
        return;
    g->busId = -1;
    removeTrack (bus->id);   // members routed to it fall back to the master
}

void Edit::ungroup (int groupId)
{
    for (auto& t : tracks)
        if (t->groupId == groupId)
            t->groupId = -1;
    removeEmptyGroups();
    changed();
}

bool Edit::isGroupArmed (int groupId) const
{
    auto members = groupMembers (groupId);
    if (members.empty())
        return false;
    for (auto& t : members)
        if (! t->arm.load())
            return false;
    return true;
}

void Edit::toggleGroupArm (int groupId)
{
    const bool arm = ! isGroupArmed (groupId);
    for (auto& t : groupMembers (groupId))
        t->arm = arm;
    touched();
}

bool Edit::isEffectivelyMuted (const Track& t) const
{
    if (t.mute.load())
        return true;
    auto g = findGroup (t.groupId);
    return g != nullptr && g->mute.load();
}

bool Edit::isEffectivelySoloed (const Track& t) const
{
    if (t.solo.load())
        return true;
    auto g = findGroup (t.groupId);
    return g != nullptr && g->solo.load();
}

//==============================================================================
std::shared_ptr<CueMix> Edit::addCue (const String& name, int firstOutputChannel)
{
    auto c = std::make_shared<CueMix>();
    c->id = newId();
    c->name = name.isNotEmpty() ? name : "Cue " + String ((int) cues.size() + 1);
    static const Colour cueColours[] = { Colour (0xff5fb3a8), Colour (0xffb28ad6), Colour (0xffd98c6a), Colour (0xff8cb85f) };
    c->colour = cueColours[cues.size() % 4];
    c->channel = jmax (0, firstOutputChannel);
    copyMainMixToCue (*c);
    cues.push_back (c);
    changed();
    return c;
}

void Edit::removeCue (int cueId)
{
    cues.erase (std::remove_if (cues.begin(), cues.end(), [cueId] (auto& c) { return c->id == cueId; }), cues.end());
    changed();
}

std::shared_ptr<CueMix> Edit::findCue (int cueId) const
{
    for (auto& c : cues)
        if (c->id == cueId)
            return c;
    return {};
}

std::shared_ptr<CueLevel> Edit::cueLevel (CueMix& cue, const Track& t)
{
    auto& slot = cue.levels[t.id];
    if (slot == nullptr)
    {
        slot = std::make_shared<CueLevel>();
        slot->levelDb = t.volumeDb.load();
        slot->pan = t.pan.load();
        slot->mute = t.mute.load();
    }
    return slot;
}

void Edit::copyMainMixToCue (CueMix& cue)
{
    for (auto* list : { &tracks, &buses })
        for (auto& t : *list)
        {
            auto l = cueLevel (cue, *t);
            l->levelDb = t->volumeDb.load();
            l->pan = t->pan.load();
            l->mute = t->mute.load();
        }
}

String Edit::newTrackUid()
{
    auto& r = Random::getSystemRandom();
    return "t-" + String::toHexString (r.nextInt64()).paddedLeft ('0', 16).getLastCharacters (16);
}

std::shared_ptr<Track> Edit::findTrackByUid (const String& uid) const
{
    if (uid.isEmpty())
        return {};
    if (master != nullptr && master->uid == uid)
        return master;
    for (auto& t : tracks) if (t->uid == uid) return t;
    for (auto& t : buses)  if (t->uid == uid) return t;
    return {};
}

std::shared_ptr<Track> Edit::trackForNote (const SongNote& n) const
{
    if (n.isSongNote())
        return {};
    if (n.trackUid.isNotEmpty())
        if (auto t = findTrackByUid (n.trackUid))
            return t;
    // No tag on the note, or no track with it: a Lathe from before tags may have saved the song
    // and dropped the tags. Go by number then, but only onto a track with no tag of its own.
    auto t = findTrack (n.track);
    return t != nullptr && t->uid.startsWith ("id-") ? t : nullptr;
}

std::shared_ptr<Track> Edit::findTrack (int trackId) const
{
    if (master != nullptr && master->id == trackId)
        return master;

    for (auto& t : tracks) if (t->id == trackId) return t;
    for (auto& t : buses)  if (t->id == trackId) return t;
    return {};
}

double Edit::getEndBeat() const
{
    double end = 0.0;
    for (auto& t : tracks)
        for (auto& c : t->clips)
            end = jmax (end, c.end());
    return end;
}

std::vector<KeyChange> Edit::keysFor (const Track* t) const
{
    if (t == nullptr || t->keys.empty())
        return keys;
    std::vector<KeyChange> out;
    const double first = t->keys.front().beat;
    for (auto& k : keys)
        if (k.beat < first - 1.0e-6)
            out.push_back (k);
    out.insert (out.end(), t->keys.begin(), t->keys.end());
    return out;
}

void Edit::setKey (const KeyChange& k, Track* track)
{
    auto& list = track != nullptr ? track->keys : keys;
    list.push_back (k);
    keys::tidy (list);
    touched();
}

bool Edit::removeKey (double beat, Track* track)
{
    auto& list = track != nullptr ? track->keys : keys;
    const auto before = list.size();
    list.erase (std::remove_if (list.begin(), list.end(), [beat] (auto& k) { return std::abs (k.beat - beat) < 1.0e-6; }),
                list.end());
    if (list.size() == before)
        return false;
    touched();
    return true;
}

void Edit::replaceKeys (std::vector<KeyChange> list, double from, double to, Track* track)
{
    auto& lane = track != nullptr ? track->keys : keys;
    const bool toEnd = to < 0.0;
    std::optional<KeyChange> carry;
    if (! toEnd)
        if (auto* k = keys::at (lane, to))
            carry = *k;

    std::vector<KeyChange> out;
    for (auto& k : lane)
        if (k.beat < from - 1.0e-6 || (! toEnd && k.beat >= to - 1.0e-6))
            out.push_back (k);
    for (auto& k : list)
        if (k.beat >= from - 1.0e-6 && (toEnd || k.beat < to - 1.0e-6))
            out.push_back (k);
    keys::tidy (out);

    // The key that was playing at `to` still starts there, unless one is already there.
    if (carry && ! toEnd)
    {
        auto* now = keys::at (out, to);
        if (now == nullptr || now->root != carry->root || now->scale != carry->scale)
        {
            auto c = *carry;
            c.beat = to;
            if (now == nullptr || std::abs (now->beat - to) > 1.0e-6)
            {
                out.push_back (c);
                keys::tidy (out);
            }
        }
    }
    lane = std::move (out);
    touched();
}

bool Edit::retime (const std::function<void()>& change)
{
    // Audio that doesn't follow the song's tempo isn't stretched: keep each such clip covering
    // the same audio. Clips that follow it keep their beats, and the engine stretches them.
    const auto before = tempoMap();
    change();
    const auto after = tempoMap();
    if (before == after)
        return false;
    const bool plain = before.isConstant() && after.isConstant();
    const double ratio = after.startBpm() / before.startBpm();
    for (auto& t : tracks)
        for (auto& c : t->clips)
        {
            if (! c.isOwnSpeed())
                continue;
            if (plain)
                c.length *= ratio;
            else if (const double length = after.beatsForSeconds (c.start, before.secondsBetween (c.start, c.end()));
                     std::abs (length - c.length) > 1.0e-9)   // a clip the change doesn't reach stays as it is
                c.length = length;
        }
    return true;
}

void Edit::setTempo (double newTempo)
{
    newTempo = jlimit (kMinTempo, kMaxTempo, newTempo);
    if (exactlyEqual (newTempo, tempo))
        return;
    retime ([&] { tempo = newTempo; });
    changed();
}

String Edit::tempoText (double from, double to) const
{
    auto bpm = [] (double v) { return String (v, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); };
    if (! hasTempoLane())
        return bpm (tempo);
    const auto range = tempoMap().bpmRange (from, to < 0.0 ? jmax (from, tempoLane.points.back().beat) + 1.0 : to);
    const auto lo = bpm (range.getStart()), hi = bpm (range.getEnd());
    return lo == hi ? lo : lo + " to " + hi;
}

Edit::TempoSection Edit::tempoSectionAt (double beat) const
{
    if (! hasTempoLane())
        return {};
    const auto& pts = tempoLane.points;
    auto it = std::upper_bound (pts.begin(), pts.end(), beat + 1.0e-9, [] (double b, const AutoPoint& p) { return b < p.beat; });
    const int i = jmax (0, (int) (it - pts.begin()) - 1);
    return { i == 0 ? 0.0 : pts[(size_t) i].beat, i + 1 < (int) pts.size() ? pts[(size_t) i + 1].beat : -1.0, i };
}

void Edit::setTempoAt (double beat, double newTempo)
{
    const auto section = tempoSectionAt (beat);
    if (section.point < 0)
    {
        setTempo (newTempo);
        return;
    }
    auto& value = tempoLane.points[(size_t) section.point].value;
    const auto v = (float) jlimit (kMinTempo, kMaxTempo, newTempo);
    if (exactlyEqual (v, value))
        return;
    retime ([&] { value = v; });
    changed();
}

void Edit::moveClip (Clip& c, double newStart) const
{
    if (c.isOwnSpeed() && hasTempoLane())
    {
        const auto map = tempoMap();
        const double length = map.beatsForSeconds (newStart, map.secondsBetween (c.start, c.end()));
        if (std::abs (length - c.length) > 1.0e-9)
            c.length = length;
    }
    c.start = newStart;
}

void Edit::liftClip (Clip& c) const
{
    c.seconds = c.isOwnSpeed() ? tempoMap().secondsBetween (c.start, c.end()) : 0.0;
}

void Edit::liftSlotClip (Clip& c) const
{
    c.seconds = c.isOwnSpeed() ? c.length * 60.0 / tempo : 0.0;
}

void Edit::placeClip (Clip& c, double start) const
{
    c.start = start;
    if (c.isOwnSpeed() && c.seconds > 0.0)
        if (const double length = tempoMap().beatsForSeconds (start, c.seconds); std::abs (length - c.length) > 1.0e-9)
            c.length = length;
    c.seconds = 0.0;
}

double Edit::slotSamplesPerBeat (const Clip& c, double sr) const
{
    // The stretch is kept within its limits, so a clip far from the song's tempo follows it
    // only as far as they allow.
    const double spb = sr * 60.0 / tempo;
    return c.isWarped() ? spb / c.stretchRatio (tempo) : spb;
}

bool Edit::isSlotClip (const Clip& c) const
{
    for (auto& t : tracks)
        for (auto& [uid, s] : t->slots)
            if (s.id == c.id)
                return true;
    return false;
}

TempoMap Clip::fileMap (const TempoMap& map) const
{
    if (! isWarped())
        return map;
    const double sr = map.getSampleRate();
    if (map.isConstant())
        return TempoMap::withSamplesPerBeat (map.startSamplesPerBeat() / stretchRatio (map.startBpm()), sr);
    // The file goes by at the clip's own tempo, except where the stretch's limits stop it
    // following: past them it goes by at the limit's multiple of the song's.
    const double low = sourceBpm / kMaxStretch, high = sourceBpm / kMinStretch;   // the song tempos it can follow
    auto own = [&] (double song) { return jlimit (song * kMinStretch, song * kMaxStretch, sourceBpm); };
    const auto lines = map.lines();
    std::vector<TempoMap::Line> out;
    for (size_t i = 0; i < lines.size(); ++i)
    {
        const auto& l = lines[i];
        const double end = i + 1 < lines.size() ? lines[i + 1].beat : l.beat;
        // A line that crosses a limit bends there.
        std::vector<double> cuts { 0.0, 1.0 };
        for (double limit : { low, high })
            if ((l.from < limit) != (l.to < limit) && ! exactlyEqual (l.from, l.to))
                cuts.push_back (jlimit (0.0, 1.0, (limit - l.from) / (l.to - l.from)));
        std::sort (cuts.begin(), cuts.end());
        for (size_t k = 0; k + 1 < cuts.size(); ++k)
            out.push_back ({ l.beat + (end - l.beat) * cuts[k], own (l.from + (l.to - l.from) * cuts[k]), own (l.from + (l.to - l.from) * cuts[k + 1]) });
    }
    return TempoMap::withLines (std::move (out), sr);
}

void Edit::setClipTempo (Clip& c, double sourceBpm, bool warp)
{
    if (c.kind != ClipKind::audio)
        return;
    sourceBpm = sourceBpm > 0.0 ? jlimit (Clip::kMinSourceBpm, Clip::kMaxSourceBpm, sourceBpm) : 0.0;
    // Keep the same audio under the clip: its length in samples of the file stays put. A launch
    // clip isn't on the timeline, so its beats count at the song's single tempo.
    const bool flat = ! hasTempoLane() || isSlotClip (c);
    const auto before = flat ? TempoMap::withSamplesPerBeat (slotSamplesPerBeat (c, sampleRate), sampleRate) : clipMap (c, sampleRate);
    c.sourceBpm = sourceBpm;
    c.warp = warp && sourceBpm > 0.0;
    const auto after = flat ? TempoMap::withSamplesPerBeat (slotSamplesPerBeat (c, sampleRate), sampleRate) : clipMap (c, sampleRate);
    if (flat)
        c.length = jmax (0.01, c.length * before.startSamplesPerBeat() / after.startSamplesPerBeat());
    else
        c.length = jmax (0.01, after.beatsFor (c.start, before.samplesBetween (c.start, c.end())));
}

int Edit::semitonesBetweenKeys (int fromRoot, Scale fromScale, int toRoot, Scale toScale)
{
    // Minor-sounding keys go by their relative major (root + 3), so A minor and C major match.
    auto isMinor = [] (Scale s) { return s == Scale::minor || s == Scale::minorPentatonic || s == Scale::harmonicMinor || s == Scale::blues; };
    auto isMajor = [] (Scale s) { return s == Scale::major || s == Scale::majorPentatonic; };
    if (isMinor (fromScale) != isMinor (toScale) && (isMajor (fromScale) || isMajor (toScale)))
    {
        if (isMinor (fromScale)) fromRoot += 3;
        if (isMinor (toScale))   toRoot += 3;
    }
    int d = ((toRoot - fromRoot) % 12 + 12) % 12;   // 0..11 up
    return d >= 6 ? d - 12 : d;                     // -6..5: down for the tritone, the smaller move otherwise
}

std::optional<int> Edit::semitonesToSongKey (const Track& t, const Clip& c) const
{
    if (! c.hasKey())
        return std::nullopt;
    const auto list = keysFor (&t);
    const auto* k = keys::at (list, c.start + 1.0e-9);
    if (k == nullptr && ! list.empty())
        k = &list.front();   // a clip before the first key change: the song's first key
    if (k == nullptr)
        return std::nullopt;
    return semitonesBetweenKeys (c.keyRoot, c.keyScale, k->root, k->scale);
}

//==============================================================================
static void truncateMidi (Clip& c)
{
    if (c.kind != ClipKind::midi)
        return;

    c.notes.erase (std::remove_if (c.notes.begin(), c.notes.end(), [&] (const Note& n) { return n.start >= c.length; }), c.notes.end());
    for (auto& n : c.notes)
        n.length = jmin (n.length, c.length - n.start);

    c.events.erase (std::remove_if (c.events.begin(), c.events.end(), [&] (const MidiEvent& e) { return e.beat >= c.length; }), c.events.end());
}

void Edit::trimClipStart (Clip& c, double newStart)
{
    double delta = newStart - c.start;

    if (c.kind == ClipKind::audio)
    {
        const auto map = clipMap (c, sampleRate);
        // Can't reveal audio from before the start of the file.
        delta = jmax (delta, map.beatsFor (c.start, -(double) c.sourceOffset));
        // Counted between the samples the two beats play on when the tempo changes, so what's
        // left plays exactly the samples it did.
        const int64 moved = map.isConstant() ? (int64) std::llround (delta * map.startSamplesPerBeat())
                                             : map.samplesAt (c.start + delta) - map.samplesAt (c.start);
        c.sourceOffset = jmax ((int64) 0, c.sourceOffset + moved);
    }
    else
    {
        for (auto& n : c.notes)
            n.start -= delta;

        c.notes.erase (std::remove_if (c.notes.begin(), c.notes.end(), [] (const Note& n) { return n.start + n.length <= 0.0; }), c.notes.end());
        for (auto& n : c.notes)
        {
            if (n.start < 0.0)
            {
                n.length += n.start;
                n.start = 0.0;
            }
        }

        for (auto& e : c.events)
            e.beat -= delta;
        c.events.erase (std::remove_if (c.events.begin(), c.events.end(), [] (const MidiEvent& e) { return e.beat < 0.0; }), c.events.end());
    }

    c.start += delta;
    c.length -= delta;
}

std::optional<Clip> Edit::clipPart (const Clip& c, double from, double to)
{
    from = jmax (from, c.start);
    to = jmin (to, c.end());
    if (to <= from + 1.0e-9)
        return std::nullopt;
    Clip part = c;
    if (from > c.start)
        trimClipStart (part, from);
    part.length = to - part.start;
    truncateMidi (part);
    return part;
}

int Edit::splitClip (Track& t, int clipId, double atBeat)
{
    auto index = t.indexOfClip (clipId);
    if (index < 0)
        return -1;

    auto& c = t.clips[(size_t) index];
    if (atBeat <= c.start + 1.0e-6 || atBeat >= c.end() - 1.0e-6)
        return -1;

    Clip right = c;
    right.id = newId();
    trimClipStart (right, atBeat);

    c.length = atBeat - c.start;
    truncateMidi (c);

    t.clips.insert (t.clips.begin() + index + 1, right);
    return right.id;
}

bool Edit::isFree (const Track& t, double from, double to)
{
    constexpr double touching = 1.0e-6;
    return std::none_of (t.clips.begin(), t.clips.end(), [=] (const Clip& c)
                         { return c.end() > from + touching && c.start < to - touching; });
}

void Edit::clearRange (Track& t, double from, double to, int exceptClipId)
{
    if (to <= from)
        return;

    std::vector<int> ids;
    for (auto& c : t.clips)
        if (c.id != exceptClipId && c.end() > from && c.start < to)
            ids.push_back (c.id);

    for (auto id : ids)
    {
        auto* c = t.findClip (id);
        if (c == nullptr)
            continue;

        if (c->start >= from && c->end() <= to)
        {
            t.clips.erase (t.clips.begin() + t.indexOfClip (id));
        }
        else if (c->start < from && c->end() > to)
        {
            splitClip (t, id, to);   // keeps the part after the range
            c = t.findClip (id);
            c->length = from - c->start;
            truncateMidi (*c);
        }
        else if (c->start < from)
        {
            c->length = from - c->start;
            truncateMidi (*c);
        }
        else
        {
            trimClipStart (*c, to);
        }
    }
}

//==============================================================================
// Undo. A snapshot holds what an undo puts back: which tracks, returns, groups and cue
// mixes exist and in what order (the same objects, so a deleted track comes back with its
// plug-ins still loaded, settings and all), plus each one's structural settings and clips.
// Continuous controls aren't in it: they live in the shared objects and keep their values.

struct TrackState
{
    std::shared_ptr<Track> track;
    String name;
    Colour colour;
    AudioInput input;
    String midiInput, midiOutput;
    int midiInputChannel = 0;
    int midiChannel = 1;
    int groupId = -1;
    OutputRoute output;
    std::vector<std::shared_ptr<Send>> sends;
    std::vector<std::shared_ptr<PluginSlot>> plugins;
    std::vector<bool> bypassed;
    std::vector<MemoryBlock> settings;   // parallel to plugins: the record of those whose settings undo (UndoableSettings)
    int eqPosition = -1;
    std::vector<KeyChange> keys;
    std::vector<Clip> clips;
    std::map<String, Clip> slots;   // launch clips
    bool looper = false;
    LoopSetup loopSetup;
    std::vector<AutoLane> automation;
    // The mix controls: fader, pan, send levels (parallel to sends) and the channel EQ.
    float volumeDb = 0.0f, pan = 0.0f;
    std::vector<float> sendLevels;
    struct Eq { bool enabled = true; bool on[ChannelEq::numBands] {}; float freq[ChannelEq::numBands] {}, gain[ChannelEq::numBands] {}, q[ChannelEq::numBands] {}; } eq;
};

struct GroupState
{
    std::shared_ptr<TrackGroup> group;
    String name;
    Colour colour;
    int busId = -1;
};

struct CueState
{
    std::shared_ptr<CueMix> cue;
    String name;
    Colour colour;
};

struct EditSnapshot
{
    double tempo = 120.0;
    AutoLane tempoLane;
    int timeSigNum = 4, timeSigDen = 4;
    std::vector<KeyChange> keys;
    std::vector<TrackState> tracks, buses;
    TrackState master;
    std::vector<GroupState> groups;
    std::vector<CueState> cues;
    std::vector<Scene> scenes;
    LaunchQuantize launchQuantize = LaunchQuantize::bar, loopsStartOn = LaunchQuantize::bar;
    bool loopsThenAdd = false;
    std::vector<SongMapping> songMappings;
};

static TrackState captureTrack (const std::shared_ptr<Track>& t)
{
    TrackState s;
    s.track = t;
    s.name = t->name;
    s.colour = t->colour;
    s.input = t->input;
    s.midiInput = t->midiInput;
    s.midiInputChannel = t->midiInputChannel;
    s.midiOutput = t->midiOutput;
    s.midiChannel = t->midiChannel;
    s.groupId = t->groupId;
    s.output = t->output;
    s.sends = t->sends;
    s.plugins = t->plugins;
    s.eqPosition = t->eqPosition;
    s.keys = t->keys;
    for (auto& p : t->plugins)
    {
        s.bypassed.push_back (p->bypassed.load());
        auto* u = dynamic_cast<UndoableSettings*> (p->instance.get());
        s.settings.push_back (u != nullptr ? u->undoRecord() : MemoryBlock());
    }
    s.clips = t->clips;
    s.slots = t->slots;
    s.looper = t->looper;
    s.loopSetup = t->loopSetup;
    s.automation = t->automation;
    s.volumeDb = t->volumeDb.load();
    s.pan = t->pan.load();
    for (auto& send : t->sends)
        s.sendLevels.push_back (send->levelDb.load());
    s.eq.enabled = t->eq.enabled.load();
    for (int i = 0; i < ChannelEq::numBands; ++i)
    {
        const auto& b = t->eq.bands[i];
        s.eq.on[i] = b.on.load();
        s.eq.freq[i] = b.freq.load();
        s.eq.gain[i] = b.gainDb.load();
        s.eq.q[i] = b.q.load();
    }
    return s;
}

static void restoreTrack (const TrackState& s)
{
    auto& t = *s.track;
    t.name = s.name;
    t.colour = s.colour;
    t.input = s.input;
    t.midiInput = s.midiInput;
    t.midiInputChannel = s.midiInputChannel;
    t.midiOutput = s.midiOutput;
    t.midiChannel = s.midiChannel;
    t.groupId = s.groupId;
    t.output = s.output;
    t.sends = s.sends;
    t.plugins = s.plugins;
    t.eqPosition = s.eqPosition;
    t.keys = s.keys;
    for (size_t i = 0; i < s.plugins.size() && i < s.bypassed.size(); ++i)
        s.plugins[i]->bypassed = s.bypassed[i];
    for (size_t i = 0; i < s.plugins.size() && i < s.settings.size(); ++i)
        if (auto* u = dynamic_cast<UndoableSettings*> (s.plugins[i]->instance.get()); u != nullptr && u->undoRecord() != s.settings[i])
            u->restoreUndoRecord (s.settings[i]);
    t.clips = s.clips;
    t.slots = s.slots;
    t.looper = s.looper;
    t.loopSetup = s.loopSetup;
    {
        // The lanes come back; how they're shown stays as it is now (and so do rows opened
        // since, with nothing drawn on them).
        auto lanes = s.automation;
        for (auto& l : lanes)
            if (auto* now = Edit::findLane (t, l.target))
            {
                l.shown = now->shown;
                l.height = now->height;
            }
        for (auto& now : t.automation)
            if (now.isKnown() && ! now.hasContent() && now.shown)
            {
                bool there = false;
                for (auto& l : lanes)
                    there = there || (l.isKnown() && l.target == now.target);
                if (! there)
                    lanes.push_back (now);
            }
        t.automation = std::move (lanes);
    }
    t.volumeDb = s.volumeDb;
    t.pan = s.pan;
    for (size_t i = 0; i < s.sends.size() && i < s.sendLevels.size(); ++i)
        s.sends[i]->levelDb = s.sendLevels[i];
    t.eq.enabled = s.eq.enabled;
    for (int i = 0; i < ChannelEq::numBands; ++i)
    {
        auto& b = t.eq.bands[i];
        b.on = s.eq.on[i];
        b.freq = s.eq.freq[i];
        b.gainDb = s.eq.gain[i];
        b.q = s.eq.q[i];
    }
}

static bool sameNotes (const std::vector<Note>& a, const std::vector<Note>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].pitch != b[i].pitch || ! exactlyEqual (a[i].start, b[i].start)
            || ! exactlyEqual (a[i].length, b[i].length) || ! exactlyEqual (a[i].velocity, b[i].velocity)
            || ! exactlyEqual (a[i].chance, b[i].chance))
            return false;
    return true;
}

static bool sameEvents (const std::vector<MidiEvent>& a, const std::vector<MidiEvent>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (! exactlyEqual (a[i].beat, b[i].beat) || a[i].size != b[i].size
            || std::memcmp (a[i].data, b[i].data, sizeof (a[i].data)) != 0)
            return false;
    return true;
}

static bool sameClips (const std::vector<Clip>& a, const std::vector<Clip>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
    {
        auto& x = a[i];
        auto& y = b[i];
        if (x.id != y.id || x.kind != y.kind || x.name != y.name || ! exactlyEqual (x.start, y.start)
            || ! exactlyEqual (x.length, y.length) || x.file != y.file || x.sourceOffset != y.sourceOffset
            || ! exactlyEqual (x.gainDb, y.gainDb) || ! sameNotes (x.notes, y.notes) || ! sameEvents (x.events, y.events)
            || x.laneLoops != y.laneLoops || ! exactlyEqual (x.sourceBpm, y.sourceBpm) || x.warp != y.warp
            || x.pitchSemitones != y.pitchSemitones || x.pitchCents != y.pitchCents || x.keyRoot != y.keyRoot
            || (x.hasKey() && x.keyScale != y.keyScale) || x.launch != y.launch
            || x.layers != y.layers || x.loop != y.loop)
            return false;
    }
    return true;
}

/** The same clips, but audio at its own speed covers other bars: what a tempo change does to it. */
static bool sameButForLengths (const std::vector<Clip>& a, std::vector<Clip> b)
{
    for (size_t i = 0; i < a.size() && i < b.size(); ++i)
        if (b[i].kind == ClipKind::audio && ! b[i].warp)
            b[i].length = a[i].length;
    return sameClips (a, b);
}

static bool sameSlots (const std::map<String, Clip>& a, const std::map<String, Clip>& b)
{
    if (a.size() != b.size())
        return false;
    for (auto ia = a.begin(), ib = b.begin(); ia != a.end(); ++ia, ++ib)
        if (ia->first != ib->first || ! sameClips ({ ia->second }, { ib->second }))
            return false;
    return true;
}

// Empty lanes (a row opened under a track, nothing drawn yet) are only view state.
static bool sameLanes (const std::vector<AutoLane>& a, const std::vector<AutoLane>& b)
{
    auto content = [] (const std::vector<AutoLane>& v)
    {
        std::vector<const AutoLane*> out;
        for (auto& l : v)
            if (! l.isKnown() || l.hasContent())
                out.push_back (&l);
        return out;
    };
    const auto x = content (a), y = content (b);
    if (x.size() != y.size())
        return false;
    for (size_t i = 0; i < x.size(); ++i)
        if (! x[i]->sameContent (*y[i]))
            return false;
    return true;
}

static bool sameEq (const TrackState::Eq& a, const TrackState::Eq& b)
{
    if (a.enabled != b.enabled)
        return false;
    for (int i = 0; i < ChannelEq::numBands; ++i)
        if (a.on[i] != b.on[i] || ! exactlyEqual (a.freq[i], b.freq[i]) || ! exactlyEqual (a.gain[i], b.gain[i]) || ! exactlyEqual (a.q[i], b.q[i]))
            return false;
    return true;
}

static bool sameTrack (const TrackState& a, const TrackState& b)
{
    return a.track == b.track && a.name == b.name && a.colour == b.colour
        && a.input.channel == b.input.channel && a.input.stereo == b.input.stereo && a.input.track == b.input.track
        && a.midiInput == b.midiInput && a.midiInputChannel == b.midiInputChannel && a.midiOutput == b.midiOutput && a.midiChannel == b.midiChannel
        && a.groupId == b.groupId
        && a.output.kind == b.output.kind && a.output.busId == b.output.busId
        && a.output.channel == b.output.channel && a.output.stereo == b.output.stereo
        && a.sends == b.sends && a.plugins == b.plugins && a.bypassed == b.bypassed && a.settings == b.settings && a.eqPosition == b.eqPosition
        && a.keys == b.keys && sameClips (a.clips, b.clips) && sameSlots (a.slots, b.slots) && a.looper == b.looper && a.loopSetup == b.loopSetup && sameLanes (a.automation, b.automation)
        && exactlyEqual (a.volumeDb, b.volumeDb) && exactlyEqual (a.pan, b.pan) && a.sendLevels == b.sendLevels
        && sameEq (a.eq, b.eq);
}

/** The 8 empty scenes a song starts with are made when they're first needed (ensureScenes), which
    isn't a change to the song: none at all and those 8 count as the same. */
static bool sameScenes (const std::vector<Scene>& a, const std::vector<Scene>& b)
{
    auto untouched = [] (const std::vector<Scene>& list)
    {
        if (list.empty())
            return true;
        if ((int) list.size() != Edit::kDefaultScenes)
            return false;
        for (auto& s : list)
            if (s.name.isNotEmpty() || s.extras.size() > 0)
                return false;
        return true;
    };
    return a == b || ((a.empty() || b.empty()) && untouched (a) && untouched (b));
}

static bool sameTracks (const std::vector<TrackState>& a, const std::vector<TrackState>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (! sameTrack (a[i], b[i]))
            return false;
    return true;
}

static bool sameTempoLane (const AutoLane& a, const AutoLane& b)
{
    return a.points == b.points && (a.on == b.on || a.points.empty());   // off with nothing on it is nothing
}

static bool sameSnapshot (const EditSnapshot& a, const EditSnapshot& b)
{
    if (! exactlyEqual (a.tempo, b.tempo) || ! sameTempoLane (a.tempoLane, b.tempoLane) || a.timeSigNum != b.timeSigNum || a.timeSigDen != b.timeSigDen
        || a.keys != b.keys || ! sameTracks (a.tracks, b.tracks) || ! sameTracks (a.buses, b.buses) || ! sameTrack (a.master, b.master)
        || a.groups.size() != b.groups.size() || a.cues.size() != b.cues.size()
        || ! sameScenes (a.scenes, b.scenes) || a.launchQuantize != b.launchQuantize || a.loopsStartOn != b.loopsStartOn || a.loopsThenAdd != b.loopsThenAdd
        || a.songMappings != b.songMappings)
        return false;
    for (size_t i = 0; i < a.groups.size(); ++i)
        if (a.groups[i].group != b.groups[i].group || a.groups[i].name != b.groups[i].name
            || a.groups[i].colour != b.groups[i].colour || a.groups[i].busId != b.groups[i].busId)
            return false;
    for (size_t i = 0; i < a.cues.size(); ++i)
        if (a.cues[i].cue != b.cues[i].cue || a.cues[i].name != b.cues[i].name || a.cues[i].colour != b.cues[i].colour)
            return false;
    return true;
}

// What a step changed, in a few words, for the Undo History window.
static String dbWords (float db)
{
    if (db <= kSilenceDb + 0.05f)
        return "off";
    return (db > 0.05f ? "+" : "") + String (db, 1) + " dB";
}

static String panWords (float p)
{
    const int v = roundToInt (p * 50.0f);
    return v == 0 ? String ("centre") : String (std::abs (v)) + (v < 0 ? "L" : "R");
}

// "Key at bar 17: C major", "Removed the key at bar 9", or "Key changes" for several at once.
static String describeKeyStep (const std::vector<KeyChange>& before, const std::vector<KeyChange>& after,
                               const EditSnapshot& b, const String& onTrack = {})
{
    const double bpb = b.timeSigNum * 4.0 / b.timeSigDen;
    const String on = onTrack.isEmpty() ? String() : " on " + onTrack;
    auto bar = [bpb] (double beat) { return String (beat / bpb + 1.0, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); };
    auto has = [] (const std::vector<KeyChange>& list, const KeyChange& k)
    {
        return std::find (list.begin(), list.end(), k) != list.end();
    };
    std::vector<KeyChange> added, removed;
    for (auto& k : after)  if (! has (before, k)) added.push_back (k);
    for (auto& k : before) if (! has (after, k))  removed.push_back (k);

    if (added.size() == 1 && removed.size() <= 1)
        return "Key at bar " + bar (added[0].beat) + on + ": " + keys::keyName (added[0]);
    if (added.empty() && after.empty() && ! onTrack.isEmpty())
        return onTrack + " follows the song's key";
    if (added.empty() && removed.size() == 1)
        return "Removed the key at bar " + bar (removed[0].beat) + on;
    return onTrack.isEmpty() ? String ("Key changes") : "Keys on " + onTrack;
}

// "Tempo 120 to 128 at bar 33", "Tempo 128 at bar 33", or "Tempo changes" for several at once.
String describeTempoStep (const AutoLane& a, const AutoLane& b, double beatsPerBar)
{
    if (b.points.empty())
        return "Removed the tempo changes";
    if (a.points == b.points)
        return b.on ? "Tempo changes on" : "Tempo changes off";
    auto bar = [&] (double beat) { return String (beat / beatsPerBar + 1.0, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); };
    auto bpm = [] (float v) { return String ((double) v, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); };
    auto without = [] (const std::vector<AutoPoint>& list, const std::vector<AutoPoint>& other)
    {
        std::vector<AutoPoint> out;
        for (auto& p : list)
            if (std::find (other.begin(), other.end(), p) == other.end())
                out.push_back (p);
        return out;
    };
    const auto added = without (b.points, a.points), gone = without (a.points, b.points);
    if (added.size() == 1 && gone.size() == 1)
    {
        const auto& p = added[0];
        const auto& q = gone[0];
        if (exactlyEqual (p.beat, q.beat) && ! exactlyEqual (p.value, q.value))
            return "Tempo " + bpm (q.value) + " to " + bpm (p.value) + " at bar " + bar (p.beat);
        if (! exactlyEqual (p.beat, q.beat))
            return "Moved the tempo change at bar " + bar (q.beat) + " to bar " + bar (p.beat);
        return "Tempo change at bar " + bar (p.beat);
    }
    if (added.size() == 1 && gone.empty())
        return "Tempo " + bpm (added[0].value) + " at bar " + bar (added[0].beat);
    if (a.points.empty() && added.size() == 2 && added[0].beat <= 0.0 && added[0].shape == AutoShape::step)
        return "Tempo " + bpm (added[0].value) + " to " + bpm (added[1].value) + " at bar " + bar (added[1].beat);   // the first change
    if (added.empty() && gone.size() == 1)
        return "Removed the tempo change at bar " + bar (gone[0].beat);
    if (b.points.size() <= 4)
    {
        StringArray all;
        for (auto& p : b.points)
            all.add (bpm (p.value) + " at bar " + bar (p.beat));
        return "Tempo changes: " + all.joinIntoString (", ");
    }
    return "Tempo changes: " + String ((int) b.points.size()) + " points";
}

static String describeStep (const EditSnapshot& a, const EditSnapshot& b)
{
    StringArray out;
    auto q = [] (const String& name) { return "\"" + name + "\""; };

    const bool tempoChanged = ! exactlyEqual (a.tempo, b.tempo) || ! sameTempoLane (a.tempoLane, b.tempoLane);
    if (! exactlyEqual (a.tempo, b.tempo))
        out.add ("Tempo " + String (b.tempo, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " BPM");
    if (! sameTempoLane (a.tempoLane, b.tempoLane))
        out.add (describeTempoStep (a.tempoLane, b.tempoLane, b.timeSigNum * 4.0 / b.timeSigDen));
    if (a.timeSigNum != b.timeSigNum || a.timeSigDen != b.timeSigDen)
        out.add ("Time signature " + String (b.timeSigNum) + "/" + String (b.timeSigDen));
    if (a.keys != b.keys)
        out.add (describeKeyStep (a.keys, b.keys, b));

    auto find = [] (const std::vector<TrackState>& list, const std::shared_ptr<Track>& t) -> const TrackState*
    {
        for (auto& ts : list)
            if (ts.track == t)
                return &ts;
        return nullptr;
    };

    auto compareTrack = [&] (const TrackState& x, const TrackState& y)
    {
        const auto& name = y.name;
        if (x.name != y.name)
            out.add ("Renamed " + q (x.name) + " to " + q (y.name));
        if (x.colour != y.colour)
            out.add ("Colour of " + q (name));
        if (! exactlyEqual (x.volumeDb, y.volumeDb))
            out.add (q (name) + " fader " + dbWords (y.volumeDb));
        if (! exactlyEqual (x.pan, y.pan))
            out.add (q (name) + " pan " + panWords (y.pan));
        if (x.keys != y.keys)
            out.add (describeKeyStep (x.keys, y.keys, b, q (name)));
        if (! sameLanes (x.automation, y.automation))
        {
            // "Volume automation on "Vocals"", or "Automation on "Vocals"" for several lanes.
            StringArray kinds;
            auto note = [&] (const AutoLane& l)
            {
                const auto k = l.target.kind == AutoKind::param && l.target.name.isNotEmpty() ? l.target.name
                                                                                              : automation::kindName (l.target.kind);
                if (! kinds.contains (k)) kinds.add (k);
            };
            for (auto& l : y.automation)
            {
                if (l.isKnown() && ! l.hasContent())
                    continue;
                const AutoLane* before = nullptr;
                for (auto& m : x.automation) if (m.target == l.target) before = &m;
                if (before == nullptr || ! before->sameContent (l)) note (l);
            }
            for (auto& m : x.automation)
            {
                if (m.isKnown() && ! m.hasContent())
                    continue;
                bool still = false;
                for (auto& l : y.automation) if (l.target == m.target) still = true;
                if (! still) note (m);
            }
            out.add ((kinds.size() == 1 ? kinds[0] + " automation" : String ("Automation")) + " on " + q (name));
        }
        if (! sameEq (x.eq, y.eq))
        {
            String what = q (name) + " EQ";
            for (int i = 0; i < ChannelEq::numBands; ++i)
                if (x.eq.on[i] != y.eq.on[i] || ! exactlyEqual (x.eq.freq[i], y.eq.freq[i])
                    || ! exactlyEqual (x.eq.gain[i], y.eq.gain[i]) || ! exactlyEqual (x.eq.q[i], y.eq.q[i]))
                {
                    what << ": " << ChannelEq::bandName (i);
                    if (! y.eq.on[i])
                        what << " off";
                    else
                    {
                        what << " " << roundToInt (y.eq.freq[i]) << " Hz";
                        if (i != 0 && i != ChannelEq::numBands - 1)
                            what << " " << (y.eq.gain[i] >= 0 ? "+" : "") << String (y.eq.gain[i], 1) << " dB";
                    }
                    break;
                }
            if (x.eq.enabled != y.eq.enabled)
                what = q (name) + (y.eq.enabled ? " EQ on" : " EQ off");
            out.add (what);
        }
        if (x.sends != y.sends)
            out.add (q (name) + " sends");
        else if (x.sendLevels != y.sendLevels)
            out.add (q (name) + " send level");
        if (x.plugins == y.plugins && x.eqPosition != y.eqPosition)
        {
            String where = "after its plug-ins";
            if (y.eqPosition == 0)
                where = "before its plug-ins";
            else if (y.eqPosition > 0 && y.eqPosition <= (int) y.plugins.size())
                where = "after " + y.plugins[(size_t) y.eqPosition - 1]->getName();
            out.add ("Moved " + q (name) + " EQ " + where);
        }
        if (x.plugins != y.plugins)
        {
            int added = 0, removed = 0;
            String one;
            for (auto& p : y.plugins)
                if (std::find (x.plugins.begin(), x.plugins.end(), p) == x.plugins.end())
                    ++added, one = p->getName();
            for (auto& p : x.plugins)
                if (std::find (y.plugins.begin(), y.plugins.end(), p) == y.plugins.end())
                    ++removed, one = p->getName();
            if (added == 1 && removed == 0)        out.add ("Added " + one + " to " + q (name));
            else if (removed == 1 && added == 0)   out.add ("Removed " + one + " from " + q (name));
            else if (added + removed == 0)         out.add ("Reordered plug-ins on " + q (name));
            else                                   out.add ("Plug-ins on " + q (name));
        }
        else if (x.bypassed != y.bypassed)
        {
            for (size_t i = 0; i < y.bypassed.size() && i < x.bypassed.size(); ++i)
                if (x.bypassed[i] != y.bypassed[i])
                {
                    out.add ((y.bypassed[i] ? "Bypassed " : "Switched on ") + y.plugins[i]->getName() + " on " + q (name));
                    break;
                }
        }
        if (x.plugins == y.plugins && x.settings != y.settings)
            for (size_t i = 0; i < y.settings.size() && i < x.settings.size(); ++i)
                if (x.settings[i] != y.settings[i])
                {
                    out.add (y.plugins[i]->getName() + " on " + q (name));
                    break;
                }
        if (x.input.channel != y.input.channel || x.input.stereo != y.input.stereo || x.input.track != y.input.track
            || x.midiInput != y.midiInput || x.midiInputChannel != y.midiInputChannel)
            out.add ("Input of " + q (name));
        if (x.output.kind != y.output.kind || x.output.busId != y.output.busId || x.output.channel != y.output.channel
            || x.output.stereo != y.output.stereo || x.groupId != y.groupId)
            out.add ("Output of " + q (name));
        if (x.midiOutput != y.midiOutput || x.midiChannel != y.midiChannel)
            out.add ("MIDI out of " + q (name));
        if (! sameClips (x.clips, y.clips) && ! (tempoChanged && sameButForLengths (x.clips, y.clips)))
        {
            const int dx = (int) x.clips.size(), dy = (int) y.clips.size();
            if (dy > dx)        out.add ((dy - dx == 1 ? "Added a clip" : "Added " + String (dy - dx) + " clips") + " on " + q (name));
            else if (dy < dx)   out.add ((dx - dy == 1 ? "Deleted a clip" : "Deleted " + String (dx - dy) + " clips") + " on " + q (name));
            else
            {
                bool notesOnly = true;
                for (size_t i = 0; i < x.clips.size(); ++i)
                {
                    const auto& c = x.clips[i];
                    const auto& d = y.clips[i];
                    if (c.id != d.id || ! exactlyEqual (c.start, d.start) || ! exactlyEqual (c.length, d.length)
                        || c.sourceOffset != d.sourceOffset || ! exactlyEqual (c.gainDb, d.gainDb) || c.file != d.file
                        || ! exactlyEqual (c.sourceBpm, d.sourceBpm) || c.warp != d.warp || c.pitchSemitones != d.pitchSemitones
                        || c.pitchCents != d.pitchCents || c.keyRoot != d.keyRoot || c.keyScale != d.keyScale || c.layers != d.layers || c.loop != d.loop)
                        notesOnly = false;
                }
                out.add ((notesOnly ? "Edited notes on " : "Edited clips on ") + q (name));
            }
        }
        if (x.looper != y.looper)
            out.add ((y.looper ? "Made a ring of " : "Took the ring off ") + q (name));
        else if (x.loopSetup != y.loopSetup)
            out.add ("Loop settings of " + q (name));
        if (! sameSlots (x.slots, y.slots))
        {
            // "Launch clip in "Chorus" on "Bass"": the scene by its name, or its row.
            StringArray where;
            auto sceneWords = [&b] (const String& uid)
            {
                for (size_t i = 0; i < b.scenes.size(); ++i)
                    if (b.scenes[i].uid == uid)
                        return b.scenes[i].name.isNotEmpty() ? "\"" + b.scenes[i].name + "\"" : "scene " + String ((int) i + 1);
                return String ("a removed scene");
            };
            for (auto* m : { &x.slots, &y.slots })
                for (auto& [uid, c] : *m)
                {
                    const auto* other = (m == &x.slots ? &y.slots : &x.slots);
                    auto it = other->find (uid);
                    if (it == other->end() || ! sameClips ({ c }, { it->second }))
                        where.addIfNotAlreadyThere (sceneWords (uid));
                }
            out.add ((where.size() == 1 ? "Launch clip in " + where[0] : String ("Launch clips")) + " on " + q (name));
        }
    };

    auto compareList = [&] (const std::vector<TrackState>& x, const std::vector<TrackState>& y, const String& noun)
    {
        for (auto& ts : y)
            if (find (x, ts.track) == nullptr)
                out.add ("Added " + noun + " " + q (ts.name));
        for (auto& ts : x)
            if (find (y, ts.track) == nullptr)
                out.add ("Deleted " + noun + " " + q (ts.name));
        bool moved = false;
        std::vector<std::shared_ptr<Track>> kx, ky;
        for (auto& ts : x) if (find (y, ts.track) != nullptr) kx.push_back (ts.track);
        for (auto& ts : y) if (find (x, ts.track) != nullptr) ky.push_back (ts.track);
        moved = kx != ky;
        if (moved)
            out.add ("Moved " + noun + "s");
        for (auto& ts : y)
            if (auto* before = find (x, ts.track))
                compareTrack (*before, ts);
    };

    compareList (a.tracks, b.tracks, "track");
    compareList (a.buses, b.buses, "return");
    compareTrack (a.master, b.master);
    if (a.groups.size() != b.groups.size())
        out.add (b.groups.size() > a.groups.size() ? "Grouped tracks" : "Ungrouped tracks");
    else
        for (size_t i = 0; i < a.groups.size(); ++i)
            if (a.groups[i].name != b.groups[i].name || a.groups[i].colour != b.groups[i].colour)
            {
                out.add ("Group " + q (b.groups[i].name));
                break;
            }
    if (a.cues.size() != b.cues.size())
        out.add ("Cue mixes");
    if (a.launchQuantize != b.launchQuantize)
        out.add ("Launch quantize " + session::quantizeName (b.launchQuantize));
    if (a.loopsStartOn != b.loopsStartOn || a.loopsThenAdd != b.loopsThenAdd)
        out.add ("Looper settings");
    if (a.songMappings != b.songMappings)
    {
        // "Mapped Knob 3 on APC Key 25 mk2 to this song", "Removed a song mapping"
        const SongMapping* added = nullptr;
        for (auto& m : b.songMappings)
            if (std::find (a.songMappings.begin(), a.songMappings.end(), m) == a.songMappings.end())
                added = &m;
        if (added != nullptr)
            out.add ("Mapped " + Edit::describeControl (*added) + " in this song");
        else
            out.add (a.songMappings.size() - b.songMappings.size() == 1 ? "Removed a song mapping" : "Removed song mappings");
    }
    if (! sameScenes (a.scenes, b.scenes))
    {
        std::vector<String> ua, ub;
        for (auto& sc : a.scenes) ua.push_back (sc.uid);
        for (auto& sc : b.scenes) ub.push_back (sc.uid);
        if (ub.size() > ua.size())        out.add (ub.size() - ua.size() == 1 ? "Added a scene" : "Added scenes");
        else if (ub.size() < ua.size())   out.add (ua.size() - ub.size() == 1 ? "Deleted a scene" : "Deleted scenes");
        else if (ua != ub)                out.add ("Moved scenes");
        else
            for (size_t i = 0; i < b.scenes.size(); ++i)
                if (a.scenes[i].name != b.scenes[i].name)
                {
                    out.add ("Renamed scene " + String ((int) i + 1) + (b.scenes[i].name.isNotEmpty() ? " to \"" + b.scenes[i].name + "\"" : String()));
                    break;
                }
    }

    if (out.isEmpty())
        return "Change";
    if (out.size() <= 2)
        return out.joinIntoString (", ");
    return out[0] + ", " + out[1] + " and " + String (out.size() - 2) + " more";
}

std::shared_ptr<const EditSnapshot> Edit::capture() const
{
    auto s = std::make_shared<EditSnapshot>();
    s->tempo = tempo;
    s->tempoLane = tempoLane;
    s->timeSigNum = timeSigNum;
    s->timeSigDen = timeSigDen;
    s->keys = keys;
    for (auto& t : tracks) s->tracks.push_back (captureTrack (t));
    for (auto& t : buses)  s->buses.push_back (captureTrack (t));
    s->master = captureTrack (master);
    for (auto& g : groups) s->groups.push_back ({ g, g->name, g->colour, g->busId });
    for (auto& c : cues)   s->cues.push_back ({ c, c->name, c->colour });
    s->scenes = scenes;
    s->launchQuantize = launchQuantize;
    s->loopsStartOn = loopsStartOn;
    s->loopsThenAdd = loopsThenAdd;
    s->songMappings = songMappings;
    return s;
}

void Edit::restore (const EditSnapshot& s)
{
    // Plug-ins this takes away get their editor windows closed (they stay loaded, for redo).
    std::set<PluginSlot*> kept;
    for (auto* list : { &s.tracks, &s.buses })
        for (auto& ts : *list)
            for (auto& p : ts.plugins)
                kept.insert (p.get());
    for (auto& p : s.master.plugins)
        kept.insert (p.get());

    auto closeGone = [&kept] (const Track& t)
    {
        for (auto& p : t.plugins)
            if (kept.count (p.get()) == 0)
                p->window.reset();
    };
    for (auto& t : tracks) closeGone (*t);
    for (auto& t : buses)  closeGone (*t);
    closeGone (*master);

    tempo = s.tempo;
    {
        // As with a track's lanes, how it's shown stays as it is now.
        const bool shown = tempoLane.shown;
        const float height = tempoLane.height;
        tempoLane = s.tempoLane;
        tempoLane.shown = shown;
        tempoLane.height = height;
    }
    timeSigNum = s.timeSigNum;
    timeSigDen = s.timeSigDen;
    keys = s.keys;

    tracks.clear();
    for (auto& ts : s.tracks) { restoreTrack (ts); tracks.push_back (ts.track); }
    buses.clear();
    for (auto& ts : s.buses)  { restoreTrack (ts); buses.push_back (ts.track); }
    restoreTrack (s.master);

    groups.clear();
    for (auto& g : s.groups)
    {
        g.group->name = g.name;
        g.group->colour = g.colour;
        g.group->busId = g.busId;
        groups.push_back (g.group);
    }
    cues.clear();
    for (auto& c : s.cues)
    {
        c.cue->name = c.name;
        c.cue->colour = c.colour;
        cues.push_back (c.cue);
    }
    scenes = s.scenes;
    launchQuantize = s.launchQuantize;
    loopsStartOn = s.loopsStartOn;
    loopsThenAdd = s.loopsThenAdd;
    songMappings = s.songMappings;
}

void Edit::scheduleUndoStep()
{
    if (restoring)
        return;
    if (committed == nullptr)
        committed = capture();   // first change since the project was set up
    stepPending = true;
    if (MessageManager::getInstanceWithoutCreating() != nullptr)
        startTimer (400);        // a drag or a burst of changes ends up as one step
}

void Edit::commitUndoStep()
{
    // Compares with the last step even when nothing called changed(), so an edit made
    // without telling anyone still becomes a step of its own before the next one starts.
    stepPending = false;
    stopTimer();

    auto now = capture();
    if (committed != nullptr && ! sameSnapshot (*now, *committed))
    {
        StepInfo info;
        info.label = pendingLabel.isNotEmpty() ? pendingLabel : describeStep (*committed, *now);
        info.byAssistant = pendingByAssistant;
        info.timeMs = Time::currentTimeMillis();
        info.groupsMuted = pendingGroupMutes;
        undoStack.push_back (committed);
        doneInfo.push_back (info);
        if (undoStack.size() > 100)
        {
            undoStack.erase (undoStack.begin());
            doneInfo.erase (doneInfo.begin());
        }
        redoStack.clear();
        undoneInfo.clear();
        historyChanged.sendChangeMessage();
    }
    pendingLabel.clear();
    pendingByAssistant = false;
    pendingGroupMutes.clear();
    committed = now;
}

void Edit::labelNextStep (const String& label, bool byAssistant)
{
    pendingLabel = label;
    pendingByAssistant = byAssistant;
}

void Edit::muteGroupInNextStep (int groupId)
{
    if (auto g = findGroup (groupId); g != nullptr && ! g->mute.load())
    {
        g->mute = true;
        pendingGroupMutes.push_back (groupId);
    }
}

bool Edit::goToDepth (int depth)
{
    commitUndoStep();
    depth = jlimit (0, getUndoDepth() + (int) redoStack.size(), depth);
    bool moved = false;
    while (getUndoDepth() > depth && undo())
        moved = true;
    while (getUndoDepth() < depth && redo())
        moved = true;
    return moved;
}

void Edit::discardUncommitted()
{
    stepPending = false;
    stopTimer();
    if (committed == nullptr)
        return;
    const ScopedValueSetter<bool> busy (restoring, true);
    restore (*committed);
    changed();
}

void Edit::clearUndo()
{
    stepPending = false;
    stopTimer();
    undoStack.clear();
    redoStack.clear();
    doneInfo.clear();
    undoneInfo.clear();
    pendingLabel.clear();
    pendingByAssistant = false;
    pendingGroupMutes.clear();
    committed = capture();
    historyChanged.sendChangeMessage();
}

bool Edit::undo()
{
    commitUndoStep();
    if (undoStack.empty())
        return false;

    redoStack.push_back (committed);
    committed = undoStack.back();
    undoStack.pop_back();
    undoneInfo.push_back (doneInfo.back());
    doneInfo.pop_back();
    historyChanged.sendChangeMessage();
    {
        const ScopedValueSetter<bool> busy (restoring, true);
        restore (*committed);
        for (auto id : undoneInfo.back().groupsMuted)
            if (auto g = findGroup (id))
                g->mute = false;
        changed();
    }
    return true;
}

bool Edit::redo()
{
    commitUndoStep();
    if (redoStack.empty())
        return false;

    undoStack.push_back (committed);
    committed = redoStack.back();
    redoStack.pop_back();
    doneInfo.push_back (undoneInfo.back());
    undoneInfo.pop_back();
    historyChanged.sendChangeMessage();
    {
        const ScopedValueSetter<bool> busy (restoring, true);
        restore (*committed);
        for (auto id : doneInfo.back().groupsMuted)
            if (auto g = findGroup (id))
                g->mute = true;
        changed();
    }
    return true;
}

//==============================================================================
String Edit::trackKindToString (TrackKind k)
{
    switch (k)
    {
        case TrackKind::audio:  return "audio";
        case TrackKind::midi:   return "midi";
        case TrackKind::bus:    return "return";
        case TrackKind::master: return "master";
    }
    return "audio";
}

TrackKind Edit::trackKindFromString (const String& s)
{
    if (s == "midi")   return TrackKind::midi;
    if (s == "return") return TrackKind::bus;
    if (s == "master") return TrackKind::master;
    return TrackKind::audio;
}

static String monitorToString (int m)
{
    return m == (int) Monitor::in ? "in" : m == (int) Monitor::off ? "off" : "auto";
}

static int monitorFromString (const String& s)
{
    return s == "in" ? (int) Monitor::in : s == "off" ? (int) Monitor::off : (int) Monitor::automatic;
}

// Loops.cpp: a loop's layers and settings in a clip's object.
void loopToVar (DynamicObject&, const Clip&, const std::function<String (const File&)>& path);
void loopFromVar (const var&, Clip&, const File& baseDir);

var Edit::clipToVar (const Clip& c, bool fullPaths) const
{
    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("id", c.id);
    o->setProperty ("kind", c.kind == ClipKind::audio ? "audio" : "midi");
    o->setProperty ("name", c.name);
    o->setProperty ("start", c.start);
    o->setProperty ("length", c.length);

    if (c.kind == ClipKind::audio)
    {
        // Paths inside the project folder are stored relative, so the folder can move.
        String path = c.file.getFullPathName();
        if (! fullPaths && workDir != File() && c.file.isAChildOf (workDir))
            path = c.file.getRelativePathFrom (workDir).replaceCharacter ('\\', '/');

        o->setProperty ("file", path);
        o->setProperty ("offset", (int64) c.sourceOffset);
        o->setProperty ("gain", c.gainDb);
        // Tempo and pitch, only when set: older Lathes play the clip as recorded.
        if (c.sourceBpm > 0.0)
            o->setProperty ("bpm", c.sourceBpm);
        if (c.warp)
            o->setProperty ("warp", true);
        if (c.pitchSemitones != 0)
            o->setProperty ("pitch", c.pitchSemitones);
        if (c.pitchCents != 0)
            o->setProperty ("cents", c.pitchCents);
        if (c.hasKey())
            o->setProperty ("key", keys::keyName (c.keyRoot, c.keyScale));
        if (c.isLoop())
            loopToVar (*o, c, [&] (const File& f)
            {
                return ! fullPaths && workDir != File() && f.isAChildOf (workDir) ? f.getRelativePathFrom (workDir).replaceCharacter ('\\', '/')
                                                                                  : f.getFullPathName();
            });
    }
    else
    {
        Array<var> notes;
        for (auto& n : c.notes)
        {
            // A chance is a fifth number, only when it's less than always: older Lathes read the
            // first four and play the note every time.
            Array<var> note { n.pitch, n.start, n.length, n.velocity };
            if (n.chance < 1.0f)
                note.add (n.chance);
            notes.add (note);
        }
        o->setProperty ("notes", notes);
        if (! c.laneLoops.empty())
        {
            Array<var> loops;   // [pitch, beats]: Drum Sequencer lanes with their own length
            for (auto& [pitch, beats] : c.laneLoops)
                loops.add (Array<var> { pitch, beats });
            o->setProperty ("laneLoops", loops);
        }

        Array<var> events;
        for (auto& e : c.events)
        {
            Array<var> ev { e.beat };
            for (int i = 0; i < e.size; ++i)
                ev.add ((int) e.data[i]);
            events.add (ev);
        }
        if (! events.isEmpty())
            o->setProperty ("events", events);
    }

    // Launch view launch settings, only what differs from the default.
    if (! c.launch.isDefault())
    {
        const auto& l = c.launch;
        DynamicObject::Ptr lo = new DynamicObject();
        if (l.quantize != LaunchQuantize::song) lo->setProperty ("quantize", session::quantizeName (l.quantize));
        if (! l.loop)                           lo->setProperty ("loop", false);
        if (l.followAfter > 0.0)                lo->setProperty ("after", l.followAfter);
        if (l.actionA != FollowAction::none)    lo->setProperty ("then", session::actionName (l.actionA));
        if (l.actionB != FollowAction::none)    lo->setProperty ("or", session::actionName (l.actionB));
        if (l.chanceA != 100)                   lo->setProperty ("chance", l.chanceA);
        if (l.actionA == FollowAction::clip)    lo->setProperty ("thenClip", l.targetA);
        if (l.actionB == FollowAction::clip)    lo->setProperty ("orClip", l.targetB);
        if (! l.colour.isTransparent())         lo->setProperty ("colour", l.colour.toString());
        o->setProperty ("launch", var (lo.get()));
    }

    return var (o.get());
}

Clip Edit::clipFromVar (const var& v, const File& baseDir) const
{
    Clip c;
    c.id = (int) v["id"];
    c.kind = v["kind"].toString() == "midi" ? ClipKind::midi : ClipKind::audio;
    c.name = v["name"].toString();
    c.start = (double) v["start"];
    c.length = jmax (0.01, (double) v["length"]);

    if (c.kind == ClipKind::audio)
    {
        const auto path = v["file"].toString();
        const auto base = baseDir != File() ? baseDir : workDir;
        c.file = File::isAbsolutePath (path) ? File (path) : base.getChildFile (path);
        c.sourceOffset = (int64) v["offset"];
        c.gainDb = (float) (double) v["gain"];
        if (const auto bpm = (double) v.getProperty ("bpm", 0.0); bpm > 0.0)
            c.sourceBpm = jlimit (Clip::kMinSourceBpm, Clip::kMaxSourceBpm, bpm);
        c.warp = (bool) v.getProperty ("warp", false) && c.sourceBpm > 0.0;
        c.pitchSemitones = jlimit (-Clip::kMaxPitchSemitones, Clip::kMaxPitchSemitones, (int) v.getProperty ("pitch", 0));
        c.pitchCents = jlimit (-100, 100, (int) v.getProperty ("cents", 0));
        if (auto k = keys::parse (v["key"].toString()))
        {
            c.keyRoot = k->first;
            c.keyScale = k->second;
        }
        loopFromVar (v, c, base);
    }
    else
    {
        if (auto* notes = v["notes"].getArray())
        {
            for (auto& n : *notes)
            {
                Note note;
                note.pitch = jlimit (0, 127, (int) n[0]);
                note.start = (double) n[1];
                note.length = jmax (0.001, (double) n[2]);
                note.velocity = jlimit (0.0f, 1.0f, (float) (double) n[3]);
                if (n.size() > 4)
                    note.chance = jlimit (0.0f, 1.0f, (float) (double) n[4]);
                c.notes.push_back (note);
            }
        }
        if (auto* loops = v["laneLoops"].getArray())
            for (auto& l : *loops)
                if (l.size() >= 2 && (double) l[1] > 0.0)
                    c.laneLoops[jlimit (0, 127, (int) l[0])] = (double) l[1];

        if (auto* events = v["events"].getArray())
        {
            for (auto& e : *events)
            {
                if (auto* a = e.getArray(); a != nullptr && a->size() >= 2)
                {
                    MidiEvent ev;
                    ev.beat = (double) (*a)[0];
                    ev.size = jmin (3, a->size() - 1);
                    for (int i = 0; i < ev.size; ++i)
                        ev.data[i] = (uint8) (int) (*a)[i + 1];
                    c.events.push_back (ev);
                }
            }
        }
    }

    if (const auto lv = v["launch"]; lv.isObject())
    {
        auto& l = c.launch;
        if (auto q = session::parseQuantize (lv.getProperty ("quantize", "song").toString()))
            l.quantize = *q;
        l.loop = (bool) lv.getProperty ("loop", true);
        l.followAfter = jlimit (0.0, 100000.0, (double) lv.getProperty ("after", 0.0));
        l.actionA = session::parseAction (lv.getProperty ("then", "none").toString()).value_or (FollowAction::none);
        l.actionB = session::parseAction (lv.getProperty ("or", "none").toString()).value_or (FollowAction::none);
        l.chanceA = jlimit (0, 100, (int) lv.getProperty ("chance", 100));
        l.targetA = jlimit (1, kMaxScenes, (int) lv.getProperty ("thenClip", 1));
        l.targetB = jlimit (1, kMaxScenes, (int) lv.getProperty ("orClip", 1));
        if (lv["colour"].isString())
            l.colour = Colour::fromString (lv["colour"].toString());
    }

    return c;
}

var Edit::trackToVar (const Track& t, bool asTemplate) const
{
    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("id", t.id);
    o->setProperty ("uid", t.uid);
    o->setProperty ("kind", trackKindToString (t.kind));
    o->setProperty ("name", t.name);
    o->setProperty ("colour", t.colour.toString());
    o->setProperty ("volume", t.volumeDb.load());
    o->setProperty ("pan", t.pan.load());
    o->setProperty ("mute", t.mute.load());
    o->setProperty ("solo", t.solo.load());
    o->setProperty ("arm", t.arm.load());
    o->setProperty ("monitor", monitorToString (t.monitor.load()));

    if (t.isMidi() && t.input.isTrack())
    {
        DynamicObject::Ptr in = new DynamicObject();
        in->setProperty ("track", t.input.track);
        o->setProperty ("input", var (in.get()));
    }
    if (t.isAudio())
    {
        DynamicObject::Ptr in = new DynamicObject();
        in->setProperty ("channel", t.input.channel);
        in->setProperty ("stereo", t.input.stereo);
        if (t.input.isTrack())
            in->setProperty ("track", t.input.track);
        o->setProperty ("input", var (in.get()));
    }

    if (t.groupId >= 0)
        o->setProperty ("group", t.groupId);
    if (! asTemplate && ! t.keys.empty())
    {
        Array<var> list;
        for (auto& k : t.keys)
            list.add (keys::toVar (k));
        o->setProperty ("keys", list);
    }

    if (t.isMidi())
    {
        o->setProperty ("midiInput", t.midiInput);
        if (t.midiInputChannel > 0)   // left out for all channels, so older songs save as they were
            o->setProperty ("midiInputChannel", t.midiInputChannel);
        o->setProperty ("midiOutput", t.midiOutput);
        o->setProperty ("midiChannel", t.midiChannel);
        // Left out when it follows the instrument, so older songs save as they were.
        if (t.noteView != NoteView::automatic)
            o->setProperty ("noteEditor", t.noteView == NoteView::drums ? "drums" : "pianoRoll");
    }

    DynamicObject::Ptr out = new DynamicObject();
    out->setProperty ("kind", t.output.kind == OutputRoute::Kind::bus ? "return"
                            : t.output.kind == OutputRoute::Kind::hardware ? "hardware" : "master");
    out->setProperty ("return", t.output.busId);
    out->setProperty ("channel", t.output.channel);
    out->setProperty ("stereo", t.output.stereo);
    o->setProperty ("output", var (out.get()));

    Array<var> sends;
    for (auto& s : t.sends)
    {
        DynamicObject::Ptr so = new DynamicObject();
        so->setProperty ("return", s->busId);
        so->setProperty ("level", s->levelDb.load());
        so->setProperty ("pre", s->preFader.load());
        sends.add (var (so.get()));
    }
    o->setProperty ("sends", sends);

    Array<var> plugins;
    for (auto& p : t.plugins)
    {
        DynamicObject::Ptr po = new DynamicObject();
        if (auto xml = p->description.createXml())
            po->setProperty ("description", xml->toString (XmlElement::TextFormat().singleLine().withoutHeader()));

        MemoryBlock state;
        if (p->instance != nullptr)
            p->instance->getStateInformation (state);
        else
            state = p->savedState;

        // The audio a plug-in plays (a Drum Sampler's pads) is kept like clips' audio: outside its
        // settings, relative to the project, so the folder can move and Lathe Cloud can share it.
        if (p->description.pluginFormatName == "Lathe")
        {
            Array<var> samples;
            for (auto& f : takeStateFiles (state))
            {
                const File file (f.path);
                String path = f.path;
                if (! asTemplate && workDir != File() && file.isAChildOf (workDir))
                    path = file.getRelativePathFrom (workDir).replaceCharacter ('\\', '/');
                DynamicObject::Ptr so = new DynamicObject();
                so->setProperty ("pad", f.key.getIntValue());
                so->setProperty ("file", path);
                samples.add (var (so.get()));
            }
            if (! samples.isEmpty())
                po->setProperty ("samples", samples);
        }

        po->setProperty ("uid", p->uid);
        po->setProperty ("state", state.toBase64Encoding());
        po->setProperty ("bypassed", p->bypassed.load());
        if (p->separate)
            po->setProperty ("separate", true);
        plugins.add (var (po.get()));
    }
    o->setProperty ("plugins", plugins);
    {
        auto eq = t.eq.toVar();
        if (t.eqPosition >= 0)   // moved in among the plug-ins; absent = after them all, as before
            if (auto* eo = eq.getDynamicObject())
                eo->setProperty ("position", t.eqPosition);
        o->setProperty ("eq", eq);
    }

    if (t.looper)
        o->setProperty ("looper", true);
    if (! t.loopSetup.isDefault())
        o->setProperty ("loopSetup", t.loopSetup.toVar());

    if (! asTemplate && t.holdsClips())
    {
        Array<var> clips;
        for (auto& c : t.clips)
            clips.add (clipToVar (c));
        o->setProperty ("clips", clips);
    }

    // Launch clips, by scene tag, only when there are any (templates keep them: they're part
    // of the song, like its tracks).
    if (t.holdsClips() && ! t.slots.empty())
    {
        Array<var> slotList;
        for (auto& s : scenes)   // in row order
            if (auto it = t.slots.find (s.uid); it != t.slots.end())
            {
                DynamicObject::Ptr so = new DynamicObject();
                so->setProperty ("scene", s.uid);
                so->setProperty ("clip", clipToVar (it->second, asTemplate));
                slotList.add (var (so.get()));
            }
        for (auto& [uid, c] : t.slots)   // (a slot whose scene is gone: kept, see loadFrom)
            if (sceneIndex (uid) < 0)
            {
                DynamicObject::Ptr so = new DynamicObject();
                so->setProperty ("scene", uid);
                so->setProperty ("clip", clipToVar (c, asTemplate));
                slotList.add (var (so.get()));
            }
        o->setProperty ("slots", slotList);
    }

    if (! t.automation.empty())
    {
        Array<var> lanes;
        for (auto& l : t.automation)
        {
            auto lv = automation::toVar (l);
            // The plug-in's name too: a Lathe from before plug-in tags (0.17.0) saves the chain
            // without them, and this finds the plug-in again (see trackFromVar).
            if (l.target.kind == AutoKind::param)
                if (auto slot = pluginFor (t, l.target))
                    if (auto* to = lv["target"].getDynamicObject())
                        to->setProperty ("pluginName", slot->getName());
            lanes.add (lv);
        }
        o->setProperty ("automation", lanes);
    }
    if (t.showAutomation)
        o->setProperty ("showAutomation", true);

    for (auto& e : t.extras)
        if (! o->hasProperty (e.name))
            o->setProperty (e.name, e.value);

    return var (o.get());
}

namespace
{
    // What this Lathe reads; anything else in a file came from a newer Lathe and is kept.
    const std::set<String>& knownTrackKeys()
    {
        static const std::set<String> keys { "id", "uid", "kind", "name", "colour", "volume", "pan", "mute", "solo", "arm",
                                             "monitor", "input", "group", "keys", "midiInput", "midiInputChannel", "midiOutput", "midiChannel",
                                             "output", "sends", "plugins", "eq", "clips", "automation", "showAutomation", "noteEditor", "slots",
                                             "looper", "loopSetup" };
        return keys;
    }
    const std::set<String>& knownProjectKeys()
    {
        static const std::set<String> keys { "format", "version", "needs", "sampleRate", "tempo", "tempoLane", "timeSignature", "loop",
                                             "insertMarker", "keys", "notes", "tracks", "groups", "returns", "master", "cues",
                                             "clickInMain", "scenes", "launchQuantize", "loops", "songMappings" };
        return keys;
    }
}

std::shared_ptr<Track> Edit::trackFromVar (const var& v, const File& baseDir, const PluginFactory& makePlugin)
{
    auto t = std::make_shared<Track>();
    t->id = (int) v["id"];
    t->uid = v["uid"].toString();
    if (t->uid.isEmpty() || t->uid.length() > 40 || ! t->uid.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_"))
        t->uid = "id-" + String (t->id);   // from before tags: the same in everyone's copy
    t->kind = trackKindFromString (v["kind"].toString());
    t->name = v["name"].toString();
    t->colour = v["colour"].isString() ? Colour::fromString (v["colour"].toString()) : nextColour();
    t->volumeDb = (float) (double) v["volume"];
    t->pan = (float) (double) v["pan"];
    t->mute = (bool) v["mute"];
    t->solo = (bool) v["solo"];
    t->arm = (bool) v["arm"];
    t->monitor = monitorFromString (v["monitor"].toString());

    if (auto in = v["input"]; in.isObject())
    {
        t->input.channel = (int) in["channel"];
        t->input.stereo = (bool) in["stereo"];
        t->input.track = in.hasProperty ("track") ? (int) in["track"] : -1;
    }

    t->groupId = v.hasProperty ("group") ? (int) v["group"] : -1;
    if (auto* list = v["keys"].getArray())
        for (auto& kv : *list)
            if (auto k = keys::fromVar (kv))
                t->keys.push_back (*k);
    keys::tidy (t->keys);

    if (v.hasProperty ("midiInput"))
    {
        t->midiInput = v["midiInput"].toString();
        t->midiOutput = v["midiOutput"].toString();
        t->midiChannel = jlimit (1, 16, (int) v["midiChannel"]);
        t->midiInputChannel = jlimit (0, 16, (int) v.getProperty ("midiInputChannel", 0));
    }
    {
        const auto view = v.getProperty ("noteEditor", {}).toString();
        t->noteView = view == "drums" ? NoteView::drums : view == "pianoRoll" ? NoteView::pianoRoll : NoteView::automatic;
    }

    if (auto out = v["output"]; out.isObject())
    {
        const auto kind = out["kind"].toString();
        t->output.kind = kind == "return" ? OutputRoute::Kind::bus
                       : kind == "hardware" ? OutputRoute::Kind::hardware : OutputRoute::Kind::master;
        t->output.busId = (int) out["return"];
        t->output.channel = (int) out["channel"];
        t->output.stereo = out.hasProperty ("stereo") ? (bool) out["stereo"] : true;
    }

    if (auto* sends = v["sends"].getArray())
    {
        for (auto& s : *sends)
        {
            auto send = std::make_shared<Send>();
            send->busId = (int) s["return"];
            send->levelDb = (float) (double) s["level"];
            send->preFader = (bool) s["pre"];
            t->sends.push_back (send);
        }
    }

    if (auto* plugins = v["plugins"].getArray())
    {
        for (auto& p : *plugins)
        {
            PluginDescription desc;
            if (auto xml = parseXML (p["description"].toString()))
                desc.loadFromXml (*xml);

            MemoryBlock state;
            state.fromBase64Encoding (p["state"].toString());
            if (auto* samples = p["samples"].getArray(); samples != nullptr && ! samples->isEmpty())
            {
                const auto base = baseDir != File() ? baseDir : workDir;
                std::vector<StateFile> files;
                for (auto& sv : *samples)
                {
                    const auto path = sv["file"].toString();
                    if (path.isEmpty())
                        continue;
                    const auto file = File::isAbsolutePath (path) ? File (path) : base.getChildFile (path);
                    files.push_back ({ String ((int) sv["pad"]), file.getFullPathName() });
                }
                putStateFiles (state, files);
            }

            if (auto slot = makePlugin (desc, state, (bool) p.getProperty ("separate", false)))
            {
                slot->bypassed = (bool) p["bypassed"];
                // Slots from before tags: by their place in the chain, the same in everyone's copy.
                const auto uid = p["uid"].toString();
                slot->uid = uid.isNotEmpty() ? uid : "p-at-" + String ((int) t->plugins.size());
                for (auto& other : t->plugins)
                    if (other->uid == slot->uid)
                        slot->uid = PluginSlot::newUid();
                t->plugins.push_back (slot);
            }
        }
    }

    t->looper = t->isAudio() && (bool) v.getProperty ("looper", false);
    t->loopSetup = LoopSetup::fromVar (v["loopSetup"]);

    t->eq.fromVar (v["eq"]);
    t->eqPosition = v["eq"].hasProperty ("position") ? jmax (-1, (int) v["eq"]["position"]) : -1;
    if (t->eqPosition >= (int) t->plugins.size())
        t->eqPosition = -1;

    if (auto* clips = v["clips"].getArray())
        for (auto& c : *clips)
            t->clips.push_back (clipFromVar (c, baseDir));
    if (t->holdsClips())
        if (auto* slotList = v["slots"].getArray())
            for (auto& sv : *slotList)
            {
                const auto uid = sv["scene"].toString();
                if (uid.isEmpty() || ! sv["clip"].isObject() || t->slots.count (uid) > 0)
                    continue;
                auto c = clipFromVar (sv["clip"], baseDir);
                if ((c.kind == ClipKind::midi) != t->isMidi())
                    continue;
                c.start = 0.0;
                t->slots[uid] = std::move (c);
            }

    if (auto* lanes = v["automation"].getArray())
        for (auto& lv : *lanes)
        {
            auto lane = automation::fromVar (lv);
            // One lane per target (a hand-edited file could repeat one): the first wins.
            if (lane.isKnown() && findLane (*t, lane.target) != nullptr)
                continue;
            // A parameter lane whose plug-in lost its tag (saved by 0.17.0, which doesn't keep
            // them): the untagged plug-in with its name, first in the chain, takes the lane's tag.
            if (lane.target.kind == AutoKind::param && pluginFor (*t, lane.target) == nullptr)
                for (auto& slot : t->plugins)
                    if (slot->uid.startsWith ("p-at-") && slot->getName() == lv["target"]["pluginName"].toString())
                    {
                        slot->uid = lane.target.plugin;
                        break;
                    }
            t->automation.push_back (std::move (lane));
        }
    t->showAutomation = (bool) v["showAutomation"];

    if (auto* o = v.getDynamicObject())
        for (auto& p : o->getProperties())
            if (knownTrackKeys().count (p.name.toString()) == 0)
                t->extras.set (p.name, p.value);

    return t;
}

var Edit::toVar (bool asTemplate) const
{
    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("format", asTemplate ? "lathe-template" : "lathe-project");
    // Lathes from before automation would drop the lanes; newer ones refuse a file that needs more.
    // A song opened from before automation, still without any, stays format 1 (see loadedFormat).
    // Format 3 only for LFO regions, so songs without them still open in 0.17-0.25; format 4 only
    // for a tempo lane.
    const bool tempoChanges = ! asTemplate && ! tempoLane.points.empty();
    const bool automated = hasAutomation() || tempoChanges;
    const int format = tempoChanges ? kTempoFormat : hasLfoRegions() ? kLfoFormat : automated ? kAutomationFormat : jlimit (1, kAutomationFormat, loadedFormat);
    o->setProperty ("version", format);
    if (automated)
        o->setProperty ("needs", format);
    o->setProperty ("sampleRate", sampleRate);
    o->setProperty ("tempo", tempo);
    if (tempoChanges)
        o->setProperty ("tempoLane", automation::toVar (tempoLane));
    o->setProperty ("timeSignature", Array<var> { timeSigNum, timeSigDen });

    DynamicObject::Ptr loop = new DynamicObject();
    loop->setProperty ("enabled", loopEnabled);
    loop->setProperty ("start", loopStart);
    loop->setProperty ("end", loopEnd);
    o->setProperty ("loop", var (loop.get()));

    if (! asTemplate)
        o->setProperty ("insertMarker", insertMarker);
    if (! asTemplate && ! keys.empty())
    {
        Array<var> list;
        for (auto& k : keys)
            list.add (keys::toVar (k));
        o->setProperty ("keys", list);
    }
    if (! asTemplate && ! localNotes.empty())
    {
        Array<var> list;
        for (auto& n : localNotes)
            list.add (n.toVar());
        o->setProperty ("notes", list);
    }

    Array<var> trackList, busList;
    for (auto& t : tracks) trackList.add (trackToVar (*t, asTemplate));
    for (auto& t : buses)  busList.add (trackToVar (*t, asTemplate));

    o->setProperty ("tracks", trackList);

    Array<var> groupList;
    for (auto& g : groups)
    {
        DynamicObject::Ptr go = new DynamicObject();
        go->setProperty ("id", g->id);
        go->setProperty ("name", g->name);
        go->setProperty ("colour", g->colour.toString());
        go->setProperty ("mute", g->mute.load());
        go->setProperty ("solo", g->solo.load());
        go->setProperty ("collapsed", g->collapsed);
        if (g->busId >= 0)
            go->setProperty ("bus", g->busId);
        groupList.add (var (go.get()));
    }
    if (! groupList.isEmpty())
        o->setProperty ("groups", groupList);
    o->setProperty ("returns", busList);
    o->setProperty ("master", trackToVar (*master, asTemplate));

    Array<var> cueList;
    for (auto& c : cues)
    {
        DynamicObject::Ptr co = new DynamicObject();
        co->setProperty ("id", c->id);
        co->setProperty ("name", c->name);
        co->setProperty ("colour", c->colour.toString());
        co->setProperty ("channel", c->channel.load());
        co->setProperty ("volume", c->volumeDb.load());
        co->setProperty ("mute", c->mute.load());
        co->setProperty ("click", c->clickDb.load());

        Array<var> levelList;
        for (auto& [id, l] : c->levels)
        {
            if (findTrack (id) == nullptr)
                continue;   // track since deleted
            DynamicObject::Ptr lo = new DynamicObject();
            lo->setProperty ("track", id);
            lo->setProperty ("level", l->levelDb.load());
            lo->setProperty ("pan", l->pan.load());
            lo->setProperty ("mute", l->mute.load());
            levelList.add (var (lo.get()));
        }
        co->setProperty ("levels", levelList);
        cueList.add (var (co.get()));
    }
    if (! cueList.isEmpty())
        o->setProperty ("cues", cueList);
    if (! clickInMain.load())
        o->setProperty ("clickInMain", false);
    // The session: written only when there is one, so other songs save as they always did.
    // No format bump: an older Lathe keeps these (unknown properties are written back) and plays
    // the arrangement, which is all it can play.
    if (hasSession())
    {
        Array<var> sceneList;
        for (auto& sc : scenes)
        {
            DynamicObject::Ptr so = new DynamicObject();
            so->setProperty ("uid", sc.uid);
            if (sc.name.isNotEmpty())
                so->setProperty ("name", sc.name);
            for (auto& e : sc.extras)
                if (! so->hasProperty (e.name))
                    so->setProperty (e.name, e.value);
            sceneList.add (var (so.get()));
        }
        o->setProperty ("scenes", sceneList);
        if (launchQuantize != LaunchQuantize::bar)
            o->setProperty ("launchQuantize", session::quantizeName (launchQuantize));
        if (loopsStartOn != LaunchQuantize::bar || loopsThenAdd)
        {
            DynamicObject::Ptr lo = new DynamicObject();
            if (loopsStartOn != LaunchQuantize::bar) lo->setProperty ("startOn", session::quantizeName (loopsStartOn));
            if (loopsThenAdd)                        lo->setProperty ("thenAdd", true);
            o->setProperty ("loops", var (lo.get()));
        }
    }
    // Song mappings (docs/controllers.md): written only when there are any. No format bump and no
    // Cloud requires: an older Lathe keeps them (unknown properties are written back), it just
    // doesn't act on them.
    if (! songMappings.empty())
    {
        Array<var> list;
        for (auto& m : songMappings)
            list.add (m.toVar());
        o->setProperty ("songMappings", list);
    }
    for (auto& e : extras)
        if (! o->hasProperty (e.name))
            o->setProperty (e.name, e.value);
    return var (o.get());
}

Result Edit::loadFrom (const var& data, const File& baseDir, const PluginFactory& makePlugin)
{
    const auto format = data["format"].toString();
    if (format != "lathe-project" && format != "lathe-template")
        return Result::fail ("This isn't a Lathe project file.");
    if ((int) data["needs"] > kFormatVersion)
        return Result::fail ("This song was made with a newer version of Lathe. Update Lathe (Lathe > Check for Updates) to open it.");

    extras.clear();
    if (auto* o = data.getDynamicObject())
        for (auto& p : o->getProperties())
            if (knownProjectKeys().count (p.name.toString()) == 0)
                extras.set (p.name, p.value);
    loadedFormat = jlimit (1, kFormatVersion, (int) data.getProperty ("version", 1));

    sampleRate = data.hasProperty ("sampleRate") ? (double) data["sampleRate"] : 48000.0;
    tempo = jlimit (kMinTempo, kMaxTempo, data.hasProperty ("tempo") ? (double) data["tempo"] : 120.0);
    tempoLane = data["tempoLane"].isObject() ? automation::tempoLaneFromVar (data["tempoLane"]) : emptyTempoLane();

    if (auto* ts = data["timeSignature"].getArray(); ts != nullptr && ts->size() == 2)
    {
        timeSigNum = jlimit (1, 32, (int) (*ts)[0]);
        timeSigDen = jlimit (1, 32, (int) (*ts)[1]);
    }

    if (auto loop = data["loop"]; loop.isObject())
    {
        loopEnabled = (bool) loop["enabled"];
        loopStart = (double) loop["start"];
        loopEnd = jmax (loopStart + 1.0, (double) loop["end"]);
    }

    insertMarker = (double) data["insertMarker"];

    keys.clear();
    if (auto* list = data["keys"].getArray())
        for (auto& v : *list)
            if (auto k = keys::fromVar (v))
                keys.push_back (*k);
    keys::tidy (keys);

    tracks.clear();
    buses.clear();
    groups.clear();

    if (auto* list = data["groups"].getArray())
    {
        for (auto& v : *list)
        {
            auto g = std::make_shared<TrackGroup>();
            g->id = (int) v["id"];
            g->name = v["name"].toString();
            g->colour = Colour::fromString (v["colour"].toString());
            g->mute = (bool) v["mute"];
            g->solo = (bool) v["solo"];
            g->collapsed = (bool) v["collapsed"];
            g->busId = v.hasProperty ("bus") ? (int) v["bus"] : -1;
            groups.push_back (g);
        }
    }

    if (auto* list = data["tracks"].getArray())
        for (auto& v : *list)
            tracks.push_back (trackFromVar (v, baseDir, makePlugin));

    if (auto* list = data["returns"].getArray())
        for (auto& v : *list)
            buses.push_back (trackFromVar (v, baseDir, makePlugin));

    if (auto m = data["master"]; m.isObject())
    {
        master = trackFromVar (m, baseDir, makePlugin);
        master->kind = TrackKind::master;
        if (master->output.kind != OutputRoute::Kind::hardware)
            master->output = { OutputRoute::Kind::hardware, -1, 0, true };
    }

    scenes.clear();
    if (auto* list = data["scenes"].getArray())
        for (auto& sv : *list)
        {
            Scene sc;
            sc.uid = sv["uid"].toString();
            if (sc.uid.isEmpty() || sceneIndex (sc.uid) >= 0 || (int) scenes.size() >= kMaxScenes)
                continue;
            sc.name = sv["name"].toString();
            if (auto* so = sv.getDynamicObject())
                for (auto& p : so->getProperties())
                    if (p.name.toString() != "uid" && p.name.toString() != "name")
                        sc.extras.set (p.name, p.value);
            scenes.push_back (sc);
        }
    launchQuantize = LaunchQuantize::bar;
    loopsStartOn = LaunchQuantize::bar;
    if (auto q = session::parseQuantize (data["loops"].getProperty ("startOn", "1 bar").toString()); q && *q != LaunchQuantize::song)
        loopsStartOn = *q;
    loopsThenAdd = (bool) data["loops"].getProperty ("thenAdd", false);
    if (auto q = session::parseQuantize (data.getProperty ("launchQuantize", "1 bar").toString()); q && *q != LaunchQuantize::song)
        launchQuantize = *q;

    songMappings.clear();
    if (auto* list = data["songMappings"].getArray())
        for (auto& mv : *list)
        {
            SongMapping m;
            String why;
            if (SongMapping::fromVar (mv, m, why))   // one this Lathe can't read is left out
                setSongMapping (m);
        }

    cues.clear();
    clickInMain = data.hasProperty ("clickInMain") ? (bool) data["clickInMain"] : true;
    const var cueData = data["cues"];
    if (auto* list = cueData.getArray())
    {
        for (auto& v : *list)
        {
            auto c = std::make_shared<CueMix>();
            c->id = (int) v["id"];
            c->name = v["name"].toString();
            c->colour = v["colour"].isString() ? Colour::fromString (v["colour"].toString()) : Colour (0xff5fb3a8);
            c->channel = jmax (0, (int) v["channel"]);
            c->volumeDb = (float) (double) v["volume"];
            c->mute = (bool) v["mute"];
            c->clickDb = v.hasProperty ("click") ? (float) (double) v["click"] : 0.0f;

            const var levelData = v["levels"];
            if (auto* levels = levelData.getArray())
            {
                for (auto& lv : *levels)
                {
                    auto l = std::make_shared<CueLevel>();
                    l->levelDb = (float) (double) lv["level"];
                    l->pan = jlimit (-1.0f, 1.0f, (float) (double) lv["pan"]);
                    l->mute = (bool) lv["mute"];
                    c->levels[(int) lv["track"]] = l;
                }
            }
            cues.push_back (c);
        }
    }

    localNotes.clear();
    if (auto* list = data["notes"].getArray())
        for (auto& n : *list)
            localNotes.push_back (SongNote::fromVar (n));

    // Keep new ids clear of everything loaded.
    // Tracks pointing at a group that isn't there are ungrouped; empty groups go.
    for (auto& t : tracks)
        if (t->groupId >= 0 && findGroup (t->groupId) == nullptr)
            t->groupId = -1;
    removeEmptyGroups();
    for (auto& g : groups)
        if (g->busId >= 0 && findGroupBus (g->id) == nullptr)
            g->busId = -1;

    // A launch clip whose scene isn't in the list (a merge, a hand-edited file): its scene comes
    // back at the end rather than the clip being lost.
    for (auto& t : tracks)
        for (auto& [uid, c] : t->slots)
            if (sceneIndex (uid) < 0)
                scenes.push_back ({ uid, {}, {} });

    int maxId = master->id;
    for (auto& g : groups)
        maxId = jmax (maxId, g->id);
    for (auto& c : cues)
        maxId = jmax (maxId, c->id);
    for (auto* list : { &tracks, &buses })
        for (auto& t : *list)
        {
            maxId = jmax (maxId, t->id);
            for (auto& c : t->clips)
                maxId = jmax (maxId, c.id);
        }
    lastId = maxId;
    // Launch clips' ids: an older Lathe (which keeps the slots but doesn't know them) can have
    // given one's id to a new clip, so any repeat gets a new one.
    {
        std::set<int> used;
        for (auto& t : tracks)
            for (auto& c : t->clips)
                used.insert (c.id);
        for (auto& t : tracks)
            for (auto& [uid, c] : t->slots)
                if (c.id <= 0 || ! used.insert (c.id).second)
                    c.id = -1;
                else
                    lastId = jmax (lastId, c.id);
        for (auto& t : tracks)
            for (auto& [uid, c] : t->slots)
                if (c.id < 0)
                    c.id = newId();
    }

    // Tags are unique in a song (a track brought in twice, or a hand-edited file, could repeat one).
    {
        std::set<String> uids;
        for (auto* list : { &tracks, &buses })
            for (auto& t : *list)
                if (! uids.insert (t->uid).second)
                    t->uid = newTrackUid();
        if (master != nullptr && ! uids.insert (master->uid).second)
            master->uid = newTrackUid();
    }
    colourIndex = (int) (tracks.size() + buses.size());

    clearUndo();
    dirty = false;
    return Result::ok();
}

//==============================================================================
// Automation
AutoLane* Edit::findLane (Track& t, const AutoTarget& target)
{
    for (auto& l : t.automation)
        if (l.isKnown() && l.target == target)
            return &l;
    return nullptr;
}

const AutoLane* Edit::findLane (const Track& t, const AutoTarget& target)
{
    return findLane (const_cast<Track&> (t), target);
}

AutoLane& Edit::laneFor (Track& t, const AutoTarget& target)
{
    if (auto* l = findLane (t, target))
    {
        if (l->points.empty())
            l->points.push_back ({ 0.0, controlValue (t, target), AutoShape::linear, 0.0f });
        return *l;
    }
    AutoLane lane;
    lane.target = target;
    if (auto* p = parameterFor (t, target))
        lane.target = parameterTarget (*pluginFor (t, target), *p);   // its name and steps
    lane.points.push_back ({ 0.0, controlValue (t, target), AutoShape::linear, 0.0f });
    automation::sort (lane);
    t.automation.push_back (std::move (lane));
    return t.automation.back();
}

void Edit::removeLane (Track& t, const AutoTarget& target)
{
    t.automation.erase (std::remove_if (t.automation.begin(), t.automation.end(),
                                        [&] (const AutoLane& l) { return l.isKnown() && l.target == target; }),
                        t.automation.end());
    reenableAutomation (&t, &target);
}

std::shared_ptr<Send> Edit::sendFor (const Track& t, const AutoTarget& target) const
{
    if (target.kind != AutoKind::send)
        return nullptr;
    auto bus = findTrackByUid (target.bus);
    if (bus == nullptr || ! bus->isBus())
        return nullptr;
    for (auto& s : t.sends)
        if (s->busId == bus->id)
            return s;
    return nullptr;
}

float Edit::controlValue (const Track& t, const AutoTarget& target) const
{
    switch (target.kind)
    {
        case AutoKind::volume: return t.volumeDb.load();
        case AutoKind::pan:    return t.pan.load();
        case AutoKind::mute:   return t.mute.load() ? 1.0f : 0.0f;
        case AutoKind::send:
            if (auto s = sendFor (t, target))
                return s->levelDb.load();
            return kSilenceDb;
        case AutoKind::param:
            if (auto* p = parameterFor (t, target))
                return automation::clampValue (target, p->getValue());
            return 0.0f;
        default: return 0.0f;
    }
}

std::shared_ptr<PluginSlot> Edit::pluginFor (const Track& t, const AutoTarget& target)
{
    if (target.kind != AutoKind::param)
        return nullptr;
    for (auto& p : t.plugins)
        if (p->uid == target.plugin)
            return p;
    return nullptr;
}

String Edit::parameterId (const AudioProcessorParameter& p)
{
    if (auto* w = dynamic_cast<const AudioProcessorParameterWithID*> (&p))
        return w->paramID;
    if (auto* h = dynamic_cast<const HostedAudioProcessorParameter*> (&p))
        return h->getParameterID();
    return String (p.getParameterIndex());
}

AudioProcessorParameter* Edit::parameterFor (const Track& t, const AutoTarget& target)
{
    auto slot = pluginFor (t, target);
    if (slot == nullptr || slot->instance == nullptr)
        return nullptr;
    for (auto* p : slot->instance->getParameters())
        if (parameterId (*p) == target.param)
            return p;
    return nullptr;
}

AutoTarget Edit::parameterTarget (const PluginSlot& slot, const AudioProcessorParameter& p)
{
    int steps = 0;
    if (p.isBoolean())
        steps = 2;
    else if (p.isDiscrete())
    {
        const int n = p.getNumSteps();
        steps = n >= 2 && n <= 1024 ? n : 0;
    }
    return AutoTarget::parameter (slot.uid, parameterId (p), p.getName (64).trim(), steps);
}

std::vector<AudioProcessorParameter*> Edit::automatableParameters (const PluginSlot& slot)
{
    std::vector<AudioProcessorParameter*> out;
    if (slot.instance == nullptr)
        return out;
    for (auto* p : slot.instance->getParameters())
        if (p->isAutomatable() && ! p->isMetaParameter() && ! p->getName (64).startsWith ("MIDI CC "))
            out.push_back (p);
    return out;
}

void Edit::removePluginLanes (Track& t, const PluginSlot& slot)
{
    for (auto& [id, flag] : slot.paramOverrides)
        if (flag != nullptr)
            flag->store (false);
    const auto before = t.automation.size();
    t.automation.erase (std::remove_if (t.automation.begin(), t.automation.end(),
                                        [&] (const AutoLane& l) { return l.target.kind == AutoKind::param && l.target.plugin == slot.uid; }),
                        t.automation.end());
    if (t.automation.size() != before)
    {
        bool any = false;
        for (auto& l : t.automation)
            any = any || l.shown;
        if (! any)
            t.showAutomation = false;
        needsAutomationUpdate = true;
    }
}

String Edit::laneName (const Track& t, const AutoTarget& target) const
{
    if (target.kind != AutoKind::param)
        return laneName (target);
    auto slot = pluginFor (t, target);
    String param = target.name;
    if (auto* p = parameterFor (t, target))
        param = p->getName (64).trim();
    if (param.isEmpty())
        param = "Parameter " + target.param;
    return (slot != nullptr ? slot->getName() : String ("Removed plug-in")) + String::fromUTF8 (" \xe2\x80\xba ") + param;   // ›
}

String Edit::formatLaneValue (const Track& t, const AutoTarget& target, float value) const
{
    if (target.kind != AutoKind::param)
        return automation::formatValue (target.kind, value);
    if (auto* p = parameterFor (t, target))
    {
        auto text = p->getText (automation::clampValue (target, value), 64).trim();
        if (const auto unit = p->getLabel().trim(); unit.isNotEmpty() && text.isNotEmpty() && ! text.endsWithIgnoreCase (unit))
            text << " " << unit;
        if (text.isNotEmpty())
            return text;
    }
    return automation::formatValue (target.kind, value);
}

String Edit::laneName (const AutoTarget& target) const
{
    if (target.kind == AutoKind::send)
    {
        auto bus = findTrackByUid (target.bus);
        return bus != nullptr ? "Send to " + bus->name : String ("Send to a deleted return");
    }
    if (target.kind == AutoKind::unknown)
        return "Needs a newer Lathe";
    if (target.kind == AutoKind::param)
        return target.name.isNotEmpty() ? target.name : String ("A plug-in parameter");
    return automation::kindName (target.kind);
}

bool Edit::isOverridden (const Track& t, const AutoTarget& target) const
{
    const auto* lane = findLane (t, target);
    if (lane == nullptr || ! lane->isActive())
        return false;
    switch (target.kind)
    {
        case AutoKind::volume: return t.volumeOverridden.load();
        case AutoKind::pan:    return t.panOverridden.load();
        case AutoKind::mute:   return t.muteOverridden.load();
        case AutoKind::send:
            if (auto s = sendFor (t, target))
                return s->overridden.load();
            return false;
        case AutoKind::param:
            if (auto slot = pluginFor (t, target))
                if (auto it = slot->paramOverrides.find (target.param); it != slot->paramOverrides.end() && it->second != nullptr)
                    return it->second->load();
            return false;
        default: return false;
    }
}

bool Edit::isAutomated (const Track& t, const AutoTarget& target) const
{
    const auto* lane = findLane (t, target);
    if (lane == nullptr || ! lane->isActive())
        return false;
    if (target.kind == AutoKind::send && sendFor (t, target) == nullptr)
        return false;
    if (target.kind == AutoKind::param && parameterFor (t, target) == nullptr)
        return false;
    return ! isOverridden (t, target);
}

bool Edit::overrideAutomation (Track& t, const AutoTarget& target)
{
    if (! isAutomated (t, target))
        return false;
    switch (target.kind)
    {
        case AutoKind::volume: t.volumeOverridden = true; break;
        case AutoKind::pan:  t.panOverridden = true; break;
        case AutoKind::mute: t.muteOverridden = true; break;
        case AutoKind::send:
            if (auto s = sendFor (t, target))
                s->overridden = true;
            break;
        case AutoKind::param:
            if (auto slot = pluginFor (t, target))
                slot->overrideFlag (target.param)->store (true);
            break;
        default: return false;
    }
    sendChangeMessage();
    return true;
}

void Edit::reenableAutomation (Track* track, const AutoTarget* target)
{
    auto one = [&] (Track& t)
    {
        auto clear = [&] (AutoKind k) { return target == nullptr || target->kind == k; };
        if (clear (AutoKind::volume)) t.volumeOverridden = false;
        if (clear (AutoKind::pan))    t.panOverridden = false;
        if (clear (AutoKind::mute))   t.muteOverridden = false;
        if (target == nullptr)
            for (auto& s : t.sends)
                s->overridden = false;
        else if (target->kind == AutoKind::send)
            if (auto s = sendFor (t, *target))
                s->overridden = false;
        if (target == nullptr)
        {
            for (auto& p : t.plugins)
                for (auto& [id, flag] : p->paramOverrides)
                    if (flag != nullptr)
                        flag->store (false);
        }
        else if (target->kind == AutoKind::param)
            if (auto slot = pluginFor (t, *target))
                if (auto it = slot->paramOverrides.find (target->param); it != slot->paramOverrides.end() && it->second != nullptr)
                    it->second->store (false);
    };
    if (track != nullptr)
        one (*track);
    else
        for (auto& t : allTracks())
            one (*t);
    sendChangeMessage();
}

std::vector<Edit::OverriddenLane> Edit::overriddenLanes() const
{
    std::vector<OverriddenLane> out;
    for (auto& t : allTracks())
        for (auto& l : t->automation)
            if (l.isKnown() && isOverridden (*t, l.target))
                out.push_back ({ t, l.target });
    return out;
}

String Edit::describeOverridden() const
{
    const auto list = overriddenLanes();
    if (list.empty())
        return {};
    std::set<Track*> tracksTouched;
    for (auto& o : list)
        tracksTouched.insert (o.track.get());
    if (list.size() > 3)
        return String ((int) list.size()) + " lanes on " + String ((int) tracksTouched.size())
               + (tracksTouched.size() == 1 ? " track" : " tracks");
    StringArray parts;
    for (auto& o : list)
        parts.add (o.track->name + " " + (o.target.kind == AutoKind::param ? laneName (*o.track, o.target)
                                                                            : laneName (o.target).toLowerCase()));
    return parts.joinIntoString (", ");
}

bool Edit::hasAutomation() const
{
    for (auto& t : allTracks())
        for (auto& l : t->automation)
            if (! l.isKnown() || l.hasContent())
                return true;
    return false;
}

bool Edit::hasLfoRegions() const
{
    for (auto& t : allTracks())
        for (auto& l : t->automation)
            if (l.isKnown() && ! l.lfos.empty())
                return true;
    return false;
}

std::vector<std::shared_ptr<Track>> Edit::allTracks() const
{
    std::vector<std::shared_ptr<Track>> out (tracks.begin(), tracks.end());
    out.insert (out.end(), buses.begin(), buses.end());
    if (master != nullptr)
        out.push_back (master);
    return out;
}

std::vector<File> Edit::audioFilesUsed() const
{
    std::vector<File> out;
    for (auto& t : allTracks())
    {
        for (auto& c : t->clips)
            if (c.kind == ClipKind::audio)
                out.push_back (c.file);
        for (auto& [uid, c] : t->slots)
            if (c.kind == ClipKind::audio)
                out.push_back (c.file);
        auto layers = [&out] (const Clip& c)
        {
            for (auto& l : c.layers)
                out.push_back (l.file);
        };
        for (auto& c : t->clips) layers (c);
        for (auto& [uid, c] : t->slots) layers (c);
        for (auto& p : t->plugins)
            if (auto* u = dynamic_cast<UsesAudioFiles*> (p->instance.get()))
                for (auto& f : u->audioFiles())
                    out.push_back (f);
    }
    return out;
}

void Edit::relinkAudioFiles (const std::map<String, File>& moved)
{
    if (moved.empty())
        return;
    const bool hadHistory = committed != nullptr;
    if (hadHistory)
        commitUndoStep();   // an edit still settling is a step of its own; the move isn't one

    auto relink = [&moved] (Clip& c)
    {
        if (c.kind == ClipKind::audio)
            if (auto it = moved.find (c.file.getFullPathName()); it != moved.end())
                c.file = it->second;
        for (auto& l : c.layers)
            if (auto it = moved.find (l.file.getFullPathName()); it != moved.end())
                l.file = it->second;
    };
    for (auto& t : allTracks())
    {
        for (auto& c : t->clips)
            relink (c);
        for (auto& [uid, c] : t->slots)
            relink (c);
        for (auto& p : t->plugins)
            if (auto* u = dynamic_cast<UsesAudioFiles*> (p->instance.get()))
                u->relinkAudioFiles (moved);
    }

    // The history: clips and samplers' settings as they were at each step.
    auto relinked = [&] (const std::shared_ptr<const EditSnapshot>& snapshot) -> std::shared_ptr<const EditSnapshot>
    {
        auto s = std::make_shared<EditSnapshot> (*snapshot);
        auto fix = [&] (TrackState& t)
        {
            for (auto& c : t.clips)
                relink (c);
            for (auto& [uid, c] : t.slots)
                relink (c);
            for (auto& settings : t.settings)
            {
                if (settings.isEmpty())
                    continue;
                auto state = settings;
                auto files = takeStateFiles (state);
                bool any = false;
                for (auto& f : files)
                    if (auto it = moved.find (f.path); it != moved.end())
                    {
                        f.path = it->second.getFullPathName();
                        any = true;
                    }
                if (any)
                {
                    putStateFiles (state, files);
                    settings = state;
                }
            }
        };
        for (auto& t : s->tracks) fix (t);
        for (auto& t : s->buses)  fix (t);
        fix (s->master);
        return s;
    };
    for (auto* stack : { &undoStack, &redoStack })
        for (auto& s : *stack)
            s = relinked (s);
    if (hadHistory)
        committed = capture();
}

} // namespace lathe
