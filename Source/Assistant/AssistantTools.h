#pragma once

#include "../Engine/Engine.h"
#include "../Model/Missing.h"

namespace lathe { class Compare; }
namespace lathe::control { class ControlSurfaces; }
namespace lathe::devices { class DrumSampler; class KeysSampler; }

namespace lathe::assistant
{
/** A Drum Sampler pad from what the assistant said (1-16, "kick", "C1", a note number): 0-based,
    or -1 with `error`. */
int padFromKey (const var&, String& error);

//==============================================================================
/** What the AI assistant tools do, against the open project. Message thread only.

    They read the project, control the transport, and change the project. Each call
    that changes the project is one undo step in Lathe (Cmd/Ctrl+Z takes it back). */
class Tools
{
public:
    Tools (Edit&, Engine&);
    ~Tools();

    /** The Compare window's versions (compare_mix). The app sets it; null: no Compare. */
    Compare* compare = nullptr;
    /** Control surfaces (the APCs, the Launchpad Pro MK3): listed by describe_session, switched and moved by launch_view
        surfaces. The app sets it; null: none. */
    control::ControlSurfaces* surfaces = nullptr;

    /** A tool that takes a while (measure_performance, compare_processing_cores): Lathe plays
        for real meanwhile, so it runs on the message thread's timer, not in one call. */
    struct Job
    {
        WaitableEvent done { true };   // stays signalled once it's finished
        var result;                     // set before done is signalled
    };
    static bool isLongTool (const String& name);
    /** Starts one. Returns null with `immediate` set if it can't start (the reason) . */
    std::shared_ptr<Job> startLongTool (const String& name, const var& args, var& immediate);
    /** Lathe's status bar, for news during a long tool. */
    std::function<void (const String&)> showStatus;

    /** Runs a tool. Returns an MCP tool result. `status`, if set, is shown in Lathe's
        status bar so you can see what the assistant did. */
    var call (const String& name, const var& arguments, String& status);

    /** File > New, Open and Save, which only the app can do (it owns the window, the recent
        list and the cloud link). Each runs at once, with no dialogs, and returns what went
        wrong, or nothing when it worked. The app sets them; tests set their own. */
    struct ProjectHooks
    {
        std::function<String (const File& templateFile)> newProject;   // File() = a plain new project
        std::function<String (const File&)> openProject;
        std::function<String (const File& saveAs)> save;               // File() = save where it is
        /** Help > Getting Started (getting_started): action "status", "show", "hide" or "show_me"
            (with a step id). Returns the checklist's status, or sets error. */
        std::function<var (const String& action, const String& step, String& error)> gettingStarted;
        File projectsDir = getProjectsDir(), templatesDir = getTemplatesDir();
    };
    ProjectHooks project;

    /** Range selection (the range tool, RangeTool.cpp): the arrangement's selected range and the
        range clipboard the person's Cut, Copy and Paste use. The app sets them; unset (tests), the
        tool keeps its own range and clipboard. */
    struct RangeHooks
    {
        std::function<Edit::TimeRange()> selected;              // the range selected now (empty: none)
        std::function<void (const Edit::TimeRange&)> select;    // shows one; an empty one deselects
        Edit::RangeBlock* clipboard = nullptr;
        std::function<void()> clipboardChanged;                 // after copy or cut
    };
    RangeHooks rangeHooks;

    /** How edit_session loads a plug-in. The app's own loader; tests put in their own. */
    std::function<std::shared_ptr<PluginSlot> (const PluginDescription&, String& error)> loadPlugin;
    /** How duplicate_track makes the copy's plug-ins, from their saved settings. Tests put in their own. */
    Edit::PluginFactory copyPlugin;

    // Building blocks (public for the tests).
    var describeSession() const;
    var describeTrack (const Track&) const;
    StringArray findProblems() const;
    /** The range selected now (the app's, or the tool's own), and what's on the range clipboard. */
    Edit::TimeRange currentRange() const;
    var describeRange (const Edit::TimeRange&) const;
    var describeClipboard() const;
    /** By id, or by name (any case); also "Master" and returns. */
    std::shared_ptr<Track> findTrack (const var& nameOrId) const;

    /** The channels (track ids) a call to a song-changing tool would change, so a change the
        person made elsewhere needn't hold it back. False when it reaches beyond named channels
        (tempo, adding or removing tracks, a track it can't find, a new project). */
    bool channelsTouched (const String& tool, const var& args, Array<int>& ids) const;

private:
    var trackSummary (const Track&) const;
    /** A track's automation lanes: what each drives, whether it plays, and its points (all of
        them up to 64, else a summary). `full` false: one line for describe_session. */
    var automationOf (const Track&, bool full) const;
    /** edit_session's set_lfo: adds, edits, removes, flattens or re-rolls an LFO region on a
        lane (from_bar/to_bar already read). Returns what was done, or empty with `error`. */
    String setLfo (const var& change, Track&, const AutoTarget&, bool ranged, double from, double to, String& error);
    var pluginList (const Track&) const;
    String describeInput (const Track&) const;
    String describeOutput (const Track&) const;
    double toBar (double beats) const     { return 1.0 + beats / edit.beatsPerBar(); }
    double toBeats (double bar) const     { return (bar - 1.0) * edit.beatsPerBar(); }

    var getNotes (const var& args) const;
    var gettingStarted (const var& args, String& status);
    /** What the song uses that isn't on this computer, and finding it (File > Missing Files and Plug-ins). */
    var missingFiles (const var& args, String& status);
    var missingSummary (const missing::List&) const;
    var writeNotes (const var& args, String& status);
    var importMidi (const var& args, String& status);
    var convertToMidi (const var& args, String& status);
    var clipTempoPitch (const var& args, String& status);
    var tempoPitchOf (const Track&, const Clip&) const;
    var exportMidi (const var& args, String& status);
    var play (const var& args, String& status);
    var stop (String& status);
    var setLoop (const var& args, String& status);
    var listPlugins (const var& args) const;
    /** Stars or unstars a plug-in in this computer's favourites (not an undo step). */
    var favouritePlugin (const var& args, String& status);
    var editSession (const var& args, String& status);
    var newProject (const var& args, String& status);
    var openProject (const var& args, String& status);
    var saveProject (const var& args, String& status);
    /** Before replacing the open project: what unsaved changes mean (args["unsaved"]). Empty if it's fine to go on. */
    String settleUnsaved (const var& args, const String& doing);
    /** The tool can't run while Lathe records, measures or exports. Empty if it can. */
    String busyReason() const;
    std::shared_ptr<Job> startExport (const var& args, var& immediate);
    std::shared_ptr<Job> startAnalysis (const var& args, var& immediate);
    std::shared_ptr<Job> startCompare (const var& args, var& immediate);
    /** An export or an analysis is rendering (they take the engine over, one at a time). */
    bool isRendering() const;
    var getPluginParams (const var& args) const;
    var setPluginParams (const var& args, String& status);
    /** A Drum Sampler's pads, samples, controls and kits. */
    var drumSampler (const var& args, String& status);
    var describeDrumSampler (const devices::DrumSampler&) const;
    /** A Keys Sampler's sample and controls. */
    var keysSampler (const var& args, String& status);
    var describeKeysSampler (const devices::KeysSampler&) const;
    /** The Drum Sequencer: a clip's drum part as steps by lane, and which editor a track opens in. */
    var drumPattern (const var& args, String& status);
    /** The Launch view (SessionTool.cpp): the grid, slots' clips and launch settings, scenes, launching. */
    var session (const var& args, String& status);
    var sessionGrid() const;
    /** The longest a clip can be, in beats: its audio's length (no limit for MIDI). */
    double longestClip (const Clip&) const;
    /** A track's launch clips for describe_track; void when it has none. */
    var slotsOf (const Track&) const;
    /** The looper's rings (the looper tool, LooperTool.cpp). */
    var looper (const var& args, String& status);
    var looperSummary() const;
    var ringOf (const Track&) const;
    /** One line about the session for describe_session; void when the song has none. */
    var sessionSummary() const;
    /** The connected control surfaces: map, on or off, ports and the session box. */
    var surfacesSummary() const;
    var surfacesAction (const var& args, String& status);
    /** Controller maps and song mappings (ControllerTool.cpp, docs/controllers.md). */
    var controllerMap (const var& args, String& status);
    var songMappingsAction (const var& args, String& status);
    /** The open song's song mappings, for controller_map and describe_session. */
    var songMappingsSummary() const;
    /** Range selection (RangeTool.cpp): select, copy, cut, delete, paste, bounce to a sampler. */
    var rangeTool (const var& args, String& status);
    /** The range a call means (tracks, from_bar, to_bar, else the selection's); empty with `error`. */
    Edit::TimeRange rangeFrom (const var& args, String& error) const;
    void showRange (const Edit::TimeRange&);
    Edit::RangeBlock& rangeClipboard();
    Edit::TimeRange ownRange;
    Edit::RangeBlock ownClipboard;

    /** The installed plug-in a name means: exact name first, then a unique partial match.
        Sets `error` (naming the candidates when it's ambiguous) and returns nothing otherwise. */
    std::optional<PluginDescription> findInstalledPlugin (const String& name, String& error) const;
    /** "instrument", "note generator" or "effect", as far as Lathe can tell without loading it. */
    String pluginKind (const PluginDescription&) const;
    String barText (double beats) const;

    class Measurer;
    friend class Measurer;
    std::unique_ptr<Measurer> measurer;
    class Exporter;
    std::unique_ptr<Exporter> exporter;
    class Analyser;
    std::unique_ptr<Analyser> analyser;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    void measurerFinished (const Measurer*);

    Edit& edit;
    Engine& engine;
};
} // namespace lathe::assistant
