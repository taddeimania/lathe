#pragma once

#include "Widgets.h"
#include "ControllerMaps.h"

namespace lathe
{
/** Number you drag up/down to change, or double-click to type. */
class DragNumber : public Component, public SettableTooltipClient
{
public:
    DragNumber (double minValue, double maxValue, int decimals, double dragStep);

    void setValue (double v, bool notify);
    double getValue() const noexcept   { return value; }
    std::function<void (double)> onChange;
    String suffix;
    /** Shown in the accent colour: the number is on its way, and not true yet. */
    void setWaiting (bool on)   { if (on != waiting) { waiting = on; repaint(); } }

    void paint (Graphics&) override;
    void mouseDown (const MouseEvent&) override;
    void mouseDrag (const MouseEvent&) override;
    void mouseDoubleClick (const MouseEvent&) override;
    void resized() override;

private:
    double value = 0, minimum, maximum, step, dragStart = 0;
    int decimals;
    bool waiting = false;
    std::unique_ptr<TextEditor> editor;
};

class TransportIcon : public Button
{
public:
    enum class Shape { play, stop, record };
    TransportIcon (Shape s, Colour on);
    void paintButton (Graphics&, bool highlighted, bool down) override;
    void mouseDown (const MouseEvent&) override;
    void mouseUp (const MouseEvent&) override;

    /** Right-click (instead of pressing the button). */
    std::function<void()> onRightClick;
    /** A small number in the corner (the record button's count-in bars); 0 = none. */
    void setBadge (int n)   { if (n != badge) { badge = n; repaint(); } }

private:
    int badge = 0;
    Shape shape;
    Colour onColour;
};

/** What fills the middle of the window. */
enum class MainView { arrange, session, loops, mixer };

class TransportBar : public Component,
                     public DragAndDropTarget,
                     public LearnSource
{
public:
    explicit TransportBar (AppContext&);

    void refresh();     // called ~30x a second
    /** Record button / R key: arms the selected track if nothing is armed, then toggles recording. */
    void record();
    void resized() override;
    void paint (Graphics&) override;
    /** Learn mode: Play, Stop, Record, Loop, the metronome, Back to Arrangement. */
    std::optional<control::LearnTarget> learnTargetAt (Point<int> p, Rectangle<int>& area) override
    {
        using control::Action;
        for (auto [c, a, label] : { std::tuple<Component*, Action, const char*> { &playButton, Action::play, "play" }, { &stopButton, Action::stop, "stop" },
                                    { &recordButton, Action::record, "record" }, { &loopButton, Action::loop, "turn the loop on or off" },
                                    { &clickButton, Action::metronome, "turn the metronome on or off" },
                                    { &backToArrangement, Action::backToArrangement, "go back to the arrangement" } })
            if (c->isVisible() && c->getBounds().contains (p))
            {
                area = c->getBounds();
                return learn::simple (a, label);
            }
        return std::nullopt;
    }

    std::function<void (MainView)> onViewChange;
    std::function<void()> onOpenSettings;
    /** For Help > Getting Started's Show Me, which points at them. */
    Component& getPlayButton()      { return playButton; }
    Component& getStopButton()      { return stopButton; }
    Component& getRecordButton()    { return recordButton; }
    Component& getSettingsButton()  { return deviceButton; }
    void setView (MainView);
    /** The view whose button clips are being dragged over: held there for a moment, it opens. */
    std::optional<MainView> getDragOverView() const   { return dragOver; }
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override   { dragOver.reset(); }
    void itemDropped (const SourceDetails&) override    { dragOver.reset(); }

private:
    AppContext& ctx;
    TransportIcon playButton { TransportIcon::Shape::play, theme::accent };
    TransportIcon stopButton { TransportIcon::Shape::stop, theme::text };
    TransportIcon recordButton { TransportIcon::Shape::record, theme::record };
    TextButton clickButton, clickMenuButton, loopButton, followButton;
    /** Shown while any automation lane is overridden (a control was moved): puts them all back. */
    TextButton backToAutomation;
    /** Shown while any track plays the Launch view (or is kept off its arrangement by it). */
    TextButton backToArrangement { "Back to Arrangement" };
    std::optional<MainView> dragOver;
    void applyCountIn();
    /** The interface's name, rate and buffer, or one word when there's no room for them. */
    void updateDeviceButton();
    /** Metronome and count-in (from Click's arrow, or right-clicking record). */
    void showClickMenu (Component& target);
    DragNumber tempo { 20.0, 400.0, 2, 0.5 };
    DragNumber sigNum { 1.0, 32.0, 0, 0.2 }, sigDen { 1.0, 32.0, 0, 0.2 };
    Label position, time;
    TextButton arrangeButton { "Arrange" }, sessionButton { "Launch" }, loopsButton { "Looper" }, mixButton { "Mix" }, notesButton { "Comments" };
    Label cpu;
    TextButton deviceButton;
    int refreshCounter = 0;
    bool showingRecording = false;
};
} // namespace lathe
