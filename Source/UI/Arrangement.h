#pragma once

#include "Widgets.h"
#include "AutomationLane.h"
#include "TempoLane.h"
#include "../Model/MidiExport.h"

namespace lathe
{
struct JoinPlan;
/** Copies audio files into the project's Audio folder (converted if need be) on a background
    thread, in a progress window with Cancel. `done` gets one file per source (a missing one
    where it failed, with why in errors), on the message thread. */
void copyAudioIntoProject (AppContext&, const Array<File>&,
                           std::function<void (std::vector<File> imported, StringArray errors, bool cancelled)> done);

class ArrangementView : public Component,
                        public FileDragAndDropTarget,
                        public DragAndDropTarget,
                        private ScrollBar::Listener
{
public:
    explicit ArrangementView (AppContext&);
    ~ArrangementView() override;

    /** Re-reads the edit: rebuilds track headers if tracks changed, then repaints. */
    void refresh();
    /** Meters and the rest, ~30x a second (the playhead moves on the display's own refresh). */
    void tick();
    /** Where the playhead is drawn, in beats (Engine::getDisplayPlayheadBeats, never stepping
        back by a hair between blocks). */
    double drawnPlayheadBeats() const noexcept   { return playheadBeats; }

    void resized() override;
    void paint (Graphics&) override;

    // clip commands (keyboard shortcuts and menus). They act on every selected clip.
    bool deleteSelectedClip();
    void duplicateSelectedClip();
    void splitSelectedClip();
    /** Copies the selected clips (Cmd+C). Cut also removes them. */
    bool copySelectedClips();
    bool cutSelectedClips();
    /** Pastes at the start marker on the selected track (Cmd+V). Clips copied from
        several tracks keep their layout, going down from the selected track. */
    void pasteClips();
    /** Joins the selected clips on each track into one clip (Cmd+J). */
    void joinSelectedClips();
    void selectAllClips();
    /** Copies the selected clips into the Launch view: each track's go down its first free rows. */
    void copySelectedToSession();
    int numSelectedClips() const;
    bool canPaste() const   { return ! ctx.clipboard.empty() || ! ctx.rangeClipboard.empty(); }

    // range selection (docs/arranging.md, "Selecting a range"): drag across bars on one or more
    // tracks (on empty space or a clip's body); Shift extends it. With a range, Cut, Copy, Delete
    // and Split act on it, and Paste of a copied range goes to its start.
    bool hasRange() const noexcept   { return ! ctx.range.isEmpty(); }
    void clearRange();
    bool copyRange();
    bool cutRange();
    bool deleteRange();
    /** Pastes the range clipboard at the selected range's start (else the start marker), from its
        first track (else the selected track) down. */
    void pasteRange();
    /** Splits the clips in the range at its edges, so each piece can be moved on its own. */
    void splitAtRange();
    /** The range's menu: Cut, Copy, Paste, Delete, Split, and Bounce to a Drum Sampler pad or the
        Keys Sampler (a track that has one, or a new track). screenArea: where to show it. */
    void showRangeMenu (Rectangle<int> screenArea);
    /** "Bars 5-6 on Drums" for the menus and status. */
    String describeRange() const;
    /** One file of an import: the track it went on, or why it didn't. */
    struct ImportedFile
    {
        File source;
        int trackId = -1;   // -1: not imported (see error)
        String error;
    };
    /** Audio files: the first onto the audio track at trackIndex, the rest onto new tracks named
        after them, at atBeat. If the first would land on clips already there, it gets a new track
        just below instead, so nothing is cut. The files are copied (and converted if needed) into the project's
        Audio folder on a background thread, in a progress window naming each file, with Cancel;
        the clips go in afterwards, as one undo step, and then `then` gets one entry per file, in
        order (not called if the person cancels). `inBackground` false does it all before
        returning (the scripted screenshots). */
    void importFiles (const Array<File>&, int trackIndex, double atBeat,
                      std::function<void (const std::vector<ImportedFile>&)> then = {}, bool inBackground = true);
    /** MIDI files: onto the MIDI track at trackIndex as one clip each, else onto new MIDI tracks
        (one per part of the file). */
    void importMidiFiles (const Array<File>&, int trackIndex, double atBeat);
    /** Saves a .mid file: of the selected MIDI clips, or (selectedOnly false) of every MIDI track. */
    void exportMidi (bool selectedOnly);
    /** The selected MIDI clips as a .mid file in a temporary folder, for dragging out of Lathe;
        a non-existent File when none of the selected clips is MIDI. */
    File writeSelectedMidiForDrag();
    int numSelectedMidiClips() const;
    /** Convert to MIDI: finds the notes in an audio clip (and the other selected audio clips on its
        track) and puts them on a new MIDI track under it. `kind` is an audiotomidi::Kind. */
    void convertToMidi (int trackId, int clipId, int kind);
    /** View > Key Lane: the strip under the bar ruler that shows (and edits) the song's keys. */
    void setKeyLaneShown (bool);
    bool isKeyLaneShown() const noexcept   { return keyLaneShown; }
    /** View > Tempo Lane: the song's tempo over time, above the Key lane. A song with tempo changes
        shows it unless it was hidden in that song; others, only if asked for. */
    void setTempoLaneShown (bool);
    bool isTempoLaneShown() const;
    void zoom (double factor, float anchorX);
    void scrollToPlayhead();
    /** Shows a spot: scrolls to the track and beat, selects the track, moves the start marker there. */
    void reveal (int trackId, double beat);
    /** A small screen rectangle at a track and beat, for pointing a pop-up at. */
    Rectangle<int> screenAreaFor (int trackId, double beat) const;

    // FileDragAndDropTarget
    bool isInterestedInFileDrag (const StringArray&) override;
    void filesDropped (const StringArray&, int x, int y) override;

    // clips dragged here from the Launch view
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;

    // geometry shared with the inner components
    float beatToX (double beat) const noexcept       { return (float) ((beat - scrollBeats) * pxPerBeat); }
    double xToBeat (float x) const noexcept          { return scrollBeats + x / pxPerBeat; }
    double gridStep() const;
    double snap (double beat, bool bypass) const;
    /** Track index (into edit.tracks) at a y in lane coordinates, or -1 (group rows, empty space). */
    int trackIndexAtY (int laneY) const;
    /** Top of a track's row in lane coordinates; far off-screen if it's hidden in a collapsed group. */
    int trackTop (int index) const noexcept
    {
        return (index >= 0 && (size_t) index < trackTops.size() && trackTops[(size_t) index] >= 0)
                 ? trackTops[(size_t) index] - scrollY : -1000000;
    }
    bool isTrackShown (int index) const noexcept
    {
        return index >= 0 && (size_t) index < trackTops.size() && trackTops[(size_t) index] >= 0;
    }
    int contentBottom() const noexcept   { return contentHeight - scrollY; }

    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails&) override;

    AppContext& ctx;

private:
    void applyJoins (const std::vector<JoinPlan>&, const std::vector<File>& wavs, const std::vector<String>& errors);
    class Ruler;
    class KeyLane;
    class Lanes;
    class Header;
    class GroupHeader;
    friend class Ruler;
    friend class KeyLane;
    friend class Lanes;
    friend class Header;
    friend class GroupHeader;

    /** One row of the arrangement: a group's header, a track, or one of a track's (or a
        return's, or the master's) automation lanes. */
    struct Row
    {
        std::shared_ptr<TrackGroup> group;   // set for group header rows
        int trackIndex = -1;                 // set for track rows
        int y = 0, height = 0;
        std::shared_ptr<Track> laneTrack;    // set for automation lane rows
        AutoTarget laneTarget;
        int laneIndent = 0;
        bool isLane() const noexcept   { return laneTrack != nullptr; }
    };
    void addLaneRows (const std::shared_ptr<Track>&, int& y, int indent);
    void updateLaneViews();
    String laneSignature;
    OwnedArray<AutomationLaneView> laneViews;
    OwnedArray<AutomationLaneHeader> laneHeaders;
    void layoutRows();

    std::unique_ptr<FileChooser> midiChooser;
    /** The selected MIDI clips grouped by track, measured from the bar the first one starts in. */
    std::vector<midiexport::Item> selectedMidi (double& fromBeat, String& name) const;

    struct SelectedClip { std::shared_ptr<Track> track; int trackIndex = -1; Clip* clip = nullptr; };
    /** The selected clips that still exist, in track order then time order. */
    std::vector<SelectedClip> getSelectedClips() const;
    std::vector<Edit::SessionItem> gatherSelection (double& blockEnd, int& topTrack) const;
    /** Renders the range and loads it onto a sampler (Bounce to Drum Sampler / Keys Sampler), off
        the message thread with a progress bar, then one undo step. */
    void bounceRange (int trackId, bool newTrack, bool keys, int pad);
    /** Places copies at a beat, from a track index down. Returns how many couldn't be placed. */
    int placeClips (const std::vector<Edit::SessionItem>&, double atBeat, int topTrackIndex);

    // recording display
    bool wasRecording = false;
    /** Tracks the Launch view keeps off their arrangement: their clips are drawn greyed out. */
    std::set<int> offArrangement;
    // Launch clips dragged over the lanes: the track and bar they'd land on.
    int dropTrack = -1;
    double dropBeat = 0.0;
    bool dropFits = false;
    void updateDrop (const SourceDetails&);

    void scrollBarMoved (ScrollBar*, double newRangeStart) override;
    void updateScrollBars();
    String structureSignature() const;

    static constexpr int kGroupHeaderHeight = 30;
    static constexpr int kTrackKeyHeight = 15;
    double pxPerBeat = 24.0;
    double scrollBeats = 0.0;
    int scrollY = 0;
    float lastPlayheadX = -100.0f;
    double playheadBeats = 0.0;
    /** Moves the playhead: on every refresh of the display, so it glides rather than stepping in
        time with the 30 Hz tick and the audio blocks. */
    void updatePlayhead();
    std::unique_ptr<VBlankAttachment> vblank;

    std::unique_ptr<Ruler> ruler;
    std::unique_ptr<KeyLane> keyLane;
    OwnedArray<KeyLane> trackKeyStrips;   // on the tracks with keys of their own
    void updateTrackKeyStrips();
    bool keyLaneShown = true;
    std::unique_ptr<TempoLaneView> tempoLane;
    std::unique_ptr<TempoLaneHeader> tempoHeader;
    bool tempoLaneWanted = false;   // shown in songs without tempo changes
    int keyLaneTop() const          { return theme::rulerHeight + (isTempoLaneShown() ? TempoLaneView::kHeight : 0); }
    std::unique_ptr<Lanes> lanes;
    Component headerHolder;
    OwnedArray<Header> headers;                 // one per track, in edit.tracks order
    OwnedArray<GroupHeader> groupHeaders;
    std::vector<Row> rows;
    std::vector<int> trackTops;                 // by track index; -1 = hidden
    int contentHeight = 0;
    ScrollBar hbar { false }, vbar { true };
    TextButton addAudioButton { "+ Audio" }, addMidiButton { "+ MIDI" };
    String signature;
};
} // namespace lathe
