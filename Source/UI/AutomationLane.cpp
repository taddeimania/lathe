#include "AutomationLane.h"
#include "Arrangement.h"
#include "../Devices/Device.h"

namespace lathe
{
namespace autoui
{
float playedValue (const Edit& edit, const Track& t, const AutoTarget& target)
{
    switch (target.kind)
    {
        case AutoKind::volume: return t.playedVolumeDb.load();
        case AutoKind::pan:    return t.playedPan.load();
        case AutoKind::mute:   return t.playedMute.load() ? 1.0f : 0.0f;
        case AutoKind::send:
            if (auto s = edit.sendFor (t, target))
                return s->playedDb.load();
            return kSilenceDb;
        case AutoKind::param:
            // The engine sets the parameter itself; its value is what the lane played.
            return edit.controlValue (t, target);
        default: return 0.0f;
    }
}

float shownValue (const Edit& edit, const Track& t, const AutoTarget& target)
{
    // The engine works out the lanes every block, playing or not (stopped: at the playhead).
    return edit.isAutomated (t, target) ? playedValue (edit, t, target) : edit.controlValue (t, target);
}

bool takeOver (AppContext& ctx, Track& t, const AutoTarget& target)
{
    if (! ctx.edit.isAutomated (t, target))
        return false;
    // Carry on from what was playing, so grabbing the control doesn't jump.
    const float v = playedValue (ctx.edit, t, target);
    switch (target.kind)
    {
        case AutoKind::volume: t.volumeDb = v; break;
        case AutoKind::pan:    t.pan = v; break;
        case AutoKind::mute:   t.mute = v >= 0.5f; break;
        case AutoKind::send:
            if (auto s = ctx.edit.sendFor (t, target))
                s->levelDb = v;
            break;
        default: break;   // a parameter keeps the value the lane left it at
    }
    return ctx.edit.overrideAutomation (t, target);
}

std::vector<AutoTarget> targetsFor (const Edit& edit, const Track& t)
{
    std::vector<AutoTarget> out { AutoTarget::volume(), AutoTarget::pan() };
    if (! t.isMaster())
        out.push_back (AutoTarget::mute());
    if (t.holdsClips())
        for (auto& b : edit.buses)
            out.push_back (AutoTarget::send (b->uid));
    return out;
}

String barText (const Edit& edit, double beat)
{
    const double bpb = edit.beatsPerBar();
    const int bar = (int) std::floor (beat / bpb + 1.0e-9) + 1;
    const double inBar = beat - (bar - 1) * bpb + 1.0;
    auto b = String (inBar, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    return "bar " + String (bar) + "." + b;
}

void showLane (AppContext& ctx, const std::shared_ptr<Track>& t, const AutoTarget& target)
{
    t->showAutomation = true;
    if (auto* lane = Edit::findLane (*t, target))
        lane->shown = true;
    else
    {
        AutoLane l;
        l.target = target;
        t->automation.push_back (l);
    }
    ctx.edit.automationChanged();
}

void toggleLanes (AppContext& ctx, const std::shared_ptr<Track>& t)
{
    t->showAutomation = ! t->showAutomation;
    if (t->showAutomation)
    {
        bool anyShown = false;
        for (auto& l : t->automation)
            anyShown = anyShown || l.shown;
        if (! anyShown)
        {
            // Show the lanes it has; a track without any opens on Volume.
            bool any = false;
            for (auto& l : t->automation)
                if (l.hasContent() || ! l.isKnown())
                    l.shown = any = true;
            if (! any)
            {
                if (auto* v = Edit::findLane (*t, AutoTarget::volume()))
                    v->shown = true;
                else
                {
                    AutoLane l;
                    l.target = AutoTarget::volume();
                    t->automation.push_back (l);
                }
            }
        }
    }
    ctx.edit.automationChanged();
}

void switchLane (Edit& edit, Track& t, const AutoTarget& from, const AutoTarget& to)
{
    if (from == to)
        return;
    if (auto* f = Edit::findLane (t, from))
        f->shown = false;
    if (auto* l = Edit::findLane (t, to))
        l->shown = true;
    else
    {
        AutoLane l2;
        l2.target = to;
        t.automation.push_back (l2);
    }
    // Empty lanes nobody looks at go.
    t.automation.erase (std::remove_if (t.automation.begin(), t.automation.end(),
                                        [] (const AutoLane& l) { return l.isKnown() && ! l.hasContent() && ! l.shown; }),
                        t.automation.end());
    edit.automationChanged();
}

void addLaneRow (Edit& edit, Track& t)
{
    for (auto& target : targetsFor (edit, t))
    {
        auto* l = Edit::findLane (t, target);
        if (l != nullptr && l->shown)
            continue;
        if (l != nullptr)
            l->shown = true;
        else
        {
            AutoLane nl;
            nl.target = target;
            t.automation.push_back (nl);
        }
        t.showAutomation = true;
        edit.automationChanged();
        return;
    }
}

void hideLane (Edit& edit, Track& t, const AutoTarget& target)
{
    if (auto* l = Edit::findLane (t, target))
        l->shown = false;
    t.automation.erase (std::remove_if (t.automation.begin(), t.automation.end(),
                                        [] (const AutoLane& l) { return l.isKnown() && ! l.hasContent() && ! l.shown; }),
                        t.automation.end());
    bool any = false;
    for (auto& l : t.automation)
        any = any || l.shown;
    if (! any)
        t.showAutomation = false;
    edit.automationChanged();
}

void installDeviceHooks (AppContext& ctx)
{
    // The track, plug-in and lane target a device's parameter is, if it's in the song.
    auto find = [&ctx] (devices::Device& device, const String& paramId, std::shared_ptr<Track>& track, AutoTarget& target)
    {
        for (auto& t : ctx.edit.allTracks())
            for (auto& slot : t->plugins)
                if (slot->instance.get() == &device)
                    for (auto* p : slot->instance->getParameters())
                        if (Edit::parameterId (*p) == paramId)
                        {
                            track = t;
                            target = Edit::parameterTarget (*slot, *p);
                            return true;
                        }
        return false;
    };
    auto& hooks = devices::automationHooks();
    hooks.state = [&ctx, find] (devices::Device& d, const String& id)
    {
        std::shared_ptr<Track> t;
        AutoTarget target;
        if (! find (d, id, t, target))
            return 0;
        const auto* lane = Edit::findLane (*t, target);
        if (lane == nullptr || ! lane->hasContent())
            return 0;
        return ! lane->on ? 3 : ctx.edit.isOverridden (*t, target) ? 2 : 1;
    };
    hooks.clicked = [&ctx, find] (devices::Device& d, const String& id, bool wasOverridden)
    {
        std::shared_ptr<Track> t;
        AutoTarget target;
        if (! find (d, id, t, target))
            return;
        ctx.edit.reenableAutomation (t.get(), &target);   // the click on the knob grabbed it
        ctx.edit.sendChangeMessage();
        if (! wasOverridden)
            showLane (ctx, t, target);
    };
    hooks.menu = [&ctx, find] (devices::Device& d, const String& id, Component& anchor)
    {
        std::shared_ptr<Track> t;
        AutoTarget target;
        if (find (d, id, t, target))
            showControlMenu (ctx, anchor, t, target);
    };
}

void showControlMenu (AppContext& ctx, Component& anchor, const std::shared_ptr<Track>& t, const AutoTarget& target)
{
    PopupMenu m;
    const auto* lane = Edit::findLane (*t, target);
    const bool has = lane != nullptr && lane->hasContent();
    m.addSectionHeader (ctx.edit.laneName (*t, target) + " automation");
    m.addItem (1, "Show Automation");
    m.addItem (2, "Re-enable Automation", ctx.edit.isOverridden (*t, target));
    m.addItem (3, "Clear Automation", has);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&anchor),
                     [&ctx, t, target] (int r)
                     {
                         if (r == 1)
                             showLane (ctx, t, target);
                         else if (r == 2)
                         {
                             ctx.edit.reenableAutomation (t.get(), &target);
                             ctx.edit.sendChangeMessage();
                         }
                         else if (r == 3)
                         {
                             ctx.edit.commitUndoStep();
                             ctx.edit.labelNextStep ("Cleared " + (target.kind == AutoKind::param ? ctx.edit.laneName (*t, target) : ctx.edit.laneName (target).toLowerCase())
                                                     + " automation on \"" + t->name + "\"", false);
                             if (auto* l = Edit::findLane (*t, target))
                                 l->points.clear();
                             ctx.edit.reenableAutomation (t.get(), &target);
                             ctx.edit.automationChanged();
                             ctx.edit.commitUndoStep();
                         }
                     });
}

int addLfo (Edit& edit, Track& t, const AutoTarget& target, double from, double to)
{
    auto& lane = edit.laneFor (t, target);   // a point at the control's value if it's new
    lane.shown = true;
    t.showAutomation = true;
    const int i = automation::addLfo (lane, automation::defaultLfo (target, from, to), edit.beatsPerBar(), edit.tempoMap());
    edit.reenableAutomation (&t, &target);   // adding one puts the lane in charge
    return i;
}

Colour lfoColour (LfoShape s)
{
    float hue = 0.52f;
    switch (s)
    {
        case LfoShape::sine:         hue = 0.52f; break;   // cyan
        case LfoShape::triangle:     hue = 0.32f; break;   // green
        case LfoShape::sawUp:        hue = 0.07f; break;   // orange
        case LfoShape::sawDown:      hue = 0.86f; break;   // magenta
        case LfoShape::square:       hue = 0.15f; break;   // yellow
        case LfoShape::randomSteps:  hue = 0.74f; break;   // violet
        case LfoShape::smoothRandom: hue = 0.95f; break;   // pink
    }
    return Colour::fromHSV (hue, 0.72f, 0.96f, 1.0f);
}

String lfoLabel (const LfoRegion& r)
{
    return automation::lfoShapeName (r.shape) + " " + automation::lfoRateText (r) + ", " + String (roundToInt (r.depth * 100.0f)) + "%"
         + (r.direction == LfoDirection::above ? String::fromUTF8 (" \xe2\x86\x91") : r.direction == LfoDirection::below ? String::fromUTF8 (" \xe2\x86\x93") : String());
}

namespace
{
/** The LFO editor: shape, rate, depth, phase, width, direction, and re-roll, flatten, remove.
    Each change is one undo step (a slider's drag is one). */
class LfoEditor final : public Component, private ChangeListener
{
public:
    LfoEditor (AppContext& c, std::shared_ptr<Track> t, AutoTarget a, int i)
        : ctx (c), track (std::move (t)), target (std::move (a)), index (i)
    {
        title.setFont (theme::font (14.0f, true));
        addAndMakeVisible (title);
        for (auto* l : { &shapeLabel, &rateLabel, &depthLabel, &phaseLabel, &widthLabel, &dirLabel })
        {
            l->setFont (theme::font (12.5f));
            l->setColour (Label::textColourId, theme::textDim);
            addAndMakeVisible (l);
        }

        for (int s = 0; s <= (int) LfoShape::smoothRandom; ++s)
            shape.addItem (automation::lfoShapeName ((LfoShape) s), s + 1);
        shape.onChange = [this] { if (! updating) apply ([v = shape.getSelectedId() - 1] (LfoRegion& r) { r.shape = (LfoShape) v; }); };
        addAndMakeVisible (shape);

        const auto& ids = automation::lfoRateIds();
        for (int k = 0; k < ids.size(); ++k)
            rate.addItem (automation::lfoRateName (ids[k]), k + 1);
        rate.addSeparator();
        rate.addItem ("Free (Hz)", 1000);
        rate.onChange = [this]
        {
            if (updating) return;
            const int id = rate.getSelectedId();
            apply ([id] (LfoRegion& r)
            {
                if (id == 1000) r.synced = false;
                else if (id > 0) { r.synced = true; r.rate = automation::lfoRateIds()[id - 1]; }
            });
        };
        addAndMakeVisible (rate);

        auto slider = [this] (Slider& s, double lo, double hi, double step, const String& suffix, const String& tip)
        {
            s.setSliderStyle (Slider::LinearHorizontal);
            s.setRange (lo, hi, step);
            s.setTextBoxStyle (Slider::TextBoxRight, false, 64, 20);
            s.setTextValueSuffix (suffix);
            s.setTooltip (tip);
            s.setColour (Slider::thumbColourId, colour());
            s.setColour (Slider::trackColourId, colour().withAlpha (0.6f));
            addAndMakeVisible (s);
        };
        slider (hz, kLfoMinHz, kLfoMaxHz, 0.01, " Hz", "Cycles a second (not tied to the tempo)");
        hz.setSkewFactorFromMidPoint (2.0);
        slider (depth, 0.0, 100.0, 1.0, "%", "How far it moves, as a part of the control's whole range");
        slider (phase, 0.0, 359.0, 1.0, String::fromUTF8 ("\xc2\xb0"), "Where in its cycle it starts");
        slider (width, 5.0, 95.0, 1.0, "%", "Square: how much of each cycle it spends up");
        hookSlider (hz, [] (LfoRegion& r, double v) { r.hz = (float) v; });
        hookSlider (depth, [] (LfoRegion& r, double v) { r.depth = (float) (v / 100.0); });
        hookSlider (phase, [] (LfoRegion& r, double v) { r.phase = (float) (v / 360.0); });
        hookSlider (width, [] (LfoRegion& r, double v) { r.width = (float) (v / 100.0); });
        depth.setDoubleClickReturnValue (true, 30.0);
        phase.setDoubleClickReturnValue (true, 0.0);
        width.setDoubleClickReturnValue (true, 50.0);

        direction.addItem ("Around the line", 1);
        direction.addItem ("Above the line", 2);
        direction.addItem ("Below the line", 3);
        direction.onChange = [this] { if (! updating) apply ([v = direction.getSelectedId() - 1] (LfoRegion& r) { r.direction = (LfoDirection) jmax (0, v); }); };
        addAndMakeVisible (direction);

        reroll.setTooltip ("New random values (the random shapes)");
        reroll.onClick = [this] { apply ([] (LfoRegion& r) { automation::rerollLfo (r); }); };
        flatten.setTooltip ("Turn it into ordinary points that play the same, and remove the LFO");
        flatten.onClick = [this] { whole ([this] (AutoLane& l) { automation::flattenLfo (l, index, ctx.edit.beatsPerBar(), ctx.edit.tempoMap()); }); };
        remove.setTooltip ("Remove the LFO (the line under it stays)");
        remove.onClick = [this] { whole ([this] (AutoLane& l) { automation::removeLfo (l, index); }); };
        for (auto* b : { &reroll, &flatten, &remove })
            addAndMakeVisible (b);

        ctx.edit.addChangeListener (this);
        refresh();
        setSize (340, 254);
    }

    ~LfoEditor() override   { ctx.edit.removeChangeListener (this); }

    void paint (Graphics& g) override
    {
        g.fillAll (theme::panel);
        g.setColour (colour());
        g.fillRect (getLocalBounds().removeFromTop (4));
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 10);
        r.removeFromTop (2);
        title.setBounds (r.removeFromTop (22));
        r.removeFromTop (6);
        constexpr int labelW = 70, rowH = 24, gap = 4;
        auto row = [&] (Label& l, Component& c)
        {
            auto line = r.removeFromTop (rowH);
            l.setBounds (line.removeFromLeft (labelW));
            c.setBounds (line);
            r.removeFromTop (gap);
        };
        row (shapeLabel, shape);
        {
            auto line = r.removeFromTop (rowH);
            rateLabel.setBounds (line.removeFromLeft (labelW));
            if (hz.isVisible())
            {
                rate.setBounds (line.removeFromLeft (110));
                line.removeFromLeft (6);
                hz.setBounds (line);
            }
            else
                rate.setBounds (line);
            r.removeFromTop (gap);
        }
        row (depthLabel, depth);
        row (phaseLabel, phase);
        row (widthLabel, width);
        row (dirLabel, direction);
        r.removeFromTop (4);
        auto line = r.removeFromTop (rowH);
        reroll.setBounds (line.removeFromLeft (80));
        line.removeFromLeft (6);
        flatten.setBounds (line.removeFromLeft (130));
        line.removeFromLeft (6);
        remove.setBounds (line);
    }

private:
    LfoRegion* region() const
    {
        auto* l = Edit::findLane (*track, target);
        return l != nullptr && index >= 0 && index < (int) l->lfos.size() ? &l->lfos[(size_t) index] : nullptr;
    }

    Colour colour() const
    {
        const auto* r = region();
        return lfoColour (r != nullptr ? r->shape : LfoShape::sine);
    }

    /** One undo step: a change to the region's settings. */
    void apply (const std::function<void (LfoRegion&)>& change)
    {
        auto* r = region();
        if (r == nullptr)
            return;
        ctx.edit.commitUndoStep();
        change (*r);
        if (auto* l = Edit::findLane (*track, target))
            automation::sortLfos (*l);
        ctx.edit.automationChanged();
        ctx.edit.commitUndoStep();
        refresh();
    }

    /** One undo step on the lane, after which the region is gone (flatten, remove). */
    void whole (const std::function<void (AutoLane&)>& change)
    {
        auto* l = Edit::findLane (*track, target);
        if (l == nullptr || region() == nullptr)
            return;
        ctx.edit.commitUndoStep();
        change (*l);
        ctx.edit.automationChanged();
        ctx.edit.commitUndoStep();
        if (auto* box = findParentComponentOfClass<CallOutBox>())
            box->dismiss();
    }

    /** A slider: its drag is one undo step, heard as it moves. */
    void hookSlider (Slider& s, std::function<void (LfoRegion&, double)> set)
    {
        s.onDragStart = [this] { dragging = true; ctx.edit.commitUndoStep(); };
        s.onDragEnd = [this]
        {
            dragging = false;
            ctx.edit.automationChanged();
            ctx.edit.commitUndoStep();
            refresh();
        };
        s.onValueChange = [this, &s, set]
        {
            if (updating) return;
            if (! dragging)
            {
                apply ([&] (LfoRegion& r) { set (r, s.getValue()); });
                return;
            }
            if (auto* r = region())
            {
                set (*r, s.getValue());
                ctx.edit.adjusted();
                ctx.engine.updateAutomation();
                ctx.edit.sendChangeMessage();
            }
        };
    }

    void refresh()
    {
        const auto* r = region();
        if (r == nullptr)
        {
            if (auto* box = findParentComponentOfClass<CallOutBox>())
                box->dismiss();
            return;
        }
        const ScopedValueSetter<bool> busy (updating, true);
        title.setText ("LFO: " + ctx.edit.laneName (*track, target) + ", " + autoui::barText (ctx.edit, r->start) + " to "
                       + autoui::barText (ctx.edit, r->end), dontSendNotification);
        shape.setSelectedId ((int) r->shape + 1, dontSendNotification);
        rate.setSelectedId (r->synced ? automation::lfoRateIds().indexOf (r->rate) + 1 : 1000, dontSendNotification);
        hz.setVisible (! r->synced);
        hz.setValue (r->hz, dontSendNotification);
        if (! dragging)
        {
            depth.setValue (roundToInt (r->depth * 100.0f), dontSendNotification);
            phase.setValue (roundToInt (r->phase * 360.0f) % 360, dontSendNotification);
            width.setValue (roundToInt (r->width * 100.0f), dontSendNotification);
        }
        width.setEnabled (r->shape == LfoShape::square);
        direction.setSelectedId ((int) r->direction + 1, dontSendNotification);
        reroll.setEnabled (r->shape == LfoShape::randomSteps || r->shape == LfoShape::smoothRandom);
        for (auto* s : { &hz, &depth, &phase, &width })
        {
            s->setColour (Slider::thumbColourId, colour());
            s->setColour (Slider::trackColourId, colour().withAlpha (0.6f));
        }
        resized();
        repaint();
    }

    void changeListenerCallback (ChangeBroadcaster*) override   { if (! dragging) refresh(); }

    AppContext& ctx;
    std::shared_ptr<Track> track;
    AutoTarget target;
    int index;
    bool updating = false, dragging = false;

    Label title, shapeLabel { {}, "Shape" }, rateLabel { {}, "Rate" }, depthLabel { {}, "Depth" }, phaseLabel { {}, "Phase" },
          widthLabel { {}, "Width" }, dirLabel { {}, "Moves" };
    ComboBox shape, rate, direction;
    Slider hz, depth, phase, width;
    TextButton reroll { "Re-roll" }, flatten { "Flatten to Points" }, remove { "Remove" };
};
} // namespace

void showLfoEditor (AppContext& ctx, std::shared_ptr<Track> t, const AutoTarget& target, int index, Rectangle<int> screenArea)
{
    const auto* l = Edit::findLane (*t, target);
    if (l == nullptr || index < 0 || index >= (int) l->lfos.size())
        return;
    CallOutBox::launchAsynchronously (std::make_unique<LfoEditor> (ctx, std::move (t), target, index), screenArea, nullptr);
}
} // namespace autoui

//==============================================================================
AutoDot::AutoDot (AppContext& c, std::shared_ptr<Track> t, AutoTarget a)
    : ctx (c), track (std::move (t)), target (std::move (a))
{
    setVisible (false);
    setRepaintsOnMouseActivity (true);
}

void AutoDot::setTarget (std::shared_ptr<Track> t, AutoTarget a)
{
    track = std::move (t);
    target = std::move (a);
    refresh();
}

void AutoDot::refresh()
{
    int s = 0;
    if (track != nullptr)
        if (const auto* lane = Edit::findLane (*track, target); lane != nullptr && lane->hasContent())
            s = ! lane->on ? 3 : ctx.edit.isOverridden (*track, target) ? 2 : 1;
    if (s != state)
    {
        state = s;
        setVisible (s != 0);
        const auto name = track != nullptr ? ctx.edit.laneName (*track, target) : ctx.edit.laneName (target);
        setTooltip (s == 1 ? name + " follows its automation. Move the control to take over; click to show the lane."
                  : s == 2 ? name + " automation is overridden: you moved the control. Click to re-enable it."
                           : name + " has automation that's turned off. Click to show the lane.");
        repaint();
    }
}

void AutoDot::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat().withSizeKeepingCentre (7.0f, 7.0f);
    const auto colour = track != nullptr ? track->colour.brighter (0.4f) : theme::accent;
    if (state == 1)
    {
        g.setColour (colour);
        g.fillEllipse (r);
    }
    else if (state == 2)
    {
        g.setColour (colour);
        g.drawEllipse (r.reduced (0.5f), 1.4f);
    }
    else if (state == 3)
    {
        g.setColour (theme::textDim);
        g.drawEllipse (r.reduced (0.5f), 1.0f);
    }
    if (isMouseOver())
    {
        g.setColour (Colours::white.withAlpha (0.25f));
        g.drawEllipse (r.expanded (2.0f), 1.0f);
    }
}

void AutoDot::mouseUp (const MouseEvent& e)
{
    if (track == nullptr || ! getLocalBounds().contains (e.getPosition()))
        return;
    if (state == 2)
    {
        ctx.edit.reenableAutomation (track.get(), &target);
        ctx.edit.sendChangeMessage();
    }
    else
        autoui::showLane (ctx, track, target);
}

//==============================================================================
AutomationLaneView::AutomationLaneView (ArrangementView& o, AppContext& c, std::shared_ptr<Track> t, AutoTarget a)
    : track (std::move (t)), target (std::move (a)), owner (o), ctx (c)
{
    setWantsKeyboardFocus (true);
    setMouseClickGrabsKeyboardFocus (true);
}

AutoLane* AutomationLaneView::lane() const
{
    return Edit::findLane (*track, target);
}

float AutomationLaneView::valueToFrac (float value) const
{
    const auto k = target.kind;
    const float c = automation::toCurve (k, value);
    switch (k)
    {
        case AutoKind::pan:  return (c + 1.0f) * 0.5f;
        case AutoKind::mute: return 1.0f - c;   // sound is up
        default:             return c;
    }
}

float AutomationLaneView::fracToValue (float frac) const
{
    const auto k = target.kind;
    frac = jlimit (0.0f, 1.0f, frac);
    switch (k)
    {
        case AutoKind::pan:  return automation::fromCurve (k, frac * 2.0f - 1.0f);
        case AutoKind::mute: return frac < 0.5f ? 1.0f : 0.0f;
        default:             return automation::fromCurve (k, frac);
    }
}

float AutomationLaneView::yFor (float value) const
{
    const float top = 4.0f, bottom = (float) getHeight() - 5.0f;
    return bottom - valueToFrac (value) * (bottom - top);
}

int AutomationLaneView::pointAt (Point<float> p) const
{
    const auto* l = lane();
    if (l == nullptr)
        return -1;
    int best = -1;
    float bestD = 7.0f;
    for (int i = 0; i < (int) l->points.size(); ++i)
    {
        const auto& pt = l->points[(size_t) i];
        const float d = p.getDistanceFrom ({ owner.beatToX (pt.beat), yFor (pt.value) });
        if (d <= bestD)
        {
            best = i;
            bestD = d;
        }
    }
    return best;
}

int AutomationLaneView::segmentAt (double beat) const
{
    const auto* l = lane();
    if (l == nullptr)
        return -1;
    for (int i = (int) l->points.size() - 2; i >= 0; --i)
        if (l->points[(size_t) i].beat <= beat && l->points[(size_t) i + 1].beat > beat)
            return i;
    return -1;
}

Rectangle<float> AutomationLaneView::lfoBounds (const LfoRegion& r) const
{
    const float x0 = owner.beatToX (r.start), x1 = owner.beatToX (r.end);
    return { x0, 1.0f, jmax (1.0f, x1 - x0), (float) getHeight() - 3.0f };
}

int AutomationLaneView::lfoHit (Point<float> p, int& part) const
{
    part = 0;
    const auto* l = lane();
    if (l == nullptr || ! l->isKnown())
        return -1;
    for (int i = 0; i < (int) l->lfos.size(); ++i)
    {
        const auto b = lfoBounds (l->lfos[(size_t) i]);
        if (p.x < b.getX() - 3.0f || p.x > b.getRight() + 3.0f || p.y < b.getY() || p.y > b.getBottom())
            continue;
        const float grab = b.getWidth() > 18.0f ? 5.0f : 2.0f;
        if (std::abs (p.x - b.getX()) <= grab)          part = 1;
        else if (std::abs (p.x - b.getRight()) <= grab) part = 2;
        else if (p.x < b.getX() || p.x > b.getRight())  continue;
        else if (p.y <= b.getY() + 15.0f)               part = 3;
        return i;
    }
    return -1;
}

void AutomationLaneView::openLfoEditor (int index)
{
    const auto* l = lane();
    if (l == nullptr || index < 0 || index >= (int) l->lfos.size())
        return;
    auto b = lfoBounds (l->lfos[(size_t) index]).getIntersection (getLocalBounds().toFloat());
    b = b.withHeight (16.0f);
    autoui::showLfoEditor (ctx, track, target, index, localAreaToGlobal (b.toNearestInt()));
}

void AutomationLaneView::addLfoAt (double beat)
{
    double from, to;
    if (range && range->second - range->first >= kLfoMinBeats)
    {
        from = range->first;
        to = range->second;
    }
    else
    {
        const double bpb = ctx.edit.beatsPerBar();
        from = std::floor (beat / bpb + 1.0e-9) * bpb;
        to = from + bpb;
    }
    ctx.edit.commitUndoStep();
    const int i = autoui::addLfo (ctx.edit, *track, target, jmax (0.0, from), to);
    ctx.edit.automationChanged();
    ctx.edit.commitUndoStep();
    range.reset();
    repaint();
    if (i >= 0)
    {
        // The arrangement may make this row again on the change: open it from there.
        MessageManager::callAsync ([safe = Component::SafePointer<AutomationLaneView> (this), i]
                                   { if (safe != nullptr) safe->openLfoEditor (i); });
    }
}

String AutomationLaneView::readout (double beat, float value) const
{
    return autoui::barText (ctx.edit, beat) + "  " + ctx.edit.formatLaneValue (*track, target, value);
}

void AutomationLaneView::paint (Graphics& g)
{
    auto& edit = ctx.edit;
    const auto clip = g.getClipBounds();
    const float h = (float) getHeight();
    g.fillAll (theme::lane.darker (0.25f));

    // grid
    const double step = owner.gridStep();
    const double barLen = edit.beatsPerBar();
    const double first = std::floor (owner.xToBeat ((float) clip.getX()) / step) * step;
    const double last = owner.xToBeat ((float) clip.getRight());
    if (edit.loopEnabled)
    {
        const float x1 = owner.beatToX (edit.loopStart), x2 = owner.beatToX (edit.loopEnd);
        g.setColour (theme::accent.withAlpha (0.05f));
        g.fillRect (Rectangle<float> (x1, 0.0f, x2 - x1, h));
    }
    for (double b = first; b <= last; b += step)
    {
        const bool isBar = std::abs (std::remainder (b, barLen)) < 1.0e-6;
        const bool isBeat = std::abs (std::remainder (b, 1.0)) < 1.0e-6;
        g.setColour (isBar ? theme::gridBar.darker (0.2f) : isBeat ? theme::gridBeat : theme::gridFine);
        g.drawVerticalLine (roundToInt (owner.beatToX (b)), 0.0f, h);
    }
    // the 0 dB / centre line
    {
        const float ref = target.kind == AutoKind::pan ? 0.0f : target.kind == AutoKind::mute ? 0.0f : 0.0f;
        if (target.kind != AutoKind::mute && target.kind != AutoKind::param)
        {
            g.setColour (Colours::white.withAlpha (0.05f));
            g.drawHorizontalLine (roundToInt (yFor (ref)), (float) clip.getX(), (float) clip.getRight());
        }
    }
    g.setColour (theme::border);
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

    const auto* l = lane();
    const bool hasPoints = l != nullptr && l->hasContent();
    const bool playing = hasPoints && l->on && ! edit.isOverridden (*track, target);
    const double bpb = edit.beatsPerBar();
    const auto tempo = edit.tempoMap();

    // The picked range (where Add LFO goes).
    if (range)
    {
        const float x1 = owner.beatToX (range->first), x2 = owner.beatToX (range->second);
        g.setColour (theme::accent.withAlpha (0.13f));
        g.fillRect (Rectangle<float> (x1, 0.0f, x2 - x1, h));
        g.setColour (theme::accent.withAlpha (0.5f));
        g.drawVerticalLine (roundToInt (x1), 0.0f, h);
        g.drawVerticalLine (roundToInt (x2), 0.0f, h);
    }

    // LFO regions: a tinted block in the shape's colour, its tab along the top.
    if (l != nullptr && l->isKnown())
        for (const auto& r : l->lfos)
        {
            const auto b = lfoBounds (r);
            if (b.getRight() < (float) clip.getX() - 2.0f || b.getX() > (float) clip.getRight() + 2.0f)
                continue;
            const auto c = autoui::lfoColour (r.shape).withMultipliedAlpha (playing ? 1.0f : 0.55f);
            g.setColour (c.withAlpha (playing ? 0.16f : 0.08f));
            g.fillRoundedRectangle (b, 3.0f);
            g.setColour (c.withAlpha (0.8f));
            g.drawRoundedRectangle (b.reduced (0.5f), 3.0f, 1.0f);
            // the line it rides on
            if (hasPoints)
            {
                Path line;
                const int a = jmax (clip.getX(), (int) b.getX()), z = jmin (clip.getRight(), (int) b.getRight());
                for (int x = a; x <= z; x += 2)
                {
                    const float y = yFor (l->valueAt (owner.xToBeat ((float) x)));
                    if (x == a) line.startNewSubPath ((float) x, y); else line.lineTo ((float) x, y);
                }
                Path dashed;
                const float dash[] = { 3.0f, 3.0f };
                PathStrokeType (1.0f).createDashedStroke (dashed, line, dash, 2);
                g.setColour (Colours::white.withAlpha (0.35f));
                g.fillPath (dashed);
            }
        }
    const auto colour = playing ? track->colour.brighter (0.35f) : theme::textDim;

    if (l != nullptr && ! l->isKnown())
    {
        g.setColour (theme::textDim);
        g.setFont (theme::font (11.5f));
        g.drawText ("A lane from a newer version of Lathe: it's kept as it is, but this version can't play or edit it.",
                    getLocalBounds().reduced (10, 0), Justification::centredLeft, true);
        return;
    }

    if (! hasPoints)
    {
        // Flat at the control's own value, until the first point.
        const float y = yFor (edit.controlValue (*track, target));
        g.setColour (theme::textDim.withAlpha (0.6f));
        const float dash[] = { 4.0f, 4.0f };
        g.drawDashedLine (Line<float> ((float) clip.getX(), y, (float) clip.getRight(), y), dash, 2, 1.2f);
        g.setFont (theme::font (11.0f));
        g.drawText ("Click to add a point", getLocalBounds().reduced (8, 2), Justification::topLeft, true);
    }
    else
    {
        // The curve, one step per pixel (steps and jumps show as straight drops).
        Path curve, fill;
        const int x0 = jmax (0, clip.getX() - 2), x1 = jmin (getWidth(), clip.getRight() + 2);
        bool started = false;
        for (int x = x0; x <= x1; ++x)
        {
            const double beat = owner.xToBeat ((float) x);
            const float y = yFor (l->playedAt (beat, bpb, tempo));
            if (! started)
            {
                curve.startNewSubPath ((float) x, y);
                fill.startNewSubPath ((float) x, h);
                fill.lineTo ((float) x, y);
                started = true;
            }
            else
            {
                curve.lineTo ((float) x, y);
                fill.lineTo ((float) x, y);
            }
        }
        // Vertical drops at jumps and steps fall between pixels: draw them where the points are.
        fill.lineTo ((float) x1, h);
        fill.closeSubPath();
        g.setColour (colour.withAlpha (playing ? 0.12f : 0.06f));
        g.fillPath (fill);
        g.setColour (colour);
        g.strokePath (curve, PathStrokeType (playing ? 1.6f : 1.2f));
        // ...and over each LFO region, in its colour.
        for (const auto& r : l->lfos)
        {
            const auto b = lfoBounds (r);
            if (b.getRight() < (float) x0 || b.getX() > (float) x1)
                continue;
            Graphics::ScopedSaveState save (g);
            g.reduceClipRegion (b.toNearestInt());
            g.setColour (autoui::lfoColour (r.shape).withMultipliedAlpha (playing ? 1.0f : 0.5f));
            g.strokePath (curve, PathStrokeType (playing ? 1.8f : 1.3f));
        }

        for (int i = 0; i < (int) l->points.size(); ++i)
        {
            const auto& pt = l->points[(size_t) i];
            const float x = owner.beatToX (pt.beat);
            if (x < (float) clip.getX() - 8.0f || x > (float) clip.getRight() + 8.0f)
                continue;
            const auto r = Rectangle<float> (7.0f, 7.0f).withCentre ({ x, yFor (pt.value) });
            const bool sel = selected.count (i) > 0;
            g.setColour (sel ? Colours::white : colour);
            g.fillEllipse (r);
            g.setColour (theme::lane.darker (0.4f));
            g.drawEllipse (r, 1.0f);
            if (i == hover && ! sel)
            {
                g.setColour (Colours::white.withAlpha (0.5f));
                g.drawEllipse (r.expanded (2.0f), 1.0f);
            }
        }
    }

    // Each region's tab, over the curve so its label reads.
    if (l != nullptr && l->isKnown())
        for (const auto& r : l->lfos)
        {
            const auto b = lfoBounds (r);
            if (b.getRight() < (float) clip.getX() - 2.0f || b.getX() > (float) clip.getRight() + 2.0f)
                continue;
            const auto c = autoui::lfoColour (r.shape);
            const auto tab = b.withHeight (15.0f);
            g.setColour (playing ? c : c.withMultipliedSaturation (0.6f).darker (0.4f));
            g.fillRoundedRectangle (tab, 3.0f);
            g.setColour (theme::textOn (c));
            g.setFont (theme::font (10.5f, true));
            g.drawText (autoui::lfoLabel (r), tab.reduced (5.0f, 0.0f), Justification::centredLeft, true);
        }

    if (! marquee.isEmpty())
    {
        g.setColour (theme::accent.withAlpha (0.10f));
        g.fillRect (marquee);
        g.setColour (theme::accent.withAlpha (0.7f));
        g.drawRect (marquee, 1.0f);
    }

    // The readout: the point being dragged, or the one under the pointer.
    if (showReadout && l != nullptr)
    {
        int i = grabbed >= 0 ? grabbed : hover;
        if (i >= 0 && i < (int) l->points.size())
        {
            const auto& pt = l->points[(size_t) i];
            const auto text = readout (pt.beat, pt.value);
            g.setFont (theme::font (11.0f));
            const float w = (float) GlyphArrangement::getStringWidthInt (theme::font (11.0f), text) + 10.0f;
            float x = owner.beatToX (pt.beat) + 8.0f;
            if (x + w > (float) getWidth()) x = owner.beatToX (pt.beat) - 8.0f - w;
            float y = yFor (pt.value) - 18.0f;
            if (y < 1.0f) y = yFor (pt.value) + 6.0f;
            const Rectangle<float> box (x, y, w, 15.0f);
            g.setColour (theme::window.withAlpha (0.92f));
            g.fillRoundedRectangle (box, 3.0f);
            g.setColour (theme::text);
            g.drawText (text, box, Justification::centred);
        }
    }

    // start marker and playhead, over the lane as over the clips
    g.setColour (theme::text.withAlpha (0.35f));
    g.drawVerticalLine (roundToInt (owner.beatToX (edit.insertMarker)), 0.0f, h);
    if (ctx.engine.isPlaying())
    {
        const bool rec = ctx.engine.isRecording();
        const float w = rec ? 2.0f : 1.5f;
        g.setColour (rec ? theme::record : theme::accent);
        g.fillRect (Rectangle<float> (owner.beatToX (owner.drawnPlayheadBeats()) - w * 0.5f, 0.0f, w, h));
    }
}

void AutomationLaneView::edited (bool settled)
{
    // While dragging: the engine hears it straight away and it becomes an undo step once it
    // settles; when the gesture ends, everything else (headers, the mixer) catches up.
    if (settled)
        ctx.edit.automationChanged();
    else
    {
        ctx.edit.adjusted();
        ctx.engine.updateAutomation();
    }
    repaint();
}

void AutomationLaneView::mouseMove (const MouseEvent& e)
{
    const int h = pointAt (e.position);
    if (h != hover)
    {
        hover = h;
        showReadout = h >= 0;
        repaint();
    }
    int part = 0;
    if (h < 0)
        lfoHit (e.position, part);
    setMouseCursor (h >= 0 ? MouseCursor::DraggingHandCursor
                    : part == 1 || part == 2 ? MouseCursor::LeftRightResizeCursor
                    : part == 3 ? MouseCursor::DraggingHandCursor
                    : e.mods.isAltDown() ? MouseCursor::UpDownResizeCursor : MouseCursor::NormalCursor);
}

void AutomationLaneView::mouseExit (const MouseEvent&)
{
    if (hover >= 0 || showReadout)
    {
        hover = -1;
        showReadout = false;
        repaint();
    }
}

void AutomationLaneView::mouseDown (const MouseEvent& e)
{
    grabKeyboardFocus();
    downAt = e.position;
    mode = Mode::none;
    if (e.mods.isPopupMenu())
    {
        showMenu (e);
        return;
    }
    if (lane() != nullptr && ! lane()->isKnown())
        return;

    ctx.selectTrack (track->id);
    const int hit = pointAt (e.position);
    if (hit >= 0)
    {
        if (e.mods.isShiftDown())
        {
            if (! selected.erase (hit))
                selected.insert (hit);
        }
        else if (selected.count (hit) == 0)
            selected = { hit };
        if (selected.count (hit) == 0)
        {
            repaint();
            return;
        }
        ctx.edit.commitUndoStep();
        before = *lane();
        dragging = selected;
        grabbed = hit;
        grabBeat = before.points[(size_t) hit].beat;
        grabValue = before.points[(size_t) hit].value;
        mode = Mode::points;
        showReadout = true;
        repaint();
        return;
    }

    int part = 0;
    if (const int li = lfoHit (e.position, part); li >= 0 && part != 0)
    {
        ctx.edit.commitUndoStep();
        before = *lane();
        lfoIndex = li;
        lfoGrab = before.lfos[(size_t) li];
        mode = part == 1 ? Mode::lfoLeft : part == 2 ? Mode::lfoRight : Mode::lfoPending;
        selected.clear();
        range.reset();
        repaint();
        return;
    }

    const double beat = owner.xToBeat (e.position.x);
    if (e.mods.isAltDown() && lane() != nullptr && ! automation::isDiscrete (target))
    {
        const int seg = segmentAt (beat);
        if (seg >= 0)
        {
            ctx.edit.commitUndoStep();
            before = *lane();
            grabbed = seg;
            bendStart = before.points[(size_t) seg].shape == AutoShape::curve ? before.points[(size_t) seg].tension : 0.0f;
            mode = Mode::bend;
            return;
        }
    }
    mode = Mode::pending;
    if (! e.mods.isShiftDown())
        selected.clear();
    before = lane() != nullptr ? *lane() : AutoLane();
    repaint();
}

void AutomationLaneView::mouseDrag (const MouseEvent& e)
{
    if (mode == Mode::pending && e.getDistanceFromDragStart() > 3)
        mode = Mode::marquee;
    if (mode == Mode::lfoPending && e.getDistanceFromDragStart() > 3)
        mode = Mode::lfoMove;

    if (mode == Mode::lfoMove || mode == Mode::lfoLeft || mode == Mode::lfoRight)
    {
        auto* l = lane();
        if (l == nullptr || lfoIndex < 0 || lfoIndex >= (int) before.lfos.size())
            return;
        const double dx = owner.xToBeat (e.position.x) - owner.xToBeat (downAt.x);
        const bool free = e.mods.isCommandDown();
        *l = before;
        if (mode == Mode::lfoMove)
        {
            // Lands on the grid, kept off its neighbours and beat 0, the same length.
            const double lo = lfoIndex > 0 ? before.lfos[(size_t) lfoIndex - 1].end : 0.0;
            const double hi = lfoIndex + 1 < (int) before.lfos.size() ? before.lfos[(size_t) lfoIndex + 1].start : 1.0e12;
            double d = owner.snap (lfoGrab.start + dx, free) - lfoGrab.start;
            d = jlimit (lo - lfoGrab.start, hi - lfoGrab.end, d);
            automation::setLfoSpan (*l, lfoIndex, lfoGrab.start + d, lfoGrab.end + d);
        }
        else if (mode == Mode::lfoLeft)
            automation::setLfoSpan (*l, lfoIndex, jmin (owner.snap (lfoGrab.start + dx, free), lfoGrab.end - kLfoMinBeats), lfoGrab.end);
        else
            automation::setLfoSpan (*l, lfoIndex, lfoGrab.start, jmax (owner.snap (lfoGrab.end + dx, free), lfoGrab.start + kLfoMinBeats));
        edited (false);
        return;
    }

    if (mode == Mode::marquee)
    {
        marquee = Rectangle<float> (downAt, e.position).getIntersection (getLocalBounds().toFloat());
        auto picked = std::set<int>();
        if (const auto* l = lane())
            for (int i = 0; i < (int) l->points.size(); ++i)
                if (marquee.contains (owner.beatToX (l->points[(size_t) i].beat), yFor (l->points[(size_t) i].value)))
                    picked.insert (i);
        selected = picked;
        repaint();
        return;
    }

    auto* l = lane();
    if (l == nullptr)
        return;

    if (mode == Mode::bend)
    {
        // Up bends the segment to start fast (or down: start slow), whichever way it goes.
        const auto& a = before.points[(size_t) grabbed];
        const auto& b = before.points[(size_t) grabbed + 1];
        const float dir = valueToFrac (b.value) >= valueToFrac (a.value) ? 1.0f : -1.0f;
        const float t = jlimit (-1.0f, 1.0f, bendStart - dir * (float) e.getDistanceFromDragStartY() / 60.0f);
        *l = before;
        l->points[(size_t) grabbed].shape = std::abs (t) < 0.02f ? AutoShape::linear : AutoShape::curve;
        l->points[(size_t) grabbed].tension = std::abs (t) < 0.02f ? 0.0f : t;
        edited (false);
        return;
    }

    if (mode != Mode::points)
        return;

    // Time: the grabbed point lands on the grid (Cmd: anywhere). Value: follows the pointer.
    double dx = owner.xToBeat (e.position.x) - owner.xToBeat (downAt.x);
    double target_ = owner.snap (grabBeat + dx, e.mods.isCommandDown());
    double dBeats = target_ - grabBeat;
    const float h = (float) getHeight() - 9.0f;
    float dFrac = (float) -(e.position.y - downAt.y) / jmax (1.0f, h);
    if (e.mods.isShiftDown())
    {
        // Shift keeps it to one direction: whichever it's moved further in.
        if (std::abs (e.position.x - downAt.x) > std::abs (e.position.y - downAt.y)) dFrac = 0.0f;
        else dBeats = 0.0;
    }
    // On the lane's own scale (pan runs -1..1, so twice the height; mute is upside down).
    float dCurve = dFrac;
    if (target.kind == AutoKind::pan) dCurve = dFrac * 2.0f;
    if (target.kind == AutoKind::mute) dCurve = -dFrac;
    if (target.kind == AutoKind::mute)
        dCurve = std::abs (dFrac) > 0.25f ? (dFrac > 0 ? -1.0f : 1.0f) : 0.0f;

    *l = before;
    selected = automation::movePoints (*l, dragging, dBeats, dCurve);
    edited (false);
}

void AutomationLaneView::mouseUp (const MouseEvent& e)
{
    if (mode == Mode::lfoPending)
    {
        // A click on the tab: its editor.
        const int i = lfoIndex;
        mode = Mode::none;
        lfoIndex = -1;
        openLfoEditor (i);
        return;
    }
    if (mode == Mode::lfoMove || mode == Mode::lfoLeft || mode == Mode::lfoRight)
    {
        mode = Mode::none;
        lfoIndex = -1;
        edited (true);
        ctx.edit.commitUndoStep();
        repaint();
        return;
    }
    if (mode == Mode::marquee)
    {
        // The marquee also picks a time range (for Add LFO), on the grid.
        const bool free = e.mods.isCommandDown();
        const double a = owner.snap (owner.xToBeat (marquee.getX()), free), b = owner.snap (owner.xToBeat (marquee.getRight()), free);
        if (b - a >= kLfoMinBeats)
            range = std::make_pair (jmax (0.0, a), b);
        else
            range.reset();
    }
    if (mode == Mode::pending && ! e.mods.isPopupMenu())
        range.reset();
    if (mode == Mode::pending && ! e.mods.isPopupMenu())
    {
        // A click on empty space: a point there.
        ctx.edit.commitUndoStep();
        auto& l = ctx.edit.laneFor (*track, target);
        l.shown = true;
        const double beat = owner.snap (owner.xToBeat (e.position.x), e.mods.isCommandDown());
        const float frac = 1.0f - (e.position.y - 4.0f) / jmax (1.0f, (float) getHeight() - 9.0f);
        int i = automation::addPoint (l, { jmax (0.0, beat), fracToValue (frac), AutoShape::linear, 0.0f });
        // A new lane starts with a point at the start holding the control's value; a first
        // point drawn at the very start replaces it.
        if (l.points.size() == 2 && exactlyEqual (l.points[0].beat, l.points[1].beat))
        {
            l.points.erase (l.points.begin());
            i = 0;
        }
        selected = { i };
        ctx.edit.reenableAutomation (track.get(), &target);   // drawing puts the lane in charge
        edited (true);
        ctx.edit.commitUndoStep();
    }
    else if (mode == Mode::points || mode == Mode::bend)
    {
        edited (true);
        ctx.edit.commitUndoStep();
    }
    marquee = {};
    mode = Mode::none;
    grabbed = -1;
    showReadout = hover >= 0;
    repaint();
}

void AutomationLaneView::mouseDoubleClick (const MouseEvent& e)
{
    auto* l = lane();
    if (l == nullptr || ! l->isKnown())
        return;
    const int hit = pointAt (e.position);
    if (hit >= 0)
    {
        // The first click selected it: take it out.
        ctx.edit.commitUndoStep();
        automation::removePoints (*l, { hit });
        selected.clear();
        hover = -1;
        edited (true);
        ctx.edit.commitUndoStep();
    }
}

void AutomationLaneView::deleteSelected()
{
    auto* l = lane();
    if (l == nullptr || selected.empty())
        return;
    ctx.edit.commitUndoStep();
    automation::removePoints (*l, selected);
    selected.clear();
    edited (true);
    ctx.edit.commitUndoStep();
}

bool AutomationLaneView::keyPressed (const KeyPress& k)
{
    if ((k == KeyPress::deleteKey || k == KeyPress::backspaceKey) && ! selected.empty())
    {
        deleteSelected();
        return true;
    }
    if (k == KeyPress ('a', ModifierKeys::commandModifier, 0))
    {
        selected.clear();
        if (auto* l = lane())
            for (int i = 0; i < (int) l->points.size(); ++i)
                selected.insert (i);
        repaint();
        return true;
    }
    if (k == KeyPress::escapeKey && (! selected.empty() || range))
    {
        selected.clear();
        range.reset();
        repaint();
        return true;
    }
    return false;
}

void AutomationLaneView::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    // Scrolling and zooming work over lanes as over the clips.
    if (auto* p = getParentComponent())
        p->mouseWheelMove (e.getEventRelativeTo (p), w);
}

void AutomationLaneView::showMenu (const MouseEvent& e)
{
    auto* l = lane();
    const double beat = owner.xToBeat (e.position.x);
    const int hit = pointAt (e.position);
    if (hit >= 0 && selected.count (hit) == 0)
        selected = { hit };
    const int seg = hit >= 0 ? hit : segmentAt (beat);
    const bool known = l == nullptr || l->isKnown();

    PopupMenu m;
    if (known && l != nullptr && seg >= 0 && seg + 1 < (int) l->points.size() && ! automation::isDiscrete (target))
    {
        const auto shape = l->points[(size_t) seg].shape;
        PopupMenu::Item lin ("Straight"), cur ("Curve"), stp ("Step");
        m.addItem (1, "Straight", true, shape == AutoShape::linear);
        m.addItem (2, "Curve", true, shape == AutoShape::curve);
        m.addItem (3, "Step", true, shape == AutoShape::step);
        m.addSeparator();
    }
    // LFO regions: add one over the picked range (or this bar); the one under the mouse.
    int partHit = 0;
    const int lfoUnder = known ? lfoHit (e.position, partHit) : -1;
    if (known)
    {
        const double bpb = ctx.edit.beatsPerBar();
        const bool hasRange = range && range->second - range->first >= kLfoMinBeats;
        const double bar0 = std::floor (beat / bpb + 1.0e-9) * bpb;
        const String where = hasRange ? autoui::barText (ctx.edit, range->first) + " to " + autoui::barText (ctx.edit, range->second)
                                      : "bar " + String ((int) std::floor (bar0 / bpb + 1.0e-9) + 1);
        m.addItem (20, String::fromUTF8 ("Add LFO (") + where + ")");
        if (lfoUnder >= 0)
        {
            const auto& r = l->lfos[(size_t) lfoUnder];
            m.addItem (21, "Edit LFO...");
            m.addItem (22, "Re-roll LFO", r.shape == LfoShape::randomSteps || r.shape == LfoShape::smoothRandom);
            m.addItem (23, "Flatten LFO to Points");
            m.addItem (24, "Remove LFO");
        }
        m.addSeparator();
    }
    m.addItem (4, selected.size() > 1 ? "Delete " + String ((int) selected.size()) + " Points" : String ("Delete Point"),
               known && ! selected.empty());
    m.addItem (5, "Select All Points", known && l != nullptr && ! l->points.empty());
    m.addSeparator();
    if (l != nullptr && l->hasContent())
        m.addItem (6, l->on ? "Turn Lane Off" : "Turn Lane On", known);
    m.addItem (7, "Re-enable Automation", ctx.edit.isOverridden (*track, target));
    m.addItem (8, "Clear Lane", known && l != nullptr && l->hasContent());
    m.addItem (9, "Hide Lane");

    m.showMenuAsync (PopupMenu::Options().withTargetComponent (this).withMousePosition(),
                     [safe = Component::SafePointer<AutomationLaneView> (this), seg, beat, lfoUnder] (int r)
                     {
                         if (safe == nullptr || r == 0)
                             return;
                         auto& self = *safe;
                         auto& edit = self.ctx.edit;
                         auto* ln = self.lane();
                         auto step = [&] (std::function<void()> f)
                         {
                             edit.commitUndoStep();
                             f();
                             edit.automationChanged();
                             edit.commitUndoStep();
                         };
                         if (r >= 1 && r <= 3 && ln != nullptr && seg >= 0)
                             step ([&] {
                                 auto& p = ln->points[(size_t) seg];
                                 p.shape = r == 1 ? AutoShape::linear : r == 2 ? AutoShape::curve : AutoShape::step;
                                 if (r == 2 && exactlyEqual (p.tension, 0.0f)) p.tension = 0.5f;
                                 if (r != 2) p.tension = 0.0f;
                             });
                         else if (r == 4)
                             self.deleteSelected();
                         else if (r == 5 && ln != nullptr)
                         {
                             self.selected.clear();
                             for (int i = 0; i < (int) ln->points.size(); ++i)
                                 self.selected.insert (i);
                             self.repaint();
                         }
                         else if (r == 6 && ln != nullptr)
                             step ([&] { ln->on = ! ln->on; });
                         else if (r == 7)
                         {
                             edit.reenableAutomation (self.track.get(), &self.target);
                             edit.sendChangeMessage();
                         }
                         else if (r == 8 && ln != nullptr)
                             step ([&] { ln->points.clear(); ln->lfos.clear(); self.selected.clear(); });
                         else if (r == 20)
                             self.addLfoAt (beat);
                         else if (r == 21)
                             self.openLfoEditor (lfoUnder);
                         else if (r >= 22 && r <= 24 && ln != nullptr && lfoUnder >= 0 && lfoUnder < (int) ln->lfos.size())
                             step ([&] {
                                 if (r == 22) automation::rerollLfo (ln->lfos[(size_t) lfoUnder]);
                                 else if (r == 23) automation::flattenLfo (*ln, lfoUnder, edit.beatsPerBar(), edit.tempoMap());
                                 else automation::removeLfo (*ln, lfoUnder);
                             });
                         else if (r == 9)
                         {
                             auto t = self.track;
                             const auto target = self.target;
                             autoui::hideLane (edit, *t, target);   // may delete this view
                         }
                     });
}

//==============================================================================
AutomationLaneHeader::AutomationLaneHeader (AppContext& c, std::shared_ptr<Track> t, AutoTarget a, bool trackName, int ind)
    : track (std::move (t)), target (std::move (a)), ctx (c), showTrackName (trackName), indent (ind)
{
    pick.setWantsKeyboardFocus (false);
    pick.setTooltip ("What this lane drives: click to pick another");
    pick.onClick = [this] { showPicker(); };
    addAndMakeVisible (pick);

    on.setClickingTogglesState (false);
    on.setWantsKeyboardFocus (false);
    on.setColour (TextButton::buttonOnColourId, track->colour.withMultipliedSaturation (0.8f));
    on.setTooltip ("Turn the lane off to hear the control's own setting (its points stay)");
    on.onClick = [this]
    {
        if (auto* l = Edit::findLane (*track, target); l != nullptr && l->hasContent())
        {
            ctx.edit.commitUndoStep();
            l->on = ! l->on;
            ctx.edit.automationChanged();
            ctx.edit.commitUndoStep();
        }
    };
    addAndMakeVisible (on);

    reenable.setButtonText (String::fromUTF8 ("\xe2\x86\xba"));   // ↺
    reenable.setWantsKeyboardFocus (false);
    reenable.setColour (TextButton::buttonColourId, theme::accent.withAlpha (0.8f));
    reenable.setColour (TextButton::textColourOffId, theme::textDark);
    reenable.setTooltip ("You moved the control, so it's playing instead of this lane. Click to re-enable the lane.");
    reenable.onClick = [this]
    {
        ctx.edit.reenableAutomation (track.get(), &target);
        ctx.edit.sendChangeMessage();
    };
    addChildComponent (reenable);

    hide.setWantsKeyboardFocus (false);
    hide.setTooltip ("Hide this lane (its points stay)");
    hide.onClick = [this]
    {
        auto t = track;
        auto tg = target;
        auto& e = ctx.edit;
        MessageManager::callAsync ([&e, t, tg] { autoui::hideLane (e, *t, tg); });
    };
    addAndMakeVisible (hide);
    update();
}

void AutomationLaneHeader::update()
{
    String name = ctx.edit.laneName (*track, target);
    if (showTrackName)
        name = track->name + ": " + name;
    pick.setButtonText (name + String::fromUTF8 (" \xe2\x96\xbe"));   // ▾
    const auto* l = Edit::findLane (*track, target);
    const bool has = l != nullptr && l->hasContent();
    on.setEnabled (has);
    on.setToggleState (has && l->on, dontSendNotification);
    reenable.setVisible (ctx.edit.isOverridden (*track, target));
    resized();
}

void AutomationLaneHeader::tick()
{
    update();
    const auto* l = Edit::findLane (*track, target);
    String v;
    if (l != nullptr && ! l->isKnown())
        v = {};
    else if (l != nullptr && l->hasContent() && ctx.edit.isAutomated (*track, target))
        v = ctx.edit.formatLaneValue (*track, target, ctx.engine.isPlaying() ? autoui::playedValue (ctx.edit, *track, target)
                                                                             : l->valueAt (ctx.engine.getPlayheadBeats()));
    else
        v = ctx.edit.formatLaneValue (*track, target, ctx.edit.controlValue (*track, target));
    if (ctx.edit.isOverridden (*track, target))
        v << "  (overridden)";
    else if (l != nullptr && l->hasContent() && ! l->on)
        v << "  (off)";
    if (v != valueText)
    {
        valueText = v;
        repaint();
    }
}

void AutomationLaneHeader::paint (Graphics& g)
{
    g.fillAll (theme::header.darker (0.18f));
    g.setColour (track->colour.withAlpha (0.55f));
    g.fillRect (indent, 0, 5, getHeight());
    g.setColour (theme::border);
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());
    g.setColour (theme::textDim);
    g.setFont (theme::font (11.0f));
    g.drawText (valueText, getLocalBounds().withTrimmedLeft (indent + 16).withTrimmedRight (12).withTop (getHeight() - 20).withHeight (15),
                Justification::centredLeft, true);
}

void AutomationLaneHeader::resized()
{
    auto r = getLocalBounds().withTrimmedLeft (indent + 12).withTrimmedRight (10).withTrimmedTop (5);
    auto row = r.removeFromTop (20);
    hide.setBounds (row.removeFromRight (20));
    row.removeFromRight (3);
    on.setBounds (row.removeFromRight (30));
    row.removeFromRight (3);
    if (reenable.isVisible())
    {
        reenable.setBounds (row.removeFromRight (22));
        row.removeFromRight (3);
    }
    pick.setBounds (row);
}

void AutomationLaneHeader::mouseDown (const MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        showPicker();
}

void AutomationLaneHeader::showPicker()
{
    PopupMenu m;
    auto targets = autoui::targetsFor (ctx.edit, *track);
    auto labelFor = [this] (const AutoTarget& t, String label)
    {
        const auto* l = Edit::findLane (*track, t);
        if (l != nullptr && l->hasContent())
            label << String::fromUTF8 ("  \xe2\x97\x8f");   // ● has points
        return label;
    };
    for (size_t i = 0; i < targets.size(); ++i)
        m.addItem ((int) i + 1, labelFor (targets[i], ctx.edit.laneName (targets[i])), true, targets[i] == target);

    // Plug-ins › a plug-in › its parameters (lanes with points marked, on the plug-in too).
    bool anyPlugin = false;
    for (auto& slot : track->plugins)
    {
        const auto params = Edit::automatableParameters (*slot);
        if (params.empty())
            continue;
        if (! anyPlugin)
            m.addSeparator();
        anyPlugin = true;
        PopupMenu sub;
        bool marked = false, current = false;
        for (auto* p : params)
        {
            const auto t = Edit::parameterTarget (*slot, *p);
            const auto* l = Edit::findLane (*track, t);
            marked = marked || (l != nullptr && l->hasContent());
            current = current || t == target;
            targets.push_back (t);
            sub.addItem ((int) targets.size(), labelFor (t, p->getName (64).trim()), true, t == target);
        }
        m.addSubMenu (slot->getName() + (marked ? String::fromUTF8 ("  \xe2\x97\x8f") : String()), sub, true, nullptr, current);
    }
    // Lanes whose plug-in or parameter isn't there (removed in a merge, or not installed here).
    for (auto& l : track->automation)
        if (l.target.kind == AutoKind::param && Edit::parameterFor (*track, l.target) == nullptr)
        {
            targets.push_back (l.target);
            m.addItem ((int) targets.size(), labelFor (l.target, ctx.edit.laneName (*track, l.target) + " (not here)"), true, l.target == target);
        }
    for (auto& l : track->automation)
        if (! l.isKnown())
        {
            m.addItem (-1, "A lane from a newer Lathe", false, false);
            break;
        }
    m.addSeparator();
    m.addItem (900000, "Add Another Lane");
    m.addItem (900001, "Hide This Lane");
    m.addItem (900002, "Hide All Lanes");
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&pick),
                     [&edit = ctx.edit, t = track, current = target, targets] (int r)
                     {
                         if (r >= 1 && r <= (int) targets.size())
                             autoui::switchLane (edit, *t, current, targets[(size_t) r - 1]);
                         else if (r == 900000)
                             autoui::addLaneRow (edit, *t);
                         else if (r == 900001)
                             autoui::hideLane (edit, *t, current);
                         else if (r == 900002)
                         {
                             t->showAutomation = false;
                             edit.automationChanged();
                         }
                     });
}
} // namespace lathe
