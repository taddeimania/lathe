#pragma once

#include "../Common.h"
#include <optional>

namespace lathe::control
{
//==============================================================================
// Controller maps (docs/controllers.md): what a hardware controller's buttons, pads, faders and
// knobs do in Lathe, as data. A map is a JSON file: a format number, the controller's name, the
// MIDI port names it matches, and its controls. The APC mini mk2 and APC Key 25 mk2 maps ship
// inside Lathe (BuiltinMaps.cpp); part 5 lets people make their own with the same format.
//==============================================================================

/** The newest map format this Lathe reads. A map from a newer Lathe is refused with a reason. */
constexpr int kMapFormat = 1;

/** Everything a control can do. The names (actionName) are permanent: maps, the assistant and the
    map editor use them, so never rename one; add new ones at the end. */
enum class Action
{
    none,
    // transport
    play, stop, record, loop, metronome, tapTempo, undo, redo,
    // the Launch view
    launchSlot, launchScene, stopTrack, stopAll, backToArrangement, moveBox,
    // a slot's clip (as Clear, Duplicate and Quantise + a pad do on a Launchpad)
    deleteClip, duplicateClip, doubleClip, quantizeClip,
    // tracks
    volume, pan, send, mute, solo, arm, select,
    // the selected track's chosen device: knob 1 to 8
    deviceKnob,
    // which return Send mode works on
    selectSend,
    // the map's own: Shift (held), and picking what a group of controls does (modes)
    shift, setMode,
    // a mode while the button is held (back when it's let go): Clear, Duplicate, Quantise
    holdMode,
    // the looper: a ring's own button (tap, hold and double-tap, so it needs the control's let-go too),
    // and the buttons under it
    loopRing, loopUndo, loopRedo, loopStop, loopHalf, loopReverse,
    // the knobs under a ring (its volume, and its Loop Effects)
    loopVolume, loopFilter, loopEcho, loopSpace, loopFade,
    // the controller's Looper layout on or off (Control::looper)
    looperLayout,
    // what's playing, as a new scene
    loopKeepScene,
};

/** "launch_slot", "volume"...: the permanent name. */
const char* actionName (Action) noexcept;
std::optional<Action> parseAction (const String&);
/** Every action a map can use, in order (for the assistant's list and the map editor). */
std::vector<Action> allActions();
/** One line on what it does, for people ("Launches a clip in the session box"). */
String describeAction (Action);
/** Does it set a level (a fader or knob), rather than act on a press? */
bool isContinuous (Action) noexcept;

/** Which track an action works on: by position, so one map works in every song. */
struct TrackTarget
{
    enum class Kind { column, boxTrack, selected, master };
    Kind kind = Kind::column;   // column: the control's own column (grids); boxTrack: `number` in the box
    int number = 0;             // boxTrack: 1-based track in the session box
    bool operator== (const TrackTarget& o) const noexcept   { return kind == o.kind && number == o.number; }
};

/** One action with its target. Unused fields stay at their defaults. */
struct ActionSpec
{
    Action action = Action::none;
    TrackTarget track;          // launchSlot, stopTrack, volume, pan, send, mute, solo, arm, select
    int row = 0;                // launchSlot, launchScene: 1-based row in the box; 0 = the control's own row
    int send = 0;               // send: 1-based return; 0 = the one the surface has picked (Send mode).
                                // selectSend: the return to pick (in a grid, where its pads start)
    int knob = 1;               // deviceKnob: 1 to 8
    int ring = 1;               // loopRing and the other looper actions: 1 to 8, as the Loop view numbers them (in a grid,
                                // where its pads start)
    int columns = 0, rows = 0;  // moveBox: how far
    String group, value;        // setMode, holdMode: the mode group and the value it picks

    bool isNone() const noexcept   { return action == Action::none; }
    bool operator== (const ActionSpec&) const;
};

/** What a light shows. Each state has a value to send; a missing one falls back (see lightValue). */
enum class LightState { off, armed, clip, playing, queued, recording, on, blink };
const char* lightStateName (LightState) noexcept;

/** A control's lights: what to send back so the controller shows Lathe's state. */
struct Lights
{
    /** "values": send the value for the state (velocity for a note, value for a CC).
        "apc_mk2_rgb": an APC mk2 RGB pad: the clip's colour from the mk2 palette, with the
        brightness, pulse or blink on the MIDI channel (ControlSurfaces.cpp).
        "launchpad_rgb": a Novation Launchpad (Pro MK3, DAW mode) RGB pad or button: the same
        palette, with static, flashing or pulsing on the channel.
        For other controls (scene buttons, modes) "on" is white on an APC, green on a Launchpad.
        "level": a fader or knob shows where its level is (0-127, on `channel`), for controllers
        whose faders are LEDs (the Launchpad Pro MK3's DAW faders); such a fader doesn't pick up. */
    enum class Style { none, values, apcRgb, launchpadRgb, level };
    Style style = Style::none;
    std::map<LightState, int> values;
    int channel = 0;            // 1-16; 0 = the control's own channel
    /** "level" only: also send the track's colour (palette index) on this channel, 0 = don't
        (the Launchpad Pro MK3's DAW faders take their colour on channel 6). */
    int colourChannel = 0;

    /** The value for a state, falling back: armed -> off, clip -> on, playing -> on,
        queued -> blink -> on, recording -> on, on -> 127. off -> 0. */
    int lightValue (LightState) const;
    bool operator== (const Lights& o) const noexcept   { return style == o.style && values == o.values && channel == o.channel && colourChannel == o.colourChannel; }
};

/** One physical control, or (with columns and rows) a grid of them. */
struct Control
{
    enum class Message { note, cc };
    enum class Kind { button, fader, knob, endless };
    Message message = Message::note;
    int channel = 1;            // 1-16
    int number = 0;             // note or CC number of the first one
    Kind kind = Kind::button;
    String label;               // what's printed on it, for people

    // A grid: columns x rows controls, number + column * columnStep + row * rowStep.
    int columns = 1, rows = 1, columnStep = 1, rowStep = 1;

    ActionSpec action;          // what it does
    ActionSpec shift;           // ...while Shift is held
    bool hasShift = false;      // false: Shift doesn't change it. true with shift none: Shift silences it
    /** Per mode: while the map's `modeGroup` has this value, this action instead. */
    String modeGroup;
    std::map<String, ActionSpec> byMode;
    /** In the Looper layout (while the Looper is on screen, or looper_layout has been pressed): this instead. One
        action, or in a grid one for each row, where each column is its own ring. Empty: as always. Shift still wins. */
    std::vector<ActionSpec> looper;
    std::map<String, ActionSpec> looperByMode;   // ...and for a mode of `modeGroup`, if it's different
    Lights lights;

    bool isGrid() const noexcept   { return columns > 1 || rows > 1; }
    int numberAt (int column, int row) const noexcept   { return number + column * columnStep + row * rowStep; }
    /** Does this control (or a pad of its grid) send this message? Sets column and row. */
    bool sends (Message, int channel, int number, int& column, int& row) const noexcept;
};

/** A whole map. */
struct Map
{
    int format = kMapFormat;
    String name;                // "APC mini mk2"
    String id;                  // a permanent tag ("apc-mini-mk2"); settings and the assistant use it
    StringArray inputPorts;     // port name patterns (* is a wildcard, case doesn't matter)
    StringArray outputPorts;    // where the lights go; empty: no lights
    /** The map's mode groups and where each starts ("buttons": "clip_stop"). */
    std::map<String, String> modes;
    std::vector<Control> controls;
    /** Sent when the surface starts and stops (SysEx or anything else), as bytes. */
    std::vector<MemoryBlock> hello, goodbye;
    /** Sent when a mode group changes to a value ("mode_messages": {"layout": {"volume": [...]}}),
        for controllers that switch their own layout (the Launchpad Pro MK3's faders). */
    std::map<String, std::map<String, std::vector<MemoryBlock>>> modeMessages;
    /** Shipped inside Lathe (not saved, not editable: Map makes a copy of your own). */
    bool builtin = false;
    /** Not this Lathe's: kept so a map saves back as it was read. */
    NamedValueSet extras;

    /** The session box's size: the largest column and row the launch controls reach. */
    int boxColumns() const;
    int boxRows() const;
    bool matchesInput (const String& portName) const;
    bool matchesOutput (const String& portName) const;
};

/** Does the action work on a track (launch_slot, volume, mute...)? On a row (launch_slot, launch_scene)? */
bool usesTrack (Action) noexcept;
bool usesRow (Action) noexcept;
/** On one of the looper's rings (loop_ring, loop_undo...)? */
bool usesRing (Action) noexcept;
/** The Loop Effects parameter a looper knob turns ("filter"), or null (loop_volume is the track's volume). */
const char* loopKnobParam (Action) noexcept;
/** For people: "Launches the clip at track 3, row 2 of the session box". `grid`: the action of a
    grid, where a track or row is where the grid starts. */
String describeSpec (const ActionSpec&, bool grid = false);
/** For people: "note 36, channel 1", "notes 56-63 ... (8 x 8 pads)", "CC 48, channel 1". */
String describeMessage (const Control&);
/** For people: "button", "fader", "knob", "endless knob". */
String describeKind (Control::Kind);
/** Its name in a map file ("button"...). */
const char* kindName (Control::Kind) noexcept;
std::optional<Control::Kind> parseKind (const String&);

/** Does a port name match a pattern? Case doesn't matter; * matches anything (also nothing). */
bool portMatches (const String& pattern, const String& portName);

/** Reads a map. Refuses (with a reason, and nothing half-read) a map that isn't one, one from a
    newer Lathe, unknown actions, numbers out of range and two controls on the same message. A map
    may have no controls yet (one just started in Settings). Maps are only ever read as data. */
Result parseMap (const var& json, Map& out);
Result parseMap (const String& jsonText, Map& out);
/** Writes it back: parseMap (toVar (m)) gives the same map. */
var toVar (const Map&);
var toVar (const ActionSpec&);
Result parseActionSpec (const var&, ActionSpec& out, String& why);
/** One control as a map file writes it, and back (checked as parseMap checks it, against the map's
    modes; `why` says what's wrong). */
var toVar (const Control&);
bool parseControl (const var&, const Map&, Control& out, String& why);
/** Is the control's grid inside MIDI's 0-127, and is none of its messages another control's
    (`except`: that one's index, -1 for none)? False with why. */
bool fitsInMap (const Control&, const Map&, int except, String& why);
} // namespace lathe::control
