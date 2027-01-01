#pragma once

#include "Widgets.h"
#include "TransportBar.h"
#include "ControllerMaps.h"
#include "LoopLayout.h"

namespace lathe
{
/** The Loop view (docs/looper.md): the looper's rings, each with one button that records, closes, adds
    layers, undoes and stops; the Input they record; and a strip that shows when loops of different
    lengths come round together. It sends presses and releases to the engine, which works out what they
    mean (Engine::loopPress), and draws what the engine says each ring is doing. */
class LoopView : public Component,
                 private ScrollBar::Listener
{
public:
    explicit LoopView (AppContext&);
    ~LoopView() override;

    /** Re-reads the song. */
    void refresh();
    /** What the rings are doing, ~30x a second. */
    void tick();

    /** Keys 1 to 8 are the rings. True if this was one of them (and there's such a ring). */
    bool numberKeyPressed (const KeyPress&);
    /** A key was let go somewhere: the rings held by keys that aren't down any more are let go of. */
    void numberKeysChanged();
    /** Everything that's held is let go of (the view is going away). */
    void letGo();

    void paint (Graphics&) override;
    void resized() override;
    void visibilityChanged() override   { if (! isVisible()) letGo(); }
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails&) override;

private:
    class RingFace;
    class LayerChips;
    class RingCard;
    class InputColumn;
    class Strip;
    class SetUpCard;

    struct Held { KeyPress key; int trackId = -1; };
    void scrollBarMoved (ScrollBar*, double) override;
    void press (int trackId);
    void release (int trackId);
    /** The engine has the song as it is now, before a press or a button reaches it. */
    void prepare();
    /** One change to every ring's settings (an undo step). */
    void changeAll (const String& label, const std::function<void (Track&)>&);
    void setUp (int sourceTrackId, int channel, bool stereo);
    void addRing();
    /** One change, as an undo step, which the engine has before anything else happens. */
    void step (const String& label, const std::function<void()>&);
    /** The interface's sample rate, which a Free loop's length is counted in. */
    double getRate() const;
    void say (const String& s)   { if (ctx.showStatus) ctx.showStatus (s); }

    AppContext& ctx;
    Label startLabel, beginsLabel, afterLabel, note;
    ComboBox startBox, beginsBox, afterBox;
    TextButton addButton { "+ Ring" };
    Component holder;                      // clips the rings to the space beside the Input
    OwnedArray<RingCard> cards;
    std::unique_ptr<InputColumn> input;
    std::unique_ptr<Strip> strip;
    std::unique_ptr<SetUpCard> setUpCard;
    ScrollBar hbar { false }, vbar { true };
    std::vector<Held> held;
    String shownRings;                     // which tracks the cards are for
};
} // namespace lathe
