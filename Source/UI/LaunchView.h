#pragma once

#include "Widgets.h"
#include "TransportBar.h"
#include "ControllerMaps.h"

namespace lathe
{
/** The Launch view (docs/launch.md): a grid of clips to launch. A column per track, a row per
    scene, scene launch buttons on the right. It draws what the engine says each track is doing
    (Engine::getSessionStatus), and edits the slots in the song (Model/Session.cpp). */
class LaunchView : public Component,
                    public DragAndDropTarget,
                    public FileDragAndDropTarget,
                    public TooltipClient,
                    public LearnSource,
                    private ScrollBar::Listener
{
public:
    explicit LaunchView (AppContext&);
    ~LaunchView() override;

    /** Re-reads the song. */
    void refresh();
    /** Learn mode: slots and scene buttons (by place in the session box), stop, arm, solo, mute, Stop All. */
    std::optional<control::LearnTarget> learnTargetAt (Point<int>, Rectangle<int>& area) override;
    /** Launch state, ~30x a second. */
    void tick();

    // The Edit menu's commands, on the selected slots.
    int numSelectedClips() const;
    bool canPaste() const   { return ! ctx.clipboard.empty(); }
    bool deleteSelected();
    bool copySelected();
    bool cutSelected();
    void paste();
    void duplicateSelected();
    void renameSelectedScene()   { renameScene (selectedScene); }
    void selectAll();
    /** Launches the selected slot (Enter). */
    void launchSelected();
    /** Scrolls to a slot and selects it. */
    void reveal (int trackId, int row);
    /** The input row over each track's footer (its input, MIDI channel and monitoring): the I/O button.
        Saved in the settings as "launchInputs". */
    bool areInputsShown() const noexcept   { return inputsShown; }
    void setInputsShown (bool on);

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
    String getTooltip() override;

    // clips dragged between slots, or from the arrangement
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;
    // audio and MIDI files from the Finder or Explorer
    bool isInterestedInFileDrag (const StringArray&) override;
    void fileDragMove (const StringArray&, int x, int y) override;
    void fileDragExit (const StringArray&) override;
    void filesDropped (const StringArray&, int x, int y) override;

private:
    struct Hit
    {
        enum Zone { none, trackHeader, launch, slot, stop, arm, solo, mute, sceneLaunch, scene, addScene, stopAll } zone = none;
        int track = -1, row = -1;
        bool operator== (const Hit& o) const noexcept   { return zone == o.zone && track == o.track && row == o.row; }
    };
    Hit hitTestAt (Point<int>) const;

    // geometry
    static constexpr int kToolbar = 32, kHeader = 40, kRow = 32, kLaunch = 24, kFooter = 56, kScenes = 160, kScroll = 10;
    static constexpr int kColumn = theme::stripWidth;
    /** The input row: an input picker (and a MIDI track's channel) over the monitoring buttons. */
    static constexpr int kInputs = 50;
    int inputsHeight() const   { return inputsShown ? kInputs : 0; }
    /** Where the input row is: between the grid and the footer, as wide as the grid. */
    Rectangle<int> inputsArea() const;
    void updateInputStrips();
    void layoutInputStrips();
    /** The rows on show: the song's scenes, or the 8 it gets when the session is first used. */
    int numRows() const;
    int numTracks() const   { return (int) ctx.edit.tracks.size(); }
    Rectangle<int> gridArea() const;
    int columnX (int track) const   { return track * kColumn - scrollX; }
    int rowY (int row) const        { return kToolbar + kHeader + row * kRow - scrollY; }
    Rectangle<int> cellBounds (int track, int row) const   { return { columnX (track), rowY (row), kColumn, kRow }; }
    Rectangle<int> footerButton (int track, Hit::Zone) const;
    void scrollBarMoved (ScrollBar*, double) override;
    void updateScrollBars();

    void paintCell (Graphics&, int track, int row, const Engine::SessionStatus&);
    void paintScene (Graphics&, int row);

    // what clicks do
    /** The scenes the grid shows are in the song, and the engine knows the song as it is now. */
    void prepare();
    void launch (int track, int row);
    void launchScene (int row);
    void openClip (int track, int row);
    void showSlotMenu (int track, int row);
    void showSceneMenu (int row);
    void renameScene (int row);
    void renameClip (int trackId, int row);
    void importFilesAt (const Array<File>&, int track, int row);
    void finished (const String& label, const String& status);

    AppContext& ctx;
    ScrollBar hbar { false }, vbar { true };
    ComboBox quantizeBox;
    Label quantizeLabel;
    Label recordingLabel;   // "Recording to the arrangement", while Record is on
    TextButton addAudioButton { "+ Audio" }, addMidiButton { "+ MIDI" };
    TextButton inputsButton { "I/O" };
    bool inputsShown = true;
    /** Holds the input strips, so a column scrolled past the grid is clipped. */
    Component inputsHolder;
    class InputStrip;
    OwnedArray<InputStrip> inputStrips;   // one per track, in track order
    int scrollX = 0, scrollY = 0;
    int selectedScene = -1;
    std::vector<Engine::SessionStatus> shown;   // what each column was last drawn as
    Hit hover, pressed;
    bool narrowOnUp = false, dragging = false;
    // where a drag would land
    int dropTrack = -1, dropRow = -1;
    bool dropFits = false, fileDrop = false;
};

/** Beside the bottom panel in the Launch view: how the selected launch clip launches and what follows it,
    with a sentence that says what it will do. Changes every selected launch clip. */
class LaunchPanel : public Component
{
public:
    explicit LaunchPanel (AppContext&);

    void refresh();
    void paint (Graphics&) override;
    void resized() override;

    static constexpr int width = 300;

private:
    Clip* clip() const;
    void change (const std::function<void (Clip&)>&);
    void showColourMenu();

    AppContext& ctx;
    Label title, launchLabel, lengthLabel, thenLabel, orLabel, chanceLabel, afterLabel, sentence;
    ComboBox quantize, thenBox, orBox, after;
    DragNumber length { 0.01, 64.0, 2, 0.05 }, thenRow { 1.0, 256.0, 0, 0.2 }, orRow { 1.0, 256.0, 0, 0.2 }, chance { 0.0, 100.0, 0, 1.0 };
    TextButton loop, colour { "Colour" };
};
} // namespace lathe
