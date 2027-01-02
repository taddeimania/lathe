#include "AssistantTools.h"
#include "../Engine/Stretch.h"
#include "Notation.h"
#include "../Model/MidiImport.h"
#include "../Model/AudioToMidi.h"
#include "../Model/MidiExport.h"
#include "../Engine/Mp3Writer.h"
#include "AssistantShared.h"
#include "../Devices/Device.h"
#include "../Devices/Sampler.h"
#include "../Devices/KeysSampler.h"
#include "../Model/DrumGrid.h"
#include "../Devices/Master/Loudness.h"
#include "MixAnalysis.h"
#include "../Compare/Compare.h"
#include "../Host/RemotePlugin.h"

#if JUCE_MAC
 #include <sys/sysctl.h>
#endif

namespace lathe::assistant
{
namespace
{
double rounded (double x, double step = 1.0e-4)   { return std::round (x / step) * step; }

var obj()   { return var (new DynamicObject()); }

void set (var& o, const char* key, const var& value)
{
    o.getDynamicObject()->setProperty (key, value);
}

String monitorName (int m)
{
    return m == (int) Monitor::in ? "in" : m == (int) Monitor::off ? "off" : "auto";
}

bool isGenerator (const PluginSlot& s)
{
    return s.instance != nullptr && s.instance->producesMidi();
}

/** The generator a MIDI track's own notes (clips, played notes) go into before its
    instrument, if one is switched on. */
const PluginSlot* activeGeneratorBeforeInstrument (const Track& t)
{
    for (auto& p : t.plugins)
    {
        if (p->instance == nullptr || p->bypassed.load())
            continue;
        if (isGenerator (*p))
            return p.get();
        if (p->isInstrument())
            return nullptr;
    }
    return nullptr;
}

const PluginSlot* soundingInstrument (const Track& t)
{
    for (auto& p : t.plugins)
        if (p->instance != nullptr && ! p->bypassed.load() && p->isInstrument())
            return p.get();
    return nullptr;
}

String dbText (float db)
{
    return db <= kSilenceDb ? String ("-inf dB") : String (db, 1) + " dB";
}
} // namespace

Tools::Tools (Edit& e, Engine& en) : edit (e), engine (en)
{
    loadPlugin = [this] (const PluginDescription& d, String& error) { return engine.makeSlot (d, {}, error); };
    copyPlugin = [this] (const PluginDescription& d, const MemoryBlock& state, bool separate)
    {
        String error;
        return engine.makeSlot (d, state, error, separate);
    };
}

//==============================================================================
var Tools::missingSummary (const missing::List& gone) const
{
    var o = obj();
    if (! gone.audio.empty())
    {
        Array<var> list;
        for (auto& a : gone.audio)
        {
            var f = obj();
            set (f, "file", a.file.getFileName());
            set (f, "expected_in", a.file.getParentDirectory().getFullPathName());
            set (f, "used_by", a.usedBy.joinIntoString (", "));
            list.add (f);
        }
        set (o, "audio_files", list);
    }
    if (! gone.plugins.empty())
    {
        Array<var> list;
        for (auto& p : gone.plugins)
        {
            var po = obj();
            set (po, "plugin", p.name);
            set (po, "maker", p.maker);
            set (po, "format", p.format);
            set (po, "tracks", p.tracks.joinIntoString (", "));
            list.add (po);
        }
        set (o, "plugins", list);
    }
    return o;
}

/** File > Missing Files and Plug-ins, as the person uses it. */
var Tools::missingFiles (const var& args, String& status)
{
    const auto action = args.getProperty ("action", "get").toString().trim().toLowerCase();
    if (! StringArray { "get", "search", "locate", "scan_plugins" }.contains (action))
        return toolText ("action is get, search, locate or scan_plugins.", true);

    auto gone = missing::find (edit);
    auto report = [this] (const String& first)
    {
        const auto now = missing::find (edit);
        return toolText (first + (now.empty() ? String ("Nothing is missing.") : "Missing now:\n" + JSON::toString (missingSummary (now), true, 4)));
    };
    if (action == "get")
        return report ({});
    if (action == "scan_plugins")
    {
        engine.getPluginHost().startScan (false);
        status = "Scanning for plug-ins";
        return toolText ("Scanning in the background. Missing plug-ins that turn up load into the song when it's done; get says what's still missing.");
    }
    if (gone.audio.empty())
        return toolText ("No audio files are missing. Nothing was changed.", true);

    auto path = [&args] (const char* key) -> File
    {
        const auto p = args.getProperty (key, {}).toString().trim();
        const auto full = p.startsWith ("~") ? File::getSpecialLocation (File::userHomeDirectory).getFullPathName() + p.substring (1) : p;
        return File::isAbsolutePath (full) ? File (full) : File();
    };

    std::map<String, File> sources;
    String notes;
    if (action == "search")
    {
        const auto folder = path ("folder");
        if (! folder.isDirectory())
            return toolText ("search needs a folder that's there, as a full path. Nothing was changed.", true);
        const auto giveUp = Time::getMillisecondCounter() + 10000;   // Lathe waits meanwhile
        auto found = missing::search (gone.audio, folder, [giveUp] { return Time::getMillisecondCounter() < giveUp; });
        sources = std::move (found.found);
        if (! found.unsure.isEmpty())
            notes << "Not sure about " << found.unsure.joinIntoString (", ") << ": there are different files with that name, or it's shorter than what the song plays. "
                     "Ask the person which file it is, then use locate.\n";
        if (found.stopped)
            notes << "The search stopped after 10 seconds: that folder is big, so there may be more. Try a smaller one.\n";
    }
    else
    {
        const auto name = args.getProperty ("file", {}).toString().trim();
        const auto with = path ("found_at");
        const missing::AudioFile* wanted = nullptr;
        int matches = 0;
        for (auto& a : gone.audio)
            if (a.file.getFileName().equalsIgnoreCase (name) || a.file.getFullPathName() == name)
            {
                wanted = &a;
                ++matches;
            }
        if (matches != 1)
            return toolText (matches == 0 ? "\"" + name + "\" isn't one of the missing files (get lists them). Nothing was changed."
                                          : "More than one missing file is called \"" + name + "\": give its full path (expected_in, then the name). Nothing was changed.", true);
        if (! with.existsAsFile())
            return toolText ("locate needs found_at: the full path of an audio file that's there. Nothing was changed.", true);
        sources[wanted->file.getFullPathName()] = with;
    }

    std::map<String, File> found;
    edit.ensureWorkDir();
    for (auto& [missingPath, source] : sources)
    {
        if (missing::playsInPlace (source, edit.workDir, edit.sampleRate))
        {
            found[missingPath] = source;
            continue;
        }
        String error;
        const auto copy = engine.getPool().importFile (source, edit.getAudioDir(), edit.sampleRate, error);
        if (copy.existsAsFile())
            found[missingPath] = copy;
        else
            notes << error << "\n";
    }
    if (found.empty())
    {
        if (action == "locate")
            return toolText (notes + "Nothing was changed.", true);
        return report ("None of them turned up there. " + notes);
    }

    engine.useFoundFiles (found);
    String text;
    for (auto& [missingPath, file] : found)
        text << "- " << File (missingPath).getFileName() << ": from " << sources[missingPath].getFullPathName()
             << (file == sources[missingPath] ? "" : " (copied into the song's Audio folder)") << "\n";
    status = "Found " + String ((int) found.size()) + (found.size() == 1 ? " missing audio file" : " missing audio files");
    return report ("Found:\n" + text + notes + (edit.dirty ? "Not an undo step. Save the song to keep it.\n" : "Not an undo step.\n"));
}

//==============================================================================
var Tools::call (const String& name, const var& args, String& status)
{
    if (isLongTool (name))   // they play for a while: Service::callLongTool runs them (startLongTool)
        return toolText (name + " has to run through Lathe's assistant connection.", true);
    if (name == "describe_session")
        return toolText (JSON::toString (describeSession(), true, 4));

    if (name == "describe_track")
    {
        auto t = findTrack (args.getProperty ("track", {}));
        if (t == nullptr)
            return toolText ("No track called \"" + args.getProperty ("track", {}).toString() + "\". describe_session lists them.", true);
        return toolText (JSON::toString (describeTrack (*t), true, 4));
    }

    if (name == "get_notes")
        return getNotes (args);
    if (name == "notation_guide")
        return toolText (notation::guide());
    if (name == "write_notes")
        return writeNotes (args, status);
    if (name == "import_midi")
        return importMidi (args, status);
    if (name == "convert_to_midi")
        return convertToMidi (args, status);
    if (name == "clip_tempo_pitch")
        return clipTempoPitch (args, status);
    if (name == "export_midi")
        return exportMidi (args, status);
    if (name == "play")
        return play (args, status);
    if (name == "stop")
        return stop (status);
    if (name == "set_loop")
        return setLoop (args, status);
    if (name == "list_plugins")
        return listPlugins (args);
    if (name == "favourite_plugin")
        return favouritePlugin (args, status);
    if (name == "edit_session")
        return editSession (args, status);
    if (name == "new_project")
        return newProject (args, status);
    if (name == "open_project")
        return openProject (args, status);
    if (name == "save_project")
        return saveProject (args, status);
    if (name == "get_plugin_params")
        return getPluginParams (args);
    if (name == "set_plugin_params")
        return setPluginParams (args, status);
    if (name == "drum_sampler")
        return drumSampler (args, status);
    if (name == "keys_sampler")
        return keysSampler (args, status);
    if (name == "drum_pattern")
        return drumPattern (args, status);
    if (name == "getting_started")
        return gettingStarted (args, status);
    if (name == "launch_view")
        return session (args, status);
    if (name == "looper")
        return looper (args, status);
    if (name == "controller_map")
        return controllerMap (args, status);
    if (name == "range")
        return rangeTool (args, status);
    if (name == "missing_files")
        return missingFiles (args, status);

    return toolText ("Unknown tool: " + name, true);
}

var Tools::gettingStarted (const var& args, String& status)
{
    if (! project.gettingStarted)
        return toolText ("Getting Started isn't available here.", true);
    const auto action = args.getProperty ("action", "status").toString().trim().toLowerCase();
    const auto step = args.getProperty ("step", {}).toString().trim().toLowerCase();
    if (! StringArray { "status", "show", "hide", "show_me" }.contains (action))
        return toolText ("action is status, show, hide or show_me.", true);
    if (action == "show_me" && step.isEmpty())
        return toolText ("show_me needs a step: played, interface, recorded, exported or shared.", true);
    String error;
    const auto result = project.gettingStarted (action, step, error);
    if (error.isNotEmpty())
        return toolText (error, true);
    if (action == "show")      status = "Showed the Getting Started checklist";
    else if (action == "hide") status = "Closed the Getting Started checklist";
    else if (action == "show_me") status = "Pointed at how to do \"" + result.getProperty ("pointedAt", step).toString() + "\"";
    return toolText (JSON::toString (result, true, 4));
}

std::shared_ptr<Track> Tools::findTrack (const var& key) const
{
    auto byId = [this] (int id) { return edit.findTrack (id); };

    if (key.isInt() || key.isInt64() || key.isDouble())
        return byId ((int) key);

    const auto s = key.toString().trim();
    if (s.isEmpty())
        return {};
    if (s.equalsIgnoreCase ("master"))
        return edit.master;

    for (auto* list : { &edit.tracks, &edit.buses })
        for (auto& t : *list)
            if (t->name.equalsIgnoreCase (s))
                return t;

    if (s.containsOnly ("0123456789"))
        return byId (s.getIntValue());
    return {};
}

//==============================================================================
String Tools::describeInput (const Track& t) const
{
    if (t.input.isTrack())
    {
        auto src = edit.findTrack (t.input.track);
        return "from track \"" + (src != nullptr ? src->name : String ("(deleted)")) + "\"";
    }
    if (t.isMidi())
    {
        if (t.midiInput == "None")
            return "none";
        return (t.midiInput == "All" ? String ("all MIDI inputs") : "MIDI device \"" + t.midiInput + "\"")
             + (t.midiInputChannel > 0 ? ", channel " + String (t.midiInputChannel) + " only" : String (", all channels"));
    }
    if (t.isAudio())
    {
        if (t.input.channel < 0)
            return "none";
        const auto names = engine.getInputChannelNames();
        const bool available = t.input.channel + (t.input.stereo ? 1 : 0) < names.size();
        return "interface input " + String (t.input.channel + 1) + (t.input.stereo ? "+" + String (t.input.channel + 2) : String())
               + (available ? String() : " (not available on the current interface)");
    }
    return {};
}

String Tools::describeOutput (const Track& t) const
{
    switch (t.output.kind)
    {
        case OutputRoute::Kind::bus:
        {
            auto b = edit.findTrack (t.output.busId);
            return "return \"" + (b != nullptr ? b->name : String ("(deleted)")) + "\"";
        }
        case OutputRoute::Kind::hardware:
            return "interface output " + String (t.output.channel + 1) + (t.output.stereo ? "+" + String (t.output.channel + 2) : String());
        case OutputRoute::Kind::master:
        default:
            return "master";
    }
}

var Tools::pluginList (const Track& t) const
{
    Array<var> list;
    for (size_t i = 0; i < t.plugins.size(); ++i)
    {
        auto& p = *t.plugins[i];
        var o = obj();
        set (o, "position", (int) i + 1);
        set (o, "name", p.getName());
        set (o, "maker", p.description.manufacturerName);
        set (o, "role", p.isMissing() ? "missing (not installed or not scanned)"
                        : isGenerator (p) ? (p.isInstrument() ? "note generator (also makes sound)" : "note generator")
                        : p.isInstrument() ? "instrument" : "effect");
        set (o, "bypassed", p.bypassed.load());
        if (p.separate)
        {
            auto* remote = dynamic_cast<RemotePluginInstance*> (p.instance.get());
            set (o, "runs_separately", remote != nullptr && remote->hasStopped()
                                           ? String ("yes, but it stopped working (silent until the person restarts it)")
                                           : String ("yes (its own process, so a crash can't take Lathe down)"));
        }
        list.add (o);
    }
    return list;
}

var Tools::trackSummary (const Track& t) const
{
    var o = obj();
    set (o, "id", t.id);
    set (o, "name", t.name);
    set (o, "kind", Edit::trackKindToString (t.kind));
    if (t.holdsClips())
    {
        set (o, "input", describeInput (t));
        set (o, "monitoring", monitorName (t.monitor.load()));
        set (o, "armed", t.arm.load());
    }
    set (o, "output", t.isMaster() ? String ("interface") : describeOutput (t));
    set (o, "muted", t.isMaster() ? t.mute.load() : edit.isEffectivelyMuted (t));
    if (! t.isMaster())
        set (o, "soloed", edit.isEffectivelySoloed (t));
    set (o, "volume_db", rounded (t.volumeDb.load(), 0.1));
    set (o, "pan", rounded (t.pan.load(), 0.01));
    set (o, "plugins", pluginList (t));
    if (t.holdsClips())
        set (o, "clips", (int) t.clips.size());
    if (auto g = edit.findGroup (t.groupId))
        set (o, "group", g->name);
    if (auto a = automationOf (t, false); ! a.isVoid())
        set (o, "automation", a);
    if (! t.keys.empty())
    {
        // Its own key changes (from its first one on; before that it follows the song's).
        Array<var> list;
        for (auto& k : t.keys)
        {
            var ko = obj();
            set (ko, "bar", rounded (toBar (k.beat), 0.01));
            set (ko, "key", keys::keyName (k));
            list.add (ko);
        }
        set (o, "own_keys", list);
    }
    return o;
}

var Tools::describeSession() const
{
    var o = obj();
    set (o, "project", edit.getName());
    set (o, "file", edit.projectFile != File() ? var (edit.projectFile.getFullPathName()) : var());
    if (edit.isAway())
        set (o, "disk_gone", "The disk or folder the song is on is gone, so its audio is silent and it can't be saved there. Its changes are "
                             "kept on this computer until it's back. save_project with a new name keeps the song in the projects folder.");
    set (o, "unsaved_changes", edit.dirty);
    set (o, "tempo_bpm", rounded (edit.tempoAt (engine.getHereBeats()), 0.01));
    if (edit.tempoLane.hasContent())
    {
        // tempo_bpm is the tempo at the playhead; these are all of the song's.
        Array<var> list;
        for (auto& p : edit.tempoLane.points)
        {
            var po = obj();
            set (po, "bar", rounded (toBar (p.beat), 0.01));
            set (po, "bpm", rounded (p.value, 0.01));
            set (po, "shape", p.shape == AutoShape::step ? "step" : p.shape == AutoShape::curve ? "curve" : "straight");
            if (p.shape == AutoShape::curve)
                set (po, "bend", rounded (p.tension, 0.01));
            list.add (po);
        }
        set (o, "tempo_changes", list);
        if (! edit.tempoLane.on)
            set (o, "tempo_changes_on", false);   // the song plays at its single tempo
    }
    set (o, "time_signature", String (edit.timeSigNum) + "/" + String (edit.timeSigDen));
    set (o, "project_sample_rate", edit.sampleRate);
    if (! edit.keys.empty())
    {
        Array<var> list;
        for (auto& k : edit.keys)
        {
            var ko = obj();
            set (ko, "bar", rounded (toBar (k.beat), 0.01));
            set (ko, "key", keys::keyName (k));
            list.add (ko);
        }
        set (o, "keys", list);
    }

    var transport = obj();
    set (transport, "playing", engine.isPlaying());
    set (transport, "recording", engine.isRecording());
    if (engine.isRecordingLaunches())
        set (transport, "recording_launches", true);   // what's launched goes onto the arrangement
    set (transport, "counting_in", engine.isCountingIn());
    set (transport, "position_bar", rounded (toBar (engine.getPlayheadBeats()), 0.01));
    set (transport, "insert_marker_bar", rounded (toBar (edit.insertMarker), 0.01));
    set (transport, "metronome", engine.metronomeOn.load());
    var loop = obj();
    set (loop, "on", edit.loopEnabled);
    set (loop, "from_bar", rounded (toBar (edit.loopStart), 0.01));
    set (loop, "to_bar", rounded (toBar (edit.loopEnd), 0.01));
    set (transport, "loop", loop);
    if (const double at = engine.getAutoStopBeats(); at >= 0.0)
        set (transport, "stops_at_bar", rounded (toBar (at), 0.01));
    if (const int passes = engine.getLoopPassesLeft(); passes > 0)
        set (transport, "loop_passes_left", passes);
    set (o, "transport", transport);

    var device = obj();
    auto* d = engine.deviceManager.getCurrentAudioDevice();
    set (device, "name", d != nullptr ? d->getName() : String ("none"));
    set (device, "sample_rate", engine.getSampleRate());
    set (o, "audio_device", device);

    set (o, "song_length_bars", rounded (edit.getEndBeat() / edit.beatsPerBar(), 0.01));

    Array<var> tracks, returns, groups;
    for (auto& t : edit.tracks)
        tracks.add (trackSummary (*t));
    for (auto& t : edit.buses)
        returns.add (trackSummary (*t));
    for (auto& g : edit.groups)
    {
        var go = obj();
        set (go, "name", g->name);
        StringArray members;
        for (auto& m : edit.groupMembers (g->id))
            members.add (m->name);
        set (go, "tracks", members.joinIntoString (", "));
        set (go, "muted", g->mute.load());
        set (go, "soloed", g->solo.load());
        groups.add (go);
    }
    set (o, "tracks", tracks);
    set (o, "returns", returns);
    if (edit.master != nullptr)
        set (o, "master", trackSummary (*edit.master));
    if (! groups.isEmpty())
        set (o, "groups", groups);
    if (auto sessionView = sessionSummary(); ! sessionView.isVoid())
        set (o, "launch_view", sessionView);
    if (auto loops = looperSummary(); ! loops.isVoid())
        set (o, "looper", loops);
    if (auto list = surfacesSummary(); list.size() > 0)
        set (o, "control_surfaces", list);
    if (! edit.songMappings.empty())
        set (o, "song_mappings", songMappingsSummary());

    if (const auto gone = missing::find (edit); ! gone.empty())
        set (o, "missing", missingSummary (gone));   // the missing_files tool

    Array<var> problems;
    for (auto& p : findProblems())
        problems.add (p);
    set (o, "possible_problems", problems);
    return o;
}

var Tools::automationOf (const Track& t, bool full) const
{
    StringArray brief;
    Array<var> lanes;
    for (auto& l : t.automation)
    {
        if (l.isKnown() && ! l.hasContent())
            continue;
        String name = l.isKnown() ? edit.laneName (l.target).toLowerCase() : String ("a lane from a newer Lathe");
        if (l.target.kind == AutoKind::send)
            if (auto bus = edit.findTrackByUid (l.target.bus))
                name = "send to " + bus->name;
        if (l.target.kind == AutoKind::param)
            name = "plugin:" + edit.laneName (t, l.target).replace (String::fromUTF8 (" \xe2\x80\xba "), "/");
        const String state = ! l.isKnown() ? "kept, can't play here"
                           : ! l.on ? "off"
                           : edit.isOverridden (t, l.target) ? "overridden (the person moved the control, so it plays as they set it)"
                           : (l.target.kind == AutoKind::send && edit.sendFor (t, l.target) == nullptr) ? "no send to that return"
                           : (l.target.kind == AutoKind::param && Edit::pluginFor (t, l.target) == nullptr) ? "its plug-in isn't on the track"
                           : (l.target.kind == AutoKind::param && Edit::parameterFor (t, l.target) == nullptr) ? "its plug-in or parameter is missing here"
                           : "playing";
        if (! l.isKnown())
        {
            brief.add (name);
            if (full)
            {
                var lo = obj();
                set (lo, "lane", name);
                set (lo, "state", state);
                lanes.add (lo);
            }
            continue;
        }
        const auto& pts = l.points;
        double from = pts.empty() ? 1.0e12 : pts.front().beat, to = pts.empty() ? 0.0 : pts.back().beat;
        for (auto& r : l.lfos)
        {
            from = jmin (from, r.start);
            to = jmax (to, r.end);
        }
        const int nl = (int) l.lfos.size();
        brief.add (name + " (" + String ((int) pts.size()) + (pts.size() == 1 ? " point" : " points")
                   + (nl > 0 ? ", " + String (nl) + (nl == 1 ? " LFO" : " LFOs") : String()) + ", bars "
                   + barText (from) + " to " + barText (to) + (state == "playing" ? String() : ", " + state.upToFirstOccurrenceOf (" (", false, false)) + ")");
        if (! full)
            continue;

        var lo = obj();
        set (lo, "lane", name);
        set (lo, "state", state);
        set (lo, "from_bar", rounded (toBar (from), 0.01));
        set (lo, "to_bar", rounded (toBar (to), 0.01));
        if (nl > 0)
        {
            // LFO regions: a waveform riding on the line (set_lfo changes them).
            Array<var> regions;
            for (int i = 0; i < nl; ++i)
            {
                const auto& r = l.lfos[(size_t) i];
                var ro = obj();
                set (ro, "lfo", i + 1);
                set (ro, "from_bar", rounded (toBar (r.start), 0.001));
                set (ro, "to_bar", rounded (toBar (r.end), 0.001));
                set (ro, "wave", automation::lfoShapeId (r.shape));
                set (ro, "rate", automation::lfoRateText (r));
                set (ro, "depth", String (roundToInt (r.depth * 100.0f)) + "%");
                set (ro, "direction", automation::lfoDirectionId (r.direction));
                if (! exactlyEqual (r.phase, 0.0f))
                    set (ro, "phase_degrees", roundToInt (r.phase * 360.0f) % 360);
                if (r.shape == LfoShape::square)
                    set (ro, "width", String (roundToInt (r.width * 100.0f)) + "%");
                if (r.shape == LfoShape::randomSteps || r.shape == LfoShape::smoothRandom)
                    set (ro, "seed", (int64) r.seed);
                regions.add (ro);
            }
            set (lo, "lfos", regions);
        }
        auto pointVar = [&] (const AutoPoint& p)
        {
            var po = obj();
            set (po, "bar", rounded (toBar (p.beat), 0.001));
            set (po, "value", edit.formatLaneValue (t, l.target, p.value));
            if (p.shape == AutoShape::step && ! automation::isDiscrete (l.target))
                set (po, "shape", "step");
            else if (p.shape == AutoShape::curve)
            {
                set (po, "shape", "curve");
                set (po, "bend", rounded (p.tension, 0.01));
            }
            return po;
        };
        if (pts.size() <= 64)
        {
            Array<var> list;
            for (auto& p : pts)
                list.add (pointVar (p));
            set (lo, "points", list);
        }
        else
        {
            // A long ride: the shape of it, and the first and last points.
            float lo_ = automation::maxValue (l.target.kind), hi = automation::minValue (l.target.kind);
            for (auto& p : pts)
            {
                lo_ = jmin (lo_, p.value);
                hi = jmax (hi, p.value);
            }
            set (lo, "points_count", (int) pts.size());
            set (lo, "lowest", edit.formatLaneValue (t, l.target, lo_));
            set (lo, "highest", edit.formatLaneValue (t, l.target, hi));
            Array<var> ends { pointVar (pts.front()), pointVar (pts.back()) };
            set (lo, "first_and_last_points", ends);
            set (lo, "note", "Over 64 points, so they aren't all listed. set_automation with from_bar and to_bar replaces part of it.");
        }
        lanes.add (lo);
    }
    if (full)
        return lanes.isEmpty() ? var() : var (lanes);
    return brief.isEmpty() ? var() : var (brief.joinIntoString ("; "));
}

var Tools::describeTrack (const Track& t) const
{
    auto o = trackSummary (t);
    // A Drum Sampler's pads, or a Keys Sampler's sample: what's on it, and how it's set.
    if (auto* list = o["plugins"].getArray())
    {
        for (size_t i = 0; i < t.plugins.size() && (int) i < list->size(); ++i)
        {
            if (auto* d = dynamic_cast<devices::DrumSampler*> (t.plugins[i]->instance.get()))
            {
                var entry = list->getReference ((int) i);
                set (entry, "drum_sampler", describeDrumSampler (*d));
            }
            else if (auto* k = dynamic_cast<devices::KeysSampler*> (t.plugins[i]->instance.get()))
            {
                var entry = list->getReference ((int) i);
                set (entry, "keys_sampler", describeKeysSampler (*k));
            }
        }
    }
    if (auto a = automationOf (t, true); ! a.isVoid())
        set (o, "automation", a);

    if (t.isMidi())
    {
        set (o, "midi_channel", t.midiChannel);
        set (o, "midi_input_channel", t.midiInputChannel > 0 ? var (t.midiInputChannel) : var ("all"));
        set (o, "midi_output", t.midiOutput.isNotEmpty() ? t.midiOutput : String ("none"));
        // Which editor its clips open in (drum_pattern set_view changes it).
        set (o, "note_editor", t.effectiveNoteView() == NoteView::drums ? "drum_sequencer" : "piano_roll");
        if (! t.mutedPitches.empty() || ! t.soloPitches.empty())
            set (o, "lanes_muted_while_editing", true);
    }

    Array<var> sends;
    for (auto& s : t.sends)
    {
        if (s->levelDb.load() <= kSilenceDb)
            continue;
        auto b = edit.findTrack (s->busId);
        var so = obj();
        set (so, "to", b != nullptr ? b->name : String ("(deleted)"));
        set (so, "level_db", rounded (s->levelDb.load(), 0.1));
        set (so, "pre_fader", s->preFader.load());
        sends.add (so);
    }
    set (o, "sends", sends);

    var eq = obj();
    set (eq, "on", t.eq.enabled.load());
    StringArray active;
    for (int i = 0; i < ChannelEq::numBands; ++i)
    {
        auto& b = t.eq.bands[i];
        if (! b.isActive())
            continue;
        String d = ChannelEq::bandName (i) + " " + String (roundToInt (b.freq.load())) + " Hz";
        if (b.hasGain())
            d << " " << (b.gainDb.load() >= 0 ? "+" : "") << String (b.gainDb.load(), 1) << " dB";
        active.add (d);
    }
    set (eq, "bands", active.isEmpty() ? String ("flat") : active.joinIntoString ("; "));
    {
        const int at = t.eqIndex();
        set (eq, "position", at >= (int) t.plugins.size() ? String ("after the plug-ins")
                             : at == 0 ? String ("before the plug-ins")
                                       : "before " + t.plugins[(size_t) at]->getName());
    }
    set (o, "eq", eq);

    // Who takes this track's notes or sound as their input.
    StringArray feeds;
    for (auto& other : edit.tracks)
        if (other->input.isTrack() && other->input.track == t.id)
            feeds.add (other->name);
    if (! feeds.isEmpty())
        set (o, "feeds", feeds.joinIntoString (", "));

    Array<var> clips;
    for (auto& c : t.clips)
    {
        var co = obj();
        set (co, "id", c.id);
        set (co, "name", c.name);
        set (co, "start_bar", rounded (toBar (c.start)));
        set (co, "end_bar", rounded (toBar (c.end())));
        set (co, "length_beats", rounded (c.length));
        if (c.kind == ClipKind::midi)
        {
            int count = 0, lo = 128, hi = -1;
            for (auto& n : c.notes)
                if (n.start < c.length)
                {
                    ++count;
                    lo = jmin (lo, n.pitch);
                    hi = jmax (hi, n.pitch);
                }
            set (co, "notes", count);
            if (count > 0)
                set (co, "range", MidiMessage::getMidiNoteName (lo, true, true, 3) + "-" + MidiMessage::getMidiNoteName (hi, true, true, 3));
            if (! c.events.empty())
                set (co, "controller_events", (int) c.events.size());
        }
        else
        {
            set (co, "file", c.file.getFileName());
            if (! c.file.existsAsFile())
                set (co, "file_missing", true);   // silent: the missing_files tool
            set (co, "gain_db", rounded (c.gainDb, 0.1));
            if (c.hasTempoPitch())   // clip_tempo_pitch: its own tempo, pitch and key
                set (co, "tempo_pitch", tempoPitchOf (t, c));
        }
        clips.add (co);
    }
    set (o, "clip_list", clips);
    if (auto slots = slotsOf (t); ! slots.isVoid())
    {
        set (o, "launch_clips", slots);
        const auto st = engine.getSessionStatus (t.id);
        if (st.playing >= 0)
            set (o, "launch_plays", "scene " + String (st.playing + 1) + " (" + edit.sceneName (st.playing) + ")");
        if (engine.isRecordingLaunches())
        {
            bool anyArmed = false;
            for (auto& other : edit.tracks)
                anyArmed = anyArmed || other->arm.load();
            set (o, "launch_recording", t.arm.load() || ! anyArmed
                     ? "Lathe is recording: what this track's launch clips play goes onto its arrangement when the recording stops"
                       + String (t.arm.load() ? " (if none are launched on it, it records its input instead)." : ".")
                     : "Lathe is recording the armed tracks; this one isn't armed, so its launch clips just play along.");
        }
    }
    return o;
}

StringArray Tools::findProblems() const
{
    StringArray out;

    if (engine.getSampleRate() <= 0.0)
        out.add ("No audio device is running, so nothing can be heard (Options > Audio / MIDI Settings).");

    if (edit.master != nullptr)
    {
        if (edit.master->mute.load())
            out.add ("The master is muted.");
        else if (edit.master->volumeDb.load() <= kSilenceDb)
            out.add ("The master fader is all the way down.");
    }

    StringArray soloed;
    for (auto& t : edit.tracks)
        if (edit.isEffectivelySoloed (*t))
            soloed.add (t->name);
    if (! soloed.isEmpty())
        out.add ("Only soloed tracks are heard: " + soloed.joinIntoString (", ") + ".");

    for (auto& tp : edit.tracks)
    {
        auto& t = *tp;
        const auto quoted = "\"" + t.name + "\"";

        if (engine.getSessionStatus (t.id).overriding)
            out.add (quoted + " is playing launch clips, so its arrangement is silent until Back to Arrangement (launch_view launch back_to_arrangement).");

        if (t.mute.load())
            out.add (quoted + " is muted.");
        else if (auto g = edit.findGroup (t.groupId); g != nullptr && g->mute.load())
            out.add (quoted + " is muted by its group \"" + g->name + "\".");

        if (t.volumeDb.load() <= kSilenceDb)
            out.add (quoted + "'s fader is all the way down.");

        if (t.output.kind == OutputRoute::Kind::bus)
            if (auto b = edit.findTrack (t.output.busId); b != nullptr && b->mute.load())
                out.add (quoted + " plays through the return \"" + b->name + "\", which is muted.");

        for (auto& p : t.plugins)
            if (p->isMissing())
                out.add (quoted + ": the plug-in " + p->getName() + " isn't installed (or hasn't been scanned), so it's skipped.");

        if (t.input.isTrack())
        {
            auto src = edit.findTrack (t.input.track);
            const auto from = src != nullptr ? "\"" + src->name + "\"" : String ("a deleted track");
            const int mon = t.monitor.load();
            if (mon == (int) Monitor::off)
                out.add (quoted + " takes its input from " + from + ", but its monitoring is Off, so it never plays it.");
            else if (mon == (int) Monitor::automatic && ! t.arm.load())
                out.add (quoted + " takes its input from " + from + ", but only plays it while armed (or with monitoring set to In).");
        }

        if (t.isMidi())
        {
            if (auto* gen = activeGeneratorBeforeInstrument (t); gen != nullptr && ! t.clips.empty())
                out.add (quoted + "'s clips go into " + gen->getName() + " before anything else. A generator that only plays its "
                         "own notes (most do) hides the clips: bypass " + gen->getName() + " to hear them.");

            bool feedsAnother = false;
            for (auto& other : edit.tracks)
                feedsAnother = feedsAnother || (other->input.isTrack() && other->input.track == t.id);

            if (soundingInstrument (t) == nullptr && t.midiOutput.isEmpty() && ! feedsAnother)
            {
                bool bypassedInstrument = false;
                for (auto& p : t.plugins)
                    bypassedInstrument = bypassedInstrument || (p->isInstrument() && p->bypassed.load());
                out.add (quoted + (bypassedInstrument ? "'s instrument is bypassed" : " has no instrument")
                         + " (and doesn't feed another track or a MIDI output), so it makes no sound.");
            }
        }
    }

    for (auto& b : edit.buses)
        if (b->mute.load())
            out.add ("The return \"" + b->name + "\" is muted.");

    return out;
}

//==============================================================================
var Tools::getNotes (const var& args) const
{
    auto t = findTrack (args.getProperty ("track", {}));
    if (t == nullptr)
        return toolText ("No track called \"" + args.getProperty ("track", {}).toString() + "\". describe_session lists them.", true);
    if (! t->isMidi())
        return toolText ("\"" + t->name + "\" is " + Edit::trackKindToString (t->kind) + " track; only MIDI tracks have notes.", true);

    const bool oneClip = args.hasProperty ("clip") && ! args["clip"].isVoid();
    const int clipId = oneClip ? (int) args["clip"] : -1;
    const auto* only = oneClip ? t->findAnyClip (clipId) : nullptr;   // a launch clip counts too
    if (oneClip && only == nullptr)
        return toolText ("\"" + t->name + "\" has no clip " + String (clipId) + ". describe_track lists its clips.", true);

    const double from = args.hasProperty ("from_bar") ? toBeats ((double) args["from_bar"]) : -1.0e9;
    const double to = args.hasProperty ("to_bar") ? toBeats ((double) args["to_bar"]) : 1.0e9;

    struct Row { double beat; const Note* n; int clip; };
    std::vector<Row> rows;
    std::vector<const Clip*> clips;
    if (only != nullptr)
        clips.push_back (only);
    else
        for (auto& c : t->clips)
            clips.push_back (&c);
    for (auto* clip : clips)
    {
        auto& c = *clip;
        if (c.kind != ClipKind::midi)
            continue;
        for (auto& n : c.notes)
        {
            const double beat = c.start + n.start;
            if (n.start < c.length && beat >= from - 1.0e-9 && beat < to)
                rows.push_back ({ beat, &n, c.id });
        }
    }
    std::stable_sort (rows.begin(), rows.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });

    const auto format = args.getProperty ("format", "pattern").toString().trim().toLowerCase();
    if (format != "pattern" && format != "list")
        return toolText ("format is \"pattern\" or \"list\".", true);
    if (format == "pattern")
    {
        // Whole bars: from the bar of the first note (or from_bar, or the clip's start) to the end of
        // the bar of the last one (or to_bar, or the clip's end).
        const double bpb = edit.beatsPerBar();
        auto barFloor = [bpb] (double beat) { return std::floor (beat / bpb + 1.0e-9) * bpb; };
        auto barCeil  = [bpb] (double beat) { return std::ceil (beat / bpb - 1.0e-9) * bpb; };
        double first = 0.0, last = bpb;
        if (const auto* c = only)
        {
            first = c->start;
            last = c->end();
        }
        else if (! rows.empty())
        {
            first = rows.front().beat;
            last = rows.back().beat + 1.0e-6;
        }
        const double rangeFrom = barFloor (args.hasProperty ("from_bar") ? from : first);
        const double rangeTo = jmax (rangeFrom + bpb, barCeil (args.hasProperty ("to_bar") ? to : last));
        std::vector<notation::Note> list;
        for (auto& r : rows)
            if (r.beat >= rangeFrom - 1.0e-9 && r.beat < rangeTo - 1.0e-9)
                list.push_back ({ r.n->pitch, r.beat - rangeFrom, r.n->length, jlimit (1, 127, roundToInt (r.n->velocity * 127.0f)) });

        const auto* inst = soundingInstrument (*t);
        const bool drums = inst != nullptr && inst->getName().containsIgnoreCase ("drum");
        notation::Context nc { bpb, edit.tempoAt (rangeFrom), rangeTo - rangeFrom };
        String text;
        text << "# \"" << t->name << "\", bars " << barText (rangeFrom) << " to " << barText (rangeTo) << " ("
             << edit.timeSigNum << "/" << edit.timeSigDen << ", " << edit.tempoText (rangeFrom, rangeTo)
             << " BPM), " << (int) list.size() << (list.size() == 1 ? " note" : " notes")
             << ". Lines loop to fill the bars. ";
        if (oneClip && t->isSlotClip (clipId))
            text << "It's a launch clip: launch_view set_clip on its slot with this pattern and length_bars "
                 << String (rounded ((rangeTo - rangeFrom) / bpb, 0.001)) << " gives the same notes.\n";
        else
            text << "write_notes from_bar " << barText (rangeFrom) << ", to_bar "
                 << barText (rangeTo) << " with this pattern gives the same notes.\n";
        int byChance = 0;
        for (auto& r : rows)
            byChance += r.beat >= rangeFrom - 1.0e-9 && r.beat < rangeTo - 1.0e-9 && r.n->chance < 1.0f ? 1 : 0;
        if (byChance > 0)
            text << "# " << byChance << (byChance == 1 ? " note plays" : " notes play") << " by chance, which this notation doesn't show: "
                 "drum_pattern (or format list) shows them. Written back as a pattern, they'd play every time.\n";
        if (list.empty())
            text << "# No notes in these bars.";
        else
            text << notation::format (list, nc, drums);
        return toolText (text);
    }

    constexpr size_t limit = 2000;
    Array<var> notes;
    for (size_t i = 0; i < rows.size() && i < limit; ++i)
    {
        auto& r = rows[i];
        var n = obj();
        set (n, "pitch", r.n->pitch);
        set (n, "name", MidiMessage::getMidiNoteName (r.n->pitch, true, true, 3));
        set (n, "start_bar", rounded (toBar (r.beat)));
        set (n, "start_beat", rounded (r.beat));
        set (n, "length_beats", rounded (r.n->length));
        set (n, "velocity", jlimit (1, 127, roundToInt (r.n->velocity * 127.0f)));
        if (r.n->chance < 1.0f)
            set (n, "chance", roundToInt (r.n->chance * 100.0f));   // % of the times it comes round
        set (n, "clip", r.clip);
        notes.add (n);
    }

    var o = obj();
    set (o, "track", t->name);
    set (o, "time_signature", String (edit.timeSigNum) + "/" + String (edit.timeSigDen));
    set (o, "total", (int) rows.size());
    if (rows.size() > limit)
        set (o, "truncated", "Only the first " + String ((int) limit) + " notes are listed. Ask for fewer bars or one clip.");
    set (o, "notes", notes);
    return toolText (JSON::toString (o, true, 4));
}

namespace
{
/** 60, "60", "C3", "F#2", "Bb-1" (C3 = middle C, as in Lathe). -1 if it isn't one. */
int parsePitch (const var& v)
{
    if (v.isInt() || v.isInt64() || v.isDouble())
    {
        const double d = (double) v;
        return std::abs (d - std::round (d)) < 1.0e-9 && d >= 0.0 && d <= 127.0 ? (int) std::round (d) : -1;
    }
    auto s = v.toString().trim().removeCharacters (" ");
    if (s.isEmpty())
        return -1;
    if (s.containsOnly ("0123456789"))
        return s.getIntValue() <= 127 ? s.getIntValue() : -1;

    static const int semis[] { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
    const auto letter = CharacterFunctions::toUpperCase (s[0]);
    if (letter < 'A' || letter > 'G')
        return -1;
    int pitch = semis[letter - 'A'];
    int i = 1;
    for (; i < s.length() && (s[i] == '#' || s[i] == 'b'); ++i)
        pitch += s[i] == '#' ? 1 : -1;
    const auto octave = s.substring (i);
    if (octave.isEmpty() || ! octave.trimCharactersAtStart ("-").containsOnly ("0123456789"))
        return -1;
    pitch += (octave.getIntValue() + 2) * 12;
    return pitch >= 0 && pitch <= 127 ? pitch : -1;
}
} // namespace

var Tools::writeNotes (const var& args, String& status)
{
    auto t = findTrack (args.getProperty ("track", {}));
    if (t == nullptr)
        return toolText ("No track called \"" + args.getProperty ("track", {}).toString() + "\". describe_session lists them.", true);
    if (! t->isMidi())
        return toolText (("\"" + t->name + "\"") + " is " + Edit::trackKindToString (t->kind) + " track; only MIDI tracks have notes.", true);
    if (engine.isRecording() || engine.isCountingIn())
        return toolText ("Lathe is recording. Stop first (the stop tool keeps the take).", true);

    const double fromBar = (double) args.getProperty ("from_bar", 0.0), toBar_ = (double) args.getProperty ("to_bar", 0.0);
    if (! (fromBar >= 1.0) || ! (toBar_ > fromBar) || toBar_ > 100000.0)
        return toolText ("from_bar must be 1 or more, and to_bar after it.", true);
    const int repeat = (int) args.getProperty ("repeat", 1);
    if (repeat < 1 || repeat > 256)
        return toolText ("repeat must be 1 to 256.", true);
    const auto mode = args.getProperty ("mode", "replace").toString().trim().toLowerCase();
    if (mode != "replace" && mode != "add")
        return toolText ("mode is \"replace\" or \"add\".", true);
    const double from = toBeats (fromBar), span = toBeats (toBar_) - from, to = from + span * repeat;

    std::vector<Note> notes;
    String looped;   // which pattern lines looped to fill the bars, for the reply
    StringArray warnings;
    const auto pattern = args.getProperty ("pattern", {});
    auto* list = args.getProperty ("notes", {}).getArray();
    if (! pattern.isVoid() && list != nullptr)
        return toolText ("Give pattern or notes, not both.", true);
    if (! pattern.isVoid())
    {
        std::vector<notation::Note> parsed;
        std::vector<notation::LineSummary> lines;
        const auto r = notation::parse (pattern.toString(), { edit.beatsPerBar(), edit.tempoAt (from), span,
                                                            [map = edit.tempoMap(), from] (double beat) { return map.bpmAt (from + beat); } },
                                       parsed, &lines, &warnings);
        if (r.failed())
            return toolText (r.getErrorMessage() + " Nothing was changed. (notation_guide has the full reference.)", true);
        if (parsed.size() * (size_t) repeat > 4000)
            return toolText ("At most 4000 notes per call, repeats included (this pattern makes " + String ((int) parsed.size() * repeat) + ").", true);
        for (auto& n : parsed)
            notes.push_back ({ n.pitch, n.start, n.length, (float) n.velocity / 127.0f });
        looped = notation::describeLoops (lines);
    }
    else
    {
        if (list == nullptr || list->isEmpty())
            return toolText ("Give \"pattern\" (notation_guide explains it) or \"notes\": a list of { pitch, start_bar, length_beats, velocity }.", true);
        if (list->size() * repeat > 4000)
            return toolText ("At most 4000 notes per call, repeats included.", true);

        for (int k = 0; k < list->size(); ++k)
        {
            const auto& v = list->getReference (k);
            const auto where = "Note " + String (k + 1) + ": ";
            const int pitch = parsePitch (v.getProperty ("pitch", {}));
            if (pitch < 0)
                return toolText (where + "pitch " + JSON::toString (v.getProperty ("pitch", {})) + " isn't a MIDI number (0-127) or a name like C3 (middle C).", true);
            if (! v.hasProperty ("start_bar"))
                return toolText (where + "give start_bar.", true);
            const double start = toBeats ((double) v["start_bar"]);
            if (start < from - 1.0e-9 || start >= from + span - 1.0e-9)
                return toolText (where + "start_bar " + String ((double) v["start_bar"]) + " is outside bars "
                                 + barText (from) + " to " + barText (from + span) + ".", true);
            const double length = (double) v.getProperty ("length_beats", 0.25);
            if (! (length > 0.0) || length > 10000.0)
                return toolText (where + "length_beats must be more than 0.", true);
            const int velocity = (int) v.getProperty ("velocity", 100);
            if (velocity < 1 || velocity > 127)
                return toolText (where + "velocity must be 1-127.", true);
            const double chance = (double) v.getProperty ("chance", 100.0);
            if (! (chance >= 1.0 && chance <= 100.0))
                return toolText (where + "chance must be 1-100 (% of the times it plays).", true);
            notes.push_back ({ pitch, start - from, length, (float) velocity / 127.0f, (float) (chance / 100.0) });
        }
    }

    edit.commitUndoStep();   // what was done before this call stays a step of its own
    edit.beginClipEdit();

    // "add" joins the clip that already covers the bars, if there's exactly that one.
    Clip* target = nullptr;
    if (mode == "add")
    {
        std::vector<Clip*> overlapping;
        for (auto& c : t->clips)
            if (c.kind == ClipKind::midi && c.end() > from + 1.0e-9 && c.start < to - 1.0e-9)
                overlapping.push_back (&c);
        if (overlapping.size() == 1 && overlapping[0]->start <= from + 1.0e-9 && overlapping[0]->end() >= to - 1.0e-9)
            target = overlapping[0];
        else if (! overlapping.empty())
        {
            edit.discardUncommitted();
            return toolText ("Those bars are partly covered by " + String ((int) overlapping.size())
                             + " clip(s) on " + ("\"" + t->name + "\"") + ", so the notes can't be added to one. Use mode \"replace\", "
                             "or bars that one clip covers (describe_track lists them).", true);
        }
    }

    if (target == nullptr)
    {
        if (mode == "replace")
            edit.clearRange (*t, from, to);
        Clip c;
        c.id = edit.newId();
        c.kind = ClipKind::midi;
        c.name = t->name;
        c.start = from;
        c.length = to - from;
        t->clips.push_back (c);
        target = &t->clips.back();
    }

    const double offset = from - target->start;
    for (int r = 0; r < repeat; ++r)
        for (auto n : notes)
        {
            n.start += offset + span * r;
            target->notes.push_back (n);
        }
    std::stable_sort (target->notes.begin(), target->notes.end(), [] (const Note& a, const Note& b) { return a.start < b.start; });
    const int clipId = target->id;
    edit.changed();

    const int count = (int) notes.size() * repeat;
    edit.labelNextStep ("Wrote " + String (count) + (count == 1 ? " note" : " notes") + " on \"" + t->name + "\", bars "
                        + barText (from) + " to " + barText (to), true);
    edit.commitUndoStep();
    status = "AI assistant: wrote " + String (count) + " notes on " + ("\"" + t->name + "\"");
    return toolText ("Wrote " + String (count) + (count == 1 ? " note" : " notes") + " on " + ("\"" + t->name + "\"")
                     + ", bars " + barText (from) + " to " + barText (to) + " (clip " + String (clipId) + "). "
                     + (looped.isNotEmpty() ? "Looped to fill bars " + barText (from) + " to " + barText (from + span) + ": " + looped + ". " : String())
                     + "In Lathe this is one undo step (Cmd/Ctrl+Z)."
                     + (warnings.isEmpty() ? String() : "\nCheck: " + warnings.joinIntoString ("\nCheck: ")));
}

var Tools::importMidi (const var& args, String& status)
{
    auto asked = args.getProperty ("path", {}).toString().trim();
    if (asked.startsWith ("~"))
        asked = File::getSpecialLocation (File::userHomeDirectory).getFullPathName() + asked.substring (1);
    if (asked.isEmpty() || ! File::isAbsolutePath (asked))
        return toolText ("path must be the .mid file's full path (or ~/...).", true);
    const File file (asked);
    if (! file.existsAsFile())
        return toolText ("There's no file at " + file.getFullPathName() + ".", true);
    if (engine.isRecording() || engine.isCountingIn())
        return toolText ("Lathe is recording. Stop first (the stop tool keeps the take).", true);

    std::shared_ptr<Track> onto;
    if (args.hasProperty ("track") && ! args["track"].isVoid())
    {
        onto = findTrack (args["track"]);
        if (onto == nullptr)
            return toolText ("No track called \"" + args["track"].toString() + "\". describe_session lists them.", true);
        if (! onto->isMidi())
            return toolText ("\"" + onto->name + "\" isn't a MIDI track. Leave track out to put the file on new MIDI tracks.", true);
    }
    const double bar = (double) args.getProperty ("bar", 1.0);
    if (! (bar >= 1.0) || bar > 100000.0)
        return toolText ("bar must be 1 or more.", true);

    const auto contents = midiimport::read (file);
    if (contents.error.isNotEmpty())
        return toolText (contents.error + " Nothing was changed.", true);

    edit.commitUndoStep();   // what was done before this call stays a step of its own
    const auto name = file.getFileNameWithoutExtension();
    const auto used = midiimport::place (edit, contents, onto, toBeats (bar), name, (bool) args.getProperty ("one_track", false));
    edit.changed();
    edit.labelNextStep ("Imported " + file.getFileName(), true);
    edit.commitUndoStep();

    String text = "Imported " + file.getFileName() + ":\n";
    int notes = 0;
    for (auto& t : used)
    {
        const auto& c = t->clips.back();
        notes += (int) c.notes.size();
        text << "- \"" << t->name << "\": " << (int) c.notes.size() << " notes, bars " << barText (c.start) << " to "
             << barText (c.end()) << " (clip " << c.id << ")" << (onto == nullptr ? ", a new MIDI track with no instrument yet" : "") << "\n";
    }
    StringArray about;
    if (contents.tempo > 0.0)
        about.add ("written at " + String (contents.tempo, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " BPM (the song is at "
                   + edit.tempoText() + ")");
    if (contents.timeSigNum > 0)
        about.add ("in " + String (contents.timeSigNum) + "/" + String (contents.timeSigDen) + " (the song is in "
                   + String (edit.timeSigNum) + "/" + String (edit.timeSigDen) + ")");
    if (! about.isEmpty())
        text << "The file was " << about.joinIntoString (", ") << ".\n";
    text << "In Lathe this is one undo step (Cmd/Ctrl+Z).";
    status = "AI assistant: imported " + file.getFileName() + " (" + String (notes) + " notes)";
    return toolText (text);
}

var Tools::convertToMidi (const var& args, String& status)
{
    auto source = findTrack (args.getProperty ("track", {}));
    if (source == nullptr)
        return toolText ("No track called \"" + args.getProperty ("track", {}).toString() + "\". describe_session lists them.", true);
    if (! source->isAudio())
        return toolText ("\"" + source->name + "\" isn't an audio track: convert_to_midi reads audio.", true);
    audiotomidi::Kind kind;
    if (! audiotomidi::parseKind (args.getProperty ("kind", {}).toString(), kind))
        return toolText ("kind must be \"melody\", \"drums\" or \"one_drum\".", true);
    if (engine.isRecording() || engine.isCountingIn())
        return toolText ("Lathe is recording. Stop first (the stop tool keeps the take).", true);

    std::vector<Clip> clips;
    const bool oneClip = args.hasProperty ("clip") && ! args["clip"].isVoid();
    for (auto& c : source->clips)
        if (c.kind == ClipKind::audio && (! oneClip || c.id == (int) args["clip"]))
            clips.push_back (c);
    if (clips.empty())
        return toolText (oneClip ? "\"" + source->name + "\" has no clip " + args["clip"].toString() + ". describe_track lists its clips."
                                 : "\"" + source->name + "\" has no audio clips.", true);

    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::vector<std::pair<Clip, std::vector<Note>>> found;
    String problem;
    for (auto& c : clips)
    {
        auto r = audiotomidi::convertClip (c, kind, edit.tempoMap(), formats);
        if (r.notes.empty())
            problem = r.error;
        else
            found.push_back ({ c, std::move (r.notes) });
    }
    if (found.empty())
        return toolText ((problem.isNotEmpty() ? problem : String ("No notes found.")) + " Nothing was changed.", true);

    edit.commitUndoStep();   // what was done before this call stays a step of its own
    auto midi = audiotomidi::place (edit, *source, found);
    edit.changed();
    edit.labelNextStep ("Converted " + source->name + " to MIDI", true);
    edit.commitUndoStep();

    int notes = 0;
    String text = "Made the MIDI track \"" + midi->name + "\" (id " + String (midi->id) + "), under \"" + source->name + "\", with no instrument yet:\n";
    for (auto& c : midi->clips)
    {
        notes += (int) c.notes.size();
        std::map<int, int> perPitch;
        for (auto& n : c.notes) ++perPitch[n.pitch];
        text << "- clip " << c.id << " \"" << c.name << "\", bars " << barText (c.start) << " to " << barText (c.end()) << ": "
             << (int) c.notes.size() << " notes";
        if (kind != audiotomidi::Kind::melody)
        {
            StringArray drums;
            for (auto& [p, n] : perPitch)
                drums.add (String (n) + " " + (p == audiotomidi::kick ? "kick (36)" : p == audiotomidi::snare ? "snare (38)" : p == audiotomidi::hihat ? "hi-hat (42)" : String (p)));
            text << " (" << drums.joinIntoString (", ") << ")";
        }
        else if (! c.notes.empty())
        {
            int lo = 127, hi = 0;
            for (auto& n : c.notes) { lo = jmin (lo, n.pitch); hi = jmax (hi, n.pitch); }
            text << ", " << MidiMessage::getMidiNoteName (lo, true, true, 4) << " to " << MidiMessage::getMidiNoteName (hi, true, true, 4);
        }
        text << "\n";
    }
    if (problem.isNotEmpty())
        text << "Some clips gave nothing: " << problem << "\n";
    text << "Timing is as played, not snapped to the grid. In Lathe this is one undo step (Cmd/Ctrl+Z).";
    status = "AI assistant: converted " + source->name + " to MIDI (" + String (notes) + " notes)";
    return toolText (text);
}

var Tools::tempoPitchOf (const Track& t, const Clip& c) const
{
    var o = obj();
    set (o, "id", c.id);
    set (o, "name", c.name);
    set (o, "start_bar", rounded (toBar (c.start)));
    set (o, "end_bar", rounded (toBar (c.end())));
    set (o, "bpm", c.sourceBpm > 0.0 ? var (rounded (c.sourceBpm, 0.01)) : var ("unknown"));
    set (o, "follow_tempo", c.isWarped());
    if (c.isWarped())
    {
        // How fast it plays against how it was recorded (a slowed-down clip is under 100%).
        // Where the tempo changes under it, that's the slowest and the fastest it goes.
        const bool slot = t.isSlotClip (c.id);
        const auto song = slot ? Range<double> (edit.tempo, edit.tempo) : edit.tempoMap().bpmRange (c.start, c.end());
        const double slow = 100.0 / c.stretchRatio (song.getStart()), fast = 100.0 / c.stretchRatio (song.getEnd());
        set (o, "speed_percent", std::abs (fast - slow) < 0.05 ? var (rounded (slow, 0.1)) : var (String (slow, 1) + " to " + String (fast, 1)));
        if (std::abs (song.getStart() / c.sourceBpm * 100.0 - slow) > 1.0e-4 || std::abs (song.getEnd() / c.sourceBpm * 100.0 - fast) > 1.0e-4)
            set (o, "note", "The song's tempo is too far from the clip's: it's stretched only as far as 4x (or a quarter).");
    }
    set (o, "semitones", c.pitchSemitones);
    set (o, "cents", c.pitchCents);
    if (c.hasKey())
    {
        set (o, "key", keys::keyName (c.keyRoot, c.keyScale));
        const int sounding = (((c.keyRoot + c.pitchSemitones) % 12) + 12) % 12;
        set (o, "sounds_in", keys::keyName (sounding, c.keyScale) + (c.pitchCents != 0 ? " (" + String (c.pitchCents > 0 ? "+" : "") + String (c.pitchCents) + " cents)" : String()));
    }
    else
        set (o, "key", "unknown");
    const auto list = edit.keysFor (&t);
    if (const auto* k = keys::at (list, c.start + 1.0e-9))
        set (o, "song_key_here", keys::keyName (*k));
    if (const auto move = edit.semitonesToSongKey (t, c))
        set (o, "semitones_to_song_key", *move);
    const auto state = stretch::renderState (edit, c, engine.getPool().getStretches());
    if (state.isNotEmpty())
        set (o, "render", state);
    return o;
}

var Tools::clipTempoPitch (const var& args, String& status)
{
    auto t = findTrack (args.getProperty ("track", {}));
    if (t == nullptr)
        return toolText ("No track called \"" + args.getProperty ("track", {}).toString() + "\". describe_session lists them.", true);
    if (! t->isAudio())
        return toolText ("\"" + t->name + "\" isn't an audio track: tempo and pitch are for audio clips (MIDI notes can be moved with write_notes).", true);

    const bool oneClip = args.hasProperty ("clip") && ! args["clip"].isVoid();
    std::vector<int> ids;
    for (auto& c : t->clips)
        if (c.kind == ClipKind::audio && (! oneClip || c.id == (int) args["clip"]))
            ids.push_back (c.id);
    if (oneClip && t->isSlotClip ((int) args["clip"]))
        ids.push_back ((int) args["clip"]);   // a launch clip
    if (ids.empty())
        return toolText (oneClip ? "\"" + t->name + "\" has no clip " + args["clip"].toString() + ". describe_track lists its clips."
                                 : "\"" + t->name + "\" has no audio clips.", true);

    const auto action = args.getProperty ("action", "get").toString().trim().toLowerCase();
    auto report = [&] (const String& head)
    {
        Array<var> list;
        for (int id : ids)
            if (auto* c = t->findAnyClip (id))
                list.add (tempoPitchOf (*t, *c));
        var o = obj();
        set (o, "track", t->name);
        set (o, "song_tempo", edit.hasTempoLane() ? var (edit.tempoText()) : var (rounded (edit.tempo, 0.01)));
        set (o, "clips", list);
        return toolText ((head.isNotEmpty() ? head + "\n" : String()) + JSON::toString (o, true, 4));
    };
    if (action == "get")
        return report ({});

    static const StringArray actions { "set", "detect_tempo", "match_song_tempo", "match_song_key" };
    if (! actions.contains (action))
        return toolText ("action must be \"get\", \"set\", \"detect_tempo\", \"match_song_tempo\" or \"match_song_key\".", true);
    if (engine.isRecording() || engine.isCountingIn())
        return toolText ("Lathe is recording. Stop first (the stop tool keeps the take).", true);

    for (int id : ids)
        if (auto* c = t->findAnyClip (id); c != nullptr && c->isLoop())
            return toolText ("Clip " + String (id) + " is a loop from the looper: it follows the song's tempo by itself, and its tempo and pitch can't be set here.", true);

    // Read and check everything before changing anything, so a bad value changes nothing.
    auto has = [&] (const char* key) { return args.hasProperty (key) && ! args[key].isVoid(); };
    std::optional<double> bpm;
    std::optional<bool> follow;
    std::optional<int> semis, cents;
    std::optional<std::pair<int, Scale>> key;
    bool clearKey = false;
    if (has ("bpm"))
    {
        const double v = (double) args["bpm"];
        if (v != 0.0 && (v < Clip::kMinSourceBpm || v > Clip::kMaxSourceBpm))
            return toolText ("bpm must be 20 to 400 (or 0 to forget it). Nothing was changed.", true);
        bpm = v;
    }
    if (has ("follow_tempo"))
        follow = (bool) args["follow_tempo"];
    if (has ("semitones"))
    {
        const int v = (int) args["semitones"];
        if (std::abs (v) > Clip::kMaxPitchSemitones)
            return toolText ("semitones must be -24 to 24. Nothing was changed.", true);
        semis = v;
    }
    if (has ("cents"))
    {
        const int v = (int) args["cents"];
        if (std::abs (v) > 100)
            return toolText ("cents must be -100 to 100. Nothing was changed.", true);
        cents = v;
    }
    if (has ("key"))
    {
        const auto text = args["key"].toString().trim();
        if (text.isEmpty() || text.equalsIgnoreCase ("none") || text.equalsIgnoreCase ("unknown"))
            clearKey = true;
        else if (auto k = keys::parse (text))
            key = *k;
        else
            return toolText ("\"" + text + "\" isn't a key. Try \"A minor\", \"F#m\" or \"Eb major\". Nothing was changed.", true);
    }

    // Detecting reads the audio: do it first, also so a failure changes nothing.
    std::map<int, double> detected;
    AudioFormatManager formats;
    formats.registerBasicFormats();
    for (int id : ids)
    {
        const auto* c = t->findAnyClip (id);
        const bool needs = action == "detect_tempo" || (action == "match_song_tempo" && c->sourceBpm <= 0.0 && ! bpm.has_value());
        if (! needs)
            continue;
        const double found = stretch::detectClipTempo (edit, *c, formats);
        if (found <= 0.0)
            return toolText ("Couldn't hear a steady beat in clip " + String (id) + " (\"" + c->name + "\"). Give its bpm with action \"set\". Nothing was changed.", true);
        detected[id] = found;
    }
    if (action == "match_song_key")
    {
        if (edit.keysFor (t.get()).empty())
            return toolText ("The song has no key yet: set one with edit_session set_keys first. Nothing was changed.", true);
        for (int id : ids)
            if (! key.has_value() && ! t->findAnyClip (id)->hasKey())
                return toolText ("Clip " + String (id) + "'s key isn't known: give it as key (\"A minor\"). Nothing was changed.", true);
    }

    edit.commitUndoStep();   // what was done before this call stays a step of its own
    StringArray done;
    for (int id : ids)
    {
        auto* c = t->findAnyClip (id);
        if (key.has_value())
        {
            c->keyRoot = key->first;
            c->keyScale = key->second;
        }
        else if (clearKey)
            c->keyRoot = -1;
        if (semis.has_value())  c->pitchSemitones = *semis;
        if (cents.has_value())  c->pitchCents = *cents;

        double newBpm = bpm.value_or (c->sourceBpm);
        if (auto it = detected.find (id); it != detected.end())
            newBpm = it->second;
        bool newFollow = follow.value_or (c->warp);
        if (action == "match_song_tempo")
            newFollow = true;
        edit.setClipTempo (*c, newBpm, newFollow);

        if (action == "match_song_key")
            if (auto move = edit.semitonesToSongKey (*t, *c))
                c->pitchSemitones = *move;
    }
    edit.changed();

    const String what = action == "detect_tempo" ? "Detected the tempo of"
                      : action == "match_song_tempo" ? "Matched the song's tempo on"
                      : action == "match_song_key" ? "Matched the song's key on" : "Set tempo and pitch on";
    const String label = what + " " + (ids.size() == 1 ? "a clip" : String ((int) ids.size()) + " clips") + " on \"" + t->name + "\"";
    edit.labelNextStep (label, true);
    edit.commitUndoStep();
    status = "AI assistant: " + label.substring (0, 1).toLowerCase() + label.substring (1);
    return report (label + ". In Lathe this is one undo step (Cmd/Ctrl+Z). A changed clip is silent for a moment while its audio renders.");
}

var Tools::exportMidi (const var& args, String& status)
{
    std::vector<midiexport::Item> items;
    double fromBeat = 0.0;
    String name = edit.getName();
    const bool oneClip = args.hasProperty ("clip") && ! args["clip"].isVoid();

    if (args.hasProperty ("track") && ! args["track"].isVoid())
    {
        auto t = findTrack (args["track"]);
        if (t == nullptr)
            return toolText ("No track called \"" + args["track"].toString() + "\". describe_session lists them.", true);
        if (! t->isMidi())
            return toolText ("\"" + t->name + "\" isn't a MIDI track: only MIDI tracks have notes to export.", true);
        midiexport::Item item { t->name, jlimit (1, 16, t->midiChannel), {} };
        if (oneClip)
        {
            const auto* c = t->findAnyClip ((int) args["clip"]);
            if (c == nullptr || c->kind != ClipKind::midi)
                return toolText ("\"" + t->name + "\" has no clip " + args["clip"].toString() + ". describe_track lists its clips.", true);
            item.clips.push_back (*c);
            fromBeat = std::floor (c->start / edit.beatsPerBar() + 1.0e-9) * edit.beatsPerBar();
            name = c->name.isNotEmpty() ? c->name : t->name;
        }
        else
        {
            for (auto& c : t->clips)
                if (c.kind == ClipKind::midi)
                    item.clips.push_back (c);
            name = edit.getName() + " - " + t->name;
        }
        items.push_back (std::move (item));
    }
    else if (oneClip)
        return toolText ("clip needs track too: the MIDI track the clip is on.", true);
    else
        items = midiexport::songItems (edit);

    const int notes = midiexport::countNotes (items);
    if (notes == 0)
        return toolText (items.empty() ? String ("No MIDI track in this song has notes, so there's nothing to export.")
                                        : String ("There are no notes there to export."), true);

    File file;
    auto asked = args.getProperty ("path", {}).toString().trim();
    if (asked.isNotEmpty())
    {
        if (asked.startsWith ("~"))
            asked = File::getSpecialLocation (File::userHomeDirectory).getFullPathName() + asked.substring (1);
        if (! File::isAbsolutePath (asked))
            return toolText ("path must be a full path (or ~/...).", true);
        file = File (asked);
        if (! file.hasFileExtension ("mid;midi"))
            file = file.withFileExtension ("mid");
        if (file.exists())
            return toolText ("There's already a file at " + file.getFullPathName() + ". Pick another name; Lathe doesn't replace files.", true);
    }
    else
    {
        edit.ensureWorkDir();
        file = edit.getExportsDir().getChildFile (midiexport::fileNameFor (name) + ".mid").getNonexistentSibling();
    }

    const auto error = midiexport::write (midiexport::build (edit, items, fromBeat, name), file);
    if (error.isNotEmpty())
        return toolText (error, true);

    String text = "Saved " + file.getFullPathName() + " (" + String (notes) + (notes == 1 ? " note" : " notes") + "):\n";
    for (auto& item : items)
    {
        double first = 1.0e12, last = 0.0;
        for (auto& c : item.clips)
        {
            first = jmin (first, c.start);
            last = jmax (last, c.end());
        }
        text << "- \"" << item.name << "\" on MIDI channel " << item.channel << ": " << midiexport::countNotes ({ item })
             << " notes, from bar " << barText (first) << " to " << barText (last) << "\n";
    }
    text << "Bar " << barText (fromBeat) << " of the song is the file's first bar. "
         << "Tempo " << edit.tempoText (fromBeat) << " BPM" << (edit.hasTempoLane() ? " (the tempo changes are in the file), " : ", ")
         << edit.timeSigNum << "/" << edit.timeSigDen << ".";
    status = "AI assistant: exported " + file.getFileName();
    return toolText (text);
}

bool Tools::channelsTouched (const String& tool, const var& args, Array<int>& ids) const
{
    auto add = [&] (const var& key)
    {
        auto t = findTrack (key);
        if (t == nullptr)
            return false;
        ids.addIfNotAlreadyThere (t->id);
        return true;
    };

    if (tool == "write_notes" || tool == "set_plugin_params" || tool == "drum_sampler" || tool == "keys_sampler" || tool == "drum_pattern"
        || tool == "clip_tempo_pitch")
        return add (args.getProperty ("track", {}));
    if (tool == "import_midi")
        return args.hasProperty ("track") && ! args["track"].isVoid() && add (args["track"]);   // new tracks: song-wide
    if (tool == "launch_view")   // a slot's clip or launch settings: that track; scenes: the song
    {
        const auto action = args.getProperty ("action", "get").toString().trim().toLowerCase();
        return (action == "set_clip" || (action == "set_launch" && args.hasProperty ("track"))) && add (args.getProperty ("track", {}));
    }
    if (tool == "looper")
    {
        // Folding and splitting reach other rings, and a scene is the song's.
        const auto action = args.getProperty ("action", "get").toString().trim().toLowerCase();
        if (action == "fold" || action == "split_layers" || action == "keep_scene")
            return false;
    }
    if (tool == "looper")
        return args.hasProperty ("track") && add (args["track"]);   // without one: the song's own settings
    if (tool == "convert_to_midi")
        return false;   // a new track: song-wide

    if (tool != "edit_session")
        return false;
    auto* changes = args.getProperty ("changes", {}).getArray();
    if (changes == nullptr)
        return false;
    for (auto& c : *changes)
    {
        const auto action = c.getProperty ("action", {}).toString().trim().toLowerCase();
        // These change one channel (and say which); the rest (adding, removing or moving tracks,
        // tempo, time signature) change the song as a whole.
        static const StringArray oneChannel { "rename_track", "add_plugin", "remove_plugin", "move_plugin", "set_plugin_on",
                                              "set_input", "set_output", "set_send", "set_mixer", "set_eq", "set_track",
                                              "set_automation", "clear_automation", "set_lfo" };
        const bool trackKeys = action == "set_keys" && c.hasProperty ("track");   // without one: the song's
        if ((! oneChannel.contains (action) && ! trackKeys) || ! add (c.getProperty ("track", {})))
            return false;
        // A track's input or output names a second one; its contents don't change, but the
        // assistant should know about it as it is now.
        if (action == "set_input" && c.hasProperty ("from_track") && ! add (c["from_track"]))
            return false;
        if (action == "set_send" && ! add (c.getProperty ("return", {})))
            return false;
        if (action == "set_output" && c.hasProperty ("to") && ! c["to"].toString().equalsIgnoreCase ("master")
            && c["to"].toString().trim().isNotEmpty() && ! add (c["to"]))
            return false;
    }
    return true;
}

String Tools::barText (double beats) const
{
    return String (toBar (beats), 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
}

var Tools::play (const var& args, String& status)
{
    if (engine.isRecording() || engine.isCountingIn())
        return toolText ("Lathe is recording. Stop first (the stop tool keeps the take).", true);

    auto given = [&args] (const char* k) { return args.hasProperty (k) && ! args[k].isVoid(); };
    const bool hasFrom = given ("from_bar"), hasTo = given ("to_bar"), hasTimes = given ("loop_times");
    const bool loopOn = edit.loopEnabled && edit.loopEnd > edit.loopStart;
    const auto loopText = "bars " + barText (edit.loopStart) + " to " + barText (edit.loopEnd);

    if (hasTo && hasTimes)
        return toolText ("Use to_bar or loop_times, not both.", true);

    double startBeats = engine.isPlaying() ? engine.getPlayheadBeats() : edit.insertMarker;
    if (hasFrom)
    {
        const double bar = (double) args["from_bar"];
        if (! (bar >= 1.0) || bar > 100000.0)
            return toolText ("from_bar must be 1 or more.", true);
        startBeats = toBeats (bar);
    }

    int times = 0;
    if (hasTimes)
    {
        times = (int) args["loop_times"];
        if (times < 1 || times > 1000)
            return toolText ("loop_times must be 1 to 1000.", true);
        if (! loopOn)
            return toolText ("The loop is off. Turn it on with set_loop (from_bar and to_bar) first.", true);
        if (! hasFrom)
            startBeats = edit.loopStart;
        else if (startBeats < edit.loopStart - 1.0e-9 || startBeats >= edit.loopEnd)
            return toolText ("from_bar must be inside the loop (" + loopText + ").", true);
    }

    double stopBeats = -1.0;
    if (hasTo)
    {
        const double bar = (double) args["to_bar"];
        if (! (bar >= 1.0) || bar > 100000.0)
            return toolText ("to_bar must be 1 or more.", true);
        stopBeats = toBeats (bar);
        if (stopBeats <= startBeats + 1.0e-9)
            return toolText ("to_bar must be after where playback starts (bar " + barText (startBeats) + ").", true);
        if (loopOn && startBeats < edit.loopEnd && stopBeats > edit.loopEnd + 1.0e-9)
            return toolText ("The loop is on (" + loopText + "), so playback never gets to bar " + barText (stopBeats)
                             + ". Use loop_times to play the loop a number of times, turn the loop off with set_loop, "
                               "or pick a to_bar inside the loop.", true);
    }

    if (engine.isPlaying() && ! hasFrom && ! hasTimes && ! hasTo)
        return toolText ("Already playing, at bar " + barText (engine.getPlayheadBeats()) + ".");

    if (hasFrom || hasTimes)
    {
        edit.insertMarker = startBeats;
        if (engine.isPlaying())
            engine.seekTo (startBeats);
        edit.sendChangeMessage();
    }
    if (! engine.isPlaying())
        engine.play();
    engine.setAutoStop (stopBeats, times);   // after play(): starting or seeking cancels any earlier one

    const double startsAt = hasTimes ? edit.loopStart : startBeats;
    const auto tempo = String (edit.tempoAt (startsAt), 1).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    String text;
    if (hasTimes)
    {
        text = "Playing the loop (" + loopText + ") " + (times == 1 ? String ("once") : String (times) + " times")
             + " at " + tempo + " bpm, then stopping at bar " + barText (edit.loopEnd) + ".";
        status = "AI assistant: playing the loop " + (times == 1 ? String ("once") : String (times) + " times");
    }
    else if (hasTo)
    {
        text = "Playing from bar " + barText (startBeats) + " at " + tempo + " bpm. Lathe stops by itself at bar "
             + barText (stopBeats) + ".";
        status = "AI assistant: playing bars " + barText (startBeats) + " to " + barText (stopBeats);
    }
    else
    {
        text = "Playing from bar " + barText (startBeats) + " at " + tempo + " bpm.";
        if (loopOn && startBeats < edit.loopEnd)
            text << " The loop is on (" << loopText << "), so it repeats until stopped.";
        status = "AI assistant: playing from bar " + barText (startBeats);
    }
    text << " Afterwards the playhead goes back to bar " << barText (edit.insertMarker) << ".";
    if (engine.getSampleRate() <= 0.0)
        text << " Note: no audio device is running, so nothing will be heard.";
    return toolText (text);
}

var Tools::setLoop (const var& args, String& status)
{
    auto given = [&args] (const char* k) { return args.hasProperty (k) && ! args[k].isVoid(); };
    const bool hasFrom = given ("from_bar"), hasTo = given ("to_bar");
    const bool on = given ("on") ? (bool) args["on"] : true;

    if (hasFrom != hasTo)
        return toolText ("Give both from_bar and to_bar (or neither, to just turn the loop on or off).", true);

    if (hasFrom)
    {
        const double from = (double) args["from_bar"], to = (double) args["to_bar"];
        if (! (from >= 1.0) || ! (to > from) || to > 100000.0)
            return toolText ("from_bar must be 1 or more, and to_bar after it.", true);
        edit.loopStart = toBeats (from);
        edit.loopEnd = toBeats (to);
    }
    else if (on && ! (edit.loopEnd > edit.loopStart))
        return toolText ("There's no loop region yet: give from_bar and to_bar.", true);

    const bool wasOn = edit.loopEnabled;
    edit.loopEnabled = on;
    edit.changed();   // the engine picks up the new loop; the project is marked as changed

    const auto region = "bars " + barText (edit.loopStart) + " to " + barText (edit.loopEnd);
    const double bars = (edit.loopEnd - edit.loopStart) / edit.beatsPerBar();
    const auto length = String (bars, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    status = on ? "AI assistant: loop " + region : String ("AI assistant: loop off");
    if (on)
        return toolText ("Loop on: " + region + " (" + length + (bars == 1.0 ? " bar" : " bars") + "). "
                         + (engine.isPlaying() ? "Playback loops there now." : "play with loop_times plays it a number of times."));
    return toolText (String (wasOn ? "Loop off" : "The loop was already off") + " (the region stays at " + region + ").");
}

var Tools::stop (String& status)
{
    if (engine.isRecording() || engine.isCountingIn())
    {
        const bool counting = engine.isCountingIn();
        engine.stop();
        status = counting ? "AI assistant: stopped the count-in" : "AI assistant: stopped recording";
        return toolText (counting ? "Stopped the count-in; nothing was recorded."
                                  : "Stopped. The recording was kept (as if Stop was pressed).");
    }
    if (! engine.isPlaying())
        return toolText ("Lathe wasn't playing.");

    const auto at = toBar (engine.getPlayheadBeats());
    engine.stop();
    status = "AI assistant: stopped";
    return toolText ("Stopped at bar " + String (at, 2) + ". The playhead went back to the insert marker (bar "
                     + String (toBar (edit.insertMarker), 2) + ").");
}

//==============================================================================
// Plug-ins

String Tools::pluginKind (const PluginDescription& d) const
{
    // Lathe's own devices say what they are.
    if (auto* info = devices::find (d))
        return info->kind == devices::Kind::instrument ? "instrument" : info->kind == devices::Kind::generator ? "note generator" : "effect";

    // Loaded in this project already: then the plug-in itself says.
    for (auto* list : { &edit.tracks, &edit.buses })
        for (auto& t : *list)
            for (auto& p : t->plugins)
                if (p->instance != nullptr && p->description.name.equalsIgnoreCase (d.name) && isGenerator (*p) && ! p->isInstrument())
                    return "note generator";

    const auto category = d.category.toLowerCase();
    if (category.contains ("generator") || category.contains ("midi"))
        return "note generator";
    return d.isInstrument ? "instrument" : "effect";
}

std::optional<PluginDescription> Tools::findInstalledPlugin (const String& wanted, String& error) const
{
    const auto name = wanted.trim();
    const auto types = engine.getPluginHost().allTypes();   // Lathe's own first, so "Reverb" means Lathe's

    for (auto& d : types)
        if (d.name.equalsIgnoreCase (name))
            return d;

    std::vector<PluginDescription> partial;
    StringArray names;
    for (auto& d : types)
    {
        if (d.name.containsIgnoreCase (name) || (d.manufacturerName + " " + d.name).containsIgnoreCase (name))
        {
            if (! names.contains (d.name, true))
            {
                names.add (d.name);
                partial.push_back (d);
            }
        }
    }

    if (partial.size() == 1)
        return partial.front();
    if (partial.size() > 1)
        error = "\"" + name + "\" could be " + names.joinIntoString (", ") + ". Give the full name.";
    else
        error = "No installed plug-in called \"" + name + "\". list_plugins shows what's installed (a plug-in installed "
                "just now needs a scan: Options > Scan for New Plug-ins).";
    return {};
}

var Tools::listPlugins (const var& args) const
{
    const auto kindFilter = args.getProperty ("kind", {}).toString().trim().toLowerCase();
    const auto search = args.getProperty ("search", {}).toString().trim();
    const bool onlyFavourites = (bool) args.getProperty ("favourites", false);
    auto& host = engine.getPluginHost();

    auto types = host.allTypes();
    std::stable_sort (types.begin(), types.end(), [] (const PluginDescription& a, const PluginDescription& b)
    {
        // Lathe's own first, then the rest by name.
        if (devices::isBuiltIn (a) != devices::isBuiltIn (b))
            return devices::isBuiltIn (a);
        return a.name.compareIgnoreCase (b.name) < 0;
    });

    Array<var> list;
    StringArray seen;
    for (auto& d : types)
    {
        const auto kind = pluginKind (d);
        if (kindFilter.isNotEmpty() && ! kind.startsWithIgnoreCase (kindFilter.upToFirstOccurrenceOf (" ", false, false)))
            continue;
        if (search.isNotEmpty() && ! d.name.containsIgnoreCase (search) && ! d.manufacturerName.containsIgnoreCase (search))
            continue;
        const bool favourite = host.isFavourite (d);
        if (onlyFavourites && ! favourite)
            continue;
        const auto key = d.name.toLowerCase() + "|" + d.pluginFormatName;
        if (seen.contains (key))
            continue;
        seen.add (key);

        var o = obj();
        set (o, "name", d.name);
        set (o, "maker", d.manufacturerName);
        set (o, "kind", kind);
        set (o, "format", devices::isBuiltIn (d) ? String ("built into Lathe") : d.pluginFormatName);
        if (devices::isBuiltIn (d))
            set (o, "about", d.descriptiveName);
        if (d.version.isNotEmpty())
            set (o, "version", d.version);
        if (favourite)
            set (o, "favourite", true);
        list.add (o);
    }

    var o = obj();
    set (o, "plugins", list);
    if (onlyFavourites && list.isEmpty())
        set (o, "note", host.getFavouriteKeys().isEmpty() ? "No favourites yet. favourite_plugin adds one (or the star in the Plug-in Browser)."
                                                          : "None of the favourites match (a favourite that isn't installed any more isn't listed).");
    if (host.isScanning())
        set (o, "note", "Lathe is scanning for plug-ins right now; the list may grow.");
    set (o, "how_they_go", "Instruments and note generators go on MIDI tracks: a note generator goes before the "
                           "instrument it drives. Effects go on any track, return or the master.");
    return toolText (JSON::toString (o, true, 4));
}

var Tools::favouritePlugin (const var& args, String& status)
{
    const auto wanted = args.getProperty ("plugin", {}).toString().trim();
    if (wanted.isEmpty())
        return toolText ("Give \"plugin\": its name (list_plugins).", true);
    String error;
    const auto d = findInstalledPlugin (wanted, error);
    if (! d)
        return toolText (error, true);

    const bool favourite = (bool) args.getProperty ("favourite", true);
    const bool changed = engine.getPluginHost().setFavourite (*d, favourite);
    if (changed)
        status = d->name + (favourite ? " added to Favourites" : " removed from Favourites");

    var o = obj();
    set (o, "plugin", d->name);
    set (o, "favourite", favourite);
    set (o, "result", ! changed ? d->name + (favourite ? " was already a favourite." : " wasn't a favourite.")
                                : d->name + (favourite ? " is now a favourite." : " is no longer a favourite."));
    return toolText (JSON::toString (o, true, 4));
}

//==============================================================================
// Changing the session. One call is a batch: every change lands, as one undo step, or
// none does (the first one that can't be made stops it and nothing is kept).

namespace
{
struct Batch
{
    Edit& edit;
    std::vector<std::function<void()>> revert;   // puts values back if a later change in the list fails
    StringArray notes;                           // things worth telling the assistant

    template <typename T>
    void remember (std::atomic<T>& value)
    {
        const T old = value.load();
        revert.push_back ([&value, old] { value = old; });
    }
};

String trackWord (const Track& t)
{
    return t.isMidi() ? "MIDI track" : t.isAudio() ? "audio track" : t.isBus() ? "return" : "master";
}

String quoted (const String& s)   { return "\"" + s + "\""; }

bool hasKey (const var& c, const char* key)   { return c.hasProperty (key); }

/** A plug-in on a track, by 1-based position or name (exact, then partial). */
std::shared_ptr<PluginSlot> findPluginOn (Track& t, const var& key, String& error)
{
    if (key.isInt() || key.isInt64() || key.isDouble() || key.toString().trim().containsOnly ("0123456789"))
    {
        const int pos = key.isString() ? key.toString().getIntValue() : (int) key;
        if (pos >= 1 && pos <= (int) t.plugins.size())
            return t.plugins[(size_t) pos - 1];
        error = quoted (t.name) + " has " + String ((int) t.plugins.size()) + " plug-in(s); there's no position " + String (pos) + ".";
        return {};
    }
    const auto name = key.toString().trim();
    for (auto& p : t.plugins)
        if (p->getName().equalsIgnoreCase (name))
            return p;
    for (auto& p : t.plugins)
        if (p->getName().containsIgnoreCase (name))
            return p;
    StringArray names;
    for (auto& p : t.plugins)
        names.add (p->getName());
    error = quoted (t.name) + " has no plug-in called " + quoted (name)
            + (names.isEmpty() ? String (" (it has none).") : " (it has " + names.joinIntoString (", ") + ").");
    return {};
}

// Defined with the plug-in settings tools, below.
AudioProcessorParameter* findParam (AudioPluginInstance& instance, const var& key, String& error);
std::optional<float> parseValue (AudioProcessorParameter& p, const var& value, String& error, String& note);

int pluginRole (const PluginSlot& s, const String& catalogKind)
{
    // 0 = generator, 1 = instrument, 2 = effect
    if (catalogKind == "note generator")
        return 0;
    if (s.isInstrument())
        return 1;
    if (isGenerator (s))
        return 0;
    return 2;
}
} // namespace

String Tools::setLfo (const var& c, Track& t, const AutoTarget& target, bool ranged, double from, double to, String& error)
{
    auto op = c.getProperty ("lfo", "add").toString().trim().toLowerCase().removeCharacters (" -_");
    if (! StringArray { "add", "edit", "remove", "flatten", "reroll" }.contains (op))
    {
        error = "\"lfo\" is \"add\" (the default), \"edit\", \"remove\", \"flatten\" (into ordinary points) or \"reroll\" (new random values).";
        return {};
    }
    const double bpb = edit.beatsPerBar();
    const auto tempo = edit.tempoMap();
    const auto laneWords = edit.laneName (t, target) + " on " + quoted (t.name);

    auto number = [] (const var& v, double& out) -> bool
    {
        if (v.isInt() || v.isInt64() || v.isDouble()) { out = (double) v; return std::isfinite (out); }
        const auto text = v.toString().trim().trimCharactersAtEnd ("%").trimCharactersAtEnd (String::fromUTF8 ("\xc2\xb0")).trim();
        if (! text.containsOnly ("-+.0123456789") || ! text.containsAnyOf ("0123456789"))
            return false;
        out = text.getDoubleValue();
        return true;
    };
    // The call's settings onto a region.
    auto read = [&] (LfoRegion& r) -> bool
    {
        if (hasKey (c, "wave") && ! automation::lfoShapeFromId (c["wave"].toString(), r.shape))
        {
            error = "\"wave\" is \"sine\", \"triangle\", \"saw_up\", \"saw_down\", \"square\", \"random\" (random steps) or \"smooth_random\".";
            return false;
        }
        if (hasKey (c, "rate") && ! automation::parseLfoRate (c["rate"].toString(), r))
        {
            error = "\"rate\" is a note length tied to the tempo, \"1/32\" to \"1/2\" or \"1 bar\", \"2 bars\", \"4 bars\", \"8 bars\", "
                    "each \"dotted\" or \"triplet\" too (\"1/8 dotted\", \"1/16t\"), or a free rate in Hz (\"2.5 Hz\", 0.01 to 40).";
            return false;
        }
        double v = 0.0;
        if (hasKey (c, "depth"))
        {
            if (! number (c["depth"], v)) { error = "\"depth\" is a percentage of the control's whole range, 0 to 100."; return false; }
            r.depth = (float) jlimit (0.0, 1.0, v / 100.0);
        }
        if (hasKey (c, "phase"))
        {
            if (! number (c["phase"], v)) { error = "\"phase\" is where in its cycle it starts, in degrees (0 to 360)."; return false; }
            r.phase = (float) (v / 360.0 - std::floor (v / 360.0));
        }
        if (hasKey (c, "width"))
        {
            if (! number (c["width"], v)) { error = "\"width\" is how much of each cycle a square spends up, 5 to 95 (%)."; return false; }
            r.width = (float) jlimit (0.05, 0.95, v / 100.0);
        }
        if (hasKey (c, "direction") && ! automation::lfoDirectionFromId (c["direction"].toString(), r.direction))
        {
            error = "\"direction\" is \"around\" (both ways from the line), \"above\" (up from it only) or \"below\".";
            return false;
        }
        if (hasKey (c, "seed"))
        {
            if (! number (c["seed"], v)) { error = "\"seed\" is a whole number."; return false; }
            r.seed = (uint32) (int64) v;
        }
        return true;
    };
    auto describe = [&] (const LfoRegion& r)
    {
        const auto dir = r.direction == LfoDirection::above ? "above the line" : r.direction == LfoDirection::below ? "below the line" : "around the line";
        return "bars " + barText (r.start) + " to " + barText (r.end) + ": " + automation::lfoShapeName (r.shape).toLowerCase() + " at "
             + automation::lfoRateText (r) + ", depth " + String (roundToInt (r.depth * 100.0f)) + "%, " + dir;
    };

    if (op == "add")
    {
        if (! ranged || to < 0.0 || to - from < kLfoMinBeats)
        {
            error = "adding an LFO needs from_bar and to_bar (where it starts and ends; at least a 32nd note long).";
            return {};
        }
        auto r = automation::defaultLfo (target, from, to);
        if (! read (r))
            return {};
        const bool wasOverridden = edit.isOverridden (t, target);
        auto& lane = edit.laneFor (t, target);   // a point at the control's value if it's new
        const int i = automation::addLfo (lane, r, bpb, tempo);
        if (i < 0) { error = "that LFO is too short."; return {}; }
        edit.reenableAutomation (&t, &target);
        String what = "LFO " + String (i + 1) + " on " + laneWords + ", " + describe (lane.lfos[(size_t) i])
                    + ". It rides on the lane's line (the drawn value is its centre)";
        if (wasOverridden)
            what << ". The person had moved that control, overriding the lane; it plays the lane again now";
        if (! lane.on)
            what << ". The lane is off, so it doesn't play";
        return what;
    }

    auto* lane = Edit::findLane (t, target);
    if (lane == nullptr || lane->lfos.empty())
    {
        error = laneWords + " has no LFO (set_lfo with \"lfo\":\"add\" makes one).";
        return {};
    }
    int index = -1;
    if (hasKey (c, "lfo_index"))
        index = (int) c["lfo_index"] - 1;
    else if (hasKey (c, "at_bar"))
        index = lane->lfoAt (toBeats ((double) c["at_bar"]));
    else if (op != "edit" && ranged)
        index = lane->lfoAt (from);
    else if (lane->lfos.size() == 1)
        index = 0;
    if (index < 0 || index >= (int) lane->lfos.size())
    {
        error = "say which LFO: \"lfo_index\" (1-based, as describe_track lists them) or \"at_bar\" (a bar inside it). "
                + laneWords + " has " + String ((int) lane->lfos.size()) + (lane->lfos.size() == 1 ? " LFO." : " LFOs.");
        return {};
    }

    if (op == "remove")
    {
        const auto was = lane->lfos[(size_t) index];
        automation::removeLfo (*lane, index);
        return "Removed the LFO over " + describe (was).upToFirstOccurrenceOf (":", false, false) + " on " + laneWords + " (the line under it plays)";
    }
    if (op == "flatten")
    {
        const auto was = lane->lfos[(size_t) index];
        const auto before = lane->points.size();
        automation::flattenLfo (*lane, index, bpb, tempo);
        return "Flattened the LFO over " + describe (was).upToFirstOccurrenceOf (":", false, false) + " on " + laneWords + " into "
             + String ((int) (lane->points.size() - jmin (before, lane->points.size()))) + " more points that play the same";
    }
    auto& r = lane->lfos[(size_t) index];
    if (op == "reroll")
    {
        automation::rerollLfo (r);
        const bool random = r.shape == LfoShape::randomSteps || r.shape == LfoShape::smoothRandom;
        return "New random values for LFO " + String (index + 1) + " on " + laneWords
             + (random ? String() : String (" (its wave, ") + automation::lfoShapeName (r.shape).toLowerCase() + ", doesn't use them until it's a random one)");
    }
    // edit
    auto changed = r;
    if (! read (changed))
        return {};
    lane->lfos[(size_t) index] = changed;
    if (ranged)
        automation::setLfoSpan (*lane, index, from, to >= 0.0 ? to : changed.end);
    automation::sortLfos (*lane);
    const int now = lane->lfoAt (jmax (from, changed.start));
    edit.reenableAutomation (&t, &target);
    return "LFO " + String ((now >= 0 ? now : index) + 1) + " on " + laneWords + ", " + describe (lane->lfos[(size_t) (now >= 0 ? now : index)]);
}


var Tools::editSession (const var& args, String& status)
{
    auto* changes = args.getProperty ("changes", {}).getArray();
    if (changes == nullptr || changes->isEmpty())
        return toolText ("Give \"changes\": a list of changes, each with an \"action\" (see the tool description).", true);
    if (changes->size() > 100)
        return toolText ("At most 100 changes per call.", true);
    if (engine.isRecording())
        return toolText ("Lathe is recording. Stop first (the stop tool keeps the take), then change the session.", true);

    edit.commitUndoStep();   // what was done before this call stays a step of its own

    Batch batch { edit, {}, {} };
    StringArray done;

    auto nameTaken = [this] (const String& name, const Track* except)
    {
        if (name.equalsIgnoreCase ("master"))
            return true;
        for (auto* list : { &edit.tracks, &edit.buses })
            for (auto& t : *list)
                if (t.get() != except && t->name.equalsIgnoreCase (name))
                    return true;
        return false;
    };

    auto addPlugin = [&] (std::shared_ptr<Track> t, const String& pluginName, const var& position, String& error,
                          std::shared_ptr<PluginSlot>* added = nullptr) -> String
    {
        auto desc = findInstalledPlugin (pluginName, error);
        if (! desc.has_value())
            return {};

        const auto kind = pluginKind (*desc);
        if ((kind == "instrument" || kind == "note generator") && ! t->isMidi())
        {
            error = desc->name + " is " + (kind == "instrument" ? "an instrument" : "a note generator") + ", so it goes on a MIDI track, and "
                    + quoted (t->name) + " is " + (t->isAudio() ? "an audio track" : t->isBus() ? "a return" : "the master")
                    + ". Add a MIDI track for it (add_track with kind \"midi\").";
            return {};
        }
        if (kind == "instrument")
        {
            for (auto& p : t->plugins)
            {
                if (p->isInstrument() && pluginRole (*p, pluginKind (p->description)) == 1)
                {
                    error = quoted (t->name) + " already has an instrument (" + p->getName() + "). A MIDI track plays one: add a new MIDI "
                            "track for " + desc->name + ", or remove " + p->getName() + " first.";
                    return {};
                }
            }
        }

        String loadError;
        auto slot = loadPlugin (*desc, loadError);
        if (slot == nullptr || slot->instance == nullptr)
        {
            error = "couldn't load " + desc->name + (loadError.isNotEmpty() ? ": " + loadError : String());
            return {};
        }

        const int role = pluginRole (*slot, kind);
        int index = (int) t->plugins.size();
        if (! position.isVoid() && position.toString().isNotEmpty())
        {
            const auto p = position.toString().trim();
            index = p.equalsIgnoreCase ("first") ? 0 : p.equalsIgnoreCase ("last") ? (int) t->plugins.size()
                                                      : jlimit (0, (int) t->plugins.size(), p.getIntValue() - 1);
        }
        else if (role < 2)
        {
            // Generators before everything else they drive; an instrument before the effects.
            index = (int) t->plugins.size();
            for (size_t i = 0; i < t->plugins.size(); ++i)
            {
                const int other = pluginRole (*t->plugins[i], pluginKind (t->plugins[i]->description));
                if (other > role)
                {
                    index = (int) i;
                    break;
                }
            }
        }

        if (t->isBus())
            devices::startOnReturn (*slot->instance);
        insertPluginAt (*t, index, slot);   // the channel EQ keeps its place among the plug-ins
        if (added != nullptr)
            *added = slot;
        return "Added " + desc->name + " to " + quoted (t->name) + " at position " + String (index + 1)
               + (role == 0 ? " (note generator)" : role == 1 ? " (instrument)" : String());
    };

    auto applyOne = [&] (const var& c, String& error) -> String
    {
        const auto action = c.getProperty ("action", {}).toString().trim().toLowerCase();
        auto needTrack = [&] (const char* key = "track") -> std::shared_ptr<Track>
        {
            auto t = findTrack (c.getProperty (key, {}));
            if (t == nullptr)
                error = "no track called " + quoted (c.getProperty (key, {}).toString()) + " (describe_session lists them).";
            return t;
        };

        if (action == "add_track")
        {
            const auto kindName = c.getProperty ("kind", "audio").toString().trim().toLowerCase();
            const TrackKind kind = kindName == "midi" ? TrackKind::midi
                                 : (kindName == "return" || kindName == "bus") ? TrackKind::bus : TrackKind::audio;
            if (kindName != "midi" && kindName != "audio" && kindName != "return" && kindName != "bus")
            {
                error = "kind must be \"audio\", \"midi\" or \"return\".";
                return {};
            }
            const auto name = c.getProperty ("name", {}).toString().trim();
            if (name.isNotEmpty() && nameTaken (name, nullptr))
            {
                error = "there's already a track called " + quoted (name) + ". Track names must be different so they can be told apart.";
                return {};
            }

            auto t = edit.addTrack (kind, name);
            String line = "Added " + trackWord (*t) + " " + quoted (t->name);

            if (auto* plugins = c.getProperty ("plugins", {}).getArray())
            {
                for (auto& p : *plugins)
                {
                    addPlugin (t, p.toString(), {}, error);
                    if (error.isNotEmpty())
                        return {};
                }
                StringArray chain;
                for (auto& p : t->plugins)
                    chain.add (p->getName());
                if (! chain.isEmpty())
                    line << " with " << chain.joinIntoString (" -> ");
            }
            if (c.hasProperty ("position"))
            {
                const int pos = (int) c["position"];
                edit.moveTrack (t->id, pos - 1);
            }
            return line;
        }

        if (action == "duplicate_track")
        {
            // Like the track menu's Duplicate Track: a copy just below, plug-ins, clips and all.
            auto t = needTrack();
            if (t == nullptr) return {};
            if (! t->holdsClips()) { error = "only an audio or MIDI track can be duplicated."; return {}; }
            const auto name = c.getProperty ("name", {}).toString().trim();
            if (name.isNotEmpty() && nameTaken (name, nullptr))
            {
                error = "there's already a track called " + quoted (name) + ".";
                return {};
            }
            StringArray missing;
            auto copy = edit.duplicateTrack (t->id, [this, &missing] (const PluginDescription& d, const MemoryBlock& state, bool separate)
            {
                auto slot = copyPlugin (d, state, separate);
                if (slot != nullptr && slot->instance == nullptr)
                    missing.addIfNotAlreadyThere (d.name);
                return slot;
            });
            if (copy == nullptr) { error = "couldn't duplicate " + quoted (t->name) + "."; return {}; }
            if (name.isNotEmpty())
                copy->name = name;
            String line = "Duplicated " + quoted (t->name) + " as " + quoted (copy->name) + ", just below it";
            if (! missing.isEmpty())
                line << " (not installed here, kept with their settings: " << missing.joinIntoString (", ") << ")";
            return line;
        }

        if (action == "remove_track")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            if (t->isMaster()) { error = "the master can't be removed."; return {}; }
            if (engine.isRecordingOn (t->id)) { error = quoted (t->name) + " is recording. Stop first, then remove it."; return {}; }
            for (auto& p : t->plugins)
                p->window.reset();
            const auto name = t->name;
            edit.removeTrack (t->id);
            return "Removed " + trackWord (*t) + " " + quoted (name);
        }

        if (action == "rename_track")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            const auto name = c.getProperty ("name", {}).toString().trim();
            if (t->isMaster()) { error = "the master keeps its name."; return {}; }
            if (name.isEmpty()) { error = "give the new \"name\"."; return {}; }
            if (nameTaken (name, t.get())) { error = "there's already a track called " + quoted (name) + "."; return {}; }
            const auto old = t->name;
            t->name = name;
            return "Renamed " + quoted (old) + " to " + quoted (name);
        }

        if (action == "move_track")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            if (t->isMaster() || ! hasKey (c, "position")) { error = t->isMaster() ? "the master doesn't move." : "give \"position\" (1 = first)."; return {}; }
            edit.moveTrack (t->id, (int) c["position"] - 1);
            return "Moved " + quoted (t->name) + " to position " + String ((int) c["position"]);
        }

        if (action == "add_plugin")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            const auto plugin = c.getProperty ("plugin", {}).toString();
            if (plugin.trim().isEmpty()) { error = "give \"plugin\": its name (list_plugins)."; return {}; }
            std::shared_ptr<PluginSlot> slot;
            auto line = addPlugin (t, plugin, c.getProperty ("position", {}), error, &slot);
            if (slot != nullptr && c.hasProperty ("on") && ! (bool) c["on"])
            {
                slot->bypassed = true;
                line << ", bypassed";
            }
            return line;
        }

        if (action == "remove_plugin" || action == "move_plugin" || action == "set_plugin_on")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            auto slot = findPluginOn (*t, c.getProperty ("plugin", {}), error);
            if (slot == nullptr) return {};

            if (action == "remove_plugin")
            {
                slot->window.reset();
                removePluginSlot (*t, slot);
                edit.removePluginLanes (*t, *slot);
                return "Removed " + slot->getName() + " from " + quoted (t->name);
            }
            if (action == "move_plugin")
            {
                if (! hasKey (c, "position")) { error = "give \"position\" (1 = first in the chain)."; return {}; }
                removePluginSlot (*t, slot);
                const int index = jlimit (0, (int) t->plugins.size(), (int) c["position"] - 1);
                insertPluginAt (*t, index, slot);
                return "Moved " + slot->getName() + " on " + quoted (t->name) + " to position " + String (index + 1);
            }
            if (! hasKey (c, "on")) { error = "give \"on\": true to switch it on, false to bypass it."; return {}; }
            slot->bypassed = ! (bool) c["on"];
            return String ((bool) c["on"] ? "Switched on " : "Bypassed ") + slot->getName() + " on " + quoted (t->name);
        }

        if (action == "set_input")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            if (! t->holdsClips()) { error = quoted (t->name) + " is a " + trackWord (*t) + ": only audio and MIDI tracks have inputs."; return {}; }

            // Which channel of the MIDI device(s) the track hears: on its own, or with midi_input.
            String channelLine;
            if (hasKey (c, "midi_input_channel"))
            {
                if (! t->isMidi()) { error = "only MIDI tracks have a MIDI input channel."; return {}; }
                const auto v = c["midi_input_channel"];
                const auto word = v.toString().trim();
                int ch = -1;
                if (word.equalsIgnoreCase ("all"))
                    ch = 0;
                else if (v.isInt() || v.isInt64() || v.isDouble() || (word.isNotEmpty() && word.containsOnly ("0123456789")))
                    ch = (int) (v.isString() ? word.getIntValue() : (int) v);
                if (ch < 0 || ch > 16 || (ch == 0 && ! word.equalsIgnoreCase ("all")))
                {
                    error = "midi_input_channel is \"all\" or 1 to 16.";
                    return {};
                }
                t->midiInputChannel = ch;
                channelLine = ch == 0 ? String ("all channels") : "channel " + String (ch) + " only";
                if (! hasKey (c, "from_track") && ! hasKey (c, "interface_input") && ! hasKey (c, "midi_input") && ! (bool) c.getProperty ("none", false))
                    return quoted (t->name) + " now hears " + channelLine + " of its MIDI input";
            }

            if (hasKey (c, "from_track"))
            {
                auto src = needTrack ("from_track");
                if (src == nullptr) return {};
                if (src == t || ! src->holdsClips() || (t->isMidi() && ! src->isMidi()))
                {
                    error = t->isMidi() ? "a MIDI track takes its notes from another MIDI track." : "an audio track takes its sound from another audio or MIDI track.";
                    return {};
                }
                // No loops: follow the source's own input back.
                int hops = 0;
                for (auto s = src; s != nullptr && s->input.isTrack() && ++hops < 1000; s = edit.findTrack (s->input.track))
                    if (s->input.track == t->id) { error = quoted (src->name) + " already takes its input from " + quoted (t->name) + " (that would be a loop)."; return {}; }

                t->input.track = src->id;
                String line = quoted (t->name) + " now takes " + (t->isMidi() ? "the notes " : "the sound ") + quoted (src->name) + " plays";
                if (! hasKey (c, "monitor") && t->monitor.load() != (int) Monitor::in)
                {
                    batch.remember (t->monitor);
                    t->monitor = (int) Monitor::in;
                    line << " (monitoring set to In, so it plays them without being armed)";
                }
                return line;
            }

            if (hasKey (c, "interface_input"))
            {
                if (! t->isAudio()) { error = "MIDI tracks take a MIDI input: use midi_input."; return {}; }
                const int ch = (int) c["interface_input"] - 1;
                const bool stereo = (bool) c.getProperty ("stereo", false);
                const int available = engine.getInputChannelNames().size();
                if (ch < 0 || ch + (stereo ? 1 : 0) >= available)
                {
                    error = "the interface has " + String (available) + " input(s); interface_input " + String (ch + 1) + (stereo ? " (stereo)" : "") + " isn't one.";
                    return {};
                }
                t->input.track = -1;
                t->input.channel = ch;
                t->input.stereo = stereo;
                return quoted (t->name) + " now records interface input " + String (ch + 1) + (stereo ? "+" + String (ch + 2) : String());
            }

            if (hasKey (c, "midi_input"))
            {
                if (! t->isMidi()) { error = "audio tracks take interface_input or from_track."; return {}; }
                auto wanted = c["midi_input"].toString().trim();
                String value;
                if (wanted.equalsIgnoreCase ("all")) value = "All";
                else if (wanted.equalsIgnoreCase ("none")) value = "None";
                else
                {
                    for (auto& n : engine.getMidiInputNames())
                        if (n.equalsIgnoreCase (wanted) || n.containsIgnoreCase (wanted))
                            value = n;
                    if (value.isEmpty())
                    {
                        error = "no MIDI input called " + quoted (wanted) + " (connected: " + (engine.getMidiInputNames().isEmpty() ? String ("none") : engine.getMidiInputNames().joinIntoString (", ")) + ").";
                        return {};
                    }
                }
                t->input.track = -1;
                t->midiInput = value;
                return quoted (t->name) + "'s MIDI input is now " + value + (channelLine.isNotEmpty() ? ", " + channelLine : String());
            }

            if ((bool) c.getProperty ("none", false))
            {
                t->input = {};
                if (t->isMidi())
                    t->midiInput = "None";
                return quoted (t->name) + " has no input now";
            }

            error = "give one of from_track, interface_input, midi_input or none: true.";
            return {};
        }

        if (action == "set_output")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            if (t->isMaster()) { error = "the master always plays out of the interface."; return {}; }

            if (hasKey (c, "interface_output"))
            {
                const int ch = (int) c["interface_output"] - 1;
                const bool stereo = (bool) c.getProperty ("stereo", true);
                const int available = engine.getOutputChannelNames().size();
                if (ch < 0 || ch + (stereo ? 1 : 0) >= available)
                {
                    error = "the interface has " + String (available) + " output(s); interface_output " + String (ch + 1) + (stereo ? " (stereo)" : "") + " isn't one.";
                    return {};
                }
                t->output = { OutputRoute::Kind::hardware, -1, ch, stereo };
                return quoted (t->name) + " now plays out of interface output " + String (ch + 1) + (stereo ? "+" + String (ch + 2) : String());
            }

            const auto to = c.getProperty ("to", {}).toString().trim();
            if (to.isEmpty() || to.equalsIgnoreCase ("master"))
            {
                t->output = {};
                return quoted (t->name) + " now plays into the master";
            }
            auto bus = findTrack (to);
            if (bus == nullptr || ! bus->isBus())
            {
                error = quoted (to) + " isn't a return. A track plays into the master, a return, or an interface output (interface_output).";
                return {};
            }
            if (t->isBus())
            {
                error = "a return plays into the master or an interface output, not into another return.";
                return {};
            }
            t->output = { OutputRoute::Kind::bus, bus->id, 0, true };
            return quoted (t->name) + " now plays through the return " + quoted (bus->name);
        }

        if (action == "set_send")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            if (! t->holdsClips()) { error = "only audio and MIDI tracks have sends."; return {}; }
            auto bus = needTrack ("return");
            if (bus == nullptr) return {};
            if (! bus->isBus()) { error = quoted (bus->name) + " isn't a return."; return {}; }

            auto send = t->getSend (bus->id, false);
            if (send == nullptr && ! hasKey (c, "level_db"))
            {
                error = "give \"level_db\" for the new send (-12 is a usual reverb send; \"off\" turns it off).";
                return {};
            }
            if (send == nullptr)
                send = t->getSend (bus->id, true);
            else
            {
                batch.remember (send->levelDb);
                batch.remember (send->preFader);
            }

            const auto level = c.getProperty ("level_db", {});
            const bool off = level.toString().equalsIgnoreCase ("off") || level.toString().equalsIgnoreCase ("-inf");
            if (! level.isVoid())
                send->levelDb = off ? kSilenceDb : jlimit (kSilenceDb, 6.0f, (float) (double) level);
            if (hasKey (c, "pre_fader"))
                send->preFader = (bool) c["pre_fader"];
            return off ? "Turned off " + quoted (t->name) + "'s send to " + quoted (bus->name)
                       : quoted (t->name) + " sends to " + quoted (bus->name) + " at " + dbText (send->levelDb.load())
                           + (send->preFader.load() ? " (pre-fader)" : String());
        }

        if (action == "set_mixer")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            StringArray what;
            if (hasKey (c, "volume_db"))
            {
                batch.remember (t->volumeDb);
                t->volumeDb = jlimit (kSilenceDb, 6.0f, (float) (double) c["volume_db"]);
                what.add ("volume " + dbText (t->volumeDb.load()));
            }
            if (hasKey (c, "pan"))
            {
                batch.remember (t->pan);
                t->pan = jlimit (-1.0f, 1.0f, (float) (double) c["pan"]);
                what.add ("pan " + String (t->pan.load(), 2));
            }
            if (hasKey (c, "mute"))
            {
                batch.remember (t->mute);
                t->mute = (bool) c["mute"];
                what.add ((bool) c["mute"] ? "muted" : "unmuted");
            }
            if (hasKey (c, "solo"))
            {
                if (t->isMaster()) { error = "the master can't be soloed."; return {}; }
                batch.remember (t->solo);
                t->solo = (bool) c["solo"];
                what.add ((bool) c["solo"] ? "soloed" : "unsoloed");
            }
            if (what.isEmpty()) { error = "give volume_db, pan, mute or solo."; return {}; }
            return quoted (t->name) + ": " + what.joinIntoString (", ");
        }

        if (action == "set_eq")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            auto& eq = t->eq;
            StringArray what;
            if (hasKey (c, "flat") && (bool) c["flat"])
            {
                eq.reset();
                what.add ("EQ flat");
            }
            // Where the EQ sits: just before a plug-in, or "end" for after them all.
            if (hasKey (c, "before"))
            {
                const auto key = c["before"];
                int at = (int) t->plugins.size();
                if (! key.toString().trim().equalsIgnoreCase ("end"))
                {
                    auto slot = findPluginOn (*t, key, error);
                    if (slot == nullptr) return {};
                    at = (int) std::distance (t->plugins.begin(), std::find (t->plugins.begin(), t->plugins.end(), slot));
                    if (at < t->eqEarliest())
                    {
                        error = "on a MIDI track the EQ goes after the instrument: it has no sound to work on before it.";
                        return {};
                    }
                }
                moveInChain (*t, t->eqIndex(), at);   // just before plug-in `at`: that's its place in the chain
                const int now = t->eqIndex();
                what.add (now >= (int) t->plugins.size() ? String ("EQ after the plug-ins")
                          : "EQ before " + t->plugins[(size_t) now]->getName());
            }
            if (! hasKey (c, "band"))
            {
                if (hasKey (c, "freq_hz") || hasKey (c, "gain_db") || hasKey (c, "q"))
                {
                    error = "say which band: \"low cut\", \"low shelf\", \"bell 1\", \"bell 2\", \"high shelf\" or \"high cut\".";
                    return {};
                }
                if (hasKey (c, "on"))
                {
                    eq.enabled = (bool) c["on"];
                    what.add ((bool) c["on"] ? "EQ on" : "EQ off");
                }
                if (what.isEmpty()) { error = "give a band with freq_hz, gain_db, q or on; or on, flat or before."; return {}; }
                return quoted (t->name) + ": " + what.joinIntoString (", ");
            }

            // Which band: by name ("bell 1", "Low cut", "low-shelf") or 1-6.
            int index = -1;
            const auto bandVar = c["band"];
            if (bandVar.isInt() || bandVar.isInt64() || bandVar.isDouble())
                index = (int) bandVar - 1;
            else
            {
                const auto want = bandVar.toString().toLowerCase().replaceCharacters ("-_", "  ").trim();
                if (want.containsOnly ("0123456789") && want.isNotEmpty())
                    index = want.getIntValue() - 1;
                for (int i = 0; i < ChannelEq::numBands && index < 0; ++i)
                    if (ChannelEq::bandName (i).toLowerCase() == want || ChannelEq::bandName (i).toLowerCase().removeCharacters (" ") == want.removeCharacters (" "))
                        index = i;
            }
            if (! isPositiveAndBelow (index, ChannelEq::numBands))
            {
                error = "there's no band " + quoted (bandVar.toString()) + ": use \"low cut\", \"low shelf\", \"bell 1\", \"bell 2\", \"high shelf\" or \"high cut\".";
                return {};
            }
            auto& band = eq.bands[index];
            const auto name = ChannelEq::bandName (index);

            if (hasKey (c, "freq_hz"))
            {
                const double hz = (double) c["freq_hz"];
                if (! (hz >= ChannelEq::minFreq && hz <= ChannelEq::maxFreq)) { error = "freq_hz is 20 to 20000."; return {}; }
                band.freq = (float) hz;
            }
            if (hasKey (c, "gain_db"))
            {
                if (! band.hasGain()) { error = name + " has no gain: set its freq_hz (it cuts everything past it)."; return {}; }
                const double db = (double) c["gain_db"];
                if (! (db >= -ChannelEq::maxGain && db <= ChannelEq::maxGain)) { error = "gain_db is -18 to +18."; return {}; }
                band.gainDb = (float) db;
            }
            if (hasKey (c, "q"))
            {
                if (! band.hasQ()) { error = name + " has no q (only the bells do)."; return {}; }
                const double q = (double) c["q"];
                if (! (q >= 0.1 && q <= 10.0)) { error = "q is 0.1 to 10."; return {}; }
                band.q = (float) q;
            }
            const bool changedBand = hasKey (c, "freq_hz") || hasKey (c, "gain_db") || hasKey (c, "q");
            if (hasKey (c, "on"))
                band.on = (bool) c["on"];
            else if (changedBand)
                band.on = true;   // changing a band means using it
            if (! changedBand && ! hasKey (c, "on")) { error = "give freq_hz, gain_db, q or on for " + name + "."; return {}; }
            if (band.on.load())
                eq.enabled = true;

            String d = name + " ";
            if (! band.on.load())
                d << "off";
            else
            {
                d << String (roundToInt (band.freq.load())) << " Hz";
                if (band.hasGain()) d << " " << (band.gainDb.load() >= 0 ? "+" : "") << String (band.gainDb.load(), 1) << " dB";
                if (band.hasQ())    d << " Q " << String (band.q.load(), 2);
            }
            what.add ("EQ " + d);
            return quoted (t->name) + ": " + what.joinIntoString (", ");
        }

        if (action == "set_track")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            StringArray what;
            if (hasKey (c, "monitor"))
            {
                if (! t->holdsClips()) { error = "only audio and MIDI tracks have monitoring."; return {}; }
                const auto m = c["monitor"].toString().trim().toLowerCase();
                if (m != "auto" && m != "in" && m != "off") { error = "monitor is \"auto\", \"in\" or \"off\"."; return {}; }
                batch.remember (t->monitor);
                t->monitor = (int) (m == "in" ? Monitor::in : m == "off" ? Monitor::off : Monitor::automatic);
                what.add ("monitoring " + m);
            }
            if (hasKey (c, "arm"))
            {
                if (! t->holdsClips()) { error = "only audio and MIDI tracks can be armed."; return {}; }
                batch.remember (t->arm);
                t->arm = (bool) c["arm"];
                what.add ((bool) c["arm"] ? "armed" : "disarmed");
            }
            if (hasKey (c, "midi_channel"))
            {
                if (! t->isMidi()) { error = "only MIDI tracks have a MIDI channel."; return {}; }
                const int ch = (int) c["midi_channel"];
                if (ch < 1 || ch > 16) { error = "midi_channel is 1 to 16."; return {}; }
                t->midiChannel = ch;
                what.add ("MIDI channel " + String (ch));
            }
            if (what.isEmpty()) { error = "give monitor, arm or midi_channel."; return {}; }
            return quoted (t->name) + ": " + what.joinIntoString (", ");
        }

        if (action == "set_tempo")
        {
            const double bpm = (double) c.getProperty ("bpm", 0.0);
            if (bpm < 20.0 || bpm > 400.0) { error = "bpm is 20 to 400."; return {}; }
            const double here = engine.getHereBeats();
            const auto section = edit.tempoSectionAt (here);
            // By itself, it waits until the looper's loops are fitted to it, as the tempo box does.
            if (changes->size() > 1)
                edit.setTempoAt (here, bpm);
            else if (! engine.changeTempo (here, bpm))
                return "Tempo " + String (bpm, 2) + " BPM on a bar in a moment, once the loops that are playing are fitted to it";
            const auto line = "Tempo " + String (edit.tempoAt (section.from), 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " BPM";
            if (section.point < 0)
                return line + (edit.tempoLane.hasContent() ? " (the song's single tempo: its tempo changes are off)" : "");
            // The song has tempo changes: this is the part the playhead is in.
            return line + " from bar " + barText (section.from) + (section.to >= 0.0 ? " to " + barText (section.to) : " on")
                   + " (the part of the song the playhead is in; set_tempo_changes sets others)";
        }

        if (action == "set_tempo_changes" || action == "clear_tempo_changes")
        {
            if (hasKey (c, "track")) { error = "the tempo belongs to the whole song: no track has a tempo of its own."; return {}; }
            const bool ranged = hasKey (c, "from_bar") || hasKey (c, "to_bar");
            const double from = hasKey (c, "from_bar") ? toBeats ((double) c["from_bar"]) : 0.0;
            const double to = hasKey (c, "to_bar") ? toBeats ((double) c["to_bar"]) : -1.0;
            if (from < 0.0 || (to >= 0.0 && to <= from)) { error = "from_bar is 1 or more, and to_bar after it."; return {}; }
            const String span = ranged ? " from bar " + barText (from) + (to >= 0.0 ? " to " + barText (to) : String()) : String();
            auto lane = edit.tempoLane;

            if (action == "clear_tempo_changes")
            {
                if (! lane.hasContent()) { error = "the song has no tempo changes."; return {}; }
                if (ranged)
                    automation::clearRange (lane, from, to);
                else
                    lane.points.clear();
                if (! lane.hasContent())
                    lane.on = true;
                edit.retime ([&] { edit.tempoLane = lane; });
                edit.changed();
                return "Cleared the tempo changes" + span + (lane.hasContent() ? String() : ": the song plays at " + edit.tempoText() + " BPM");
            }

            auto bpmOf = [&] (const var& v, float& out)
            {
                if (! automation::parseValue (AutoKind::tempo, v.toString(), out)) return false;
                const double typed = v.toString().trim().getDoubleValue();
                return typed >= kMinTempo && typed <= kMaxTempo;
            };
            auto shapeOf = [&] (const var& p, AutoPoint& pt, const char* unless)
            {
                const auto shape = p.getProperty ("shape", unless).toString().trim().toLowerCase();
                if (shape == "straight" || shape == "linear") pt.shape = AutoShape::linear;
                else if (shape == "step" || shape == "hold" || shape.isEmpty()) pt.shape = AutoShape::step;
                else if (shape == "curve" || shape == "bend")
                {
                    pt.shape = AutoShape::curve;
                    pt.tension = jlimit (-1.0f, 1.0f, (float) (double) p.getProperty ("bend", 0.5));
                }
                else return false;
                return true;
            };
            // What the song played up to its first change keeps playing up to it.
            auto keepBefore = [&] (double first)
            {
                if (! lane.hasContent() && first > 1.0e-9)
                    automation::addPoint (lane, { 0.0, (float) edit.tempo, AutoShape::step, 0.0f });
            };

            String what;
            auto* pts = c.getProperty ("points", {}).getArray();
            if (pts != nullptr && ! pts->isEmpty())
            {
                std::vector<AutoPoint> list;
                for (auto& p : *pts)
                {
                    AutoPoint pt;
                    const double bar = (double) p.getProperty ("bar", 0.0);
                    if (bar < 1.0) { error = "each point needs a \"bar\", 1 or more (17.5 is halfway through bar 17)."; return {}; }
                    pt.beat = toBeats (bar);
                    if (! bpmOf (p.hasProperty ("bpm") ? p["bpm"] : p.getProperty ("value", {}), pt.value)) { error = "a point's \"bpm\" is 20 to 400."; return {}; }
                    if (! shapeOf (p, pt, "step")) { error = "\"shape\" is \"step\" (the default), \"straight\" or \"curve\" (with \"bend\", -1 to 1)."; return {}; }
                    if (ranged && (pt.beat < from - 1.0e-6 || (to >= 0.0 && pt.beat > to + 1.0e-6)))
                    {
                        error = "the point at bar " + barText (pt.beat) + " is outside from_bar to to_bar.";
                        return {};
                    }
                    list.push_back (pt);
                }
                std::stable_sort (list.begin(), list.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
                if (ranged)
                {
                    keepBefore (from);
                    automation::replaceRange (lane, list, from, to);
                }
                else
                {
                    lane.points.clear();
                    keepBefore (list.front().beat);
                    for (auto& p : list)
                        automation::addPoint (lane, p);
                }
                StringArray words;
                for (auto& p : list)
                    words.add (automation::formatValue (AutoKind::tempo, p.value).upToFirstOccurrenceOf (" ", false, false) + " at bar " + barText (p.beat));
                what = "Tempo changes" + span + ": " + (words.size() <= 6 ? words.joinIntoString (", ") : String (words.size()) + " points");
            }
            else if (hasKey (c, "start") && hasKey (c, "end"))
            {
                if (! hasKey (c, "from_bar") || ! hasKey (c, "to_bar")) { error = "a gradual change needs from_bar and to_bar."; return {}; }
                AutoPoint a, b, shape;
                if (! bpmOf (c["start"], a.value) || ! bpmOf (c["end"], b.value)) { error = "\"start\" and \"end\" are 20 to 400 BPM."; return {}; }
                if (! shapeOf (c, shape, "straight")) { error = "\"shape\" is \"straight\", \"curve\" (with \"bend\") or \"step\"."; return {}; }
                keepBefore (from);
                // The song holds the new tempo from there, unless a gradual change was already
                // under way there: then it carries on to where that was heading.
                bool heading = false;
                for (size_t i = 0; i + 1 < lane.points.size(); ++i)
                    if (lane.points[i].beat <= to + 1.0e-9 && lane.points[i + 1].beat > to + 1.0e-9)
                        heading = lane.points[i].shape != AutoShape::step;
                automation::ramp (lane, from, to, a.value, b.value, shape.shape, shape.tension);
                if (! heading)
                    for (auto& p : lane.points)
                        if (std::abs (p.beat - to) < 1.0e-6)
                            p.shape = AutoShape::step;
                what = "Tempo goes from " + automation::formatValue (AutoKind::tempo, a.value) + " to " + automation::formatValue (AutoKind::tempo, b.value)
                       + " over bars " + barText (from) + " to " + barText (to);
            }
            else
            {
                error = "give \"points\" ([{\"bar\", \"bpm\"}, ...]), or a gradual change: from_bar, to_bar, \"start\" and \"end\" (BPM).";
                return {};
            }
            lane.on = c.getProperty ("lane_on", true);
            lane.shown = true;
            edit.retime ([&] { edit.tempoLane = lane; });
            edit.changed();
            if (! lane.on)
                what << ". They're off (lane_on false): the song plays at " << edit.tempoText() << " BPM";
            return what;
        }

        if (action == "set_keys")
        {
            // With a track: that track's own keys (an empty list: it follows the song again).
            std::shared_ptr<Track> onTrack;
            if (hasKey (c, "track"))
            {
                onTrack = needTrack();
                if (onTrack == nullptr) return {};
                if (! onTrack->holdsClips()) { error = "only audio and MIDI tracks have keys of their own."; return {}; }
            }
            const String where = onTrack != nullptr ? " on " + quoted (onTrack->name) : String();
            auto* list = c.getProperty ("keys", {}).getArray();
            if (list == nullptr) { error = "set_keys needs \"keys\": a list of {\"bar\", \"key\"} (empty to clear the lane)."; return {}; }
            const bool ranged = hasKey (c, "from_bar") || hasKey (c, "to_bar");
            const double from = hasKey (c, "from_bar") ? toBeats ((double) c["from_bar"]) : 0.0;
            const double to = hasKey (c, "to_bar") ? toBeats ((double) c["to_bar"]) : -1.0;
            if (from < 0.0 || (to >= 0.0 && to <= from)) { error = "from_bar is 1 or more, and to_bar after it."; return {}; }

            std::vector<KeyChange> wanted;
            for (auto& v : *list)
            {
                const double bar = (double) v.getProperty ("bar", 0.0);
                if (bar < 1.0) { error = "each key needs a \"bar\", 1 or more."; return {}; }
                const auto name = v.getProperty ("key", {}).toString();
                auto parsed = keys::parse (name);
                if (! parsed)
                {
                    StringArray scales;
                    for (auto sc : keys::allScales())
                        scales.add (keys::scaleName (sc));
                    error = quoted (name) + " isn't a key Lathe knows. Give a root (C, F#, Bb...) and one of: "
                            + scales.joinIntoString (", ") + ".";
                    return {};
                }
                const double beat = toBeats (bar);
                if (ranged && (beat < from - 1.0e-6 || (to >= 0.0 && beat >= to - 1.0e-6)))
                {
                    error = "bar " + barText (beat) + " is outside from_bar to to_bar.";
                    return {};
                }
                wanted.push_back ({ beat, parsed->first, parsed->second });
            }
            edit.replaceKeys (wanted, from, to, onTrack.get());

            if (wanted.empty())
            {
                if (onTrack != nullptr && onTrack->keys.empty())
                    return quoted (onTrack->name) + " follows the song's key";
                return ranged ? "Cleared the keys" + where + " from bar " + barText (from) + (to >= 0.0 ? " to " + barText (to) : String())
                              : String ("Cleared the key lane");
            }
            keys::tidy (wanted);
            StringArray words;
            for (auto& k : wanted)
                words.add ("bar " + barText (k.beat) + " " + keys::keyName (k));
            return "Keys" + where + ": " + words.joinIntoString (", ");
        }

        if (action == "set_time_signature")
        {
            const int num = (int) c.getProperty ("numerator", 0), den = (int) c.getProperty ("denominator", 0);
            if (num < 1 || num > 32 || (den != 2 && den != 4 && den != 8 && den != 16))
            {
                error = "numerator is 1 to 32 and denominator 2, 4, 8 or 16.";
                return {};
            }
            edit.timeSigNum = num;
            edit.timeSigDen = den;
            return "Time signature " + String (num) + "/" + String (den);
        }

        if (action == "set_automation" || action == "clear_automation" || action == "set_lfo")
        {
            auto t = needTrack();
            if (t == nullptr) return {};
            const bool clearing = action == "clear_automation";
            const bool lfoAction = action == "set_lfo";
            if (c.getProperty ("lane", {}).toString().trim().equalsIgnoreCase ("tempo"))
            {
                error = "the tempo belongs to the whole song, not to a track: use set_tempo_changes (or clear_tempo_changes), without \"track\".";
                return {};
            }

            // Which lane: volume, pan, mute, a send (with "return", or "send:Verb"), or a plug-in's
            // parameter ("plugin" with "plugin" and "param", or "plugin:Poly Synth/Cutoff").
            auto laneArg = c.getProperty ("lane", {}).toString().trim();
            std::optional<AutoTarget> target;
            String retName = c.getProperty ("return", {}).toString().trim();
            AudioProcessorParameter* param = nullptr;
            if (laneArg.startsWithIgnoreCase ("plugin") || laneArg.startsWithIgnoreCase ("param")
                || (laneArg.isEmpty() && hasKey (c, "param")))
            {
                var pluginKey = c.getProperty ("plugin", {}), paramKey = c.getProperty ("param", {});
                if (const auto rest = laneArg.fromFirstOccurrenceOf (":", false, false).trim(); rest.isNotEmpty())
                {
                    pluginKey = rest.upToLastOccurrenceOf ("/", false, false).trim();
                    paramKey = rest.fromLastOccurrenceOf ("/", false, false).trim();
                    if (! rest.contains ("/")) { error = "write a plug-in lane as \"plugin:Poly Synth/Cutoff\" (or give \"plugin\" and \"param\")."; return {}; }
                }
                if (pluginKey.toString().trim().isEmpty() || paramKey.toString().trim().isEmpty())
                {
                    error = "a plug-in lane needs \"plugin\" (its name or position on the track) and \"param\" (as get_plugin_params lists it).";
                    return {};
                }
                auto slot = findPluginOn (*t, pluginKey, error);
                if (slot == nullptr) return {};
                if (slot->instance == nullptr)
                {
                    // Not installed here: its lanes can still be cleared, by the name they remember.
                    for (auto& l : t->automation)
                        if (l.target.kind == AutoKind::param && l.target.plugin == slot->uid
                            && (l.target.param == paramKey.toString() || l.target.name.equalsIgnoreCase (paramKey.toString().trim())))
                            target = l.target;
                    if (! target || ! clearing) { error = slot->getName() + " isn't installed on this computer, so its parameters can't be automated here."; return {}; }
                }
                else
                {
                    param = findParam (*slot->instance, paramKey, error);
                    if (param == nullptr) return {};
                    if (! param->isAutomatable()) { error = quoted (param->getName (64).trim()) + " on " + slot->getName() + " can't be automated."; return {}; }
                    target = Edit::parameterTarget (*slot, *param);
                }
            }
            else if (laneArg.startsWithIgnoreCase ("send"))
            {
                const auto rest = laneArg.fromFirstOccurrenceOf (":", false, false).trim();
                const auto rest2 = laneArg.substring (4).trim().trimCharactersAtStart (" ").fromFirstOccurrenceOf ("to ", false, true).trim();
                if (retName.isEmpty())
                    retName = rest.isNotEmpty() ? rest : rest2;
                if (! t->holdsClips()) { error = "only audio and MIDI tracks have sends."; return {}; }
                auto bus = findTrack (retName);
                if (bus == nullptr || ! bus->isBus()) { error = "give the send's \"return\" (one of the returns describe_session lists)."; return {}; }
                if (t->getSend (bus->id, false) == nullptr)
                {
                    error = quoted (t->name) + " doesn't send to " + quoted (bus->name) + " yet: add the send first (set_send, level_db \"off\" is fine).";
                    return {};
                }
                target = AutoTarget::send (bus->uid);
            }
            else if (laneArg.equalsIgnoreCase ("volume") || laneArg.equalsIgnoreCase ("fader")) target = AutoTarget::volume();
            else if (laneArg.equalsIgnoreCase ("pan"))  target = AutoTarget::pan();
            else if (laneArg.equalsIgnoreCase ("mute")) target = AutoTarget::mute();
            else if (laneArg.isEmpty() && clearing) {}
            else { error = "\"lane\" is \"volume\", \"pan\", \"mute\", \"send\" (with \"return\") or \"plugin\" (with \"plugin\" and \"param\")."; return {}; }
            if (target && target->kind == AutoKind::mute && t->isMaster()) { error = "the master has no mute lane."; return {}; }

            const bool ranged = hasKey (c, "from_bar") || hasKey (c, "to_bar");
            const double from = hasKey (c, "from_bar") ? toBeats ((double) c["from_bar"]) : 0.0;
            const double to = hasKey (c, "to_bar") ? toBeats ((double) c["to_bar"]) : -1.0;
            if (from < 0.0 || (to >= 0.0 && to < from)) { error = "from_bar is 1 or more, and to_bar after it."; return {}; }
            const String span = ranged ? " from bar " + barText (from) + (to >= 0.0 ? " to " + barText (to) : String()) : String();

            if (lfoAction)
                return setLfo (c, *t, *target, ranged, from, to, error);

            if (clearing)
            {
                int n = 0;
                for (auto& l : t->automation)
                {
                    if (! l.isKnown() || (target && l.target != *target) || ! l.hasContent())
                        continue;
                    if (ranged)
                    {
                        automation::clearRange (l, from, to);
                        // LFO regions in the range go; ones over its edges are trimmed back.
                        if (! l.lfos.empty())
                        {
                            LfoRegion cut;
                            cut.start = from;
                            cut.end = to >= 0.0 ? to : 1.0e9;
                            const int i = automation::addLfo (l, cut, edit.beatsPerBar(), edit.tempoMap());
                            automation::removeLfo (l, i);
                        }
                    }
                    else
                    {
                        l.points.clear();
                        l.lfos.clear();
                    }
                    ++n;
                }
                for (auto& l : t->automation)
                    if (l.isKnown() && (! target || l.target == *target))
                        edit.reenableAutomation (t.get(), &l.target);
                auto laneWords = [&] { return target->kind == AutoKind::param ? edit.laneName (*t, *target) : edit.laneName (*target).toLowerCase(); };
                if (n == 0) { error = quoted (t->name) + " has no " + (target ? laneWords() + " " : String()) + "automation to clear."; return {}; }
                return "Cleared " + (target ? laneWords() + " automation" : String ("automation")) + " on " + quoted (t->name) + span;
            }

            const auto kind = target->kind;
            String valueError;
            auto valueOf = [&] (const var& v, float& out) -> bool
            {
                if (param != nullptr)
                {
                    // In the parameter's own units, as set_plugin_params takes them ("2.5 kHz",
                    // 40, "Saw", on/off), or "25%" of the knob's travel.
                    const auto text = v.toString().trim();
                    if (v.isString() && text.endsWith ("%") && ! param->getLabel().contains ("%")
                        && ! param->getCurrentValueAsText().contains ("%"))
                        return automation::parseValue (AutoKind::param, text, out);
                    String note;
                    valueError.clear();
                    if (auto n = parseValue (*param, v, valueError, note))
                    {
                        out = automation::clampValue (*target, *n);
                        return true;
                    }
                    return false;
                }
                if (v.isBool()) { out = (bool) v ? 1.0f : 0.0f; return kind == AutoKind::mute; }
                if (v.isInt() || v.isInt64() || v.isDouble())
                {
                    out = automation::clampValue (kind, (float) (double) v);
                    return true;
                }
                return automation::parseValue (kind, v.toString(), out);
            };
            auto shapeOf = [&] (const var& p, AutoPoint& pt) -> bool
            {
                const auto shape = p.getProperty ("shape", "straight").toString().trim().toLowerCase();
                if (shape == "straight" || shape == "linear" || shape.isEmpty()) pt.shape = AutoShape::linear;
                else if (shape == "step" || shape == "hold") pt.shape = AutoShape::step;
                else if (shape == "curve" || shape == "bend")
                {
                    pt.shape = AutoShape::curve;
                    pt.tension = jlimit (-1.0f, 1.0f, (float) (double) p.getProperty ("bend", 0.5));
                }
                else return false;
                return true;
            };
            const String units = kind == AutoKind::param ? "in the parameter's own units, as get_plugin_params shows them (a number, \"2.5 kHz\", a choice's name, on/off), or \"25%\" of the knob's travel"
                               : kind == AutoKind::pan ? "-1 (left) to 1 (right), or \"30% L\", \"C\""
                               : kind == AutoKind::mute ? "\"muted\" or \"on\" (true/false)"
                                                        : "dB, -70 (or \"-inf\") to +6";

            std::vector<AutoPoint> list;
            if (auto* pts = c.getProperty ("points", {}).getArray())
            {
                for (auto& p : *pts)
                {
                    const double bar = (double) p.getProperty ("bar", 0.0);
                    if (bar < 1.0) { error = "each point needs a \"bar\", 1 or more (17.5 is halfway through bar 17)."; return {}; }
                    AutoPoint pt;
                    pt.beat = toBeats (bar);
                    if (! valueOf (p.getProperty ("value", {}), pt.value)) { error = valueError.isNotEmpty() ? valueError : "a point's \"value\" is " + units + "."; return {}; }
                    if (! shapeOf (p, pt)) { error = "\"shape\" is \"straight\" (the default), \"curve\" (with \"bend\", -1 to 1) or \"step\"."; return {}; }
                    if (ranged && (pt.beat < from - 1.0e-6 || (to >= 0.0 && pt.beat > to + 1.0e-6)))
                    {
                        error = "the point at bar " + barText (pt.beat) + " is outside from_bar to to_bar.";
                        return {};
                    }
                    list.push_back (pt);
                }
            }
            const bool isRamp = list.empty() && hasKey (c, "start") && hasKey (c, "end");
            if (list.empty() && ! isRamp)
            {
                error = "give \"points\" ([{\"bar\", \"value\"}, ...]), or a ramp: from_bar, to_bar, \"start\" and \"end\".";
                return {};
            }

            const bool hadLane = Edit::findLane (*t, *target) != nullptr && ! Edit::findLane (*t, *target)->points.empty();
            const bool wasOverridden = edit.isOverridden (*t, *target);
            auto& lane = edit.laneFor (*t, *target);
            lane.on = c.getProperty ("lane_on", true);
            String what;
            if (isRamp)
            {
                if (! hasKey (c, "from_bar") || ! hasKey (c, "to_bar") || to <= from) { error = "a ramp needs from_bar and to_bar (after it)."; return {}; }
                float a = 0.0f, b = 0.0f;
                if (! valueOf (c["start"], a) || ! valueOf (c["end"], b)) { error = valueError.isNotEmpty() ? valueError : "\"start\" and \"end\" are " + units + "."; return {}; }
                AutoPoint shape;
                if (! shapeOf (c, shape)) { error = "\"shape\" is \"straight\", \"curve\" (with \"bend\") or \"step\"."; return {}; }
                automation::ramp (lane, from, to, a, b, shape.shape, shape.tension);
                what = edit.laneName (*t, *target) + " on " + quoted (t->name) + " ramps " + edit.formatLaneValue (*t, *target, a) + " to "
                       + edit.formatLaneValue (*t, *target, b) + " over bars " + barText (from) + " to " + barText (to);
            }
            else
            {
                if (ranged) automation::replaceRange (lane, list, from, to);
                else
                {
                    lane.points = list;
                    automation::sort (lane);
                }
                what = edit.laneName (*t, *target) + " automation on " + quoted (t->name) + ": " + String ((int) list.size())
                       + (list.size() == 1 ? " point" : " points") + span;
            }
            edit.reenableAutomation (t.get(), &*target);
            if (! hadLane)
                what << (kind == AutoKind::param ? " (before its first point it holds there; with the lane off, the knob stays where the lane left it)"
                                                 : " (before its first point it holds there; the control's own value is kept for when the lane is off)");
            if (wasOverridden)
                what << ". The person had moved that control, overriding the lane; it plays the lane again now";
            if (! lane.on)
                what << ". The lane is off (lane_on false): it doesn't play";
            return what;
        }

        error = action.isEmpty() ? "each change needs an \"action\"." : "unknown action " + quoted (action) + ".";
        return {};
    };

    for (int i = 0; i < changes->size(); ++i)
    {
        String error;
        const auto line = applyOne (changes->getReference (i), error);
        if (error.isNotEmpty())
        {
            for (auto it = batch.revert.rbegin(); it != batch.revert.rend(); ++it)
                (*it)();
            edit.discardUncommitted();
            const auto action = changes->getReference (i).getProperty ("action", "?").toString();
            return toolText ("Change " + String (i + 1) + " (" + action + "): " + error
                             + "\nNothing was changed. Fix that one and send the whole list again.", true);
        }
        done.add (line);
    }

    edit.changed();
    edit.labelNextStep (done.size() == 1 ? done[0]
                        : done.size() == 2 ? done[0] + "; " + done[1]
                        : done[0] + "; " + done[1] + " and " + String (done.size() - 2) + " more", true);
    edit.commitUndoStep();

    status = "AI assistant: " + (done.size() == 1 ? done[0] : String (done.size()) + " changes to the session")
             + ". Cmd/Ctrl+Z undoes it.";

    String text = "Done. In Lathe this is one undo step (Cmd/Ctrl+Z), volume, pan, send levels, EQ and automation included; "
                  "mute, solo, monitoring and arm change live and stay as they are on undo.\n";
    for (auto& d : done)
        text << "- " << d << "\n";
    const auto problems = findProblems();
    if (! problems.isEmpty())
    {
        text << "\nWorth checking:\n";
        for (auto& p : problems)
            text << "- " << p << "\n";
    }
    return toolText (text.trimEnd());
}


//==============================================================================
// Plug-in settings: every plug-in publishes its parameters to the host (Lathe's own devices
// and VST3s alike), so the assistant can read and turn any knob by name. Like turning a knob
// in Lathe, it isn't an undo step: the reply gives the old values so they can be put back.

namespace
{
constexpr int kMaxListedParams = 400;

/** JUCE-made VST3s expose a parameter per MIDI controller; nobody wants those listed. */
bool isHiddenParam (AudioProcessorParameter& p)
{
    return p.getName (64).startsWith ("MIDI CC ");
}

String paramId (AudioProcessorParameter& p)
{
    if (auto* w = dynamic_cast<AudioProcessorParameterWithID*> (&p))
        return w->paramID;
    if (auto* h = dynamic_cast<HostedAudioProcessorParameter*> (&p))
        return h->getParameterID();
    return String (p.getParameterIndex());
}

String paramText (AudioProcessorParameter& p, float normalised)
{
    auto text = p.getText (normalised, 64).trim();
    if (const auto unit = p.getLabel().trim(); unit.isNotEmpty() && ! text.endsWithIgnoreCase (unit))
        text << " " << unit;
    return text;
}

String currentText (AudioProcessorParameter& p)   { return paramText (p, p.getValue()); }

/** The few values a switch or a menu can take; empty for a continuous control. */
StringArray choicesOf (AudioProcessorParameter& p)
{
    if (auto* c = dynamic_cast<AudioParameterChoice*> (&p))
        return c->choices;
    if (! p.isDiscrete() && ! p.isBoolean())
        return {};
    auto all = p.getAllValueStrings();
    return all.size() <= 64 ? all : StringArray();
}

std::vector<AudioProcessorParameter*> visibleParams (AudioPluginInstance& instance)
{
    std::vector<AudioProcessorParameter*> out;
    for (auto* p : instance.getParameters())
        if (! isHiddenParam (*p))
            out.push_back (p);
    return out;
}

/** A parameter by id, exact name, 1-based number (as get_plugin_params lists them) or a
    unique partial name. */
AudioProcessorParameter* findParam (AudioPluginInstance& instance, const var& key, String& error)
{
    const auto params = visibleParams (instance);
    const auto wanted = key.toString().trim();
    if (wanted.isEmpty())
    {
        error = "say which parameter (\"param\": its name, id or number).";
        return nullptr;
    }
    for (auto* p : params)
        if (paramId (*p) == wanted)
            return p;
    for (auto* p : params)
        if (p->getName (64).trim().equalsIgnoreCase (wanted))
            return p;
    if (key.isInt() || key.isInt64() || key.isDouble() || wanted.containsOnly ("0123456789"))
    {
        const int n = key.isString() ? wanted.getIntValue() : (int) key;
        if (n >= 1 && n <= (int) params.size())
            return params[(size_t) n - 1];
    }
    std::vector<AudioProcessorParameter*> partial;
    for (auto* p : params)
        if (p->getName (64).containsIgnoreCase (wanted))
            partial.push_back (p);
    if (partial.size() == 1)
        return partial.front();
    if (partial.size() > 1)
    {
        StringArray names;
        for (auto* p : partial)
            names.add (quoted (p->getName (64).trim()));
        error = quoted (wanted) + " could be " + names.joinIntoString (", ") + ". Use the exact name or id.";
        return nullptr;
    }
    error = "no parameter called " + quoted (wanted) + ". get_plugin_params lists them.";
    return nullptr;
}

/** The normalised (0-1) value a requested value means for this parameter. Numbers are in the
    parameter's own units (Hz, dB, %, seconds), as the plug-in shows them; text can be a menu
    choice ("Simple 808"), on/off for a switch, or what the plug-in displays ("2.5 kHz"). */
std::optional<float> parseValue (AudioProcessorParameter& p, const var& value, String& error, String& note)
{
    const auto choices = choicesOf (p);
    auto* ranged = dynamic_cast<RangedAudioParameter*> (&p);
    const bool isSwitch = p.isBoolean() || (choices.size() == 2 && dynamic_cast<AudioParameterChoice*> (&p) == nullptr);

    if (value.isBool() || (isSwitch && value.isString()
                           && StringArray { "on", "off", "true", "false", "yes", "no" }.contains (value.toString().trim(), true)))
    {
        const auto s = value.toString().trim().toLowerCase();
        const bool on = value.isBool() ? (bool) value : (s == "on" || s == "true" || s == "yes");
        return on ? 1.0f : 0.0f;
    }

    if (value.isString())
    {
        const auto text = value.toString().trim();
        if (! choices.isEmpty())
        {
            int match = -1, partials = 0;
            for (int i = 0; i < choices.size(); ++i)
                if (choices[i].trim().equalsIgnoreCase (text))
                    match = i;
            if (match < 0)
                for (int i = 0; i < choices.size(); ++i)
                    if (choices[i].containsIgnoreCase (text))
                    {
                        match = i;
                        ++partials;
                    }
            if (match >= 0 && partials <= 1)
                return choices.size() > 1 ? (float) match / (float) (choices.size() - 1) : 0.0f;
            error = quoted (text) + (partials > 1 ? " could be more than one of " : " isn't one of ")
                    + quoted (p.getName (64).trim()) + "'s choices: " + choices.joinIntoString (", ") + ".";
            return std::nullopt;
        }
        if (! text.containsAnyOf ("0123456789-."))
        {
            error = quoted (p.getName (64).trim()) + " takes a number" + (ranged != nullptr ? " from "
                    + String (ranged->getNormalisableRange().start) + " to " + String (ranged->getNormalisableRange().end) : String())
                    + ", not " + quoted (text) + ".";
            return std::nullopt;
        }
        // "75%" on a control that runs 0 to 1 (shown as a percentage) means 0.75.
        if (ranged != nullptr && text.endsWithChar ('%') && ranged->getNormalisableRange().end <= 1.0f)
            return ranged->convertTo0to1 (jlimit (ranged->getNormalisableRange().start, ranged->getNormalisableRange().end,
                                                  text.dropLastCharacters (1).trim().getFloatValue() / 100.0f));
        // Lathe's own knobs read only a plain number from text, so units are worked out here:
        // "2.5 kHz" is 2500 on a control in Hz, "1.2 s" is 1200 on one in milliseconds.
        if (ranged != nullptr && dynamic_cast<AudioParameterFloat*> (&p) != nullptr)
        {
            const auto lower = text.toLowerCase().removeCharacters (" ");
            double x = lower.getDoubleValue();
            const auto unitsOf = [&] (float v) { return ranged->getText (ranged->convertTo0to1 (v), 32).toLowerCase(); };
            const bool inMs = unitsOf (ranged->getNormalisableRange().start).contains ("ms");
            if (lower.endsWith ("khz") || (lower.endsWith ("k") && ! lower.endsWith ("db")))
                x *= 1000.0;
            else if (inMs && lower.endsWith ("s") && ! lower.endsWith ("ms"))
                x *= 1000.0;
            const auto& r = ranged->getNormalisableRange();
            const auto clamped = jlimit ((double) r.start, (double) r.end, x);
            if (clamped != x)
                note = text + " is outside the knob's range, so it's " + ranged->getText (ranged->convertTo0to1 ((float) clamped), 32);
            return ranged->convertTo0to1 ((float) clamped);
        }
        return jlimit (0.0f, 1.0f, p.getValueForText (text));
    }

    if (value.isInt() || value.isInt64() || value.isDouble())
    {
        const double x = (double) value;
        if (ranged != nullptr)
        {
            const auto& r = ranged->getNormalisableRange();
            const auto clamped = jlimit ((double) r.start, (double) r.end, x);
            if (clamped != x)
                note = String (x) + " is outside " + String (r.start) + " to " + String (r.end) + ", so it's " + String (clamped);
            return ranged->convertTo0to1 ((float) clamped);
        }
        // A VST3's parameter: the plug-in reads the number as it would read typed text.
        return jlimit (0.0f, 1.0f, p.getValueForText (String (x)));
    }

    error = "give \"value\" as a number, text or true/false.";
    return std::nullopt;
}
} // namespace

var Tools::getPluginParams (const var& args) const
{
    auto t = findTrack (args.getProperty ("track", {}));
    if (t == nullptr)
        return toolText ("No track called \"" + args.getProperty ("track", {}).toString() + "\". describe_session lists them.", true);
    String error;
    auto slot = findPluginOn (*t, args.getProperty ("plugin", {}), error);
    if (slot == nullptr)
        return toolText (error, true);
    if (slot->instance == nullptr)
        return toolText (slot->getName() + " on " + quoted (t->name) + " isn't installed or hasn't been scanned, so its settings can't be read.", true);

    const auto search = args.getProperty ("search", {}).toString().trim();
    const auto params = visibleParams (*slot->instance);
    Array<var> list;
    int matched = 0;
    for (size_t i = 0; i < params.size(); ++i)
    {
        auto& p = *params[i];
        const auto name = p.getName (64).trim();
        if (search.isNotEmpty() && ! name.containsIgnoreCase (search) && ! paramId (p).containsIgnoreCase (search))
            continue;
        if (++matched > kMaxListedParams)
            continue;
        var o = obj();
        set (o, "number", (int) i + 1);
        set (o, "name", name);
        set (o, "id", paramId (p));
        set (o, "value", currentText (p));
        if (const auto choices = choicesOf (p); ! choices.isEmpty())
        {
            Array<var> c;
            for (auto& s : choices)
                c.add (s.trim());
            set (o, "choices", c);
        }
        else if (auto* r = dynamic_cast<RangedAudioParameter*> (&p))
        {
            set (o, "min", rounded (r->getNormalisableRange().start));
            set (o, "max", rounded (r->getNormalisableRange().end));
            if (p.getLabel().trim().isNotEmpty())
                set (o, "unit", p.getLabel().trim());
        }
        set (o, "default", paramText (p, p.getDefaultValue()));
        if (const auto* lane = Edit::findLane (*t, Edit::parameterTarget (*slot, p)); lane != nullptr && ! lane->points.empty())
            set (o, "automation", ! lane->on ? "a lane, off" : edit.isOverridden (*t, lane->target) ? "a lane, overridden" : "a lane plays it (value is where it is now)");
        list.add (o);
    }

    var result = obj();
    set (result, "track", t->name);
    set (result, "plugin", slot->getName());
    set (result, "position", (int) (std::find (t->plugins.begin(), t->plugins.end(), slot) - t->plugins.begin()) + 1);
    set (result, "parameters", list);
    if (matched > kMaxListedParams)
        set (result, "more", String (matched - kMaxListedParams) + " more not shown: narrow it with search.");
    set (result, "how_to_set", "set_plugin_params with param (name, id or number) and value: a choice's text, true/false, "
                               "or a number in the parameter's own units (min to max).");
    return toolText (JSON::toString (result, true, 4));
}

var Tools::setPluginParams (const var& args, String& status)
{
    auto t = findTrack (args.getProperty ("track", {}));
    if (t == nullptr)
        return toolText ("No track called \"" + args.getProperty ("track", {}).toString() + "\". describe_session lists them.", true);
    String error;
    auto slot = findPluginOn (*t, args.getProperty ("plugin", {}), error);
    if (slot == nullptr)
        return toolText (error, true);
    if (slot->instance == nullptr)
        return toolText (slot->getName() + " on " + quoted (t->name) + " isn't installed or hasn't been scanned, so its settings can't be changed.", true);
    auto* changes = args.getProperty ("params", {}).getArray();
    if (changes == nullptr || changes->isEmpty())
        return toolText ("Give \"params\": a list of {param, value}.", true);

    // Work out every value first, so a mistake in one changes nothing.
    struct Planned { AudioProcessorParameter* param; float value; String note; };
    std::vector<Planned> plan;
    for (int i = 0; i < changes->size(); ++i)
    {
        const auto& c = changes->getReference (i);
        String why, note;
        auto* p = findParam (*slot->instance, c.getProperty ("param", {}), why);
        std::optional<float> v;
        if (p != nullptr)
        {
            if (c.hasProperty ("normalized"))
                v = jlimit (0.0f, 1.0f, (float) (double) c["normalized"]);
            else if (c.hasProperty ("value"))
                v = parseValue (*p, c["value"], why, note);
            else
                why = "give \"value\" for " + quoted (p->getName (64).trim()) + ".";
        }
        if (p == nullptr || ! v.has_value())
            return toolText ("Nothing was changed. Change " + String (i + 1) + ": " + why, true);
        plan.push_back ({ p, *v, note });
    }

    StringArray done;
    for (auto& step : plan)
    {
        auto& p = *step.param;
        const auto before = currentText (p);
        const auto target = Edit::parameterTarget (*slot, p);
        const bool wasAutomated = edit.isAutomated (*t, target);
        p.beginChangeGesture();
        p.setValueNotifyingHost (step.value);
        p.endChangeGesture();
        if (wasAutomated)
            edit.overrideAutomation (*t, target);   // as turning the knob does
        String line = p.getName (64).trim() + ": " + before + " -> " + currentText (p);
        if (step.note.isNotEmpty())
            line << " (" << step.note << ")";
        if (wasAutomated)
            line << " (it has an automation lane: that's overridden now, so this value plays; set_automation on it plays the lane again)";
        done.add (line);
    }
    edit.markDirty();
    edit.sendChangeMessage();

    status = "AI assistant: " + slot->getName() + " on " + t->name + ": "
             + (done.size() == 1 ? done[0] : String (done.size()) + " settings changed");
    const bool undoable = dynamic_cast<UndoableSettings*> (slot->instance.get()) != nullptr;   // the Drum and Keys Samplers' are
    String text = "Changed " + slot->getName() + " on " + quoted (t->name)
                  + (undoable ? String (". Each change is an undo step in Lathe; the old values are on the left.\n")
                              : String (". Like turning a knob in Lathe, this isn't an undo step; the old values are on the left.\n"));
    for (auto& d : done)
        text << "- " << d << "\n";
    return toolText (text);
}

//==============================================================================
// The project itself: File > New, Open, Save and Export. New and Open replace what's open, so
// unsaved changes stop them unless the call says what to do with them.

namespace
{
String projectNameOf (const File& f)   { return f.getFileNameWithoutExtension(); }

/** Projects in the projects folder: Name/Name.lathe, newest first. */
Array<File> projectFiles (const File& dir)
{
    Array<File> out;
    for (auto& folder : dir.findChildFiles (File::findDirectories, false))
        if (auto f = folder.getChildFile (folder.getFileName() + kProjectExtension); f.existsAsFile())
            out.add (f);
    std::sort (out.begin(), out.end(), [] (const File& a, const File& b) { return a.getLastModificationTime() > b.getLastModificationTime(); });
    return out;
}

String namesOf (const Array<File>& files, int most = 12)
{
    StringArray names;
    for (int i = 0; i < jmin (most, files.size()); ++i)
        names.add (quoted (projectNameOf (files[i])));
    if (files.size() > most)
        names.add ("and " + String (files.size() - most) + " more");
    return names.joinIntoString (", ");
}

/** By name (any case), exact first, then a unique partial match. */
File findByName (const Array<File>& files, const String& wanted, String& error, const char* what)
{
    for (auto& f : files)
        if (projectNameOf (f).equalsIgnoreCase (wanted))
            return f;
    Array<File> partial;
    for (auto& f : files)
        if (projectNameOf (f).containsIgnoreCase (wanted))
            partial.add (f);
    if (partial.size() == 1)
        return partial[0];
    error = partial.size() > 1 ? quoted (wanted) + " could be " + namesOf (partial) + ". Use the full name."
                               : String ("No ") + what + " called " + quoted (wanted)
                                     + (files.isEmpty() ? String (". There aren't any yet.") : ". There's " + namesOf (files) + ".");
    return {};
}
} // namespace

String Tools::settleUnsaved (const var& args, const String& doing)
{
    engine.finishAllRecording();   // (into launch slots; the arrangement's was refused already)
    if (! edit.dirty)
        return {};
    const auto choice = args.getProperty ("unsaved", {}).toString().trim().toLowerCase();
    if (choice == "discard")
    {
        edit.removeAutosave();   // or it'd be offered back as if Lathe had crashed
        return {};
    }
    if (choice == "save")
    {
        if (edit.projectFile == File())
            return quoted (edit.getName()) + " has never been saved, so there's nowhere to save it. Save it with save_project "
                   "and a name first, or pass unsaved \"discard\" to drop it.";
        if (! project.save)
            return "Lathe can't save from here.";
        if (const auto error = project.save (File()); error.isNotEmpty())
            return "Couldn't save " + quoted (edit.getName()) + " first, so nothing else was done: " + error;
        return {};
    }
    return quoted (edit.getName()) + " has unsaved changes. To " + doing + ", say what to do with them: unsaved \"save\" "
           "(or save_project first), or \"discard\". Ask the person if you aren't sure.";
}

var Tools::newProject (const var& args, String& status)
{
    if (const auto busy = busyReason(); busy.isNotEmpty())
        return toolText (busy, true);
    if (! project.newProject)
        return toolText ("Lathe can't make a new project from here.", true);

    File templateFile;
    const auto templateName = args.getProperty ("template", {}).toString().trim();
    if (templateName.isNotEmpty())
    {
        Array<File> templates;
        for (auto& f : project.templatesDir.findChildFiles (File::findFiles, false, "*" + String (kProjectExtension)))
            templates.add (f);
        String error;
        templateFile = findByName (templates, templateName, error, "template");
        if (templateFile == File())
            return toolText (error, true);
    }
    if (const auto stop = settleUnsaved (args, "start a new project"); stop.isNotEmpty())
        return toolText (stop, true);

    if (const auto error = project.newProject (templateFile); error.isNotEmpty())
        return toolText ("Couldn't start a new project: " + error, true);

    const auto from = templateFile == File() ? String() : " from the template " + quoted (projectNameOf (templateFile));
    status = "AI assistant: new project" + from;
    String text = "New project" + from + ". It's \"Untitled\" until it's saved: save_project with a name.\n\n";
    text << JSON::toString (describeSession(), true, 4);
    return toolText (text);
}

var Tools::openProject (const var& args, String& status)
{
    if (const auto busy = busyReason(); busy.isNotEmpty())
        return toolText (busy, true);
    if (! project.openProject)
        return toolText ("Lathe can't open projects from here.", true);

    File file;
    const auto path = args.getProperty ("path", {}).toString().trim();
    const auto name = args.getProperty ("name", {}).toString().trim();
    if (path.isNotEmpty())
    {
        file = File::isAbsolutePath (path) ? File (path) : project.projectsDir.getChildFile (path);
        if (file.isDirectory())
            file = file.getChildFile (file.getFileName() + kProjectExtension);
        if (! file.existsAsFile() || ! file.hasFileExtension (kProjectExtension))
            return toolText ("There's no Lathe project at " + file.getFullPathName() + ".", true);
    }
    else if (name.isNotEmpty())
    {
        String error;
        file = findByName (projectFiles (project.projectsDir), name, error, "project");
        if (file == File())
            return toolText (error + " (Projects are in " + project.projectsDir.getFullPathName() + ".)", true);
    }
    else
    {
        const auto all = projectFiles (project.projectsDir);
        return toolText ("Give name (a project in " + project.projectsDir.getFullPathName() + ") or path. "
                         + (all.isEmpty() ? String ("There aren't any projects there yet.") : "Newest first: " + namesOf (all) + "."), true);
    }

    if (file == edit.projectFile && ! edit.dirty)
        return toolText (quoted (projectNameOf (file)) + " is already open.");
    if (const auto stop = settleUnsaved (args, "open another project"); stop.isNotEmpty())
        return toolText (stop, true);

    if (const auto error = project.openProject (file); error.isNotEmpty())
        return toolText ("Couldn't open " + quoted (projectNameOf (file)) + ": " + error, true);

    status = "AI assistant: opened " + projectNameOf (file);
    String text = "Opened " + quoted (projectNameOf (file)) + ".\n\n";
    text << JSON::toString (describeSession(), true, 4);
    return toolText (text);
}

var Tools::saveProject (const var& args, String& status)
{
    if (engine.isRecording() || engine.isCountingIn())
        return toolText ("Lathe is recording. Stop first, then save.", true);
    if (! project.save)
        return toolText ("Lathe can't save from here.", true);

    const auto name = args.getProperty ("name", {}).toString().trim();
    File target;
    if (name.isNotEmpty())
    {
        const auto legal = File::createLegalFileName (name).trim();
        if (legal.isEmpty())
            return toolText (quoted (name) + " can't be a file name. Try plain letters and numbers.", true);
        target = project.projectsDir.getChildFile (legal).getChildFile (legal + kProjectExtension);
        if (target.getFullPathName().equalsIgnoreCase (edit.projectFile.getFullPathName()))
            target = File();   // its own name (in any case): an ordinary save
        else if (target.getParentDirectory().exists())
            return toolText ("There's already a project called " + quoted (legal) + " in " + project.projectsDir.getFullPathName()
                             + ". Pick another name; Lathe doesn't save over another project.", true);
    }
    else if (edit.projectFile == File())
    {
        return toolText ("This project has never been saved: give it a name.", true);
    }

    if (const auto error = project.save (target); error.isNotEmpty())
        return toolText ("Couldn't save: " + error, true);

    status = "AI assistant: saved " + edit.getName();
    return toolText ("Saved " + quoted (edit.getName()) + " to " + edit.projectFile.getFullPathName()
                     + (target != File() ? ", with its own Audio folder (any audio it uses was copied in)." : "."));
}

//==============================================================================
/** export_audio: Engine::exportAudio on its own thread (it renders offline), then a loudness
    reading of the mix. The assistant's call waits for the job. */
class Tools::Exporter : private Thread
{
public:
    Exporter (Engine& e, Engine::ExportSettings s, std::shared_ptr<Job> j, var gone, std::function<void (const String&)> say)
        : Thread ("Lathe assistant export"), engine (e), settings (std::move (s)), job (std::move (j)), missingFromIt (std::move (gone)), showStatus (std::move (say))
    {
        startThread();
    }

    ~Exporter() override
    {
        signalThreadShouldExit();
        stopThread (60000);
    }

    bool isFinished() const   { return job->done.wait (0); }

private:
    void run() override
    {
        StringArray files;
        const auto started = Time::getMillisecondCounterHiRes();
        const auto result = engine.exportAudio (settings, [this] (double) { return ! threadShouldExit(); }, files);
        if (result.failed())
        {
            finish (toolText ("Couldn't export: " + result.getErrorMessage(), true), "Export failed: " + result.getErrorMessage());
            return;
        }

        var out = new DynamicObject();
        set (out, "folder", settings.folder.getFullPathName());
        Array<var> list;
        AudioFormatManager formats;
        formats.registerBasicFormats();
        for (auto& path : files)
        {
            const File f (path);
            var o = new DynamicObject();
            set (o, "file", f.getFileName());
            set (o, "megabytes", rounded ((double) f.getSize() / 1.0e6, 0.01));
            if (std::unique_ptr<AudioFormatReader> r (formats.createReaderFor (f)); r != nullptr && r->sampleRate > 0)
            {
                set (o, "seconds", rounded ((double) r->lengthInSamples / r->sampleRate, 0.01));
                if (path == files[0] && settings.mix)
                    measure (*r, o);
            }
            list.add (o);
        }
        set (out, "files", list);
        if (! missingFromIt.isVoid())
            set (out, "missing_from_it", missingFromIt);   // silent in the export: tell the person
        set (out, "render_seconds", rounded ((Time::getMillisecondCounterHiRes() - started) / 1000.0, 0.1));
        finish (toolText (JSON::toString (out, true, 4)),
                "AI assistant: exported " + String (files.size()) + (files.size() == 1 ? " file" : " files") + " to "
                + (settings.folder.getParentDirectory().getFileName() == "Exports" ? "Exports/" + settings.folder.getFileName() : settings.folder.getFullPathName()));
    }

    /** Peak, true peak and integrated loudness of the mix, so the assistant can hear it in numbers. */
    void measure (AudioFormatReader& r, var& o)
    {
        mst::LoudnessMeter meter;
        meter.prepare (r.sampleRate);
        meter.setTruePeak (true);
        const int block = 8192;
        AudioBuffer<float> buf (2, block);
        float peak = 0.0f;
        for (int64 pos = 0; pos < r.lengthInSamples && ! threadShouldExit(); pos += block)
        {
            const int n = (int) jmin ((int64) block, r.lengthInSamples - pos);
            r.read (&buf, 0, n, pos, true, r.numChannels > 1);
            peak = jmax (peak, buf.getMagnitude (0, 0, n), buf.getMagnitude (1, 0, n));
            meter.process (buf.getReadPointer (0), buf.getReadPointer (1), n);
        }
        if (peak <= 0.0f)
        {
            set (o, "level", "silent");
            return;
        }
        set (o, "peak_dbfs", rounded (Decibels::gainToDecibels (peak, -100.0f), 0.1));
        set (o, "true_peak_dbtp", rounded (jmax (-100.0f, meter.truePeakDb()), 0.1));
        set (o, "integrated_lufs", meter.hasIntegrated() ? var (rounded (meter.integrated(), 0.1)) : var ("too quiet to measure"));
    }

    void finish (const var& result, const String& status)
    {
        job->result = result;
        job->done.signal();
        MessageManager::callAsync ([say = showStatus, status] { if (say) say (status); });
    }

    Engine& engine;
    Engine::ExportSettings settings;
    var missingFromIt;
    std::shared_ptr<Job> job;
    std::function<void (const String&)> showStatus;
};

std::shared_ptr<Tools::Job> Tools::startExport (const var& args, var& immediate)
{
    if (isRendering())
    {
        immediate = toolText ("Lathe is already rendering. Wait for that to finish.", true);
        return {};
    }
    exporter.reset();
    if (const auto busy = busyReason(); busy.isNotEmpty())
    {
        immediate = toolText (busy, true);
        return {};
    }
    if (engine.getSampleRate() <= 0.0)
    {
        immediate = toolText ("No audio device is running, so Lathe can't render (Options > Audio / MIDI Settings).", true);
        return {};
    }

    Engine::ExportSettings s;
    s.mix = (bool) args.getProperty ("mix", true);
    s.stems = (bool) args.getProperty ("stems", false);
    if (! s.mix && ! s.stems)
    {
        immediate = toolText ("Nothing to export: mix and stems are both off.", true);
        return {};
    }
    using F = Engine::ExportSettings::Format;
    if (args.hasProperty ("format") && ! Engine::parseFormat (args["format"].toString(), s.format))
    {
        immediate = toolText ("format is wav, aiff, flac, mp3 or ogg.", true);
        return {};
    }
    const int bits = (int) args.getProperty ("bit_depth", 24);
    if (bits != 16 && bits != 24 && bits != 32)
    {
        immediate = toolText ("bit_depth is 16, 24 or 32 (32-bit float).", true);
        return {};
    }
    if (bits == 32 && (s.format == F::aiff || s.format == F::flac))
    {
        immediate = toolText ("AIFF and FLAC go up to 24-bit; only WAV has 32-bit float.", true);
        return {};
    }
    s.bitDepth = bits;
    const int kbps = (int) args.getProperty ("kbps", 320);
    const bool mp3Rate = std::find (mp3BitRates.begin(), mp3BitRates.end(), kbps) != mp3BitRates.end();
    if ((s.format == F::mp3 && ! mp3Rate) || (s.format == F::ogg && (kbps < 128 || kbps > 320)))
    {
        immediate = toolText (s.format == F::mp3 ? "kbps for mp3 is 320, 256, 192 or 128." : "kbps for ogg is 128 to 320.", true);
        return {};
    }
    s.kbps = kbps;
    s.tailSeconds = jlimit (0.0, 30.0, (double) args.getProperty ("tail_seconds", 2.0));
    s.startBeat = args.hasProperty ("from_bar") ? toBeats ((double) args["from_bar"]) : 0.0;
    s.endBeat = args.hasProperty ("to_bar") ? toBeats ((double) args["to_bar"]) : edit.getEndBeat();
    if (s.startBeat < 0.0 || s.endBeat <= s.startBeat + 1.0e-6)
    {
        immediate = toolText (args.hasProperty ("to_bar") ? "to_bar must come after from_bar (bars are 1-based)."
                                                          : "The song is empty: there's nothing to export.", true);
        return {};
    }

    edit.ensureWorkDir();
    s.baseName = edit.getName();
    s.folder = edit.getExportsDir().getChildFile (edit.getName() + " " + Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S"));
    if (const auto asked = args["folder"].toString().trim(); asked.isNotEmpty())
    {
        // A folder the person named (their Desktop, a shared drive...). Files already there are kept.
        const auto expanded = asked.startsWith ("~") ? File::getSpecialLocation (File::userHomeDirectory).getFullPathName() + asked.substring (1) : asked;
        if (! File::isAbsolutePath (expanded))
        {
            immediate = toolText ("folder must be a full path, like ~/Desktop/Mixes.", true);
            return {};
        }
        s.folder = File (expanded);
    }
    if (! s.folder.createDirectory())
    {
        immediate = toolText ("Couldn't make " + s.folder.getFullPathName(), true);
        return {};
    }

    if (engine.isPlaying())
        engine.stop();
    if (showStatus)
        showStatus ("AI assistant: exporting " + edit.getName() + "...");
    auto job = std::make_shared<Job>();
    const auto gone = missing::find (edit, s.trackIds);
    exporter = std::make_unique<Exporter> (engine, s, job, gone.empty() ? var() : missingSummary (gone), showStatus);
    return job;
}

//==============================================================================
/** analyze_mix: Engine::renderOffline on its own thread into a MixAnalysis, which listens to the
    mix and every track's own signal. Nothing plays and no file is written. */
class Tools::Analyser : private Thread
{
public:
    Analyser (Engine& e, Engine::ExportSettings s, double perBar, std::vector<double> bars, double first, int sections,
              std::shared_ptr<Job> j, std::function<void (const String&)> say)
        : Thread ("Lathe assistant analysis"), engine (e), settings (std::move (s)), barStarts (std::move (bars)), samplesPerBar (perBar),
          firstBar (first), sectionBars (sections), job (std::move (j)), showStatus (std::move (say))
    {
        startThread();
    }

    ~Analyser() override
    {
        signalThreadShouldExit();
        stopThread (60000);
    }

    bool isFinished() const   { return job->done.wait (0); }

private:
    void run() override
    {
        std::unique_ptr<MixAnalysis> analysis;
        const auto started = Time::getMillisecondCounterHiRes();
        auto prepare = [&] (const std::vector<Engine::RenderTap>& taps, int64 length) -> Result
        {
            std::vector<MixAnalysis::Tap> list;
            for (auto& t : taps)
                list.push_back ({ t.name, t.isMix, t.isReturn });
            analysis = std::make_unique<MixAnalysis> (list, engine.getSampleRate(), samplesPerBar, firstBar, length, sectionBars, barStarts);
            return Result::ok();
        };
        auto listen = [&] (int tap, const AudioBuffer<float>& b, int start, int count, int64 at)
        {
            analysis->add (tap, b, start, count, at);
        };
        const auto result = engine.renderOffline (settings, [this] (double) { return ! threadShouldExit(); }, prepare, listen);
        if (result.failed() || analysis == nullptr)
        {
            const auto why = result.failed() ? result.getErrorMessage().replace ("exporting", "analysing") : String ("nothing to analyse");
            finish (toolText ("Couldn't analyse the mix: " + why, true), "AI assistant: couldn't analyse the mix");
            return;
        }
        auto report = analysis->report();
        report.getDynamicObject()->setProperty ("render_seconds", std::round ((Time::getMillisecondCounterHiRes() - started) / 100.0) / 10.0);
        finish (toolText (JSON::toString (report, true, 4)), "AI assistant: listened to bars " + report["bars"].toString());
    }

    void finish (const var& result, const String& status)
    {
        job->result = result;
        job->done.signal();
        MessageManager::callAsync ([say = showStatus, status] { if (say) say (status); });
    }

    Engine& engine;
    Engine::ExportSettings settings;
    std::vector<double> barStarts;
    double samplesPerBar, firstBar;
    int sectionBars;
    std::shared_ptr<Job> job;
    std::function<void (const String&)> showStatus;
};

std::shared_ptr<Tools::Job> Tools::startCompare (const var& args, var& immediate)
{
    if (compare == nullptr)
    {
        immediate = toolText ("Compare isn't available here.", true);
        return {};
    }
    if (isRendering())
    {
        immediate = toolText ("Lathe is already rendering. Wait for that to finish.", true);
        return {};
    }
    if (const auto busy = busyReason(); busy.isNotEmpty())
    {
        immediate = toolText (busy, true);
        return {};
    }
    const bool markBefore = (bool) args.getProperty ("mark_before", false);
    const auto slot = markBefore ? Compare::before : Compare::now;
    auto job = std::make_shared<Job>();
    auto* cmp = compare;
    auto say = showStatus;
    const auto started = compare->render (slot, [job, cmp, markBefore, say] (Result r)
    {
        if (r.failed() && r.getErrorMessage().startsWith ("Cancelled"))
            job->result = toolText ("The person cancelled this in Compare. " + r.getErrorMessage()
                                    + " Ask before rendering it again.", true);
        else if (r.failed())
            job->result = toolText ("Couldn't render the mix: " + r.getErrorMessage(), true);
        else
        {
            auto out = cmp->toVar();
            if (auto* o = out.getDynamicObject())
            {
                if (markBefore)
                    o->setProperty ("note", "Before is set. Make your changes, then call compare_mix again to compare. "
                                            "The person can switch between Before and Now in Compare (View > Compare).");
                else if (! cmp->get (Compare::before).has() && ! cmp->get (Compare::reference).has())
                    o->setProperty ("note", "There's nothing to compare Now with yet: call compare_mix with mark_before "
                                            "before changing the mix, and the person can choose a reference in Compare.");
                else if (! cmp->get (Compare::reference).has())
                    o->setProperty ("note", "No reference track: the person can choose one in Compare (View > Compare).");
            }
            job->result = toolText (JSON::toString (out, true, 4));
            if (say)
                say (markBefore ? "AI assistant: marked Before in Compare" : "AI assistant: compared the mix (View > Compare to listen)");
        }
        job->done.signal();
    });
    if (started.failed())
    {
        immediate = toolText (started.getErrorMessage(), true);
        return {};
    }
    if (showStatus)
        showStatus (markBefore ? "AI assistant: rendering Before for Compare..." : "AI assistant: rendering Now for Compare...");
    return job;
}

bool Tools::isRendering() const
{
    return (exporter != nullptr && ! exporter->isFinished()) || (analyser != nullptr && ! analyser->isFinished());
}

std::shared_ptr<Tools::Job> Tools::startAnalysis (const var& args, var& immediate)
{
    if (isRendering())
    {
        immediate = toolText ("Lathe is already rendering. Wait for that to finish.", true);
        return {};
    }
    analyser.reset();
    if (const auto busy = busyReason(); busy.isNotEmpty())
    {
        immediate = toolText (busy, true);
        return {};
    }
    if (engine.getSampleRate() <= 0.0)
    {
        immediate = toolText ("No audio device is running, so Lathe can't render (Options > Audio / MIDI Settings).", true);
        return {};
    }

    Engine::ExportSettings s;
    s.mix = true;
    s.stems = true;
    s.tailSeconds = 0.0;
    if (args.hasProperty ("from_bar") || args.hasProperty ("to_bar"))
    {
        s.startBeat = toBeats ((double) args.getProperty ("from_bar", 1.0));
        s.endBeat = args.hasProperty ("to_bar") ? toBeats ((double) args["to_bar"]) : edit.getEndBeat();
    }
    else if (edit.loopEnabled && edit.loopEnd > edit.loopStart)
    {
        s.startBeat = edit.loopStart;
        s.endBeat = edit.loopEnd;
    }
    else
    {
        s.startBeat = 0.0;
        s.endBeat = edit.getEndBeat();
    }
    if (s.startBeat < 0.0 || s.endBeat <= s.startBeat + 1.0e-6)
    {
        immediate = toolText (args.hasProperty ("to_bar") ? "to_bar must come after from_bar (bars are 1-based)."
                                                          : "The song is empty: there's nothing to listen to.", true);
        return {};
    }
    const int sections = jlimit (1, 64, (int) args.getProperty ("section_bars", 4));
    const auto tempo = edit.tempoMap (engine.getSampleRate());
    const double samplesPerBar = edit.beatsPerBar() * 60.0 / tempo.bpmAt (s.startBeat) * engine.getSampleRate();
    std::vector<double> barStarts;   // only where the tempo changes: bars are different lengths
    if (! tempo.isSteady (s.startBeat, s.endBeat))
        for (double b = s.startBeat; b < s.endBeat + edit.beatsPerBar() - 1.0e-6; b += edit.beatsPerBar())
            barStarts.push_back (tempo.samplesBetween (s.startBeat, b));

    if (engine.isPlaying())
        engine.stop();
    if (showStatus)
        showStatus ("AI assistant: listening to bars " + barText (s.startBeat) + " to " + barText (s.endBeat) + "...");
    auto job = std::make_shared<Job>();
    analyser = std::make_unique<Analyser> (engine, s, samplesPerBar, std::move (barStarts), toBar (s.startBeat), sections, job, showStatus);
    return job;
}

//==============================================================================
// Measuring: plays part of the project for real and times every audio block and track.

namespace
{
/** What was going on with the computer, so two measurements can be told apart. */
var machineConditions (Engine& engine)
{
    var o = obj();
    const auto model = SystemStats::getDeviceDescription();
    set (o, "computer", model.isNotEmpty() ? model : String ("unknown model"));
    set (o, "cpu", SystemStats::getCpuModel().isNotEmpty() ? SystemStats::getCpuModel() : SystemStats::getCpuVendor());
    set (o, "physical_cores", SystemStats::getNumPhysicalCpus());
    set (o, "auto_processing_threads", Engine::autoProcessingThreads());
    set (o, "os", SystemStats::getOperatingSystemName());

   #if JUCE_MAC
    int perf = 0, eff = 0;
    size_t size = sizeof (perf);
    if (sysctlbyname ("hw.perflevel0.physicalcpu", &perf, &size, nullptr, 0) == 0 && perf > 0)
        set (o, "performance_cores", perf);
    size = sizeof (eff);
    if (sysctlbyname ("hw.perflevel1.physicalcpu", &eff, &size, nullptr, 0) == 0 && eff > 0)
        set (o, "efficiency_cores", eff);
   #endif

    var audio = obj();
    auto* d = engine.deviceManager.getCurrentAudioDevice();
    set (audio, "device", d != nullptr ? d->getName() : String ("none"));
    set (audio, "sample_rate", engine.getSampleRate());
    set (audio, "buffer_samples", engine.getBlockSize());
    set (audio, "deadline_ms", engine.getSampleRate() > 0 ? rounded (engine.getBlockSize() * 1000.0 / engine.getSampleRate(), 0.001) : 0.0);
    set (o, "audio", audio);
    return o;
}

struct Stats
{
    int blocks = 0;
    double meanPct = 0.0, p99Pct = 0.0, peakPct = 0.0;
    int over = 0;   // blocks that missed their deadline

    static Stats of (std::vector<float> us, double deadlineUs)
    {
        Stats s;
        s.blocks = (int) us.size();
        if (us.empty() || deadlineUs <= 0.0)
            return s;
        double sum = 0.0;
        for (auto v : us)
        {
            sum += v;
            if (v > deadlineUs)
                ++s.over;
        }
        std::sort (us.begin(), us.end());
        s.meanPct = sum / (double) us.size() / deadlineUs * 100.0;
        s.p99Pct = us[(size_t) jmin ((int) us.size() - 1, (int) std::ceil (0.99 * (double) us.size()) - 1)] / deadlineUs * 100.0;
        s.peakPct = us.back() / deadlineUs * 100.0;
        return s;
    }

    var toVar() const
    {
        var o = obj();
        set (o, "mean_load_pct", rounded (meanPct, 0.1));
        set (o, "p99_load_pct", rounded (p99Pct, 0.1));
        set (o, "peak_load_pct", rounded (peakPct, 0.1));
        set (o, "blocks_measured", blocks);
        set (o, "blocks_over_deadline", over);
        return o;
    }
};
} // namespace

class Tools::Measurer : private Timer
{
public:
    struct Run
    {
        int threads = -1;   // -1: leave the setting alone; 0: auto; n: that many
        std::vector<float> blockUs;
        std::map<int, double> trackUs;   // by track id, summed over trackBlocks
        int64 trackBlocks = 0;
        int threadsUsed = 1;
        int xruns = 0;
        bool xrunsKnown = true;
        double seconds = 0.0;
    };

    Measurer (Tools& t, std::shared_ptr<Job> j, bool comparing, std::vector<Run> plan, double fromBeats, double toBeats, double targetSeconds)
        : tools (t), job (std::move (j)), compare (comparing), runs (std::move (plan)),
          startBeats (fromBeats), endBeats (toBeats), target (targetSeconds)
    {
        originalThreads = tools.engine.getProcessingThreads();
        if (tools.engine.isPlaying())
            tools.engine.stop();
        startTimer (20);
    }

    ~Measurer() override
    {
        stopTimer();
        if (tools.engine.isMeasuring())
            tools.engine.endMeasurement();
        if (state != State::finished)
        {
            if (tools.engine.isPlaying())
                tools.engine.stop();
            tools.engine.setProcessingThreads (originalThreads);
            finish (toolText ("Lathe is closing (or the measurement was cancelled).", true));
        }
    }

    /** Done and reported: what's left is only letting go of it. */
    bool isFinished() const noexcept   { return state == State::finished; }

private:
    enum class State { settling, playing, finished };

    void timerCallback() override
    {
        auto& engine = tools.engine;
        const double now = Time::getMillisecondCounterHiRes();

        if (engine.isRecording() || engine.isCountingIn())
        {
            if (engine.isMeasuring())
                engine.endMeasurement();
            engine.setProcessingThreads (originalThreads);
            finish (toolText ("Stopped measuring: recording started.", true));
            return;
        }

        if (state == State::settling)
        {
            if (now < settleUntil)
                return;
            startPass();
            return;
        }

        if (state == State::playing)
        {
            auto& run = runs[runIndex];
            const double played = (now - passStarted) / 1000.0;
            const bool reachedTarget = run.seconds + played >= target + warmupSeconds (passIndex == 0);
            if (engine.isPlaying() && ! reachedTarget)
                return;

            if (engine.isPlaying())
                engine.stop();
            collectPass (played);

            ++passIndex;
            if (run.seconds < target && passIndex < 10 && ! reachedTarget)
            {
                state = State::settling;
                settleUntil = now + 60.0;
                return;
            }

            ++runIndex;
            passIndex = 0;
            if (runIndex < runs.size())
            {
                beginRun();
                return;
            }

            engine.setProcessingThreads (originalThreads);
            finish (toolText (JSON::toString (report(), true, 4)));
        }
    }

public:
    void beginRun()
    {
        auto& run = runs[runIndex];
        if (run.threads >= 0)
            tools.engine.setProcessingThreads (run.threads);
        if (tools.showStatus)
            tools.showStatus ("AI assistant: measuring CPU" + (compare ? " (" + modeName (run.threads) + ", run " + String ((int) runIndex + 1) + " of "
                                                                      + String ((int) runs.size()) + ")" : String())
                              + ", bars " + tools.barText (startBeats) + " to " + tools.barText (endBeats) + "...");
        if (auto* d = tools.engine.deviceManager.getCurrentAudioDevice())
        {
            xrunsBefore = d->getXRunCount();
            runs[runIndex].xrunsKnown = xrunsBefore >= 0;
        }
        state = State::settling;
        settleUntil = Time::getMillisecondCounterHiRes() + 300.0;   // the new thread pool settles in
    }

private:
    static String modeName (int threads)
    {
        return threads == 1 ? "1 core" : threads == 0 ? "all cores (Auto, " + String (Engine::autoProcessingThreads()) + ")" : String (threads) + " cores";
    }

    double warmupSeconds (bool firstPass) const   { return firstPass ? 0.75 : 0.05; }

    void startPass()
    {
        auto& engine = tools.engine;
        auto& edit = tools.edit;
        const double rate = jmax (1.0, engine.getSampleRate());
        const int block = jmax (1, engine.getBlockSize());

        // Play from startBeats without moving the insert marker (Stop goes back to it, as usual).
        const double marker = edit.insertMarker;
        edit.insertMarker = startBeats;
        engine.play();
        edit.insertMarker = marker;
        engine.setAutoStop (endBeats, 0);

        engine.beginMeasurement ((int) std::ceil (warmupSeconds (passIndex == 0) * rate / block));
        passStarted = Time::getMillisecondCounterHiRes();
        state = State::playing;
    }

    void collectPass (double played)
    {
        auto& run = runs[runIndex];
        const auto m = tools.engine.endMeasurement();
        run.blockUs.insert (run.blockUs.end(), m.blockUs.begin(), m.blockUs.end());
        run.trackBlocks += m.trackBlocks;
        run.threadsUsed = m.threads;
        run.seconds += jmax (0.0, played - warmupSeconds (passIndex == 0));
        for (auto* list : { &tools.edit.tracks, &tools.edit.buses })
            for (auto& t : *list)
                run.trackUs[t->id] += t->measuredUs.load();

        if (auto* d = tools.engine.deviceManager.getCurrentAudioDevice(); d != nullptr && xrunsBefore >= 0)
        {
            const int after = d->getXRunCount();
            if (after >= 0)
                run.xruns = after - xrunsBefore;
        }
        blockSize = m.blockSize;
        sampleRate = m.sampleRate;
    }

    var runToVar (const Run& run) const
    {
        const double deadline = blockSize * 1.0e6 / jmax (1.0, sampleRate);
        var o = Stats::of (run.blockUs, deadline).toVar();
        set (o, "processing_threads", run.threadsUsed);
        set (o, "seconds_measured", rounded (run.seconds, 0.1));
        set (o, "dropouts_reported_by_device", run.xrunsKnown ? var (run.xruns) : var ("not reported by this device"));
        return o;
    }

    var trackCosts (const Run& run) const
    {
        const double deadline = blockSize * 1.0e6 / jmax (1.0, sampleRate);
        std::vector<std::pair<double, std::shared_ptr<Track>>> costs;
        for (auto* list : { &tools.edit.tracks, &tools.edit.buses })
            for (auto& t : *list)
                if (auto it = run.trackUs.find (t->id); it != run.trackUs.end() && run.trackBlocks > 0)
                    costs.push_back ({ it->second / (double) run.trackBlocks, t });
        std::sort (costs.begin(), costs.end(), [] (auto& a, auto& b) { return a.first > b.first; });

        Array<var> list;
        for (auto& [us, t] : costs)
        {
            if (list.size() >= 24)
                break;
            var o = obj();
            set (o, "track", t->name);
            set (o, "kind", Edit::trackKindToString (t->kind));
            set (o, "us_per_block", rounded (us, 0.1));
            set (o, "pct_of_deadline", rounded (us / deadline * 100.0, 0.1));
            StringArray plugins;
            for (auto& p : t->plugins)
                if (! p->bypassed.load())
                    plugins.add (p->getName());
            if (! plugins.isEmpty())
                set (o, "plugins", plugins.joinIntoString (" -> "));
            list.add (o);
        }
        return list;
    }

    var report() const
    {
        var o = obj();
        set (o, "bars", "from bar " + tools.barText (startBeats) + " to bar " + tools.barText (endBeats));
        const double deadline = blockSize * 1.0e6 / jmax (1.0, sampleRate);

        if (! compare)
        {
            const auto& run = runs.front();
            set (o, "result", runToVar (run));
            set (o, "per_track", trackCosts (run));
            set (o, "per_track_note", "Each track's own time per block (its plug-ins and clips), as a share of the deadline. "
                                      "With several processing threads, tracks run side by side, so these add up to more than the total.");
        }
        else
        {
            std::map<int, std::vector<float>> pooled;
            std::map<int, int> threadsUsed;
            Array<var> list;
            for (size_t i = 0; i < runs.size(); ++i)
            {
                auto r = runToVar (runs[i]);
                set (r, "run", (int) i + 1);
                set (r, "mode", modeName (runs[i].threads));
                list.add (r);
                auto& p = pooled[runs[i].threads];
                p.insert (p.end(), runs[i].blockUs.begin(), runs[i].blockUs.end());
                threadsUsed[runs[i].threads] = runs[i].threadsUsed;
            }

            const auto one = Stats::of (pooled[1], deadline), all = Stats::of (pooled[0], deadline);
            var summary = obj();
            auto side = [&] (const Stats& s, int threads)
            {
                auto v = s.toVar();
                set (v, "processing_threads", threadsUsed[threads]);
                return v;
            };
            set (summary, "one_core", side (one, 1));
            set (summary, "all_cores", side (all, 0));
            if (all.meanPct > 0.0)
                set (summary, "speed_up", rounded (one.meanPct / all.meanPct, 0.01));
            set (o, "summary", summary);
            set (o, "runs", list);
            set (o, "per_track_one_core", trackCosts (runs.front()));
            set (o, "how", "The same bars played on 1 core and on all cores in turn (1, all, 1, all...), each after a short "
                           "warm-up, so a warming or throttling computer doesn't favour one side. Your Processing cores "
                           "setting is back as it was.");
        }

        set (o, "conditions", machineConditions (tools.engine));
        set (o, "to_compare_elsewhere",
             "Use the same buffer size (" + String (blockSize) + " samples) and sample rate (" + String (sampleRate, 0)
             + " Hz), the same plug-ins with the same settings, play the same bars, and read the other app's CPU meter while "
             "it plays. Lathe's figures are the time each audio block took as a share of the time it lasts, which is what "
             "most CPU meters show.");
        return o;
    }

    void finish (const var& result)
    {
        if (state == State::finished)
            return;
        state = State::finished;
        stopTimer();
        job->result = result;
        job->done.signal();
        if (! tools.alive->load())
            return;   // Lathe is closing
        if (tools.showStatus)
            tools.showStatus ((bool) result["isError"] ? "AI assistant: measurement stopped." : "AI assistant: finished measuring CPU.");
        tools.measurerFinished (this);
    }

    Tools& tools;
    std::shared_ptr<Job> job;
    const bool compare;
    std::vector<Run> runs;
    size_t runIndex = 0;
    int passIndex = 0;
    const double startBeats, endBeats, target;
    State state = State::settling;
    double settleUntil = 0.0, passStarted = 0.0;
    int originalThreads = 0, xrunsBefore = -1, blockSize = 0;
    double sampleRate = 0.0;
};

Tools::~Tools()
{
    alive->store (false);
    measurer.reset();
    exporter.reset();   // cancels a render that's still going, and waits for it
    analyser.reset();
}

String Tools::busyReason() const
{
    if (engine.isRecording() || engine.isCountingIn())
        return "Lathe is recording. Stop first.";
    if (measurer != nullptr && ! measurer->isFinished())
        return "Lathe is measuring. Wait for that to finish.";
    if (engine.isExporting())
        return "Lathe is exporting. Wait for that to finish.";
    return {};
}

bool Tools::isLongTool (const String& name)
{
    return assistant::isLongTool (name);
}

std::shared_ptr<Tools::Job> Tools::startLongTool (const String& name, const var& args, var& immediate)
{
    if (! isLongTool (name))
    {
        immediate = toolText ("Unknown tool: " + name, true);
        return {};
    }
    if (name == "export_audio")
        return startExport (args, immediate);
    if (name == "analyze_mix")
        return startAnalysis (args, immediate);
    if (name == "compare_mix")
        return startCompare (args, immediate);
    if (const auto busy = busyReason(); busy.isNotEmpty())
    {
        immediate = toolText (busy, true);
        return {};
    }
    measurer.reset();   // a finished one whose clean-up hasn't come round yet
    if (engine.getSampleRate() <= 0.0)
    {
        immediate = toolText ("No audio device is running, so there's nothing to measure (Options > Audio / MIDI Settings).", true);
        return {};
    }
    if (engine.isRecording() || engine.isCountingIn())
    {
        immediate = toolText ("Lathe is recording. Stop first, then measure.", true);
        return {};
    }

    // Which bars: as given, else the loop if it's on, else the first four bars (or the song, if shorter).
    double from = 0.0, to = 0.0;
    if (args.hasProperty ("from_bar") || args.hasProperty ("to_bar"))
    {
        from = toBeats ((double) args.getProperty ("from_bar", 1.0));
        to = args.hasProperty ("to_bar") ? toBeats ((double) args["to_bar"]) : from + 4.0 * edit.beatsPerBar();
    }
    else if (edit.loopEnabled && edit.loopEnd > edit.loopStart)
    {
        from = edit.loopStart;
        to = edit.loopEnd;
    }
    else
    {
        const double end = edit.getEndBeat();
        from = 0.0;
        to = end >= edit.beatsPerBar() ? jmin (end, 4.0 * edit.beatsPerBar()) : 4.0 * edit.beatsPerBar();
    }
    if (from < 0.0 || to <= from + 1.0e-6)
    {
        immediate = toolText ("to_bar must come after from_bar (bars are 1-based).", true);
        return {};
    }

    const bool comparing = name == "compare_processing_cores";
    const double seconds = jlimit (2.0, 20.0, (double) args.getProperty ("seconds", comparing ? 6.0 : 8.0));
    std::vector<Measurer::Run> plan;
    if (comparing)
    {
        const int rounds = jlimit (1, 3, (int) args.getProperty ("rounds", 2));
        for (int i = 0; i < rounds; ++i)
        {
            plan.push_back ({}); plan.back().threads = 1;
            plan.push_back ({}); plan.back().threads = 0;
        }
    }
    else
    {
        plan.push_back ({});   // as the setting is now
    }

    auto job = std::make_shared<Job>();
    measurer = std::make_unique<Measurer> (*this, job, comparing, std::move (plan), from, to, seconds);
    measurer->beginRun();
    return job;
}

void Tools::measurerFinished (const Measurer* m)
{
    // Called from inside the measurer: let go of it once its call has returned.
    auto flag = alive;
    MessageManager::callAsync ([this, flag, m]
    {
        // A new measurement may have taken its place (even at the same address): only a finished one goes.
        if (flag->load() && measurer != nullptr && measurer.get() == m && measurer->isFinished())
            measurer.reset();
    });
}

//==============================================================================
// The Drum Sampler: pads, samples, controls and kits.

namespace
{
using devices::DrumSampler;
namespace smp = devices::sampler;

/** A pad by number (1-16), drum name ("kick", "hat", "ohat"), label ("Closed hat") or note
    (36, "C1"). -1 with `error` set otherwise. */
int padFrom (const var& key, String& error)
{
    const auto text = key.toString().trim();
    auto list = [] ()
    {
        StringArray out;
        for (int i = 0; i < smp::kNumPads; ++i)
            out.add (String (i + 1) + " " + smp::pads()[(size_t) i].label + " (" + smp::noteName (smp::pads()[(size_t) i].note) + ")");
        return out.joinIntoString (", ");
    };
    if (key.isInt() || key.isInt64() || key.isDouble() || (text.isNotEmpty() && text.containsOnly ("0123456789")))
    {
        const int n = key.isString() ? text.getIntValue() : (int) key;
        if (n >= 1 && n <= smp::kNumPads)
            return n - 1;
        if (const int pad = smp::padForNote (n); pad >= 0)
            return pad;
        error = "No pad " + String (n) + ": pads are 1 to 16 (or a note: " + list() + ").";
        return -1;
    }
    for (int i = 0; i < smp::kNumPads; ++i)
    {
        const auto& p = smp::pads()[(size_t) i];
        if (text.equalsIgnoreCase (p.label) || (String (p.drum).isNotEmpty() && text.equalsIgnoreCase (p.drum))
            || text.equalsIgnoreCase (smp::noteName (p.note)))
            return i;
    }
    static const std::map<String, String> aliases { { "bd", "kick" }, { "sd", "snare" }, { "rs", "rim" }, { "cp", "clap" },
        { "hh", "hat" }, { "chh", "hat" }, { "closed hat", "hat" }, { "ph", "phat" }, { "oh", "ohat" }, { "ohh", "ohat" },
        { "lt", "ltom" }, { "mt", "mtom" }, { "ht", "htom" }, { "cr", "crash" }, { "rd", "ride" }, { "cb", "cowbell" },
        { "tambourine", "tamb" }, { "kick2", "Kick 2" }, { "snare2", "Snare 2" } };
    if (auto it = aliases.find (text.toLowerCase()); it != aliases.end())
        return padFrom (it->second, error);
    error = "No pad called " + quoted (text) + ". The pads: " + list() + ".";
    return -1;
}

/** A control's name as the tool takes it ("tune", "fine", "vel_filter"...), or empty. */
String controlFrom (const String& raw)
{
    const auto c = raw.trim().toLowerCase().removeCharacters (" _-");
    static const std::map<String, String> aliases { { "fine", "cents" }, { "cent", "cents" }, { "pitch", "tune" },
        { "velocitytofilter", "velfilter" }, { "veltofilter", "velfilter" }, { "res", "resonance" }, { "q", "resonance" },
        { "volume", "level" }, { "gain", "level" }, { "chokegroup", "choke" }, { "filter", "cutoff" }, { "release", "decay" } };
    if (smp::controlNames().contains (c))
        return c;
    if (auto it = aliases.find (c); it != aliases.end())
        return it->second;
    return {};
}

DrumSampler* drumSamplerOn (Track& t, const var& key, std::shared_ptr<PluginSlot>& slot, String& error)
{
    if (! key.isVoid() && key.toString().isNotEmpty())
    {
        slot = findPluginOn (t, key, error);
        if (slot == nullptr)
            return nullptr;
        if (auto* d = dynamic_cast<DrumSampler*> (slot->instance.get()))
            return d;
        error = slot->getName() + " on " + quoted (t.name) + " isn't a Drum Sampler.";
        return nullptr;
    }
    for (auto& p : t.plugins)
        if (auto* d = dynamic_cast<DrumSampler*> (p->instance.get()))
        {
            slot = p;
            return d;
        }
    error = quoted (t.name) + " has no Drum Sampler. Add one first: edit_session, add_plugin \"Drum Sampler\" (on a MIDI track).";
    return nullptr;
}
} // namespace

int padFromKey (const var& key, String& error)
{
    return padFrom (key, error);
}

var Tools::describeDrumSampler (const DrumSampler& dconst) const
{
    auto& d = const_cast<DrumSampler&> (dconst);
    var o = obj();
    set (o, "kit", d.currentKit.isNotEmpty() ? var (d.currentKit) : var ("(its own: no saved kit loaded since)"));
    if (auto* level = d.state.getParameter ("level"))
        set (o, "output_level", currentText (*level));
    Array<var> list;
    for (int i = 0; i < smp::kNumPads; ++i)
    {
        const auto& p = smp::pads()[(size_t) i];
        var po = obj();
        set (po, "pad", i + 1);
        set (po, "label", p.label);
        set (po, "note", p.note);
        set (po, "note_name", smp::noteName (p.note));
        if (String (p.drum).isNotEmpty())
            set (po, "drum", p.drum);   // its name in the note notation's drum grids
        const auto sample = d.sampleOn (i);
        const auto file = d.fileOn (i);
        if (file == File())
        {
            set (po, "sample", var());
            list.add (po);
            continue;
        }
        set (po, "sample", file.getFileName());
        if (sample != nullptr)
        {
            set (po, "seconds", rounded (sample->seconds(), 0.001));
            set (po, "channels", sample->audio.getNumChannels());
        }
        else
            set (po, "missing", "the file isn't there (not pulled yet, or moved): the pad is silent");
        var controls = obj();
        for (auto& c : smp::controlNames())
            if (auto* param = d.state.getParameter (smp::paramId (i, c)))
                set (controls, c.toRawUTF8(), currentText (*param));
        set (po, "controls", controls);
        list.add (po);
    }
    set (o, "pads", list);
    set (o, "limits", "a pad takes a sample up to " + String (roundToInt (smp::kPadLimits.maxSeconds)) + " seconds or "
                      + String (smp::kPadLimits.maxBytes / 1000000) + " MB");
    return o;
}

var Tools::drumSampler (const var& args, String& status)
{
    auto t = findTrack (args.getProperty ("track", {}));
    if (t == nullptr)
        return toolText ("No track called \"" + args.getProperty ("track", {}).toString() + "\". describe_session lists them.", true);
    const auto action = args.getProperty ("action", {}).toString().trim().toLowerCase();

    if (action == "list_kits")
    {
        Array<var> list;
        for (auto& k : DrumSampler::kits())
        {
            var ko = obj();
            set (ko, "name", k.name);
            set (ko, "kind", k.starter ? "starter (Lathe's own Drums, rendered)" : "saved");
            list.add (ko);
        }
        var o = obj();
        set (o, "kits", list);
        return toolText (JSON::toString (o, true, 4));
    }

    String error;
    std::shared_ptr<PluginSlot> slot;
    auto* d = drumSamplerOn (*t, args.getProperty ("plugin", {}), slot, error);
    if (d == nullptr)
        return toolText (error, true);

    auto needPad = [&] (const char* key, int& pad)
    {
        if (! args.hasProperty (key))
        {
            error = String ("Say which pad (\"") + key + "\": 1 to 16, a drum name like \"kick\" or a note like \"C1\").";
            return false;
        }
        pad = padFrom (args[key], error);
        return pad >= 0;
    };
    auto padName = [] (int pad) { return String (smp::pads()[(size_t) pad].label) + " (pad " + String (pad + 1) + ", " + smp::noteName (smp::pads()[(size_t) pad].note) + ")"; };
    // Every change is one undo step, labelled as the assistant's.
    auto finish = [&] (const String& label)
    {
        d->edited (label);
        edit.touched();
        edit.labelNextStep (label, true);
        edit.commitUndoStep();
        status = "AI assistant: " + label;
    };

    if (action == "load_sample")
    {
        int pad = -1;
        if (! needPad ("pad", pad))
            return toolText (error, true);
        const auto path = args.getProperty ("path", {}).toString().trim();
        if (path.isEmpty() || ! File::isAbsolutePath (path))
            return toolText ("Give \"path\": the sample's full path (WAV, AIFF, FLAC, MP3 or Ogg, up to "
                             + String (roundToInt (smp::kPadLimits.maxSeconds)) + " seconds).", true);
        const File file (path);
        edit.commitUndoStep();   // what was done before this call stays a step of its own
        if (auto why = d->loadPad (pad, file); why.isNotEmpty())
            return toolText ("Nothing was changed. " + why, true);
        finish ("Drum Sampler: " + file.getFileName() + " on " + String (smp::pads()[(size_t) pad].label));
        const auto s = d->sampleOn (pad);
        return toolText (file.getFileName() + " is on " + padName (pad) + ": " + smp::lengthText (s != nullptr ? s->seconds() : 0.0)
                         + ". It was copied into the project's Audio folder, so it saves and shares with the song. "
                           "Notes " + String (smp::pads()[(size_t) pad].note) + " play it. One undo step in Lathe.");
    }

    if (action == "clear_pad")
    {
        int pad = -1;
        if (! needPad ("pad", pad))
            return toolText (error, true);
        if (d->fileOn (pad) == File())
            return toolText (padName (pad) + " is already empty.");
        edit.commitUndoStep();
        d->clearPad (pad);
        finish ("Drum Sampler: cleared " + String (smp::pads()[(size_t) pad].label));
        return toolText ("Cleared " + padName (pad) + ". One undo step in Lathe.");
    }

    if (action == "copy_pad")
    {
        int from = -1, to = -1;
        if (! needPad ("pad", from) || ! needPad ("to", to))
            return toolText (error, true);
        if (from == to)
            return toolText ("\"pad\" and \"to\" are the same pad.", true);
        edit.commitUndoStep();
        d->copyPad (from, to);
        finish ("Drum Sampler: copied " + String (smp::pads()[(size_t) from].label) + " to " + smp::pads()[(size_t) to].label);
        return toolText ("Copied " + padName (from) + " (sample and controls) onto " + padName (to) + ". One undo step in Lathe.");
    }

    if (action == "set_pad")
    {
        int pad = -1;
        if (! needPad ("pad", pad))
            return toolText (error, true);
        auto* controls = args.getProperty ("controls", {}).getDynamicObject();
        if (controls == nullptr || controls->getProperties().isEmpty())
            return toolText ("Give \"controls\": an object of control -> value, e.g. {\"tune\": -2, \"decay\": \"300 ms\", \"choke\": 1}. "
                             "Controls: " + smp::controlNames().joinIntoString (", ") + ".", true);
        // Work out every value first, so a mistake in one changes nothing.
        struct Planned { AudioProcessorParameter* param; float value; String note; };
        std::vector<Planned> plan;
        for (auto& prop : controls->getProperties())
        {
            const auto name = controlFrom (prop.name.toString());
            auto* param = name.isNotEmpty() ? d->state.getParameter (smp::paramId (pad, name)) : nullptr;
            if (param == nullptr)
                return toolText ("Nothing was changed. " + quoted (prop.name.toString()) + " isn't a pad control. They are: "
                                 + smp::controlNames().joinIntoString (", ") + ".", true);
            const auto& v = prop.value;
            const auto text = v.toString().trim().toLowerCase();
            std::optional<float> value;
            String why, note;
            if (name == "decay" && (text == "full" || text == "off"))
                value = 1.0f;
            else if (name == "cutoff" && (text == "open" || text == "off"))
                value = 1.0f;
            else if (name == "choke" && (v.isInt() || v.isInt64() || v.isDouble() || text.containsOnly ("0123456789") || text == "off" || text == "none"))
            {
                const int g = text == "off" || text == "none" ? 0 : (v.isString() ? text.getIntValue() : (int) v);
                if (g < 0 || g > 8)
                    return toolText ("Nothing was changed. Choke groups are 1 to 8, or 0 / \"off\" for none.", true);
                value = param->convertTo0to1 ((float) g);
            }
            else if (name == "mode" && (text == "oneshot" || text == "one shot" || text == "trigger"))
                value = 0.0f;
            else
                value = parseValue (*param, v, why, note);
            if (! value.has_value())
                return toolText ("Nothing was changed. " + name + ": " + why, true);
            plan.push_back ({ param, *value, note });
        }
        edit.commitUndoStep();
        StringArray done;
        for (auto& step : plan)
        {
            auto& p = *step.param;
            const auto before = currentText (p);
            const auto target = Edit::parameterTarget (*slot, p);
            const bool wasAutomated = edit.isAutomated (*t, target);
            p.setValueNotifyingHost (step.value);   // no gesture: the whole call is one undo step
            if (wasAutomated)
                edit.overrideAutomation (*t, target);
            String line = p.getName (64).trim() + ": " + before + " -> " + currentText (p);
            if (step.note.isNotEmpty())
                line << " (" << step.note << ")";
            if (wasAutomated)
                line << " (it has an automation lane: that's overridden now, so this value plays)";
            done.add (line);
        }
        finish ("Drum Sampler: " + String (smp::pads()[(size_t) pad].label) + " " + (done.size() == 1 ? done[0].upToFirstOccurrenceOf (":", false, false).fromFirstOccurrenceOf (" ", false, false) : String ("controls")));
        String text = "Changed " + padName (pad) + ". One undo step in Lathe.\n";
        for (auto& line : done)
            text << "- " << line << "\n";
        return toolText (text);
    }

    if (action == "save_kit")
    {
        const auto name = args.getProperty ("name", {}).toString().trim();
        if (name.isEmpty())
            return toolText ("Give the kit a \"name\".", true);
        File saved;
        if (auto why = d->saveKit (name, saved); why.isNotEmpty())
            return toolText (why, true);
        status = "AI assistant: saved the Drum Sampler kit " + saved.getFileNameWithoutExtension();
        return toolText ("Saved every pad (samples and controls) as the kit " + quoted (saved.getFileNameWithoutExtension())
                         + " in Lathe's Kits folder. load_kit with that name puts it on any Drum Sampler.");
    }

    if (action == "load_kit")
    {
        const auto name = args.getProperty ("name", {}).toString().trim();
        if (name.isEmpty())
            return toolText ("Give the kit's \"name\" (list_kits lists them).", true);
        edit.commitUndoStep();
        const auto why = d->loadKit (name);
        if (why.isNotEmpty() && ! why.startsWith ("Loaded"))
        {
            edit.discardUncommitted();
            return toolText (why, true);
        }
        finish ("Drum Sampler: " + d->currentKit + " kit");
        StringArray filled;
        for (int i = 0; i < smp::kNumPads; ++i)
            if (d->fileOn (i) != File())
                filled.add (smp::pads()[(size_t) i].label);
        return toolText ("Loaded the kit " + quoted (d->currentKit) + " on " + quoted (t->name) + ": " + filled.joinIntoString (", ")
                         + ". Its samples were copied into the project's Audio folder. One undo step in Lathe."
                         + (why.isNotEmpty() ? "\n" + why : String()));
    }

    return toolText ("\"action\" is one of load_sample, clear_pad, set_pad, copy_pad, load_kit, save_kit or list_kits.", true);
}


//==============================================================================
// The Keys Sampler: one sample across the keyboard, and its controls.

namespace
{
using devices::KeysSampler;

/** A Keys Sampler control's id from what the tool takes ("loop_start", "filter attack",
    "crossfade"...), or empty. */
String keysControlFrom (const String& raw)
{
    const auto c = raw.trim().toLowerCase().removeCharacters (" _-");
    static const std::map<String, String> aliases {
        { "rootnote", "root" }, { "lowest", "low" }, { "lowkey", "low" }, { "lowestkey", "low" }, { "highest", "high" },
        { "highkey", "high" }, { "highestkey", "high" }, { "crossfade", "xfade" }, { "loopcrossfade", "xfade" },
        { "cents", "fine" }, { "semitones", "tune" }, { "transpose", "tune" }, { "res", "resonance" }, { "q", "resonance" },
        { "filter", "cutoff" }, { "filterenv", "fenv" }, { "filterenvelope", "fenv" }, { "envamount", "fenv" },
        { "filterattack", "fattack" }, { "filterdecay", "fdecay" }, { "filtersustain", "fsustain" }, { "filterrelease", "frelease" },
        { "veltolevel", "velocity" }, { "vel", "velocity" }, { "portamento", "glide" }, { "mode", "voices" },
        { "volume", "level" }, { "gain", "level" }, { "output", "level" }, { "outputlevel", "level" } };
    if (devices::keys::controlNames().contains (c))
        return c;
    if (auto it = aliases.find (c); it != aliases.end())
        return it->second;
    return {};
}

/** The tool's names for the controls, as it lists them. */
String keysControlList()
{
    return "root, low, high (notes: \"C3\" = middle C, or 0-127), start, end (0 to 1 or \"25%\"), loop (true/false), loop_start, "
           "loop_end (0 to 1), crossfade (0 to 0.5 of the loop), attack, decay, release (ms or \"1.5 s\"), sustain (0 to 1), cutoff "
           "(Hz, \"2 kHz\" or \"open\"), resonance (0 to 1), filter_env (-1 to 1: how far the filter envelope moves the cutoff, up to "
           "6 octaves), filter_attack, filter_decay, filter_release (ms), filter_sustain (0 to 1), tune (semitones, -48 to 48), fine "
           "(cents), velocity (0 to 1: how much harder notes play louder), glide (ms or \"off\", in Mono), voices (\"poly\" or \"mono\"), "
           "level (dB, -24 to +6)";
}

/** The names describe_track and get use, by control id. */
String keysToolName (const String& id)
{
    static const std::map<String, String> names { { "loopstart", "loop_start" }, { "loopend", "loop_end" }, { "xfade", "crossfade" },
        { "fenv", "filter_env" }, { "fattack", "filter_attack" }, { "fdecay", "filter_decay" }, { "fsustain", "filter_sustain" },
        { "frelease", "filter_release" } };
    auto it = names.find (id);
    return it != names.end() ? it->second : id;
}

KeysSampler* keysSamplerOn (Track& t, const var& key, std::shared_ptr<PluginSlot>& slot, String& error)
{
    if (! key.isVoid() && key.toString().isNotEmpty())
    {
        slot = findPluginOn (t, key, error);
        if (slot == nullptr)
            return nullptr;
        if (auto* k = dynamic_cast<KeysSampler*> (slot->instance.get()))
            return k;
        error = slot->getName() + " on " + quoted (t.name) + " isn't a Keys Sampler.";
        return nullptr;
    }
    for (auto& p : t.plugins)
        if (auto* k = dynamic_cast<KeysSampler*> (p->instance.get()))
        {
            slot = p;
            return k;
        }
    error = quoted (t.name) + " has no Keys Sampler. Add one first: edit_session, add_plugin \"Keys Sampler\" (on a MIDI track).";
    return nullptr;
}
} // namespace

var Tools::describeKeysSampler (const KeysSampler& kconst) const
{
    namespace keys = devices::keys;
    auto& k = const_cast<KeysSampler&> (kconst);
    var o = obj();
    const auto sample = k.sample();
    const auto file = k.file();
    if (file == File())
        set (o, "sample", var());
    else
    {
        set (o, "sample", file.getFileName());
        if (sample != nullptr)
        {
            set (o, "seconds", rounded (sample->seconds(), 0.001));
            set (o, "channels", sample->audio.getNumChannels());
            set (o, "sample_rate", rounded (sample->rate, 1.0));
        }
        else
            set (o, "missing", "the file isn't there (not pulled yet, or moved): it's silent");
    }
    const int root = roundToInt (k.control ("root"));
    set (o, "root", keys::noteName (root) + " (" + String (root) + ")");
    if (k.rootGuess.note >= 0)
        set (o, "root_guessed", keys::noteName (k.rootGuess.note) + " (from its pitch)");
    set (o, "keys", keys::noteName (roundToInt (k.control ("low"))) + " to " + keys::noteName (roundToInt (k.control ("high"))));
    set (o, "preset", k.getProgramName (k.getCurrentProgram()));
    var controls = obj();
    for (auto& c : keys::controlNames())
        if (auto* param = k.state.getParameter (c))
            set (controls, keysToolName (c).toRawUTF8(), currentText (*param));
    set (o, "controls", controls);
    StringArray presetNames;
    for (auto& p : k.presets())
        presetNames.add (p.name);
    set (o, "presets", presetNames.joinIntoString (", "));
    set (o, "limits", "a sample up to " + String (roundToInt (keys::kLimits.maxSeconds)) + " seconds or "
                      + String (keys::kLimits.maxBytes / 1000000) + " MB");
    return o;
}

var Tools::keysSampler (const var& args, String& status)
{
    namespace keys = devices::keys;
    auto t = findTrack (args.getProperty ("track", {}));
    if (t == nullptr)
        return toolText ("No track called \"" + args.getProperty ("track", {}).toString() + "\". describe_session lists them.", true);
    const auto action = args.getProperty ("action", {}).toString().trim().toLowerCase();

    String error;
    std::shared_ptr<PluginSlot> slot;
    auto* k = keysSamplerOn (*t, args.getProperty ("plugin", {}), slot, error);
    if (k == nullptr)
        return toolText (error, true);

    auto finish = [&] (const String& label)
    {
        k->edited (label);
        edit.touched();
        edit.labelNextStep (label, true);
        edit.commitUndoStep();
        status = "AI assistant: " + label;
    };

    if (action == "get")
        return toolText (JSON::toString (describeKeysSampler (*k), true, 4));

    if (action == "load_sample")
    {
        const auto path = args.getProperty ("path", {}).toString().trim();
        if (path.isEmpty() || ! File::isAbsolutePath (path))
            return toolText ("Give \"path\": the sample's full path (WAV, AIFF, FLAC, MP3 or Ogg, up to "
                             + String (roundToInt (keys::kLimits.maxSeconds)) + " seconds).", true);
        const File file (path);
        edit.commitUndoStep();   // what was done before this call stays a step of its own
        if (auto why = k->loadSample (file); why.isNotEmpty())
            return toolText ("Nothing was changed. " + why, true);
        finish ("Keys Sampler: " + file.getFileName());
        const auto s = k->sample();
        return toolText (file.getFileName() + " is on the Keys Sampler on " + quoted (t->name) + ": "
                         + devices::sampler::lengthText (s != nullptr ? s->seconds() : 0.0) + ". " + k->rootGuessText()
                         + " It was copied into the project's Audio folder, so it saves and shares with the song. Notes from "
                         + keys::noteName (roundToInt (k->control ("low"))) + " to " + keys::noteName (roundToInt (k->control ("high")))
                         + " play it. One undo step in Lathe.");
    }

    if (action == "clear")
    {
        if (k->file() == File())
            return toolText ("The Keys Sampler on " + quoted (t->name) + " has no sample already.");
        edit.commitUndoStep();
        const auto name = k->file().getFileName();
        k->clearSample();
        finish ("Keys Sampler: cleared the sample");
        return toolText ("Took " + name + " off the Keys Sampler on " + quoted (t->name) + ". One undo step in Lathe.");
    }

    if (action == "set")
    {
        auto* controls = args.getProperty ("controls", {}).getDynamicObject();
        const auto presetName = args.getProperty ("preset", {}).toString().trim();
        if ((controls == nullptr || controls->getProperties().isEmpty()) && presetName.isEmpty())
            return toolText ("Give \"controls\": an object of control -> value, e.g. {\"root\": \"A2\", \"loop\": true, \"release\": \"1.2 s\"}, "
                             "or \"preset\". Controls: " + keysControlList() + ".", true);
        int preset = -1;
        if (presetName.isNotEmpty())
        {
            const auto list = k->presets();
            StringArray names;
            for (int i = 0; i < (int) list.size(); ++i)
            {
                names.add (list[(size_t) i].name);
                if (presetName.equalsIgnoreCase (list[(size_t) i].name))
                    preset = i;
            }
            if (preset < 0)
                return toolText ("Nothing was changed. There's no preset called " + quoted (presetName) + ". They are: "
                                 + names.joinIntoString (", ") + ".", true);
        }
        // Work out every value first, so a mistake in one changes nothing.
        struct Planned { AudioProcessorParameter* param; float value; String note; };
        std::vector<Planned> plan;
        bool guess = false;
        if (controls != nullptr)
            for (auto& prop : controls->getProperties())
            {
                const auto name = keysControlFrom (prop.name.toString());
                auto* param = name.isNotEmpty() ? k->state.getParameter (name) : nullptr;
                if (param == nullptr)
                    return toolText ("Nothing was changed. " + quoted (prop.name.toString()) + " isn't a Keys Sampler control. They are: "
                                     + keysControlList() + ".", true);
                const auto& v = prop.value;
                const auto text = v.toString().trim().toLowerCase();
                std::optional<float> value;
                String why, note;
                if (name == "root" && text == "guess")
                {
                    if (k->sample() == nullptr)
                        return toolText ("Nothing was changed. There's no sample to guess the root of.", true);
                    guess = true;
                    continue;
                }
                if (name == "root" || name == "low" || name == "high")
                {
                    const int n = v.isString() ? keys::noteFrom (text) : (v.isInt() || v.isInt64() || v.isDouble()) ? roundToInt ((double) v) : -1;
                    if (n < 0 || n > 127)
                        return toolText ("Nothing was changed. " + keysToolName (name) + ": " + quoted (v.toString())
                                         + " isn't a note. Give a name like \"C3\" (middle C), \"F#2\" or \"Bb4\", or a number 0 to 127.", true);
                    value = param->convertTo0to1 ((float) n);
                }
                else if (name == "cutoff" && (text == "open" || text == "off"))
                    value = 1.0f;
                else if (name == "glide" && (text == "off" || text == "none"))
                    value = 0.0f;
                else
                    value = parseValue (*param, v, why, note);
                if (! value.has_value())
                    return toolText ("Nothing was changed. " + keysToolName (name) + ": " + why, true);
                plan.push_back ({ param, *value, note });
            }
        // The key range can't be upside down.
        {
            float lo = k->control ("low"), hi = k->control ("high");
            for (auto& step : plan)
            {
                auto* rp = dynamic_cast<RangedAudioParameter*> (step.param);
                if (rp != nullptr && rp->paramID == "low")  lo = rp->convertFrom0to1 (step.value);
                if (rp != nullptr && rp->paramID == "high") hi = rp->convertFrom0to1 (step.value);
            }
            if (lo > hi)
                return toolText ("Nothing was changed. The lowest key (" + keys::noteName (roundToInt (lo)) + ") would be above the highest ("
                                 + keys::noteName (roundToInt (hi)) + ").", true);
        }
        edit.commitUndoStep();
        StringArray done;
        if (preset >= 0)
        {
            k->Device::setCurrentProgram (preset);   // its settings; the undo step is this call's
            done.add ("preset: " + k->getProgramName (preset) + " (attack, decay, sustain, release, filter, tune, velocity, glide, voices, level)");
        }
        for (auto& step : plan)
        {
            auto& p = *step.param;
            const auto before = currentText (p);
            const auto target = Edit::parameterTarget (*slot, p);
            const bool wasAutomated = edit.isAutomated (*t, target);
            p.setValueNotifyingHost (step.value);   // no gesture: the whole call is one undo step
            if (wasAutomated)
                edit.overrideAutomation (*t, target);
            String line = p.getName (64).trim() + ": " + before + " -> " + currentText (p);
            if (step.note.isNotEmpty())
                line << " (" << step.note << ")";
            if (wasAutomated)
                line << " (it has an automation lane: that's overridden now, so this value plays)";
            done.add (line);
        }
        if (guess)
        {
            const auto before = keys::noteName (roundToInt (k->control ("root")));
            k->guessRootAgain();
            done.add ("Root: " + before + " -> " + keys::noteName (roundToInt (k->control ("root"))) + " (" + k->rootGuessText() + ")");
        }
        finish ("Keys Sampler: " + (done.size() == 1 ? done[0].upToFirstOccurrenceOf (":", false, false) : String ("controls")));
        String text = "Changed the Keys Sampler on " + quoted (t->name) + ". One undo step in Lathe.\n";
        for (auto& line : done)
            text << "- " << line << "\n";
        return toolText (text);
    }

    return toolText ("\"action\" is one of load_sample, clear, set or get.", true);
}

//==============================================================================
// The Drum Sequencer: a MIDI clip's drum part as a step grid, one lane per drum (a Drum
// Sampler's pads when the track has one), and which editor the track's clips open in.

var Tools::drumPattern (const var& args, String& status)
{
    auto t = findTrack (args.getProperty ("track", {}));
    if (t == nullptr)
        return toolText ("No track called \"" + args.getProperty ("track", {}).toString() + "\". describe_session lists them.", true);
    if (! t->isMidi())
        return toolText (quoted (t->name) + " is " + Edit::trackKindToString (t->kind) + " track; only MIDI tracks have drum parts.", true);
    const auto action = args.getProperty ("action", "get").toString().trim().toLowerCase();

    auto viewName = [] (NoteView v) { return String (v == NoteView::drums ? "drum_sequencer" : "piano_roll"); };

    if (action == "set_view")
    {
        const auto v = args.getProperty ("view", {}).toString().trim().toLowerCase().replaceCharacter (' ', '_');
        NoteView view;
        if (v == "drum_sequencer" || v == "drums")      view = NoteView::drums;
        else if (v == "piano_roll" || v == "piano")     view = NoteView::pianoRoll;
        else if (v == "auto" || v == "automatic")       view = NoteView::automatic;
        else
            return toolText ("\"view\" is drum_sequencer, piano_roll or auto (the Drum Sequencer on a Drum Sampler's track, else the piano roll).", true);
        t->noteView = view;
        edit.markDirty();
        edit.sendChangeMessage();   // an editor open on the track switches over
        status = "AI assistant: " + quoted (t->name) + " opens in the " + (t->effectiveNoteView() == NoteView::drums ? "Drum Sequencer" : "piano roll");
        return toolText (quoted (t->name) + "'s clips now open in the " + (t->effectiveNoteView() == NoteView::drums ? "Drum Sequencer" : "piano roll")
                         + ". It's saved with the song (a view, so not an undo step).");
    }

    // The lanes: a Drum Sampler's pads (named after their samples), else Lathe's drum notes.
    devices::DrumSampler* sampler = nullptr;
    if (auto* slot = t->drumSamplerSlot())
        sampler = dynamic_cast<devices::DrumSampler*> (slot->instance.get());
    std::array<String, 16> sampleNames;
    if (sampler != nullptr)
        for (int i = 0; i < smp::kNumPads; ++i)
            if (sampler->fileOn (i) != File())
                sampleNames[(size_t) i] = sampler->fileOn (i).getFileNameWithoutExtension();

    // The clip: by id, or the one a bar is in, or the track's only MIDI clip.
    Clip* clip = nullptr;
    StringArray clipList;
    int midiClips = 0;
    for (auto& c : t->clips)
        if (c.kind == ClipKind::midi)
        {
            ++midiClips;
            clipList.add (String (c.id) + " (bars " + barText (c.start) + " to " + barText (c.end()) + ")");
        }
    if (args.hasProperty ("clip") && ! args["clip"].isVoid())
    {
        clip = t->findAnyClip ((int) args["clip"]);   // a launch clip counts too
        if (clip == nullptr || clip->kind != ClipKind::midi)
            return toolText (quoted (t->name) + " has no MIDI clip " + args["clip"].toString() + ". Its clips: " + clipList.joinIntoString (", ") + ".", true);
    }
    else if (args.hasProperty ("bar"))
    {
        const double beat = toBeats ((double) args["bar"]);
        for (auto& c : t->clips)
            if (c.kind == ClipKind::midi && beat >= c.start - 1.0e-9 && beat < c.end() - 1.0e-9)
                clip = &c;
        if (clip == nullptr)
            return toolText ("No MIDI clip on " + quoted (t->name) + " at bar " + args["bar"].toString() + ". Its clips: "
                             + (clipList.isEmpty() ? String ("none") : clipList.joinIntoString (", ")) + ".", true);
    }
    else if (midiClips == 1)
    {
        for (auto& c : t->clips)
            if (c.kind == ClipKind::midi)
                clip = &c;
    }
    else
        return toolText (midiClips == 0 ? quoted (t->name) + " has no MIDI clips. write_notes makes one (its drum grids are the same notes)."
                                        : "Say which clip (\"clip\": its id, or \"bar\": a bar it's in). " + quoted (t->name) + "'s MIDI clips: "
                                              + clipList.joinIntoString (", ") + ".", true);

    const auto resolutionName = args.getProperty ("resolution", "1/16").toString();
    const double step = drumgrid::stepFromName (resolutionName);
    if (step <= 0.0)
        return toolText ("\"resolution\" is 1/4, 1/8, 1/16 (the default), 1/32, 1/8T or 1/16T.", true);
    auto lanes = drumgrid::lanes (clip->notes, sampler != nullptr ? &sampleNames : nullptr);
    const int steps = drumgrid::numSteps (clip->length, step);

    auto laneKeyHelp = [&]
    {
        StringArray names;
        for (auto& l : lanes)
            names.add (l.pad >= 0 ? String (l.pad + 1) + " " + l.name + (l.sample.isNotEmpty() ? " (" + l.sample + ")" : String())
                                  : l.drum.isNotEmpty() ? l.drum : l.name);
        return "The lanes: " + names.joinIntoString (", ") + ". A lane is also its note (\"C1\", 36).";
    };
    auto findLanes = [&] (const var& list, std::vector<int>& out, String& error)
    {
        if (list.isVoid())
            return true;
        auto* arr = list.getArray();
        if (arr == nullptr)
        {
            error = "Give the lanes as a list, e.g. [\"hat\", \"ohat\"].";
            return false;
        }
        for (auto& key : *arr)
        {
            const int i = drumgrid::findLane (lanes, key);
            if (i < 0)
            {
                error = "No lane " + quoted (key.toString()) + ". " + laneKeyHelp();
                return false;
            }
            out.push_back (i);
        }
        return true;
    };

    // A lane's steps, a space between beats and | between bars (as the notation reads them).
    const double perBar = edit.beatsPerBar();
    auto spaced = [&] (const String& text)
    {
        String out;
        for (int k = 0; k < text.length(); ++k)
        {
            const double beat = k * step;
            if (k > 0 && std::abs (std::remainder (clip->start + beat, perBar)) < 1.0e-6)
                out << " | ";
            else if (k > 0 && std::abs (std::remainder (beat, 1.0)) < 1.0e-6)
                out << " ";
            out << text[k];
        }
        return out;
    };
    auto laneSteps = [&] (int pitch) { return spaced (drumgrid::laneText (clip->notes, pitch, steps, step)); };
    auto describe = [&]
    {
        var o = obj();
        set (o, "track", t->name);
        set (o, "clip", clip->id);
        set (o, "bars", barText (clip->start) + " to " + barText (clip->end()));
        set (o, "resolution", drumgrid::stepName (step));
        set (o, "steps", steps);
        set (o, "note_editor", viewName (t->effectiveNoteView()));
        set (o, "lanes_from", sampler != nullptr ? "the Drum Sampler's pads" : "Lathe's drum notes (no Drum Sampler on the track)");
        Array<var> list;
        StringArray quiet;
        for (auto& l : lanes)
        {
            bool hits = false;
            for (auto& n : clip->notes)
                hits = hits || (n.pitch == l.pitch && n.start < clip->length);
            if (! hits && (l.pad < 0 || l.empty))
            {
                quiet.add (l.pad >= 0 ? String (l.pad + 1) + " " + l.name : l.drum.isNotEmpty() ? l.drum : l.name);
                continue;
            }
            var lo = obj();
            set (lo, "lane", l.name);
            if (l.pad >= 0)
                set (lo, "pad", l.pad + 1);
            if (l.drum.isNotEmpty())
                set (lo, "drum", l.drum);
            set (lo, "note", smp::noteName (l.pitch) + " (" + String (l.pitch) + ")");
            if (l.sample.isNotEmpty())
                set (lo, "sample", l.sample);
            if (! t->pitchPlays (l.pitch))
                set (lo, "silent", t->mutedPitches.count (l.pitch) ? "muted while editing" : "another lane is soloed");
            set (lo, "steps", laneSteps (l.pitch));
            if (auto loop = clip->laneLoops.find (l.pitch); loop != clip->laneLoops.end())
                set (lo, "length", roundToInt (loop->second / step));   // its own: the first steps repeat
            bool chancy = false;
            for (auto& n : clip->notes)
                chancy = chancy || (n.pitch == l.pitch && n.start < clip->length && n.chance < 1.0f);
            if (chancy)
                set (lo, "chance", spaced (drumgrid::chanceText (clip->notes, l.pitch, steps, step)));
            list.add (lo);
        }
        set (o, "lanes", list);
        if (! quiet.isEmpty())
            set (o, (sampler != nullptr ? "empty_pads" : "unused_lanes"), quiet.joinIntoString (", "));
        Array<var> off;
        for (auto& n : clip->notes)
            if (n.start < clip->length && ! drumgrid::onGrid (n, step))
            {
                var no = obj();
                set (no, "note", smp::noteName (n.pitch) + " (" + String (n.pitch) + ")");
                set (no, "start_bar", rounded (toBar (clip->start + n.start)));
                set (no, "length_beats", rounded (n.length));
                set (no, "velocity", jlimit (1, 127, roundToInt (n.velocity * 127.0f)));
                off.add (no);
            }
        if (! off.isEmpty())
            set (o, "off_grid", off);   // shown in the steps where they start; set keeps them unless their lane is written
        set (o, "key", ". rest, x hit (100), X accent (120), o ghost (45), 1-9 velocity 14 to 127; a space between beats, | between bars. "
                       "chance (only on lanes with hits that play by chance): x always, 1-9 10% to 90% of the times round");
        return o;
    };

    if (action == "get")
        return toolText (JSON::toString (describe(), true, 4));

    if (action == "randomize")
    {
        std::vector<int> which;
        String error;
        if (! findLanes (args.getProperty ("lanes", {}), which, error))
            return toolText (error, true);
        if (which.empty())
            return toolText ("Give \"lanes\": the lanes to roll, e.g. [\"hat\", \"kick\"]. " + laneKeyHelp(), true);
        const auto d = args.getProperty ("density", "medium").toString().trim().toLowerCase();
        if (d != "sparse" && d != "medium" && d != "busy")
            return toolText ("\"density\" is sparse, medium (the default) or busy.", true);
        const auto density = d == "sparse" ? drumgrid::Density::sparse : d == "busy" ? drumgrid::Density::busy : drumgrid::Density::medium;
        Random dice;
        if (args.hasProperty ("seed"))
            dice.setSeed ((int64) args["seed"]);
        else
            dice.setSeedRandomly();
        auto notes = clip->notes;
        StringArray rolled;
        for (int i : which)
        {
            const auto& l = lanes[(size_t) i];
            int n = drumgrid::randomize (notes, l.pitch, l.drum, step, clip->length, perBar, density, dice);
            if (auto loop = clip->laneLoops.find (l.pitch); loop != clip->laneLoops.end())
            {
                drumgrid::applyLoop (notes, l.pitch, loop->second, clip->length);   // its own length: the first pass repeats
                n = 0;
                for (auto& note : notes)
                    n += note.pitch == l.pitch && note.start < clip->length ? 1 : 0;
            }
            rolled.add (l.name + " (" + String (n) + (n == 1 ? " hit)" : " hits)"));
        }
        edit.commitUndoStep();
        edit.beginClipEdit();
        clip->notes = notes;
        edit.changed();
        const auto label = "Drum pattern: rolled " + rolled.joinIntoString (", ") + " on " + quoted (t->name);
        edit.labelNextStep (label, true);
        edit.commitUndoStep();
        status = "AI assistant: " + label;
        return toolText ("Rolled new parts (" + d + "): " + rolled.joinIntoString (", ") + ". One undo step in Lathe. The part now:\n"
                         + JSON::toString (describe(), true, 4));
    }

    if (action == "mute")
    {
        std::vector<int> muted, soloed;
        String error;
        if (! findLanes (args.getProperty ("mute", {}), muted, error) || ! findLanes (args.getProperty ("solo", {}), soloed, error))
            return toolText (error, true);
        t->mutedPitches.clear();
        t->soloPitches.clear();
        for (int i : muted)  t->mutedPitches.insert (lanes[(size_t) i].pitch);
        for (int i : soloed) t->soloPitches.insert (lanes[(size_t) i].pitch);
        edit.needsRebuild = true;
        edit.sendChangeMessage();
        status = "AI assistant: lanes muted on " + quoted (t->name);
        return toolText (muted.empty() && soloed.empty()
                             ? "Every lane on " + quoted (t->name) + " plays again."
                             : "Done: " + String ((int) muted.size()) + " lane(s) muted and " + String ((int) soloed.size()) + " soloed on "
                                   + quoted (t->name) + ". It's for listening while editing: not saved, not an undo step, and it ends when the "
                                     "person closes the clip editor (or call mute with empty lists).");
    }

    if (action == "set")
    {
        auto* given = args.getProperty ("lanes", {}).getDynamicObject();
        auto* chances = args.getProperty ("chance", {}).getDynamicObject();
        auto* lengths = args.getProperty ("lengths", {}).getDynamicObject();
        auto none_ = [] (DynamicObject* o) { return o == nullptr || o->getProperties().isEmpty(); };
        if (none_ (given) && none_ (chances) && none_ (lengths))
            return toolText ("Give \"lanes\": lane -> steps, e.g. {\"kick\": \"x... x... x... x...\", \"snare\": \"....x.......x...\"} "
                             "(and/or \"chance\" or \"lengths\"). Steps loop to fill the clip; \"....\" clears a lane. " + laneKeyHelp(), true);
        if (none_ (given))
            given = nullptr;
        // Check everything first, so a mistake changes nothing.
        Clip work = *clip;
        auto& notes = work.notes;
        // A lane's own length (steps at this resolution; "clip" or 0: the whole clip). Its first
        // steps then repeat through the clip.
        StringArray lengthNotes;
        if (lengths != nullptr)
            for (auto& p : lengths->getProperties())
            {
                const int i = drumgrid::findLane (lanes, p.name.toString());
                if (i < 0)
                    return toolText ("No lane " + quoted (p.name.toString()) + ". " + laneKeyHelp() + " Nothing was changed.", true);
                const auto& l = lanes[(size_t) i];
                const auto v = p.value.toString().trim().toLowerCase();
                const int n = v == "clip" || v == "whole" ? 0 : v.getIntValue();
                if (! (v == "clip" || v == "whole" || v.containsOnly ("0123456789")) || n < 0 || n > 256)
                    return toolText (l.name + ": a length is a number of steps (1 to 256) or \"clip\". Nothing was changed.", true);
                if (n == 0 || n >= steps)
                    work.laneLoops.erase (l.pitch);
                else
                    work.laneLoops[l.pitch] = n * step;
                lengthNotes.add (l.name + (n == 0 || n >= steps ? String (" runs the whole clip") : " repeats every " + String (n) + " steps"));
            }
        StringArray written;
        static const NamedValueSet none;
        for (auto& p : given != nullptr ? given->getProperties() : none)
        {
            const int i = drumgrid::findLane (lanes, p.name.toString());
            if (i < 0)
                return toolText ("No lane " + quoted (p.name.toString()) + ". " + laneKeyHelp() + " Nothing was changed.", true);
            const auto r = drumgrid::writeLane (notes, lanes[(size_t) i].pitch, p.value.toString(), step, clip->length);
            if (r.failed())
                return toolText (lanes[(size_t) i].name + ": " + r.getErrorMessage() + " Nothing was changed.", true);
            written.add (lanes[(size_t) i].name);
        }
        // Chances: lane -> a percentage for all its hits, or per step (x always, 1-9 10% to 90%).
        if (chances != nullptr)
            for (auto& p : chances->getProperties())
            {
                const int i = drumgrid::findLane (lanes, p.name.toString());
                if (i < 0)
                    return toolText ("No lane " + quoted (p.name.toString()) + ". " + laneKeyHelp() + " Nothing was changed.", true);
                const auto& l = lanes[(size_t) i];
                const auto text = p.value.toString().trim();
                if (p.value.isInt() || p.value.isInt64() || p.value.isDouble() || text.trimCharactersAtEnd ("%").containsOnly ("0123456789."))
                {
                    const double pc = text.trimCharactersAtEnd ("%").getDoubleValue();
                    if (! (pc >= 1.0 && pc <= 100.0))
                        return toolText (l.name + ": a chance is 1 to 100 (%). Nothing was changed.", true);
                    drumgrid::setLaneChance (notes, l.pitch, clip->length, (float) (pc / 100.0));
                }
                else if (const auto r = drumgrid::writeChance (notes, l.pitch, text, step, clip->length); r.failed())
                    return toolText (l.name + ": " + r.getErrorMessage() + " Nothing was changed.", true);
                written.addIfNotAlreadyThere (l.name + " (chance)");
            }
        for (auto& [pitch, beats] : work.laneLoops)
            drumgrid::applyLoop (notes, pitch, beats, work.length);
        if (! lengthNotes.isEmpty())
            written.add (lengthNotes.joinIntoString (", "));
        if ((bool) args.getProperty ("clear_others", false) && given != nullptr)
        {
            std::set<int> keep;
            for (auto& p : given->getProperties())
                keep.insert (lanes[(size_t) drumgrid::findLane (lanes, p.name.toString())].pitch);
            notes.erase (std::remove_if (notes.begin(), notes.end(),
                                         [&] (const Note& n) { return keep.count (n.pitch) == 0 && n.start < clip->length; }),
                         notes.end());
        }
        const int clipId = clip->id;
        edit.commitUndoStep();   // what was done before this call stays a step of its own
        edit.beginClipEdit();
        clip->notes = work.notes;
        clip->laneLoops = work.laneLoops;
        edit.changed();
        const auto label = "Drum pattern: " + written.joinIntoString (", ") + " on " + quoted (t->name);
        edit.labelNextStep (label, true);
        edit.commitUndoStep();
        status = "AI assistant: " + label;
        lanes = drumgrid::lanes (clip->notes, sampler != nullptr ? &sampleNames : nullptr);
        return toolText ("Wrote " + written.joinIntoString (", ") + " in clip " + String (clipId) + " (" + drumgrid::stepName (step)
                         + " steps). One undo step in Lathe. The part now:\n" + JSON::toString (describe(), true, 4));
    }

    return toolText ("\"action\" is get, set, randomize, mute or set_view.", true);
}

} // namespace lathe::assistant
