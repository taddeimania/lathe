#pragma once

#include "../Model/GettingStarted.h"

namespace lathe
{
//==============================================================================
/** Help > Getting Started: the checklist in the corner of the main window (see
    Model/GettingStarted.h). Steps tick themselves off; Show Me points at the control for the
    next one; the arrow folds it to one line; x closes it for good (the Help menu brings it back). */
class GettingStartedCard : public Component, private ChangeListener
{
public:
    explicit GettingStartedCard (PropertiesFile&);
    ~GettingStartedCard() override;

    /** Show Me on a step: the main window points at that step's control. */
    std::function<void (const String& stepId)> onShowMe;
    /** Its size changed (folded, unfolded, a step ticked): the main window places it again. */
    std::function<void()> onLayoutChanged;

    /** Whether it should be on screen at all. */
    bool wanted() const   { return gettingstarted::isShown (settings); }
    /** The size it wants, folded or not. */
    Point<int> preferredSize() const;

    void paint (Graphics&) override;
    void resized() override;
    void mouseUp (const MouseEvent&) override;
    /** Catches up with the checklist now (it does by itself, a moment after a step ticks). */
    void refresh();

    static constexpr int width = 310;

private:
    void changeListenerCallback (ChangeBroadcaster*) override;
    Rectangle<int> rowBounds (int index) const;
    int rowHeight (int index) const;
    bool isNext (int index) const;

    PropertiesFile& settings;
    TextButton fold, close, doneButton { "Done" };
    OwnedArray<TextButton> showMe;   // one per step
};

//==============================================================================
/** A pulsing ring the main window draws around a control for a few seconds (Show Me). It covers
    the window but never takes a click. */
class Spotlight : public Component, private Timer
{
public:
    Spotlight();
    /** Rings `area` (in this component's coordinates) for a few seconds. */
    void point (Rectangle<int> area);
    void paint (Graphics&) override;

private:
    void timerCallback() override;
    Rectangle<int> target;
    uint32 started = 0;
};
} // namespace lathe
