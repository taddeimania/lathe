#pragma once

#include "ControlMap.h"
#include "Learn.h"
#include "UserMaps.h"
#include "../Engine/Engine.h"

namespace lathe::control
{
/** The maps that ship inside Lathe (APC mini mk2, APC Key 25 mk2, Launchpad Pro MK3). */
const std::vector<Map>& builtinMaps();
/** A built-in map's JSON as shipped (for docs and export), or empty. */
String builtinMapText (const String& id);
/** The APC mk2 velocity palette (0xRRGGBB), from Akai's protocol docs; Novation's Launchpads use the same one. */
extern const uint32 kApcPalette[128];
/** The palette entry closest to a colour (never 0, which is off). */
int apcPaletteIndex (Colour);

/** Where a surface's lights go. The app opens a MIDI output; tests catch the messages. */
struct SurfaceOutput
{
    virtual ~SurfaceOutput() = default;
    virtual void send (const MidiMessage&) = 0;
};

//==============================================================================
/** Control surfaces (docs/controllers.md): finds connected controllers that a map matches,
    turns their buttons, pads, faders and knobs into Lathe actions, and lights them up.

    Threads: the MIDI thread only queues what arrives (controlMidi). Everything else runs on the
    message thread: the queue is drained there (handleAsyncUpdate, or processPending in tests),
    launches go through the engine's lock-free launch queue, and the lights are worked out and
    sent from a timer at most every 30 ms. Nothing here ever runs on the audio thread. */
class ControlSurfaces : public Engine::ControlListener,
                        private Timer,
                        private AsyncUpdater
{
public:
    /** `settings`: where the on/off switches are kept (null: everything on, nothing saved). */
    ControlSurfaces (Edit&, Engine&, PropertiesFile* settings);
    ~ControlSurfaces() override;

    // --- what the app gives it
    std::function<int()> getSelectedTrack;          // the selected track's id, or -1
    std::function<void (int trackId)> selectTrack;
    std::function<void()> onChange;                 // a box moved or a surface came or went: repaint
    std::function<void (const String&)> showStatus;
    /** Opens a surface's light output by port name. Default: a MIDI output. */
    std::function<std::unique_ptr<SurfaceOutput> (const String& portName)> openOutput;

    /** Your own maps (Documents/Lathe/Controllers). Null: only the built-in ones. Call refresh() after. */
    void setUserMaps (UserMaps*);
    UserMaps* getUserMaps() const noexcept   { return userMaps; }

    /** Matches the plugged-in ports against the maps (at startup and when devices come or go):
        each port uses the map picked for it in Settings, or else a built-in map that matches it,
        or else one of yours that matches it, or none. */
    void refresh (const StringArray& inputPorts, const StringArray& outputPorts);
    /** The same with the engine's inputs and the system's outputs. */
    void refresh();

    // --- controllers and their maps (Settings > Control surfaces)
    /** Every MIDI input port plugged in: each one is a controller that can have a map. */
    StringArray controllerPorts() const   { return lastInputs; }
    /** The map a port uses now (its id), or empty for none. */
    String mapIdForPort (const String& port) const;
    /** Picks a port's map (empty: none). Saved per computer. Message thread. */
    void assignMap (const String& port, const String& mapId);
    /** A map by id: built in or yours. */
    std::shared_ptr<const Map> findMap (const String& id) const;
    /** Every map a port can use: the built-in ones, then yours. */
    std::vector<std::shared_ptr<const Map>> allMaps() const;
    /** Saves a map of yours and puts it to work on the ports using it. Refused for a built-in map. */
    Result updateUserMap (const Map&);
    /** Starts a map of your own for a port, empty or a copy of another map (a built-in one, say),
        and picks it for the port. Gives its id. */
    Result newUserMap (const String& port, const String& copyOfMapId, const String& name, String& idOut);
    /** Deletes a map of yours (ports using it go back to none). */
    Result removeUserMap (const String& id);

    // --- learn (docs/controllers.md): click Map, click something in Lathe, move a control
    /** Starts learning on a port: into its map if it's one of yours, into a copy of a built-in one
        ("APC mini mk2 (mine)"), or into a new map. While learning, the port reaches no track. */
    Result beginLearn (const String& port);
    /** What was clicked: the next control moved on the controller is mapped to it. */
    void setLearnTarget (const LearnTarget&);
    void endLearn();
    bool isLearning() const noexcept               { return learning.device >= 0; }
    int learningDevice() const noexcept            { return learning.device; }
    const std::optional<LearnTarget>& getLearnTarget() const noexcept   { return learning.target; }
    /** What learn did ("Note 36 now launches..."), for the app's banner. */
    std::function<void (const String&)> onLearned;
    /** Asks before a control that's already mapped is replaced: shows the question and calls back
        with the answer. Unset: nothing is replaced. */
    std::function<void (const String& question, std::function<void (bool replace)>)> askReplace;

    struct Device
    {
        std::shared_ptr<const Map> map;
        String inputPort, outputPort;   // outputPort empty: no lights
        bool enabled = true;
        int trackOffset = 0, rowOffset = 0;   // the session box's top left (0-based)
        bool shiftHeld = false;
        bool looperLayout = false;            // its pads are the rings (Control::looper), when the song has some
        std::map<String, String> modes;       // the map's mode groups, now
        int sendIndex = 0;                    // Send mode's return (0-based)
        int deviceIndex = 0;                  // Device mode's plug-in on the selected track (0-based)
        std::unique_ptr<SurfaceOutput> out;
        std::map<std::pair<int, int>, int> sent;   // lights: (status byte, number) -> value sent last
        struct Pickup { int controllerValue = -1; String target; bool picked = false; float sentValue = -1.0f; };
        std::map<int, Pickup> pickups;         // by control index (faders and knobs aren't grids); song mappings: -1 - index
        std::vector<double> taps;              // tap tempo: when (ms)
        /** Rings being held down, by the message that did it: let go of that, whatever has changed since. */
        struct HeldRing { int trackId = -1, value = 0; };
        std::map<int, HeldRing> heldRings;
    };
    int numDevices() const noexcept                 { return (int) devices.size(); }
    const Device& getDevice (int i) const           { return *devices[(size_t) i]; }
    /** By map id or name (any case), or -1. */
    int findDevice (const String& idOrName) const;
    /** The session box's size on a device. */
    int boxColumns (int device) const;
    int boxRows (int device) const;

    /** Turns a surface on or off (saved in the settings). Off: its lights go dark, its port is an
        ordinary MIDI input again. Message thread. */
    void setEnabled (int device, bool on);
    /** Moves a device's session box (kept inside the song). Returns whether it moved. */
    bool moveBox (int device, int trackOffset, int rowOffset);

    /** The Looper came on screen, or went: controllers with a Looper layout go with it (looper_layout on the
        controller changes that until next time). */
    void looperShown (bool);
    void setLooperLayout (int device, bool on);
    /** Is the Looper layout in use now: on, in the map, and with rings in the song? */
    bool usesLooperLayout (const Device&) const;
    static bool hasLooperLayout (const Device&);

    // --- incoming MIDI
    /** MIDI thread: queues it (a control surface's port only). */
    void controlMidi (const String& portName, const MidiMessage&) noexcept override;
    /** Message thread: handles everything queued so far. The app does it as messages arrive. */
    void processPending();
    /** Message thread: one message from a device, as if it had just arrived. */
    void handleMidi (int device, const MidiMessage&);

    // --- lights
    /** Sends what changed since last time (everything with `force`). The timer does this. */
    void updateLights (bool force = false);
    /** Every light this sent goes dark (quitting, a surface switched off). */
    void lightsOff (int device);

    /** The ports surfaces use now, which tracks' "All" leaves out. */
    StringArray claimedInputs() const;
    /** "Tracks 1-8 (Keys to Pads), scenes 1-8" for the assistant and Settings. */
    String describeBox (int device) const;

    /** The open song's mappings changed (learned, set by the assistant, undone, another song): their
        controls stop reaching tracks now. The timer also notices within 30 ms. */
    void songMappingsChanged()   { applyClaims(); }
    /** A song mapping's controller is connected (and has a map): the device, or -1. */
    int deviceForMapping (const SongMapping&) const;

private:
    void timerCallback() override;
    void handleAsyncUpdate() override    { processPending(); }

    struct Resolved { const Control* control = nullptr; int index = -1, column = 0, row = 0; };
    Resolved findControl (const Device&, const MidiMessage&) const;
    /** `row`: in a grid, whose rows can each do something else in the Looper layout. */
    const ActionSpec& actionFor (const Device&, const Control&, int row) const;
    /** ...and the row its action counts from: none, when it has its own. */
    int actionRow (const Device&, const Control&, int row) const;
    std::shared_ptr<Track> trackFor (const Device&, const ActionSpec&, int column) const;
    int rowFor (const Device&, const ActionSpec&, int row) const;
    void press (Device&, const ActionSpec&, const Resolved&);
    void move (Device&, const ActionSpec&, const Resolved&, int value);
    /** A level a fader or knob sets: a key (for pickup), how to read it and how to set it (0..1). */
    struct Level { String key; std::function<float()> get; std::function<void (float)> set; };
    std::optional<Level> levelFor (Device&, const ActionSpec&, int column);
    std::optional<Level> levelFor (const SongMapping&);
    void setLevel (Device&, int pickupKey, Control::Kind, const Level&, int value, bool pickUp);
    /** A ring's button, which needs the let-go as much as the press. `track`: null when there's no such ring. */
    void ringButton (Device&, const MidiMessage&, const std::shared_ptr<Track>&);
    bool isRingHeld (const Device&, const MidiMessage&) const;
    void letGoOfRings (Device&);
    std::shared_ptr<Track> ringFor (const ActionSpec&, int column, int row) const;
    void pressLoopButton (Action, const Track&);
    LightState ringLight (Action, const Track&) const;
    bool applySongMapping (Device&, const MidiMessage&);
    void learnFrom (int device, const MidiMessage&);
    void learnInto (const String& mapId, Heard, LearnTarget, bool replace);
    void sendModeMessages (Device&, const String& group);
    /** Clear, Duplicate, Shift + Duplicate, Quantise + a pad: changes the slot's clip, one undo step. */
    bool editSlot (Device&, Action, Track&, int row);
    void loadAssignments();
    void saveAssignments();
    LightState lightState (const Device&, const ActionSpec&, int column, int row) const;
    void prepareLaunch();
    void clampBox (Device&);
    void start (Device&);
    void stopDevice (Device&);
    void applyClaims();
    void sendTo (Device&, const MidiMessage&);
    void changed()   { if (onChange) onChange(); }

    Edit& edit;
    Engine& engine;
    PropertiesFile* settings;
    UserMaps* userMaps = nullptr;
    std::map<String, String> assignments;   // port -> map id, or "none"; from Settings
    std::vector<SongMapping> appliedMappings;   // the song's, as last told to the engine
    struct Learning
    {
        int device = -1;
        String mapId;
        std::optional<LearnTarget> target;
        int lastControl = -1;                  // the control learned last, for grid fill
        std::optional<Heard> lastHeard;        // ...the message it was learned from,
        std::vector<int> values;               // and the values heard from it since (an endless knob?)
        bool songMapping = false;              // it was a song mapping
        bool toldToClick = false;
    } learning;
    std::vector<std::unique_ptr<Device>> devices;
    StringArray lastInputs, lastOutputs;
    bool looperOnScreen = false;       // (a controller plugged in now starts that way)

    // From the MIDI thread: a lock-free ring the message thread drains.
    struct Incoming { int device = -1; int size = 0; double ms = 0.0; uint8 data[64] {}; };
    double arrivedMs = -1.0;           // when the message being handled came in (the looper times taps by it)
    static constexpr int kQueue = 1024;
    AbstractFifo fifo { kQueue };
    std::array<Incoming, kQueue> queue;
    SpinLock pushLock;                 // MIDI threads (one per port) push one at a time
    SpinLock portsLock;                // guards `ports` (message thread writes, MIDI thread reads)
    StringArray ports;                 // input port per device index

    JUCE_DECLARE_WEAK_REFERENCEABLE (ControlSurfaces)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ControlSurfaces)
};
} // namespace lathe::control
