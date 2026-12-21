#include "Edit.h"

// The Session view's model (docs/session.md): scenes, slots, and the words for launch settings.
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
    if (hasSessionClips() || launchQuantize != LaunchQuantize::bar)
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
    if (c == nullptr || ! setSlotClip (t, row, *c))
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
    c.start = jmax (0.0, beat);
    clearRange (t, c.start, c.end());
    t.clips.push_back (c);
    return c.id;
}
} // namespace lathe
