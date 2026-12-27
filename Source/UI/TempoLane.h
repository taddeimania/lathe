#pragma once

#include "Widgets.h"

namespace lathe
{
class ArrangementView;

//==============================================================================
/** The song's tempo over time (docs/automation.md, "The tempo lane"): one lane for the whole
    song, under the bar numbers, where it stays while the tracks scroll. It's edited like the
    lanes under a track, in BPM. A drag shows on the lane straight away; the song changes when
    it's let go, in one undo step, since audio that follows the tempo has to be stretched again. */
class TempoLaneView : public Component, public TooltipClient
{
public:
    TempoLaneView (ArrangementView&, AppContext&);

    static constexpr int kHeight = 54;

    void paint (Graphics&) override;
    void resized() override;
    void mouseMove (const MouseEvent&) override;
    void mouseExit (const MouseEvent&) override;
    void mouseDown (const MouseEvent&) override;
    void mouseDrag (const MouseEvent&) override;
    void mouseUp (const MouseEvent&) override;
    void mouseDoubleClick (const MouseEvent&) override;
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails&) override;
    bool keyPressed (const KeyPress&) override;
    String getTooltip() override;

    /** The song changed under it (undo, the assistant, another song). */
    void refresh();

private:
    /** What it shows: the song's lane, or while dragging, the lane as it will be. */
    const AutoLane& shown() const;
    /** The BPM at its bottom and top: the range the song uses, with room round it. */
    Range<double> bpmSpan() const;
    float yFor (double bpm) const;
    double bpmAt (float y) const;
    int pointAt (Point<float>) const;
    int segmentAt (double beat) const;
    /** Makes it the song's lane, as one undo step. */
    void apply (AutoLane);
    void deleteSelected();
    void showMenu (const MouseEvent&);
    /** Types a point's BPM in. */
    void editValue (int index);
    void closeEditor (bool keep);

    ArrangementView& owner;
    AppContext& ctx;
    std::set<int> selected;
    enum class Mode { none, pending, points, marquee, bend };
    Mode mode = Mode::none;
    AutoLane before, draft;
    std::set<int> dragging;
    int grabbed = -1, hover = -1;
    Point<float> downAt;
    Rectangle<float> marquee;
    Range<double> heldSpan;   // while dragging, so the lane doesn't zoom under the mouse
    std::unique_ptr<TextEditor> editor;
    int editing = -1;
};

/** Its header: the tempo at the playhead, on/off, and hide. */
class TempoLaneHeader : public Component
{
public:
    explicit TempoLaneHeader (AppContext&);
    std::function<void()> onHide;
    void tick();
    void paint (Graphics&) override;
    void resized() override;

private:
    AppContext& ctx;
    TextButton on { "On" }, hide { "x" };
    String valueText;
};
} // namespace lathe
