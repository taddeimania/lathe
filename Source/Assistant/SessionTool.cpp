#include "AssistantTools.h"
#include "AssistantShared.h"
#include "Notation.h"
#include "../Control/ControlSurfaces.h"

// The `session` tool: the Launch view's grid for the AI assistant (docs/ai-assistant.md), 1:1 with
// what the Launch view does: read the grid, put clips in slots, set how they launch and what
// follows, add and arrange scenes, and launch, stop and go back to the arrangement.

namespace lathe::assistant
{
namespace
{
var obj()   { return var (new DynamicObject()); }

void set (var& o, const char* key, const var& value)
{
    o.getDynamicObject()->setProperty (key, value);
}

double rounded (double x, double step = 1.0e-4)   { return std::round (x / step) * step; }

String q (const String& s)   { return "\"" + s + "\""; }

/** "2 bars", "3 beats", or a number of beats: how long in beats, or nothing. */
std::optional<double> parseLength (const var& v, double beatsPerBar)
{
    if (v.isInt() || v.isInt64() || v.isDouble())
        return (double) v;
    const auto s = v.toString().trim().toLowerCase();
    if (s.isEmpty())
        return std::nullopt;
    const auto number = s.upToFirstOccurrenceOf (" ", false, false);
    if (! number.containsOnly ("0123456789."))
        return std::nullopt;
    const double n = number.getDoubleValue();
    if (s.contains ("bar"))
        return n * beatsPerBar;
    return n;
}
} // namespace

double Tools::longestClip (const Clip& c) const
{
    if (c.kind == ClipKind::audio)
        if (auto src = engine.getPool().get (c.file))
            return (double) (src->lengthInSamples - c.sourceOffset) / edit.slotSamplesPerBeat (c, src->sampleRate);
    return 1.0e9;
}

var Tools::slotsOf (const Track& t) const
{
    if (! t.holdsClips() || t.slots.empty())
        return {};
    Array<var> list;
    for (int row = 0; row < (int) edit.scenes.size(); ++row)
    {
        const auto* c = edit.slotClip (t, row);
        if (c == nullptr)
            continue;
        var o = obj();
        set (o, "scene", row + 1);
        if (edit.scenes[(size_t) row].name.isNotEmpty())
            set (o, "scene_name", edit.scenes[(size_t) row].name);
        set (o, "clip", c->id);
        set (o, "name", c->name);
        set (o, "length_bars", rounded (c->length / edit.beatsPerBar(), 0.001));
        if (c->kind == ClipKind::midi)
            set (o, "notes", (int) c->notes.size());
        else
            set (o, "file", c->file.getFileName());
        const auto& l = c->launch;
        set (o, "quantize", session::quantizeName (l.quantize));
        set (o, "loop", l.loop);
        if (l.hasFollow())
        {
            set (o, "then", session::actionName (l.actionA) + (l.actionA == FollowAction::clip ? " " + String (l.targetA) : String()));
            if (l.actionB != FollowAction::none || l.chanceA < 100)
            {
                set (o, "or", session::actionName (l.actionB) + (l.actionB == FollowAction::clip ? " " + String (l.targetB) : String()));
                set (o, "chance", l.chanceA);
            }
            set (o, "after_beats", rounded (l.followAfter > 0.0 ? l.followAfter : c->length, 0.001));
        }
        set (o, "does", session::describeFollow (l, c->length, edit.beatsPerBar()));
        if (! l.colour.isTransparent())
            set (o, "colour", "#" + l.colour.toDisplayString (false));
        list.add (o);
    }
    return list;
}

namespace
{
    const char* const kRecordingLaunches = "Lathe is recording: what the launch clips play now goes onto the arrangement as clips "
                                           "when the person stops recording: on the armed tracks, or every track if none is armed (an armed track with "
                                           "nothing launched on it records its input).";
}

var Tools::sessionSummary() const
{
    if (! edit.hasSession())
        return {};
    int clips = 0;
    StringArray playing;
    for (auto& t : edit.tracks)
    {
        clips += (int) t->slots.size();
        const auto st = engine.getSessionStatus (t->id);
        if (st.playing >= 0)
            playing.add (t->name + " (" + edit.sceneName (st.playing) + ")");
    }
    var o = obj();
    set (o, "scenes", (int) edit.scenes.size());
    set (o, "clips", clips);
    set (o, "launch_quantize", session::quantizeName (edit.launchQuantize));
    set (o, "playing", playing.isEmpty() ? String ("nothing") : playing.joinIntoString (", "));
    set (o, "back_to_arrangement_lit", engine.isSessionActive());
    if (engine.isRecordingLaunches())
        set (o, "recording_launches", kRecordingLaunches);
    set (o, "more", "The launch_view tool (get) shows the grid.");
    return o;
}

var Tools::sessionGrid() const
{
    var o = obj();
    set (o, "launch_quantize", session::quantizeName (edit.launchQuantize));
    set (o, "back_to_arrangement_lit", engine.isSessionActive());
    if (engine.isRecordingLaunches())
        set (o, "recording_launches", kRecordingLaunches);
    Array<var> scenes;
    for (int row = 0; row < (int) edit.scenes.size(); ++row)
    {
        var so = obj();
        set (so, "scene", row + 1);
        set (so, "name", edit.scenes[(size_t) row].name);
        scenes.add (so);
    }
    set (o, "scenes", scenes);
    if (edit.scenes.empty())
        set (o, "note", "This song has no launch clips yet. set_clip (or scenes add) makes its first 8 scenes.");

    Array<var> tracks;
    for (auto& t : edit.tracks)
    {
        var to = obj();
        set (to, "track", t->name);
        set (to, "id", t->id);
        set (to, "kind", Edit::trackKindToString (t->kind));
        const auto st = engine.getSessionStatus (t->id);
        set (to, "plays", st.playing >= 0 ? "scene " + String (st.playing + 1) + " (" + edit.sceneName (st.playing) + ")"
                          : st.recording >= 0 ? "recording into scene " + String (st.recording + 1)
                          : st.overriding ? String ("nothing (its arrangement is off until back_to_arrangement)")
                                          : String ("its arrangement"));
        if (st.playing >= 0)
            set (to, "beats_into_clip", rounded (st.beats, 0.01));
        if (st.queued >= 0)
            set (to, "next", (st.recordQueued ? "records into scene " : "launches scene ") + String (st.queued + 1) + " at the next quantize point");
        else if (st.stopQueued)
            set (to, "next", "stops at the next quantize point");
        if (t->holdsClips())
        {
            // What it records and plays while armed, as the Launch view's input row shows it (set_input changes it).
            set (to, "input", describeInput (*t));
            if (t->isMidi())
                set (to, "midi_input_channel", t->midiInputChannel > 0 ? var (t->midiInputChannel) : var ("all"));
            const int mon = t->monitor.load();   // as describe_track says it
            set (to, "monitoring", mon == (int) Monitor::in ? "in" : mon == (int) Monitor::off ? "off" : "auto");
        }
        if (t->arm.load())
            set (to, "armed", true);
        if (auto slots = slotsOf (*t); ! slots.isVoid())
            set (to, "slots", slots);
        tracks.add (to);
    }
    set (o, "tracks", tracks);
    return o;
}

var Tools::session (const var& args, String& status)
{
    const auto action = args.getProperty ("action", "get").toString().trim().toLowerCase();
    if (action == "get")
        return toolText (JSON::toString (sessionGrid(), true, 4));
    if (action == "surfaces")
        return surfacesAction (args, status);

    if (engine.isRecording() || engine.isCountingIn())
        if (action != "launch")
            return toolText ("Lathe is recording. Stop first (the stop tool keeps the take).", true);

    // The scene a call means: its row (1-based) or its name.
    auto sceneRow = [&] (const var& v, String& error) -> int
    {
        if (v.isVoid())
        {
            error = "Say which scene: its row (1 is the top) or its name.";
            return -1;
        }
        if (v.isInt() || v.isInt64() || v.isDouble() || v.toString().trim().containsOnly ("0123456789"))
        {
            const int row = (int) v - 1;
            if (row >= 0 && row < (int) edit.scenes.size())
                return row;
            error = "There's no scene " + v.toString() + (edit.scenes.empty() ? String (" (the song has no launch clips yet)")
                                                                               : " (rows 1 to " + String ((int) edit.scenes.size()) + ")") + ".";
            return -1;
        }
        for (int row = 0; row < (int) edit.scenes.size(); ++row)
            if (edit.scenes[(size_t) row].name.equalsIgnoreCase (v.toString().trim()))
                return row;
        error = "No scene called " + q (v.toString()) + ". launch_view get lists them.";
        return -1;
    };
    auto trackArg = [&] (String& error) -> std::shared_ptr<Track>
    {
        auto t = findTrack (args.getProperty ("track", {}));
        if (t == nullptr)
            error = args.hasProperty ("track") ? "No track called " + q (args["track"].toString()) + ". describe_session lists them."
                                               : String ("Say which track.");
        else if (! t->holdsClips())
        {
            error = q (t->name) + " is " + (t->isMaster() ? String ("the master") : String ("a return")) + "; only audio and MIDI tracks have launch clips.";
            t = nullptr;
        }
        return t;
    };
    auto done = [&] (const String& label, const String& reply)
    {
        edit.labelNextStep (label, true);
        edit.commitUndoStep();
        status = "AI assistant: " + label;
        return toolText (reply + " In Lathe this is one undo step (Cmd/Ctrl+Z).");
    };

    //==========================================================================
    if (action == "set_clip")
    {
        String error;
        auto t = trackArg (error);
        if (t == nullptr)
            return toolText (error, true);
        edit.commitUndoStep();
        const bool hadScenes = ! edit.scenes.empty();
        edit.ensureScenes();
        const int row = sceneRow (args.getProperty ("scene", {}), error);
        if (row < 0)
        {
            if (! hadScenes)
                edit.scenes.clear();
            return toolText (error, true);
        }
        const auto where = "scene " + String (row + 1) + (edit.scenes[(size_t) row].name.isNotEmpty() ? " " + q (edit.scenes[(size_t) row].name) : String());

        if ((bool) args.getProperty ("clear", false))
        {
            if (! edit.clearSlot (*t, row))
                return toolText ("The slot in " + where + " on " + q (t->name) + " is already empty.", true);
            edit.changed();
            return done ("Emptied the slot in " + where + " on " + q (t->name), "Emptied the slot in " + where + " on " + q (t->name) + ".");
        }

        if (args.hasProperty ("to_bar"))
        {
            const double bar = (double) args["to_bar"];
            if (! (bar >= 1.0))
                return toolText ("to_bar must be 1 or more.", true);
            const int id = edit.copySlotToArrangement (*t, row, toBeats (bar));
            if (id < 0)
                return toolText ("The slot in " + where + " on " + q (t->name) + " is empty: there's nothing to copy.", true);
            edit.changed();
            return done ("Copied a launch clip onto the arrangement of " + q (t->name),
                         "Copied the clip in " + where + " onto " + q (t->name) + "'s arrangement at bar " + barText (toBeats (bar))
                         + " (clip " + String (id) + "; it plays one pass, whatever was under it there is replaced).");
        }

        if (args.hasProperty ("from_clip"))
        {
            auto refuse = [&] (const String& why)
            {
                if (! hadScenes)
                    edit.scenes.clear();
                return toolText (why, true);
            };
            auto from = args.hasProperty ("from_track") ? findTrack (args["from_track"]) : t;
            if (from == nullptr)
                return refuse ("No track called " + q (args["from_track"].toString()) + ". describe_session lists them.");
            const auto* source = from->findClip ((int) args["from_clip"]);
            if (source != nullptr && from->kind != t->kind)
                return refuse (q (from->name) + " and " + q (t->name) + " are different kinds of track, so the clip can't go there.");
            const int id = source != nullptr && edit.setSlotClip (*t, row, *source) ? edit.slotClip (*t, row)->id : -1;
            if (id < 0)
            {
                if (! hadScenes)
                    edit.scenes.clear();
                return toolText (q (from->name) + " has no arrangement clip " + args["from_clip"].toString() + " (describe_track lists them).", true);
            }
            edit.changed();
            return done ("Copied a clip into " + where + " on " + q (t->name),
                         "Copied clip " + args["from_clip"].toString() + " into " + where + " on " + q (t->name) + " (launch clip " + String (id) + ").");
        }

        if (args.hasProperty ("from_scene"))
        {
            // Another slot's clip, from this track or another of its kind: a copy, or moved.
            auto from = args.hasProperty ("from_track") ? findTrack (args["from_track"]) : t;
            if (from == nullptr)
                return toolText ("No track called " + q (args["from_track"].toString()) + ". describe_session lists them.", true);
            const int fromRow = sceneRow (args["from_scene"], error);
            if (fromRow < 0)
                return toolText (error, true);
            const auto* source = edit.slotClip (*from, fromRow);
            if (source == nullptr)
                return toolText ("The slot in scene " + String (fromRow + 1) + " on " + q (from->name) + " is empty: there's nothing to copy.", true);
            if (from->kind != t->kind)
                return toolText (q (from->name) + " and " + q (t->name) + " are different kinds of track, so the clip can't go there.", true);
            if (from == t && fromRow == row)
                return toolText ("That clip is already in " + where + " on " + q (t->name) + ".", true);
            const bool move = (bool) args.getProperty ("move", false);
            const auto name = source->name;
            Clip c = *source;
            const int id = c.id;
            if (move)
                edit.clearSlot (*from, fromRow);
            edit.setSlotClip (*t, row, c);
            if (move)
                edit.slotClip (*t, row)->id = id;   // the same clip, somewhere else
            edit.changed();
            const String verb = move ? "Moved " : "Copied ";
            return done (verb + "a launch clip to " + where + " on " + q (t->name),
                         verb + q (name) + " from scene " + String (fromRow + 1) + " on " + q (from->name) + " to " + where + " on " + q (t->name)
                         + " (launch clip " + String (edit.slotClip (*t, row)->id) + ").");
        }

        if (! args.hasProperty ("pattern"))
        {
            auto* c = edit.slotClip (*t, row);
            if (c != nullptr && (args.hasProperty ("length_bars") || args.hasProperty ("name")))
            {
                // Just its length or its name.
                StringArray what;
                if (args.hasProperty ("length_bars"))
                {
                    const double beats = (double) args["length_bars"] * edit.beatsPerBar();
                    if (! (beats > 0.0) || beats > edit.beatsPerBar() * 64.0)
                        return toolText ("length_bars must be more than 0 and at most 64.", true);
                    const double longest = longestClip (*c);
                    if (beats > longest + 1.0e-6)
                        return toolText ("That's longer than its audio, which is " + String (rounded (longest / edit.beatsPerBar(), 0.01)) + " bars.", true);
                    c->length = beats;
                    what.add ("is " + String (rounded (beats / edit.beatsPerBar(), 0.01)) + " bars long");
                }
                if (args.hasProperty ("name"))
                {
                    c->name = args["name"].toString().trim();
                    what.add ("is called " + q (c->name));
                }
                edit.changed();
                return done ("Changed the launch clip in " + where + " on " + q (t->name),
                             "The clip in " + where + " on " + q (t->name) + " now " + what.joinIntoString (" and ") + ".");
            }
            if (! hadScenes)
                edit.scenes.clear();
            return toolText ("set_clip needs pattern (notes in write_notes' notation, MIDI tracks), from_clip (an arrangement clip to "
                             "copy in), from_scene (another slot's clip), to_bar (to copy the slot onto the arrangement) or clear. "
                             "On a slot with a clip, length_bars or name alone changes just that.", true);
        }
        if (! t->isMidi())
        {
            if (! hadScenes)
                edit.scenes.clear();
            return toolText (q (t->name) + " is an audio track: a pattern is notes. Copy one of its audio clips in with from_clip.", true);
        }
        const double lengthBeats = (double) args.getProperty ("length_bars", 1.0) * edit.beatsPerBar();
        if (! (lengthBeats > 0.0) || lengthBeats > edit.beatsPerBar() * 64.0)
        {
            if (! hadScenes)
                edit.scenes.clear();
            return toolText ("length_bars must be more than 0 and at most 64.", true);
        }
        std::vector<notation::Note> parsed;
        StringArray warnings;
        const auto r = notation::parse (args["pattern"].toString(), { edit.beatsPerBar(), edit.tempo, lengthBeats }, parsed, nullptr, &warnings);
        if (r.failed())
        {
            if (! hadScenes)
                edit.scenes.clear();
            return toolText (r.getErrorMessage() + " Nothing was changed. (notation_guide has the full reference.)", true);
        }
        if (parsed.size() > 4000)
        {
            if (! hadScenes)
                edit.scenes.clear();
            return toolText ("At most 4000 notes in a clip.", true);
        }
        Clip c;
        c.kind = ClipKind::midi;
        c.name = args.getProperty ("name", t->name).toString();
        c.length = lengthBeats;
        if (const auto* old = edit.slotClip (*t, row))
            c.launch = old->launch;   // its launch settings stay
        for (auto& n : parsed)
            c.notes.push_back ({ n.pitch, n.start, n.length, (float) n.velocity / 127.0f });
        edit.setSlotClip (*t, row, c);
        edit.changed();
        const int count = (int) parsed.size();
        const double bars = rounded (lengthBeats / edit.beatsPerBar(), 0.01);
        return done ("Wrote a launch clip in " + where + " on " + q (t->name),
                     "Wrote " + String (count) + (count == 1 ? " note" : " notes") + " into " + where + " on " + q (t->name) + " ("
                     + String (bars) + (bars == 1.0 ? " bar" : " bars")
                     + ", clip " + String (edit.slotClip (*t, row)->id) + ")."
                     + (warnings.isEmpty() ? String() : "\nCheck: " + warnings.joinIntoString ("\nCheck: ")));
    }

    //==========================================================================
    if (action == "set_launch")
    {
        if (! args.hasProperty ("track"))
        {
            // The song's launch quantize.
            auto qz = session::parseQuantize (args.getProperty ("quantize", {}).toString());
            if (! args.hasProperty ("quantize") || ! qz || *qz == LaunchQuantize::song)
                return toolText ("Without a track, set_launch sets the song's quantize: none, 1/16, 1/8, 1/4, 1/2, 1 bar, 2 bars, 4 bars or 8 bars.", true);
            edit.commitUndoStep();
            edit.launchQuantize = *qz;
            edit.changed();
            return done ("Launch quantize " + session::quantizeName (*qz), "Clips now launch on " + session::quantizeName (*qz) + " (unless one has its own).");
        }
        String error;
        auto t = trackArg (error);
        if (t == nullptr)
            return toolText (error, true);
        const int row = sceneRow (args.getProperty ("scene", {}), error);
        if (row < 0)
            return toolText (error, true);
        auto* c = edit.slotClip (*t, row);
        if (c == nullptr)
            return toolText ("The slot in scene " + String (row + 1) + " on " + q (t->name) + " is empty. Put a clip in it first (set_clip).", true);

        auto l = c->launch;
        if (args.hasProperty ("quantize"))
        {
            auto qz = session::parseQuantize (args["quantize"].toString());
            if (! qz)
                return toolText ("quantize is song, none, 1/16, 1/8, 1/4, 1/2, 1 bar, 2 bars, 4 bars or 8 bars.", true);
            l.quantize = *qz;
        }
        if (args.hasProperty ("loop"))
            l.loop = (bool) args["loop"];
        auto actionArg = [&] (const char* key, const char* clipKey, FollowAction& a, int& target) -> String
        {
            if (! args.hasProperty (key))
                return {};
            auto text = args[key].toString().trim().toLowerCase();
            // "clip 3" as one value
            if (text.startsWith ("clip ") && text.substring (5).trim().containsOnly ("0123456789"))
            {
                target = text.substring (5).trim().getIntValue();
                text = "clip";
            }
            auto parsed = session::parseAction (text);
            if (! parsed)
                return String (key) + " is none, stop, again, next, previous, first, last or clip (with " + clipKey + ": a row).";
            a = *parsed;
            if (args.hasProperty (clipKey))
                target = (int) args[clipKey];
            if (a == FollowAction::clip && (target < 1 || target > Edit::kMaxScenes))
                return String (clipKey) + " must be a row, 1 or more.";
            return {};
        };
        if (auto e = actionArg ("then", "then_clip", l.actionA, l.targetA); e.isNotEmpty())
            return toolText (e, true);
        if (auto e = actionArg ("or", "or_clip", l.actionB, l.targetB); e.isNotEmpty())
            return toolText (e, true);
        if (args.hasProperty ("chance"))
        {
            const double ch = (double) args["chance"];
            if (! (ch >= 0.0 && ch <= 100.0))
                return toolText ("chance is how likely \"then\" is, 0 to 100 (%); the rest of the time \"or\" happens.", true);
            l.chanceA = roundToInt (ch);
        }
        else if (args.hasProperty ("or") && l.actionB != FollowAction::none && l.chanceA == 100)
            l.chanceA = 50;   // B given and no chance: half and half
        if (args.hasProperty ("after"))
        {
            auto beats = parseLength (args["after"], edit.beatsPerBar());
            if (! beats || *beats < 0.0 || *beats > 100000.0)
                return toolText ("after is in beats (8), or \"2 bars\"; 0 means the clip's own length.", true);
            l.followAfter = *beats;
        }
        if (args.hasProperty ("colour"))
        {
            const auto text = args["colour"].toString().trim();
            if (text.isEmpty() || text.equalsIgnoreCase ("track") || text.equalsIgnoreCase ("none"))
                l.colour = Colour();
            else
            {
                const auto hex = text.trimCharactersAtStart ("#");
                if (! hex.containsOnly ("0123456789abcdefABCDEF") || (hex.length() != 6 && hex.length() != 8))
                    return toolText ("colour is a hex colour like \"#e0a040\", or \"track\" for the track's.", true);
                l.colour = Colour::fromString (hex.length() == 6 ? "ff" + hex : hex);
            }
        }
        edit.commitUndoStep();
        c->launch = l;
        edit.changed();
        const auto sentence = session::describeFollow (l, c->length, edit.beatsPerBar());
        return done ("Launch settings of the clip in " + edit.sceneName (row) + " on " + q (t->name),
                     "The clip in scene " + String (row + 1) + " on " + q (t->name) + " launches on "
                     + (l.quantize == LaunchQuantize::song ? "the song's quantize (" + session::quantizeName (edit.launchQuantize) + ")"
                                                           : session::quantizeName (l.quantize)) + ". " + sentence);
    }

    //==========================================================================
    if (action == "scenes")
    {
        const auto op = args.getProperty ("op", {}).toString().trim().toLowerCase();
        String error;
        edit.commitUndoStep();
        if (op == "add")
        {
            const bool had = ! edit.scenes.empty();
            edit.ensureScenes();
            int at = args.hasProperty ("at") ? (int) args["at"] - 1 : -1;
            if (args.hasProperty ("at") && (at < 0 || at > (int) edit.scenes.size()))
                return toolText ("at is a row from 1 to " + String ((int) edit.scenes.size() + 1) + ".", true);
            const int row = edit.addScene (at, args.getProperty ("name", {}).toString().trim());
            if (row < 0)
                return toolText ("A song can have at most " + String (Edit::kMaxScenes) + " scenes.", true);
            return done ("Added a scene", (had ? String() : String ("Made the song's first 8 scenes, and ")) + "Added scene "
                         + String (row + 1) + (edit.scenes[(size_t) row].name.isNotEmpty() ? " " + q (edit.scenes[(size_t) row].name) : String())
                         + " (the song has " + String ((int) edit.scenes.size()) + ").");
        }
        const int row = sceneRow (args.getProperty ("scene", {}), error);
        if (op != "add" && op != "remove" && op != "rename" && op != "move" && op != "duplicate")
            return toolText ("op is add, remove, rename, move or duplicate.", true);
        if (row < 0)
            return toolText (error, true);
        const auto was = edit.sceneName (row);
        if (op == "remove")
        {
            int clips = 0;
            for (auto& t : edit.tracks)
                clips += edit.slotClip (*t, row) != nullptr ? 1 : 0;
            edit.removeScene (row);
            return done ("Deleted scene " + q (was), "Deleted scene " + String (row + 1) + " " + q (was)
                         + (clips > 0 ? " and its " + String (clips) + (clips == 1 ? " clip" : " clips") : String()) + ".");
        }
        if (op == "rename")
        {
            const auto name = args.getProperty ("name", {}).toString().trim();
            edit.scenes[(size_t) row].name = name;
            edit.changed();
            return done ("Renamed scene " + String (row + 1), name.isEmpty() ? "Scene " + String (row + 1) + " has no name now (the grid shows its number)."
                                                                             : "Scene " + String (row + 1) + " is now " + q (name) + ".");
        }
        if (op == "move")
        {
            const int to = (int) args.getProperty ("to", 0) - 1;
            if (to < 0 || to >= (int) edit.scenes.size())
                return toolText ("to is the row to move it to, 1 to " + String ((int) edit.scenes.size()) + ".", true);
            if (! edit.moveScene (row, to))
                return toolText ("Scene " + String (row + 1) + " is already there.", true);
            return done ("Moved scene " + q (was), "Moved " + q (was) + " (with its clips) to row " + String (to + 1) + ".");
        }
        const int copy = edit.duplicateScene (row);
        if (copy < 0)
            return toolText ("A song can have at most " + String (Edit::kMaxScenes) + " scenes.", true);
        return done ("Duplicated scene " + q (was), "Copied " + q (was) + " and its clips to row " + String (copy + 1) + ".");
    }

    //==========================================================================
    if (action == "launch")
    {
        const auto what = args.getProperty ("launch", args.hasProperty ("track") ? "slot" : "scene").toString().trim().toLowerCase();
        // A change made just before (set_clip, then launch) reaches the engine first.
        if (edit.needsRebuild)
        {
            edit.needsRebuild = false;
            edit.needsAutomationUpdate = false;
            engine.rebuild();
        }
        const auto qName = session::quantizeName (edit.launchQuantize);
        String error;
        // While the person records, launches are recorded onto the arrangement.
        const String recorded = engine.isRecordingLaunches() ? " Lathe is recording, so this goes onto the arrangement when the recording stops." : "";
        if (what == "back" || what == "back_to_arrangement")
        {
            engine.backToArrangement();
            status = "AI assistant: back to the arrangement";
            return toolText ("Every track plays its arrangement again (right away)." + recorded);
        }
        if (what == "stop_all")
        {
            engine.stopAllClips();
            status = "AI assistant: stopped the launch clips";
            return toolText ("Every launch clip stops at the next " + qName + ". The tracks' arrangements stay off until back_to_arrangement." + recorded);
        }
        if (what == "stop")
        {
            auto t = trackArg (error);
            if (t == nullptr)
                return toolText (error, true);
            engine.stopTrackClips (t->id);
            status = "AI assistant: stopped " + q (t->name) + " in the Launch view";
            return toolText (q (t->name) + " stops its launch clip at the next " + qName + ". Its arrangement stays off until back_to_arrangement." + recorded);
        }
        if (what == "scene")
        {
            const int row = sceneRow (args.getProperty ("scene", {}), error);
            if (row < 0)
                return toolText (error, true);
            const bool wasPlaying = engine.isPlaying();
            engine.launchScene (row);
            status = "AI assistant: launched " + edit.sceneName (row);
            return toolText ("Launched scene " + String (row + 1) + " " + q (edit.sceneName (row)) + (engine.isCountingIn() ? String (": it starts when the count-in ends")
                             : wasPlaying ? ": it lands on the next " + qName
                             : ": the transport started and it plays right away") + ". Tracks with an empty slot in that row stop." + recorded);
        }
        if (what == "slot")
        {
            auto t = trackArg (error);
            if (t == nullptr)
                return toolText (error, true);
            const int row = sceneRow (args.getProperty ("scene", {}), error);
            if (row < 0)
                return toolText (error, true);
            const auto* c = edit.slotClip (*t, row);
            if (c == nullptr && ! t->arm.load())
                return toolText ("The slot in scene " + String (row + 1) + " on " + q (t->name) + " is empty. (On an armed track, launching an empty "
                                 "slot records into it; only the person can arm a track and record.)", true);
            if (c == nullptr)
                return toolText ("Only the person can record. Launching an empty slot on an armed track records into it, so leave that to them.", true);
            const bool wasPlaying = engine.isPlaying();
            engine.launchSlot (t->id, row);
            const auto lq = c->launch.quantize == LaunchQuantize::song ? edit.launchQuantize : c->launch.quantize;
            status = "AI assistant: launched " + q (c->name) + " on " + q (t->name);
            return toolText ("Launched " + q (c->name) + " (scene " + String (row + 1) + ") on " + q (t->name)
                             + (engine.isCountingIn() ? ": it starts when the count-in ends."
                                : ! wasPlaying ? ": the transport started and it plays right away."
                                : lq == LaunchQuantize::none ? ": it plays right away." : ": it lands on the next " + session::quantizeName (lq) + ".")
                             + " " + session::describeFollow (c->launch, c->length, edit.beatsPerBar()) + recorded);
        }
        return toolText ("launch is slot (track and scene), scene, stop (a track), stop_all or back_to_arrangement.", true);
    }

    return toolText ("action is get, set_clip, set_launch, scenes, launch or surfaces.", true);
}

//==============================================================================
var Tools::surfacesSummary() const
{
    Array<var> list;
    if (surfaces == nullptr)
        return list;
    for (int i = 0; i < surfaces->numDevices(); ++i)
    {
        const auto& d = surfaces->getDevice (i);
        var o = obj();
        set (o, "surface", d.map->name);
        set (o, "id", d.map->id);
        set (o, "on", d.enabled);
        set (o, "map", d.map->name + (d.map->builtin ? " (built in)" : " (yours)"));
        set (o, "port", d.inputPort);
        set (o, "lights", d.outputPort.isNotEmpty() ? d.outputPort : String ("no output port found, so no lights"));
        if (d.enabled)
        {
            set (o, "session_box", surfaces->describeBox (i));
            set (o, "box_first_track", d.trackOffset + 1);
            set (o, "box_first_scene", d.rowOffset + 1);
            set (o, "box_size", String (surfaces->boxColumns (i)) + " tracks x " + String (surfaces->boxRows (i)) + " scenes");
            var modes = obj();
            for (auto& [group, value] : d.modes)
                set (modes, group.toRawUTF8(), value);
            set (o, "modes", modes);
            if (d.shiftHeld)
                set (o, "shift", "held");
        }
        list.add (o);
    }
    return list;
}

var Tools::surfacesAction (const var& args, String& status)
{
    const auto op = args.getProperty ("op", "get").toString().trim().toLowerCase();
    if (surfaces == nullptr || surfaces->numDevices() == 0)
        return op == "get" ? toolText ("No control surface is connected. Lathe works with an APC mini mk2, an APC Key 25 mk2 and a Launchpad Pro MK3: plug one in "
                                       "and it shows up here (and in Settings > Control surfaces).")
                           : toolText ("No control surface is connected.", true);
    if (op == "get")
        return toolText (JSON::toString (surfacesSummary(), true, 4));

    // Which surface: named, or the only one.
    int index = -1;
    if (args.hasProperty ("surface"))
    {
        index = surfaces->findDevice (args["surface"].toString());
        if (index < 0)
            return toolText ("No connected surface called " + q (args["surface"].toString()) + ". launch_view surfaces lists them.", true);
    }
    else if (surfaces->numDevices() == 1)
        index = 0;
    else
        return toolText ("Two surfaces are connected: say which with \"surface\".", true);
    const auto& d = surfaces->getDevice (index);

    if (op == "on" || op == "off")
    {
        surfaces->setEnabled (index, op == "on");
        status = "AI assistant: " + d.map->name + " turned " + op;
        return toolText (d.map->name + (op == "on" ? String (" is on: its pads launch clips and show the session box.")
                                                    : String (" is off: its lights are dark and its port is an ordinary MIDI input again."))
                         + " (As Settings > Control surfaces; not part of the song, so not an undo step.)");
    }
    if (op == "move_box")
    {
        if (! d.enabled)
            return toolText (d.map->name + " is off. Turn it on first (op on).", true);
        int track = d.trackOffset, row = d.rowOffset;
        if (args.hasProperty ("track"))
        {
            auto t = findTrack (args["track"]);
            const auto it = t == nullptr ? edit.tracks.end() : std::find (edit.tracks.begin(), edit.tracks.end(), t);
            if (it == edit.tracks.end())
                return toolText ("No audio or MIDI track called " + q (args["track"].toString()) + ".", true);
            track = (int) (it - edit.tracks.begin());
        }
        if (args.hasProperty ("scene"))
        {
            const auto v = args["scene"];
            row = -1;
            if (v.isInt() || v.isInt64() || v.isDouble() || v.toString().trim().containsOnly ("0123456789"))
                row = (int) v - 1;
            else
                for (int r = 0; r < (int) edit.scenes.size(); ++r)
                    if (edit.scenes[(size_t) r].name.equalsIgnoreCase (v.toString().trim()))
                        row = r;
            if (row < 0)
                return toolText ("Say the scene as its row (1 is the top) or its name.", true);
        }
        surfaces->moveBox (index, track, row);
        status = "AI assistant: moved " + d.map->name + "'s box";
        return toolText (d.map->name + "'s session box now covers " + surfaces->describeBox (index)
                         + ". (It stays inside the song, so it may stop short of where you asked.)");
    }
    return toolText ("surfaces op is get, on, off or move_box.", true);
}
} // namespace lathe::assistant
