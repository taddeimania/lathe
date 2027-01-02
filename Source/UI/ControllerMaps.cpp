#include "ControllerMaps.h"
#include "../Control/ControlSurfaces.h"

namespace lathe
{
using namespace control;

//==============================================================================
// What clicks in learn mode map to
namespace learn
{
namespace
{
    const ControlSurfaces::Device* learningDevice (AppContext& ctx)
    {
        auto* s = ctx.surfaces;
        return s != nullptr && s->learningDevice() >= 0 ? &s->getDevice (s->learningDevice()) : nullptr;
    }

    String actionWords (Action a, int send)
    {
        switch (a)
        {
            case Action::volume:    return "the volume of";
            case Action::pan:       return "the pan of";
            case Action::send:      return "send " + String (send) + " of";
            case Action::mute:      return "mute";
            case Action::solo:      return "solo";
            case Action::arm:       return "arm";
            case Action::select:    return "select";
            case Action::stopTrack: return "stop";
            default:                return actionName (a);
        }
    }
}

std::optional<LearnTarget> trackTarget (AppContext& ctx, const Track& track, Action action, bool fader, int send)
{
    auto& edit = ctx.edit;
    LearnTarget t;
    t.fader = fader;
    t.action.action = action;
    t.action.send = send;

    // The exact setting, for "this song only".
    if (action == Action::volume || action == Action::pan || action == Action::mute || action == Action::solo
        || action == Action::arm || action == Action::send)
    {
        SongMapping s;
        s.track = track.isMaster() ? String ("master") : track.uid;
        s.target = action == Action::volume ? "volume" : action == Action::pan ? "pan" : action == Action::mute ? "mute"
                 : action == Action::solo ? "solo" : action == Action::arm ? "arm" : "send";
        if (action == Action::send)
        {
            if (! isPositiveAndNotGreaterThan (send, (int) edit.buses.size()))
                return std::nullopt;
            s.bus = edit.buses[(size_t) send - 1]->uid;
        }
        t.song = s;
    }

    // By position, for the map.
    const String name = "\"" + track.name + "\"";
    if (track.isMaster())
    {
        if (action == Action::volume || action == Action::pan || action == Action::mute || action == Action::select)
        {
            t.action.track = { TrackTarget::Kind::master, 0 };
            t.label = actionWords (action, send) + " the master";
        }
        else
            return std::nullopt;
        return t;
    }
    const auto it = std::find_if (edit.tracks.begin(), edit.tracks.end(), [&] (auto& p) { return p.get() == &track; });
    const auto* d = learningDevice (ctx);
    const int n = it == edit.tracks.end() ? 0 : (int) (it - edit.tracks.begin()) - (d != nullptr ? d->trackOffset : 0) + 1;
    if (n >= 1 && n <= 64)
    {
        t.action.track = { TrackTarget::Kind::boxTrack, n };
        t.label = actionWords (action, send) + " track " + String (n) + " in the session box (now " + name + ")";
    }
    else
    {
        // A return, or a track left of the box: only this song can have it.
        t.action = {};
        t.label = actionWords (action, send) + " " + name;
        if (! t.song)
            return std::nullopt;
        t.songOnly = true;
    }
    return t;
}

std::optional<LearnTarget> slotTarget (AppContext& ctx, int trackIndex, int row)
{
    const auto* d = learningDevice (ctx);
    const int n = trackIndex - (d != nullptr ? d->trackOffset : 0) + 1, r = row - (d != nullptr ? d->rowOffset : 0) + 1;
    if (n < 1 || r < 1 || n > 64 || r > 64)
        return std::nullopt;
    LearnTarget t;
    t.action.action = Action::launchSlot;
    t.action.track = { TrackTarget::Kind::boxTrack, n };
    t.action.row = r;
    t.label = "launch the clip at track " + String (n) + ", row " + String (r) + " of the session box";
    return t;
}

std::optional<LearnTarget> sceneTarget (AppContext& ctx, int row)
{
    const auto* d = learningDevice (ctx);
    const int r = row - (d != nullptr ? d->rowOffset : 0) + 1;
    if (r < 1 || r > 64)
        return std::nullopt;
    LearnTarget t;
    t.action.action = Action::launchScene;
    t.action.row = r;
    t.label = "launch row " + String (r) + " of the session box";
    return t;
}

std::optional<LearnTarget> ringTarget (AppContext& ctx, const Track& track, Action a)
{
    const auto rings = ctx.edit.rings();
    for (size_t i = 0; i < rings.size(); ++i)
        if (rings[i].get() == &track)
        {
            LearnTarget t;
            t.action.action = a;
            t.action.ring = (int) i + 1;
            t.label = describeSpec (t.action) + " (now \"" + track.name + "\")";
            SongMapping s;
            s.track = track.uid;
            s.target = a == Action::loopVolume ? "volume" : actionName (a);
            t.song = s;
            t.fader = a == Action::loopVolume;
            return t;
        }
    return std::nullopt;
}

LearnTarget simple (Action a, const String& label)
{
    LearnTarget t;
    t.action.action = a;
    t.label = label;
    return t;
}
} // namespace learn

//==============================================================================
LearnOverlay::LearnOverlay (AppContext& c) : ctx (c)
{
    setWantsKeyboardFocus (true);
    done.onClick = [this] { finish(); };
    addAndMakeVisible (done);
}

LearnOverlay::~LearnOverlay()
{
    detachPlugins();
}

void LearnOverlay::start()
{
    auto* s = ctx.surfaces;
    if (s == nullptr || ! s->isLearning())
        return;
    mapId = s->getDevice (s->learningDevice()).map->id;
    outline = {};
    setVisible (true);
    toFront (true);
    grabKeyboardFocus();
    attachPlugins();
    startTimer (250);
    repaint();
}

void LearnOverlay::setMessage (const String& m)
{
    message = m;
    repaint();
}

void LearnOverlay::finish()
{
    stopTimer();
    detachPlugins();
    if (ctx.surfaces != nullptr)
        ctx.surfaces->endLearn();
    setVisible (false);
    if (onDone)
        onDone (mapId);
}

void LearnOverlay::timerCallback()
{
    if (ctx.surfaces == nullptr || ! ctx.surfaces->isLearning())
    {
        // Learning ended by itself (the controller was unplugged).
        stopTimer();
        detachPlugins();
        setVisible (false);
        return;
    }
    attachPlugins();   // plug-ins added since
}

void LearnOverlay::resized()
{
    done.setBounds (getLocalBounds().removeFromBottom (36).removeFromRight (90).reduced (8, 6));
}

void LearnOverlay::paint (Graphics& g)
{
    g.fillAll (theme::accent.withAlpha (0.06f));
    if (! outline.isEmpty())
    {
        g.setColour (theme::accent);
        g.drawRoundedRectangle (outline.toFloat().expanded (2.0f), 4.0f, 2.0f);
    }
    auto bar = getLocalBounds().removeFromBottom (36);
    g.setColour (theme::panel.darker (0.3f));
    g.fillRect (bar);
    g.setColour (theme::accent);
    g.fillRect (bar.removeFromTop (2));
    String who;
    if (auto* s = ctx.surfaces; s != nullptr && s->isLearning())
        who = s->getDevice (s->learningDevice()).map->name;
    g.setColour (theme::text);
    g.setFont (theme::font (13.0f, true));
    auto text = bar.reduced (12, 0).withTrimmedRight (90);
    g.drawText ("Mapping " + who + ":", text.removeFromLeft (jmin (260, text.getWidth() / 3)), Justification::centredLeft, true);
    g.setFont (theme::font (13.0f));
    g.drawFittedText (message.isNotEmpty() ? message
                                           : String ("click something in Lathe (a slot, a fader, Play...), then move a control. To map a plug-in's knob, turn it in the plug-in's window."),
                      text, Justification::centredLeft, 2);
}

bool LearnOverlay::hitTest (int x, int y)
{
    return ! probing && Component::hitTest (x, y);
}

bool LearnOverlay::keyPressed (const KeyPress& k)
{
    if (k == KeyPress::escapeKey)
    {
        finish();
        return true;
    }
    return true;   // keys don't reach Lathe while mapping (no Space starting playback under it)
}

void LearnOverlay::mouseDown (const MouseEvent& e)
{
    auto* parent = getParentComponent();
    if (parent == nullptr || e.y >= getHeight() - 36)
        return;
    const auto at = e.getPosition();
    Component* found = nullptr;
    {
        const ScopedValueSetter<bool> look (probing, true);
        found = parent->getComponentAt (parent->getLocalPoint (this, at));
    }
    for (auto* c = found; c != nullptr && c != parent; c = c->getParentComponent())
        if (auto* src = dynamic_cast<LearnSource*> (c))
        {
            Rectangle<int> area;
            if (auto t = src->learnTargetAt (c->getLocalPoint (this, at), area))
            {
                pick (*t, getLocalArea (c, area));
                return;
            }
            break;
        }
    setMessage ("That can't be mapped. You can map launch slots and scene buttons (inside the session box), the stop buttons, "
                "the looper's rings and their buttons, the mixer's faders, pans, sends, mute, solo and arm, Play, Stop, Record, Loop and the metronome, and a plug-in's "
                "knobs (turn one in its window).");
}

void LearnOverlay::pick (LearnTarget t, Rectangle<int> area)
{
    outline = area;
    repaint();
    auto use = [safe = SafePointer<LearnOverlay> (this)] (LearnTarget chosen)
    {
        if (safe == nullptr || safe->ctx.surfaces == nullptr)
            return;
        safe->ctx.surfaces->setLearnTarget (chosen);
        const auto what = chosen.songOnly && chosen.song ? safe->ctx.edit.describeTarget (*chosen.song) + ", in this song only" : chosen.label;
        safe->setMessage ("Now move a control for: " + what + "."
                          + (chosen.fader && ! chosen.songOnly ? " (A fader maps by its place in the session box, not that one track.)" : String()));
    };
    if (t.song && ! t.action.isNone() && ! t.songOnly)
    {
        // Both can have it: the map (by place, every song) or this song (exactly this setting).
        PopupMenu m;
        m.addSectionHeader ("Map it for...");
        m.addItem (1, "The map: " + t.label);
        m.addItem (2, "This song only: " + ctx.edit.describeTarget (*t.song));
        m.showMenuAsync (PopupMenu::Options().withMousePosition(), [t, use] (int r) mutable
        {
            if (r == 0)
                return;
            t.songOnly = r == 2;
            use (t);
        });
        return;
    }
    use (t);
}

//==============================================================================
// Plug-in knobs: turning one in its own window picks it.
void LearnOverlay::attachPlugins()
{
    String sig;
    for (auto& t : ctx.edit.allTracks())
        for (auto& p : t->plugins)
            sig << p->uid << ";";
    if (sig == pluginSignature)
        return;
    detachPlugins();
    pluginSignature = sig;
    for (auto& t : ctx.edit.allTracks())
        for (auto& p : t->plugins)
            if (p->instance != nullptr)
            {
                p->instance->addListener (this);
                watched.push_back ({ p->instance.get(), p });
            }
}

void LearnOverlay::detachPlugins()
{
    for (auto& [proc, slot] : watched)
        if (auto s = slot.lock(); s != nullptr && s->instance.get() == proc)
            proc->removeListener (this);
    watched.clear();
    pluginSignature.clear();
}

void LearnOverlay::audioProcessorParameterChangeGestureBegin (AudioProcessor* p, int index)
{
    MessageManager::callAsync ([safe = SafePointer<LearnOverlay> (this), p, index] { if (safe != nullptr) safe->parameterTouched (p, index); });
}

void LearnOverlay::audioProcessorParameterChanged (AudioProcessor* p, int index, float)
{
    MessageManager::callAsync ([safe = SafePointer<LearnOverlay> (this), p, index] { if (safe != nullptr) safe->parameterTouched (p, index); });
}

void LearnOverlay::parameterTouched (AudioProcessor* proc, int index)
{
    if (! isVisible())
        return;
    // One pick per turn of a knob: the same parameter again within a moment is the same turn.
    const double now = Time::getMillisecondCounterHiRes();
    const bool same = proc == lastParamOwner && index == lastParamIndex && now - lastParamTime < 1500.0;
    lastParamTime = now;
    lastParamOwner = proc;
    lastParamIndex = index;
    if (same)
        return;
    for (auto& t : ctx.edit.allTracks())
        for (size_t slotIndex = 0; slotIndex < t->plugins.size(); ++slotIndex)
        {
            auto& slot = t->plugins[slotIndex];
            if (slot->instance.get() != proc)
                continue;
            const auto params = Edit::automatableParameters (*slot);
            const auto& all = proc->getParameters();
            if (! isPositiveAndBelow (index, all.size()))
                return;
            auto* param = all[index];
            const auto pos = std::find (params.begin(), params.end(), param);
            if (pos == params.end())
                return;
            LearnTarget lt;
            SongMapping s;
            s.track = t->isMaster() ? String ("master") : t->uid;
            s.target = "param";
            s.plugin = slot->uid;
            s.param = Edit::parameterId (*param);
            s.paramName = param->getName (64);
            lt.song = s;
            // The map can have it as a device knob: one of the first 8 knobs of the selected track's
            // chosen device (Device mode on a built-in map picks which).
            const int knob = (int) (pos - params.begin()) + 1;
            auto* surfaces = ctx.surfaces;
            const int dev = surfaces != nullptr ? surfaces->learningDevice() : -1;
            const bool chosen = dev >= 0 && t->id == ctx.selection.trackId
                             && (int) slotIndex == surfaces->getDevice (dev).deviceIndex % (int) t->plugins.size();
            if (chosen && knob <= 8)
            {
                lt.action.action = Action::deviceKnob;
                lt.action.knob = knob;
                lt.label = "knob " + String (knob) + " of the selected track's device (now " + param->getName (64) + ")";
            }
            else
            {
                lt.songOnly = true;
                lt.label = ctx.edit.describeTarget (s);
            }
            pick (lt, {});
            return;
        }
}

//==============================================================================
// The map's list of controls
namespace
{
    /** What a control can be set to from its Action menu. */
    void addActionItems (PopupMenu& menu, std::vector<ActionSpec>& options, const Control& c)
    {
        auto add = [&] (PopupMenu& m, const String& text, ActionSpec a)
        {
            options.push_back (a);
            m.addItem ((int) options.size(), text, true, a == c.action);
        };
        auto spec = [] (Action a) { ActionSpec s; s.action = a; return s; };
        auto onTrack = [&] (Action a, TrackTarget t) { auto s = spec (a); s.track = t; return s; };
        auto tracksMenu = [&] (Action a, bool selected, bool master)
        {
            PopupMenu sub;
            for (int n = 1; n <= 16; ++n)
                add (sub, "Track " + String (n) + " in the box", onTrack (a, { TrackTarget::Kind::boxTrack, n }));
            if (selected) add (sub, "The selected track", onTrack (a, { TrackTarget::Kind::selected, 0 }));
            if (master)   add (sub, "The master", onTrack (a, { TrackTarget::Kind::master, 0 }));
            return sub;
        };

        add (menu, "Nothing", {});
        if (c.isGrid())
        {
            // A grid: each pad on its own track or row, from where the grid starts.
            auto own = c.action;
            for (auto a : { Action::launchSlot, Action::launchScene, Action::stopTrack, Action::mute, Action::solo, Action::arm, Action::select,
                            Action::deleteClip, Action::duplicateClip, Action::doubleClip, Action::quantizeClip, Action::selectSend, Action::loopRing })
            {
                auto s = spec (a);
                if (usesTrack (a)) s.track = own.track.kind == TrackTarget::Kind::boxTrack ? own.track : TrackTarget {};
                if (usesRow (a))   s.row = own.row;
                add (menu, String (describeAction (a)) + " (each pad its own)", s);
            }
            return;
        }
        if (c.kind != Control::Kind::button)
        {
            menu.addSubMenu ("Volume", tracksMenu (Action::volume, true, true));
            menu.addSubMenu ("Pan", tracksMenu (Action::pan, true, true));
            PopupMenu sends;
            for (int n = 1; n <= 8; ++n)
            {
                PopupMenu which;
                for (int r = 0; r <= 4; ++r)
                {
                    auto s = onTrack (Action::send, { TrackTarget::Kind::boxTrack, n });
                    s.send = r;
                    add (which, r == 0 ? String ("The send picked with Send mode") : "Send " + String (r), s);
                }
                sends.addSubMenu ("Track " + String (n) + " in the box", which);
            }
            menu.addSubMenu ("Send", sends);
            PopupMenu knobs;
            for (int k = 1; k <= 8; ++k)
            {
                auto s = spec (Action::deviceKnob);
                s.knob = k;
                add (knobs, "Knob " + String (k), s);
            }
            menu.addSubMenu ("The selected track's device", knobs);
            PopupMenu looper;
            for (auto [a, text] : { std::pair<Action, const char*> { Action::loopVolume, "Volume" }, { Action::loopFilter, "Filter" }, { Action::loopEcho, "Echo" },
                                    { Action::loopSpace, "Space" }, { Action::loopFade, "Fade" } })
            {
                PopupMenu rings;
                for (int n = 1; n <= 8; ++n)
                {
                    auto s = spec (a);
                    s.ring = n;
                    add (rings, "Ring " + String (n), s);
                }
                looper.addSubMenu (text, rings);
            }
            menu.addSubMenu ("Looper", looper);
            return;
        }
        PopupMenu transport;
        for (auto a : { Action::play, Action::stop, Action::record, Action::loop, Action::metronome, Action::tapTempo, Action::undo, Action::redo })
            add (transport, describeAction (a), spec (a));
        menu.addSubMenu ("Transport", transport);
        PopupMenu launch;
        PopupMenu slots;
        for (int n = 1; n <= 8; ++n)
        {
            PopupMenu rows;
            for (int r = 1; r <= 8; ++r)
            {
                auto s = onTrack (Action::launchSlot, { TrackTarget::Kind::boxTrack, n });
                s.row = r;
                add (rows, "Row " + String (r), s);
            }
            slots.addSubMenu ("Track " + String (n) + " in the box", rows);
        }
        launch.addSubMenu ("Launch a clip", slots);
        PopupMenu scenes;
        for (int r = 1; r <= 16; ++r)
        {
            auto s = spec (Action::launchScene);
            s.row = r;
            add (scenes, "Row " + String (r) + " of the box", s);
        }
        launch.addSubMenu ("Launch a scene", scenes);
        launch.addSubMenu ("Stop a track", tracksMenu (Action::stopTrack, true, false));
        add (launch, describeAction (Action::stopAll), spec (Action::stopAll));
        add (launch, describeAction (Action::backToArrangement), spec (Action::backToArrangement));
        PopupMenu box;
        for (auto [cols, rows, text] : { std::tuple<int, int, const char*> { -1, 0, "Left a track" }, { 1, 0, "Right a track" }, { 0, -1, "Up a scene" },
                                         { 0, 1, "Down a scene" }, { -8, 0, "Left 8 tracks" }, { 8, 0, "Right 8 tracks" },
                                         { 0, -8, "Up 8 scenes" }, { 0, 8, "Down 8 scenes" } })
        {
            auto s = spec (Action::moveBox);
            s.columns = cols;
            s.rows = rows;
            add (box, text, s);
        }
        launch.addSubMenu ("Move the session box", box);
        PopupMenu clips;
        for (auto a : { Action::deleteClip, Action::duplicateClip, Action::doubleClip, Action::quantizeClip })
        {
            PopupMenu tracks;
            for (int n = 1; n <= 8; ++n)
            {
                PopupMenu rows;
                for (int r = 1; r <= 8; ++r)
                {
                    auto s = onTrack (a, { TrackTarget::Kind::boxTrack, n });
                    s.row = r;
                    add (rows, "Row " + String (r), s);
                }
                tracks.addSubMenu ("Track " + String (n) + " in the box", rows);
            }
            clips.addSubMenu (describeAction (a), tracks);
        }
        launch.addSubMenu ("Change a clip", clips);
        menu.addSubMenu ("Launch view", launch);
        PopupMenu looper;
        for (auto [a, text] : { std::pair<Action, const char*> { Action::loopRing, "Tap, hold and double-tap" }, { Action::loopUndo, "Undo a layer" },
                                { Action::loopRedo, "Bring back a layer" }, { Action::loopStop, "Stop" }, { Action::loopHalf, "Half speed" },
                                { Action::loopReverse, "Reverse" } })
        {
            PopupMenu rings;
            for (int n = 1; n <= 8; ++n)
            {
                auto s = spec (a);
                s.ring = n;
                add (rings, "Ring " + String (n), s);
            }
            looper.addSubMenu (text, rings);
        }
        add (looper, "Keep what's playing as a scene", spec (Action::loopKeepScene));
        add (looper, "The Looper layout on or off", spec (Action::looperLayout));
        menu.addSubMenu ("Looper", looper);
        PopupMenu tracks;
        tracks.addSubMenu ("Mute", tracksMenu (Action::mute, true, true));
        tracks.addSubMenu ("Solo", tracksMenu (Action::solo, true, false));
        tracks.addSubMenu ("Arm", tracksMenu (Action::arm, true, false));
        tracks.addSubMenu ("Select", tracksMenu (Action::select, false, true));
        menu.addSubMenu ("Tracks", tracks);
        PopupMenu returns;
        for (int r = 1; r <= 8; ++r)
        {
            auto s = spec (Action::selectSend);
            s.send = r;
            add (returns, "Return " + String (r), s);
        }
        menu.addSubMenu ("Pick the return for Send mode", returns);
        add (menu, "Shift (while held, controls do their Shift action)", spec (Action::shift));
    }

    /** Lights: a value to send for each state, or none. */
    class LightsEditor : public Component
    {
    public:
        LightsEditor (const Lights& l, std::function<void (Lights)> apply) : lights (l), onApply (std::move (apply))
        {
            on.setButtonText ("Light it up");
            on.setToggleState (lights.style != Lights::Style::none, dontSendNotification);
            on.onClick = [this] { save(); };
            addAndMakeVisible (on);
            note.setFont (theme::font (12.0f));
            note.setColour (Label::textColourId, theme::textDim);
            note.setText (lights.style == Lights::Style::apcRgb || lights.style == Lights::Style::launchpadRgb
                              ? "It uses the controller's colours. Values below replace them."
                              : "The value sent back (as velocity or CC value) for each state. Your controller's manual says which value is which colour.",
                          dontSendNotification);
            addAndMakeVisible (note);
            const LightState states[] = { LightState::off, LightState::clip, LightState::playing, LightState::queued, LightState::recording };
            const char* names[] = { "Off", "Has a clip", "Playing", "Queued", "Recording" };
            for (int i = 0; i < 5; ++i)
            {
                auto* l = labels.add (new Label ({}, names[i]));
                addAndMakeVisible (l);
                auto* s = values.add (new Slider (Slider::IncDecButtons, Slider::TextBoxLeft));
                s->setRange (0, 127, 1);
                s->setValue (lights.style == Lights::Style::values ? lights.lightValue (states[i]) : (i == 0 ? 0 : i), dontSendNotification);
                s->onValueChange = [this] { on.setToggleState (true, dontSendNotification); save(); };
                addAndMakeVisible (s);
                this->states.push_back (states[i]);
            }
            setSize (320, 60 + 5 * 28);
        }
        void resized() override
        {
            auto r = getLocalBounds().reduced (8);
            on.setBounds (r.removeFromTop (24));
            note.setBounds (r.removeFromTop (34));
            for (int i = 0; i < values.size(); ++i)
            {
                auto row = r.removeFromTop (28);
                labels[i]->setBounds (row.removeFromLeft (110));
                values[i]->setBounds (row.removeFromLeft (150).reduced (0, 2));
            }
        }

    private:
        void save()
        {
            Lights out;
            if (on.getToggleState())
            {
                out.style = Lights::Style::values;
                out.channel = lights.channel;
                for (size_t i = 0; i < states.size(); ++i)
                    out.values[states[i]] = (int) values[(int) i]->getValue();
            }
            lights = out;
            onApply (out);
        }
        Lights lights;
        std::function<void (Lights)> onApply;
        ToggleButton on;
        Label note;
        OwnedArray<Label> labels;
        OwnedArray<Slider> values;
        std::vector<LightState> states;
    };

    class ControllerMapPanel : public Component, private ListBoxModel, private Timer
    {
    public:
        ControllerMapPanel (AppContext& c, const String& id) : ctx (c), mapId (id)
        {
            name.onReturnKey = name.onFocusLost = [this] { rename(); };
            addAndMakeVisible (name);
            info.setFont (theme::font (12.0f));
            info.setColour (Label::textColourId, theme::textDim);
            info.setJustificationType (Justification::topLeft);
            addAndMakeVisible (info);
            learnButton.onClick = [this] { learnNow(); };
            exportButton.onClick = [this] { exportMap(); };
            deleteButton.onClick = [this] { deleteMap(); };
            copyButton.onClick = [this] { copyMap(); };
            for (auto* b : { &learnButton, &exportButton, &deleteButton, &copyButton })
                addAndMakeVisible (b);
            list.setModel (this);
            list.setRowHeight (28);
            list.setColour (ListBox::backgroundColourId, theme::panel.darker (0.15f));
            addAndMakeVisible (list);
            songHeading.setText ("Song mappings in this song", dontSendNotification);
            songHeading.setFont (theme::font (13.0f, true));
            addAndMakeVisible (songHeading);
            songList.setModel (&songModel);
            songList.setRowHeight (26);
            songList.setColour (ListBox::backgroundColourId, theme::panel.darker (0.15f));
            addAndMakeVisible (songList);
            songModel.owner = this;
            load();
            setSize (760, 560);
            startTimer (500);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12);
            auto top = r.removeFromTop (28);
            for (auto* b : { &deleteButton, &exportButton, &copyButton, &learnButton })
                if (b->isVisible())
                {
                    b->setBounds (top.removeFromRight (b == &learnButton ? 150 : 120));
                    top.removeFromRight (6);
                }
            name.setBounds (top);
            r.removeFromTop (6);
            info.setBounds (r.removeFromTop (36));
            auto songs = r.removeFromBottom (jmin (150, 28 + 26 * jmax (1, (int) songRows.size())));
            songHeading.setBounds (songs.removeFromTop (24));
            songList.setBounds (songs);
            r.removeFromBottom (8);
            list.setBounds (r);
        }

    private:
        std::shared_ptr<const Map> map() const   { return ctx.surfaces != nullptr ? ctx.surfaces->findMap (mapId) : nullptr; }
        String portUsing() const
        {
            if (auto* s = ctx.surfaces)
                for (auto& p : s->controllerPorts())
                    if (s->mapIdForPort (p) == mapId)
                        return p;
            return {};
        }

        void load()
        {
            auto m = map();
            if (m == nullptr)
                return;
            shownMap = m;
            name.setText (m->name, dontSendNotification);
            name.setReadOnly (m->builtin);
            copyButton.setVisible (m->builtin);
            deleteButton.setVisible (! m->builtin);
            learnButton.setButtonText (m->builtin ? "Map (into a copy)" : "Map (learn)");
            const auto port = portUsing();
            learnButton.setEnabled (port.isNotEmpty());
            learnButton.setTooltip (port.isNotEmpty() ? "Click something in Lathe, then move a control on " + port
                                                      : "Plug in the controller and pick this map for it in Settings to learn more controls");
            info.setText ((m->builtin ? String ("Built into Lathe: Map makes a copy of your own to change. ") : String())
                              + String ((int) m->controls.size()) + (m->controls.size() == 1 ? " control" : " controls")
                              + (port.isNotEmpty() ? ", used by " + port : String (", not in use now")) + ". Click an action to change it. "
                              + "Controls not listed reach tracks as notes.",
                          dontSendNotification);
            songRows.clear();
            for (auto& sm : ctx.edit.songMappings)
                if (sm.controller == m->id || (port.isNotEmpty() && sm.port == port))
                    songRows.push_back (sm);
            list.updateContent();
            list.repaint();
            songList.updateContent();
            songList.repaint();
            resized();
        }

        void timerCallback() override
        {
            if (map() != shownMap || ctx.edit.songMappings.size() != songCount)
            {
                songCount = ctx.edit.songMappings.size();
                load();
            }
        }

        bool change (std::function<void (Map&)> fn)
        {
            auto m = map();
            if (m == nullptr || m->builtin)
                return false;
            Map copy = *m;
            fn (copy);
            const auto r = ctx.surfaces->updateUserMap (copy);
            if (r.failed())
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Controller map", r.getErrorMessage());
            load();
            return r.wasOk();
        }

        void rename()
        {
            auto m = map();
            if (m == nullptr || m->builtin || name.getText().trim().isEmpty() || name.getText().trim() == m->name)
                return;
            change ([n = name.getText().trim()] (Map& x) { x.name = n; });
        }

        void learnNow()
        {
            const auto port = portUsing();
            auto start = ctx.startLearning;
            if (port.isEmpty() || ! start)
                return;
            if (auto* dw = findParentComponentOfClass<DialogWindow>())
                dw->exitModalState (0);
            MessageManager::callAsync ([start, port] { start (port); });
        }

        void exportMap()
        {
            auto m = map();
            if (m == nullptr)
                return;
            chooser = std::make_unique<FileChooser> ("Export the controller map",
                                                     File::getSpecialLocation (File::userDocumentsDirectory).getChildFile (m->id + ".json"), "*.json");
            chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting,
                                  [m] (const FileChooser& fc)
            {
                const auto f = fc.getResult();
                if (f == File())
                    return;
                if (auto r = UserMaps::exportTo (*m, f.withFileExtension ("json")); r.failed())
                    AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Export", r.getErrorMessage());
            });
        }

        void deleteMap()
        {
            auto m = map();
            if (m == nullptr || m->builtin)
                return;
            AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, "Delete \"" + m->name + "\"?",
                                          "Its file goes to the bin. Controllers using it go back to no map.", "Delete", "Cancel", nullptr,
                                          ModalCallbackFunction::create ([safe = SafePointer<ControllerMapPanel> (this), id = m->id] (int r)
            {
                if (r != 1 || safe == nullptr || safe->ctx.surfaces == nullptr)
                    return;
                safe->ctx.surfaces->removeUserMap (id);
                if (auto* dw = safe->findParentComponentOfClass<DialogWindow>())
                    dw->exitModalState (0);
            }));
        }

        void copyMap()
        {
            auto m = map();
            if (m == nullptr || ctx.surfaces == nullptr)
                return;
            String id;
            if (auto r = ctx.surfaces->newUserMap (portUsing(), m->id, {}, id); r.failed())
            {
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Controller map", r.getErrorMessage());
                return;
            }
            mapId = id;
            load();
        }

        // --- the controls
        int getNumRows() override   { auto m = map(); return m != nullptr ? (int) m->controls.size() : 0; }
        void paintListBoxItem (int, Graphics&, int, int, bool) override {}

        class RowComponent : public Component
        {
        public:
            explicit RowComponent (ControllerMapPanel& p) : panel (p)
            {
                label.setEditable (false, true);
                label.onTextChange = [this] { const auto t = label.getText(); panel.change ([this, t] (Map& m) { if (isPositiveAndBelow (row, (int) m.controls.size())) m.controls[(size_t) row].label = t; }); };
                midi.setColour (Label::textColourId, theme::textDim);
                midi.setFont (theme::font (12.0f));
                for (auto k : { Control::Kind::button, Control::Kind::fader, Control::Kind::knob, Control::Kind::endless })
                    kind.addItem (describeKind (k), (int) k + 1);
                kind.onChange = [this] { pickKind(); };
                action.onClick = [this] { pickAction(); };
                lights.onClick = [this] { editLights(); };
                remove.setTooltip ("Delete this control: it plays notes again");
                remove.onClick = [this] { panel.change ([this] (Map& m) { if (isPositiveAndBelow (row, (int) m.controls.size())) m.controls.erase (m.controls.begin() + row); }); };
                for (Component* c : { (Component*) &label, (Component*) &midi, (Component*) &kind, (Component*) &action, (Component*) &lights, (Component*) &remove })
                    addAndMakeVisible (c);
            }
            void show (int r, const Control& c, bool readOnly)
            {
                row = r;
                label.setText (c.label.isNotEmpty() ? c.label : "Control " + String (r + 1), dontSendNotification);
                label.setEditable (false, ! readOnly);
                midi.setText (describeMessage (c), dontSendNotification);
                kind.setSelectedId ((int) c.kind + 1, dontSendNotification);
                kind.setEnabled (! readOnly && ! c.isGrid());
                String does = describeSpec (c.action, c.isGrid());
                if (c.modeGroup.isNotEmpty())   does << " (or by mode)";
                if (c.hasShift)                 does << "; Shift: " << describeSpec (c.shift, c.isGrid());
                action.setButtonText (does);
                action.setTooltip (does);
                action.setEnabled (! readOnly);
                lights.setButtonText (c.lights.style == Lights::Style::none ? "No lights" : c.lights.style == Lights::Style::values ? "Lights" : "Its colours");
                lights.setEnabled (! readOnly && c.kind == Control::Kind::button);
                remove.setVisible (! readOnly);
            }
            void resized() override
            {
                auto r = getLocalBounds().reduced (4, 2);
                remove.setBounds (r.removeFromRight (26));
                lights.setBounds (r.removeFromRight (90).reduced (2, 0));
                kind.setBounds (r.removeFromRight (110).reduced (2, 0));
                label.setBounds (r.removeFromLeft (140));
                midi.setBounds (r.removeFromLeft (170));
                action.setBounds (r.reduced (2, 0));
            }

        private:
            void pickKind()
            {
                const auto k = (Control::Kind) (kind.getSelectedId() - 1);
                if (! panel.change ([this, k] (Map& m)
                {
                    if (! isPositiveAndBelow (row, (int) m.controls.size()))
                        return;
                    auto& c = m.controls[(size_t) row];
                    const bool wasButton = c.kind == Control::Kind::button, isButton = k == Control::Kind::button;
                    c.kind = k;
                    if (wasButton != isButton)   // a button can't set a level, a fader can't be pressed
                    {
                        c.action = {};
                        c.hasShift = false;
                        c.modeGroup.clear();
                        c.byMode.clear();
                        c.lights = {};
                    }
                }))
                    panel.load();
            }
            void pickAction()
            {
                auto m = panel.map();
                if (m == nullptr || ! isPositiveAndBelow (row, (int) m->controls.size()))
                    return;
                const auto c = m->controls[(size_t) row];
                auto options = std::make_shared<std::vector<ActionSpec>>();
                PopupMenu menu;
                addActionItems (menu, *options, c);
                menu.showMenuAsync (PopupMenu::Options().withTargetComponent (&action),
                                    [safe = SafePointer<RowComponent> (this), options, r = row] (int chosen)
                {
                    if (safe == nullptr || chosen <= 0 || chosen > (int) options->size())
                        return;
                    const auto a = (*options)[(size_t) chosen - 1];
                    safe->panel.change ([r, a] (Map& map)
                    {
                        if (! isPositiveAndBelow (r, (int) map.controls.size()))
                            return;
                        auto& ctl = map.controls[(size_t) r];
                        ctl.action = a;
                        ctl.modeGroup.clear();   // the menu sets what it does in every mode
                        ctl.byMode.clear();
                    });
                });
            }
            void editLights()
            {
                auto m = panel.map();
                if (m == nullptr || ! isPositiveAndBelow (row, (int) m->controls.size()))
                    return;
                auto editor = std::make_unique<LightsEditor> (m->controls[(size_t) row].lights, [safe = SafePointer<RowComponent> (this), r = row] (Lights l)
                {
                    if (safe != nullptr)
                        safe->panel.change ([r, l] (Map& map) { if (isPositiveAndBelow (r, (int) map.controls.size())) map.controls[(size_t) r].lights = l; });
                });
                CallOutBox::launchAsynchronously (std::move (editor), lights.getScreenBounds(), nullptr);
            }

            ControllerMapPanel& panel;
            int row = 0;
            Label label, midi;
            ComboBox kind;
            TextButton action, lights, remove { "x" };
        };

        Component* refreshComponentForRow (int row, bool, Component* existing) override
        {
            auto m = map();
            if (m == nullptr || ! isPositiveAndBelow (row, (int) m->controls.size()))
            {
                delete existing;
                return nullptr;
            }
            auto* rc = dynamic_cast<RowComponent*> (existing);
            if (rc == nullptr)
            {
                delete existing;
                rc = new RowComponent (*this);
            }
            rc->show (row, m->controls[(size_t) row], m->builtin);
            return rc;
        }

        // --- the song's mappings for this controller
        struct SongModel : public ListBoxModel
        {
            ControllerMapPanel* owner = nullptr;
            int getNumRows() override   { return jmax (1, (int) owner->songRows.size()); }
            void paintListBoxItem (int row, Graphics& g, int w, int h, bool) override
            {
                g.setFont (theme::font (12.5f));
                if (owner->songRows.empty())
                {
                    g.setColour (theme::textDim);
                    g.drawText ("None. In learn mode, click a fader, a mute or a plug-in's knob and pick \"This song only\".", 8, 0, w - 16, h,
                                Justification::centredLeft, true);
                    return;
                }
                const auto& sm = owner->songRows[(size_t) row];
                g.setColour (theme::text);
                g.drawText (Edit::describeControl (sm) + "  ->  " + owner->ctx.edit.describeTarget (sm), 8, 0, w - 90, h, Justification::centredLeft, true);
                g.setColour (theme::textDim);
                g.drawText ("Remove", w - 80, 0, 72, h, Justification::centredRight, false);
            }
            void listBoxItemClicked (int row, const MouseEvent& e) override
            {
                if (! isPositiveAndBelow (row, (int) owner->songRows.size()) || e.x < e.eventComponent->getWidth() - 90)
                    return;
                auto& edit = owner->ctx.edit;
                edit.clearSongMapping (owner->songRows[(size_t) row]);
                edit.touched();
                edit.commitUndoStep();
                if (owner->ctx.surfaces != nullptr)
                    owner->ctx.surfaces->songMappingsChanged();
                owner->load();
            }
        };

        AppContext& ctx;
        String mapId;
        std::shared_ptr<const Map> shownMap;
        size_t songCount = 0;
        TextEditor name;
        Label info, songHeading;
        TextButton learnButton { "Map (learn)" }, exportButton { "Export..." }, deleteButton { "Delete Map" }, copyButton { "Make a Copy" };
        ListBox list, songList;
        SongModel songModel;
        std::vector<SongMapping> songRows;
        std::unique_ptr<FileChooser> chooser;
    };
}

void showControllerMapWindow (AppContext& ctx, const String& mapId)
{
    if (ctx.surfaces == nullptr || ctx.surfaces->findMap (mapId) == nullptr)
        return;
    DialogWindow::LaunchOptions o;
    o.content.setOwned (new ControllerMapPanel (ctx, mapId));
    o.dialogTitle = "Controller Map: " + ctx.surfaces->findMap (mapId)->name;
    o.dialogBackgroundColour = theme::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.launchAsync();
}

//==============================================================================
// Settings > Control surfaces
ControlSurfacesSection::ControlSurfacesSection (AppContext& c) : ctx (c)
{
    for (auto* l : { &note, &problems })
    {
        l->setFont (theme::font (12.0f));
        l->setColour (Label::textColourId, theme::textDim);
        l->setJustificationType (Justification::topLeft);
        l->setMinimumHorizontalScale (1.0f);
        addAndMakeVisible (l);
    }
    problems.setColour (Label::textColourId, theme::record.brighter (0.3f));
    importButton.setTooltip ("Add a controller map someone shared (a .json file). Files from a newer Lathe, or that aren't maps, are refused.");
    importButton.onClick = [this] { importMap(); };
    folderButton.setTooltip ("Your maps are files in Documents/Lathe/Controllers");
    folderButton.onClick = [this]
    {
        if (auto* s = ctx.surfaces; s != nullptr && s->getUserMaps() != nullptr)
        {
            auto dir = s->getUserMaps()->getDirectory();
            dir.createDirectory();
            dir.startAsProcess();
        }
    };
    addAndMakeVisible (importButton);
    addAndMakeVisible (folderButton);
    rebuild();
    startTimer (1000);
}

String ControlSurfacesSection::signature() const
{
    String sig;
    if (auto* s = ctx.surfaces)
    {
        for (auto& p : s->controllerPorts())
            sig << p << "=" << s->mapIdForPort (p) << ";";
        for (auto& m : s->allMaps())
            sig << m->id << ":" << m->name << ";";
        if (auto* u = s->getUserMaps())
            sig << (int) u->problems().size();
    }
    return sig;
}

void ControlSurfacesSection::timerCallback()
{
    if (signature() != shown)
    {
        rebuild();
        if (onSizeChanged)
            onSizeChanged();
    }
}

void ControlSurfacesSection::rebuild()
{
    rows.clear();
    shown = signature();
    auto* s = ctx.surfaces;
    if (s == nullptr)
        return;
    if (auto* u = s->getUserMaps())
        u->reload();   // a file dropped in the folder, or fixed
    const auto maps = s->allMaps();
    for (auto& port : s->controllerPorts())
    {
        Row row;
        row.portName = port;
        row.port = std::make_unique<Label> (String(), port);
        row.port->setMinimumHorizontalScale (0.7f);
        row.map = std::make_unique<ComboBox>();
        row.map->addItem ("No map (an ordinary MIDI input)", 1);
        row.map->addSeparator();
        for (size_t i = 0; i < maps.size(); ++i)
            row.map->addItem (maps[i]->name + (maps[i]->builtin ? "  (built in)" : "  (yours)"), 100 + (int) i);
        const auto current = s->mapIdForPort (port);
        row.map->setSelectedId (1, dontSendNotification);
        for (size_t i = 0; i < maps.size(); ++i)
            if (maps[i]->id == current)
                row.map->setSelectedId (100 + (int) i, dontSendNotification);
        row.map->onChange = [this, port, maps, box = row.map.get()]
        {
            const int id = box->getSelectedId();
            if (auto* surfaces = ctx.surfaces)
                surfaces->assignMap (port, id >= 100 && id - 100 < (int) maps.size() ? maps[(size_t) id - 100]->id : String());
            shown = signature();
        };
        row.learn = std::make_unique<TextButton> ("Map");
        row.learn->setTooltip ("Learn: click something in Lathe, then move a control on " + port
                               + ". A built-in map is copied first, so it stays as it is.");
        row.learn->onClick = [this, port]
        {
            auto start = ctx.startLearning;
            if (! start)
                return;
            if (auto* dw = findParentComponentOfClass<DialogWindow>())
                dw->exitModalState (0);
            MessageManager::callAsync ([start, port] { start (port); });
        };
        row.edit = std::make_unique<TextButton> ("Edit...");
        row.edit->setTooltip ("The map's controls: change what each does, its lights, or delete it; export the map");
        row.edit->setEnabled (current.isNotEmpty());
        row.edit->onClick = [this, current]
        {
            if (ctx.showControllerMap)
                ctx.showControllerMap (current);
        };
        for (Component* c : { (Component*) row.port.get(), (Component*) row.map.get(), (Component*) row.learn.get(), (Component*) row.edit.get() })
            addAndMakeVisible (c);
        rows.push_back (std::move (row));
    }
    note.setText (rows.empty() ? "Plug in a MIDI controller and it shows up here. The Akai APC mini mk2 and APC Key 25 mk2 and the Novation "
                                 "Launchpad Pro MK3 work by themselves; any other controller can have a map of your own (Map, then click "
                                 "something in Lathe and move a control). See the guide's Control surfaces page."
                               : "Each controller can use a built-in map, one of your own, or none. Map learns: click something in Lathe, "
                                 "then move a control. The outline in the Launch view shows which tracks and scenes a controller plays. "
                                 "With a map of your own, only its controls are kept from tracks: the rest still plays notes.",
                  dontSendNotification);
    String trouble;
    if (auto* u = s->getUserMaps())
        for (auto& p : u->problems())
            trouble << "Not read: " << p.file.getFileName() << ": " << p.why << "\n";
    problems.setText (trouble.trim(), dontSendNotification);
    problems.setVisible (trouble.isNotEmpty());
    resized();
}

int ControlSurfacesSection::preferredHeight() const
{
    return (int) rows.size() * 28 + 50 + (problems.isVisible() ? 18 * jmax (1, problems.getText().length() > 0 ? StringArray::fromLines (problems.getText()).size() : 0) : 0) + 30;
}

void ControlSurfacesSection::resized()
{
    auto r = getLocalBounds();
    for (auto& row : rows)
    {
        auto line = r.removeFromTop (28).reduced (0, 2);
        row.port->setBounds (line.removeFromLeft (jmin (220, line.getWidth() / 3)));
        row.edit->setBounds (line.removeFromRight (70));
        line.removeFromRight (6);
        row.learn->setBounds (line.removeFromRight (60));
        line.removeFromRight (6);
        row.map->setBounds (line);
    }
    note.setBounds (r.removeFromTop (48));
    if (problems.isVisible())
        problems.setBounds (r.removeFromTop (18 * StringArray::fromLines (problems.getText()).size()));
    auto buttons = r.removeFromTop (26);
    importButton.setBounds (buttons.removeFromLeft (130));
    buttons.removeFromLeft (8);
    folderButton.setBounds (buttons.removeFromLeft (150));
}

void ControlSurfacesSection::importMap()
{
    chooser = std::make_unique<FileChooser> ("Import a controller map", File::getSpecialLocation (File::userDocumentsDirectory), "*.json");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                          [safe = SafePointer<ControlSurfacesSection> (this)] (const FileChooser& fc)
    {
        const auto f = fc.getResult();
        if (safe == nullptr || f == File() || safe->ctx.surfaces == nullptr || safe->ctx.surfaces->getUserMaps() == nullptr)
            return;
        String id;
        if (auto r = safe->ctx.surfaces->getUserMaps()->importFile (f, id); r.failed())
        {
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Import a controller map", r.getErrorMessage());
            return;
        }
        safe->ctx.surfaces->refresh();   // it may match a controller that's plugged in
        safe->rebuild();
        if (safe->onSizeChanged)
            safe->onSizeChanged();
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Import a controller map",
                                          "Added \"" + safe->ctx.surfaces->findMap (id)->name + "\". Pick it for a controller here.");
    });
}
} // namespace lathe
