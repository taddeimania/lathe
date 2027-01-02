#pragma once

#include "../Engine/Engine.h"
#include "Theme.h"
#include <set>

namespace lathe
{
class NotesController;
class Compare;
namespace control { class ControlSurfaces; struct LearnTarget; }

/** Clips being dragged with the mouse from the Launch view or the arrangement, to either one. */
struct ClipDrag
{
    static constexpr const char* description = "lathe clips";
    std::vector<Edit::SessionItem> items;
    bool fromSession = false;
    bool copies = false;                // fromSession: a drop in the Launch view leaves them where they are (dragged from the Looper)
    std::set<Edit::SlotRef> slots;      // fromSession: where they are now
    int topTrack = 0, topRow = 0;       //   and the block's top left
    int grabTrack = 0, grabRow = 0;     // the grabbed clip's place in the block
};

/** Everything a view needs to reach. Owned by MainComponent. */
struct AppContext
{
    Edit& edit;
    Engine& engine;
    PluginHost& host;
    AudioPool& pool;
    PropertiesFile& settings;

    struct Selection
    {
        int trackId = -1;               // the focused track (device panel, record auto-arm)
        std::set<int> trackIds;         // all selected tracks (Cmd/Ctrl- and Shift-click add more)
        int clipTrackId = -1, clipId = -1;     // the clip clicked last (menus, piano roll)
        std::set<std::pair<int, int>> clips;   // every selected clip as (trackId, clipId), including that one
        std::set<Edit::SlotRef> slots;         // the Launch view's selected slots (empty ones too),
        Edit::SlotRef slot;                    // and the one clicked last
        enum class Picked { track, group, clip, scene };
        Picked picked = Picked::track;         // what was clicked last: Cmd/Ctrl+R renames it
        int groupId = -1;                      // the group clicked last
    } selection;
    std::vector<Edit::SessionItem> clipboard;  // copied clips: the arrangement and the Launch view share them
    /** The arrangement's range selection (docs/arranging.md, "Selecting a range"): bars on some
        tracks, with the clips and automation in them. Empty: none. Not saved, not undone. */
    Edit::TimeRange range;
    /** A copied or cut range (clips cut at its edges, and automation): Paste in the arrangement
        puts it back while it's there. Copying clips the usual way empties it. The clips also go
        on `clipboard`, so the Launch view can paste them. */
    Edit::RangeBlock rangeClipboard;
    /** A range copied or cut inside a clip, in the piano roll or the Drum Sequencer (notes cut at
        its edges, from its start): either editor pastes it. Copying notes the usual way empties it. */
    struct NoteRange
    {
        std::vector<Note> notes;
        double length = 0.0;   // beats
        bool empty() const noexcept   { return length <= 0.0; }
    };
    NoteRange noteRangeClipboard;
    /** After rangeClipboard changes: its clips onto `clipboard` too. */
    void rangeClipboardChanged()
    {
        clipboard.clear();
        for (auto& p : rangeClipboard.parts)
            for (size_t i = 0; i < p.clips.size(); ++i)   // in the Launch view, a track's clips go down its rows
                clipboard.push_back ({ p.clips[i], p.trackOffset, (int) i, p.kind });
    }
    void setRange (Edit::TimeRange r)
    {
        range = std::move (r);
        if (selectionChanged) selectionChanged();
    }
    std::shared_ptr<ClipDrag> clipDrag;        // while clips are dragged between slots or views

    std::function<void()> selectionChanged;
    std::function<void (int trackId, int clipId)> openClipEditor;
    std::function<void (const String&)> showStatus;
    std::function<void()> openPluginBrowser;
    std::function<void()> showMissing;   // File > Missing Files and Plug-ins
    /** Full paths of the audio files the song uses that aren't there, as last looked for. */
    std::set<String> missingFiles;
    std::function<void()> showDevices;   // opens the device panel (plug-ins and EQ) for the selected track
    NotesController* notes = nullptr;    // notes on the open song (set once the cloud is up)
    Compare* compare = nullptr;          // the Compare window's versions (set by MainComponent)
    control::ControlSurfaces* surfaces = nullptr;   // the APCs, the Launchpad and other control surfaces (set by MainComponent)
    /** Learn (docs/controllers.md): starts mapping a controller (by its port) over the main window,
        and opens a map's list of controls. Set by MainComponent. */
    std::function<void (const String& port)> startLearning;
    std::function<void (const String& mapId)> showControllerMap;
    /** The same for one thing that's already been picked: the next control moved on that port is for it. */
    std::function<void (const String& port, const control::LearnTarget&)> learnFor;

    /** Which mix the mixer's faders, pans and mutes edit: -1 = the main mix, else a cue mix id. */
    int mixLayer = -1;

    /** The open song was shared with you so you push only some of its tracks (a guitarist gets
        the guitar). Those are drawn as yours; the rest is dimmed: you can change it, but it stays
        on this computer. Empty pushTracks: no limit. Set by the cloud (CloudController). */
    std::set<int> pushTracks;
    String pushTrackNames;               // "Guitar", or "Guitar and Vocal"
    bool isPushLimited() const noexcept              { return ! pushTracks.empty(); }
    bool isYourTrack (int trackId) const noexcept    { return pushTracks.count (trackId) > 0; }
    bool isLocalOnly (int trackId) const noexcept    { return isPushLimited() && ! isYourTrack (trackId); }
    std::function<void()> pushTracksChanged;

    /** While playing, the arrangement scrolls to keep the playhead in view. Off: scroll anywhere
        while it plays. Saved in the settings ("followPlayhead"); View > Follow Playhead, F, or the
        transport's Follow button. */
    bool followPlayhead = true;
    void setFollowPlayhead (bool on)
    {
        followPlayhead = on;
        settings.setValue ("followPlayhead", on);
    }

    void selectTrack (int id)
    {
        selection.trackId = id;
        selection.trackIds = { id };
        selection.picked = Selection::Picked::track;
        if (selectionChanged) selectionChanged();
    }
    /** Cmd/Ctrl-click toggles a track in the selection, Shift-click selects a range. */
    void extendSelection (int id, bool range)
    {
        selection.picked = Selection::Picked::track;
        if (range && selection.trackId >= 0)
        {
            int a = -1, b = -1;
            for (size_t i = 0; i < edit.tracks.size(); ++i)
            {
                if (edit.tracks[i]->id == selection.trackId) a = (int) i;
                if (edit.tracks[i]->id == id) b = (int) i;
            }
            if (a >= 0 && b >= 0)
                for (int i = jmin (a, b); i <= jmax (a, b); ++i)
                    selection.trackIds.insert (edit.tracks[(size_t) i]->id);
        }
        else if (selection.trackIds.count (id) && selection.trackIds.size() > 1)
        {
            selection.trackIds.erase (id);
            if (selection.trackId == id)
                selection.trackId = *selection.trackIds.begin();
            if (selectionChanged) selectionChanged();
            return;
        }
        else
        {
            selection.trackIds.insert (id);
        }
        selection.trackId = id;
        if (selectionChanged) selectionChanged();
    }
    bool isSelected (int id) const   { return selection.trackIds.count (id) > 0 || selection.trackId == id; }
    void selectClip (int trackId, int clipId)
    {
        selection.trackId = trackId;
        selection.clipTrackId = trackId;
        selection.clipId = clipId;
        selection.clips = { { trackId, clipId } };
        selection.picked = Selection::Picked::clip;
        if (selectionChanged) selectionChanged();
    }
    /** Cmd/Ctrl- or Shift-click on a clip: adds it to the selection, or takes it out. */
    void toggleClip (int trackId, int clipId)
    {
        const std::pair<int, int> key { trackId, clipId };
        selection.picked = Selection::Picked::clip;
        if (selection.clips.count (key) > 0)
        {
            selection.clips.erase (key);
            if (selection.clipId == clipId)
            {
                selection.clipTrackId = selection.clipId = -1;
                if (! selection.clips.empty())
                    std::tie (selection.clipTrackId, selection.clipId) = *selection.clips.begin();
            }
        }
        else
        {
            selection.clips.insert (key);
            selection.trackId = selection.clipTrackId = trackId;
            selection.clipId = clipId;
        }
        if (selectionChanged) selectionChanged();
    }
    /** Replaces the clip selection with these (trackId, clipId) pairs. */
    void setClipSelection (std::set<std::pair<int, int>> clips)
    {
        selection.clips = std::move (clips);
        selection.picked = Selection::Picked::clip;
        if (selection.clips.empty())
            selection.clipTrackId = selection.clipId = -1;
        else if (selection.clips.count ({ selection.clipTrackId, selection.clipId }) == 0)
            std::tie (selection.clipTrackId, selection.clipId) = *selection.clips.begin();
        if (selectionChanged) selectionChanged();
    }
    /** The one MIDI clip that's selected, as (trackId, clipId), for an open note editor to follow:
        in the arrangement, or (`launch`) in the Launch view's slots. {-1, -1} when it isn't just one. */
    std::pair<int, int> pickedMidiClip (bool launch) const;
    bool isClipSelected (int clipId) const
    {
        if (selection.clipId == clipId)
            return true;
        for (auto& c : selection.clips)
            if (c.second == clipId)
                return true;
        return false;
    }
    /** Selects slots in the Launch view; `focus` is the one clicked. */
    void selectSlots (std::set<Edit::SlotRef> slots, Edit::SlotRef focus)
    {
        selection.slots = std::move (slots);
        selection.slot = focus;
        selection.picked = Selection::Picked::clip;
        if (focus.trackId >= 0)
        {
            selection.trackId = focus.trackId;
            selection.trackIds = { focus.trackId };
        }
        if (selectionChanged) selectionChanged();
    }
    void clearClipSelection()
    {
        selection.clipTrackId = selection.clipId = -1;
        selection.clips.clear();
        if (selectionChanged) selectionChanged();
    }
};

/** Where playback is in a clip, in beats from its start, or nothing when it isn't playing. An
    arrangement clip follows the playhead (it can be before the clip or past its end); a session
    clip follows its own pass, and only while its slot is the one playing. */
std::optional<double> playBeatIn (AppContext&, int trackId, const Clip&);

//==============================================================================
/** Arm / solo / mute style toggle: lit with a colour when on. */
void styleToggle (TextButton&, const String& text, Colour onColour, const String& tooltip);

/** Fader whose value is the 0..1 throw position (see theme::dbToFaderPos). */
class Fader : public Slider
{
public:
    Fader();
    String getTextFromValue (double v) override   { return theme::formatDb (theme::faderPosToDb ((float) v)) + " dB"; }
};

/** Pan or send knob. */
class Knob : public Slider
{
public:
    Knob (bool bipolar);
};

/** Stereo peak meter fed by a track's atomics. Call tick() from a UI timer. */
class LevelMeter : public Component
{
public:
    explicit LevelMeter (std::shared_ptr<Track>);
    /** Meter something other than a track (a cue mix). The owner keeps the atomics alive. */
    void setSource (std::shared_ptr<void> owner, std::atomic<float>* left, std::atomic<float>* right);
    void tick();
    void paint (Graphics&) override;
    void mouseDown (const MouseEvent&) override   { clipped = false; repaint(); }

private:
    std::shared_ptr<void> owner;
    std::atomic<float>* sourceL = nullptr;
    std::atomic<float>* sourceR = nullptr;
    float left = 0.0f, right = 0.0f;
    bool clipped = false;
};

//==============================================================================
// Routing selectors. Item ids encode the choice; apply*() writes it to the track.
/** Device inputs, then "From a track": the other audio/MIDI tracks (record what they play). */
void fillAudioInputs (ComboBox&, const Edit&, const Track&, int numDeviceInputs);
void applyAudioInput (ComboBox&, Track&);
/** Changes whenever the audio input choices or the current one could have. */
String audioInputKey (const Edit&, const Track&, int numDeviceInputs);
void fillOutputs (ComboBox&, const Edit&, const Track&, int numDeviceOutputs);
void applyOutput (ComboBox&, Track&, const Edit&);
/** MIDI devices, then "From a track": other MIDI tracks (what they play or their plug-ins generate). */
void fillMidiInputs (ComboBox&, const Edit&, const Track&, const StringArray& deviceNames);
String midiInputKey (const Edit&, const Track&, const StringArray& deviceNames);
void applyMidiInput (ComboBox&, Track&, const StringArray& deviceNames);
void fillMidiOutputs (ComboBox&, const Track&, const StringArray& deviceNames);
void applyMidiOutput (ComboBox&, Track&, const StringArray& deviceNames);
/** Beside a MIDI track's input: which channel of its MIDI device(s) it hears. Shows "All" or
    "Ch 5"; a click offers All channels and Channel 1-16. Dimmed while the input is another track
    or none (the channel picks from a device's messages). */
class MidiInputChannelButton : public TextButton
{
public:
    MidiInputChannelButton();
    /** Shows the track's choice; call when it could have changed. */
    void show (const Track&);
    std::function<void (int channel)> onPick;   // 0 = all channels, else 1..16

private:
    void clicked() override;
    int channel = 0;
};

/** Short label for a track's input, e.g. "In 3", "In 1/2" or "From Synth". */
String describeInput (const Track&, const Edit* = nullptr);

//==============================================================================
// Plug-in actions shared by the mixer and the device chain.
void openPluginEditor (AppContext&, const std::shared_ptr<PluginSlot>&, const String& trackName);
/** True while the window with the keyboard is one of Lathe's own devices' (the Drum Sampler, the EQ...),
    not another maker's plug-in, which may have its own undo. */
bool latheDeviceWindowInFront();
/** Loads a plug-in into a track's chain at `index` (-1 = end) and opens its window. */
std::shared_ptr<PluginSlot> insertPlugin (AppContext&, std::shared_ptr<Track>, const PluginDescription&, int index);
/** Adds a plug-in where it makes sense: effects go on the selected track; instruments
    and MIDI tools go on the selected MIDI track, or a new one. Returns the track used. */
std::shared_ptr<Track> addPluginToSelection (AppContext&, const PluginDescription&, bool isMidiTool);
/** Where addPluginToSelection would put it, for button labels ("Add to Vocal", "Add on new MIDI track"). */
String describeAddTarget (AppContext&, bool isInstrument, bool isMidiTool);
void showAddPluginMenu (AppContext&, Component& anchor, std::shared_ptr<Track>, int insertIndex);
void showPluginSlotMenu (AppContext&, Component& anchor, std::shared_ptr<Track>, std::shared_ptr<PluginSlot>);
void removePlugin (AppContext&, Track&, const std::shared_ptr<PluginSlot>&);
/** "Run Separately" on or off for a plug-in: swaps in a slot made the other way, settings kept (one undo step). */
void setRunSeparately (AppContext&, Track&, const std::shared_ptr<PluginSlot>&, bool separate);
void movePlugin (AppContext&, Track&, const std::shared_ptr<PluginSlot>&, int delta);

/** Track context menu (rename, colour, group, delete, ...). */
/** Opens at the anchor, or at `part` of it (in its own coordinates): a header the anchor draws itself. */
/** Deletes a track (not while it's recording) and says so. One undo step. */
void deleteTrack (AppContext&, std::shared_ptr<Track>);
/** A window that was in front has closed, and the keys go nowhere (to no component, or to the bare
    window around `content`): `content` should take them, or its shortcuts are dead until a click. */
bool keysGoNowhere (const Component& content);
void showTrackMenu (AppContext&, Component& anchor, std::shared_ptr<Track>, Rectangle<int> part = {});
/** Track menu > Duplicate Track: a copy just below it, selected (Edit::duplicateTrack). One undo step. */
std::shared_ptr<Track> duplicateTrack (AppContext&, int trackId);
/** Group context menu (rename, colour, arm all, collapse, ungroup). */
void showGroupMenu (AppContext&, Component& anchor, std::shared_ptr<TrackGroup>);
/** Opens the group's bus in the device panel, making it first if need be. */
void showGroupBus (AppContext&, std::shared_ptr<TrackGroup>);
void renameGroup (AppContext&, std::shared_ptr<TrackGroup>);
/** Groups the selected tracks (or just `fallback` if one or none is selected). */
void groupSelectedTracks (AppContext&, int fallbackTrackId);

/** Solo button behaviour: a plain click solos only this (clearing every other track and
    group solo); Cmd/Ctrl-click adds to or removes from the soloed set. Pass a track or a group. */
void toggleSolo (AppContext&, Track*, TrackGroup*);
void renameTrack (AppContext&, std::shared_ptr<Track>);
/** A clip on the arrangement or in a launch slot. */
void renameClip (AppContext&, int trackId, int clipId);

/** Asks for a line of text; calls back with the result only if confirmed. OK is greyed out while
    there's no text, unless it `mayBeEmpty`. */
void askForText (const String& title, const String& prompt, const String& initial, std::function<void (const String&)> onOk,
                 bool mayBeEmpty = false);

/** "Put on a Ring", for a clip's menu: an item for each of the song's rings (firstId + its track's id);
    nothing if there aren't any. */
void addRingsMenu (PopupMenu&, AppContext&, int firstId);
constexpr int kPutOnRing = 3000000;
/** Puts a clip on a ring, and says what happened or why it can't. */
bool putOnRing (AppContext&, int ringTrackId, const Clip&, bool fromArrangement);
} // namespace lathe
