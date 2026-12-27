#pragma once

#include "Widgets.h"
#include "../Model/DrumGrid.h"

namespace lathe
{
namespace devices { class DrumSampler; }

/** The Drum Sequencer: a MIDI clip's notes as a step grid, one row per drum. It edits the same
    notes as the piano roll (Model/DrumGrid.h), so switching between them loses nothing. On a
    Drum Sampler's track the rows are its 16 pads, named after their samples: click a row's name
    to hear it, its Pad button (or a double-click) to open the pad on the Drum Sampler, and drop a
    sample on a row to put it on that pad. */
class DrumSequencer : public Component,
                      public FileDragAndDropTarget,
                      private ScrollBar::Listener,
                      private Timer
{
public:
    explicit DrumSequencer (AppContext&);
    ~DrumSequencer() override;

    void setClip (int trackId, int clipId);
    bool hasClip() const     { return const_cast<DrumSequencer*> (this)->getClip() != nullptr; }
    int getClipId() const    { return clipId; }
    int getTrackId() const   { return trackId; }
    void refresh();
    void tick();
    /** Lights up a lane (a Drum Sampler pad's, by note) and scrolls to it. */
    void focusPitch (int pitch);
    /** Unmutes and unsolos every lane on every track (the editor closed or moved to another track). */
    void releaseLanes();

    std::function<void()> onClose;
    std::function<void (NoteView)> onViewChange;   // the view menu: Piano Roll

    void paint (Graphics&) override;
    void resized() override;
    void mouseDown (const MouseEvent&) override;
    void mouseDrag (const MouseEvent&) override;
    void mouseUp (const MouseEvent&) override;
    void mouseMove (const MouseEvent&) override;
    void mouseExit (const MouseEvent&) override;
    void mouseDoubleClick (const MouseEvent&) override;
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails&) override;
    bool keyPressed (const KeyPress&) override;

    bool isInterestedInFileDrag (const StringArray&) override;
    void fileDragMove (const StringArray&, int x, int y) override;
    void fileDragExit (const StringArray&) override;
    void filesDropped (const StringArray&, int x, int y) override;

    // For tests and the screenshots: the rows as they are now.
    const std::vector<drumgrid::Lane>& currentLanes() const   { return lanes; }
    double stepBeats() const;

private:
    Clip* getClip();
    std::shared_ptr<Track> getTrack() const;
    devices::DrumSampler* drumSampler() const;
    std::shared_ptr<PluginSlot> drumSamplerSlot() const;
    void scrollBarMoved (ScrollBar*, double) override;
    // Painting past the grid's edge scrolls it (timerCallback), and the drag carries on there.
    void timerCallback() override;
    Point<int> autoScrollSpeed() const;   // pixels per tick, x and y; zero when the mouse is inside
    std::unique_ptr<MouseEvent> lastDrag;
    void rebuildLanes();
    void layoutGrid();

    // geometry
    Rectangle<int> rulerArea() const;
    Rectangle<int> rowsArea() const;     // headers and cells
    Rectangle<int> gridArea() const;     // cells only
    Rectangle<int> velocityArea() const;
    int numSteps() const;
    float stepToX (int k) const;
    float beatToX (double beat) const;
    int xToStep (float x) const;
    int rowY (int lane) const;
    int yToLane (int y) const;
    Rectangle<int> muteBox (int lane) const;
    Rectangle<int> soloBox (int lane) const;
    Rectangle<int> padBox (int lane) const;   // the Pad button on a Drum Sampler's row
    Rectangle<int> diceBox (int lane) const;  // rolls a new part for the row
    Rectangle<int> lengthBox (int lane) const;   // the row's own length, in steps
    Rectangle<int> laneTab (bool chance) const;   // Velocity / Chance, on the lane at the bottom
    float velocityAtY (int y) const;

    // what clicking does
    void audition (int lane);
    void stopAudition();
    void blip (int pitch, float velocity);
    void showPadOnSampler (int lane);
    void showLaneMenu (int lane);
    void toggleMute (int lane, bool solo);
    void loadSample (int lane, const File&);
    void roll (int lane, drumgrid::Density);
    void showLengthMenu (int lane);
    /** Steps in a lane's own length, or 0 when it runs the whole clip. */
    int loopSteps (int pitch) const;
    void setLaneChance (int lane, float chance);
    void beginDragEdit();
    void showInfo (const String&);
    String positionName (int step) const;

    AppContext& ctx;
    int trackId = -1, clipId = -1;
    std::vector<drumgrid::Lane> lanes;
    String laneSignature;
    int focusedLane = 0;

    float cellW = 24.0f;
    int rowH = 22, scrollX = 0, scrollY = 0;
    static constexpr int nameLeft = 70;   // after M, S and the dice
    static constexpr int headerWidth = 240, toolbarHeight = 28, rulerHeight = 18, velocityHeight = 56;

    ComboBox viewBox, stepBox;
    TextButton hearButton { "Hear notes" }, closeButton { "Close" };
    Label title, info;
    ScrollBar hbar { false }, vbar { true };

    enum class Mode { none, paint, velocity, ruler, rulerPress, range, audition } mode = Mode::none;
    // A range of the clip (docs/arranging.md, "A range inside a clip"): drag along the ruler, on
    // the steps; Shift extends it. Cut, copy, paste, duplicate, delete and split act on it, and it
    // shares its clipboard with the piano roll (AppContext::noteRangeClipboard).
    double rangeFrom = 0.0, rangeTo = 0.0, rangeAnchor = 0.0;   // beats in the clip
    bool hasRange() const noexcept   { return rangeTo > rangeFrom + 1.0e-9; }
    void clearRange();
    void paintRange (Graphics&);
    /** Handles Cmd/Ctrl+X, C, V, D, E and Delete for the range (or a copied one). */
    bool rangeKey (const KeyPress&);
    double rulerBeat (float x) const;   // the step boundary nearest x, in beats, within the clip
    bool paintOn = true, dragChanged = false;
    bool chanceLane = false;   // the lane at the bottom sets chance, not velocity
    int paintLane = -1, lastPaintStep = -1, auditionPitch = -1, auditionTrack = -1, dropLane = -1;
    std::vector<Note> dragOriginal;
    float lastPlayheadX = -100.0f;
};
} // namespace lathe
