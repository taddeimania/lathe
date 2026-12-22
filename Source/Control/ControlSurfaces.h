#pragma once

#include "ControlMap.h"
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

    /** Matches the plugged-in ports against the maps (at startup and when devices come or go). */
    void refresh (const StringArray& inputPorts, const StringArray& outputPorts);
    /** The same with the engine's inputs and the system's outputs. */
    void refresh();

    struct Device
    {
        const Map* map = nullptr;
        String inputPort, outputPort;   // outputPort empty: no lights
        bool enabled = true;
        int trackOffset = 0, rowOffset = 0;   // the session box's top left (0-based)
        bool shiftHeld = false;
        std::map<String, String> modes;       // the map's mode groups, now
        int sendIndex = 0;                    // Send mode's return (0-based)
        int deviceIndex = 0;                  // Device mode's plug-in on the selected track (0-based)
        std::unique_ptr<SurfaceOutput> out;
        std::map<std::pair<int, int>, int> sent;   // lights: (status byte, number) -> value sent last
        struct Pickup { int controllerValue = -1; String target; bool picked = false; float sentValue = -1.0f; };
        std::map<int, Pickup> pickups;         // by control index (faders and knobs aren't grids)
        std::vector<double> taps;              // tap tempo: when (ms)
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

private:
    void timerCallback() override        { updateLights(); }
    void handleAsyncUpdate() override    { processPending(); }

    struct Resolved { const Control* control = nullptr; int index = -1, column = 0, row = 0; };
    Resolved findControl (const Device&, const MidiMessage&) const;
    const ActionSpec& actionFor (const Device&, const Control&) const;
    std::shared_ptr<Track> trackFor (const Device&, const ActionSpec&, int column) const;
    int rowFor (const Device&, const ActionSpec&, int row) const;
    void press (Device&, const ActionSpec&, const Resolved&);
    void move (Device&, const ActionSpec&, const Resolved&, int value);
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
    std::vector<std::unique_ptr<Device>> devices;
    StringArray lastInputs, lastOutputs;

    // From the MIDI thread: a lock-free ring the message thread drains.
    struct Incoming { int device = -1; int size = 0; uint8 data[64] {}; };
    static constexpr int kQueue = 1024;
    AbstractFifo fifo { kQueue };
    std::array<Incoming, kQueue> queue;
    SpinLock pushLock;                 // MIDI threads (one per port) push one at a time
    SpinLock portsLock;                // guards `ports` (message thread writes, MIDI thread reads)
    StringArray ports;                 // input port per device index

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ControlSurfaces)
};
} // namespace lathe::control
