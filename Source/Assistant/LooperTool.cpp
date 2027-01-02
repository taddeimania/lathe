#include "AssistantTools.h"
#include "AssistantShared.h"
#include "../Devices/LoopEffects.h"

// The `looper` tool: the looper for the AI assistant (docs/looper-engine.md, docs/ai-assistant.md). It sets
// rings up and works on what's been recorded; only the person starts a recording or a layer.

namespace lathe::assistant
{
namespace
{
var obj()   { return var (new DynamicObject()); }

void set (var& o, const char* key, const var& value)
{
    o.getDynamicObject()->setProperty (key, value);
}

double rounded (double x, double step)   { return std::round (x / step) * step; }

String q (const String& s)   { return "\"" + s + "\""; }

/** The knobs under a ring, in the numbers people see: percent, and for Filter -100 (darkest) to 100 (thinnest). */
struct KnobInfo { const char* id; double lo, hi; };
const KnobInfo kKnobs[] = { { devices::loopfx::kFilter, -100.0, 100.0 }, { devices::loopfx::kEcho, 0.0, 100.0 },
                            { devices::loopfx::kSpace, 0.0, 100.0 }, { devices::loopfx::kFade, 0.0, devices::loopfx::kMostFade * 100.0 } };

bool isRing (const Track& t)
{
    if (t.looper)
        return true;
    for (auto& [uid, c] : t.slots)
        if (c.isLoop())
            return true;
    return false;
}
} // namespace

var Tools::ringOf (const Track& t) const
{
    const auto st = engine.getLoopStatus (t.id);
    var o = obj();
    set (o, "track", t.name);
    set (o, "id", t.id);
    set (o, "looper", t.looper);
    set (o, "input", describeInput (t));
    set (o, "state", loops::stateName (st.state));
    if (st.row >= 0)
        set (o, "scene", st.row + 1);
    if (t.looper)
    {
        const auto& s = t.loopSetup;
        var so = obj();
        set (so, "length", s.describe());
        set (so, "bars", s.bars > 0 ? var (s.bars) : var ("auto"));
        set (so, "beats_in_bar", s.beatsInBar);
        set (so, "free", s.free);
        set (so, "once", s.once);
        set (so, "start_on_sound", s.onSound);
        set (so, "sensitivity_db", s.sensitivityDb);
        set (o, "next_recording", so);
    }
    {
        var knobs = obj();
        for (auto& k : kKnobs)
            set (knobs, k.id, rounded (k.lo + (k.hi - k.lo) * (double) Engine::loopKnob (t, k.id), 1.0));
        set (o, "knobs", knobs);
    }
    Array<var> list;
    for (int row = 0; row < (int) edit.scenes.size(); ++row)
    {
        const auto* c = edit.slotClip (t, row);
        if (c == nullptr || ! c->isLoop())
            continue;
        var lo = obj();
        set (lo, "scene", row + 1);
        set (lo, "clip", c->id);
        if (c->loop.isFree())
            set (lo, "seconds", rounded ((double) c->loop.samples / (edit.sampleRate > 0.0 ? edit.sampleRate : 48000.0), 0.001));
        else
            set (lo, "beats", rounded (c->loop.length, 0.001));
        set (lo, "half_speed", c->loop.half);
        set (lo, "reverse", c->loop.reverse);
        set (lo, "once", ! c->launch.loop);
        Array<var> layers;
        for (size_t i = 0; i < c->layers.size(); ++i)
        {
            const auto& l = c->layers[i];
            var layer = obj();
            set (layer, "layer", (int) i + 1);
            set (layer, "file", l.file.getFileName());
            set (layer, "gain_db", rounded (l.gainDb, 0.1));
            if (l.muted)
                set (layer, "muted", true);
            if (l.undone)
                set (layer, "undone", true);
            if (const float left = leftOfLayer (*c, i, edit.sampleRate > 0.0 ? edit.sampleRate : 48000.0); left < 0.99f)
                set (layer, "sunk_under_newer_db", rounded (Decibels::gainToDecibels (left), 0.1));
            layers.add (layer);
        }
        set (lo, "layers", layers);
        list.add (lo);
    }
    set (o, "loops", list);
    return o;
}

var Tools::looperSummary() const
{
    StringArray rings;
    for (auto& t : edit.tracks)
        if (isRing (*t))
            rings.add (t->name + " (" + loops::stateName (engine.getLoopStatus (t->id).state).toLowerCase() + ")");
    if (rings.isEmpty())
        return {};
    return rings.joinIntoString (", ") + ". The looper tool (get) shows their loops and layers.";
}

var Tools::looper (const var& args, String& status)
{
    const auto action = args.getProperty ("action", "get").toString().trim().toLowerCase();
    auto has = [&] (const char* key) { return args.hasProperty (key) && ! args[key].isVoid(); };
    if (action == "get")
    {
        Array<var> rings;
        for (auto& t : edit.tracks)
            if (isRing (*t))
                rings.add (ringOf (*t));
        var o = obj();
        set (o, "loops_start_on", session::quantizeName (edit.loopsStartOn));
        set (o, "then_add", edit.loopsThenAdd);
        set (o, "rings", rings);
        Array<var> scenes;
        const auto going = engine.playingClips();
        for (int row = 0; row < (int) edit.scenes.size(); ++row)
        {
            StringArray on;
            for (auto& x : edit.tracks)
                if (edit.slotClip (*x, row) != nullptr)
                    on.add (x->name);
            if (on.isEmpty())
                continue;
            var so = obj();
            set (so, "scene", row + 1);
            set (so, "name", edit.sceneName (row));
            set (so, "tracks", on.joinIntoString (", "));
            if (std::any_of (going.begin(), going.end(), [row] (auto& r) { return r.row == row; }))
                set (so, "playing", true);
            scenes.add (so);
        }
        if (! scenes.isEmpty())
            set (o, "scenes", scenes);
        if (engine.isPrinting())
            set (o, "printing", "The person is printing the rings onto tracks in the arrangement.");
        if (const auto f = engine.getFoldStatus(); f.going)
        {
            StringArray names;
            for (int id : f.tracks)
                if (auto x = edit.findTrack (id))
                    names.add (x->name);
            const auto into = edit.findTrack (f.into);
            set (o, "folding", names.joinIntoString (", ") + " into " + (into != nullptr ? into->name : String()) + ": " + String (roundToInt (std::ceil (f.secondsLeft))) + " seconds to go");
        }
        if (rings.isEmpty())
            set (o, "note", "No track has its looper on. set (track, on) turns an audio track's on; give it an input with edit_session's set_input.");
        if (edit.hasTempoLane())
            set (o, "tempo_changes", "This song has tempo changes, so only Free loops can be recorded in it.");
        return toolText (JSON::toString (o, true, 4));
    }
    static const StringArray actions { "setup", "set", "set_loop", "set_layer", "undo", "redo", "clear", "play", "stop",
                                       "keep_scene", "split_layers", "fold", "load_clip", "to_arrangement" };
    if (! actions.contains (action))
        return toolText ("action must be get, setup, set, set_loop, set_layer, undo, redo, clear, play, stop, keep_scene, split_layers, fold, load_clip or to_arrangement. Recording and printing are the person's: they tap the ring.", true);
    if (engine.isRecording() || engine.isCountingIn())
        return toolText ("Lathe is recording. Stop first (the stop tool keeps the take).", true);

    auto done = [&] (const String& what)
    {
        edit.changed();
        edit.labelNextStep (what, true);
        edit.commitUndoStep();
        engine.rebuild();
        status = "AI assistant: " + what;
        return toolText (what + ". In Lathe this is one undo step (Cmd/Ctrl+Z).");
    };

    if (action == "setup")
    {
        const int count = has ("rings") ? (int) args["rings"] : loopview::kUsualRings;
        if (count < 1 || count > loopview::kMaxRings)
            return toolText ("rings is 1 to " + String (loopview::kMaxRings) + ".", true);
        int source = -1;
        if (has ("track"))
        {
            auto t = findTrack (args["track"]);
            if (t == nullptr || ! t->holdsClips() || t->looper)
                return toolText ("The Input has to be an audio or MIDI track that isn't a ring. Leave track out to make a new one.", true);
            source = t->id;
        }
        else if (auto now = edit.loopSource(); now != nullptr && ! has ("input"))
            source = now->id;
        const int channel = has ("input") ? (int) args["input"] - 1 : 0, inputs = engine.getInputChannelNames().size();
        const bool stereo = has ("stereo") && (bool) args["stereo"];
        if (channel < 0 || (inputs > 0 && channel + (stereo ? 2 : 1) > inputs))
            return toolText ("input is 1 to " + String (jmax (1, inputs)) + (stereo ? ", with one after it for stereo." : "."), true);
        edit.commitUndoStep();
        const auto input = edit.setUpLooper (count, source, channel, stereo);
        return done ("Set up the looper: " + String ((int) edit.rings().size()) + " rings recording " + q (input->name));
    }

    if (action == "keep_scene")
    {
        if (has ("scene"))
        {
            const int over = (int) args["scene"] - 1;
            if (! isPositiveAndBelow (over, (int) edit.scenes.size()))
                return toolText ("There's no scene " + args["scene"].toString() + ". Leave scene out to keep a new one.", true);
            edit.commitUndoStep();
            if (! edit.keepOverScene (over, engine.playingClips()))
                return toolText ("Nothing's playing, or " + q (edit.sceneName (over)) + " is what's playing. Leave scene out to keep a new one.", true);
            if (has ("name"))
                edit.scenes[(size_t) over].name = args["name"].toString().trim();
            return done ("Replaced " + q (edit.sceneName (over)) + " with what's playing");
        }
        int row = -1;
        const auto said = engine.keepScene (args.getProperty ("name", {}).toString().trim(), &row);
        if (row < 0)
            return toolText (said, ! engine.isLoopGoingIn());
        status = "AI assistant: " + said;
        return toolText ("Kept what's playing as " + q (edit.sceneName (row)) + " (scene " + String (row + 1) + "): one undo step. Launch it with launch_view.");
    }

    // The song's own settings.
    if (action == "set" && ! has ("track"))
    {
        if (! has ("loops_start_on") && ! has ("then_add"))
            return toolText ("Say which track, or give loops_start_on or then_add (the song's own settings).", true);
        const auto on = has ("loops_start_on") ? session::parseQuantize (args["loops_start_on"].toString()) : std::optional (edit.loopsStartOn);
        if (! on.has_value() || *on == LaunchQuantize::song)
            return toolText ("loops_start_on is none, 1/4, 1 bar, 2 bars or 4 bars.", true);
        edit.commitUndoStep();
        if (has ("loops_start_on"))
            edit.loopsStartOn = *on;
        if (has ("then_add"))
            edit.loopsThenAdd = (bool) args["then_add"];
        return done ("Changed the looper's settings");
    }

    auto t = findTrack (args.getProperty ("track", {}));
    if (t == nullptr)
        return toolText (has ("track") ? "No track called " + q (args["track"].toString()) + ". describe_session lists them." : String ("Say which track."), true);
    if (! t->isAudio())
        return toolText (q (t->name) + " isn't an audio track: only those can be loopers.", true);

    const auto st = engine.getLoopStatus (t->id);
    using State = loops::State;
    if (st.state == State::listening || st.state == State::armed || st.state == State::recording || st.state == State::closing || st.state == State::adding)
        return toolText (q (t->name) + " is recording a loop (" + loops::stateName (st.state).toLowerCase() + "). Wait until the person has finished.", true);
    if (st.busy)
        return toolText ("A recording on " + q (t->name) + " is still going into the song. Try again in a moment.", true);

    if (action == "fold")
    {
        std::vector<int> ids;
        if (const auto* list = args["with"].getArray())
            for (auto& x : *list)
            {
                const auto other = findTrack (x);
                if (other == nullptr)
                    return toolText ("No track called " + q (x.toString()) + ".", true);
                ids.push_back (other->id);
            }
        else
            for (auto& x : edit.rings())
                if (x != t && engine.getLoopStatus (x->id).state == State::playing)
                    ids.push_back (x->id);
        if (const auto why = engine.startFold (t->id, ids); why.isNotEmpty())
            return toolText (why, true);
        const auto f = engine.getFoldStatus();
        status = "AI assistant: folding rings into " + q (t->name);
        return toolText ("Folding " + String ((int) f.tracks.size()) + " rings into " + q (t->name) + ". It records them as they play, so it takes " + String (roundToInt (std::ceil (f.secondsLeft)))
                         + " seconds; get shows how far it is. Leave them playing and unchanged until then. It's one undo step when it's done.");
    }
    if (action == "load_clip")
    {
        const auto from = findTrack (args.getProperty ("from_track", {}));
        if (from == nullptr)
            return toolText ("Say which track the clip is on (from_track), and clip (on the arrangement, by id) or from_scene.", true);
        const Clip* source = nullptr;
        const bool onArrangement = has ("clip");
        if (onArrangement)
            source = from->findClip ((int) args["clip"]);
        else if (has ("from_scene"))
            source = edit.slotClip (*from, (int) args["from_scene"] - 1);
        bool arranged = false;
        for (auto& x : from->clips)
            arranged = arranged || &x == source;
        if (source == nullptr)
            return toolText (q (from->name) + " has no such clip. describe_track lists its clips, launch_view its launch clips.", true);
        const auto copy = *source;
        if (const auto why = engine.putOnRing (t, copy, arranged); why.isNotEmpty())
            return toolText (why, true);
        status = "AI assistant: put " + q (copy.name) + " on " + q (t->name);
        return toolText ("Put " + q (copy.name) + " on " + q (t->name) + (engine.isPlaying() ? ", which plays it from the next start point" : "") + ". The clip itself stays where it is. In Lathe this is one undo step (Cmd/Ctrl+Z).");
    }

    if (action == "set")
    {
        auto s = t->loopSetup;
        if (has ("bars"))
        {
            const auto text = args["bars"].toString().trim();
            s.bars = text.equalsIgnoreCase ("auto") ? 0 : text.getIntValue();
            if (! text.equalsIgnoreCase ("auto") && (s.bars <= 0 || ! LoopSetup::barChoices().contains (s.bars)))
                return toolText ("bars is \"auto\", 1, 2, 3, 4, 8, 16 or 32.", true);
        }
        if (has ("beats_in_bar"))
        {
            s.beatsInBar = (int) args["beats_in_bar"];
            if (s.beatsInBar < 1 || s.beatsInBar > 32)
                return toolText ("beats_in_bar is 1 to 32.", true);
        }
        if (has ("sensitivity_db"))
        {
            const double db = (double) args["sensitivity_db"];
            if (! (db >= -60.0 && db <= 0.0))
                return toolText ("sensitivity_db is -60 to 0.", true);
            s.sensitivityDb = (float) db;
        }
        if (has ("free"))            s.free = (bool) args["free"];
        if (has ("once"))            s.once = (bool) args["once"];
        if (has ("start_on_sound"))  s.onSound = (bool) args["start_on_sound"];
        const bool on = has ("on") ? (bool) args["on"] : t->looper;
        StringArray turned;
        for (auto& k : kKnobs)
            if (has (k.id))
            {
                const double v = (double) args[k.id];
                if (! (v >= k.lo && v <= k.hi))
                    return toolText (String (k.id) + " is " + String (roundToInt (k.lo)) + " to " + String (roundToInt (k.hi)) + ".", true);
                turned.add (String (k.id) + " " + String (roundToInt (v)));
            }
        if (on == t->looper && s == t->loopSetup && turned.isEmpty())
            return toolText ("Nothing to change: give on, bars, beats_in_bar, free, once, start_on_sound, sensitivity_db, filter, echo, space or fade.", true);
        edit.commitUndoStep();
        edit.setLooper (*t, on);
        const bool settings = ! (s == t->loopSetup) || has ("on");
        t->loopSetup = s;
        const bool hadEffects = Engine::loopEffectsOf (*t) != nullptr;
        StringArray before;
        for (auto& k : kKnobs)
            if (has (k.id))
                before.add (String (k.id) + " " + String (roundToInt (k.lo + Engine::loopKnob (*t, k.id) * (k.hi - k.lo))));
        for (auto& k : kKnobs)
            if (has (k.id))
                engine.setLoopKnob (t, k.id, (float) (((double) args[k.id] - k.lo) / (k.hi - k.lo)), false);
        // A device's knobs aren't undo steps in Lathe. Only adding the device is.
        if (! turned.isEmpty() && ! settings)
        {
            const auto what = "Set " + turned.joinIntoString (", ") + " on " + q (t->name);
            if (! hadEffects)
                return done (what + ", which adds Loop Effects to it");
            edit.markDirty();
            status = "AI assistant: " + what;
            return toolText (what + ". Undo doesn't cover a device's knobs. Before: " + before.joinIntoString (", ") + ".");
        }
        return done (! on ? "Turned the looper off on " + q (t->name) : "Set the looper on " + q (t->name) + " to " + s.describe() + (turned.isEmpty() ? String() : ", " + turned.joinIntoString (", ")));
    }

    // Which loop.
    int row = has ("scene") ? (int) args["scene"] - 1 : st.row;
    if (has ("scene") && (row < 0 || row >= (int) edit.scenes.size()))
        return toolText ("There's no scene " + args["scene"].toString() + ".", true);
    auto* c = edit.slotClip (*t, row);
    if (! has ("scene"))
        for (int i = 0; (c == nullptr || ! c->isLoop()) && i < (int) edit.scenes.size(); ++i)
            if (auto* other = edit.slotClip (*t, i); other != nullptr && other->isLoop())
            {
                c = other;
                row = i;
            }
    if (c == nullptr || ! c->isLoop())
        return toolText (q (t->name) + " has no loop " + (has ("scene") ? "in scene " + args["scene"].toString() : String ("yet")) + ". Only the person can record one.", true);

    if (action == "play" || action == "stop")
    {
        engine.loopAction (t->id, action == "play" ? loops::Action::play : loops::Action::stop, row);
        status = "AI assistant: " + String (action == "play" ? "played" : "stopped") + " the loop on " + q (t->name);
        return toolText ((action == "play" ? "Playing the loop on " : "Stopped the loop on ") + q (t->name)
                         + (action == "play" ? " from the next point loops start on." : "."));
    }

    if (action == "split_layers")
    {
        const auto before = edit.rings().size();
        if (const auto why = engine.splitLoop (t->id, row); why.isNotEmpty())
            return toolText (why, true);
        StringArray names;
        const auto rings = edit.rings();
        for (size_t i = before; i < rings.size(); ++i)
            names.add (q (rings[i]->name));
        status = "AI assistant: split the layers of " + q (t->name);
        return toolText ("Split the loop on " + q (t->name) + ": its first layer stays there, and the others are on " + names.joinIntoString (", ") + ". In Lathe this is one undo step (Cmd/Ctrl+Z).");
    }
    if (action == "to_arrangement")
    {
        const double bar = has ("bar") ? (double) args["bar"] : toBar (edit.insertMarker);
        if (! (bar >= 1.0))
            return toolText ("bar is 1 or more.", true);
        int topTrack = 0, topRow = 0;
        const auto items = edit.slotItems ({ { t->id, row } }, topTrack, topRow);
        edit.commitUndoStep();
        if (edit.placeOnArrangement (items, topTrack, toBeats (bar)).empty())
            return toolText ("That couldn't be put on the arrangement.", true);
        return done ("Copied the loop on " + q (t->name) + " to the arrangement at bar " + String (rounded (bar, 0.01)));
    }
    if (action == "set_loop")
    {
        const bool half = has ("half_speed") ? (bool) args["half_speed"] : c->loop.half, reverse = has ("reverse") ? (bool) args["reverse"] : c->loop.reverse;
        const bool once = has ("once") ? (bool) args["once"] : ! c->launch.loop;
        if (half == c->loop.half && reverse == c->loop.reverse && once == ! c->launch.loop)
            return toolText ("Nothing to change: give half_speed, reverse or once.", true);
        edit.commitUndoStep();
        edit.setLoopSpeed (*c, half, reverse);
        c->launch.loop = ! once;
        return done ("Set the loop on " + q (t->name) + " to " + (half ? "half speed" : "normal speed") + (reverse ? ", backwards" : ", forwards") + (once ? ", once a tap" : ""));
    }
    if (action == "set_layer")
    {
        const int index = (int) args.getProperty ("layer", 0) - 1;
        if (index < 0 || index >= (int) c->layers.size())
            return toolText ("layer is 1 to " + String ((int) c->layers.size()) + ".", true);
        const auto which = "layer " + String (index + 1) + " of the loop on " + q (t->name);
        if ((bool) args.getProperty ("remove", false))
        {
            if (c->layers.size() < 2)
                return toolText ("That's the loop's only layer. Use clear to remove the loop.", true);
            edit.commitUndoStep();
            c->layers.erase (c->layers.begin() + index);
            edit.updateLoopClip (*c);
            return done ("Removed " + which);
        }
        const double gain = has ("gain_db") ? (double) args["gain_db"] : 0.0;
        if (! has ("gain_db") && ! has ("muted"))
            return toolText ("Give gain_db, muted or remove.", true);
        if (! (gain >= -60.0 && gain <= 12.0))
            return toolText ("gain_db is -60 to 12.", true);
        edit.commitUndoStep();
        auto& l = c->layers[(size_t) index];
        if (has ("gain_db"))
            l.gainDb = (float) gain;
        if (has ("muted"))
            l.muted = (bool) args["muted"];
        return done ("Changed " + which);
    }
    if (action == "clear")
    {
        edit.commitUndoStep();
        edit.clearSlot (*t, row);
        return done ("Cleared the loop on " + q (t->name));
    }

    // undo, redo: as the ring's own. The first recording stays (clear removes the loop).
    LoopLayer* target = nullptr;
    for (size_t i = 1; i < c->layers.size(); ++i)
        if (action == "undo" && ! c->layers[i].undone)
            target = &c->layers[i];
        else if (action == "redo" && c->layers[i].undone && target == nullptr)
            target = &c->layers[i];
    if (target == nullptr)
        return toolText (action == "undo" ? "That loop has no layer to undo (clear removes the whole loop)." : "There's no undone layer to bring back.", true);
    edit.commitUndoStep();
    target->undone = action == "undo";
    return done ((action == "undo" ? "Undid a layer on " : "Brought back a layer on ") + q (t->name));
}
} // namespace lathe::assistant
