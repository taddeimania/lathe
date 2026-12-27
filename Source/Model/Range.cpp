#include "Edit.h"

// Range selection (docs/arranging.md, "Selecting a range"): a stretch of bars on some tracks,
// copied, cut, deleted and pasted with its clips (cut at the edges) and its automation (points
// and LFO regions). The arrangement's range, the assistant's range tool and the tests all come
// through here. Bouncing a range to a sampler is in Engine/Bounce.cpp.

namespace lathe
{
int Edit::RangeBlock::numClips() const
{
    int n = 0;
    for (auto& p : parts)
        n += (int) p.clips.size();
    return n;
}

int Edit::RangeBlock::numLanes() const
{
    int n = 0;
    for (auto& p : parts)
        n += (int) p.lanes.size();
    return n;
}

std::vector<std::shared_ptr<Track>> Edit::rangeTracks (const TimeRange& r) const
{
    std::vector<std::shared_ptr<Track>> out;
    for (auto& t : tracks)
        if (t->holdsClips() && r.trackIds.count (t->id) > 0)
            out.push_back (t);
    return out;
}

static int trackIndexIn (const std::vector<std::shared_ptr<Track>>& list, int id)
{
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i]->id == id)
            return (int) i;
    return -1;
}

Edit::RangeBlock Edit::copyRange (const TimeRange& r)
{
    RangeBlock block;
    const auto chosen = rangeTracks (r);
    if (chosen.empty() || r.to <= r.from)
        return block;
    block.length = r.length();
    const int top = trackIndexIn (tracks, chosen.front()->id);

    for (auto& t : chosen)
    {
        RangePart part;
        part.trackOffset = trackIndexIn (tracks, t->id) - top;
        part.kind = t->kind;
        part.trackName = t->name;

        std::vector<const Clip*> inOrder;
        for (auto& c : t->clips)
            inOrder.push_back (&c);
        std::stable_sort (inOrder.begin(), inOrder.end(), [] (const Clip* a, const Clip* b) { return a->start < b->start; });
        for (auto* c : inOrder)
            if (auto piece = clipPart (*c, r.from, r.to))
            {
                liftClip (*piece);
                piece->start -= r.from;
                part.clips.push_back (std::move (*piece));
            }

        for (auto& lane : t->automation)
        {
            if (! lane.isKnown() || ! lane.hasContent())
                continue;
            AutoLane copy;
            copy.target = lane.target;
            copy.on = lane.on;
            copy.points = automation::pointsOver (lane, r.from, r.to);
            copy.lfos = automation::lfosOver (lane, r.from, r.to, beatsPerBar(), tempoMap());
            if (! copy.hasContent())
                continue;
            String pluginId;
            if (lane.target.kind == AutoKind::param)
                if (auto slot = pluginFor (*t, lane.target))
                    pluginId = slot->description.createIdentifierString();
            part.lanes.push_back (std::move (copy));
            part.lanePlugins.push_back (pluginId);
        }
        block.parts.push_back (std::move (part));
    }
    return block;
}

bool Edit::deleteRange (const TimeRange& r)
{
    bool changedAny = false;
    if (r.to <= r.from)
        return false;
    for (auto& t : rangeTracks (r))
    {
        for (auto& c : t->clips)
            if (c.end() > r.from + 1.0e-9 && c.start < r.to - 1.0e-9)
            {
                changedAny = true;
                break;
            }
        clearRange (*t, r.from, r.to);

        for (auto& lane : t->automation)
        {
            if (! lane.isKnown())
                continue;
            // Only lanes with points in there: clearing elsewhere would just add points.
            bool inside = false;
            for (auto& p : lane.points)
                inside = inside || (p.beat >= r.from && p.beat < r.to);
            if (inside)
            {
                automation::clearRange (lane, r.from, r.to);
                changedAny = true;
            }
            if (automation::cutLfos (lane, r.from, r.to, beatsPerBar(), tempoMap()))
                changedAny = true;
        }
    }
    if (changedAny)
        needsAutomationUpdate = true;
    return changedAny;
}

/** Where a copied lane goes on a track: the same target if the track has that control, a
    parameter of the same plug-in found by its identifier, or nothing. */
static std::optional<AutoTarget> laneTargetOn (const Edit& edit, const Track& t, const AutoLane& lane, const String& pluginId)
{
    const auto& target = lane.target;
    switch (target.kind)
    {
        case AutoKind::volume:
        case AutoKind::pan:
        case AutoKind::mute:
            return target;
        case AutoKind::send:
            if (edit.sendFor (t, target) != nullptr)
                return target;
            return std::nullopt;
        case AutoKind::param:
        {
            if (auto slot = Edit::pluginFor (t, target))
                if (pluginId.isEmpty() || slot->description.createIdentifierString() == pluginId)
                    return target;
            if (pluginId.isEmpty())
                return std::nullopt;
            std::shared_ptr<PluginSlot> found;
            for (auto& p : t.plugins)
                if (p->description.createIdentifierString() == pluginId)
                {
                    if (found != nullptr)
                        return std::nullopt;   // two of them: which one is meant isn't clear
                    found = p;
                }
            if (found == nullptr)
                return std::nullopt;
            auto moved = target;
            moved.plugin = found->uid;
            if (found->instance != nullptr && Edit::parameterFor (t, moved) == nullptr)
                return std::nullopt;
            return moved;
        }
        case AutoKind::tempo:   // the song's, never a track's
        case AutoKind::unknown:
            break;
    }
    return std::nullopt;
}

Edit::PasteResult Edit::pasteRange (const RangeBlock& block, int topTrack, double beat)
{
    PasteResult result;
    beat = jmax (0.0, beat);
    result.from = beat;
    result.to = beat + block.length;
    if (block.empty() || block.length <= 0.0)
        return result;

    for (auto& part : block.parts)
    {
        const int index = topTrack + part.trackOffset;
        if (index < 0 || index >= (int) tracks.size() || tracks[(size_t) index]->kind != part.kind)
        {
            ++result.skippedParts;
            continue;
        }
        auto& t = *tracks[(size_t) index];
        result.trackIds.insert (t.id);

        clearRange (t, beat, beat + block.length);
        for (auto c : part.clips)
        {
            c.id = newId();
            placeClip (c, c.start + beat);
            t.clips.push_back (c);
            result.clips.insert ({ t.id, c.id });
        }
        std::stable_sort (t.clips.begin(), t.clips.end(), [] (const Clip& a, const Clip& b) { return a.start < b.start; });

        for (size_t i = 0; i < part.lanes.size(); ++i)
        {
            const auto& src = part.lanes[i];
            const auto pluginId = i < part.lanePlugins.size() ? part.lanePlugins[i] : String();
            const auto target = laneTargetOn (*this, t, src, pluginId);
            if (! target)
            {
                result.skippedLanes.add (t.name + ": " + laneName (t, src.target));
                continue;
            }
            auto& lane = laneFor (t, *target);
            if (! src.points.empty())
            {
                const double end = beat + block.length;
                const float after = lane.valueAt (end);   // what plays from the end of the span on
                auto shifted = src.points;
                for (auto& p : shifted)
                {
                    p.beat += beat;
                    p.value = automation::clampValue (lane.target, p.value);
                }
                automation::replaceRange (lane, shifted, beat, end);
                // The block ends with a point at its end, which would carry on: the lane goes back
                // to what it played there before.
                if (! exactlyEqual (lane.valueAt (end + 1.0e-9), after))
                    automation::addPoint (lane, { end, after, AutoShape::linear, 0.0f });
            }
            automation::cutLfos (lane, beat, beat + block.length, beatsPerBar(), tempoMap());
            for (auto r : src.lfos)
            {
                r.start += beat;
                r.end += beat;
                lane.lfos.push_back (r);
            }
            automation::sortLfos (lane);
            ++result.lanes;
        }
    }
    if (result.lanes > 0)
        needsAutomationUpdate = true;
    return result;
}
} // namespace lathe
