#pragma once

#include "Widgets.h"

namespace lathe
{
class ArrangementView;

//==============================================================================
// Automation in the UI (docs/automation.md): the lanes under a track in the arrangement, their
// headers, and the dot beside a control that shows its lane is playing it.
//==============================================================================
namespace autoui
{
    /** What the lane played last (the engine writes it), in the lane's units. */
    float playedValue (const Edit&, const Track&, const AutoTarget&);
    /** The value a control should show: what its lane plays while it's automated, else its own. */
    float shownValue (const Edit&, const Track&, const AutoTarget&);
    /** A control was moved by hand. If its lane is playing, the lane is overridden from here,
        and the control carries on from the value it showed (no jump). Returns whether it was. */
    bool takeOver (AppContext&, Track&, const AutoTarget&);
    /** Shows the track's lanes in the arrangement with this one among them. */
    void showLane (AppContext&, const std::shared_ptr<Track>&, const AutoTarget&);
    /** Turns the track's lanes on or off in the arrangement. Showing them for a track with none
        opens an empty Volume lane. */
    void toggleLanes (AppContext&, const std::shared_ptr<Track>&);
    /** Takes every point off a control's lane (an undo step). */
    void clearLane (AppContext&, const std::shared_ptr<Track>&, const AutoTarget&);
    /** A control's automation menu: Show Automation, Re-enable, Clear Automation. */
    void showControlMenu (AppContext&, Component& anchor, const std::shared_ptr<Track>&, const AutoTarget&);
    /** Which targets a track can have lanes for (sends to every return, for tracks). */
    std::vector<AutoTarget> targetsFor (const Edit&, const Track&);
    /** "bar 17.3": a beat as a bar and a beat in it. */
    String barText (const Edit&, double beat);
    /** Shows automation on Lathe's device panels (devices::automationHooks): a knob's dot, its
        click (re-enable or show the lane) and its right-click menu. Once, at startup. */
    void installDeviceHooks (AppContext&);
}

/** Right-click on a control (a fader, a pan or send knob) for its automation menu. The owner
    keeps it alive while the control exists. */
struct AutoMenuHook : public MouseListener
{
    AutoMenuHook (AppContext& c, Component& control, std::shared_ptr<Track> t, AutoTarget a)
        : ctx (c), comp (control), track (std::move (t)), target (std::move (a))   { comp.addMouseListener (this, false); }
    ~AutoMenuHook() override   { comp.removeMouseListener (this); }
    void mouseDown (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            autoui::showControlMenu (ctx, comp, track, target);
    }
    AppContext& ctx;
    Component& comp;
    std::shared_ptr<Track> track;
    AutoTarget target;
};

//==============================================================================
/** A small dot beside an automated control: filled while its lane plays it, a hollow ring
    while it's overridden (click it to re-enable). Hidden when there's no lane. */
class AutoDot : public Component, public SettableTooltipClient
{
public:
    AutoDot (AppContext&, std::shared_ptr<Track>, AutoTarget);
    void setTarget (std::shared_ptr<Track>, AutoTarget);
    /** Shows or hides it for the lane's state (call from a UI timer). */
    void refresh();
    void paint (Graphics&) override;
    void mouseUp (const MouseEvent&) override;

private:
    AppContext& ctx;
    std::shared_ptr<Track> track;
    AutoTarget target;
    int state = 0;   // 0 none, 1 playing, 2 overridden, 3 lane off
};

//==============================================================================
/** One lane under a track: its curve, drawn and edited (see docs/automation.md for the mouse). */
class AutomationLaneView : public Component
{
public:
    AutomationLaneView (ArrangementView&, AppContext&, std::shared_ptr<Track>, AutoTarget);

    const std::shared_ptr<Track> track;
    const AutoTarget target;

    void paint (Graphics&) override;
    void mouseMove (const MouseEvent&) override;
    void mouseExit (const MouseEvent&) override;
    void mouseDown (const MouseEvent&) override;
    void mouseDrag (const MouseEvent&) override;
    void mouseUp (const MouseEvent&) override;
    void mouseDoubleClick (const MouseEvent&) override;
    bool keyPressed (const KeyPress&) override;
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails&) override;

    /** Where a value sits, 0 (bottom) to 1 (top), and back. */
    float valueToFrac (float value) const;
    float fracToValue (float frac) const;

private:
    ArrangementView& owner;
    AppContext& ctx;

    AutoLane* lane() const;   // null until it has a lane (an empty lane row)
    float yFor (float value) const;
    int pointAt (Point<float>) const;
    int segmentAt (double beat) const;   // index of the point that starts the segment there, or -1
    void edited (bool settled);
    void showMenu (const MouseEvent&);
    void deleteSelected();
    String readout (double beat, float value) const;

    /** The LFO region under a point, and which part: 1 its left edge, 2 its right edge, 3 its
        tab (the strip along its top). -1 if none. */
    int lfoHit (Point<float>, int& part) const;
    Rectangle<float> lfoBounds (const LfoRegion&) const;
    void openLfoEditor (int index);
    /** "Add LFO" from the menu: over the selected range, or the bar under the mouse. */
    void addLfoAt (double beat);

    std::set<int> selected;
    std::optional<std::pair<double, double>> range;   // a time range picked with the marquee (beats)
    int lfoIndex = -1;
    LfoRegion lfoGrab;
    enum class Mode { none, pending, points, marquee, bend, lfoPending, lfoMove, lfoLeft, lfoRight };
    Mode mode = Mode::none;
    AutoLane before;                 // the lane as the drag found it
    std::set<int> dragging;
    int grabbed = -1;
    double grabBeat = 0.0;
    float grabValue = 0.0f;
    float bendStart = 0.0f;
    Point<float> downAt;
    Rectangle<float> marquee;
    int hover = -1;
    Point<float> hoverAt { -1.0f, -1.0f };
    bool showReadout = false;
};

//==============================================================================
/** A lane's header: what it drives (click to pick another), its value at the playhead, on/off,
    re-enable while overridden, and hide. */
class AutomationLaneHeader : public Component
{
public:
    AutomationLaneHeader (AppContext&, std::shared_ptr<Track>, AutoTarget, bool showTrackName, int indent);

    const std::shared_ptr<Track> track;
    const AutoTarget target;

    void tick();
    void paint (Graphics&) override;
    void resized() override;
    void mouseDown (const MouseEvent&) override;

private:
    AppContext& ctx;
    bool showTrackName;
    int indent;
    TextButton pick, on { "On" }, reenable, hide { "x" };
    String valueText;
    void showPicker();
    void update();
};

/** What the picker and the "+" do to the lanes shown under a track (also used by tests). */
namespace autoui
{
    /** Shows `to` in place of `from` under the track (hides `from`; an empty `from` goes). */
    void switchLane (Edit&, Track&, const AutoTarget& from, const AutoTarget& to);
    /** Adds a row for the next target that isn't shown yet. */
    void addLaneRow (Edit&, Track&);
    /** Hides a lane's row (an empty lane goes). The last row hidden hides the track's lanes. */
    void hideLane (Edit&, Track&, const AutoTarget&);

    // --- LFO regions (one undo step each; the assistant's set_lfo does the same)
    /** Adds an LFO region from `from` to `to` (beats) on the lane, making the lane if it has to
        (with a point holding the control's value, so the LFO rides on that). Returns its index. */
    int addLfo (Edit&, Track&, const AutoTarget&, double from, double to);
    /** A region's colour: one bright colour per shape. */
    Colour lfoColour (LfoShape);
    /** "Sine 1/8, 30%": what a region's tab says. */
    String lfoLabel (const LfoRegion&);
    /** Opens the LFO editor for a lane's region, pointing at screenArea. */
    void showLfoEditor (AppContext&, std::shared_ptr<Track>, const AutoTarget&, int index, Rectangle<int> screenArea);
}
} // namespace lathe
