#include "AssistantTools.h"
#include "AssistantShared.h"
#include "../Engine/Bounce.h"
#include "../Devices/Sampler.h"
#include "../Devices/KeysSampler.h"

// The `range` tool (docs/arranging.md, "Selecting a range"): 1:1 with range selection in the
// arrangement. It reads and shows the selected range, and copies, cuts, deletes, pastes and
// bounces a range (onto a Drum Sampler pad or into a Keys Sampler), each change one undo step.

namespace lathe::assistant
{
namespace
{
var obj()   { return var (new DynamicObject()); }
void set (var& o, const char* key, const var& value)   { o.getDynamicObject()->setProperty (key, value); }
String q (const String& s)   { return "\"" + s + "\""; }
String num (double x)   { return String (x, 3).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); }
}

Edit::TimeRange Tools::currentRange() const
{
    return rangeHooks.selected ? rangeHooks.selected() : ownRange;
}

void Tools::showRange (const Edit::TimeRange& r)
{
    ownRange = r;
    if (rangeHooks.select)
        rangeHooks.select (r);
}

Edit::RangeBlock& Tools::rangeClipboard()
{
    return rangeHooks.clipboard != nullptr ? *rangeHooks.clipboard : ownClipboard;
}

Edit::TimeRange Tools::rangeFrom (const var& args, String& error) const
{
    auto r = currentRange();
    const bool given = args.hasProperty ("tracks") || args.hasProperty ("from_bar") || args.hasProperty ("to_bar");
    if (! given)
    {
        if (r.isEmpty())
            error = "No range is selected in Lathe. Give tracks, from_bar and to_bar.";
        return r;
    }

    if (args.hasProperty ("tracks"))
    {
        r.trackIds.clear();
        Array<var> keys;
        if (auto* list = args["tracks"].getArray())
            keys = *list;
        else
            keys.add (args["tracks"]);
        for (auto& key : keys)
        {
            if (key.toString().trim().equalsIgnoreCase ("all"))
            {
                for (auto& t : edit.tracks)
                    if (t->holdsClips())
                        r.trackIds.insert (t->id);
                continue;
            }
            auto t = findTrack (key);
            if (t == nullptr)
            {
                error = "No track called " + q (key.toString()) + ". describe_session lists them.";
                return {};
            }
            if (! t->holdsClips())
            {
                error = q (t->name) + " is a return or the master: a range is on audio and MIDI tracks.";
                return {};
            }
            r.trackIds.insert (t->id);
        }
    }
    if (args.hasProperty ("from_bar"))
        r.from = toBeats ((double) args["from_bar"]);
    if (args.hasProperty ("to_bar"))
        r.to = toBeats ((double) args["to_bar"]);
    if (r.trackIds.empty())
        error = "Say which tracks (\"tracks\": names or ids, or [\"all\"]).";
    else if (! args.hasProperty ("from_bar") && ! args.hasProperty ("to_bar") && r.to <= r.from)
        error = "Say which bars (from_bar and to_bar).";
    else if (r.from < 0.0)
        error = "from_bar is 1 or later.";
    else if (r.to <= r.from + 1.0e-9)
        error = "to_bar has to be after from_bar (from_bar 5, to_bar 7 is two bars).";
    return error.isEmpty() ? r : Edit::TimeRange();
}

var Tools::describeRange (const Edit::TimeRange& r) const
{
    var o = obj();
    if (r.isEmpty())
    {
        set (o, "selected", false);
        return o;
    }
    set (o, "from_bar", toBar (r.from));
    set (o, "to_bar", toBar (r.to));
    set (o, "bars", num (r.length() / edit.beatsPerBar()));
    set (o, "seconds", num (edit.tempoMap().secondsBetween (r.from, r.to)));
    Array<var> list;
    for (auto& t : edit.rangeTracks (r))
    {
        var to = obj();
        set (to, "track", t->name);
        set (to, "kind", t->isMidi() ? "midi" : "audio");
        Array<var> clips;
        for (auto& c : t->clips)
        {
            if (c.end() <= r.from + 1.0e-9 || c.start >= r.to - 1.0e-9)
                continue;
            var co = obj();
            set (co, "id", c.id);
            set (co, "name", c.name);
            const bool whole = c.start >= r.from - 1.0e-9 && c.end() <= r.to + 1.0e-9;
            set (co, "in_range", whole ? "whole" : "part (split at the range's edge by cut or delete)");
            clips.add (co);
        }
        set (to, "clips", clips);
        StringArray lanes;
        for (auto& l : t->automation)
        {
            if (! l.isKnown() || ! l.hasContent())
                continue;
            bool any = false;
            for (auto& p : l.points)
                any = any || (p.beat >= r.from && p.beat <= r.to);
            for (auto& f : l.lfos)
                any = any || (f.end > r.from && f.start < r.to);
            if (any)
                lanes.add (edit.laneName (*t, l.target));
        }
        if (! lanes.isEmpty())
            set (to, "automation", lanes.joinIntoString (", "));
        list.add (to);
    }
    set (o, "tracks", list);
    return o;
}

var Tools::describeClipboard() const
{
    const auto& b = const_cast<Tools*> (this)->rangeClipboard();
    var o = obj();
    if (b.empty())
    {
        set (o, "empty", true);
        return o;
    }
    set (o, "bars", num (b.length / edit.beatsPerBar()));
    Array<var> parts;
    for (auto& p : b.parts)
    {
        var po = obj();
        set (po, "from_track", p.trackName);
        set (po, "tracks_below_first", p.trackOffset);
        set (po, "kind", p.kind == TrackKind::midi ? "midi" : "audio");
        set (po, "clips", (int) p.clips.size());
        set (po, "automation_lanes", (int) p.lanes.size());
        parts.add (po);
    }
    set (o, "tracks", parts);
    return o;
}

var Tools::rangeTool (const var& args, String& status)
{
    const auto action = args.getProperty ("action", "get").toString().trim().toLowerCase();

    if (action == "get")
    {
        var o = obj();
        set (o, "selected_range", describeRange (currentRange()));
        set (o, "clipboard", describeClipboard());
        return toolText (JSON::toString (o, true, 4));
    }

    if (action == "clear")
    {
        showRange ({});
        status = "AI assistant: deselected the range";
        return toolText ("The range is deselected.");
    }

    if (! StringArray { "select", "copy", "cut", "delete", "paste", "bounce" }.contains (action))
        return toolText ("\"action\" is one of get, select, clear, copy, cut, delete, paste or bounce.", true);

    const auto rangeWords = [this] (const Edit::TimeRange& r)
    {
        StringArray names;
        for (auto& t : edit.rangeTracks (r))
            names.add (q (t->name));
        return bounce::barsText (edit, r.from, r.to) + " on " + names.joinIntoString (", ");
    };

    if (action == "paste")
    {
        auto& clip = rangeClipboard();
        if (clip.empty())
            return toolText ("The range clipboard is empty. Copy or cut a range first.", true);
        const auto sel = currentRange();
        double at = ! sel.isEmpty() ? sel.from : edit.insertMarker;
        if (args.hasProperty ("at_bar"))
            at = toBeats ((double) args["at_bar"]);
        if (at < 0.0)
            return toolText ("at_bar is 1 or later.", true);
        std::shared_ptr<Track> top;
        if (args.hasProperty ("track"))
        {
            top = findTrack (args["track"]);
            if (top == nullptr || ! top->holdsClips())
                return toolText ("No audio or MIDI track called " + q (args["track"].toString()) + ". describe_session lists them.", true);
        }
        else if (auto list = edit.rangeTracks (sel); ! list.empty())
            top = list.front();
        if (top == nullptr)
            return toolText ("Say which track to paste on (\"track\"): no range is selected in Lathe.", true);
        int topIndex = 0;
        for (size_t i = 0; i < edit.tracks.size(); ++i)
            if (edit.tracks[i] == top)
                topIndex = (int) i;

        edit.commitUndoStep();
        const auto result = edit.pasteRange (clip, topIndex, at);
        if (result.trackIds.empty())
        {
            edit.discardUncommitted();
            return toolText ("Nothing was pasted: the clipboard's tracks are " + String (clip.parts.front().kind == TrackKind::midi ? "MIDI" : "audio")
                             + " and there's no track of that kind there. Paste on a track of the same kind.", true);
        }
        Edit::TimeRange pasted { result.from, result.to, result.trackIds };
        const auto words = rangeWords (pasted);
        edit.labelNextStep ("Pasted " + words, true);
        // As the person's paste does: the start marker goes past it (pasting again lines up after
        // it) and the range is deselected.
        edit.insertMarker = result.to;
        if (! engine.isPlaying())
            engine.seekTo (edit.insertMarker);
        edit.changed();
        edit.commitUndoStep();
        showRange ({});
        status = "AI assistant: pasted " + words;
        String text = "Pasted " + String ((int) result.clips.size()) + " clip(s) and " + String (result.lanes)
                      + " automation lane(s) over " + words + ", replacing what was there. The start marker is now at bar "
                      + barText (result.to) + ", so pasting again (with no at_bar) goes after it. One undo step in Lathe.";
        if (result.skippedParts > 0)
            text << " " << result.skippedParts << " of the clipboard's tracks had no track of their kind (audio or MIDI) to go on.";
        if (! result.skippedLanes.isEmpty())
            text << " Left out (the track has no such control): " << result.skippedLanes.joinIntoString (", ") << ".";
        return toolText (text);
    }

    String error;
    const auto r = rangeFrom (args, error);
    if (error.isNotEmpty())
        return toolText (error, true);
    const auto words = rangeWords (r);

    if (action == "select")
    {
        showRange (r);
        status = "AI assistant: selected " + words;
        return toolText ("Selected " + words + " in Lathe.\n" + JSON::toString (describeRange (r), true, 4));
    }

    if (action == "copy" || action == "cut")
    {
        rangeClipboard() = edit.copyRange (r);
        if (rangeHooks.clipboardChanged)
            rangeHooks.clipboardChanged();
        const auto& b = rangeClipboard();
        String text = String (action == "cut" ? "Cut " : "Copied ") + words + ": " + String (b.numClips()) + " clip(s) (cut at the range's edges) and "
                      + String (b.numLanes()) + " automation lane(s). It's on the range clipboard (the person's Cmd/Ctrl+V pastes it too).";
        if (action == "copy")
        {
            showRange (r);
            status = "AI assistant: copied " + words;
            return toolText (text);
        }
        edit.commitUndoStep();
        if (edit.deleteRange (r))
        {
            edit.labelNextStep ("Cut " + words, true);
            edit.changed();
            edit.commitUndoStep();
            text << " One undo step in Lathe.";
        }
        else
            text << " The range was empty, so nothing in the song changed.";
        showRange (r);
        status = "AI assistant: cut " + words;
        return toolText (text);
    }

    if (action == "delete")
    {
        edit.commitUndoStep();
        if (! edit.deleteRange (r))
            return toolText ("There's nothing in " + words + " to delete.");
        edit.labelNextStep ("Deleted " + words, true);
        edit.changed();
        edit.commitUndoStep();
        showRange (r);
        status = "AI assistant: deleted " + words;
        return toolText ("Deleted everything in " + words + ": clips across the edges were split there, and automation there was cleared "
                         "(each lane keeps its values at both edges). One undo step in Lathe.");
    }

    // bounce
    if (engine.isRecording() || engine.isCountingIn())
        return toolText ("Lathe is recording. Stop first, then bounce.", true);
    if (engine.getSampleRate() <= 0.0)
        return toolText ("No audio device is running, so Lathe can't render (Options > Audio / MIDI Settings).", true);

    bounce::SamplerTarget target;
    const auto toKey = args.getProperty ("to_track", {});
    const auto samplerKey = args.getProperty ("sampler", {}).toString().trim().toLowerCase();
    if (samplerKey.isNotEmpty() && samplerKey != "drum" && samplerKey != "keys")
        return toolText ("\"sampler\" is drum or keys.", true);
    if (toKey.toString().trim().isEmpty())
        return toolText ("Say where it goes: \"to_track\", the track with the Drum Sampler or Keys Sampler, or \"new\" for a new track with one.", true);
    if (toKey.toString().trim().equalsIgnoreCase ("new"))
    {
        target.newTrack = true;
        target.keys = samplerKey == "keys";
    }
    else
    {
        auto t = findTrack (toKey);
        if (t == nullptr)
            return toolText ("No track called " + q (toKey.toString()) + ". describe_session lists them.", true);
        const bool drum = bounce::hasDrumSampler (*t), keys = bounce::hasKeysSampler (*t);
        if (! drum && ! keys)
            return toolText (q (t->name) + " has no Drum Sampler or Keys Sampler. Use to_track \"new\" for a new track with one.", true);
        target.trackId = t->id;
        target.keys = samplerKey == "keys" || (samplerKey.isEmpty() && keys && ! drum);
        if (target.keys && ! keys)
            return toolText (q (t->name) + " has no Keys Sampler.", true);
        if (! target.keys && ! drum)
            return toolText (q (t->name) + " has no Drum Sampler.", true);
    }
    if (args.hasProperty ("pad"))
    {
        if (target.keys)
            return toolText ("\"pad\" is for a Drum Sampler; the Keys Sampler has one sample.", true);
        target.pad = padFromKey (args["pad"], error);
        if (target.pad < 0)
            return toolText (error, true);
    }

    namespace smp = devices::sampler;
    const auto& limits = target.keys ? devices::keys::kLimits : smp::kPadLimits;
    const auto plan = bounce::planRange (edit, r, engine.getSampleRate(), limits.maxSeconds, limits.maxBytes,
                                         String (limits.takes) + " " + limits.verb);
    if (plan.problem.isNotEmpty())
        return toolText ("Nothing was bounced. " + plan.problem, true);
    if (engine.isPlaying())
        engine.stop();
    edit.ensureWorkDir();
    const auto rendered = bounce::renderRange (engine, plan, edit.getAudioDir());
    if (rendered.error.isNotEmpty())
        return toolText ("Nothing was bounced. " + rendered.error, true);

    edit.commitUndoStep();
    auto lastTrack = edit.rangeTracks (r).back();
    const auto loaded = bounce::loadOntoSampler (edit, rendered.file, plan.name, target, loadPlugin, lastTrack->id);
    if (loaded.error.isNotEmpty())
    {
        edit.discardUncommitted();
        return toolText ("Nothing was bounced. " + loaded.error, true);
    }
    edit.labelNextStep (loaded.label, true);
    edit.changed();
    edit.commitUndoStep();
    status = "AI assistant: " + loaded.label;
    return toolText (loaded.said + " The sample is " + smp::lengthText (plan.seconds) + ", " + rendered.file.getFileName()
                     + " in the project's Audio folder (it saves and shares with the song). It's what those tracks play there with "
                       "just them soloed, sends, returns and the master's plug-ins included. One undo step in Lathe.");
}
} // namespace lathe::assistant
