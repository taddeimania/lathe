#pragma once

#include "../Common.h"
#include <set>
#include <tuple>
#include "Automation.h"
#include "Loops.h"
#include "ChannelEq.h"
#include "Keys.h"
#include "Notes.h"

namespace lathe
{
//==============================================================================
// The project model. Everything here is owned and edited on the message thread.
// The audio engine never walks these structures directly: it reads atomics
// (fader, pan, mute, solo, arm, monitor, send levels, bypass) and works from a
// render snapshot that Engine::rebuild() builds after every structural change.
//==============================================================================

struct Note
{
    int pitch = 60;
    double start = 0.0;    // beats, relative to the clip start
    double length = 1.0;   // beats
    float velocity = 0.8f;
    /** How likely it is to play each time it comes round, 0..1 (the Drum Sequencer's Chance);
        1, the usual, always. Saved only when it's less. */
    float chance = 1.0f;
};

/** Non-note MIDI recorded from a controller: CC, pitch bend, aftertouch. */
struct MidiEvent
{
    double beat = 0.0;     // relative to the clip start
    uint8 data[3] {};
    int size = 0;
};

enum class ClipKind { audio, midi };

//==============================================================================
// The Launch view (docs/launch.md): a grid of clips to launch live. Columns are the tracks,
// rows are scenes. A track's launch clips (Track::slots) are separate from its arrangement
// clips; while one plays, the track's arrangement clips are silent until Back to Arrangement.

/** When a launch lands: on the song's setting (Edit::launchQuantize), or right away, or on the
    next 1/16, 1/8, 1/4, 1/2 note, or the next 1, 2, 4 or 8 bars (counted from the song's start). */
enum class LaunchQuantize { song = -1, none = 0, sixteenth, eighth, quarter, half, bar, bars2, bars4, bars8 };

/** What a launch clip does when its "after" time is up (always on its own track). */
enum class FollowAction
{
    none,       // keep playing (looping, or stop at its end if it doesn't loop)
    stop,
    again,      // play it again from the start
    next,       // the next filled slot down (empty ones are skipped; wraps round)
    previous,   // the next filled slot up (wraps round)
    first,      // the first filled slot
    last,       // the last filled slot
    clip        // the slot in row `target` (1-based); the track stops if that slot is empty
};

/** How a launch clip launches and what it does next. Arrangement clips carry it too (unused),
    so a clip dragged between the views keeps it. Saved only when it differs from the default. */
struct ClipLaunch
{
    LaunchQuantize quantize = LaunchQuantize::song;
    bool loop = true;
    /** How long the clip plays before its follow action, in beats; 0 = its own length (so
        "after it has played once"). */
    double followAfter = 0.0;
    FollowAction actionA = FollowAction::none, actionB = FollowAction::none;
    /** How likely A is, 0..100; the rest of the time B happens. */
    int chanceA = 100;
    /** For FollowAction::clip: the row (1-based) each action jumps to. */
    int targetA = 1, targetB = 1;
    /** Its own colour in the grid; transparent (the default) = the track's. */
    Colour colour;

    bool hasFollow() const noexcept   { return actionA != FollowAction::none || (actionB != FollowAction::none && chanceA < 100); }
    bool isDefault() const noexcept   { return *this == ClipLaunch(); }
    bool operator== (const ClipLaunch& o) const noexcept
    {
        return quantize == o.quantize && loop == o.loop && exactlyEqual (followAfter, o.followAfter) && actionA == o.actionA
            && actionB == o.actionB && chanceA == o.chanceA && targetA == o.targetA && targetB == o.targetB && colour == o.colour;
    }
    bool operator!= (const ClipLaunch& o) const noexcept   { return ! (*this == o); }
};

/** A row of the session grid. */
struct Scene
{
    /** A permanent tag ("s-" and 16 hex digits): slots point at it, so they stay in their row
        when rows move, and Lathe Cloud merges by it. */
    String uid;
    /** May be empty: the grid shows the row number. */
    String name;
    /** Properties from the file that this Lathe doesn't know, written back as they were. */
    NamedValueSet extras;

    static String newUid()
    {
        return "s-" + String::toHexString (Random::getSystemRandom().nextInt64()).paddedLeft ('0', 16).getLastCharacters (16);
    }
    bool operator== (const Scene& o) const noexcept   { return uid == o.uid && name == o.name && extras == o.extras; }
};

/** A control on a controller tied to one exact setting in this song (docs/controllers.md, "Song
    mappings"), e.g. knob 3 always turns this song's bass synth cutoff. Saved in the song, apart
    from the controller's map; while the song is open it wins over the map's action for that control. */
struct SongMapping
{
    // The control: which controller, and the message it sends.
    String controller;      // the id of the map it was learned with ("apc-key-25-mk2")
    String port;            // ...and its MIDI port, so the same controller with another map still finds it
    String controllerName;  // for people ("APC Key 25 mk2")
    bool cc = true;         // a CC, else a note
    int channel = 1, number = 0;
    String kind = "knob";   // button, fader, knob or endless
    String label;           // what's printed on it, if the map said
    // The setting: a track's control, or a plug-in parameter.
    String track;           // the track's tag; "master" for the master
    String target;          // volume, pan, mute, solo, arm, send or param; on a ring, loop_ring, loop_undo... (control::actionName)
    String bus;             // send: the return's tag
    String plugin;          // param: the plug-in's tag
    String param;           // param: the parameter's id (Edit::parameterId)
    String paramName;       // param: its name, for people
    /** Properties from the file that this Lathe doesn't know, written back as they were. */
    NamedValueSet extras;

    static const StringArray& targets();   // volume, pan, mute, solo, arm, send, param, loop_ring...
    bool isLoopTarget() const     { return target.startsWith ("loop_"); }
    bool isLoopKnob() const       { return target == "loop_filter" || target == "loop_echo" || target == "loop_space" || target == "loop_fade"; }
    bool isButtonTarget() const   { return target == "mute" || target == "solo" || target == "arm" || (isLoopTarget() && ! isLoopKnob()); }
    /** The same physical control (controller and message)? */
    bool sameControl (const SongMapping& o) const noexcept
    {
        return (controller == o.controller || (port.isNotEmpty() && port == o.port)) && cc == o.cc && channel == o.channel && number == o.number;
    }
    bool operator== (const SongMapping& o) const noexcept
    {
        return controller == o.controller && port == o.port && controllerName == o.controllerName && cc == o.cc && channel == o.channel
            && number == o.number && kind == o.kind && label == o.label && track == o.track && target == o.target && bus == o.bus
            && plugin == o.plugin && param == o.param && paramName == o.paramName && extras == o.extras;
    }
    var toVar() const;
    /** False (with why) for one that isn't a song mapping. */
    static bool fromVar (const var&, SongMapping& out, String& why);
};

namespace session
{
    /** "song", "none", "1/16", "1/8", "1/4", "1/2", "1 bar", "2 bars", "4 bars", "8 bars". */
    String quantizeName (LaunchQuantize);
    /** The other way (also "1", "bar", "2", "off"...); nothing if it isn't one. */
    std::optional<LaunchQuantize> parseQuantize (const String&);
    /** The quantize's length in beats (0: none). `song` isn't a length: give the song's setting. */
    double quantizeBeats (LaunchQuantize, double beatsPerBar);
    /** "none", "stop", "again", "next", "previous", "first", "last", "clip". */
    String actionName (FollowAction);
    std::optional<FollowAction> parseAction (const String&);
    /** A plain sentence for a clip's launch settings: "After 4 bars, play the next clip (75%) or
        play this one again (25%)." `lengthBeats`: the clip's own length. */
    String describeFollow (const ClipLaunch&, double lengthBeats, double beatsPerBar);
}

struct Clip
{
    int id = 0;
    ClipKind kind = ClipKind::audio;
    String name;
    double start = 0.0;    // beats
    double length = 4.0;   // beats

    // audio
    File file;
    int64 sourceOffset = 0;    // samples into the file at the clip's start
    float gainDb = 0.0f;

    // audio: tempo and pitch (docs/tempo-and-pitch.md). All of these are saved only when set, so
    // a clip without them is saved as before.
    /** The tempo the audio was played at (BPM), typed in or detected; 0 = not known. */
    double sourceBpm = 0.0;
    /** Follow the song's tempo: the audio is stretched, keeping its pitch, so its beats line up
        with the song's at any tempo. Needs sourceBpm. Off: it plays at its own speed, as always. */
    bool warp = false;
    /** Moves the pitch, keeping the tempo: semitones (-24..24) and cents (-100..100). */
    int pitchSemitones = 0;
    int pitchCents = 0;
    /** The key the audio was played in (before any shift), for Match Song Key. -1: not set. */
    int keyRoot = -1;
    Scale keyScale = Scale::minor;

    static constexpr double kMinSourceBpm = 20.0, kMaxSourceBpm = 400.0;
    static constexpr int kMaxPitchSemitones = 24;
    /** The longest and shortest a stretch can make the audio (output length / source length). */
    static constexpr double kMinStretch = 0.25, kMaxStretch = 4.0;

    bool isWarped() const noexcept        { return kind == ClipKind::audio && warp && sourceBpm > 0.0; }
    bool hasKey() const noexcept          { return keyRoot >= 0 && keyRoot < 12; }
    /** The pitch move in semitones, cents included. */
    double pitchShift() const noexcept    { return pitchSemitones + pitchCents / 100.0; }
    /** How much longer the audio plays than it was recorded (song tempo given): 1 unless it's
        warped, else its tempo over the song's, kept within kMinStretch..kMaxStretch. */
    double stretchRatio (double songTempo) const noexcept
    {
        return isWarped() && songTempo > 0.0 ? std::clamp (sourceBpm / songTempo, kMinStretch, kMaxStretch) : 1.0;
    }
    /** How its file goes by against the song's beats (Edit::clipMap): `song` is the song's tempo,
        at the file's rate. At its own speed that's the song's; following it, the clip's own tempo,
        except where the stretch's limits stop it following. */
    TempoMap fileMap (const TempoMap& song) const;
    /** Does the engine play it through the time-stretcher (a tempo or pitch change)? */
    bool needsStretch (double songTempo) const noexcept
    {
        return kind == ClipKind::audio && (std::abs (stretchRatio (songTempo) - 1.0) > 1.0e-9 || pitchSemitones != 0 || pitchCents != 0);
    }
    /** Has any of the tempo, pitch and key settings (what older Lathes don't know). */
    bool hasTempoPitch() const noexcept
    {
        return kind == ClipKind::audio && (sourceBpm > 0.0 || warp || pitchSemitones != 0 || pitchCents != 0 || hasKey());
    }

    // midi
    std::vector<Note> notes;
    std::vector<MidiEvent> events;
    /** Drum Sequencer lanes with a length of their own (pitch -> beats): the lane's notes in its
        first `beats` repeat through the clip (DrumGrid::applyLoop), so a 3-step hat runs against
        a 16-step kick. The notes are all there as usual; this is what the sequencer keeps in step
        when the lane is edited. */
    std::map<int, double> laneLoops;

    /** Launch view: how it launches (ClipLaunch). Arrangement clips keep it but don't use it. */
    ClipLaunch launch;

    /** The looper (Model/Loops.h): a clip with layers is a loop. They play instead of `file`, which
        is the first layer's (so an older Lathe plays that); sourceOffset counts from the loop's
        start in it, and `length` is once round as it's played (twice loop.length at half speed). */
    std::vector<LoopLayer> layers;
    LoopInfo loop;
    bool isLoop() const noexcept       { return kind == ClipKind::audio && ! layers.empty(); }
    /** Where the loop's start is in the first layer's file. */
    int64 loopOrigin() const noexcept  { return layers.empty() ? 0 : layers.front().offset - layers.front().start; }

    /** Audio at its own speed keeps its seconds, not its beats, when it lands somewhere the tempo
        is different. A copy that has left the timeline (the clipboard, a drag) carries them here;
        0: go by the beats. Never saved. See Edit::liftClip and placeClip. */
    double seconds = 0.0;

    /** Audio that plays as recorded, whatever the song's tempo. */
    bool isOwnSpeed() const noexcept   { return kind == ClipKind::audio && ! isWarped(); }

    double end() const noexcept { return start + length; }
};

enum class TrackKind { audio, midi, bus, master };

enum class Monitor { automatic = 0, in = 1, off = 2 };

/** Which editor a MIDI track's clips open in. automatic: the Drum Sequencer when the track's
    instrument is a Drum Sampler, else the piano roll (every song from before the choice). */
enum class NoteView { automatic = 0, pianoRoll = 1, drums = 2 };

struct Send
{
    int busId = 0;
    std::atomic<float> levelDb { kSilenceDb };
    std::atomic<bool> preFader { false };
    /** Its automation lane is overridden: the knob was moved, so levelDb plays until
        re-enabled (Edit::reenableAutomation). Not saved, not undone. */
    std::atomic<bool> overridden { false };
    /** What the lane played last block (dB), for the knob to follow. */
    std::atomic<float> playedDb { kSilenceDb };
};

struct OutputRoute
{
    enum class Kind { master, bus, hardware };
    Kind kind = Kind::master;
    int busId = -1;        // when kind == bus
    int channel = 0;       // first hardware output channel (0-based) when kind == hardware
    bool stereo = true;
};

struct AudioInput
{
    int channel = -1;      // first device input channel, 0-based; -1 = none
    bool stereo = false;
    int track = -1;        // or another track's id. Audio tracks: take what it plays (after its
                           // plug-ins and EQ, before its fader), always stereo. MIDI tracks: take
                           // the notes it plays or its plug-ins generate. Wins over the device input.
    bool isTrack() const noexcept   { return track >= 0; }
};

struct PluginSlot
{
    /** A permanent tag ("p-" and 16 hex digits), unique on its track: automation lanes find their
        plug-in by it, so they stay on it when the chain is reordered, and Cloud merges by it.
        Slots from before tags get one when they're loaded. */
    String uid = newUid();
    static String newUid()
    {
        return "p-" + String::toHexString (Random::getSystemRandom().nextInt64()).paddedLeft ('0', 16).getLastCharacters (16);
    }
    PluginDescription description;
    std::unique_ptr<AudioPluginInstance> instance;   // null when the plug-in is missing
    std::atomic<bool> bypassed { false };
    MemoryBlock savedState;   // kept for a missing plug-in so saving doesn't lose it
    bool separate = false;    // runs in its own process (LatheHost): its crash can't take Lathe down
    double preparedRate = 0.0;
    int preparedBlock = 0;
    std::unique_ptr<Component> window;   // editor window; destroyed before the instance
    /** Parameter lanes overridden by turning the knob (by parameter id): the knob's own value
        plays until re-enabled. The audio thread reads the flags; the map changes only on the
        message thread. Not saved, not undone. */
    std::map<String, std::shared_ptr<std::atomic<bool>>> paramOverrides;
    /** The flag for a parameter (made the first time). Message thread. */
    std::shared_ptr<std::atomic<bool>> overrideFlag (const String& paramId)
    {
        auto& f = paramOverrides[paramId];
        if (f == nullptr)
            f = std::make_shared<std::atomic<bool>> (false);
        return f;
    }

    ~PluginSlot()   { window.reset(); instance.reset(); }

    String getName() const          { return description.name.isNotEmpty() ? description.name : String ("Plug-in"); }
    bool isMissing() const noexcept { return instance == nullptr; }
    bool isInstrument() const       { return description.isInstrument; }
};

/** A set of audio/MIDI tracks controlled together: the group's mute and solo apply
    to every member (on top of their own), and arm arms or disarms them all. */
struct TrackGroup
{
    int id = 0;
    String name;
    Colour colour;
    std::atomic<bool> mute { false }, solo { false };
    bool collapsed = false;   // arrangement view hides the member rows
    int busId = -1;           // the group's bus (a return the members play through), if it has one
};

/** One track's (or return's) level in a cue mix. */
struct CueLevel
{
    std::atomic<float> levelDb { 0.0f };
    std::atomic<float> pan { 0.0f };
    std::atomic<bool> mute { false };

    // Audio-thread smoothing state.
    float rtGainL = 0.0f, rtGainR = 0.0f;
    bool rtGainValid = false;
};

/** A monitor mix ("cue mix") on its own pair of hardware outputs, e.g. in-ear
    monitors. Every track and return has its own level, pan and mute in it,
    independent of the main mix. It hears the channels after their plug-ins and
    EQ and before their main faders, so main fader, pan, mute and solo don't
    affect it. Returns come in after their plug-ins, fed by the main sends. */
struct CueMix
{
    int id = 0;
    String name;
    Colour colour;
    std::atomic<int> channel { 2 };         // first of the stereo output pair, 0-based
    std::atomic<float> volumeDb { 0.0f };
    std::atomic<bool> mute { false };
    std::atomic<float> clickDb { 0.0f };    // metronome level in this mix (when the metronome is on)
    std::map<int, std::shared_ptr<CueLevel>> levels;   // by track / return id

    std::atomic<float> meterL { 0.0f }, meterR { 0.0f };
    float rtGain = 0.0f;
    bool rtGainValid = false;
};

/** Whether a MIDI message with this status byte reaches a track listening to one channel of its
    MIDI input (Track::midiInputChannel: 0 = all). Channel messages pass only on that channel;
    system messages (clock, start/stop, song position) always pass. */
inline bool midiInputChannelPasses (uint8 status, int channel) noexcept
{
    return channel <= 0 || status < 0x80 || status >= 0xf0 || (status & 0x0f) == channel - 1;
}

struct Track
{
    int id = 0;
    /** A permanent tag, made when the track is made and never changed or reused. Notes point at
        it: the number (id) can be renumbered when two people add tracks at once, or reused after
        a track is deleted. Tracks from before tags read as "id-<number>". */
    String uid;
    TrackKind kind = TrackKind::audio;
    String name;
    Colour colour;

    std::atomic<float> volumeDb { 0.0f };
    std::atomic<float> pan { 0.0f };          // -1 .. 1
    std::atomic<bool> mute { false }, solo { false }, arm { false };
    std::atomic<int> monitor { (int) Monitor::automatic };

    /** Automation lanes (Model/Automation.h): at most one per target. Change them through the
        Edit helpers below or edit them and call Edit::automationChanged(). */
    std::vector<AutoLane> automation;
    bool showAutomation = false;   // the arrangement shows the lanes under the track
    /** Overridden lanes: the control was moved while its lane was playing, so the control's
        own value plays until re-enabled. Not saved, not undone. (Sends keep theirs on Send.) */
    std::atomic<bool> volumeOverridden { false }, panOverridden { false }, muteOverridden { false };
    /** What the lanes played in the last block, for the controls to follow (audio thread writes). */
    std::atomic<float> playedVolumeDb { 0.0f }, playedPan { 0.0f };
    std::atomic<bool> playedMute { false };
    /** Properties from the file that this Lathe doesn't know (a newer Lathe's), written back as
        they were. */
    NamedValueSet extras;

    /** A ring in the looper: its launch clips are loops (Model/Loops.h). Audio tracks only. */
    bool looper = false;
    LoopSetup loopSetup;

    AudioInput input;
    String midiInput { "All" };   // "All", "None" or a device name
    /** Which channel of the MIDI input device reaches the track: 0 = all channels (the default,
        and every song from before the choice), else 1..16. Channel messages (notes, CC, pitch
        bend, aftertouch, program change) on other channels are dropped; system messages pass. */
    int midiInputChannel = 0;
    String midiOutput;            // hardware MIDI output device name; empty = none
    int midiChannel = 1;          // 1..16, used for clip playback and hardware out
    int groupId = -1;             // TrackGroup id, or -1

    OutputRoute output;
    std::vector<std::shared_ptr<Send>> sends;
    std::vector<std::shared_ptr<PluginSlot>> plugins;
    std::vector<Clip> clips;
    /** Launch view: the track's launch clips, by scene tag (Scene::uid); a missing entry is an
        empty slot. Separate from `clips`; a slot clip's `start` is unused (always 0). Audio and
        MIDI tracks only. */
    std::map<String, Clip> slots;
    ChannelEq eq;                 // among the plug-ins (eqPosition), before the fader
    /** Where the channel EQ sits: after this many plug-ins. -1, the default (and every song from
        before the EQ could move): after all of them, and it stays last when plug-ins are added at
        the end. Change it with moveInChain; insertPluginAt and removePluginSlot keep it in place. */
    int eqPosition = -1;
    /** The track's own key changes, in order of beat; empty (the usual): it follows the song's
        key lane. Until its first key change, the song's key applies (Edit::keysFor). */
    std::vector<KeyChange> keys;

    // Peak meters: the audio thread raises them, the UI reads and clears them.
    std::atomic<float> meterL { 0.0f }, meterR { 0.0f };

    // Audio-thread-only fader smoothing state.
    float rtGainL = 0.0f, rtGainR = 0.0f;
    bool rtGainValid = false;
    // ...and while automation plays: the manual parts, ramped block to block.
    float rtManualGain = 0.0f, rtManualPan = 0.0f, rtSilence = 1.0f;
    bool rtAutoActive = false;
    EqProcessor rtEq;

    // While the engine measures (Engine::beginMeasurement): time spent on this track, in µs.
    std::atomic<double> measuredUs { 0.0 };

    bool isAudio() const noexcept   { return kind == TrackKind::audio; }
    /** The EQ's place in the chain, 0 (before every plug-in) to plugins.size() (after them all).
        On a MIDI track it's never before the instrument: there's no sound there yet. */
    int eqIndex() const;
    /** The earliest place the EQ may go: just after the instrument on a MIDI track, else 0. */
    int eqEarliest() const;

    bool isMidi() const noexcept    { return kind == TrackKind::midi; }
    bool isBus() const noexcept     { return kind == TrackKind::bus; }
    bool isMaster() const noexcept  { return kind == TrackKind::master; }
    bool holdsClips() const noexcept { return isAudio() || isMidi(); }

    std::shared_ptr<Send> getSend (int busId, bool create);
    Clip* findClip (int clipId);
    /** The same, but a launch clip (in `slots`) counts too: for the note editors and the Tempo
        and Pitch panel, which edit either kind. Clip ids are never shared between the two. */
    Clip* findAnyClip (int clipId);
    /** Is this one of the track's launch clips? */
    bool isSlotClip (int clipId) const;
    int indexOfClip (int clipId) const;

    /** Which editor the track's MIDI clips open in (the choice, else what suits the instrument).
        Saved with the song; like the lanes shown, it's a view, so not an undo step. */
    NoteView noteView = NoteView::automatic;
    NoteView effectiveNoteView() const;
    /** The track's Drum Sampler (its first instrument, when that's one), or null. */
    PluginSlot* drumSamplerSlot() const;

    /** Drum Sequencer lanes muted or soloed while editing (by pitch): notes of a muted pitch, or
        of any pitch but the soloed ones, don't play. Not saved, not undone; the editor clears them
        when it closes. Message thread (the engine reads them when it rebuilds). */
    std::set<int> mutedPitches, soloPitches;
    bool pitchPlays (int pitch) const
    {
        return (soloPitches.empty() || soloPitches.count (pitch) > 0) && mutedPitches.count (pitch) == 0;
    }
};

/** Is this slot Lathe's Drum Sampler? */
inline bool isDrumSamplerSlot (const PluginSlot& s)   { return s.description.fileOrIdentifier == "lathe:drumsampler"; }

struct EditSnapshot;

/** What changed between two tempo lanes, for the undo list and Lathe Cloud: "Tempo 120 to 128 at
    bar 33", or "Tempo changes" for several at once. */
String describeTempoStep (const AutoLane& before, const AutoLane& after, double beatsPerBar);

//==============================================================================
class Edit : public ChangeBroadcaster,
             private Timer
{
public:
    Edit();

    /** Back to an empty, unsaved project (one Edit object lives for the whole session). */
    void reset();

    // --- song settings
    /** The song's single tempo: what plays while there's no tempo lane, or it's off. */
    double tempo = 120.0;
    /** The tempo lane (docs/automation.md): the song's tempo over time, in BPM. There's one, for
        the whole song. Points only, no LFO regions. Change it inside retime(). */
    AutoLane tempoLane = emptyTempoLane();
    static AutoLane emptyTempoLane()
    {
        AutoLane l;
        l.target = AutoTarget::tempo();
        return l;
    }
    int timeSigNum = 4, timeSigDen = 4;
    bool loopEnabled = false;
    double loopStart = 0.0, loopEnd = 16.0;   // beats
    double insertMarker = 0.0;                // where Play starts from, beats
    double sampleRate = 48000.0;              // rate the project's audio was recorded at
    /** The key lane, in order of beat (see Keys.h). Change it with setKey / removeKey /
        replaceKeys, which keep it in order and make it an undo step. */
    std::vector<KeyChange> keys;

    std::vector<std::shared_ptr<Track>> tracks;   // audio + MIDI, in display order
    std::vector<std::shared_ptr<Track>> buses;    // return tracks
    std::shared_ptr<Track> master;
    std::vector<std::shared_ptr<TrackGroup>> groups;
    std::vector<std::shared_ptr<CueMix>> cues;      // monitor mixes
    std::atomic<bool> clickInMain { true };         // metronome in the main outputs

    // --- the Launch view (docs/launch.md)
    /** The rows of the session grid, in order. Empty in a song that has never used the session
        (ensureScenes makes the first 8), so such a song saves as it always did. */
    std::vector<Scene> scenes;
    /** When launches land, unless a clip has its own setting (never `song`). Default: 1 bar. */
    LaunchQuantize launchQuantize = LaunchQuantize::bar;
    /** The looper, for the whole song: where loops start (1/4 is one beat; none: at once), and
        whether a loop goes straight on to adding a layer when it closes. */
    LaunchQuantize loopsStartOn = LaunchQuantize::bar;
    bool loopsThenAdd = false;
    /** Turns an audio track into a ring (or back: its loops stay as launch clips). A new ring's own
        monitoring goes off, as its input is heard where it comes from, and the song gets its first
        scenes if it has none. False for other kinds of track. Call changed() after. */
    bool setLooper (Track&, bool);
    /** The Loop view's rings: the tracks with their looper on, in track order, up to loopview::kMaxRings. */
    std::vector<std::shared_ptr<Track>> rings() const;
    /** The track the rings take their sound from (the Loop view's Input), or null when they take it from
        the interface. */
    std::shared_ptr<Track> loopSource() const;
    /** One more ring, after the last, taking its sound from the same place. Null when there are enough. */
    std::shared_ptr<Track> addRing (int sourceTrackId = -1);
    /** Sets the looper up: the track the loops record (that one, or a new one called Input on an input of the
        interface) and `count` rings listening to it. Rings that are there already are kept. Returns the Input. */
    std::shared_ptr<Track> setUpLooper (int count, int sourceTrackId, int channel, bool stereo);
    /** The loop's layers and settings, with the clip's file, offset, length and tempo following
        from them. Call after changing either. */
    void updateLoopClip (Clip&) const;
    /** Plays a loop at half speed or backwards, or not. */
    void setLoopSpeed (Clip&, bool half, bool reverse) const;
    static constexpr int kDefaultScenes = 8, kMaxScenes = 256;

    // --- song mappings (docs/controllers.md): controls tied to one exact setting in this song
    std::vector<SongMapping> songMappings;
    /** Adds one, replacing a mapping of the same control. Call changed() after (an undo step). */
    void setSongMapping (const SongMapping&);
    /** Removes the mapping of a control. Returns whether there was one. Call changed() after. */
    bool clearSongMapping (const SongMapping& sameControlAs);
    /** "Knob 3 on APC Key 25 mk2", "CC 21, channel 1 on nanoKONTROL2". */
    static String describeControl (const SongMapping&);
    /** ""Bass" volume", ""Bass" Poly Synth: Cutoff", or "(a deleted track) volume". */
    String describeTarget (const SongMapping&) const;
    /** The track a mapping's setting is on (null if it's gone). */
    std::shared_ptr<Track> mappingTrack (const SongMapping&) const;
    /** Makes the 8 empty scenes a new song starts with, if there are none yet. No undo step. */
    void ensureScenes();
    /** A scene's row (0-based), or -1. */
    int sceneIndex (const String& uid) const;
    /** The clip in a slot (track, row), or null for an empty slot or a row that isn't there. */
    Clip* slotClip (Track&, int row);
    const Clip* slotClip (const Track&, int row) const;
    /** Puts a clip in a slot (a copy, with a new id, start 0), replacing what was there. False
        for a return or the master, a row that isn't there, or a clip of the wrong kind. Call
        changed() after. */
    bool setSlotClip (Track&, int row, Clip);
    /** Empties a slot. Returns whether there was a clip. Call changed() after. */
    bool clearSlot (Track&, int row);
    /** Adds an empty scene at row `at` (-1: the end). Returns its row, or -1 at kMaxScenes. */
    int addScene (int at = -1, const String& name = {});
    /** Removes a scene and every clip in its row. */
    bool removeScene (int row);
    /** Moves a scene (with its clips: they go by its tag) to row `to`. */
    bool moveScene (int row, int to);
    /** A copy of a scene and its clips, just below it. Returns the new row, or -1. */
    int duplicateScene (int row);
    /** "Chorus", or "Scene 3" for a scene with no name. */
    String sceneName (int row) const;
    /** Does any track have a launch clip? */
    bool hasSessionClips() const;
    /** Is there anything of the session to save (clips, named or added scenes, the quantize)? */
    bool hasSession() const;
    /** Copies an arrangement clip into a slot (keeping its launch settings). Returns the slot
        clip's id, or -1. Call changed() after. */
    int copyClipToSlot (Track&, int clipId, int row);
    /** Copies a slot's clip onto the arrangement at `beat`, clearing what's under it there.
        Returns the new clip's id, or -1. Call changed() after. */
    int copySlotToArrangement (Track&, int row, double beat);

    /** Clips being moved, copied or pasted between slots, or between the two views: each with how
        many tracks and rows it is from the block's top left. The clip's start is its beat in the
        block, for pasting on the arrangement (a slot ignores it). */
    struct SessionItem
    {
        Clip clip;
        int trackOffset = 0, rowOffset = 0;
        TrackKind kind = TrackKind::audio;
    };
    struct SlotRef
    {
        int trackId = -1, row = -1;
        bool operator< (const SlotRef& o) const noexcept    { return std::tie (trackId, row) < std::tie (o.trackId, o.row); }
        bool operator== (const SlotRef& o) const noexcept   { return trackId == o.trackId && row == o.row; }
    };
    /** Copies of the clips in these slots (empty ones left out). topTrack and topRow: where the
        block's top left is (an index into tracks, a row). In time, a track's clips follow each other. */
    std::vector<SessionItem> slotItems (const std::set<SlotRef>&, int& topTrack, int& topRow) const;
    /** Arrangement clips as a block for the session: a track's clips go down its rows, in time order. */
    std::vector<SessionItem> arrangementItems (const std::set<std::pair<int, int>>& trackAndClipIds, int& topTrack) const;
    /** Would every clip land on a track of its own kind, in a row there can be? */
    bool fitsInSlots (const std::vector<SessionItem>&, int topTrack, int topRow) const;
    /** Puts copies in slots, replacing what's there and adding scenes below if it runs past the
        last one. All of them or (when they don't fit) none. Returns the slots filled. Call
        changed() after. */
    std::set<SlotRef> placeInSlots (const std::vector<SessionItem>&, int topTrack, int topRow);
    /** Moves the clips in these slots by whole tracks and rows; they keep their ids, so an open
        editor stays on its clip. Returns where they went (empty: they don't fit). */
    std::set<SlotRef> moveSlots (const std::set<SlotRef>&, int tracksBy, int rowsBy);
    /** Copies the clips into the first free rows under them. Returns the copies' slots. */
    std::set<SlotRef> duplicateSlots (const std::set<SlotRef>&);
    /** Puts copies on the arrangement from `beat`: a track's clips one after another in row order.
        Clears what they land on. Returns (track id, clip id) of each; empty when they don't fit. */
    std::set<std::pair<int, int>> placeOnArrangement (const std::vector<SessionItem>&, int topTrack, double beat);
    /** An empty one-bar MIDI clip in a slot, named after the track. Its id, or -1. */
    int newSlotClip (Track&, int row);

    /** A stretch of what one track did in the Launch view while Record was on, on the song's
        timeline in samples (the engine logs these; writeLaunchRecording puts them on the
        arrangement). */
    struct LaunchSpan
    {
        int trackId = -1;
        int64 from = 0, to = 0;
        /** The launch clip that played (its scene's tag), or empty: none. */
        String sceneUid;
        /** Where that clip's first pass began (its launch), so `from` can be part way in. */
        int64 launchedAt = 0;
        double launchedBeat = 0.0;   // the same as a beat, when the song's tempo changes
        /** The track's arrangement was silent (a launch clip played, or it was stopped and kept off
            its arrangement until Back to Arrangement). */
        bool overriding = false;
    };
    /** Writes a recorded performance onto the arrangement (docs/launch.md, "Recording what you
        launch"): on each track, where its arrangement was silent is cleared, and what its launch
        clips played goes there as clips. A MIDI clip's passes become one clip with the notes
        written out; audio gets a clip per pass, sharing the file. Plays back sample for sample as
        it played live (audio apart from the short fades where a clip starts and stops). Returns
        the tracks that changed; call changed() after. */
    std::vector<int> writeLaunchRecording (const std::vector<LaunchSpan>&, const TempoMap&);
    void writeLaunchRun (std::vector<Clip>& made, const Clip&, const TempoMap&, int64 from, int64 to, int64 launchedAt, double launchedBeat) const;

    // --- where the project lives
    File projectFile;   // empty until saved
    File workDir;       // holds Audio/ and Exports/
    File getAudioDir() const    { return workDir.getChildFile ("Audio"); }
    /** Where unsaved changes to `project` are autosaved every minute ("Song.lathe-autosave").
        Saving deletes it, and so does choosing not to keep the changes; one left behind means
        Lathe closed without either, and opening the project offers to recover it. */
    static File autosaveFileFor (const File& project)   { return project.getSiblingFile (project.getFileName() + "-autosave"); }
    /** This song's autosave. One that was never saved has it in its folder in Documents/Lathe/Unsaved
        (File() until it has one), and starting Lathe offers to recover it. */
    File autosaveFile() const   { return isAway() ? safetyCopyFor (projectFile) : projectFile != File() ? autosaveFileFor (projectFile) : workDir != File() ? untitledAutosaveIn (workDir) : File(); }
    /** The song has a file, but the folder it's in is gone: its disk was unplugged, or the folder was
        moved. It keeps its name, and its changes are autosaved on this computer until it's back. */
    bool isAway() const   { return projectFile != File() && ! projectFile.getParentDirectory().isDirectory(); }
    /** Where: a file in Documents/Lathe/Unsaved that says which song it's of (kSafetyCopyOf, its path). */
    static File safetyCopyFor (const File& project);
    static constexpr const char* kSafetyCopyOf = "safetyCopyOf";
    static File untitledAutosaveIn (const File& folder)   { return folder.getChildFile ("Untitled.lathe-autosave"); }
    /** The note of the takes being recorded into `project` ("Song.lathe-takes", Engine/TakeNote.h). */
    static File takesFileFor (const File& project)   { return project.getSiblingFile (project.getFileName() + "-takes"); }
    static File untitledTakesIn (const File& folder)   { return folder.getChildFile ("Untitled.lathe-takes"); }
    File takesFile() const      { return projectFile != File() ? takesFileFor (projectFile) : untitledTakesIn (workDir); }
    /** The song's changes are saved, or not wanted: its autosave goes, and an unsaved song's
        folder if there's nothing else in it. */
    void removeAutosave() const;
    File getExportsDir() const  { return workDir.getChildFile ("Exports"); }
    String getName() const      { return projectFile != File() ? projectFile.getFileNameWithoutExtension() : String ("Untitled"); }
    void ensureWorkDir();

    /** How many inputs the interface has, so a new track gets one that's there. The engine's own
        count (Engine::setEdit); none, or 0: not known. */
    std::shared_ptr<const std::atomic<int>> interfaceInputs;

    // --- structure
    std::shared_ptr<Track> addTrack (TrackKind kind, const String& name = {});
    /** Makes a plug-in slot from its saved description and state; `separate`: it runs in its own
        process (PluginSlot::separate). */
    using PluginFactory = std::function<std::shared_ptr<PluginSlot> (const PluginDescription&, const MemoryBlock& state, bool separate)>;
    /** A new track of the same kind just under `above`, in its group and playing to the same
        place. */
    std::shared_ptr<Track> addTrackBelow (const Track& above, const String& name);
    void removeTrack (int trackId);
    void moveTrack (int trackId, int newIndex);
    /** A copy of an audio or MIDI track, just below it: its plug-ins with their settings, clips,
        sends, EQ, automation and routing. The copy is named "<name> Copy" (or "Copy 2"...), isn't
        armed, and has its own id and tag (comments stay on the original). makePlugin makes its
        plug-ins as loading a song does. Null for a return or the master, or an unknown id. */
    std::shared_ptr<Track> duplicateTrack (int trackId, const PluginFactory& makePlugin);

    // --- loops into songs (Model/LoopSong.cpp). Call changed() after each.
    /** Keeps the clips playing in these slots as a scene: copies go into the first empty row below them (or
        a new one). The loops being played stay where they are. Returns the row, or -1 (nothing, or no room). */
    int keepAsScene (const std::vector<SlotRef>& playing, const String& name = {});
    /** The same over a scene that's there already, which keeps its name. False if nothing plays, or it's the
        scene that's playing. */
    bool keepOverScene (int row, const std::vector<SlotRef>& playing);
    /** Why a loop's layers can't each have a ring (one layer, not enough room); empty if they can. */
    String whyNotSplit (const Track&, int row) const;
    /** Gives each of a loop's layers after the first a ring of its own, after the other rings: a copy of the
        track, with the layer as loud as it was. Returns the new rings. */
    std::vector<std::shared_ptr<Track>> splitLayers (const std::shared_ptr<Track>&, int row, const PluginFactory&);
    /** Puts a recording of several rings (Engine::startFold) in one of them as its loop, and empties the
        others' slots. Its Loop Effects come off the ring: they're in the recording. So are its other
        plug-ins, EQ, fader and pan, which `flatten` turns off; that's heard at once, so the engine does it
        at the moment the loop changes. */
    void placeFold (Track& into, int row, const File&, int64 offset, int64 length, int fade, double beats, int beatsInBar, double bpm,
                    const std::vector<SlotRef>& from);
    /** Plug-ins bypassed, EQ off, fader at 0 dB and pan in the middle. */
    static void flatten (Track&);
    /** A clip as a ring's loop: a loop is copied; other audio loops over the whole beats it covers. Nothing
        (and why) if it can't be. */
    std::optional<Clip> loopFrom (const Clip&, bool onArrangement, int64 fileLength, double fileRate, String& why) const;

    // --- groups
    std::shared_ptr<TrackGroup> findGroup (int groupId) const;
    std::vector<std::shared_ptr<Track>> groupMembers (int groupId) const;
    /** Groups the given audio/MIDI tracks (taking them out of any other group). */
    std::shared_ptr<TrackGroup> createGroup (const std::vector<int>& trackIds, const String& name = {});
    void setTrackGroup (int trackId, int groupId);   // -1 removes it from its group
    void ungroup (int groupId);                      // keeps the tracks (and any group bus, as a plain return)

    /** Gives a group its own bus: a return named "<group> Bus" that every member plays
        through, so plug-ins, EQ and a fader on it apply to the whole group. Tracks that
        join the group later go through it too. Returns the bus (the existing one if any). */
    std::shared_ptr<Track> makeGroupBus (int groupId);
    /** Removes the group's bus; its members go straight to the master again. */
    void removeGroupBus (int groupId);
    std::shared_ptr<Track> findGroupBus (int groupId) const;
    /** Renames a group, and its bus if the bus still has the group's name. */
    void renameGroup (int groupId, const String& name);
    /** Arms every member, or disarms them all if they're all armed already. */
    void toggleGroupArm (int groupId);
    bool isGroupArmed (int groupId) const;
    /** Effective states, combining a track's own with its group's. */
    bool isEffectivelyMuted (const Track&) const;
    bool isEffectivelySoloed (const Track&) const;
    std::shared_ptr<Track> findTrack (int trackId) const;
    std::shared_ptr<Track> findTrackByUid (const String& uid) const;
    /** The track a note is on, or null if it isn't in this copy of the song. Notes with a tag go
        by the tag; older ones by number, but only onto a track from before tags (a newer track
        with the same number isn't the one they were left on). */
    std::shared_ptr<Track> trackForNote (const SongNote&) const;
    /** A new tag: "t-" and 16 random hex digits. */
    static String newTrackUid();

    // --- cue (monitor) mixes
    /** New cue mix starting as a copy of the main mix's levels and pans. */
    std::shared_ptr<CueMix> addCue (const String& name, int firstOutputChannel);
    void removeCue (int cueId);
    std::shared_ptr<CueMix> findCue (int cueId) const;
    /** A track's (or return's) level in a cue mix. Created on first use from the main fader and pan. */
    std::shared_ptr<CueLevel> cueLevel (CueMix&, const Track&);
    /** Sets every level in the cue back to the main mix's fader, pan and mute. */
    void copyMainMixToCue (CueMix&);
    int newId()     { return ++lastId; }

    // --- time
    double beatsPerBar() const noexcept        { return timeSigNum * 4.0 / timeSigDen; }
    /** Where the song's beats fall, at a sample rate: along the tempo lane, or at `tempo`. */
    TempoMap tempoMap (double sr) const        { return automation::tempoMap (tempoLane, tempo, sr); }
    TempoMap tempoMap() const                  { return tempoMap (sampleRate); }
    /** Is the tempo lane playing (on, with points)? */
    bool hasTempoLane() const noexcept         { return tempoLane.isActive(); }
    /** The tempo at a beat. */
    double tempoAt (double beat) const         { return hasTempoLane() ? tempoMap().bpmAt (beat) : tempo; }
    /** The tempo over part of the song, in words: "120", or its lowest and highest, "100 to 128"
        (to < 0: to the song's end and on). */
    String tempoText (double from = 0.0, double to = -1.0) const;
    double getEndBeat() const;   // end of the last clip
    /** Keeps audio clips the same length in seconds, except clips that follow the song's tempo
        (Clip::warp), which keep their length in beats and are stretched instead. */
    void setTempo (double newTempo);
    /** Sets the tempo of the part of the song a beat is in, which is what typing in the tempo box
        does: the lane's point that part starts from (the first one, before it). With no lane
        playing, the song's one tempo. */
    void setTempoAt (double beat, double newTempo);
    /** The part of the song setTempoAt changes: from a beat to a beat (to < 0: the song's end). */
    struct TempoSection { double from = 0.0, to = -1.0; int point = -1; /* the lane's, or -1 */ };
    TempoSection tempoSectionAt (double beat) const;
    /** Every change to the tempo or its lane goes through here: `change` makes it, and then audio
        clips at their own speed get the lengths that keep them covering the same audio. Returns
        whether the tempo changed anywhere. Call changed() after. */
    bool retime (const std::function<void()>& change);
    /** Moves a clip to another beat. Audio at its own speed keeps its seconds, so its length in
        beats changes where the tempo does. */
    void moveClip (Clip&, double newStart) const;
    /** Notes how long an own-speed audio clip plays (Clip::seconds) before a copy leaves the
        arrangement, or a slot; placeClip puts it on the arrangement at a beat, that long. */
    void liftClip (Clip&) const;
    void liftSlotClip (Clip&) const;
    void placeClip (Clip&, double start) const;

    // --- audio clips: tempo and pitch (docs/tempo-and-pitch.md)
    /** An arrangement clip's file against the song's beats, at the file's rate sr:
        samplesBetween (a, b) is how much of the file plays from one beat to another. It goes by
        the song's tempo, or by the clip's own when it follows the song's (Clip::isWarped). */
    TempoMap clipMap (const Clip& c, double sr) const   { return c.fileMap (tempoMap (sr)); }
    /** The same for a launch clip, which can play anywhere: its length in beats counts at `tempo`,
        the song's single tempo, when it plays at its own speed. */
    double slotSamplesPerBeat (const Clip&, double sr) const;
    /** Is it one of the song's launch clips (by its id)? */
    bool isSlotClip (const Clip&) const;
    /** Sets an audio clip's own tempo and whether it follows the song's (sourceBpm 0: not known,
        and then it can't follow). Its length in beats changes so it plays the same audio. */
    void setClipTempo (Clip&, double sourceBpm, bool warp);
    /** The smallest move, in semitones (-6..+5, so A to F# is -3, not +9), from one key to another.
        A minor key and a major one go by the relative major (A minor to C major is 0), as DJs mix. */
    static int semitonesBetweenKeys (int fromRoot, Scale fromScale, int toRoot, Scale toScale);
    /** The pitch move (semitones) that puts a clip's key on the song's key where the clip starts
        (the track's own key, if it has one). Nothing when either key isn't known. */
    std::optional<int> semitonesToSongKey (const Track&, const Clip&) const;

    // --- the key lane (the song's), and a track's own keys
    /** The song's key at a beat, or null before the first key change. */
    const KeyChange* keyAt (double beat) const   { return keys::at (keys, beat); }
    /** The keys a track plays in: the song's until the track's first key change, then the
        track's own. Just the song's for a track with none (or a null track). */
    std::vector<KeyChange> keysFor (const Track*) const;
    /** Adds a key change, or replaces the one already at that beat: on the song's lane, or
        (track not null) on the track's own. */
    void setKey (const KeyChange&, Track* track = nullptr);
    /** Removes the key change at that beat, if there is one. Returns whether it did. */
    bool removeKey (double beat, Track* track = nullptr);
    /** Replaces the key changes from `from` up to (not including) `to` with `list`; to < 0
        means the end of the song. The key in effect at `to` carries on there afterwards. */
    void replaceKeys (std::vector<KeyChange> list, double from = 0.0, double to = -1.0, Track* track = nullptr);

    // --- automation (Model/Automation.h, docs/automation.md)
    /** The track's lane for a target, or null. */
    static AutoLane* findLane (Track&, const AutoTarget&);
    static const AutoLane* findLane (const Track&, const AutoTarget&);
    /** The lane, made if there isn't one: a new lane starts with a point at beat 0 holding the
        control's current value, so adding points doesn't change what plays before them. */
    AutoLane& laneFor (Track&, const AutoTarget&);
    /** Takes the lane away (the control keeps its own value). */
    void removeLane (Track&, const AutoTarget&);
    /** The control's own value (the fader, the knob), in the lane's units. */
    float controlValue (const Track&, const AutoTarget&) const;
    /** The send a send lane drives, or null (the return is gone, or the track doesn't send to it). */
    std::shared_ptr<Send> sendFor (const Track&, const AutoTarget&) const;
    /** "Volume", "Pan", "Mute", "Send to Reverb" (or "Send to a deleted return"), and for a
        plug-in's parameter "Poly Synth: Cutoff" (needs the track: "Removed plug-in: Cutoff" if
        it isn't on it). */
    String laneName (const AutoTarget&) const;
    String laneName (const Track&, const AutoTarget&) const;
    /** A value in the lane's units as the control shows it: "-6.0 dB", "25% L", and a plug-in
        parameter's own text ("2.5 kHz", "Saw"). */
    String formatLaneValue (const Track&, const AutoTarget&, float value) const;
    /** The plug-in a parameter lane drives, on its track, or null. */
    static std::shared_ptr<PluginSlot> pluginFor (const Track&, const AutoTarget&);
    /** The parameter a lane drives (the plug-in loaded and the parameter there), or null. */
    static AudioProcessorParameter* parameterFor (const Track&, const AutoTarget&);
    /** A parameter's id as lanes keep it: a device's parameter id, a VST3's ParamID. */
    static String parameterId (const AudioProcessorParameter&);
    /** The lane target for one of a plug-in's parameters (its name and steps filled in). */
    static AutoTarget parameterTarget (const PluginSlot&, const AudioProcessorParameter&);
    /** The parameters a lane can drive on a plug-in: automatable, not JUCE's MIDI CC ones. */
    static std::vector<AudioProcessorParameter*> automatableParameters (const PluginSlot&);
    /** A plug-in is being taken off a track for good: its lanes go with it (one undo step brings
        both back). Not for moving it along the chain. */
    void removePluginLanes (Track&, const PluginSlot&);
    /** Is the lane playing (on, has points) but overridden by a moved control? */
    bool isOverridden (const Track&, const AutoTarget&) const;
    /** The lane drives its control right now: active and not overridden. */
    bool isAutomated (const Track&, const AutoTarget&) const;
    /** A control was moved: if its lane is playing, it's overridden from now on. Call from the
        control's drag (message thread). Returns whether it overrode one. */
    bool overrideAutomation (Track&, const AutoTarget&);
    /** Puts lanes back in charge: one (target given), all of a track's (track given), or every
        lane in the song (neither). */
    void reenableAutomation (Track* track = nullptr, const AutoTarget* target = nullptr);
    struct OverriddenLane { std::shared_ptr<Track> track; AutoTarget target; };
    /** Every lane that's overridden right now. */
    std::vector<OverriddenLane> overriddenLanes() const;
    /** "Vocals volume, Bass pan" (or "3 lanes on 2 tracks"): for the export warning. */
    String describeOverridden() const;
    /** Does any track, return or the master have a lane with points? */
    bool hasAutomation() const;
    /** Has any automation lane an LFO region (the file then needs format 3)? */
    bool hasLfoRegions() const;
    /** Every track, return and the master, in that order. */
    std::vector<std::shared_ptr<Track>> allTracks() const;
    /** Every audio file the song uses, once per use: arrangement clips, launch clips and the
        samples plug-ins play (Model/PluginFiles.h). Save As copies these. */
    std::vector<File> audioFilesUsed() const;
    /** The song's audio moved (Save As copied it): full path before -> where it is now. Undo and
        redo steps follow it too, so going back doesn't point the song at its old files. */
    void relinkAudioFiles (const std::map<String, File>& moved);
    /** After editing lanes: an undo step (once it settles), and the engine plays the new lanes
        without a full rebuild. */
    void automationChanged()   { dirty = true; needsAutomationUpdate = true; sendChangeMessage(); scheduleUndoStep(); }
    bool needsAutomationUpdate = false;

    /** The newest project file format this Lathe reads. 2: automation. 3: LFO regions on
        automation lanes (0.26.0; written only by songs that have them, so older Lathes, which
        would play the lanes without them and drop them when they save, refuse those songs).
        4: a tempo lane (0.30.0; written only by songs that have one: older Lathes would play them
        at one tempo, with own-speed audio in the wrong place). */
    static constexpr int kFormatVersion = 4;
    static constexpr int kAutomationFormat = 2;
    static constexpr int kLfoFormat = 3;
    static constexpr int kTempoFormat = 4;
    /** The format of the file this song was opened from (kFormatVersion for a new one). A song
        from before automation stays format 1 until it gets some, so Lathe Cloud can tell a copy
        that never had lanes from one whose lanes were deleted. */
    int loadedFormat = kFormatVersion;
    /** What Lathe Cloud is told a song with automation needs ("requires"). */
    static constexpr const char* kAutomationAppVersion = "0.17.0";
    /** ...and one with plug-in parameter lanes. */
    static constexpr const char* kParamAutomationAppVersion = "0.17.1";
    /** ...and one with samples on a Drum Sampler's pads (older Lathes drop them when they save). */
    static constexpr const char* kSamplerAppVersion = "0.18.0";
    /** ...and one with notes that play by chance (older Lathes play them every time, and drop
        the chance when they save). */
    static constexpr const char* kChanceAppVersion = "0.19.0";
    /** ...and one with audio clips that have a tempo, pitch or key (older Lathes play them as
        recorded, and drop the settings when they save). */
    static constexpr const char* kTempoPitchAppVersion = "0.21.0";
    /** ...and one with a Keys Sampler (older Lathes don't have it, so they'd save it without its
        sample and play nothing). */
    static constexpr const char* kKeysSamplerAppVersion = "0.23.0";
    /** ...and one with a session (scenes or launch clips): older Lathes keep them (unknown
        properties are written back) but can't play them, and wouldn't share their audio. */
    static constexpr const char* kSessionAppVersion = "0.24.0";
    /** ...and one with LFO regions on automation lanes (older Lathes play the lanes without them
        and drop them when they save). */
    static constexpr const char* kLfoAppVersion = "0.26.0";
    /** ...and one with a tempo lane (older Lathes refuse it: format 4). */
    static constexpr const char* kTempoAppVersion = "0.30.0";
    /** ...and one with loops (older Lathes play only the first layer, and drop the others when
        they save). */
    static constexpr const char* kLooperAppVersion = "0.32.0";
    /** ...and one with Loop Effects, or loops whose older layers have sunk under newer ones (Fade). */
    static constexpr const char* kLoopEffectsAppVersion = "0.33.0";

    // --- clip editing helpers (all positions in beats)
    /** Whether no clip on the track is between from and to (one that only touches the edge is fine). */
    static bool isFree (const Track&, double from, double to);
    /** Removes everything on the track between from and to, trimming and splitting clips that overlap. */
    void clearRange (Track&, double from, double to, int exceptClipId = -1);
    /** Splits a clip in two. Returns the new right-hand clip's id, or -1. */
    int splitClip (Track&, int clipId, double atBeat);
    void trimClipStart (Clip&, double newStart);
    /** A copy of the part of a clip from `from` to `to` (song beats), with the same id; nothing
        if the clip isn't in there. */
    std::optional<Clip> clipPart (const Clip&, double from, double to);

    // --- range selection (Model/Range.cpp; docs/arranging.md, "Selecting a range")
    /** A stretch of time on some tracks: the clips in it, whole or in part, and the tracks'
        automation over it (points and LFO regions). What's cut, copied, deleted or bounced. */
    struct TimeRange
    {
        double from = 0.0, to = 0.0;   // beats
        std::set<int> trackIds;        // audio and MIDI tracks
        bool isEmpty() const noexcept   { return to <= from + 1.0e-9 || trackIds.empty(); }
        double length() const noexcept  { return to - from; }
        bool operator== (const TimeRange& o) const noexcept
        {
            return exactlyEqual (from, o.from) && exactlyEqual (to, o.to) && trackIds == o.trackIds;
        }
    };
    /** One track's share of a copied range: beats count from the range's start. */
    struct RangePart
    {
        int trackOffset = 0;            // tracks below the range's first track (gaps kept)
        TrackKind kind = TrackKind::audio;
        String trackName;
        std::vector<Clip> clips;        // cut at the edges
        /** Its automation over the range: each lane's points (pointsOver) and LFO regions (lfosOver). */
        std::vector<AutoLane> lanes;
        /** For each lane driving a plug-in parameter: the plug-in's identifier, so pasting on
            another track can find the same plug-in there. */
        std::vector<String> lanePlugins;
    };
    /** A copied range: what Cut and Copy put on the clipboard and Paste puts back. */
    struct RangeBlock
    {
        double length = 0.0;
        std::vector<RangePart> parts;
        bool empty() const noexcept   { return parts.empty(); }
        int numClips() const;
        int numLanes() const;
    };
    /** The range's tracks in the song's order (ids that are gone, returns and the master left out). */
    std::vector<std::shared_ptr<Track>> rangeTracks (const TimeRange&) const;
    /** What's in a range, cut at its edges (the song isn't changed). Empty if it has no tracks. */
    RangeBlock copyRange (const TimeRange&);
    /** Takes out everything in a range: clips in it go, clips across an edge are split there,
        lane points in it go (each lane keeping its values at both edges) and LFO regions are cut
        at the edges. Nothing moves up to fill the gap. Returns whether anything changed. Call
        changed() after. */
    bool deleteRange (const TimeRange&);
    /** What a paste did. */
    struct PasteResult
    {
        std::set<int> trackIds;               // the tracks pasted on
        std::set<std::pair<int, int>> clips;  // (track id, clip id) of the pasted clips
        int lanes = 0;                        // lanes pasted
        int skippedParts = 0;                 // tracks of the block with no track of their kind to go on
        StringArray skippedLanes;             // "Bass: Poly Synth: Cutoff" (the track has no such control)
        double from = 0.0, to = 0.0;          // the span pasted over, beats
    };
    /** Pastes a block at `beat`, its first track on the track at index `topTrack` in `tracks` and
        the rest the same number of tracks below. A part goes only on a track of its kind (audio
        or MIDI). On each track it lands on, what was in the block's span is replaced: clips there
        are cleared (split at the edges), and each lane the part carries replaces that lane over
        the span (the lane is made if need be). A lane for a control the track doesn't have (a
        plug-in that isn't on it, a send to a return it doesn't send to) is left out. Call
        changed() after. */
    PasteResult pasteRange (const RangeBlock&, int topTrack, double beat);

    // --- change notification
    /** Call after a change the engine must see (tracks, clips, routing, plug-ins).
        Marks the project dirty; the UI and engine are told asynchronously. */
    /** Notes on a song that isn't in the cloud (cloud songs keep theirs on the server). */
    std::vector<SongNote> localNotes;

    void changed()  { dirty = true; needsRebuild = true; sendChangeMessage(); scheduleUndoStep(); }
    /** For changes the engine already reads live (mute, solo, arm, monitor): UI refresh only. */
    void touched()  { dirty = true; sendChangeMessage(); scheduleUndoStep(); }
    /** For the mix controls that undo covers (fader, pan, send level, channel EQ): no
        notification, but a move becomes an undo step once it settles. */
    void adjusted()  { dirty = true; scheduleUndoStep(); }
    /** For other continuous controls (cue mixes, the click level): no notification, not undone. */
    void markDirty() { dirty = true; }

    bool dirty = false;
    bool needsRebuild = false;
    /** Top-level properties from the file that this Lathe doesn't know, written back as they were. */
    NamedValueSet extras;

    // --- undo
    // Covers tracks, returns, groups, cue mixes, routing, sends, automation lanes, launch clips, scenes and
    // the launch quantize (launching and stopping aren't steps), plug-ins (added, removed,
    // moved, bypassed), names, colours, tempo, time signature, key changes, clips and notes, and the mix
    // controls: faders, pans, send levels and the channel EQ (a drag is one step). Not
    // plug-in settings, cue mix levels, mute/solo/arm, the loop or the playhead: those keep
    // their current values.
    //
    // Steps are recorded automatically: changed() schedules one, and every change made
    // until things go quiet (a few hundred ms) becomes that one step, so an action that
    // touches several things (a group bus, a recorded take) undoes in one go.

    /** Ends the pending step now, so what follows is a step of its own. Call before an
        edit that should undo separately from what came just before it (a clip drag, an
        assistant's batch of changes). */
    void commitUndoStep();
    /** Older name for commitUndoStep(), used before clip and note edits. */
    void beginClipEdit()   { commitUndoStep(); }
    /** Puts back the state as of the last step, without making an undo or redo step of it
        (for an edit that failed halfway). */
    void discardUncommitted();
    /** Forgets all steps; the current state becomes the starting point (after opening a project). */
    void clearUndo();
    bool undo();
    bool redo();
    bool canUndo() const   { return ! undoStack.empty() || stepPending; }
    bool canRedo() const   { return ! redoStack.empty(); }
    int getUndoDepth() const   { return (int) undoStack.size(); }

    // --- the history of steps (the Undo History window)
    /** One step: what it changed in words, who made it, and when. */
    struct StepInfo
    {
        String label;
        bool byAssistant = false;
        int64 timeMs = 0;
        std::vector<int> groupsMuted;   // groups this step muted (muteGroupInNextStep)
    };
    /** Names the next step and says who made it, instead of the description Lathe works out
        by comparing before and after. The AI assistant's tools call this before they commit. */
    void labelNextStep (const String& label, bool byAssistant);
    /** Mutes a group as part of the next step: undo doesn't otherwise touch mutes, but undoing
        this step unmutes it (and redo mutes it again). For Bounce Group to Audio Track, so taking
        the bounce back doesn't leave the group silent. */
    void muteGroupInNextStep (int groupId);
    /** The steps that can be undone, oldest first (the last one is what Cmd/Ctrl+Z undoes). */
    const std::vector<StepInfo>& getDoneSteps() const      { return doneInfo; }
    /** The steps that were undone and can be redone, the next redo first. */
    std::vector<StepInfo> getUndoneSteps() const           { return { undoneInfo.rbegin(), undoneInfo.rend() }; }
    /** Undoes or redoes until exactly `depth` steps are done (0 = before the first). */
    bool goToDepth (int depth);
    /** Told whenever a step is made, undone, redone or forgotten (on the message thread). */
    ChangeBroadcaster historyChanged;

    // --- files
    // (PluginFactory, which makes plug-in slots from saved state, is declared with the tracks above.)

    /** Serialises the project. Templates leave out arrangement clips and the playhead (they keep
        launch clips and scenes, with full paths to their audio: a new song has no folder yet). */
    var toVar (bool asTemplate) const;
    /** Loads from a parsed project file. baseDir resolves relative audio paths. */
    Result loadFrom (const var& data, const File& baseDir, const PluginFactory& makePlugin);

    static String trackKindToString (TrackKind);
    static TrackKind trackKindFromString (const String&);

private:
    int lastId = 0;
    int colourIndex = 0;
    std::vector<std::shared_ptr<const EditSnapshot>> undoStack, redoStack;
    std::vector<StepInfo> doneInfo, undoneInfo;   // parallel to undoStack and redoStack
    String pendingLabel;
    std::vector<int> pendingGroupMutes;
    bool pendingByAssistant = false;
    std::shared_ptr<const EditSnapshot> committed;   // the state after the last step
    bool stepPending = false;
    bool restoring = false;

    std::shared_ptr<const EditSnapshot> capture() const;
    void restore (const EditSnapshot&);
    void scheduleUndoStep();
    void timerCallback() override   { commitUndoStep(); }

    var trackToVar (const Track&, bool asTemplate) const;
    void removeEmptyGroups();
    std::shared_ptr<Track> trackFromVar (const var&, const File& baseDir, const PluginFactory&);
    var clipToVar (const Clip&, bool fullPaths = false) const;
    Clip clipFromVar (const var&, const File& baseDir) const;
    Colour nextColour();

    JUCE_DECLARE_NON_COPYABLE (Edit)
};

// The plug-in chain with the channel EQ in it, as the device panel shows it: chain index i is
// the EQ if i == t.eqIndex(), else a plug-in. Adding, removing and moving keep the EQ where it is
// among the other cards.

/** Puts slot at plug-in index (0..plugins.size(); -1 = the end). afterEq: when it lands where the
    EQ is, put it after the EQ instead of before. */
void insertPluginAt (Track&, int index, std::shared_ptr<PluginSlot> slot, bool afterEq = false);
/** Takes the slot out of the chain (the EQ stays between the same neighbours). */
void removePluginSlot (Track&, const std::shared_ptr<PluginSlot>&);
/** Moves the chain item at `from` (0..plugins.size(), the EQ included) so it ends up at `to`.
    Returns false if nothing changed. On a MIDI track the EQ can't end up before the instrument. */
bool moveInChain (Track&, int from, int to);
/** A plug-in's place in the chain (counting the EQ), or -1. */
int chainIndexOf (const Track&, const std::shared_ptr<PluginSlot>&);

/** The fixed palette for track colours. Muted on purpose: they sit on dark grey. */
const Array<Colour>& getTrackPalette();

} // namespace lathe
