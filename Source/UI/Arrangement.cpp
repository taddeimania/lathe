#include "Arrangement.h"
#include "Notes.h"
#include "../Engine/ClipJoin.h"
#include "../Engine/Stretch.h"
#include "ClipTempoPitch.h"
#include "../Model/MidiImport.h"
#include "../Model/AudioToMidi.h"
#include "../Devices/Sampler.h"
#include "../Devices/KeysSampler.h"
#include "../Engine/Bounce.h"
#include <set>

namespace lathe
{
//==============================================================================
// Track header (left column)
//==============================================================================
class ArrangementView::Header : public Component, public TooltipClient
{
public:
    Header (ArrangementView& o, std::shared_ptr<Track> t)
        : track (std::move (t)), ctx (o.ctx), meter (track), volumeDot (o.ctx, track, AutoTarget::volume())
    {
        name.setFont (theme::font (13.0f));
        name.setColour (Label::textColourId, theme::text);
        // Double-click the name to rename it in place (Return to keep, Escape to cancel).
        name.setEditable (false, false, false);
        name.setInterceptsMouseClicks (false, false);
        name.onTextChange = [this]
        {
            if (name.getText().trim().isNotEmpty() && name.getText().trim() != track->name)
            {
                track->name = name.getText().trim();
                ctx.edit.changed();
            }
        };
        // Don't touch the text here: on Return, JUCE hides the editor before it reports
        // the new text, so resetting it now would throw the rename away.
        name.onEditorHide = [this] { name.setInterceptsMouseClicks (false, false); };
        addAndMakeVisible (name);

        styleToggle (arm, "", theme::record, "Arm for recording");
        styleToggle (solo, "S", theme::solo, "Solo");
        styleToggle (mute, "M", theme::mute, "Mute");
        arm.onClick = [this] { track->arm = ! track->arm.load(); ctx.edit.touched(); };
        solo.onClick = [this] { toggleSolo (ctx, track.get(), nullptr); };
        mute.onClick = [this]
        {
            autoui::takeOver (ctx, *track, AutoTarget::mute());   // a mute lane: the button takes over
            track->mute = ! track->mute.load();
            ctx.edit.touched();
        };
        for (auto* b : { &arm, &solo, &mute })
            addAndMakeVisible (b);

        styleToggle (lanesButton, "A", theme::accent, "Show the automation lanes under the track: volume, pan, mute and sends");
        lanesButton.onClick = [this] { autoui::toggleLanes (ctx, track); };
        addAndMakeVisible (lanesButton);
        addChildComponent (volumeDot);

        input.setTooltip (track->isMidi() ? "MIDI input" : "Audio input: your interface, or another track (to record an instrument with its effects)");
        input.onChange = [this]
        {
            if (track->isMidi())
                applyMidiInput (input, *track, ctx.engine.getMidiInputNames());
            else
                applyAudioInput (input, *track);
            ctx.edit.changed();
        };
        addAndMakeVisible (input);
        if (track->isMidi())
        {
            inputChannel.onPick = [this] (int ch)
            {
                track->midiInputChannel = ch;
                ctx.edit.changed();
            };
            addAndMakeVisible (inputChannel);
        }

        volume.setSliderStyle (Slider::LinearHorizontal);
        volume.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
        volume.setRange (0.0, 1.0);
        volume.setDoubleClickReturnValue (true, theme::dbToFaderPos (0.0f));
        volume.setPopupDisplayEnabled (true, true, nullptr);
        volume.setWantsKeyboardFocus (false);
        volume.textFromValueFunction = [] (double v) { return theme::formatDb (theme::faderPosToDb ((float) v)) + " dB"; };
        volume.setColour (Slider::trackColourId, theme::textDim);
        volume.onValueChange = [this]
        {
            autoui::takeOver (ctx, *track, AutoTarget::volume());   // moving it overrides a volume lane
            track->volumeDb = theme::faderPosToDb ((float) volume.getValue());
            ctx.edit.adjusted();
        };
        volumeMenu = std::make_unique<AutoMenuHook> (ctx, volume, track, AutoTarget::volume());
        volume.setTooltip ("Volume");
        volume.setScrollWheelEnabled (false);   // the wheel scrolls the track list
        addAndMakeVisible (volume);

        addAndMakeVisible (meter);
        update();
    }

    void update()
    {
        name.setText (track->name, dontSendNotification);
        arm.setToggleState (track->arm.load(), dontSendNotification);
        solo.setToggleState (track->solo.load(), dontSendNotification);
        follow();
        bool hasLanes = false;
        for (auto& l : track->automation)
            hasLanes = hasLanes || l.hasContent() || ! l.isKnown();
        lanesButton.setToggleState (track->showAutomation, dontSendNotification);
        lanesButton.setColour (TextButton::textColourOffId, hasLanes ? track->colour.brighter (0.5f) : theme::text);
        updateMutedLook();
        resized();

        // Refill the input list only when the choices could have changed.
        const auto key = track->isMidi() ? midiInputKey (ctx.edit, *track, ctx.engine.getMidiInputNames())
                                         : audioInputKey (ctx.edit, *track, ctx.engine.getInputChannelNames().size());
        if (key != inputKey)
        {
            inputKey = key;
            if (track->isMidi())
                fillMidiInputs (input, ctx.edit, *track, ctx.engine.getMidiInputNames());
            else
                fillAudioInputs (input, ctx.edit, *track, ctx.engine.getInputChannelNames().size());
        }
        if (track->isMidi())
            inputChannel.show (*track);
        repaint();
    }

    void tick()
    {
        meter.tick();
        follow();
    }

    /** The volume and mute show what their lanes play, while they do. */
    void follow()
    {
        const float pos = theme::dbToFaderPos (autoui::shownValue (ctx.edit, *track, AutoTarget::volume()));
        if (! volume.isMouseButtonDown() && ! exactlyEqual ((float) volume.getValue(), pos))
            volume.setValue (pos, dontSendNotification);
        mute.setToggleState (autoui::shownValue (ctx.edit, *track, AutoTarget::mute()) >= 0.5f, dontSendNotification);
        volume.setColour (Slider::trackColourId, ctx.edit.isAutomated (*track, AutoTarget::volume()) ? track->colour.brighter (0.3f) : theme::textDim);
        const bool dotWas = volumeDot.isVisible();
        volumeDot.refresh();
        if (dotWas != volumeDot.isVisible())
            resized();
    }

    int indent() const   { return ctx.edit.findGroup (track->groupId) != nullptr ? 8 : 0; }

    void paint (Graphics& g) override
    {
        g.fillAll (ctx.isSelected (track->id) ? theme::headerSel : theme::header);

        const int x = indent();
        if (auto group = ctx.edit.findGroup (track->groupId))
        {
            g.setColour (group->colour.withAlpha (0.55f));
            g.fillRect (0, 0, 4, getHeight());
        }
        g.setColour (track->colour);
        g.fillRect (x, 0, 5, getHeight());
        g.setColour (theme::border);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
        g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());

        // tiny kind tag so audio and MIDI tracks are told apart at a glance (or, on a song shared
        // so you push only some tracks, which ones are yours)
        g.setFont (theme::font (10.5f));
        if (ctx.isYourTrack (track->id))
        {
            g.setColour (theme::accent);
            g.drawText ("Yours", x + 12, getHeight() - 17, 40, 12, Justification::centredLeft);
        }
        else
        {
            g.setColour (theme::textDim);
            g.drawText (track->isMidi() ? "MIDI" : "AUDIO", x + 12, getHeight() - 17, 40, 12, Justification::centredLeft);
        }
    }

    void paintOverChildren (Graphics& g) override
    {
        auto a = arm.getBounds().toFloat().withSizeKeepingCentre (9.0f, 9.0f);
        g.setColour (track->arm.load() ? theme::textDark : theme::record.withSaturation (0.45f));
        g.fillEllipse (a);

        if (ctx.isLocalOnly (track->id))
        {
            g.setColour (theme::window.withAlpha (0.62f));
            g.fillRect (getLocalBounds());
        }
        else if (ctx.isYourTrack (track->id))
        {
            g.setColour (theme::accent);
            g.drawRect (getLocalBounds().withTrimmedBottom (1), 2);
        }
    }

    String getTooltip() override
    {
        if (ctx.isLocalOnly (track->id))
            return "Not yours to push: change it if you like, but it stays on this computer. You push "
                   + ctx.pushTrackNames + ".";
        if (ctx.isYourTrack (track->id))
            return "Your track: Cloud > Push sends this (and only what the owner shared with you).";
        return {};
    }

    void resized() override
    {
        auto r = getLocalBounds().withTrimmedLeft (10 + indent()).withTrimmedRight (12).reduced (0, 5);
        meter.setBounds (getWidth() - 10, 5, 6, getHeight() - 11);

        auto row1 = r.removeFromTop (22);
        mute.setBounds (row1.removeFromRight (22));
        row1.removeFromRight (2);
        solo.setBounds (row1.removeFromRight (22));
        row1.removeFromRight (2);
        arm.setBounds (row1.removeFromRight (22));
        row1.removeFromRight (2);
        lanesButton.setBounds (row1.removeFromRight (22));
        row1.removeFromRight (6);
        name.setBounds (row1);

        r.removeFromTop (5);
        auto row2 = r.removeFromTop (20).withTrimmedLeft (40);
        volume.setBounds (row2.removeFromRight (70));
        volumeDot.setBounds (row2.removeFromRight (12));
        row2.removeFromRight (2);
        if (track->isMidi())
        {
            inputChannel.setBounds (row2.removeFromRight (34));
            row2.removeFromRight (2);
        }
        input.setBounds (row2);
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (! ctx.isSelected (track->id))
                ctx.selectTrack (track->id);
            showTrackMenu (ctx, *this, track);
        }
        else if (e.mods.isShiftDown())
            ctx.extendSelection (track->id, true);
        else if (e.mods.isCommandDown())
            ctx.extendSelection (track->id, false);
        else
            ctx.selectTrack (track->id);
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        if (name.getBounds().expanded (4).contains (e.getPosition()))
            MessageManager::callAsync ([safe = Component::SafePointer<Header> (this)] { if (safe != nullptr) safe->startRename(); });
    }

    void startRename()
    {
        name.setInterceptsMouseClicks (true, true);
        name.showEditor();
        if (auto* editor = name.getCurrentTextEditor())
        {
            editor->setFont (theme::font (13.0f));
            editor->selectAll();
        }
    }

    void updateMutedLook()
    {
        name.setColour (Label::textColourId, ctx.edit.isEffectivelyMuted (*track) ? theme::textDim : theme::text);
    }

    std::shared_ptr<Track> track;

private:
    AppContext& ctx;
    Label name;
    TextButton arm, solo, mute, lanesButton;
    ComboBox input;
    MidiInputChannelButton inputChannel;
    Slider volume;
    LevelMeter meter;
    AutoDot volumeDot;
    std::unique_ptr<AutoMenuHook> volumeMenu;
    String inputKey;
};

//==============================================================================
// Group header: collapse, name, and arm / solo / mute for every member
//==============================================================================
class ArrangementView::GroupHeader : public Component
{
public:
    GroupHeader (ArrangementView& o, std::shared_ptr<TrackGroup> g)
        : group (std::move (g)), ctx (o.ctx)
    {
        name.setFont (theme::font (13.0f, true));
        name.setEditable (false, false, false);
        name.setInterceptsMouseClicks (false, false);
        name.onTextChange = [this]
        {
            ctx.edit.renameGroup (group->id, name.getText());
        };
        // Don't touch the text here: on Return, JUCE hides the editor before it reports
        // the new text, so resetting it now would throw the rename away.
        name.onEditorHide = [this] { name.setInterceptsMouseClicks (false, false); };
        addAndMakeVisible (name);

        styleToggle (arm, "", theme::record, "Arm / disarm every track in the group");
        styleToggle (solo, "S", theme::solo, "Solo the whole group");
        styleToggle (mute, "M", theme::mute, "Mute the whole group");
        fx.setButtonText ("FX");
        fx.setWantsKeyboardFocus (false);
        fx.onClick = [this] { showGroupBus (ctx, group); };
        addAndMakeVisible (fx);
        arm.onClick = [this] { ctx.edit.toggleGroupArm (group->id); };
        solo.onClick = [this] { toggleSolo (ctx, nullptr, group.get()); };
        mute.onClick = [this] { group->mute = ! group->mute.load(); ctx.edit.touched(); };
        for (auto* b : { &arm, &solo, &mute })
            addAndMakeVisible (b);
        update();
    }

    void update()
    {
        name.setText (group->name, dontSendNotification);
        arm.setToggleState (ctx.edit.isGroupArmed (group->id), dontSendNotification);
        solo.setToggleState (group->solo.load(), dontSendNotification);
        mute.setToggleState (group->mute.load(), dontSendNotification);
        const auto bus = ctx.edit.findGroupBus (group->id);
        fx.setToggleState (bus != nullptr, dontSendNotification);
        fx.setTooltip (bus != nullptr ? "Show \"" + bus->name + "\": the group's plug-ins, EQ and fader"
                                      : String ("Add plug-ins to the whole group (makes a group bus every track plays through)"));
        repaint();
    }

    void paint (Graphics& g) override
    {
        bool allSelected = true;
        const auto members = ctx.edit.groupMembers (group->id);
        for (auto& t : members)
            allSelected = allSelected && ctx.isSelected (t->id);

        g.fillAll (allSelected && ! members.empty() ? theme::headerSel : theme::panelRaised);
        g.setColour (group->colour);
        g.fillRect (0, 0, 4, getHeight());
        g.setColour (theme::border);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
        g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());

        // disclosure triangle
        auto t = disclosureArea().toFloat().withSizeKeepingCentre (8.0f, 8.0f);
        Path p;
        if (group->collapsed)
            p.addTriangle (t.getX() + 1.0f, t.getY(), t.getX() + 1.0f, t.getBottom(), t.getRight(), t.getCentreY());
        else
            p.addTriangle (t.getX(), t.getY() + 1.0f, t.getRight(), t.getY() + 1.0f, t.getCentreX(), t.getBottom());
        g.setColour (theme::text);
        g.fillPath (p);

        // member count, shown in the gap between the name and the buttons
        g.setColour (theme::textDim);
        g.setFont (theme::font (11.0f));
        g.drawText (String ((int) members.size()) + (members.size() == 1 ? " track" : " tracks"),
                    name.getBounds().withLeft (name.getX() + nameTextWidth() + 8).withRight (fx.getX() - 4),
                    Justification::centredLeft, true);
    }

    void paintOverChildren (Graphics& g) override
    {
        auto a = arm.getBounds().toFloat().withSizeKeepingCentre (9.0f, 9.0f);
        g.setColour (arm.getToggleState() ? theme::textDark : theme::record.withSaturation (0.45f));
        g.fillEllipse (a);
    }

    void resized() override
    {
        auto r = getLocalBounds().withTrimmedLeft (8).withTrimmedRight (12).reduced (0, 4);
        r.removeFromLeft (disclosureArea().getWidth());
        mute.setBounds (r.removeFromRight (22));
        r.removeFromRight (2);
        solo.setBounds (r.removeFromRight (22));
        r.removeFromRight (2);
        arm.setBounds (r.removeFromRight (22));
        r.removeFromRight (2);
        fx.setBounds (r.removeFromRight (28));
        r.removeFromRight (6);
        name.setBounds (r);
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (disclosureArea().contains (e.getPosition()) && ! e.mods.isPopupMenu())
        {
            group->collapsed = ! group->collapsed;
            ctx.edit.changed();
            return;
        }

        // Clicking the group selects all of its tracks.
        const auto members = ctx.edit.groupMembers (group->id);
        if (! members.empty())
        {
            ctx.selectTrack (members.front()->id);
            for (auto& t : members)
                ctx.selection.trackIds.insert (t->id);
            ctx.selection.picked = AppContext::Selection::Picked::group;
            ctx.selection.groupId = group->id;
            if (ctx.selectionChanged)
                ctx.selectionChanged();
        }

        if (e.mods.isPopupMenu())
            showGroupMenu (ctx, *this, group);
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        if (name.getBounds().expanded (4).contains (e.getPosition()))
            MessageManager::callAsync ([safe = Component::SafePointer<GroupHeader> (this)]
            {
                if (safe == nullptr)
                    return;
                safe->name.setInterceptsMouseClicks (true, true);
                safe->name.showEditor();
                if (auto* editor = safe->name.getCurrentTextEditor())
                    editor->selectAll();
            });
    }

    std::shared_ptr<TrackGroup> group;

private:
    Rectangle<int> disclosureArea() const   { return { 8, 0, 18, getHeight() }; }
    int nameTextWidth() const               { return GlyphArrangement::getStringWidthInt (name.getFont(), group->name); }

    AppContext& ctx;
    Label name;
    TextButton arm, solo, mute, fx;
};

//==============================================================================
// Ruler: bar numbers, loop brace, click to place the start marker
//==============================================================================
class ArrangementView::Ruler : public Component
{
public:
    explicit Ruler (ArrangementView& o) : owner (o) {}

    void paint (Graphics& g) override
    {
        auto& edit = owner.ctx.edit;
        g.fillAll (theme::panel);

        const int loopH = 9;
        // The loop strip, a shade darker so it reads as its own lane.
        g.setColour (theme::window);
        g.fillRect (0, 0, getWidth(), loopLane);
        // loop brace: a solid bar when on, a thin bracket when off
        {
            const float x1 = owner.beatToX (edit.loopStart), x2 = owner.beatToX (edit.loopEnd);
            if (edit.loopEnabled)
            {
                g.setColour (theme::accent.withAlpha (0.85f));
                g.fillRect (Rectangle<float> (x1, 1.0f, x2 - x1, (float) loopH - 2.0f));
            }
            else
            {
                g.setColour (theme::textDim.withAlpha (0.6f));
                g.fillRect (Rectangle<float> (x1, 2.0f, x2 - x1, 1.0f));
                g.fillRect (Rectangle<float> (x1, 2.0f, 1.0f, (float) loopH - 4.0f));
                g.fillRect (Rectangle<float> (x2 - 1.0f, 2.0f, 1.0f, (float) loopH - 4.0f));
            }
        }

        const double barLen = edit.beatsPerBar();
        const double firstBeat = owner.xToBeat (0.0f);
        const double lastBeat = owner.xToBeat ((float) getWidth());

        // Label every bar, or every 2/4/8... when zoomed out.
        int barStep = 1;
        while (barStep * barLen * owner.pxPerBeat < 44.0)
            barStep *= 2;

        g.setFont (theme::font (11.5f));
        const int firstBar = jmax (0, (int) std::floor (firstBeat / barLen));
        for (int bar = firstBar; bar * barLen <= lastBeat; ++bar)
        {
            const float x = owner.beatToX (bar * barLen);
            const bool labelled = (bar % barStep) == 0;
            g.setColour (labelled ? theme::textDim : theme::gridBar);
            g.drawVerticalLine (roundToInt (x), labelled ? (float) loopH + 2.0f : (float) getHeight() - 6.0f, (float) getHeight());
            if (labelled)
            {
                g.setColour (theme::text);
                g.drawText (String (bar + 1), roundToInt (x) + 3, loopH, 40, getHeight() - loopH, Justification::centredLeft);
            }
        }

        // start marker
        const float mx = owner.beatToX (edit.insertMarker);
        Path tri;
        tri.addTriangle (mx - 5.0f, (float) getHeight() - 8.0f, mx + 5.0f, (float) getHeight() - 8.0f, mx, (float) getHeight());
        g.setColour (theme::text);
        g.fillPath (tri);

        g.setColour (theme::border);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    }

    // The loop strip only changes the loop when it's dragged. A plain click anywhere on the ruler,
    // strip included, places the start marker, so a click a little too high costs nothing.
    void mouseMove (const MouseEvent& e) override
    {
        switch (e.y < loopLane ? hitLoop ((float) e.x) : LoopDrag::none)
        {
            case LoopDrag::start: case LoopDrag::end: setMouseCursor (MouseCursor::LeftRightResizeCursor); break;
            case LoopDrag::move:   setMouseCursor (MouseCursor::DraggingHandCursor); break;
            case LoopDrag::create: setMouseCursor (MouseCursor::IBeamCursor); break;
            case LoopDrag::none:   setMouseCursor (MouseCursor::NormalCursor); break;
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        auto& edit = owner.ctx.edit;
        const double beat = owner.snap (owner.xToBeat ((float) e.x), e.mods.isAltDown());

        if (e.y < loopLane)
        {
            loopDrag = hitLoop ((float) e.x);
            grabStart = edit.loopStart;
            grabEnd = edit.loopEnd;
            grabBeat = beat;
            return;
        }

        loopDrag = LoopDrag::none;
        placeMarker (e);
    }

    void mouseDrag (const MouseEvent& e) override
    {
        auto& edit = owner.ctx.edit;
        const double beat = owner.snap (owner.xToBeat ((float) e.x), e.mods.isAltDown());
        const double minLen = owner.gridStep();

        if (loopDrag != LoopDrag::none && ! e.mouseWasDraggedSinceMouseDown())
            return;   // not a drag yet: it may still be a click

        if (loopDrag == LoopDrag::create)
        {
            // Drawing a new loop from where the drag started.
            loopDrag = LoopDrag::end;
            grabStart = grabEnd = grabBeat;
        }

        switch (loopDrag)
        {
            case LoopDrag::start: edit.loopStart = jlimit (0.0, edit.loopEnd - minLen, beat); break;
            case LoopDrag::end:
                if (beat >= grabStart) { edit.loopStart = grabStart; edit.loopEnd = jmax (grabStart + minLen, beat); }
                else                   { edit.loopStart = jmax (0.0, beat); edit.loopEnd = grabStart + minLen; }
                break;
            case LoopDrag::move:
            {
                const double delta = jmax (-grabStart, beat - grabBeat);
                edit.loopStart = grabStart + delta;
                edit.loopEnd = grabEnd + delta;
                break;
            }
            case LoopDrag::none:
            case LoopDrag::create:
                placeMarker (e);
                return;
        }
        owner.repaint();
    }

    void mouseUp (const MouseEvent& e) override
    {
        if (loopDrag != LoopDrag::none && ! e.mouseWasDraggedSinceMouseDown())
        {
            // A click in the loop strip: the start marker goes there, the loop stays as it was.
            loopDrag = LoopDrag::none;
            placeMarker (e);
            return;
        }
        if (loopDrag != LoopDrag::none)
        {
            auto& edit = owner.ctx.edit;
            if (edit.loopEnd - edit.loopStart < 0.01)
                edit.loopEnd = edit.loopStart + edit.beatsPerBar();
            edit.loopEnabled = true;
            edit.changed();
        }
        loopDrag = LoopDrag::none;
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        if (e.y < loopLane)
        {
            owner.ctx.edit.loopEnabled = ! owner.ctx.edit.loopEnabled;
            owner.ctx.edit.changed();
        }
    }

private:
    void placeMarker (const MouseEvent& e)
    {
        auto& edit = owner.ctx.edit;
        // Lets go of the range, as a click in a lane does, so Paste goes to the marker: on the
        // range's first track (drawing a range over a clip doesn't select its track).
        if (owner.hasRange())
        {
            if (const auto ranged = edit.rangeTracks (owner.ctx.range); ! ranged.empty())
                owner.ctx.selectTrack (ranged.front()->id);
            owner.clearRange();
        }
        edit.insertMarker = jmax (0.0, owner.snap (owner.xToBeat ((float) e.x), e.mods.isAltDown()));
        owner.ctx.engine.seekTo (edit.insertMarker);
        edit.sendChangeMessage();
        owner.repaint();
    }

    enum class LoopDrag { none, start, end, move, create };

    /** What a drag from x in the loop strip would do. */
    LoopDrag hitLoop (float x) const
    {
        auto& edit = owner.ctx.edit;
        const float x1 = owner.beatToX (edit.loopStart), x2 = owner.beatToX (edit.loopEnd);
        if (std::abs (x - x1) < 6.0f) return LoopDrag::start;
        if (std::abs (x - x2) < 6.0f) return LoopDrag::end;
        if (x > x1 && x < x2)         return LoopDrag::move;
        return LoopDrag::create;
    }

    static constexpr int loopLane = 10;
    ArrangementView& owner;
    LoopDrag loopDrag = LoopDrag::none;
    double grabStart = 0, grabEnd = 0, grabBeat = 0;
};

//==============================================================================
// The key lane: one block per key change, from where it starts to the next. Click a block to
// change its root or scale, add a key change, or remove it; drag a block's left edge to move it.
//==============================================================================
class ArrangementView::KeyLane : public Component, public TooltipClient
{
public:
    /** The song's lane, or (track set) a strip on a track that has keys of its own. */
    explicit KeyLane (ArrangementView& o, std::shared_ptr<Track> t = nullptr) : owner (o), track (std::move (t))
    {
        setOpaque (track == nullptr);
    }

    std::shared_ptr<Track> getTrack() const   { return track; }

    // A track's strip lets clicks through before its first key change (the clips are there).
    bool hitTest (int x, int y) override
    {
        if (track == nullptr)
            return Component::hitTest (x, y);
        return ! track->keys.empty() && (float) x >= owner.beatToX (track->keys.front().beat) - 5.0f;
    }

    void paint (Graphics& g) override
    {
        if (track == nullptr)
            g.fillAll (theme::window);

        const auto& list = lane();
        for (size_t i = 0; i < list.size(); ++i)
        {
            const auto& k = list[i];
            const float x1 = owner.beatToX (k.beat);
            const float x2 = i + 1 < list.size() ? owner.beatToX (list[i + 1].beat) : (float) getWidth() + 10.0f;
            if (x2 < 0.0f || x1 > (float) getWidth())
                continue;
            auto block = Rectangle<float> (x1, track != nullptr ? 1.0f : 2.0f, x2 - x1,
                                           (float) getHeight() - (track != nullptr ? 2.0f : 4.0f)).reduced (0.5f, 0.0f);
            const auto colour = theme::keyColour (k.root);
            g.setColour (colour.withAlpha (dragging == (int) i ? 1.0f : 0.8f));
            g.fillRoundedRectangle (block, 3.0f);

            // The name stays in view while the block's start is scrolled off to the left.
            auto textArea = block.withLeft (jmax (block.getX(), 0.0f)).reduced (5.0f, 0.0f);
            const auto full = keys::keyName (k), brief = keys::shortName (k.root, k.scale);
            g.setFont (theme::font (track != nullptr ? 10.5f : 11.5f, true));
            g.setColour (theme::textOn (colour));
            const bool fits = GlyphArrangement::getStringWidth (g.getCurrentFont(), full) < textArea.getWidth();
            g.drawText (fits ? full : brief, textArea, Justification::centredLeft, true);
        }

        if (track != nullptr)
            return;
        if (list.empty())
        {
            g.setColour (theme::textDim);
            g.setFont (theme::font (11.0f));
            g.drawText ("Click to set the song's key", getLocalBounds().reduced (6, 0), Justification::centredLeft);
        }

        g.setColour (theme::border);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    }

    String getTooltip() override
    {
        if (track != nullptr)
            return "\"" + track->name + "\"'s own key (before its first key change, it follows the song's). "
                   "Click to change it; drag the start of a key change to move it.";
        return "The song's key, for Play Along (View > Play Along). Click to change it or add a key change; "
               "drag the start of a key change to move it.";
    }

    void mouseMove (const MouseEvent& e) override
    {
        setMouseCursor (edgeAt ((float) e.x) >= 0 ? MouseCursor::LeftRightResizeCursor : MouseCursor::PointingHandCursor);
    }

    void mouseDown (const MouseEvent& e) override
    {
        dragging = e.mods.isPopupMenu() ? -1 : edgeAt ((float) e.x);
        if (dragging >= 0)
            owner.ctx.edit.commitUndoStep();
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (dragging < 0 || ! e.mouseWasDraggedSinceMouseDown())
            return;
        auto& list = lane();
        if ((size_t) dragging >= list.size())
            return;
        const double step = owner.gridStep();
        const double lo = dragging > 0 ? list[(size_t) dragging - 1].beat + step : 0.0;
        const double hi = (size_t) dragging + 1 < list.size() ? list[(size_t) dragging + 1].beat - step : 1.0e9;
        list[(size_t) dragging].beat = jlimit (lo, jmax (lo, hi), owner.snap (owner.xToBeat ((float) e.x), e.mods.isAltDown()));
        repaint();
    }

    void mouseUp (const MouseEvent& e) override
    {
        const int was = dragging;
        dragging = -1;
        if (was >= 0 && e.mouseWasDraggedSinceMouseDown())
        {
            owner.ctx.edit.touched();
            repaint();
            return;
        }
        showMenu (e);
    }

private:
    std::vector<KeyChange>& lane() const   { return track != nullptr ? track->keys : owner.ctx.edit.keys; }

    /** The key change whose start is under x (to drag it), or -1. */
    int edgeAt (float x) const
    {
        auto& list = lane();
        for (size_t i = 0; i < list.size(); ++i)
            if (std::abs (owner.beatToX (list[i].beat) - x) < 5.0f)
                return (int) i;
        return -1;
    }

    // Menu ids: change root 100+root, change scale 200+scale, add 1000 + root*16 + scale, remove 2.
    static PopupMenu keyPicker (int base)
    {
        PopupMenu roots;
        for (int r = 0; r < 12; ++r)
        {
            PopupMenu scales;
            for (size_t s = 0; s < keys::allScales().size(); ++s)
                scales.addItem (base + r * 16 + (int) s, keys::keyName (r, keys::allScales()[s]));
            const auto a = keys::noteName (r, false), b = keys::noteName (r, true);
            roots.addSubMenu (a == b ? a : a + " / " + b, scales, true, nullptr, false, 0);
        }
        return roots;
    }

    void showMenu (const MouseEvent& e)
    {
        auto& edit = owner.ctx.edit;
        const double barLen = edit.beatsPerBar();
        // Key changes go on a bar (Alt: on the grid instead).
        const double beat = e.mods.isAltDown() ? owner.snap (owner.xToBeat ((float) e.x), false)
                                               : jmax (0.0, std::floor (owner.xToBeat ((float) e.x) / barLen + 1.0e-6) * barLen);
        auto barWords = [barLen] (double b) { return String (b / barLen + 1.0, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); };

        const auto* current = keys::at (lane(), owner.xToBeat ((float) e.x));
        PopupMenu m;
        if (current != nullptr)
        {
            const double at = current->beat;
            m.addSectionHeader (keys::keyName (*current) + ", from bar " + barWords (at));
            PopupMenu roots, scales;
            for (int r = 0; r < 12; ++r)
                roots.addItem (100 + r, keys::noteName (r, keys::usesFlats (r, current->scale)), true, r == current->root);
            for (size_t s = 0; s < keys::allScales().size(); ++s)
                scales.addItem (200 + (int) s, keys::scaleName (keys::allScales()[s]), true, keys::allScales()[s] == current->scale);
            m.addSubMenu ("Root", roots);
            m.addSubMenu ("Scale", scales);
            m.addSeparator();
            if (std::abs (beat - at) > 1.0e-6)
                m.addSubMenu ("Change key at bar " + barWords (beat), keyPicker (1000));
            m.addItem (2, "Remove this key change");
            if (track != nullptr)
                m.addItem (3, "Follow the song's key");
        }
        else
        {
            m.addSectionHeader ("Key from bar " + barWords (beat));
            const auto picker = keyPicker (1000);
            PopupMenu::MenuItemIterator it (picker);
            while (it.next())
                m.addItem (it.getItem());
        }

        const double at = current != nullptr ? current->beat : -1.0;
        Component::SafePointer<KeyLane> self (this);
        auto* edPtr = &edit;
        auto t = track;
        m.showMenuAsync (PopupMenu::Options().withTargetScreenArea ({ e.getScreenX(), e.getScreenY(), 1, 1 }),
                         [self, edPtr, t, beat, at] (int r)
        {
            if (r == 0)
                return;
            auto& ed = *edPtr;
            ed.commitUndoStep();
            auto& list = t != nullptr ? t->keys : ed.keys;
            const auto* k = at >= 0.0 ? keys::at (list, at) : nullptr;
            if (r == 3)                     ed.replaceKeys ({}, 0.0, -1.0, t.get());
            else if (r == 2)                ed.removeKey (at, t.get());
            else if (r >= 1000)             ed.setKey ({ beat, (r - 1000) / 16, keys::allScales()[(size_t) ((r - 1000) % 16)] }, t.get());
            else if (k != nullptr && r >= 200) { auto c = *k; c.scale = keys::allScales()[(size_t) (r - 200)]; ed.setKey (c, t.get()); }
            else if (k != nullptr && r >= 100) { auto c = *k; c.root = r - 100; ed.setKey (c, t.get()); }
            if (self != nullptr)
                self->repaint();
        });
    }

    ArrangementView& owner;
    std::shared_ptr<Track> track;
    int dragging = -1;
};

//==============================================================================
// Lanes: grid, clips, playhead
//==============================================================================
class ArrangementView::Lanes : public Component, public TooltipClient, private ChangeListener, private Timer
{
public:
    explicit Lanes (ArrangementView& o) : owner (o), ctx (o.ctx)
    {
        setWantsKeyboardFocus (true);
        ctx.pool.getStretches().addChangeListener (this);   // "Stretching..." on clips as their renders go
    }

    ~Lanes() override
    {
        ctx.pool.getStretches().removeChangeListener (this);
        for (auto* t : watchedThumbs)
            t->removeChangeListener (this);
    }

    void paint (Graphics& g) override
    {
        auto& edit = ctx.edit;
        const auto clip = g.getClipBounds();
        const double step = owner.gridStep();
        const double barLen = edit.beatsPerBar();
        const double first = std::floor (owner.xToBeat ((float) clip.getX()) / step) * step;
        const double last = owner.xToBeat ((float) clip.getRight());

        g.fillAll (theme::lane);

        // rows
        int stripe = 0;
        for (auto& row : owner.rows)
        {
            const int y = row.y - owner.scrollY;
            if (y > clip.getBottom() || y + row.height < clip.getY())
            {
                ++stripe;
                continue;
            }

            if (row.group != nullptr)
            {
                // group row: a band in the group's colour
                g.setColour (theme::panel.interpolatedWith (row.group->colour, 0.10f));
                g.fillRect (clip.getX(), y, clip.getWidth(), row.height);
                continue;
            }
            if (row.isLane())
                continue;   // an automation lane draws itself

            g.setColour ((stripe++ % 2) ? theme::laneAlt : theme::lane);
            g.fillRect (clip.getX(), y, clip.getWidth(), row.height);
            if (ctx.isSelected (edit.tracks[(size_t) row.trackIndex]->id))
            {
                g.setColour (Colours::white.withAlpha (0.025f));
                g.fillRect (clip.getX(), y, clip.getWidth(), row.height);
            }
        }

        const int contentBottom = owner.contentBottom();

        // loop region shading
        if (edit.loopEnabled)
        {
            const float x1 = owner.beatToX (edit.loopStart), x2 = owner.beatToX (edit.loopEnd);
            g.setColour (theme::accent.withAlpha (0.05f));
            g.fillRect (Rectangle<float> (x1, 0.0f, x2 - x1, (float) contentBottom));
        }

        // grid
        for (double b = first; b <= last; b += step)
        {
            const float x = owner.beatToX (b);
            const bool isBar = std::abs (std::remainder (b, barLen)) < 1.0e-6;
            const bool isBeat = std::abs (std::remainder (b, 1.0)) < 1.0e-6;
            g.setColour (isBar ? theme::gridBar : isBeat ? theme::gridBeat : theme::gridFine);
            g.drawVerticalLine (roundToInt (x), 0.0f, (float) contentBottom);
        }

        g.setColour (theme::border);
        for (auto& row : owner.rows)
            g.drawHorizontalLine (row.y + row.height - owner.scrollY - 1, 0.0f, (float) getWidth());

        // empty area below the tracks
        if (contentBottom < getHeight())
        {
            g.setColour (theme::window);
            g.fillRect (0, contentBottom, getWidth(), getHeight() - contentBottom);
            if (edit.tracks.empty())
            {
                g.setColour (theme::textDim);
                g.setFont (theme::font (14.0f));
                g.drawText ("Add a track with the buttons on the left, or drop audio files here.",
                            getLocalBounds().withTop (contentBottom).withHeight (80), Justification::centred);
            }
        }

        // clips
        for (int i = 0; i < (int) edit.tracks.size(); ++i)
        {
            if (! owner.isTrackShown (i))
                continue;
            auto& t = *edit.tracks[(size_t) i];
            const int y = owner.trackTop (i);
            if (y > clip.getBottom() || y + theme::trackHeight < clip.getY())
                continue;

            for (auto& c : t.clips)
            {
                auto r = clipBounds (i, c);
                if (r.getRight() < (float) clip.getX() || r.getX() > (float) clip.getRight())
                    continue;
                drawClip (g, t, c, r);
            }
        }

        // A track playing the Launch view: its arrangement is silent until Back to Arrangement.
        for (int i = 0; i < (int) edit.tracks.size(); ++i)
            if (owner.isTrackShown (i) && owner.offArrangement.count (edit.tracks[(size_t) i]->id) > 0)
            {
                g.setColour (theme::lane.withAlpha (0.72f));
                g.fillRect (clip.getX(), owner.trackTop (i), clip.getWidth(), theme::trackHeight - 1);
            }

        // Launch clips dragged over: where they'd land.
        if (owner.dropTrack >= 0 && ctx.clipDrag != nullptr)
        {
            int onTrack = -1;
            double at = owner.dropBeat;
            for (auto& item : ctx.clipDrag->items)   // by track, then row
            {
                if (item.trackOffset != onTrack)
                    at = owner.dropBeat;
                onTrack = item.trackOffset;
                const int index = owner.dropTrack + item.trackOffset;
                if (owner.isTrackShown (index))
                {
                    const auto r = Rectangle<float> (owner.beatToX (at), (float) owner.trackTop (index) + 1.0f,
                                                     (float) (item.clip.length * owner.pxPerBeat), (float) theme::trackHeight - 3.0f);
                    const auto colour = owner.dropFits ? theme::accent : theme::record;
                    g.setColour (colour.withAlpha (0.25f));
                    g.fillRect (r);
                    g.setColour (colour);
                    g.drawRect (r, 1.5f);
                }
                at += item.clip.length;
            }
        }

        // Shared so you push only some tracks: yours stand out, the rest is dimmed (you can still
        // change it, but it stays on this computer).
        if (ctx.isPushLimited())
            for (int i = 0; i < (int) edit.tracks.size(); ++i)
            {
                if (! owner.isTrackShown (i))
                    continue;
                const auto row = Rectangle<int> (clip.getX(), owner.trackTop (i), clip.getWidth(), theme::trackHeight - 1);
                if (ctx.isLocalOnly (edit.tracks[(size_t) i]->id))
                {
                    g.setColour (theme::window.withAlpha (0.62f));
                    g.fillRect (row);
                }
                else
                {
                    g.setColour (theme::accent.withAlpha (0.06f));
                    g.fillRect (row);
                    g.setColour (theme::accent.withAlpha (0.75f));
                    g.fillRect (row.withHeight (2));
                    g.fillRect (row.withY (row.getBottom() - 2).withHeight (2));
                }
            }

        // what's being recorded right now: a red clip growing on each armed track
        const bool recording = ctx.engine.isRecording() && ctx.engine.isPlaying();
        if (recording)
        {
            // (The engine records straight through, ignoring the loop.)
            const double from = ctx.engine.recordStartBeats.load();
            const double to = owner.drawnPlayheadBeats();   // up to the line, which glides
            for (int i = 0; i < (int) edit.tracks.size(); ++i)
            {
                auto& t = *edit.tracks[(size_t) i];
                if (! owner.isTrackShown (i) || ! t.holdsClips() || ! t.arm.load() || to <= from)
                    continue;
                const float x1 = owner.beatToX (from), x2 = owner.beatToX (to);
                drawRecordingClip (g, { x1, (float) owner.trackTop (i) + 1.0f, jmax (2.0f, x2 - x1), (float) theme::trackHeight - 3.0f });
            }
        }

        // notes left on tracks
        for (auto& mark : noteMarks())
            drawNoteMark (g, mark);

        // the range selection, over the clips it holds
        if (! ctx.range.isEmpty())
        {
            const float x1 = owner.beatToX (ctx.range.from), x2 = owner.beatToX (ctx.range.to);
            for (int i = 0; i < (int) edit.tracks.size(); ++i)
            {
                if (! owner.isTrackShown (i) || ctx.range.trackIds.count (edit.tracks[(size_t) i]->id) == 0)
                    continue;
                const Rectangle<float> r (x1, (float) owner.trackTop (i), jmax (1.0f, x2 - x1), (float) theme::trackHeight - 1.0f);
                g.setColour (theme::accent.withAlpha (0.22f));
                g.fillRect (r);
                g.setColour (theme::accent.withAlpha (0.9f));
                g.fillRect (r.withWidth (1.5f));
                g.fillRect (r.withX (r.getRight() - 1.5f).withWidth (1.5f));
            }
        }

        // start marker and playhead
        g.setColour (theme::text.withAlpha (0.35f));
        g.drawVerticalLine (roundToInt (owner.beatToX (edit.insertMarker)), 0.0f, (float) contentBottom);

        if (ctx.engine.isPlaying())
        {
            const float w = recording ? 2.0f : 1.5f;
            g.setColour (recording ? theme::record : theme::accent);
            g.fillRect (Rectangle<float> (owner.beatToX (owner.drawnPlayheadBeats()) - w * 0.5f, 0.0f, w, (float) contentBottom));
        }
    }

    void drawRecordingClip (Graphics& g, Rectangle<float> r)
    {
        const auto outline = r;
        g.setColour (theme::record.withAlpha (0.16f));
        g.fillRect (r);
        auto titleBar = r.removeFromTop (14.0f);
        g.setColour (theme::record);
        g.fillRect (titleBar);
        g.setColour (Colours::white);
        g.setFont (theme::font (11.0f));
        auto text = titleBar.reduced (4.0f, 0.0f);
        if (text.getWidth() > 12.0f)
        {
            g.fillEllipse (text.removeFromLeft (7.0f).withSizeKeepingCentre (6.0f, 6.0f));
            text.removeFromLeft (4.0f);
            g.drawText ("Recording", text, Justification::centredLeft, true);
        }
        g.setColour (theme::record);
        g.drawRect (outline, 1.5f);
    }

    /** Starts drawing a range at the pointer (on the track at trackIndex), or with Shift and a
        range already there, extends that one to the pointer. */
    void startRange (const MouseEvent& e, int trackIndex)
    {
        const double beat = jmax (0.0, owner.snap (owner.xToBeat (e.position.x), e.mods.isAltDown()));
        drag.mode = Drag::range;
        drag.pointer = e.position;
        drag.noSnap = e.mods.isAltDown();
        drag.lastTrack = trackIndex;
        const auto& r = ctx.range;
        if (e.mods.isShiftDown() && ! r.isEmpty())
        {
            // Keep the far edge and the far track; move the near ones to the pointer.
            drag.anchorBeat = std::abs (beat - r.from) < std::abs (beat - r.to) ? r.to : r.from;
            int lo = -1, hi = -1;
            for (int i = 0; i < (int) ctx.edit.tracks.size(); ++i)
                if (r.trackIds.count (ctx.edit.tracks[(size_t) i]->id) > 0)
                {
                    lo = lo < 0 ? i : lo;
                    hi = i;
                }
            drag.anchorTrack = lo < 0 ? trackIndex : std::abs (trackIndex - lo) > std::abs (trackIndex - hi) ? lo : hi;
            drag.started = true;
            updateRange();
            return;
        }
        drag.anchorBeat = beat;
        drag.anchorTrack = trackIndex;
        if (! r.isEmpty())
            ctx.setRange ({});
    }

    /** The range from where the drag started (a snapped beat and a track) to the pointer. */
    void updateRange()
    {
        const auto pointer = drag.pointer;
        const int over = owner.trackIndexAtY (roundToInt (jlimit (0.0f, (float) getHeight() - 1.0f, pointer.y)));
        if (over >= 0 && owner.isTrackShown (over))
            drag.lastTrack = over;
        const double beat = jmax (0.0, owner.snap (owner.xToBeat (jlimit (0.0f, (float) getWidth(), pointer.x)), drag.noSnap));
        Edit::TimeRange r;
        r.from = jmin (drag.anchorBeat, beat);
        r.to = jmax (drag.anchorBeat, beat);
        for (int i = jmin (drag.anchorTrack, drag.lastTrack); i <= jmax (drag.anchorTrack, drag.lastTrack); ++i)
            if (owner.isTrackShown (i) && ctx.edit.tracks[(size_t) i]->holdsClips())
                r.trackIds.insert (ctx.edit.tracks[(size_t) i]->id);
        if (! (r == ctx.range))
            ctx.setRange (r);
        repaint();
    }

    /** Is a point (track and beat) inside the selected range? */
    bool inRange (int trackIndex, double beat) const
    {
        const auto& r = ctx.range;
        return ! r.isEmpty() && isPositiveAndBelow (trackIndex, (int) ctx.edit.tracks.size())
            && r.trackIds.count (ctx.edit.tracks[(size_t) trackIndex]->id) > 0 && beat >= r.from && beat < r.to;
    }

    /** A clip's title bar: dragging there moves it (the body under it draws a range). */
    bool onTitleBar (int trackIndex, int clipId, Point<float> p) const
    {
        if (auto* clip = ctx.edit.tracks[(size_t) trackIndex]->findClip (clipId))
            return p.y < clipBounds (trackIndex, *clip).getY() + 14.0f;
        return false;
    }

    /** How fast to scroll (pixels a second, x and y) for a pointer near or past the edges while
        drawing a box: nothing in the middle, faster the further out it goes. */
    Point<float> edgeSpeed (Point<float> p) const
    {
        constexpr float zone = 32.0f;
        auto speed = [] (float into) { return into <= 0.0f ? 0.0f : jlimit (60.0f, 2400.0f, into * 18.0f); };
        const float w = (float) getWidth(), h = (float) getHeight();
        return { p.x > w - zone ? speed (p.x - (w - zone)) : p.x < zone ? -speed (zone - p.x) : 0.0f,
                 p.y > h - zone ? speed (p.y - (h - zone)) : p.y < zone ? -speed (zone - p.y) : 0.0f };
    }

    void timerCallback() override
    {
        if (drag.mode != Drag::range)
        {
            stopTimer();
            return;
        }
        const auto v = edgeSpeed (drag.pointer);
        if (v.isOrigin())
        {
            stopTimer();
            return;
        }
        const double dt = 1.0 / 60.0;
        const auto beforeBeats = owner.scrollBeats;
        const auto beforeY = owner.scrollY;
        if (v.x != 0.0f)
            owner.hbar.setCurrentRangeStart (jmax (0.0, owner.hbar.getCurrentRangeStart() + v.x * dt / owner.pxPerBeat));
        if (v.y != 0.0f)
            owner.vbar.setCurrentRangeStart (jmax (0.0, owner.vbar.getCurrentRangeStart() + v.y * dt));
        if (! exactlyEqual (beforeBeats, owner.scrollBeats) || beforeY != owner.scrollY)
            updateRange();
    }

    /** Moves every clip in drag.group by what the pointer moved: in time by the grabbed clip's
        snapped move (never before the song's start), and across tracks by the same number of
        tracks, if every clip would land on a track of its own kind. */
    void moveGroup (const MouseEvent& e)
    {
        const bool noSnap = e.mods.isAltDown();
        const double beat = owner.xToBeat ((float) e.x);
        double grabbedStart = jmax (0.0, drag.original.start + (beat - drag.grabBeat));
        if (! noSnap)
            grabbedStart = jmax (0.0, owner.snap (grabbedStart, false));
        double delta = grabbedStart - drag.original.start;
        for (auto& g : drag.group)
            delta = jmax (delta, -g.original.start);

        // Across tracks: the same number of tracks for every clip, or none.
        int trackDelta = 0;
        const int over = owner.trackIndexAtY (e.y);
        if (over >= 0)
        {
            trackDelta = over - drag.grabTrackIndex;
            for (auto& g : drag.group)
            {
                const int to = g.originalTrackIndex + trackDelta;
                if (! owner.isTrackShown (to) || ctx.edit.tracks[(size_t) to]->kind != ctx.edit.tracks[(size_t) g.originalTrackIndex]->kind)
                {
                    trackDelta = 0;
                    break;
                }
            }
        }

        std::set<std::pair<int, int>> selection;
        for (auto& g : drag.group)
        {
            auto from = ctx.edit.tracks[(size_t) g.trackIndex];
            const int toIndex = g.originalTrackIndex + trackDelta;
            auto to = ctx.edit.tracks[(size_t) toIndex];
            const int at = from->indexOfClip (g.clipId);
            if (at < 0)
                continue;
            if (to != from)
            {
                Clip c = from->clips[(size_t) at];
                from->clips.erase (from->clips.begin() + at);
                to->clips.push_back (c);
                g.trackIndex = toIndex;
            }
            if (auto* c = to->findClip (g.clipId))
            {
                Clip moved = g.original;   // from where it started, so its length there comes back exactly
                ctx.edit.moveClip (moved, g.original.start + delta);
                c->start = moved.start;
                c->length = moved.length;
            }
            selection.insert ({ to->id, g.clipId });
        }
        ctx.setClipSelection (selection);
    }

    /** Undoes what a drag has moved so far: the clips are where they were when it started. */
    void putMovedClipsBack()
    {
        if (drag.started)
        {
            auto putBack = [this] (int clipId, int originalTrackIndexOrId, bool isIndex, const Clip& original)
            {
                for (auto& t : ctx.edit.tracks)
                {
                    const int at = t->indexOfClip (clipId);
                    if (at >= 0)
                        t->clips.erase (t->clips.begin() + at);
                }
                auto home = isIndex ? ctx.edit.tracks[(size_t) originalTrackIndexOrId] : ctx.edit.findTrack (originalTrackIndexOrId);
                if (home != nullptr)
                    home->clips.push_back (original);
            };
            if (drag.group.empty())
                putBack (drag.clipId, drag.originalTrackId, false, drag.original);
            else
                for (auto& g : drag.group)
                    putBack (g.clipId, g.originalTrackIndex, true, g.original);
            if (drag.group.empty())
                ctx.selectClip (drag.originalTrackId, drag.clipId);
            else
            {
                std::set<std::pair<int, int>> selection;
                for (auto& g : drag.group)
                    selection.insert ({ ctx.edit.tracks[(size_t) g.originalTrackIndex]->id, g.clipId });
                ctx.setClipSelection (selection);
            }
        }
    }

    /** Clips dragged up out of the arrangement, towards the transport's Session button: they go
        back where they were, and copies come along to drop on a slot. Holding them over the
        button shows the Launch view (MainComponent). */
    bool dragTowardsSession (const MouseEvent& e)
    {
        auto* top = getTopLevelComponent();
        auto* container = DragAndDropContainer::findParentDragContainerFor (this);
        if (container == nullptr || top == nullptr || e.getEventRelativeTo (&owner).y >= -6
            || ! top->getLocalBounds().contains (e.getEventRelativeTo (top).getPosition()))
            return false;
        putMovedClipsBack();
        auto moving = std::make_shared<ClipDrag>();
        moving->items = ctx.edit.arrangementItems (ctx.selection.clips, moving->topTrack);
        for (auto& i : moving->items)
            if (i.clip.id == drag.clipId)
            {
                moving->grabTrack = i.trackOffset;
                moving->grabRow = i.rowOffset;
            }
        const auto colour = ctx.edit.findTrack (drag.originalTrackId) != nullptr ? ctx.edit.findTrack (drag.originalTrackId)->colour : theme::accent;
        const auto name = drag.original.name;
        drag = {};
        owner.repaint();
        if (moving->items.empty())
            return true;
        ctx.clipDrag = moving;

        Image image (Image::ARGB, theme::stripWidth, 30, true);
        {
            Graphics g (image);
            g.setColour (colour);
            g.fillRoundedRectangle (image.getBounds().toFloat().reduced (1.0f), 3.0f);
            g.setColour (theme::textOn (colour));
            g.setFont (theme::font (12.0f));
            g.drawText (moving->items.size() == 1 ? name : String ((int) moving->items.size()) + " clips", image.getBounds().reduced (8, 0), Justification::centredLeft, true);
        }
        const Point<int> offset (-20, -15);
        container->startDragging (ClipDrag::description, this, ScaledImage (image), false, &offset, &e.source);
        return true;
    }

    /** MIDI clips dragged out of Lathe's window (to the Finder or Explorer, or another program):
        they go back where they were and leave as a .mid file instead. */
    bool dragOutOfWindow (const MouseEvent& e)
    {
        auto* top = getTopLevelComponent();
        if (top == nullptr || top->getLocalBounds().contains (e.getEventRelativeTo (top).getPosition()))
            return false;
        if (drag.original.kind != ClipKind::midi)
            return false;

        putMovedClipsBack();   // dragging out copies, it doesn't move

        drag = {};
        owner.repaint();
        const auto file = owner.writeSelectedMidiForDrag();
        if (file.existsAsFile())
            DragAndDropContainer::performExternalDragDropOfFiles ({ file.getFullPathName() }, false, this);
        return true;
    }

    /** Clears [start, end) on a track, leaving the clips in `keep` alone (clearRange keeps only one). */
    void clearAroundExcept (Track& t, double start, double end, const std::set<int>& keep)
    {
        // Set the kept clips aside, clear, put them back.
        std::vector<Clip> aside;
        for (int i = (int) t.clips.size() - 1; i >= 0; --i)
            if (keep.count (t.clips[(size_t) i].id) > 0)
            {
                aside.push_back (t.clips[(size_t) i]);
                t.clips.erase (t.clips.begin() + i);
            }
        ctx.edit.clearRange (t, start, end, -1);
        for (auto& c : aside)
            t.clips.push_back (c);
    }

    Rectangle<float> clipBounds (int trackIndex, const Clip& c) const
    {
        const float x1 = owner.beatToX (c.start), x2 = owner.beatToX (c.end());
        return { x1, (float) owner.trackTop (trackIndex) + 1.0f, jmax (2.0f, x2 - x1), (float) theme::trackHeight - 3.0f };
    }

    void drawClip (Graphics& g, Track& t, const Clip& c, Rectangle<float> r)
    {
        const bool selected = ctx.isClipSelected (c.id);
        const auto colour = t.colour;
        const auto outline = r;

        g.setColour (colour.darker (1.6f));
        g.fillRect (r);

        auto titleBar = r.removeFromTop (14.0f);
        g.setColour (colour);
        g.fillRect (titleBar);
        g.setColour (theme::textOn (colour));   // light text on a dark track colour
        g.setFont (theme::font (11.0f));
        auto nameArea = titleBar.reduced (4.0f, 0.0f);
        // Tempo and pitch, at the right of the title bar when there's room: "160 > 143  -3 st".
        if (const auto badge = tempoPitchBadge (ctx.edit, c); badge.isNotEmpty())
        {
            const float w = GlyphArrangement::getStringWidth (g.getCurrentFont(), badge) + 6.0f;
            if (nameArea.getWidth() > w + 40.0f)
                g.drawText (badge, nameArea.removeFromRight (w), Justification::centredRight, false);
        }
        g.drawText (c.name, nameArea, Justification::centredLeft, true);

        auto body = r.reduced (0.0f, 2.0f);
        if (c.kind == ClipKind::audio)
        {
            auto& thumb = ctx.pool.getThumbnail (c.file);
            if (watchedThumbs.insert (&thumb).second)
                thumb.addChangeListener (this);

            auto src = ctx.pool.get (c.file);
            const double sr = src != nullptr ? src->sampleRate : ctx.edit.sampleRate;
            const double startSec = (double) c.sourceOffset / jmax (1.0, sr);
            // In the file's own seconds: a clip that follows the song's tempo covers more or less
            // of its file than its length at the song's tempo.
            const auto fileMap = ctx.edit.clipMap (c, sr);
            const double lenSec = fileMap.secondsBetween (c.start, c.end());

            g.setColour (colour.brighter (0.2f));
            if (thumb.getTotalLength() > 0.0)
            {
                const float gain = Decibels::decibelsToGain (c.gainDb);
                auto drawWave = [&] (Rectangle<int> area, double from, double to)
                {
                    if (thumb.getNumChannels() == 1)
                        thumb.drawChannel (g, area, from, to, 0, gain);
                    else
                        thumb.drawChannels (g, area, from, to, gain);
                };
                if (fileMap.isSteady (c.start, c.end()))
                    drawWave (body.toNearestInt(), startSec, startSec + lenSec);
                else
                {
                    // The tempo changes under it: a few pixels at a time, each with the audio its beats play.
                    const auto area = body.toNearestInt();
                    const auto seen = area.getIntersection (g.getClipBounds());
                    constexpr int step = 6;
                    for (int x = area.getX() + (jmax (0, seen.getX() - area.getX()) / step) * step; x < seen.getRight(); x += step)
                    {
                        const int right = jmin (x + step, area.getRight());
                        auto secondsAt = [&] (int px) { return startSec + fileMap.secondsBetween (c.start, c.start + (double) (px - area.getX()) / owner.pxPerBeat); };
                        drawWave ({ x, area.getY(), right - x, area.getHeight() }, secondsAt (x), secondsAt (right));
                    }
                }
            }
            else if (! c.file.existsAsFile())
            {
                // Light on dark, so it reads on any track colour.
                const auto text = "Missing: " + c.file.getFileName();
                g.setFont (theme::font (12.0f, true));
                auto strip = body.reduced (4.0f).removeFromTop (18.0f);
                strip = strip.withWidth (jmin (strip.getWidth(), GlyphArrangement::getStringWidth (g.getCurrentFont(), text) + 14.0f));
                g.setColour (theme::lane.withAlpha (0.9f));
                g.fillRoundedRectangle (strip, 3.0f);
                g.setColour (theme::text);
                g.drawText (text, strip.reduced (6.0f, 0.0f), Justification::centredLeft, true);
            }

            // A tempo or pitch change plays once its audio is rendered: until then, say so.
            if ((c.isWarped() || std::abs (c.pitchShift()) > 1.0e-9) && c.file.existsAsFile())
            {
                const auto state = stretch::renderState (ctx.edit, c, ctx.pool.getStretches());
                if (state.startsWith ("rendering") || state.startsWith ("failed"))
                {
                    const bool failed = state.startsWith ("failed");
                    auto strip = body.reduced (4.0f).removeFromTop (14.0f);
                    g.setColour (theme::lane.withAlpha (0.8f));
                    g.fillRect (strip.withWidth (jmin (strip.getWidth(), 150.0f)));
                    g.setColour (failed ? theme::record : theme::accent);
                    g.setFont (theme::font (11.0f));
                    g.drawText (failed ? "Couldn't stretch" : "Stretching... " + state.fromFirstOccurrenceOf (" ", false, false),
                                strip.reduced (3.0f, 0.0f), Justification::centredLeft, true);
                }
            }
        }
        else
        {
            int lo = 127, hi = 0;
            for (auto& n : c.notes)
            {
                lo = jmin (lo, n.pitch);
                hi = jmax (hi, n.pitch);
            }
            if (lo <= hi)
            {
                lo -= 2;
                hi += 2;
                const float rowH = body.getHeight() / (float) (hi - lo + 1);
                const float beatWidth = (float) owner.pxPerBeat;
                g.setColour (colour.brighter (0.3f));
                for (auto& n : c.notes)
                {
                    if (n.start >= c.length)
                        continue;
                    const float x = body.getX() + (float) n.start * beatWidth;
                    const float w = jmax (1.5f, (float) jmin (n.length, c.length - n.start) * beatWidth - 1.0f);
                    const float y = body.getBottom() - (float) (n.pitch - lo + 1) * rowH;
                    g.fillRect (x, y, w, jmax (1.5f, rowH - 1.0f));
                }
            }
        }

        g.setColour (selected ? theme::accent : theme::border);
        g.drawRect (outline, selected ? 1.5f : 1.0f);
    }

    // --- hit testing
    struct Hit { int trackIndex = -1; int clipId = -1; enum Zone { none, body, left, right } zone = none; };

    Hit hitTestClip (Point<int> p) const
    {
        Hit h;
        h.trackIndex = owner.trackIndexAtY (p.y);
        if (h.trackIndex < 0)
            return h;

        auto& t = *ctx.edit.tracks[(size_t) h.trackIndex];
        // later clips are drawn on top, so search backwards
        for (int i = (int) t.clips.size(); --i >= 0;)
        {
            auto& c = t.clips[(size_t) i];
            auto r = clipBounds (h.trackIndex, c);
            if (r.contains (p.toFloat()))
            {
                h.clipId = c.id;
                const float edge = jmin (7.0f, r.getWidth() / 3.0f);
                h.zone = (float) p.x < r.getX() + edge ? Hit::left : (float) p.x > r.getRight() - edge ? Hit::right : Hit::body;
                return h;
            }
        }
        return h;
    }

    void mouseMove (const MouseEvent& e) override
    {
        for (auto& mark : noteMarks())
            if (mark.r.contains (e.position))
            {
                // Yours (or you own the song): drag it along the lane or to another track.
                setMouseCursor (mark.movable ? MouseCursor::DraggingHandCursor : MouseCursor::PointingHandCursor);
                return;
            }
        auto h = hitTestClip (e.getPosition());
        // A clip moves by its title bar; its body (like empty space) draws a range.
        setMouseCursor (h.zone == Hit::left || h.zone == Hit::right ? MouseCursor::LeftRightResizeCursor
                        : h.zone == Hit::body && onTitleBar (h.trackIndex, h.clipId, e.position) ? MouseCursor::DraggingHandCursor
                        : h.trackIndex >= 0 ? MouseCursor::IBeamCursor : MouseCursor::NormalCursor);
    }

    void mouseDown (const MouseEvent& e) override
    {
        grabKeyboardFocus();
        drag = {};
        clickBeat = jmax (0.0, owner.snap (owner.xToBeat ((float) e.x), e.mods.isAltDown()));
        clickScreen = Rectangle<int> (e.getScreenX() - 2, e.getScreenY() - 2, 4, 4);

        // A note's marker: a click opens its conversation (on mouse up); dragging moves it.
        for (auto& mark : noteMarks())
            if (mark.r.contains (e.position))
            {
                if (ctx.notes == nullptr)
                    return;
                if (e.mods.isPopupMenu() || ! mark.movable)
                {
                    ctx.notes->showThread (mark.id, localAreaToGlobal (mark.r.toNearestInt()));
                    return;
                }
                if (auto* n = ctx.notes->find (mark.id))
                {
                    drag.mode = Drag::note;
                    drag.noteId = mark.id;
                    drag.noteArea = mark.r;
                    drag.grabBeat = owner.xToBeat (e.position.x) - n->beat;   // where on the bubble it was grabbed
                    drag.noteBeat = n->beat;
                    drag.noteTrackIndex = owner.trackIndexAtY ((int) mark.r.getCentreY());
                }
                return;
            }

        auto h = hitTestClip (e.getPosition());

        if (h.trackIndex < 0)
        {
            if (e.mods.isPopupMenu())
                showAddTrackMenu();
            return;
        }

        auto track = ctx.edit.tracks[(size_t) h.trackIndex];

        // Right-click in the range: its menu (Cut, Copy, Bounce...).
        if (e.mods.isPopupMenu() && inRange (h.trackIndex, owner.xToBeat (e.position.x)))
        {
            owner.showRangeMenu (clickScreen);
            return;
        }

        const bool adding = (e.mods.isCommandDown() || e.mods.isShiftDown()) && ! e.mods.isPopupMenu();
        const bool extending = e.mods.isShiftDown() && ! e.mods.isCommandDown() && ! ctx.range.isEmpty();

        if (h.clipId < 0)
        {
            // Click: set the start marker here (where Play starts and Paste goes).
            // Drag: draw a range of bars, on this track and any the pointer goes over; Shift
            // extends the range there is.
            ctx.selectTrack (track->id);
            if (! extending)
            {
                ctx.clearClipSelection();
                ctx.edit.insertMarker = jmax (0.0, owner.snap (owner.xToBeat ((float) e.x), e.mods.isAltDown()));
                ctx.engine.seekTo (ctx.edit.insertMarker);
                ctx.edit.sendChangeMessage();
            }
            if (e.mods.isPopupMenu())
            {
                ctx.setRange ({});
                showLaneMenu (track);
            }
            else
                startRange (e, h.trackIndex);
            owner.repaint();
            return;
        }

        // A clip's body (under its title bar), as on empty space: a click selects the clip, a
        // drag draws a range inside it and across others. Shift extends the range.
        if (h.zone == Hit::body && ! e.mods.isCommandDown() && ! e.mods.isPopupMenu() && ! onTitleBar (h.trackIndex, h.clipId, e.position)
            && (! e.mods.isShiftDown() || extending))
        {
            drag.trackId = track->id;
            drag.clipId = h.clipId;
            startRange (e, h.trackIndex);
            owner.repaint();
            return;
        }

        if (! ctx.range.isEmpty())
            ctx.setRange ({});

        if (adding)
        {
            ctx.toggleClip (track->id, h.clipId);
            owner.repaint();
            return;
        }

        // One of several selected clips: keep them all, for right-click (Join, Copy...) and to drag
        // them together. A plain click that doesn't drag selects just this one (on mouse up).
        const bool inGroup = ctx.isClipSelected (h.clipId) && ctx.selection.clips.size() > 1;
        ctx.selection.picked = AppContext::Selection::Picked::clip;
        if (! inGroup)
            ctx.selectClip (track->id, h.clipId);

        if (e.mods.isPopupMenu())
        {
            showClipMenu (track, h.clipId);
            return;
        }

        drag.mode = h.zone == Hit::left ? Drag::trimStart : h.zone == Hit::right ? Drag::trimEnd : Drag::move;
        drag.trackId = track->id;
        drag.originalTrackId = track->id;
        drag.clipId = h.clipId;
        drag.original = *track->findClip (h.clipId);
        drag.grabBeat = owner.xToBeat ((float) e.x);
        drag.grabTrackIndex = h.trackIndex;
        drag.group.clear();
        drag.selectOnlyOnUp = inGroup;
        if (inGroup && drag.mode == Drag::move)
        {
            // Every selected clip, where it started, to move by the same amount.
            for (int i = 0; i < (int) ctx.edit.tracks.size(); ++i)
            {
                auto& t = ctx.edit.tracks[(size_t) i];
                for (auto& c : t->clips)
                    if (ctx.isClipSelected (c.id))
                        drag.group.push_back ({ c.id, i, i, c });
            }
        }
        owner.repaint();
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (drag.mode == Drag::none || (e.getDistanceFromDragStart() < 3 && ! drag.started))
            return;

        if (drag.mode == Drag::note)
        {
            // Along the lane, snapped to the grid like clips (Alt, or Cmd/Ctrl, places it freely),
            // or onto another track.
            drag.started = true;
            const bool noSnap = e.mods.isAltDown() || e.mods.isCommandDown() || e.mods.isCtrlDown();
            const double beat = jmax (0.0, owner.xToBeat (e.position.x) - drag.grabBeat);
            drag.noteBeat = noSnap ? beat : jmax (0.0, owner.snap (beat, false));
            const int over = owner.trackIndexAtY (e.y);
            if (over >= 0 && owner.isTrackShown (over))
                drag.noteTrackIndex = over;
            setMouseCursor (MouseCursor::DraggingHandCursor);
            repaint();
            return;
        }

        if (drag.mode == Drag::range)
        {
            if (! drag.started)
                ctx.clearClipSelection();   // the range holds the clips now
            drag.started = true;
            drag.pointer = e.position;
            drag.noSnap = e.mods.isAltDown();
            updateRange();
            // Near or past an edge: keep scrolling that way while the button is down.
            if (edgeSpeed (drag.pointer).isOrigin())
                stopTimer();
            else if (! isTimerRunning())
                startTimerHz (60);
            return;
        }

        if (drag.mode == Drag::move && (dragOutOfWindow (e) || dragTowardsSession (e)))
            return;

        if (drag.mode == Drag::move && ! drag.group.empty())
        {
            if (! drag.started)
            {
                drag.started = true;
                ctx.edit.beginClipEdit();
            }
            moveGroup (e);
            owner.repaint();
            return;
        }

        auto track = ctx.edit.findTrack (drag.trackId);
        if (track == nullptr)
            return;
        auto* c = track->findClip (drag.clipId);
        if (c == nullptr)
            return;

        if (! drag.started)
        {
            drag.started = true;
            ctx.edit.beginClipEdit();
        }

        const bool noSnap = e.mods.isAltDown();
        const double beat = owner.xToBeat ((float) e.x);
        const auto& o = drag.original;

        if (drag.mode == Drag::move)
        {
            double newStart = jmax (0.0, o.start + (beat - drag.grabBeat));
            if (! noSnap)
                newStart = jmax (0.0, owner.snap (newStart, false));
            Clip shifted = o;   // from where it started, so its length there comes back exactly
            ctx.edit.moveClip (shifted, newStart);
            c->start = shifted.start;
            c->length = shifted.length;

            // Drag onto another track of the same kind.
            const int over = owner.trackIndexAtY (e.y);
            if (over >= 0)
            {
                auto target = ctx.edit.tracks[(size_t) over];
                if (target != track && target->kind == track->kind)
                {
                    Clip moved = *c;
                    track->clips.erase (track->clips.begin() + track->indexOfClip (c->id));
                    target->clips.push_back (moved);
                    drag.trackId = target->id;
                    ctx.selectClip (target->id, moved.id);
                }
            }
        }
        else if (drag.mode == Drag::trimEnd)
        {
            double end = noSnap ? beat : owner.snap (beat, false);
            double maxLength = 100000.0;
            if (o.kind == ClipKind::audio)
                if (auto src = ctx.pool.get (o.file))
                    maxLength = ctx.edit.clipMap (o, src->sampleRate).beatsFor (o.start, (double) (src->lengthInSamples - o.sourceOffset));
            c->length = jlimit (owner.gridStep() * 0.5, maxLength, end - o.start);
        }
        else if (drag.mode == Drag::trimStart)
        {
            double start = noSnap ? beat : owner.snap (beat, false);
            start = jlimit (0.0, o.end() - owner.gridStep() * 0.5, start);
            Clip copy = o;
            ctx.edit.trimClipStart (copy, start);
            *c = copy;
        }

        owner.repaint();
    }

    void mouseUp (const MouseEvent&) override
    {
        if (drag.mode == Drag::note)
        {
            const auto d = drag;
            drag = {};
            if (ctx.notes == nullptr)
                return;
            if (! d.started)
                ctx.notes->showThread (d.noteId, localAreaToGlobal (d.noteArea.toNearestInt()));
            else if (isPositiveAndBelow (d.noteTrackIndex, (int) ctx.edit.tracks.size()))
                ctx.notes->move (d.noteId, ctx.edit.tracks[(size_t) d.noteTrackIndex]->id, d.noteBeat);
            repaint();
            return;
        }

        if (drag.mode == Drag::range)
        {
            stopTimer();
            const auto d = drag;
            drag = {};
            if (! d.started)
            {
                // A click, not a drag: no range; on a clip's body it selects the clip.
                ctx.setRange ({});
                if (d.clipId >= 0)
                    ctx.selectClip (d.trackId, d.clipId);
            }
            owner.repaint();
            return;
        }

        if (drag.mode != Drag::none && drag.started && ! drag.group.empty())
        {
            // Each moved clip overwrites what it landed on, as a single one does; never one another.
            std::set<int> moved;
            for (auto& g : drag.group)
                moved.insert (g.clipId);
            for (auto& g : drag.group)
            {
                auto t = ctx.edit.tracks[(size_t) g.trackIndex];
                if (auto* c = t->findClip (g.clipId))
                    clearAroundExcept (*t, c->start, c->end(), moved);
            }
            ctx.edit.changed();
        }
        else if (drag.mode != Drag::none && drag.started)
        {
            if (auto track = ctx.edit.findTrack (drag.trackId))
                if (auto* c = track->findClip (drag.clipId))
                {
                    const auto start = c->start, end = c->end();
                    ctx.edit.clearRange (*track, start, end, drag.clipId);
                }
            ctx.edit.changed();
        }
        else if (drag.selectOnlyOnUp)
        {
            // A click on one of several selected clips, without dragging: just that one.
            if (auto track = ctx.edit.findTrack (drag.trackId))
                ctx.selectClip (track->id, drag.clipId);
            owner.repaint();
        }
        drag = {};
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        auto h = hitTestClip (e.getPosition());
        if (h.trackIndex < 0)
            return;

        auto track = ctx.edit.tracks[(size_t) h.trackIndex];
        if (h.clipId >= 0)
        {
            if (track->isMidi() && ctx.openClipEditor)
                ctx.openClipEditor (track->id, h.clipId);
            return;
        }

        if (track->isMidi())
        {
            // New one-bar MIDI clip at the bar under the mouse.
            const double barLen = ctx.edit.beatsPerBar();
            ctx.edit.beginClipEdit();
            Clip c;
            c.id = ctx.edit.newId();
            c.kind = ClipKind::midi;
            c.name = track->name;
            c.start = std::floor (owner.xToBeat ((float) e.x) / barLen) * barLen;
            c.length = barLen;
            ctx.edit.clearRange (*track, c.start, c.end());
            track->clips.push_back (c);
            ctx.edit.changed();
            ctx.selectClip (track->id, c.id);
            if (ctx.openClipEditor)
                ctx.openClipEditor (track->id, c.id);
        }
    }

    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    {
        if (e.mods.isCommandDown() || e.mods.isCtrlDown())
        {
            owner.zoom (w.deltaY > 0 ? 1.15 : 1.0 / 1.15, (float) e.x);
            return;
        }

        float dx = w.deltaX, dy = w.deltaY;
        if (e.mods.isShiftDown() && dx == 0.0f)
            std::swap (dx, dy);

        if (dx != 0.0f)
            owner.hbar.setCurrentRangeStart (owner.hbar.getCurrentRangeStart() - dx * 300.0 / owner.pxPerBeat);
        if (dy != 0.0f)
            owner.vbar.setCurrentRangeStart (owner.vbar.getCurrentRangeStart() - dy * 300.0);
    }

private:
    void changeListenerCallback (ChangeBroadcaster*) override   { repaint(); }

    // --- notes
    struct NoteMark { String id; Rectangle<float> r; int messages = 1; bool resolved = false, unread = false, pending = false,
                      movable = false, dragging = false; int changedIn = 0; };

    std::vector<NoteMark> noteMarks() const
    {
        std::vector<NoteMark> out;
        if (ctx.notes == nullptr)
            return out;
        for (auto& n : ctx.notes->getNotes())
        {
            if (! ctx.notes->isShownOnTracks (n))
                continue;
            auto onTrack = ctx.edit.trackForNote (n);   // by the track's tag, not its number
            const bool dragging = drag.mode == Drag::note && drag.started && drag.noteId == n.id;
            if (dragging && isPositiveAndBelow (drag.noteTrackIndex, (int) ctx.edit.tracks.size()))
                onTrack = ctx.edit.tracks[(size_t) drag.noteTrackIndex];
            if (onTrack == nullptr)
                continue;
            for (int i = 0; i < (int) ctx.edit.tracks.size(); ++i)
            {
                if (ctx.edit.tracks[(size_t) i] != onTrack || ! owner.isTrackShown (i))
                    continue;
                NoteMark m;
                m.id = n.id;
                m.messages = 1 + (int) n.replies.size();
                m.resolved = n.resolved;
                m.pending = n.pending;
                m.unread = ctx.notes->isUnread (n);
                m.movable = ctx.notes->canMove (n);
                m.dragging = dragging;
                m.changedIn = n.resolved ? 0 : ctx.notes->trackChangedSince (n);
                const float w = m.messages > 9 ? 26.0f : 20.0f;
                m.r = { owner.beatToX (dragging ? drag.noteBeat : n.beat), (float) owner.trackTop (i) + 3.0f, w, 15.0f };
                out.push_back (m);
            }
        }
        return out;
    }

    void drawNoteMark (Graphics& g, const NoteMark& m)
    {
        // A speech bubble whose tail points down at the moment the note is about.
        // Faded until the cloud has it (written offline, not sent yet).
        const auto fill = (m.resolved ? theme::control : theme::accent).withMultipliedAlpha (m.pending ? 0.45f : 1.0f);
        Path p;
        p.addRoundedRectangle (m.r, 3.0f);
        p.addTriangle (m.r.getX(), m.r.getBottom() - 2.0f, m.r.getX() + 6.0f, m.r.getBottom() - 2.0f, m.r.getX(), m.r.getBottom() + 5.0f);
        g.setColour (Colours::black.withAlpha (0.35f));
        g.fillPath (p, AffineTransform::translation (0.0f, 1.0f));
        g.setColour (fill);
        g.fillPath (p);
        g.setColour (fill.darker (0.5f));
        g.drawVerticalLine (roundToInt (m.r.getX()), m.r.getBottom() + 5.0f, m.r.getBottom() + 40.0f);
        g.setColour (m.resolved ? theme::textDim : theme::textDark);
        g.setFont (theme::font (11.0f, true));
        g.drawText (String (m.messages), m.r, Justification::centred, false);
        if (m.unread)
        {
            g.setColour (Colours::white);
            g.fillEllipse (m.r.getRight() - 4.0f, m.r.getY() - 3.0f, 7.0f, 7.0f);
        }
        if (m.changedIn > 0)
        {
            // Left on an older version of this track: a small hollow ring on the bubble's corner
            // (the unread dot is solid, on the other corner).
            const Rectangle<float> ring (m.r.getX() - 3.0f, m.r.getY() - 3.0f, 7.0f, 7.0f);
            g.setColour (theme::panel);
            g.fillEllipse (ring);
            g.setColour (theme::text);
            g.drawEllipse (ring.reduced (0.75f), 1.5f);
        }
        if (m.dragging)
        {
            g.setColour (theme::text.withAlpha (0.8f));
            g.drawRoundedRectangle (m.r.expanded (1.5f), 4.0f, 1.0f);
        }
    }

    String getTooltip() override
    {
        if (ctx.notes == nullptr)
            return {};
        const auto pos = getMouseXYRelative().toFloat();
        for (auto& mark : noteMarks())
            if (mark.r.expanded (2.0f).contains (pos))
                if (auto* n = ctx.notes->find (mark.id))
                {
                    auto text = (n->author.isNotEmpty() ? n->author.upToFirstOccurrenceOf ("@", false, false) : String ("You")) + ": " + n->text;
                    if (text.length() > 160)
                        text = text.substring (0, 157) + "...";
                    if (! n->replies.empty())
                        text << "\n(" << (int) n->replies.size() << (n->replies.size() == 1 ? " reply" : " replies") << ". Click to read.)";
                    if (const auto rev = ctx.notes->describeRevision (*n); rev.isNotEmpty())
                        text << "\n" << rev << (ctx.notes->trackChangedSince (*n) > 0 ? " (revision " + String (ctx.notes->trackChangedSince (*n)) + ")" : String());
                    if (mark.movable)
                        text << "\nDrag to move it.";
                    return text;
                }
        return {};
    }

    /** Right-click on empty lane space: a note here, or a new track. */
    void showLaneMenu (std::shared_ptr<Track> track)
    {
        PopupMenu m;
        if (ctx.notes != nullptr)
        {
            m.addItem (10, "Add Comment Here...");
            m.addSeparator();
        }
        m.addItem (1, "Add audio track");
        m.addItem (2, "Add MIDI track");
        m.addItem (3, "Add return track");
        auto* context = &ctx;
        const auto beat = clickBeat;
        const auto area = clickScreen;
        const int trackId = track->id;
        m.showMenuAsync (PopupMenu::Options(), [context, beat, area, trackId] (int r)
        {
            if (r == 10 && context->notes != nullptr) context->notes->showCompose (trackId, beat, area);
            if (r == 1) context->edit.addTrack (TrackKind::audio);
            if (r == 2) context->edit.addTrack (TrackKind::midi);
            if (r == 3) context->edit.addTrack (TrackKind::bus);
        });
    }

    void showAddTrackMenu()
    {
        PopupMenu m;
        m.addItem (1, "Add audio track");
        m.addItem (2, "Add MIDI track");
        m.addItem (3, "Add return track");
        auto* context = &ctx;
        m.showMenuAsync (PopupMenu::Options(), [context] (int r)
        {
            if (r == 1) context->edit.addTrack (TrackKind::audio);
            if (r == 2) context->edit.addTrack (TrackKind::midi);
            if (r == 3) context->edit.addTrack (TrackKind::bus);
        });
    }

    void showClipMenu (std::shared_ptr<Track> track, int clipId)
    {
        auto* c = track->findClip (clipId);
        if (c == nullptr)
            return;

        PopupMenu m;
        const int numSelected = owner.numSelectedClips();
        if (c->kind == ClipKind::midi)
        {
            m.addItem (10, "Edit notes...");
            const int numMidi = owner.numSelectedMidiClips();
            m.addItem (12, numMidi > 1 ? "Export " + String (numMidi) + " Clips as MIDI File..." : String ("Export as MIDI File..."));
        }
        m.addItem (1, "Rename...", numSelected <= 1);
        m.addItem (20, numSelected > 1 ? "Copy " + String (numSelected) + " Clips" : String ("Copy"));
        m.addItem (21, "Paste at Start Marker", owner.canPaste());
        m.addItem (2, "Duplicate");
        m.addItem (22, "Join " + String (jmax (2, numSelected)) + " Clips", numSelected > 1);
        m.addItem (23, numSelected > 1 ? "Copy " + String (numSelected) + " Clips to Launch View" : String ("Copy to Launch View"));
        if (c->kind == ClipKind::audio && numSelected <= 1)
            addRingsMenu (m, ctx, kPutOnRing);
        if (ctx.notes != nullptr)
            m.addItem (30, "Add Comment Here...");
        m.addItem (3, "Split at start marker", ctx.edit.insertMarker > c->start && ctx.edit.insertMarker < c->end());
        if (c->kind == ClipKind::audio)
        {
            PopupMenu gain;
            for (float db : { 6.0f, 3.0f, 0.0f, -3.0f, -6.0f, -12.0f })
                gain.addItem (100 + (int) db, theme::formatDb (db) + " dB", true, std::abs (c->gainDb - db) < 0.01f);
            m.addSubMenu ("Clip gain", gain);
            m.addItem (50, "Tempo and Pitch...");
            m.addItem (51, c->sourceBpm > 0.0 ? "Follow Song Tempo (from " + String (c->sourceBpm, std::abs (c->sourceBpm - std::round (c->sourceBpm)) < 0.005 ? 0 : 2) + " BPM)"
                                              : String ("Follow Song Tempo (detects the clip's tempo)"),
                       true, c->isWarped());
            if (auto t = ctx.edit.findTrack (track->id))
            {
                const auto move = ctx.edit.semitonesToSongKey (*t, *c);
                m.addItem (52, move.has_value() ? "Match Song Key (" + String (*move > 0 ? "+" : "") + String (*move) + " semitones)" : String ("Match Song Key"),
                           move.has_value());
            }
            PopupMenu convert;
            convert.addItem (40, "Melody (one note at a time: a voice, a bass, a lead)");
            convert.addItem (41, "Drums (kick, snare and hi-hat)");
            convert.addItem (42, "One Drum (every hit the same note)");
            m.addSubMenu ("Convert to MIDI", convert);
            m.addItem (11, "Show file");
        }
        m.addSeparator();
        m.addItem (4, "Delete");

        auto* context = &ctx;
        auto* view = &owner;
        const auto noteBeat = clickBeat;
        const auto noteArea = clickScreen;
        Component::SafePointer<Component> safe (this);
        m.showMenuAsync (PopupMenu::Options(), [=] (int r)
        {
            if (safe == nullptr || r == 0)
                return;

            auto* clip = track->findClip (clipId);
            if (clip == nullptr)
                return;

            if (r >= kPutOnRing)
                putOnRing (*context, r - kPutOnRing, *clip, true);
            else if (r == 10 && context->openClipEditor)
                context->openClipEditor (track->id, clipId);
            else if (r == 12)
                view->exportMidi (true);
            else if (r == 1)
                renameClip (*context, track->id, clipId);
            else if (r == 2) view->duplicateSelectedClip();
            else if (r == 20) view->copySelectedClips();
            else if (r == 21) view->pasteClips();
            else if (r == 22) view->joinSelectedClips();
            else if (r == 23) view->copySelectedToSession();
            else if (r == 30 && context->notes != nullptr) context->notes->showCompose (track->id, noteBeat, noteArea);
            else if (r == 3) view->splitSelectedClip();
            else if (r == 4) view->deleteSelectedClip();
            else if (r == 11) clip->file.revealToUser();
            else if (r == 50) showClipTempoPitch (*context, track->id, clipId, noteArea);
            else if (r == 51) toggleFollowSongTempo (*context, track->id, clipId);
            else if (r == 52) matchSongKey (*context, track->id, clipId);
            else if (r >= 40 && r <= 42)
                view->convertToMidi (track->id, clipId, (int) (r == 40 ? audiotomidi::Kind::melody
                                                             : r == 41 ? audiotomidi::Kind::drums : audiotomidi::Kind::oneDrum));
            else if (r >= 90 && r <= 110)
            {
                context->edit.beginClipEdit();
                clip->gainDb = (float) (r - 100);
                context->edit.changed();
            }
        });
    }

    struct Drag
    {
        enum Mode { none, move, trimStart, trimEnd, range, note } mode = none;
        String noteId;                                    // note: the comment being dragged,
        Rectangle<float> noteArea;                        //   its bubble when grabbed,
        double noteBeat = 0.0;                            //   and where it would go
        int noteTrackIndex = -1;
        int trackId = -1, clipId = -1;
        int originalTrackId = -1;                         // where the grabbed clip was (drag.trackId follows it)
        Clip original;
        double grabBeat = 0.0;
        bool started = false;
        double anchorBeat = 0.0;                          // range: where it started (snapped),
        int anchorTrack = -1, lastTrack = -1;             //   the track it started on and the one it's over,
        Point<float> pointer;                             //   where the pointer is now
        bool noSnap = false;                              //   Alt held
        // Moving several selected clips together.
        struct Moving { int clipId; int originalTrackIndex; int trackIndex; Clip original; };
        std::vector<Moving> group;
        int grabTrackIndex = -1;
        bool selectOnlyOnUp = false;                      // clicked one of several selected clips
    };
    double clickBeat = 0.0;               // where the last click was (for "Add Comment Here")
    Rectangle<int> clickScreen;

    ArrangementView& owner;
    AppContext& ctx;
    Drag drag;
    std::set<AudioThumbnail*> watchedThumbs;
};

//==============================================================================
ArrangementView::ArrangementView (AppContext& c) : ctx (c)
{
    ruler = std::make_unique<Ruler> (*this);
    keyLane = std::make_unique<KeyLane> (*this);
    lanes = std::make_unique<Lanes> (*this);
    addAndMakeVisible (*ruler);
    keyLaneShown = ctx.settings.getBoolValue ("keyLane", true);
    addChildComponent (*keyLane);
    tempoLane = std::make_unique<TempoLaneView> (*this, ctx);
    tempoHeader = std::make_unique<TempoLaneHeader> (ctx);
    tempoHeader->onHide = [this] { setTempoLaneShown (false); };
    tempoLaneWanted = ctx.settings.getBoolValue ("tempoLane", false);
    addChildComponent (*tempoLane);
    addChildComponent (*tempoHeader);
    keyLane->setVisible (keyLaneShown);
    addAndMakeVisible (*lanes);
    addAndMakeVisible (headerHolder);

    hbar.addListener (this);
    vbar.addListener (this);
    hbar.setAutoHide (false);
    vbar.setAutoHide (false);
    addAndMakeVisible (hbar);
    addAndMakeVisible (vbar);

    addAudioButton.setTooltip ("Add an audio track  (Ctrl/Cmd+T)");
    addMidiButton.setTooltip ("Add a MIDI track  (Ctrl/Cmd+Shift+T)");
    addAudioButton.onClick = [this] { ctx.edit.addTrack (TrackKind::audio); };
    addMidiButton.onClick = [this] { ctx.edit.addTrack (TrackKind::midi); };
    for (auto* b : { &addAudioButton, &addMidiButton })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }

    refresh();
    vblank = std::make_unique<VBlankAttachment> (this, [this] { updatePlayhead(); });
}

ArrangementView::~ArrangementView()
{
    vblank.reset();
    hbar.removeListener (this);
    vbar.removeListener (this);
}

String ArrangementView::structureSignature() const
{
    String s;
    for (auto& t : ctx.edit.tracks)
        s << String::toHexString ((pointer_sized_int) t.get()) << ":" << t->groupId << ",";   // identity, not just id
    s << "|";
    for (auto& g : ctx.edit.groups)
        s << String::toHexString ((pointer_sized_int) g.get()) << (g->collapsed ? "c" : "o") << ",";
    return s;
}

void ArrangementView::layoutRows()
{
    auto& edit = ctx.edit;
    rows.clear();
    trackTops.assign (edit.tracks.size(), -1);
    std::set<int> placedGroups;
    int y = 0;

    // Display order follows edit.tracks; a group's header appears where its first
    // member is, followed by all its members.
    for (size_t i = 0; i < edit.tracks.size(); ++i)
    {
        auto& t = edit.tracks[i];
        auto group = edit.findGroup (t->groupId);

        if (group == nullptr)
        {
            rows.push_back ({ nullptr, (int) i, y, theme::trackHeight });
            trackTops[i] = y;
            y += theme::trackHeight;
            addLaneRows (t, y, 0);
            continue;
        }

        if (placedGroups.count (group->id))
            continue;
        placedGroups.insert (group->id);

        rows.push_back ({ group, -1, y, kGroupHeaderHeight });
        y += kGroupHeaderHeight;

        if (group->collapsed)
            continue;

        for (size_t j = i; j < edit.tracks.size(); ++j)
        {
            if (edit.tracks[j]->groupId != group->id)
                continue;
            rows.push_back ({ nullptr, (int) j, y, theme::trackHeight });
            trackTops[j] = y;
            y += theme::trackHeight;
            addLaneRows (edit.tracks[j], y, 8);
        }
    }

    // Returns and the master have no row of their own: their lanes go at the bottom, while shown
    // (from the mixer: right-click a fader, or click its automation dot).
    for (auto& b : edit.buses)
        addLaneRows (b, y, 0);
    if (edit.master != nullptr)
        addLaneRows (edit.master, y, 0);

    contentHeight = y;
}

void ArrangementView::addLaneRows (const std::shared_ptr<Track>& t, int& y, int indent)
{
    if (! t->showAutomation)
        return;
    for (auto& lane : t->automation)
    {
        if (! lane.shown)
            continue;
        Row row;
        row.y = y;
        row.height = roundToInt (lane.height);
        row.laneTrack = t;
        row.laneTarget = lane.target;
        row.laneIndent = indent;
        rows.push_back (row);
        y += row.height;
    }
}

void ArrangementView::updateLaneViews()
{
    String sig;
    for (auto& row : rows)
        if (row.isLane())
            sig << String::toHexString ((pointer_sized_int) row.laneTrack.get()) << automation::kindId (row.laneTarget.kind)
                << row.laneTarget.bus << row.laneIndent << ",";
    if (sig != laneSignature)
    {
        laneSignature = sig;
        laneViews.clear();
        laneHeaders.clear();
        for (auto& row : rows)
        {
            if (! row.isLane())
                continue;
            const bool ofTrack = row.laneTrack->holdsClips();
            lanes->addAndMakeVisible (laneViews.add (new AutomationLaneView (*this, ctx, row.laneTrack, row.laneTarget)));
            headerHolder.addAndMakeVisible (laneHeaders.add (new AutomationLaneHeader (ctx, row.laneTrack, row.laneTarget, ! ofTrack, row.laneIndent)));
        }
    }
    for (auto* v : laneViews)
        v->repaint();
}

void ArrangementView::refresh()
{
    // Tracks that went (deleted, undone, another song) leave the range.
    if (! ctx.range.trackIds.empty())
    {
        auto r = ctx.range;
        for (auto it = r.trackIds.begin(); it != r.trackIds.end();)
            it = ctx.edit.findTrack (*it) == nullptr ? r.trackIds.erase (it) : std::next (it);
        if (r.trackIds.size() != ctx.range.trackIds.size())
            ctx.range = r.trackIds.empty() ? Edit::TimeRange() : r;
    }
    const auto sig = structureSignature();
    if (sig != signature)
    {
        signature = sig;
        headers.clear();
        groupHeaders.clear();
        for (auto& t : ctx.edit.tracks)
            headerHolder.addChildComponent (headers.add (new Header (*this, t)));
        for (auto& g : ctx.edit.groups)
            headerHolder.addChildComponent (groupHeaders.add (new GroupHeader (*this, g)));
    }

    layoutRows();
    updateLaneViews();
    updateTrackKeyStrips();
    if (ctx.edit.tempoLane.hasContent() && ctx.edit.tempoLane.shown)
        tempoLaneWanted = true;   // it doesn't vanish when its last point is taken out
    tempoLane->refresh();
    tempoHeader->tick();
    for (auto* h : headers)
        h->update();
    for (auto* h : groupHeaders)
        h->update();

    resized();
    repaint();
}

void ArrangementView::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    // Over the track headers (or anywhere that doesn't use the wheel itself): scroll the list.
    float dx = w.deltaX, dy = w.deltaY;
    if (e.mods.isShiftDown() && dx == 0.0f)
        std::swap (dx, dy);

    if (dy != 0.0f)
        vbar.setCurrentRangeStart (vbar.getCurrentRangeStart() - dy * 300.0);
    if (dx != 0.0f)
        hbar.setCurrentRangeStart (hbar.getCurrentRangeStart() - dx * 300.0 / pxPerBeat);
}

void ArrangementView::tick()
{
    for (auto* h : headers)
        h->tick();
    for (auto* h : laneHeaders)
        h->tick();
    if (tempoHeader->isVisible())
        tempoHeader->tick();

    // A track went over to the Launch view, or came back: its clips grey out, or light up again.
    std::set<int> off;
    for (auto& t : ctx.edit.tracks)
        if (ctx.engine.getSessionStatus (t->id).overriding)
            off.insert (t->id);
    if (off != offArrangement)
    {
        offArrangement = off;
        lanes->repaint();
    }

    // Recording started or stopped: redraw the lanes so the red take appears / goes.
    // While it runs, redraw the take itself as it grows (its label and outline move).
    const bool rec = ctx.engine.isRecording();
    if (rec != wasRecording)
    {
        wasRecording = rec;
        lanes->repaint();
    }
    else if (rec)
    {
        const int x1 = jmax (0, roundToInt (beatToX (ctx.engine.recordStartBeats.load())) - 2);
        const int x2 = roundToInt (beatToX (jmax (playheadBeats, ctx.engine.getPlayheadBeats()))) + 4;
        if (x2 > x1)
            lanes->repaint (x1, 0, x2 - x1, lanes->getHeight());
    }

}

void ArrangementView::updatePlayhead()
{
    const bool playing = ctx.engine.isPlaying();
    const double beats = playing ? ctx.engine.getDisplayPlayheadBeats() : 0.0;
    // Between two blocks that came a little early or late, it could step back a hair: hold it
    // instead. A real jump back (the loop, a seek) is far more than a 16th.
    if (! playing || beats >= playheadBeats || playheadBeats - beats > 0.25)
        playheadBeats = beats;
    const float x = playing ? beatToX (playheadBeats) : -100.0f;
    if (std::abs (x - lastPlayheadX) >= 0.5f)
    {
        // Keep the playhead on screen while playing (unless Follow Playhead is off).
        if (ctx.followPlayhead && ctx.engine.isPlaying() && (x > (float) lanes->getWidth() - 20.0f || x < 0.0f) && ! isMouseButtonDownAnywhere())
        {
            scrollToPlayhead();
            return;
        }

        lanes->repaint (roundToInt (lastPlayheadX) - 2, 0, 5, lanes->getHeight());
        lanes->repaint (roundToInt (x) - 2, 0, 5, lanes->getHeight());
        if (tempoLane->isVisible())
        {
            tempoLane->repaint (roundToInt (lastPlayheadX) - 2, 0, 5, tempoLane->getHeight());
            tempoLane->repaint (roundToInt (x) - 2, 0, 5, tempoLane->getHeight());
        }
        lastPlayheadX = x;
    }
}

void ArrangementView::reveal (int trackId, double beat)
{
    const double visibleBeats = lanes->getWidth() / pxPerBeat;
    if (beat < scrollBeats || beat > scrollBeats + visibleBeats * 0.85)
        hbar.setCurrentRangeStart (jmax (0.0, beat - visibleBeats * 0.25));
    for (size_t i = 0; i < ctx.edit.tracks.size() && i < trackTops.size(); ++i)
    {
        if (ctx.edit.tracks[i]->id != trackId || trackTops[i] < 0)
            continue;
        const int top = trackTops[i];
        if (top < scrollY || top + theme::trackHeight > scrollY + lanes->getHeight())
            vbar.setCurrentRangeStart (jmax (0, top - theme::trackHeight));
    }
    if (trackId >= 0)
        ctx.selectTrack (trackId);
    ctx.edit.insertMarker = beat;
    if (! ctx.engine.isPlaying())
        ctx.engine.seekTo (beat);
    ctx.edit.sendChangeMessage();
    repaint();
}

Rectangle<int> ArrangementView::screenAreaFor (int trackId, double beat) const
{
    int y = 0;
    for (int i = 0; i < (int) ctx.edit.tracks.size(); ++i)
        if (ctx.edit.tracks[(size_t) i]->id == trackId)
            y = jmax (0, trackTop (i)) + 10;
    const auto x = roundToInt (jlimit (0.0f, (float) lanes->getWidth(), beatToX (beat)));
    return lanes->localAreaToGlobal (Rectangle<int> (x - 2, y - 2, 4, 4));
}

void ArrangementView::scrollToPlayhead()
{
    const double visibleBeats = lanes->getWidth() / pxPerBeat;
    hbar.setCurrentRangeStart (jmax (0.0, ctx.engine.getPlayheadBeats() - visibleBeats * 0.1));
}

double ArrangementView::gridStep() const
{
    const double barLen = ctx.edit.beatsPerBar();
    for (double step : { 0.125, 0.25, 0.5, 1.0 })
        if (step * pxPerBeat >= 14.0)
            return step;

    double step = barLen;
    while (step * pxPerBeat < 14.0)
        step *= 2.0;
    return step;
}

double ArrangementView::snap (double beat, bool bypass) const
{
    if (bypass)
        return beat;
    const double step = gridStep();
    return std::round (beat / step) * step;
}

int ArrangementView::trackIndexAtY (int laneY) const
{
    const int y = laneY + scrollY;
    for (auto& row : rows)
        if (y >= row.y && y < row.y + row.height)
            return row.trackIndex;   // -1 for group rows
    return -1;
}

void ArrangementView::zoom (double factor, float anchorX)
{
    const double anchorBeat = xToBeat (anchorX);
    pxPerBeat = jlimit (1.0, 400.0, pxPerBeat * factor);
    scrollBeats = jmax (0.0, anchorBeat - anchorX / pxPerBeat);
    updateScrollBars();
    repaint();
}

void ArrangementView::updateScrollBars()
{
    const double visibleBeats = jmax (1.0, lanes->getWidth() / pxPerBeat);
    const double total = jmax (ctx.edit.getEndBeat() + ctx.edit.beatsPerBar() * 16.0, scrollBeats + visibleBeats);
    hbar.setRangeLimits (0.0, total, dontSendNotification);
    hbar.setCurrentRange (scrollBeats, visibleBeats, dontSendNotification);

    const int totalHeight = contentHeight + 120;
    vbar.setRangeLimits (0.0, jmax (totalHeight, lanes->getHeight()), dontSendNotification);
    vbar.setCurrentRange (scrollY, lanes->getHeight(), dontSendNotification);
    scrollY = (int) vbar.getCurrentRangeStart();
}

void ArrangementView::scrollBarMoved (ScrollBar* bar, double start)
{
    if (bar == &hbar)
        scrollBeats = jmax (0.0, start);
    else
    {
        scrollY = (int) start;
        resized();
    }
    repaint();
}

void ArrangementView::paint (Graphics& g)
{
    g.fillAll (theme::window);
    g.setColour (theme::panel);
    g.fillRect (0, 0, theme::headerWidth, theme::rulerHeight);
    g.setColour (theme::border);
    g.drawHorizontalLine (theme::rulerHeight - 1, 0.0f, (float) theme::headerWidth);
    if (keyLaneShown)
    {
        const int y = keyLaneTop();
        g.setColour (theme::window);
        g.fillRect (0, y, theme::headerWidth, theme::keyLaneHeight);
        g.setColour (theme::textDim);
        g.setFont (theme::font (11.5f));
        g.drawText ("Key", 10, y, theme::headerWidth - 20, theme::keyLaneHeight, Justification::centredLeft);
        g.setColour (theme::border);
        g.drawHorizontalLine (y + theme::keyLaneHeight - 1, 0.0f, (float) theme::headerWidth);
    }
}

void ArrangementView::updateTrackKeyStrips()
{
    // One strip per track with keys of its own; kept (not remade) while the track keeps them,
    // so a strip isn't deleted under the mouse.
    for (int i = trackKeyStrips.size(); --i >= 0;)
    {
        auto t = trackKeyStrips[i]->getTrack();
        if (t->keys.empty() || std::find (ctx.edit.tracks.begin(), ctx.edit.tracks.end(), t) == ctx.edit.tracks.end())
            trackKeyStrips.remove (i);
    }
    for (auto& t : ctx.edit.tracks)
    {
        if (t->keys.empty())
            continue;
        bool have = false;
        for (auto* s : trackKeyStrips)
            have = have || s->getTrack() == t;
        if (! have)
            lanes->addAndMakeVisible (trackKeyStrips.add (new KeyLane (*this, t)));
    }
}

void ArrangementView::setKeyLaneShown (bool shown)
{
    if (shown == keyLaneShown)
        return;
    keyLaneShown = shown;
    ctx.settings.setValue ("keyLane", shown);
    keyLane->setVisible (shown);
    resized();
    repaint();
}

bool ArrangementView::isTempoLaneShown() const
{
    return ctx.edit.tempoLane.hasContent() ? ctx.edit.tempoLane.shown : tempoLaneWanted;
}

void ArrangementView::setTempoLaneShown (bool shown)
{
    if (shown == isTempoLaneShown())
        return;
    if (ctx.edit.tempoLane.hasContent())
    {
        ctx.edit.tempoLane.shown = shown;
        ctx.edit.markDirty();
    }
    // (Clearing the lane later leaves it as it's shown now.)
    tempoLaneWanted = shown;
    ctx.settings.setValue ("tempoLane", shown);
    resized();
    repaint();
}

void ArrangementView::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (theme::rulerHeight);
    top.removeFromLeft (theme::headerWidth);
    top.removeFromRight (vbar.getWidth() > 0 ? 10 : 0);
    ruler->setBounds (top);
    const bool tempoShown = isTempoLaneShown();
    tempoLane->setVisible (tempoShown);
    tempoHeader->setVisible (tempoShown);
    if (tempoShown)
    {
        tempoHeader->tick();
        auto strip = r.removeFromTop (TempoLaneView::kHeight);
        tempoHeader->setBounds (strip.removeFromLeft (theme::headerWidth));
        strip.removeFromRight (vbar.getWidth() > 0 ? 10 : 0);
        tempoLane->setBounds (strip);
    }
    if (keyLaneShown)
    {
        auto strip = r.removeFromTop (theme::keyLaneHeight);
        strip.removeFromLeft (theme::headerWidth);
        strip.removeFromRight (vbar.getWidth() > 0 ? 10 : 0);
        keyLane->setBounds (strip);
    }

    auto bottom = r.removeFromBottom (10);
    hbar.setBounds (bottom.withTrimmedLeft (theme::headerWidth).withTrimmedRight (10));

    vbar.setBounds (r.removeFromRight (10));
    auto left = r.removeFromLeft (theme::headerWidth);
    lanes->setBounds (r);
    // Clamp the scroll position to this content first: after switching to a shorter
    // project the old position would put every header out of sight.
    updateScrollBars();

    auto buttons = left.removeFromBottom (32).reduced (8, 5);
    addAudioButton.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2 - 2));
    buttons.removeFromLeft (4);
    addMidiButton.setBounds (buttons);

    headerHolder.setBounds (left);
    for (auto* s : trackKeyStrips)
    {
        const auto t = s->getTrack();
        int index = -1;
        for (size_t i = 0; i < ctx.edit.tracks.size(); ++i)
            if (ctx.edit.tracks[i] == t)
                index = (int) i;
        s->setVisible (keyLaneShown && isTrackShown (index));
        if (s->isVisible())
            s->setBounds (0, trackTop (index) + theme::trackHeight - kTrackKeyHeight, lanes->getWidth(), kTrackKeyHeight);
    }
    for (int i = 0; i < headers.size(); ++i)
    {
        headers[i]->setVisible (isTrackShown (i));
        if (isTrackShown (i))
            headers[i]->setBounds (0, trackTop (i), left.getWidth(), theme::trackHeight);
    }
    for (auto* gh : groupHeaders)
    {
        gh->setVisible (false);
        for (auto& row : rows)
            if (row.group == gh->group)
            {
                gh->setBounds (0, row.y - scrollY, left.getWidth(), row.height);
                gh->setVisible (true);
            }
    }
    {
        int n = 0;
        for (auto& row : rows)
        {
            if (! row.isLane())
                continue;
            if (n < laneViews.size())
            {
                laneViews[n]->setBounds (0, row.y - scrollY, lanes->getWidth(), row.height);
                laneHeaders[n]->setBounds (0, row.y - scrollY, left.getWidth(), row.height);
            }
            ++n;
        }
    }

    updateScrollBars();
}

//==============================================================================
std::vector<ArrangementView::SelectedClip> ArrangementView::getSelectedClips() const
{
    auto wanted = ctx.selection.clips;
    if (ctx.selection.clipId >= 0)
        wanted.insert ({ ctx.selection.clipTrackId, ctx.selection.clipId });

    std::vector<SelectedClip> out;
    for (int i = 0; i < (int) ctx.edit.tracks.size(); ++i)
    {
        auto& t = ctx.edit.tracks[(size_t) i];
        std::vector<SelectedClip> onTrack;
        for (auto& c : t->clips)
            if (wanted.count ({ t->id, c.id }) > 0)
                onTrack.push_back ({ t, i, &c });
        std::sort (onTrack.begin(), onTrack.end(), [] (const SelectedClip& a, const SelectedClip& b) { return a.clip->start < b.clip->start; });
        out.insert (out.end(), onTrack.begin(), onTrack.end());
    }
    return out;
}

int ArrangementView::numSelectedClips() const
{
    return (int) getSelectedClips().size();
}

std::vector<Edit::SessionItem> ArrangementView::gatherSelection (double& blockEnd, int& topTrack) const
{
    std::set<std::pair<int, int>> picked;
    blockEnd = 0.0;
    for (auto& s : getSelectedClips())
    {
        picked.insert ({ s.track->id, s.clip->id });
        blockEnd = jmax (blockEnd, s.clip->end());
    }
    return ctx.edit.arrangementItems (picked, topTrack);
}

int ArrangementView::placeClips (const std::vector<Edit::SessionItem>& clips, double atBeat, int topTrackIndex)
{
    int skipped = 0;
    std::set<std::pair<int, int>> placed;
    for (auto& c : clips)
    {
        const int index = topTrackIndex + c.trackOffset;
        if (index < 0 || index >= (int) ctx.edit.tracks.size() || ctx.edit.tracks[(size_t) index]->kind != c.kind)
        {
            ++skipped;
            continue;
        }

        auto& track = *ctx.edit.tracks[(size_t) index];
        Clip copy = c.clip;
        copy.id = ctx.edit.newId();
        ctx.edit.placeClip (copy, atBeat + c.clip.start);
        ctx.edit.clearRange (track, copy.start, copy.end());
        track.clips.push_back (copy);
        placed.insert ({ track.id, copy.id });
    }

    if (! placed.empty())
    {
        ctx.selection.trackId = ctx.edit.tracks[(size_t) jlimit (0, (int) ctx.edit.tracks.size() - 1, topTrackIndex)]->id;
        ctx.setClipSelection (placed);
    }
    return skipped;
}

bool ArrangementView::deleteSelectedClip()
{
    if (hasRange())
        return deleteRange();
    const auto selected = getSelectedClips();
    if (selected.empty())
        return false;

    std::vector<std::pair<std::shared_ptr<Track>, int>> doomed;   // ids: erasing moves the clips
    for (auto& s : selected)
        doomed.push_back ({ s.track, s.clip->id });

    ctx.edit.beginClipEdit();
    for (auto& [track, id] : doomed)
    {
        const int index = track->indexOfClip (id);
        if (index >= 0)
            track->clips.erase (track->clips.begin() + index);
    }
    ctx.clearClipSelection();
    ctx.edit.changed();
    return true;
}

void ArrangementView::duplicateSelectedClip()
{
    if (hasRange())
    {
        // A range: a copy of it right after it (clips and automation), which becomes the range.
        const auto r = ctx.range;
        const auto block = ctx.edit.copyRange (r);
        int top = -1;
        for (int i = (int) ctx.edit.tracks.size(); --i >= 0;)
            if (r.trackIds.count (ctx.edit.tracks[(size_t) i]->id) > 0)
                top = i;
        if (block.empty() || top < 0)
            return;
        ctx.edit.commitUndoStep();
        const auto result = ctx.edit.pasteRange (block, top, r.to);
        ctx.edit.labelNextStep ("Duplicated " + describeRange(), false);
        ctx.edit.changed();
        ctx.edit.commitUndoStep();
        ctx.setRange ({ result.from, result.to, r.trackIds });
        return;
    }
    double end = 0.0;
    int top = 0;
    const auto block = gatherSelection (end, top);
    if (block.empty())
        return;

    ctx.edit.beginClipEdit();
    placeClips (block, end, top);
    ctx.edit.changed();
}

bool ArrangementView::copySelectedClips()
{
    if (hasRange())
        return copyRange();
    double end = 0.0;
    int top = 0;
    auto block = gatherSelection (end, top);
    if (block.empty())
        return false;

    ctx.clipboard = std::move (block);
    ctx.rangeClipboard = {};
    ctx.showStatus (ctx.clipboard.size() == 1 ? String ("Copied 1 clip. Click where it should go, here or in the Launch view, and paste (Cmd/Ctrl+V).")
                                          : "Copied " + String ((int) ctx.clipboard.size()) + " clips. Click where they should go, here or in the Launch view, and paste (Cmd/Ctrl+V).");
    return true;
}

bool ArrangementView::cutSelectedClips()
{
    if (hasRange())
        return cutRange();
    if (! copySelectedClips())
        return false;
    deleteSelectedClip();
    ctx.showStatus (ctx.clipboard.size() == 1 ? String ("Cut 1 clip.") : "Cut " + String ((int) ctx.clipboard.size()) + " clips.");
    return true;
}

void ArrangementView::pasteClips()
{
    if (! ctx.rangeClipboard.empty())
    {
        pasteRange();
        return;
    }
    if (ctx.clipboard.empty())
    {
        ctx.showStatus ("Nothing to paste. Select a clip and copy it first (Cmd/Ctrl+C).");
        return;
    }

    int top = -1;
    for (int i = 0; i < (int) ctx.edit.tracks.size(); ++i)
        if (ctx.edit.tracks[(size_t) i]->id == ctx.selection.trackId)
            top = i;
    if (top < 0)
    {
        ctx.showStatus ("Click a track to choose where to paste.");
        return;
    }

    int fits = 0;
    for (auto& c : ctx.clipboard)
    {
        const int index = top + c.trackOffset;
        fits += (index < (int) ctx.edit.tracks.size() && ctx.edit.tracks[(size_t) index]->kind == c.kind) ? 1 : 0;
    }
    if (fits == 0)
    {
        auto kind = ctx.clipboard.front().kind == TrackKind::midi ? "a MIDI" : "an audio";
        ctx.showStatus (ctx.clipboard.size() == 1 ? String ("That's ") + kind + " clip: paste it on " + kind + " track."
                                              : String ("The clips don't fit here: paste on tracks of the same kind (audio or MIDI)."));
        return;
    }

    ctx.edit.beginClipEdit();
    const double at = ctx.edit.insertMarker;
    const int skipped = placeClips (ctx.clipboard, at, top);

    // Move the start marker past what was pasted, so pasting again lines up after it.
    double length = 0.0;
    for (auto& c : ctx.clipboard)
        length = jmax (length, c.clip.end());
    ctx.edit.insertMarker = at + length;
    if (! ctx.engine.isPlaying())
        ctx.engine.seekTo (ctx.edit.insertMarker);
    ctx.edit.changed();

    if (skipped > 0)
        ctx.showStatus ("Pasted. " + String (skipped) + (skipped == 1 ? " clip didn't" : " clips didn't")
                        + " fit: there was no track of the same kind (audio or MIDI) for it.");
}

namespace
{
/** Join Clips on long audio: renders the joined WAVs off the message thread, with a progress
    bar and Cancel. Applying them happens back on the message thread, as one undo step. */
class JoinThread : public ThreadWithProgressWindow
{
public:
    using Done = std::function<void (std::vector<JoinPlan>, std::vector<File>, std::vector<String>, bool cancelled)>;

    JoinThread (std::vector<JoinPlan> p, AudioFormatManager& f, Done d)
        : ThreadWithProgressWindow ("Joining clips...", true, true, 10000, "Cancel"),
          plans (std::move (p)), formats (f), done (std::move (d)) {}

    void run() override
    {
        double total = 0.0;
        for (auto& p : plans)
            total += jmax (0.001, p.seconds());
        double before = 0.0;
        for (auto& p : plans)
        {
            const double share = jmax (0.001, p.seconds());
            File wav;
            const auto r = renderJoin (p, formats, wav, [&] (double x)
            {
                setProgress ((before + x * share) / total);
                return ! threadShouldExit();
            });
            wavs.push_back (wav);
            errors.push_back (r.failed() ? r.getErrorMessage() : String());
            before += share;
            if (threadShouldExit())
                return;
        }
    }

    void threadComplete (bool cancelled) override
    {
        wavs.resize (plans.size());
        errors.resize (plans.size(), "Cancelled.");
        done (std::move (plans), std::move (wavs), std::move (errors), cancelled);
        MessageManager::callAsync ([this] { delete this; });
    }

private:
    std::vector<JoinPlan> plans;
    AudioFormatManager& formats;
    Done done;
    std::vector<File> wavs;
    std::vector<String> errors;
};
} // namespace

void ArrangementView::joinSelectedClips()
{
    const auto selected = getSelectedClips();
    if (selected.size() < 2)
    {
        ctx.showStatus ("Select two or more clips on a track to join them (Cmd/Ctrl- or Shift-click, or drag a box around them).");
        return;
    }

    // One join per track.
    std::map<int, std::vector<int>> byTrack;
    for (auto& s : selected)
        byTrack[s.track->id].push_back (s.clip->id);

    bool any = false;
    for (auto& [trackId, ids] : byTrack)
        any = any || ids.size() >= 2;
    if (! any)
    {
        ctx.showStatus ("Clips are joined per track: select two or more clips on the same track.");
        return;
    }

    for (auto& [trackId, ids] : byTrack)
    {
        auto track = ctx.edit.findTrack (trackId);
        if (track != nullptr && ids.size() >= 2 && track->isAudio())
            for (int id : ids)
                if (auto* c = track->findClip (id); c != nullptr && ! c->file.existsAsFile())
                {
                    ctx.showStatus ("Can't join: " + c->file.getFileName() + " is missing.");
                    return;
                }
    }

    std::vector<JoinPlan> plans;
    double audioSeconds = 0.0;
    for (auto& [trackId, ids] : byTrack)
        if (auto track = ctx.edit.findTrack (trackId); track != nullptr && ids.size() >= 2)
        {
            plans.push_back (planJoin (ctx.edit, *track, ids));
            if (plans.back().isAudio() && plans.back().problem.isEmpty())
                audioSeconds += plans.back().seconds();
        }

    // Short joins happen at once; long audio renders off the message thread, with a progress bar.
    if (audioSeconds < 120.0)
    {
        std::vector<File> wavs;
        std::vector<String> errors;
        for (auto& p : plans)
        {
            File wav;
            const auto r = renderJoin (p, ctx.pool.formats, wav);
            wavs.push_back (wav);
            errors.push_back (r.failed() ? r.getErrorMessage() : String());
        }
        applyJoins (plans, wavs, errors);
        return;
    }

    if (ctx.engine.isPlaying())
        ctx.engine.stop();
    Component::SafePointer<ArrangementView> safe (this);
    auto* thread = new JoinThread (std::move (plans), ctx.pool.formats,
                                   [safe] (std::vector<JoinPlan> p, std::vector<File> wavs, std::vector<String> errors, bool cancelled)
    {
        if (safe == nullptr || cancelled)
        {
            for (auto& w : wavs)
                w.deleteFile();
            if (safe != nullptr)
                safe->ctx.showStatus ("Stopped joining: nothing changed.");
            return;
        }
        safe->applyJoins (p, wavs, errors);
    });
    thread->launchThread();
}

void ArrangementView::applyJoins (const std::vector<JoinPlan>& plans, const std::vector<File>& wavs, const std::vector<String>& errors)
{
    ctx.edit.beginClipEdit();
    std::set<std::pair<int, int>> joined;
    String problem;
    bool stopped = false;   // following the song's tempo
    for (size_t i = 0; i < plans.size(); ++i)
    {
        auto& plan = plans[i];
        if (errors[i].isNotEmpty())
        {
            problem = errors[i];
            continue;
        }
        auto track = ctx.edit.findTrack (plan.trackId);
        if (track == nullptr)
        {
            wavs[i].deleteFile();
            problem = "The track was removed while its clips were being joined.";
            continue;
        }

        int newId = -1;
        auto r = applyJoin (ctx.edit, *track, plan, wavs[i], newId);
        if (r.failed())
            problem = r.getErrorMessage();
        else
        {
            joined.insert ({ plan.trackId, newId });
            stopped = stopped || plan.stopsFollowing();
        }
    }

    if (joined.empty())
    {
        ctx.edit.discardUncommitted();
        ctx.showStatus (problem);
        return;
    }

    ctx.setClipSelection (joined);
    ctx.edit.changed();
    ctx.showStatus (problem.isNotEmpty() ? "Joined, except: " + problem
                                         : joined.size() == 1 ? String ("Joined into one clip.") + String (stopped ? " Its tempo changes are in the audio now, so it won't follow the song's tempo from here on." : "")
                                         : "Joined into one clip per track." + String (stopped ? " Tempo changes are in the audio now, so it won't follow the song's tempo from here on." : ""));
}

void ArrangementView::selectAllClips()
{
    clearRange();
    std::set<std::pair<int, int>> all;
    for (auto& t : ctx.edit.tracks)
        for (auto& c : t->clips)
            all.insert ({ t->id, c.id });
    ctx.setClipSelection (all);
    repaint();
}

//==============================================================================
// Range selection
String ArrangementView::describeRange() const
{
    const auto& r = ctx.range;
    const auto list = ctx.edit.rangeTracks (r);
    const String on = list.size() == 1 ? "\"" + list.front()->name + "\"" : String ((int) list.size()) + " tracks";
    return bounce::barsText (ctx.edit, r.from, r.to) + " on " + on;
}

void ArrangementView::clearRange()
{
    if (hasRange())
        ctx.setRange ({});
    repaint();
}

bool ArrangementView::copyRange()
{
    if (! hasRange())
        return false;
    ctx.rangeClipboard = ctx.edit.copyRange (ctx.range);
    ctx.rangeClipboardChanged();
    const auto& b = ctx.rangeClipboard;
    ctx.showStatus ("Copied " + describeRange() + " (" + String (b.numClips()) + (b.numClips() == 1 ? " clip" : " clips")
                    + (b.numLanes() > 0 ? ", " + String (b.numLanes()) + (b.numLanes() == 1 ? " automation lane" : " automation lanes") : String())
                    + "). Select where it should go and paste (Cmd/Ctrl+V).");
    return true;
}

bool ArrangementView::deleteRange()
{
    if (! hasRange())
        return false;
    const auto words = describeRange();
    ctx.edit.commitUndoStep();
    if (! ctx.edit.deleteRange (ctx.range))
    {
        ctx.showStatus ("There's nothing in " + words + " to delete.");
        return true;
    }
    ctx.edit.labelNextStep ("Deleted " + words, false);
    ctx.edit.changed();
    ctx.edit.commitUndoStep();
    repaint();
    return true;
}

bool ArrangementView::cutRange()
{
    if (! copyRange())
        return false;
    const auto words = describeRange();
    ctx.edit.commitUndoStep();
    if (ctx.edit.deleteRange (ctx.range))
    {
        ctx.edit.labelNextStep ("Cut " + words, false);
        ctx.edit.changed();
        ctx.edit.commitUndoStep();
    }
    ctx.showStatus ("Cut " + words + ". Select where it should go and paste (Cmd/Ctrl+V).");
    repaint();
    return true;
}

void ArrangementView::pasteRange()
{
    const auto& block = ctx.rangeClipboard;
    if (block.empty())
        return;
    // At the range's start, from its first track; else at the start marker, from the selected track.
    double at = ctx.edit.insertMarker;
    int top = -1;
    if (hasRange())
    {
        at = ctx.range.from;
        for (int i = (int) ctx.edit.tracks.size(); --i >= 0;)
            if (ctx.range.trackIds.count (ctx.edit.tracks[(size_t) i]->id) > 0)
                top = i;
    }
    else
        for (int i = 0; i < (int) ctx.edit.tracks.size(); ++i)
            if (ctx.edit.tracks[(size_t) i]->id == ctx.selection.trackId)
                top = i;
    if (top < 0)
    {
        ctx.showStatus ("Click a track to choose where to paste.");
        return;
    }

    ctx.edit.commitUndoStep();
    const auto result = ctx.edit.pasteRange (block, top, at);
    if (result.trackIds.empty())
    {
        ctx.edit.discardUncommitted();
        const String kind = block.parts.front().kind == TrackKind::midi ? "MIDI" : "audio";
        ctx.showStatus ("That range is on " + kind + " tracks: paste it on " + (kind == "MIDI" ? String ("a MIDI") : String ("an audio")) + " track.");
        return;
    }
    const auto bpb = ctx.edit.beatsPerBar();
    const auto bar = String (1.0 + at / bpb, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    ctx.edit.labelNextStep ("Pasted a range at bar " + bar, false);
    // The start marker goes past it, so pasting again lines up after it.
    ctx.range = {};
    ctx.edit.insertMarker = result.to;
    if (! ctx.engine.isPlaying())
        ctx.engine.seekTo (ctx.edit.insertMarker);
    ctx.edit.changed();
    ctx.edit.commitUndoStep();
    ctx.setClipSelection (result.clips);

    String note;
    if (result.skippedParts > 0)
        note << " " << result.skippedParts << (result.skippedParts == 1 ? " track" : " tracks") << " of it had no track of the same kind (audio or MIDI) to go on.";
    if (! result.skippedLanes.isEmpty())
        note << " Left out (the track has no such control): " << result.skippedLanes.joinIntoString (", ") << ".";
    ctx.showStatus ("Pasted at bar " + bar + "." + note);
    repaint();
}

void ArrangementView::splitAtRange()
{
    if (! hasRange())
        return;
    const auto r = ctx.range;
    ctx.edit.commitUndoStep();
    int splits = 0;
    for (auto& t : ctx.edit.rangeTracks (r))
        for (const double at : { r.from, r.to })
        {
            std::vector<int> ids;
            for (auto& c : t->clips)
                if (at > c.start + 1.0e-6 && at < c.end() - 1.0e-6)
                    ids.push_back (c.id);
            for (int id : ids)
                splits += ctx.edit.splitClip (*t, id, at) >= 0 ? 1 : 0;
        }
    if (splits == 0)
    {
        ctx.showStatus ("No clip crosses the range's edges, so there's nothing to split.");
        return;
    }
    ctx.edit.labelNextStep ("Split clips at " + describeRange(), false);
    ctx.edit.changed();
    ctx.edit.commitUndoStep();
    repaint();
}

namespace
{
/** Bounce to a sampler: the render off the message thread, with a progress bar and Cancel. */
class RangeBounceThread : public ThreadWithProgressWindow
{
public:
    using Done = std::function<void (bounce::Bounced)>;
    RangeBounceThread (Engine& e, bounce::RangePlan p, File f, Done d)
        : ThreadWithProgressWindow ("Bouncing " + p.name + "...", true, true, 10000, "Cancel"),
          engine (e), plan (std::move (p)), folder (std::move (f)), done (std::move (d)) {}

    void run() override
    {
        result = bounce::renderRange (engine, plan, folder, [this] (double p)
        {
            setProgress (p);
            return ! threadShouldExit();
        });
    }

    void threadComplete (bool) override
    {
        done (std::move (result));
        MessageManager::callAsync ([this] { delete this; });
    }

private:
    Engine& engine;
    bounce::RangePlan plan;
    File folder;
    Done done;
    bounce::Bounced result;
};
}

void ArrangementView::bounceRange (int trackId, bool newTrack, bool keys, int pad)
{
    if (! hasRange())
        return;
    namespace smp = devices::sampler;
    const auto& limits = keys ? devices::keys::kLimits : smp::kPadLimits;
    const auto range = ctx.range;
    const auto plan = bounce::planRange (ctx.edit, range, ctx.engine.getSampleRate(), limits.maxSeconds, limits.maxBytes,
                                         String (limits.takes) + " " + limits.verb);
    if (plan.problem.isNotEmpty())
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::NoIcon, "Can't bounce " + describeRange(), plan.problem);
        return;
    }
    if (ctx.engine.isRecording())
    {
        ctx.showStatus ("Stop recording first, then bounce.");
        return;
    }
    if (ctx.engine.isPlaying())
        ctx.engine.stop();
    ctx.edit.ensureWorkDir();

    bounce::SamplerTarget target;
    target.trackId = trackId;
    target.newTrack = newTrack;
    target.keys = keys;
    target.pad = pad;
    const int lastTrack = ctx.edit.rangeTracks (range).back()->id;
    auto* context = &ctx;
    Component::SafePointer<ArrangementView> self (this);
    auto* thread = new RangeBounceThread (ctx.engine, plan, ctx.edit.getAudioDir(), [context, plan, target, lastTrack, self] (bounce::Bounced r)
    {
        if (r.error.isNotEmpty())
        {
            if (r.cancelled)
                context->showStatus (r.error);
            else
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::NoIcon, "Couldn't bounce " + plan.name, r.error);
            return;
        }
        auto& edit = context->edit;
        auto& engine = context->engine;
        edit.commitUndoStep();
        const auto loaded = bounce::loadOntoSampler (edit, r.file, plan.name, target,
                                                     [&engine] (const PluginDescription& d, String& error) { return engine.makeSlot (d, {}, error); },
                                                     lastTrack);
        if (loaded.error.isNotEmpty())
        {
            edit.discardUncommitted();
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::NoIcon, "Couldn't bounce " + plan.name, loaded.error);
            return;
        }
        edit.labelNextStep (loaded.label, false);
        edit.changed();
        edit.commitUndoStep();
        if (target.newTrack)
            context->selectTrack (loaded.trackId);
        context->showStatus (loaded.said);
        if (self != nullptr)
            self->repaint();
    });
    thread->launchThread();
}

void ArrangementView::showRangeMenu (Rectangle<int> screenArea)
{
    if (! hasRange())
        return;
    namespace smp = devices::sampler;
    const String cmd = SystemStats::getOperatingSystemType() & SystemStats::MacOSX ? "Cmd+" : "Ctrl+";
    PopupMenu m;
    m.addSectionHeader (describeRange().replaceSection (0, 1, "B"));
    auto add = [&m] (const String& text, const String& keys, bool enabled, std::function<void()> action)
    {
        PopupMenu::Item i (text);
        i.shortcutKeyDescription = keys;
        i.isEnabled = enabled;
        i.action = std::move (action);
        m.addItem (i);
    };
    add ("Cut", cmd + "X", true, [this] { cutRange(); });
    add ("Copy", cmd + "C", true, [this] { copyRange(); });
    add ("Paste", cmd + "V", ! ctx.rangeClipboard.empty(), [this] { pasteRange(); });
    add ("Duplicate", cmd + "D", true, [this] { duplicateSelectedClip(); });
    add ("Delete", "Delete", true, [this] { deleteRange(); });
    add ("Split Clips at Range Edges", cmd + "E", true, [this] { splitAtRange(); });
    m.addSeparator();

    // Bounce: onto a pad of any track's Drum Sampler, or into a Keys Sampler, or a new track with one.
    PopupMenu drum, keys;
    for (auto& t : ctx.edit.tracks)
    {
        const int id = t->id;
        if (bounce::hasDrumSampler (*t))
        {
            devices::DrumSampler* d = nullptr;
            for (auto& p : t->plugins)
                if (auto* x = dynamic_cast<devices::DrumSampler*> (p->instance.get()))
                    d = d != nullptr ? d : x;
            PopupMenu pads;
            const int empty = d->nextEmptyPad (0);
            pads.addItem (PopupMenu::Item (empty >= 0 ? "First Empty Pad (" + String (smp::pads()[(size_t) empty].label) + ")" : String ("First Empty Pad"))
                              .setEnabled (empty >= 0).setAction ([this, id] { bounceRange (id, false, false, -1); }));
            pads.addSeparator();
            for (int pad = 0; pad < smp::kNumPads; ++pad)
            {
                const auto file = d->fileOn (pad);
                String text = String (pad + 1) + "  " + smp::pads()[(size_t) pad].label;
                if (file != File())
                    text << "  (replaces " << file.getFileNameWithoutExtension() << ")";
                pads.addItem (PopupMenu::Item (text).setAction ([this, id, pad] { bounceRange (id, false, false, pad); }));
            }
            drum.addSubMenu (t->name, pads);
        }
        if (bounce::hasKeysSampler (*t))
            keys.addItem (PopupMenu::Item (t->name).setAction ([this, id] { bounceRange (id, false, true, -1); }));
    }
    if (drum.getNumItems() > 0)
        drum.addSeparator();
    drum.addItem (PopupMenu::Item ("New Drum Sampler Track").setAction ([this] { bounceRange (-1, true, false, -1); }));
    if (keys.getNumItems() > 0)
        keys.addSeparator();
    keys.addItem (PopupMenu::Item ("New Keys Sampler Track").setAction ([this] { bounceRange (-1, true, true, -1); }));
    m.addSubMenu ("Bounce to Drum Sampler Pad", drum);
    m.addSubMenu ("Bounce to Keys Sampler", keys);
    m.addSeparator();
    add ("Deselect Range", "Esc", true, [this] { clearRange(); });
    m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (screenArea));
}

void ArrangementView::copySelectedToSession()
{
    int topTrack = -1;
    auto picked = ctx.selection.clips;
    if (ctx.selection.clipId >= 0)
        picked.insert ({ ctx.selection.clipTrackId, ctx.selection.clipId });
    const auto items = ctx.edit.arrangementItems (picked, topTrack);
    if (items.empty())
        return;
    // The first rows where every slot they need is free.
    int row = 0;
    auto free = [&]
    {
        for (auto& i : items)
            if (ctx.edit.slotClip (*ctx.edit.tracks[(size_t) (topTrack + i.trackOffset)], row + i.rowOffset) != nullptr)
                return false;
        return true;
    };
    while (! free())
        ++row;
    ctx.edit.commitUndoStep();
    const auto placed = ctx.edit.placeInSlots (items, topTrack, row);
    if (placed.empty())
    {
        ctx.showStatus ("There's no room for that in the Launch view: a song can have at most " + String (Edit::kMaxScenes) + " scenes.");
        return;
    }
    ctx.edit.labelNextStep ("Copied " + (placed.size() == 1 ? String ("a clip") : String ((int) placed.size()) + " clips") + " to the Launch view", false);
    ctx.edit.changed();
    ctx.selectSlots (placed, *placed.begin());
    ctx.showStatus ("Copied to the Launch view, in " + ctx.edit.sceneName (row) + ". Tab shows it.");
}

//==============================================================================
bool ArrangementView::isInterestedInDragSource (const SourceDetails& d)
{
    return ctx.clipDrag != nullptr && d.description.toString() == ClipDrag::description;
}

void ArrangementView::updateDrop (const SourceDetails& d)
{
    const auto p = lanes->getLocalPoint (this, d.localPosition);
    const auto& drag = *ctx.clipDrag;
    const int over = drag.fromSession && lanes->getLocalBounds().contains (p) ? trackIndexAtY (p.y) : -1;
    dropTrack = over >= 0 ? jmax (0, over - drag.grabTrack) : -1;
    // The bar under the pointer.
    const double bar = ctx.edit.beatsPerBar();
    dropBeat = jmax (0.0, std::floor (xToBeat ((float) p.x) / bar + 1.0e-9) * bar);
    dropFits = dropTrack >= 0 && ctx.edit.fitsInSlots (drag.items, dropTrack, 0);
    lanes->repaint();
}

void ArrangementView::itemDragMove (const SourceDetails& d)   { updateDrop (d); }

void ArrangementView::itemDragExit (const SourceDetails&)
{
    dropTrack = -1;
    lanes->repaint();
}

void ArrangementView::itemDropped (const SourceDetails& d)
{
    updateDrop (d);
    const auto drag = ctx.clipDrag;
    const int track = dropTrack;
    const bool fits = dropFits;
    ctx.clipDrag = nullptr;
    dropTrack = -1;
    lanes->repaint();
    if (track < 0)
        return;
    if (! fits)
    {
        ctx.showStatus ("That doesn't fit there: audio clips go on audio tracks, and MIDI clips on MIDI tracks.");
        return;
    }
    ctx.edit.commitUndoStep();
    const auto placed = ctx.edit.placeOnArrangement (drag->items, track, dropBeat);
    ctx.edit.labelNextStep ("Copied " + (placed.size() == 1 ? String ("a launch clip") : String ((int) placed.size()) + " launch clips") + " to the arrangement", false);
    ctx.edit.changed();
    ctx.setClipSelection (placed);
}

void ArrangementView::splitSelectedClip()
{
    if (hasRange())
    {
        splitAtRange();
        return;
    }
    const double at = ctx.edit.insertMarker;
    std::vector<std::pair<std::shared_ptr<Track>, int>> targets;   // ids: splitting adds clips
    for (auto& s : getSelectedClips())
        if (at > s.clip->start && at < s.clip->end())
            targets.push_back ({ s.track, s.clip->id });

    if (targets.empty())
    {
        ctx.showStatus ("Place the start marker inside the selected clip to split it.");
        return;
    }

    ctx.edit.beginClipEdit();
    std::set<std::pair<int, int>> rights;
    for (auto& [track, id] : targets)
    {
        const int newId = ctx.edit.splitClip (*track, id, at);
        if (newId >= 0)
            rights.insert ({ track->id, newId });
    }
    if (! rights.empty())
        ctx.setClipSelection (rights);
    ctx.edit.changed();
}

bool ArrangementView::isInterestedInFileDrag (const StringArray& files)
{
    for (auto& f : files)
        if (File (f).hasFileExtension ("wav;aif;aiff;flac;mp3;ogg;mid;midi"))
            return true;
    return false;
}

void ArrangementView::filesDropped (const StringArray& files, int x, int y)
{
    auto p = lanes->getLocalPoint (this, Point<int> (x, y));
    Array<File> audio, midi;
    for (auto& f : files)
        if (File (f).hasFileExtension ("wav;aif;aiff;flac;mp3;ogg"))
            audio.add (File (f));
        else if (File (f).hasFileExtension ("mid;midi"))
            midi.add (File (f));

    const int trackIndex = trackIndexAtY (p.y);
    const double at = jmax (0.0, snap (xToBeat ((float) p.x), false));
    // Samples dropped on a MIDI track with a Drum Sampler go onto its empty pads; on one with a
    // Keys Sampler, the first becomes its sample.
    if (! audio.isEmpty() && isPositiveAndBelow (trackIndex, (int) ctx.edit.tracks.size()))
        if (auto& t = ctx.edit.tracks[(size_t) trackIndex]; t->isMidi())
            for (auto& slot : t->plugins)
                if (auto* s = dynamic_cast<devices::DrumSampler*> (slot->instance.get()))
                {
                    ctx.showStatus (devices::dropOntoDrumSampler (*s, audio));
                    audio.clear();
                    break;
                }
                else if (auto* k = dynamic_cast<devices::KeysSampler*> (slot->instance.get()))
                {
                    ctx.showStatus (devices::dropOntoKeysSampler (*k, audio));
                    audio.clear();
                    break;
                }
    importFiles (audio, trackIndex, at);
    importMidiFiles (midi, trackIndex, at);
}

void ArrangementView::importMidiFiles (const Array<File>& files, int trackIndex, double atBeat)
{
    if (files.isEmpty())
        return;

    auto& edit = ctx.edit;
    edit.beginClipEdit();

    std::shared_ptr<Track> onto;
    if (trackIndex >= 0 && trackIndex < (int) edit.tracks.size() && edit.tracks[(size_t) trackIndex]->isMidi())
        onto = edit.tracks[(size_t) trackIndex];

    int clips = 0, newTracks = 0;
    double at = atBeat;
    String problem, tempoNote;
    for (auto& f : files)
    {
        const auto contents = midiimport::read (f);
        if (contents.error.isNotEmpty())
        {
            problem = f.getFileName() + ": " + contents.error;
            continue;
        }
        const auto used = midiimport::place (edit, contents, onto, at, f.getFileNameWithoutExtension());
        if (onto != nullptr && ! onto->clips.empty())
            at = onto->clips.back().end();   // several files onto one track play one after another
        clips += (int) used.size();
        if (onto == nullptr)
            newTracks += (int) used.size();
        if (contents.tempo > 0.0 && std::abs (contents.tempo - edit.tempoAt (0.0)) > 0.05 && tempoNote.isEmpty())
            tempoNote = " The file was written at " + String (contents.tempo, 1).trimCharactersAtEnd ("0").trimCharactersAtEnd (".")
                        + " BPM; it plays at the song's " + edit.tempoText() + ".";
    }

    if (clips == 0)
    {
        ctx.showStatus (problem.isNotEmpty() ? problem : "Nothing to import.");
        return;
    }
    edit.labelNextStep (files.size() == 1 ? "Imported " + files[0].getFileName() : "Imported " + String (files.size()) + " MIDI files", false);
    edit.changed();
    String status = "Imported " + String (clips) + (clips == 1 ? " MIDI clip" : " MIDI clips");
    if (newTracks > 0)
        status << " on " << newTracks << (newTracks == 1 ? " new track: add an instrument to hear it." : " new tracks: add instruments to hear them.");
    else
        status << ".";
    ctx.showStatus (status + tempoNote + (problem.isNotEmpty() ? " (" + problem + ")" : String()));
}

//==============================================================================
namespace
{
/** Finds the notes off the message thread, with a progress bar and Cancel, then hands them back. */
class ConvertThread : public ThreadWithProgressWindow
{
public:
    using Done = std::function<void (std::vector<std::pair<Clip, std::vector<Note>>>, String error)>;

    ConvertThread (std::vector<Clip> c, audiotomidi::Kind k, const TempoMap& t, AudioFormatManager& f, Done d)
        : ThreadWithProgressWindow ("Converting to MIDI...", true, true, 10000, "Cancel"),
          clips (std::move (c)), kind (k), tempo (t), formats (f), done (std::move (d)) {}

    void run() override
    {
        for (size_t i = 0; i < clips.size(); ++i)
        {
            const auto r = audiotomidi::convertClip (clips[i], kind, tempo, formats, [this, i] (double p)
            {
                setProgress ((i + p) / (double) clips.size());
                return ! threadShouldExit();
            });
            if (r.cancelled || threadShouldExit())
                return;
            if (r.notes.empty())
                error = r.error;
            else
                found.push_back ({ clips[i], r.notes });
        }
    }

    void threadComplete (bool cancelled) override
    {
        if (! cancelled)
            done (std::move (found), error);
        MessageManager::callAsync ([this] { delete this; });
    }

private:
    std::vector<Clip> clips;
    audiotomidi::Kind kind;
    TempoMap tempo;
    AudioFormatManager& formats;
    Done done;
    std::vector<std::pair<Clip, std::vector<Note>>> found;
    String error;
};
} // namespace

void ArrangementView::convertToMidi (int trackId, int clipId, int kindValue)
{
    const auto kind = (audiotomidi::Kind) kindValue;
    auto track = ctx.edit.findTrack (trackId);
    if (track == nullptr || track->findClip (clipId) == nullptr)
        return;

    // The clicked clip, or every selected audio clip on its track if it's one of them.
    std::vector<Clip> clips;
    bool clickedIsSelected = false;
    for (auto& s : getSelectedClips())
        if (s.track == track && s.clip->id == clipId)
            clickedIsSelected = true;
    if (clickedIsSelected)
    {
        for (auto& s : getSelectedClips())
            if (s.track == track && s.clip->kind == ClipKind::audio)
                clips.push_back (*s.clip);
    }
    else
        clips.push_back (*track->findClip (clipId));

    auto* context = &ctx;
    const String sourceName = track->name;
    auto* thread = new ConvertThread (clips, kind, ctx.edit.tempoMap(), ctx.pool.formats,
                                      [context, trackId, sourceName, kind] (auto found, String error)
    {
        auto source = context->edit.findTrack (trackId);
        if (source == nullptr || source->name != sourceName)
        {
            context->showStatus ("The track was changed while Lathe was converting it, so nothing was added.");
            return;
        }
        if (found.empty())
        {
            context->showStatus (error.isNotEmpty() ? error : String ("No notes found."));
            return;
        }
        auto& edit = context->edit;
        edit.beginClipEdit();
        auto midi = audiotomidi::place (edit, *source, found);
        int notes = 0;
        for (auto& [clip, n] : found)
            notes += (int) n.size();
        edit.labelNextStep ("Converted " + sourceName + " to MIDI", false);
        edit.changed();
        context->selection.trackId = midi->id;
        context->showStatus ("Found " + String (notes) + (notes == 1 ? " note" : " notes") + " on the new track \"" + midi->name + "\". "
                             + (kind == audiotomidi::Kind::melody ? "Add an instrument to hear it."
                                                                 : "Add a drum plug-in (EZdrummer, say) to hear it: kick, snare and hi-hat are General MIDI's notes 36, 38 and 42.")
                             + (error.isNotEmpty() ? " (" + error + ")" : String()));
    });
    thread->launchThread();
}

//==============================================================================
std::vector<midiexport::Item> ArrangementView::selectedMidi (double& fromBeat, String& name) const
{
    std::vector<midiexport::Item> items;
    const Clip* first = nullptr;
    const Track* firstTrack = nullptr;
    const Track* lastTrack = nullptr;
    int numClips = 0;
    for (auto& s : getSelectedClips())   // track by track, each track's clips in order
    {
        if (s.clip->kind != ClipKind::midi)
            continue;
        if (s.track.get() != lastTrack)
        {
            items.push_back ({ s.track->name, jlimit (1, 16, s.track->midiChannel), {} });
            lastTrack = s.track.get();
        }
        items.back().clips.push_back (*s.clip);
        if (first == nullptr || s.clip->start < first->start)
        {
            first = s.clip;
            firstTrack = s.track.get();
        }
        ++numClips;
    }
    if (first == nullptr)
        return items;

    // From the bar the first clip starts in, so bar lines stay where they were.
    const double bar = ctx.edit.beatsPerBar();
    fromBeat = std::floor (first->start / bar + 1.0e-9) * bar;
    name = numClips == 1 ? (first->name.isNotEmpty() ? first->name : firstTrack->name)
                         : ctx.edit.getName() + " (" + String (numClips) + " clips)";
    return items;
}

int ArrangementView::numSelectedMidiClips() const
{
    int n = 0;
    for (auto& s : getSelectedClips())
        if (s.clip->kind == ClipKind::midi)
            ++n;
    return n;
}

void ArrangementView::exportMidi (bool selectedOnly)
{
    double fromBeat = 0.0;
    String name = ctx.edit.getName();
    auto items = selectedOnly ? selectedMidi (fromBeat, name) : midiexport::songItems (ctx.edit);
    const int notes = midiexport::countNotes (items);
    if (notes == 0)
    {
        ctx.showStatus (selectedOnly ? String ("None of the selected clips has notes to export.")
                                     : String ("There are no MIDI notes in this song to export."));
        return;
    }

    File folder (ctx.settings.getValue ("midiExportFolder"));
    if (! folder.isDirectory())
        folder = File (ctx.settings.getValue ("exportFolder"));
    if (! folder.isDirectory())
        folder = File::getSpecialLocation (File::userMusicDirectory);

    midiChooser = std::make_unique<FileChooser> ("Export MIDI file", folder.getChildFile (midiexport::fileNameFor (name) + ".mid"), "*.mid");
    auto* context = &ctx;
    const String title = name;
    midiChooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
                              [context, items, fromBeat, title, notes] (const FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == File())
            return;
        if (! file.hasFileExtension ("mid;midi"))
            file = file.withFileExtension ("mid");
        const auto error = midiexport::write (midiexport::build (context->edit, items, fromBeat, title), file);
        if (error.isNotEmpty())
        {
            context->showStatus (error);
            return;
        }
        context->settings.setValue ("midiExportFolder", file.getParentDirectory().getFullPathName());
        context->showStatus ("Exported " + file.getFileName() + ": " + String (notes) + (notes == 1 ? " note" : " notes")
                             + (items.size() > 1 ? " on " + String ((int) items.size()) + " tracks" : String()) + ".");
    });
}

File ArrangementView::writeSelectedMidiForDrag()
{
    double fromBeat = 0.0;
    String name;
    auto items = selectedMidi (fromBeat, name);
    if (midiexport::countNotes (items) == 0)
        return {};
    // A fresh folder each time, so a drop never picks up an older file of the same name.
    auto folder = File::getSpecialLocation (File::tempDirectory).getChildFile ("Lathe MIDI");
    folder.deleteRecursively();
    const auto file = folder.getChildFile (midiexport::fileNameFor (name) + ".mid");
    if (midiexport::write (midiexport::build (ctx.edit, items, fromBeat, name), file).isNotEmpty())
        return {};
    return file;
}

namespace
{
/** Copies audio files into the project off the message thread, with a progress bar, the file
    it's on, and Cancel. */
class ImportThread : public ThreadWithProgressWindow
{
public:
    using Done = std::function<void (std::vector<File> imported, StringArray errors, bool cancelled)>;

    ImportThread (AudioPool& p, Array<File> f, File dir, double rate, Done d)
        : ThreadWithProgressWindow (f.size() == 1 ? "Importing " + f[0].getFileName() + "..." : "Importing " + String (f.size()) + " files...",
                                    true, true, 10000, "Cancel"),
          pool (p), files (std::move (f)), audioDir (std::move (dir)), sampleRate (rate), done (std::move (d)) {}

    void run() override
    {
        for (int i = 0; i < files.size(); ++i)
        {
            setStatusMessage (files.size() == 1 ? files[i].getFileName()
                                                : files[i].getFileName() + " (" + String (i + 1) + " of " + String (files.size()) + ")");
            String error;
            const auto file = pool.importFile (files[i], audioDir, sampleRate, error, [this, i] (double p)
            {
                setProgress ((i + p) / (double) files.size());
                return ! threadShouldExit();
            });
            imported.push_back (file);
            errors.add (error);
            if (threadShouldExit())
                return;
        }
    }

    void threadComplete (bool cancelled) override
    {
        done (std::move (imported), std::move (errors), cancelled);
        MessageManager::callAsync ([this] { delete this; });
    }

private:
    AudioPool& pool;
    Array<File> files;
    File audioDir;
    double sampleRate;
    Done done;
    std::vector<File> imported;
    StringArray errors;
};
} // namespace

void copyAudioIntoProject (AppContext& ctx, const Array<File>& files,
                           std::function<void (std::vector<File>, StringArray, bool)> done)
{
    ctx.edit.ensureWorkDir();
    const double rate = ctx.engine.getSampleRate() > 0 ? ctx.engine.getSampleRate() : ctx.edit.sampleRate;
    (new ImportThread (ctx.pool, files, ctx.edit.getAudioDir(), rate, std::move (done)))->launchThread();
}

void ArrangementView::importFiles (const Array<File>& files, int trackIndex, double atBeat,
                                   std::function<void (const std::vector<ImportedFile>&)> then, bool inBackground)
{
    if (files.isEmpty())
        return;

    auto& edit = ctx.edit;
    edit.ensureWorkDir();
    const auto audioDir = edit.getAudioDir();
    const double rate = ctx.engine.getSampleRate() > 0 ? ctx.engine.getSampleRate() : edit.sampleRate;
    // The track to put the first file on, by id: tracks can move while the files copy.
    int targetId = -1;
    if (trackIndex >= 0 && trackIndex < (int) edit.tracks.size() && edit.tracks[(size_t) trackIndex]->isAudio())
        targetId = edit.tracks[(size_t) trackIndex]->id;

    // On the message thread once the files are in the project: a clip for each, as one step.
    Component::SafePointer<ArrangementView> self (this);
    auto place = [self, files, targetId, atBeat, then] (std::vector<File> imported, StringArray errors, bool cancelled)
    {
        if (self == nullptr)
            return;
        auto& ctx = self->ctx;
        if (cancelled)
        {
            for (auto& f : imported)
                f.deleteFile();
            ctx.showStatus ("Import cancelled. Nothing was added.");
            return;
        }

        auto& edit = ctx.edit;
        edit.beginClipEdit();
        std::vector<ImportedFile> results;
        String firstError, movedBelow;
        int done = 0;
        for (int i = 0; i < files.size(); ++i)
        {
            ImportedFile r;
            r.source = files[i];
            const auto file = i < (int) imported.size() ? imported[(size_t) i] : File();
            r.error = errors[i];
            auto src = file.existsAsFile() ? ctx.pool.get (file) : nullptr;
            if (src == nullptr)
            {
                if (r.error.isEmpty())
                    r.error = "Couldn't import " + files[i].getFileName();
                if (firstError.isEmpty())
                    firstError = r.error;
                results.push_back (r);
                continue;
            }

            const double length = edit.tempoMap (src->sampleRate).beatsFor (atBeat, (double) src->lengthInSamples);

            // The first file goes on the audio track it was dropped on (or the selected one);
            // the rest get new tracks. If clips are in its way there, it gets a new track just
            // below instead: an import never cuts what's already in the song.
            std::shared_ptr<Track> track = i == 0 ? edit.findTrack (targetId) : nullptr;
            if (track != nullptr && track->isAudio() && ! edit.isFree (*track, atBeat, atBeat + length))
            {
                movedBelow = track->name;
                track = edit.addTrackBelow (*track, files[i].getFileNameWithoutExtension());
                track->input.channel = -1;
            }
            else if (track == nullptr || ! track->isAudio())
            {
                track = edit.addTrack (TrackKind::audio, files[i].getFileNameWithoutExtension());
                track->input.channel = -1;
            }

            Clip c;
            c.id = edit.newId();
            c.kind = ClipKind::audio;
            c.name = files[i].getFileNameWithoutExtension();
            c.file = file;
            c.start = atBeat;
            c.length = length;
            track->clips.push_back (c);
            r.trackId = track->id;
            results.push_back (r);
            ++done;
        }

        edit.changed();
        if (done > 0)
            ctx.showStatus ("Imported " + String (done) + (done == 1 ? " file" : " files") + " into the project's Audio folder."
                            + (movedBelow.isNotEmpty() ? " \"" + movedBelow + "\" already has clips there, so "
                                                             + (done == 1 ? String ("it's") : String ("the first is")) + " on a new track below."
                                                       : String())
                            + (firstError.isNotEmpty() ? " (" + firstError + ")" : String()));
        else if (firstError.isNotEmpty())
            ctx.showStatus (firstError);
        if (then)
            then (results);
    };

    if (! inBackground)
    {
        std::vector<File> imported;
        StringArray errors;
        for (auto& f : files)
        {
            String error;
            imported.push_back (ctx.pool.importFile (f, audioDir, rate, error));
            errors.add (error);
        }
        place (std::move (imported), std::move (errors), false);
        return;
    }

    (new ImportThread (ctx.pool, files, audioDir, rate, std::move (place)))->launchThread();
}
} // namespace lathe
