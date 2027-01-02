#include "Widgets.h"
#include "../Devices/Device.h"
#include "Dialogs.h"
#include "../Host/RemotePlugin.h"
#include "GlobalKeys.h"
#include "../Engine/Bounce.h"

namespace lathe
{
std::optional<double> playBeatIn (AppContext& ctx, int trackId, const Clip& c)
{
    if (! ctx.engine.isPlaying())
        return std::nullopt;
    if (auto t = ctx.edit.findTrack (trackId); t != nullptr && t->isSlotClip (c.id))
    {
        const auto st = ctx.engine.getSessionStatus (trackId);
        const auto* playing = ctx.edit.slotClip (*t, st.playing);
        if (playing == nullptr || playing->id != c.id)
            return std::nullopt;
        return st.beats;
    }
    return ctx.engine.getPlayheadBeats() - c.start;
}

void styleToggle (TextButton& b, const String& text, Colour onColour, const String& tooltip)
{
    b.setButtonText (text);
    b.setClickingTogglesState (false);
    b.setColour (TextButton::buttonOnColourId, onColour);
    b.setColour (TextButton::textColourOnId, theme::textDark);
    b.setTooltip (tooltip);
    b.setWantsKeyboardFocus (false);
}

//==============================================================================
Fader::Fader() : Slider (Slider::LinearVertical, Slider::NoTextBox)
{
    setRange (0.0, 1.0);
    setDoubleClickReturnValue (true, theme::dbToFaderPos (0.0f));
    setPopupDisplayEnabled (true, true, nullptr);
    setVelocityModeParameters (0.6, 1, 0.0, true, ModifierKeys::shiftModifier);
    setScrollWheelEnabled (false);   // the wheel scrolls the mixer; it mustn't change the mix on the way
    setWantsKeyboardFocus (false);
}

Knob::Knob (bool bipolar) : Slider (Slider::RotaryHorizontalVerticalDrag, Slider::NoTextBox)
{
    setRotaryParameters (MathConstants<float>::pi * 1.25f, MathConstants<float>::pi * 2.75f, true);
    setPopupDisplayEnabled (true, true, nullptr);
    setScrollWheelEnabled (false);   // (as the fader)
    setWantsKeyboardFocus (false);
    if (bipolar)
        setRange (-1.0, 1.0);
}

//==============================================================================
LevelMeter::LevelMeter (std::shared_ptr<Track> t)
{
    setInterceptsMouseClicks (true, false);
    if (t != nullptr)
        setSource (t, &t->meterL, &t->meterR);
}

void LevelMeter::setSource (std::shared_ptr<void> o, std::atomic<float>* l, std::atomic<float>* r)
{
    if (o == owner && l == sourceL)
        return;
    owner = std::move (o);
    sourceL = l;
    sourceR = r;
    left = right = 0.0f;
    clipped = false;
    repaint();
}

void LevelMeter::tick()
{
    if (sourceL == nullptr || sourceR == nullptr)
        return;
    const float l = sourceL->exchange (0.0f);
    const float r = sourceR->exchange (0.0f);
    if (l >= 1.0f || r >= 1.0f)
        clipped = true;

    const float newLeft = jmax (l, left * 0.82f);
    const float newRight = jmax (r, right * 0.82f);
    if (std::abs (newLeft - left) > 0.0005f || std::abs (newRight - right) > 0.0005f || newLeft > 0.0f)
    {
        left = newLeft < 0.0001f ? 0.0f : newLeft;
        right = newRight < 0.0001f ? 0.0f : newRight;
        repaint();
    }
}

void LevelMeter::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    auto clipArea = r.removeFromTop (4.0f);
    g.setColour (clipped ? theme::meterHigh : theme::border);
    g.fillRect (clipArea.reduced (0.0f, 0.5f));

    g.setColour (theme::border);
    g.fillRect (r);

    auto drawBar = [&] (Rectangle<float> area, float gain)
    {
        const float pos = theme::dbToFaderPos (Decibels::gainToDecibels (gain, kSilenceDb));
        if (pos <= 0.0f)
            return;

        auto bar = area.withTop (area.getBottom() - area.getHeight() * pos);
        const float yellowLine = area.getBottom() - area.getHeight() * theme::dbToFaderPos (-12.0f);
        const float redLine = area.getBottom() - area.getHeight() * theme::dbToFaderPos (-3.0f);

        g.setColour (theme::meterLow);
        g.fillRect (bar.withTop (jmax (bar.getY(), yellowLine)));
        if (bar.getY() < yellowLine)
        {
            g.setColour (theme::meterMid);
            g.fillRect (bar.withTop (jmax (bar.getY(), redLine)).withBottom (yellowLine));
        }
        if (bar.getY() < redLine)
        {
            g.setColour (theme::meterHigh);
            g.fillRect (bar.withBottom (redLine));
        }
    };

    auto inner = r.reduced (1.0f);
    const float w = (inner.getWidth() - 1.0f) * 0.5f;
    drawBar (inner.removeFromLeft (w), left);
    inner.removeFromLeft (1.0f);
    drawBar (inner, right);
}

//==============================================================================
namespace
{
constexpr int kFromTrackBase = 1000000;   // + track id

const Track* findAnyTrack (const Edit& edit, int id)
{
    for (auto& t : edit.tracks)
        if (t->id == id)
            return t.get();
    return nullptr;
}

bool canFeed (const Track& source, const Track& to)
{
    // Audio tracks take any track's sound; MIDI tracks take another MIDI track's notes.
    return source.id != to.id && source.holdsClips() && (to.isAudio() || source.isMidi());
}
} // namespace

String describeInput (const Track& t, const Edit* edit)
{
    if (t.isMidi() && t.input.isTrack())
    {
        const auto* src = edit != nullptr ? findAnyTrack (*edit, t.input.track) : nullptr;
        return src != nullptr ? "From " + src->name : String ("From a track");
    }
    if (t.isMidi())
        return t.midiInput == "All" ? String ("All MIDI") : t.midiInput == "None" ? String ("No MIDI") : t.midiInput;

    if (t.input.isTrack())
    {
        const auto* src = edit != nullptr ? findAnyTrack (*edit, t.input.track) : nullptr;
        return src != nullptr ? "From " + src->name : String ("From a track");
    }
    if (t.input.channel < 0)
        return "No input";
    return t.input.stereo ? "In " + String (t.input.channel + 1) + "/" + String (t.input.channel + 2)
                          : "In " + String (t.input.channel + 1);
}

String audioInputKey (const Edit& edit, const Track& t, int numInputs)
{
    String key;
    key << numInputs << ":" << t.input.channel << (t.input.stereo ? "s" : "m") << t.input.track << "|";
    for (auto& o : edit.tracks)
        if (canFeed (*o, t))
            key << o->id << "=" << o->name << ",";
    return key;
}

void fillAudioInputs (ComboBox& box, const Edit& edit, const Track& t, int numInputs)
{
    box.clear (dontSendNotification);
    box.addItem ("No input", 1);

    // Another track's sound (an instrument with its effects, say), taken inside Lathe.
    bool anyTrack = false;
    for (auto& o : edit.tracks)
    {
        if (! canFeed (*o, t))
            continue;
        if (! anyTrack)
            box.addSectionHeading ("From a track");
        anyTrack = true;
        box.addItem ("From " + o->name, kFromTrackBase + o->id);
    }

    if (numInputs > 0)
    {
        box.addSectionHeading ("Mono");
        for (int c = 0; c < numInputs; ++c)
            box.addItem ("In " + String (c + 1), 100 + c);

        if (numInputs > 1)
        {
            box.addSectionHeading ("Stereo");
            for (int c = 0; c + 1 < numInputs; c += 2)
                box.addItem ("In " + String (c + 1) + "/" + String (c + 2), 1000 + c);
        }
    }

    int selected = 1;
    if (t.input.isTrack())
    {
        selected = kFromTrackBase + t.input.track;
        if (box.indexOfItemId (selected) < 0)
            box.addItem ("From a deleted track", selected);
    }
    else if (t.input.channel >= 0)
    {
        selected = (t.input.stereo ? 1000 : 100) + t.input.channel;
        if (box.indexOfItemId (selected) < 0)
            box.addItem (describeInput (t) + " (not available)", selected);
    }
    box.setSelectedId (selected, dontSendNotification);
}

void applyAudioInput (ComboBox& box, Track& t)
{
    const int id = box.getSelectedId();
    if (id >= kFromTrackBase) { t.input.track = id - kFromTrackBase; return; }   // keeps the interface input for later
    t.input.track = -1;
    if (id == 1)          { t.input.channel = -1; t.input.stereo = false; }
    else if (id >= 1000)  { t.input.channel = id - 1000; t.input.stereo = true; }
    else if (id >= 100)   { t.input.channel = id - 100; t.input.stereo = false; }
}

void fillOutputs (ComboBox& box, const Edit& edit, const Track& t, int numOutputs)
{
    box.clear (dontSendNotification);

    if (! t.isMaster())
    {
        box.addItem ("Master", 1);

        if (! t.isBus() && ! edit.buses.empty())
        {
            box.addSectionHeading ("Returns");
            for (size_t i = 0; i < edit.buses.size(); ++i)
                box.addItem (edit.buses[i]->name, 2000 + (int) i);
        }
    }

    if (numOutputs > 0)
    {
        box.addSectionHeading ("Interface outputs");
        for (int c = 0; c + 1 < numOutputs; c += 2)
            box.addItem ("Out " + String (c + 1) + "/" + String (c + 2), 3000 + c);
        for (int c = 0; c < numOutputs; ++c)
            box.addItem ("Out " + String (c + 1) + " (mono)", 4000 + c);
    }

    int selected = 1;
    switch (t.output.kind)
    {
        case OutputRoute::Kind::master:
            selected = 1;
            break;
        case OutputRoute::Kind::bus:
            for (size_t i = 0; i < edit.buses.size(); ++i)
                if (edit.buses[i]->id == t.output.busId)
                    selected = 2000 + (int) i;
            break;
        case OutputRoute::Kind::hardware:
            selected = (t.output.stereo ? 3000 : 4000) + t.output.channel;
            if (box.indexOfItemId (selected) < 0)
                box.addItem ((t.output.stereo ? "Out " + String (t.output.channel + 1) + "/" + String (t.output.channel + 2)
                                              : "Out " + String (t.output.channel + 1)) + " (not available)", selected);
            break;
    }
    box.setSelectedId (selected, dontSendNotification);
}

void applyOutput (ComboBox& box, Track& t, const Edit& edit)
{
    const int id = box.getSelectedId();
    if (id == 1)
    {
        t.output = {};
    }
    else if (id >= 4000)
    {
        t.output = { OutputRoute::Kind::hardware, -1, id - 4000, false };
    }
    else if (id >= 3000)
    {
        t.output = { OutputRoute::Kind::hardware, -1, id - 3000, true };
    }
    else if (id >= 2000)
    {
        const auto index = (size_t) (id - 2000);
        if (index < edit.buses.size())
            t.output = { OutputRoute::Kind::bus, edit.buses[index]->id, 0, true };
    }
}

String midiInputKey (const Edit& edit, const Track& t, const StringArray& names)
{
    String key = names.joinIntoString ("|") + ":" + t.midiInput + ":" + String (t.input.track) + "|";
    for (auto& o : edit.tracks)
        if (canFeed (*o, t))
            key << o->id << "=" << o->name << ",";
    return key;
}

void fillMidiInputs (ComboBox& box, const Edit& edit, const Track& t, const StringArray& names)
{
    box.clear (dontSendNotification);
    box.addItem ("All MIDI inputs", 1);
    box.addItem ("No MIDI input", 2);

    // Another MIDI track's notes: what it plays, or what its plug-ins (an arpeggiator,
    // a note generator) generate.
    bool anyTrack = false;
    for (auto& o : edit.tracks)
    {
        if (! canFeed (*o, t))
            continue;
        if (! anyTrack)
            box.addSectionHeading ("From a track");
        anyTrack = true;
        box.addItem ("From " + o->name, kFromTrackBase + o->id);
    }

    if (! names.isEmpty())
        box.addSectionHeading ("Devices");
    for (int i = 0; i < names.size(); ++i)
        box.addItem (names[i], 10 + i);

    int selected = t.midiInput == "All" ? 1 : t.midiInput == "None" ? 2 : 10 + names.indexOf (t.midiInput);
    if (t.input.isTrack())
    {
        selected = kFromTrackBase + t.input.track;
        if (box.indexOfItemId (selected) < 0)
            box.addItem ("From a deleted track", selected);
    }
    else if (selected < 1)
    {
        box.addItem (t.midiInput + " (not connected)", 9);
        selected = 9;
    }
    box.setSelectedId (selected, dontSendNotification);
}

void applyMidiInput (ComboBox& box, Track& t, const StringArray& names)
{
    const int id = box.getSelectedId();
    if (id >= kFromTrackBase) { t.input.track = id - kFromTrackBase; return; }   // keeps the device choice for later
    t.input.track = -1;
    if (id == 1)       t.midiInput = "All";
    else if (id == 2)  t.midiInput = "None";
    else if (id >= 10) t.midiInput = names[id - 10];
}

void fillMidiOutputs (ComboBox& box, const Track& t, const StringArray& names)
{
    box.clear (dontSendNotification);
    box.addItem ("No MIDI out", 1);
    if (! names.isEmpty())
        box.addSeparator();
    for (int i = 0; i < names.size(); ++i)
        box.addItem (names[i], 10 + i);

    int selected = t.midiOutput.isEmpty() ? 1 : 10 + names.indexOf (t.midiOutput);
    if (selected < 1)
    {
        box.addItem (t.midiOutput + " (not connected)", 9);
        selected = 9;
    }
    box.setSelectedId (selected, dontSendNotification);
}

void applyMidiOutput (ComboBox& box, Track& t, const StringArray& names)
{
    const int id = box.getSelectedId();
    if (id == 1)        t.midiOutput.clear();
    else if (id >= 10)  t.midiOutput = names[id - 10];
}

MidiInputChannelButton::MidiInputChannelButton()
{
    setButtonText ("All");
    setWantsKeyboardFocus (false);
    setColour (TextButton::textColourOffId, theme::text);
}

void MidiInputChannelButton::show (const Track& t)
{
    channel = jlimit (0, 16, t.midiInputChannel);
    const auto text = channel == 0 ? String ("All") : "Ch " + String (channel);
    if (getButtonText() != text)
        setButtonText (text);
    const bool fromDevice = ! t.input.isTrack() && t.midiInput != "None";
    setAlpha (fromDevice ? 1.0f : 0.45f);
    setTooltip (String ("MIDI input channel: ") + (channel == 0 ? "all channels" : "only channel " + String (channel))
                + (fromDevice ? String() : " (for a MIDI device input)"));
}

void MidiInputChannelButton::clicked()
{
    PopupMenu m;
    m.addItem (1, "All channels", true, channel == 0);
    m.addSeparator();
    for (int ch = 1; ch <= 16; ++ch)
        m.addItem (ch + 1, "Channel " + String (ch), true, channel == ch);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (this),
                     [safe = Component::SafePointer<MidiInputChannelButton> (this)] (int r)
                     {
                         if (r > 0 && safe != nullptr && safe->onPick)
                             safe->onPick (r - 1);
                     });
}

//==============================================================================
namespace
{
class PluginWindow : public DocumentWindow
{
public:
    PluginWindow (std::shared_ptr<PluginSlot> s, const String& trackName)
        : DocumentWindow (trackName + "  /  " + s->getName(), theme::panel, DocumentWindow::closeButton | DocumentWindow::minimiseButton),
          slot (s)
    {
        setUsingNativeTitleBar (true);

        AudioProcessorEditor* editor = s->instance->hasEditor() ? s->instance->createEditorIfNeeded() : nullptr;
        if (editor == nullptr)
            editor = new GenericAudioProcessorEditor (*s->instance);

        setContentOwned (editor, true);
        setResizable (editor->isResizable(), false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }

    // Space starts and stops playback here too, and the file shortcuts save, open and so on (on
    // the Mac and Windows they never get this far: Lathe catches them first, see GlobalKeys.h).
    bool keyPressed (const KeyPress& k) override
    {
        if (k == KeyPress (KeyPress::spaceKey) && globalkeys::handleSpace())
            return true;
        if (globalkeys::handleCommand (k))   // Cmd/Ctrl+S and the other file shortcuts (Linux; see GlobalKeys.h)
            return true;
        return DocumentWindow::keyPressed (k);
    }

    void closeButtonPressed() override
    {
        std::weak_ptr<PluginSlot> weak = slot;
        MessageManager::callAsync ([weak]
        {
            if (auto s = weak.lock())
                s->window.reset();
        });
    }

    /** One of Lathe's own devices, not another maker's plug-in. */
    bool isLatheDevice() const
    {
        auto s = slot.lock();
        return s != nullptr && devices::isBuiltIn (s->description);
    }

private:
    std::weak_ptr<PluginSlot> slot;
};
} // namespace

bool latheDeviceWindowInFront()
{
    for (int i = TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
        if (auto* w = dynamic_cast<PluginWindow*> (TopLevelWindow::getTopLevelWindow (i)))
            if (auto* peer = w->getPeer(); peer != nullptr && peer->isFocused())
                return w->isLatheDevice();
    return false;
}

void openPluginEditor (AppContext& ctx, const std::shared_ptr<PluginSlot>& slot, const String& trackName)
{
    if (slot == nullptr)
        return;

    if (slot->instance == nullptr)
    {
        ctx.showStatus (slot->getName() + " isn't installed on this computer. Its settings are kept in the project.");
        return;
    }

    if (slot->window != nullptr)
    {
        slot->window->toFront (true);
        return;
    }

    slot->window = std::make_unique<PluginWindow> (slot, trackName);
}

void removePlugin (AppContext& ctx, Track& t, const std::shared_ptr<PluginSlot>& slot)
{
    slot->window.reset();
    removePluginSlot (t, slot);
    ctx.edit.removePluginLanes (t, *slot);   // its automation goes with it (undo brings both back)
    ctx.edit.changed();
}

void movePlugin (AppContext& ctx, Track& t, const std::shared_ptr<PluginSlot>& slot, int delta)
{
    // One step along the chain as the device panel shows it, the EQ counted as a card.
    const int from = chainIndexOf (t, slot);
    if (from >= 0 && moveInChain (t, from, from + delta))
        ctx.edit.changed();
}

void showAddPluginMenu (AppContext& ctx, Component& anchor, std::shared_ptr<Track> track, int insertIndex)
{
    bool hasInstrument = false;
    for (auto& p : track->plugins)
        hasInstrument = hasInstrument || p->isInstrument();

    auto results = std::make_shared<std::vector<PluginDescription>>();
    auto menu = ctx.host.buildMenu (track->isMidi() && ! hasInstrument, *results);
    menu.addSeparator();
    menu.addItem (100001, "Browse your plug-ins on GitHub...");
    menu.addItem (100000, ctx.host.isScanning() ? "Scanning..." : "Scan for new plug-ins", ! ctx.host.isScanning());

    Component::SafePointer<Component> safeAnchor (&anchor);
    auto* context = &ctx;

    menu.showMenuAsync (PopupMenu::Options().withTargetComponent (&anchor),
                        [safeAnchor, context, track, insertIndex, results] (int result)
    {
        if (safeAnchor == nullptr || result == 0)
            return;

        if (result == 100000)
        {
            context->host.startScan (false);
            return;
        }

        if (result == 100001)
        {
            context->selectTrack (track->id);
            if (context->openPluginBrowser)
                context->openPluginBrowser();
            return;
        }

        if (result < 1 || (size_t) result > results->size())
            return;

        insertPlugin (*context, track, (*results)[(size_t) result - 1], insertIndex);
    });
}

std::shared_ptr<PluginSlot> insertPlugin (AppContext& ctx, std::shared_ptr<Track> track, const PluginDescription& desc, int insertIndex)
{
    if (track == nullptr)
        return {};

    ctx.showStatus ("Loading " + desc.name + "...");
    String error;
    auto slot = ctx.engine.makeSlot (desc, {}, error);
    if (slot->instance == nullptr)
    {
        ctx.showStatus ("Couldn't load " + desc.name + ": " + error);
        return {};
    }

    if (track->isBus())
        devices::startOnReturn (*slot->instance);
    insertPluginAt (*track, insertIndex, slot);
    ctx.edit.changed();
    ctx.showStatus (desc.name + " added to " + track->name);
    openPluginEditor (ctx, slot, track->name);
    return slot;
}

static bool hasInstrument (const Track& t)
{
    for (auto& p : t.plugins)
        if (p->isInstrument())
            return true;
    return false;
}

String describeAddTarget (AppContext& ctx, bool isInstrument, bool isMidiTool)
{
    auto t = ctx.edit.findTrack (ctx.selection.trackId);
    if (isInstrument || isMidiTool)
    {
        if (t != nullptr && t->isMidi() && (isMidiTool || ! hasInstrument (*t)))
            return "Add to " + t->name;
        return "Add on a new MIDI track";
    }
    return t != nullptr ? "Add to " + t->name : String ("Select a track first");
}

std::shared_ptr<Track> addPluginToSelection (AppContext& ctx, const PluginDescription& desc, bool isMidiTool)
{
    auto t = ctx.edit.findTrack (ctx.selection.trackId);
    isMidiTool = isMidiTool || devices::isNoteGenerator (desc);
    const bool needsMidi = desc.isInstrument || isMidiTool;

    if (needsMidi)
    {
        if (t == nullptr || ! t->isMidi() || (! isMidiTool && hasInstrument (*t)))
        {
            t = ctx.edit.addTrack (TrackKind::midi, desc.name);
            ctx.selectTrack (t->id);
        }
        // MIDI tools (sequencers, chord generators) go before the instrument they drive.
        insertPlugin (ctx, t, desc, isMidiTool ? 0 : -1);
        return t;
    }

    if (t == nullptr)
    {
        ctx.showStatus ("Select a track (or the master) to add " + desc.name + " to.");
        return {};
    }

    insertPlugin (ctx, t, desc, -1);
    return t;
}

void setRunSeparately (AppContext& ctx, Track& t, const std::shared_ptr<PluginSlot>& slot, bool separate)
{
    auto it = std::find (t.plugins.begin(), t.plugins.end(), slot);
    if (it == t.plugins.end())
        return;
    String error;
    slot->window.reset();
    if (! separate)
    {
        // Their choice now, even for one Lathe moved out after it crashed on loading.
        ctx.engine.runSeparately.erase (slot->description.createIdentifierString());
        StringArray ids;
        for (auto& i : ctx.engine.runSeparately)
            ids.add (i);
        ctx.settings.setValue ("runSeparately", ids.joinIntoString ("\n"));
    }
    auto fresh = ctx.engine.remakeSlot (*slot, separate, error);
    if (fresh->instance == nullptr && slot->instance != nullptr)
    {
        ctx.showStatus (error.isNotEmpty() ? error : slot->getName() + " couldn't be switched.");
        return;
    }
    ctx.edit.commitUndoStep();
    *it = fresh;
    ctx.edit.changed();
    ctx.edit.labelNextStep ((separate ? "Run " : "Stop running ") + slot->getName() + " separately on \"" + t.name + "\"", false);
    ctx.edit.commitUndoStep();
    ctx.showStatus (separate ? slot->getName() + " now runs separately: if it crashes, Lathe carries on."
                             : slot->getName() + " runs inside Lathe again.");
}

void showPluginSlotMenu (AppContext& ctx, Component& anchor, std::shared_ptr<Track> track, std::shared_ptr<PluginSlot> slot)
{
    PopupMenu m;
    m.addItem (1, "Open", slot->instance != nullptr);
    m.addItem (2, "Bypass", slot->instance != nullptr, slot->bypassed.load());
    m.addSeparator();
    m.addItem (3, "Move earlier");
    m.addItem (4, "Move later");
    m.addSeparator();
    m.addItem (5, "Remove");
    if (! devices::isBuiltIn (slot->description))
    {
        m.addSeparator();
        m.addItem (6, "Run Separately", true, slot->separate);
        auto* remote = dynamic_cast<RemotePluginInstance*> (slot->instance.get());
        if (remote != nullptr && remote->hasStopped())
            m.addItem (7, "Restart");
    }

    Component::SafePointer<Component> safeAnchor (&anchor);
    auto* context = &ctx;
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&anchor), [=] (int r)
    {
        if (safeAnchor == nullptr)
            return;

        switch (r)
        {
            case 1: openPluginEditor (*context, slot, track->name); break;
            case 2: slot->bypassed = ! slot->bypassed.load(); context->edit.changed(); break;
            case 3: movePlugin (*context, *track, slot, -1); break;
            case 4: movePlugin (*context, *track, slot, 1); break;
            case 5: removePlugin (*context, *track, slot); break;
            case 6: setRunSeparately (*context, *track, slot, ! slot->separate); break;
            case 7:
                if (auto* remote = dynamic_cast<RemotePluginInstance*> (slot->instance.get()))
                {
                    String error;
                    context->showStatus (remote->restart (error) ? slot->getName() + " is running again."
                                                                 : slot->getName() + " didn't restart: " + error);
                }
                break;
            default: break;
        }
    });
}

//==============================================================================
void askForText (const String& title, const String& prompt, const String& initial, std::function<void (const String&)> onOk, bool mayBeEmpty)
{
    auto* w = new AlertWindow (title, prompt, MessageBoxIconType::NoIcon);
    w->addTextEditor ("text", initial);
    w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
    w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));

    // Something has to be typed: OK says so by being greyed out, rather than closing and doing nothing.
    if (auto* editor = w->getTextEditor ("text"); editor != nullptr && ! mayBeEmpty)
    {
        auto update = [w, editor] { if (auto* ok = w->getButton ("OK")) ok->setEnabled (editor->getText().trim().isNotEmpty()); };
        editor->onTextChange = update;
        update();
    }

    w->enterModalState (true, ModalCallbackFunction::create ([w, onOk, mayBeEmpty] (int result)
    {
        const auto text = w->getTextEditorContents ("text").trim();
        if (result == 1 && (mayBeEmpty || text.isNotEmpty()))
            onOk (text);
    }), true);

    // Ready to type straight away, with the old text selected so typing replaces it.
    auto focusEditor = [safe = Component::SafePointer<AlertWindow> (w)]
    {
        if (safe != nullptr)
            if (auto* editor = safe->getTextEditor ("text"))
            {
                editor->grabKeyboardFocus();
                editor->selectAll();
            }
    };
    focusEditor();
    MessageManager::callAsync (focusEditor);   // again once the window is actually on screen
}

void toggleSolo (AppContext& ctx, Track* track, TrackGroup* group)
{
    auto& edit = ctx.edit;
    const bool newState = track != nullptr ? ! track->solo.load() : (group != nullptr && ! group->solo.load());

    if (! ModifierKeys::currentModifiers.isCommandDown())
    {
        // Exclusive: clear everything at the same level (tracks + groups, or returns).
        if (track != nullptr && track->isBus())
        {
            for (auto& b : edit.buses) b->solo = false;
        }
        else
        {
            for (auto& t : edit.tracks) t->solo = false;
            for (auto& g : edit.groups) g->solo = false;
        }
    }

    if (track != nullptr) track->solo = newState;
    if (group != nullptr) group->solo = newState;
    edit.touched();
}

void groupSelectedTracks (AppContext& ctx, int fallbackTrackId)
{
    std::vector<int> ids (ctx.selection.trackIds.begin(), ctx.selection.trackIds.end());
    if (ids.size() < 2)
        ids = { fallbackTrackId >= 0 ? fallbackTrackId : ctx.selection.trackId };

    if (auto g = ctx.edit.createGroup (ids))
        ctx.showStatus ("Grouped " + String ((int) ctx.edit.groupMembers (g->id).size()) + " tracks as \"" + g->name
                        + "\". The group's arm, solo and mute act on all of them.");
    else
        ctx.showStatus ("Select audio or MIDI tracks to group (Cmd/Ctrl- or Shift-click the track names).");
}

void renameGroup (AppContext& ctx, std::shared_ptr<TrackGroup> group)
{
    auto* context = &ctx;
    askForText ("Rename group", {}, group->name, [context, group] (const String& name)
    {
        context->edit.renameGroup (group->id, name);
    });
}

void showGroupBus (AppContext& ctx, std::shared_ptr<TrackGroup> group)
{
    auto bus = ctx.edit.makeGroupBus (group->id);
    if (bus == nullptr)
        return;
    ctx.selectTrack (bus->id);
    if (ctx.showDevices)
        ctx.showDevices();
    ctx.showStatus ("\"" + bus->name + "\": every track in " + group->name
                    + " plays through it. Add plug-ins here to process the whole group.");
}

namespace
{
/** Colour > Other...: a full colour picker beside the header, applied as it's dragged. */
class ColourPicker : public Component, private ChangeListener
{
public:
    ColourPicker (Colour start, std::function<void (Colour)> f) : onPick (std::move (f))
    {
        selector.setCurrentColour (start, dontSendNotification);
        selector.setColour (ColourSelector::backgroundColourId, theme::panel);
        selector.addChangeListener (this);
        addAndMakeVisible (selector);
        setSize (280, 300);
    }
    ~ColourPicker() override  { selector.removeChangeListener (this); }
    void resized() override   { selector.setBounds (getLocalBounds()); }

    static void show (Component& anchor, Colour start, std::function<void (Colour)> f)   { show (anchor.getScreenBounds(), start, std::move (f)); }
    static void show (Rectangle<int> screenArea, Colour start, std::function<void (Colour)> f)
    {
        CallOutBox::launchAsynchronously (std::make_unique<ColourPicker> (start, std::move (f)),
                                          screenArea, nullptr);
    }

private:
    void changeListenerCallback (ChangeBroadcaster*) override  { onPick (selector.getCurrentColour().withAlpha (1.0f)); }

    ColourSelector selector { ColourSelector::showColourAtTop | ColourSelector::editableColour | ColourSelector::showColourspace };
    std::function<void (Colour)> onPick;
};

constexpr int kOtherColour = 99;

/** Bounce Group to Audio Track: the render off the message thread, with a progress bar and
    Cancel, then the new track, as one undo step. */
class BounceThread : public ThreadWithProgressWindow
{
public:
    using Done = std::function<void (bounce::Bounced)>;

    BounceThread (Engine& e, bounce::Plan p, File f, Done d)
        : ThreadWithProgressWindow ("Bouncing \"" + p.groupName + "\"...", true, true, 10000, "Cancel"),
          engine (e), plan (std::move (p)), folder (std::move (f)), done (std::move (d)) {}

    void run() override
    {
        result = bounce::render (engine, plan, folder, 5.0, [this] (double p)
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
    bounce::Plan plan;
    File folder;
    Done done;
    bounce::Bounced result;
};

void bounceGroup (AppContext& ctx, int groupId)
{
    auto plan = bounce::plan (ctx.edit, groupId);
    if (plan.problem.isNotEmpty())
    {
        // A box, not just the status bar: you asked for a track, and none is coming.
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::NoIcon, "Can't bounce \"" + plan.groupName + "\"", plan.problem);
        return;
    }
    if (ctx.engine.isPlaying())
        ctx.engine.stop();
    ctx.edit.ensureWorkDir();

    auto* context = &ctx;
    auto* thread = new BounceThread (ctx.engine, plan, ctx.edit.getAudioDir(), [context, plan] (bounce::Bounced r)
    {
        if (r.error.isNotEmpty())
        {
            if (r.cancelled)
                context->showStatus (r.error);
            else
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::NoIcon, "Couldn't bounce \"" + plan.groupName + "\"", r.error);
            return;
        }
        auto& edit = context->edit;
        if (edit.findGroup (plan.groupId) == nullptr)
        {
            r.file.deleteFile();
            context->showStatus ("The group was removed while Lathe was bouncing it, so nothing was added.");
            return;
        }
        edit.beginClipEdit();
        auto track = bounce::place (edit, plan, r);
        edit.labelNextStep ("Bounced " + plan.groupName + " to an audio track", false);
        edit.changed();
        context->selection.trackId = track->id;
        context->selection.trackIds = { track->id };
        context->selection.picked = AppContext::Selection::Picked::track;
        if (context->selectionChanged)
            context->selectionChanged();
        context->showStatus ("Bounced \"" + plan.groupName + "\" onto \"" + track->name + "\" and muted the group (unmute it to go back)."
                             + (plan.viaReturns ? " The returns it plays through are in it too, with only the group in them."
                                                : String()));
    });
    thread->launchThread();
}
} // namespace

void showGroupMenu (AppContext& ctx, Component& anchor, std::shared_ptr<TrackGroup> group)
{
    static const char* colourNames[] = { "Clay", "Ochre", "Moss", "Jade", "Steel", "Iris", "Rose", "Stone" };
    PopupMenu colours;
    auto& palette = getTrackPalette();
    for (int i = 0; i < palette.size(); ++i)
        colours.addColouredItem (100 + i, colourNames[i % 8], palette[i], true, group->colour == palette[i]);
    colours.addSeparator();
    colours.addItem (kOtherColour, "Other...", true, ! palette.contains (group->colour));

    PopupMenu m;
    m.addItem (1, "Rename group...");
    m.addSubMenu ("Colour", colours);
    m.addSeparator();
    m.addItem (2, ctx.edit.isGroupArmed (group->id) ? "Disarm all" : "Arm all");
    m.addItem (3, group->collapsed ? "Expand" : "Collapse");
    m.addSeparator();
    const auto bus = ctx.edit.findGroupBus (group->id);
    if (bus == nullptr)
    {
        m.addItem (5, "Add Plug-ins to the Whole Group (make a group bus)");
    }
    else
    {
        m.addItem (6, "Show \"" + bus->name + "\" (plug-ins, EQ, fader)");
        m.addItem (7, "Remove Group Bus (tracks go straight to the master)");
    }
    m.addSeparator();
    m.addItem (8, "Export This Group...");
    m.addItem (9, "Bounce Group to Audio Track");
    m.addItem (4, "Ungroup (keep the tracks)");

    Component::SafePointer<Component> safeAnchor (&anchor);
    auto* context = &ctx;
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&anchor), [=] (int r)
    {
        if (safeAnchor == nullptr || r == 0)
            return;
        auto& edit = context->edit;
        if (r == kOtherColour)
            ColourPicker::show (*safeAnchor, group->colour, [context, group] (Colour c) { group->colour = c; context->edit.touched(); });
        else if (r == 1)   renameGroup (*context, group);
        else if (r == 2)   edit.toggleGroupArm (group->id);
        else if (r == 3)   { group->collapsed = ! group->collapsed; edit.changed(); }
        else if (r == 4)   edit.ungroup (group->id);
        else if (r == 5 || r == 6)  showGroupBus (*context, group);
        else if (r == 7)   edit.removeGroupBus (group->id);
        else if (r == 8)
        {
            std::set<int> ids;
            for (auto& t : edit.tracks)
                if (t->groupId == group->id)
                    ids.insert (t->id);
            if (group->busId >= 0)
                ids.insert (group->busId);
            showExportDialog (*context, ids);
        }
        else if (r == 9)   bounceGroup (*context, group->id);
        else if (r >= 100) { group->colour = getTrackPalette()[r - 100]; edit.touched(); }
    });
}

void renameTrack (AppContext& ctx, std::shared_ptr<Track> track)
{
    auto* context = &ctx;
    askForText ("Rename track", {}, track->name, [context, track] (const String& name)
    {
        track->name = name;
        context->edit.changed();
    });
}

void renameClip (AppContext& ctx, int trackId, int clipId)
{
    auto* context = &ctx;
    auto track = ctx.edit.findTrack (trackId);
    auto* clip = track != nullptr ? track->findAnyClip (clipId) : nullptr;
    if (clip == nullptr)
        return;
    askForText ("Rename clip", {}, clip->name, [context, trackId, clipId] (const String& name)
    {
        if (auto t = context->edit.findTrack (trackId))
            if (auto* c = t->findAnyClip (clipId))
            {
                c->name = name;
                context->edit.changed();
            }
    });
}

std::shared_ptr<Track> duplicateTrack (AppContext& ctx, int trackId)
{
    auto* context = &ctx;
    StringArray missing;
    ctx.edit.commitUndoStep();
    auto copy = ctx.edit.duplicateTrack (trackId, [context, &missing] (const PluginDescription& desc, const MemoryBlock& state, bool separate)
    {
        String error;
        auto slot = context->engine.makeSlot (desc, state, error, separate);
        if (slot->instance == nullptr)
            missing.addIfNotAlreadyThere (desc.name);
        return slot;
    });
    if (copy == nullptr)
        return {};

    ctx.selection.trackId = copy->id;
    ctx.selection.trackIds = { copy->id };
    ctx.selection.picked = AppContext::Selection::Picked::track;
    if (ctx.selectionChanged)
        ctx.selectionChanged();
    ctx.showStatus ("Duplicated the track as " + copy->name + "."
                    + (missing.isEmpty() ? String() : " Not installed here, so kept with their settings: " + missing.joinIntoString (", ") + "."));
    return copy;
}

std::pair<int, int> AppContext::pickedMidiClip (bool launch) const
{
    if (launch)
    {
        if (selection.slots.size() == 1)
            if (auto t = edit.findTrack (selection.slot.trackId))
                if (auto* c = edit.slotClip (*t, selection.slot.row); c != nullptr && c->kind == ClipKind::midi)
                    return { t->id, c->id };
    }
    else if (selection.clips.size() == 1)
    {
        const auto [trackId, clipId] = *selection.clips.begin();
        if (auto t = edit.findTrack (trackId))
            if (auto* c = t->findClip (clipId); c != nullptr && c->kind == ClipKind::midi)
                return { trackId, clipId };
    }
    return { -1, -1 };
}

void deleteTrack (AppContext& ctx, std::shared_ptr<Track> track)
{
    if (track == nullptr || track->isMaster())
        return;
    const auto name = track->name;
    // Its take would have nowhere to go; Undo waits for the recording to stop too.
    if (ctx.engine.isRecordingOn (track->id))
    {
        ctx.showStatus (name + " is recording. Stop first, then delete it.");
        return;
    }
    ctx.edit.removeTrack (track->id);
    ctx.showStatus ("Deleted " + name + ". Undo (Cmd/Ctrl+Z) brings it back.");
}

bool keysGoNowhere (const Component& content)
{
    auto* window = content.getTopLevelComponent();
    auto* peer = window->getPeer();
    if (peer == nullptr || ! peer->isFocused() || Component::getNumCurrentlyModalComponents() > 0)
        return false;
    auto* has = Component::getCurrentlyFocusedComponent();
    return has == nullptr || has == window;
}

void showTrackMenu (AppContext& ctx, Component& anchor, std::shared_ptr<Track> track, Rectangle<int> part)
{
    const auto at = part.isEmpty() ? anchor.getScreenBounds() : anchor.localAreaToGlobal (part);
    if (track->isMaster())
        return;

    static const char* colourNames[] = { "Clay", "Ochre", "Moss", "Jade", "Steel", "Iris", "Rose", "Stone" };
    PopupMenu colours;
    auto& palette = getTrackPalette();
    for (int i = 0; i < palette.size(); ++i)
        colours.addColouredItem (100 + i, colourNames[i % 8], palette[i], true, track->colour == palette[i]);
    colours.addSeparator();
    colours.addItem (kOtherColour, "Other...", true, ! palette.contains (track->colour));

    PopupMenu groupMenu;
    if (track->holdsClips())
    {
        const auto selectedCount = (int) ctx.selection.trackIds.size();
        if (selectedCount > 1 && ctx.selection.trackIds.count (track->id))
            groupMenu.addItem (200, "Group the " + String (selectedCount) + " selected tracks");
        else
            groupMenu.addItem (200, "New group with this track");

        for (size_t i = 0; i < ctx.edit.groups.size(); ++i)
            if (ctx.edit.groups[i]->id != track->groupId)
                groupMenu.addItem (300 + (int) i, "Move to \"" + ctx.edit.groups[i]->name + "\"");

        if (track->groupId >= 0)
        {
            groupMenu.addSeparator();
            groupMenu.addItem (201, "Remove from group");
        }
    }

    PopupMenu m;
    m.addItem (1, "Rename...");
    if (track->holdsClips())
        m.addItem (8, "Duplicate Track");
    m.addSubMenu ("Colour", colours);
    if (track->holdsClips())
        m.addSubMenu ("Group", groupMenu);
    if (track->holdsClips())
    {
        if (track->keys.empty())
        {
            const double bar = ctx.edit.beatsPerBar();
            const double from = std::floor (ctx.edit.insertMarker / bar + 1.0e-6) * bar;
            m.addItem (6, "Own Key from Bar " + String ((int) (from / bar) + 1));
        }
        else
            m.addItem (7, "Follow the Song's Key");
    }
    m.addSeparator();
    m.addItem (2, "Move up");
    m.addItem (3, "Move down");
    m.addSeparator();

    // Export this track, or every selected track if it's one of them.
    std::set<int> toExport { track->id };
    if (ctx.selection.trackIds.count (track->id) > 0 && ctx.selection.trackIds.size() > 1)
        toExport = ctx.selection.trackIds;
    m.addItem (5, toExport.size() > 1 ? "Export " + String ((int) toExport.size()) + " Selected Tracks..."
                                      : String ("Export This Track..."));
    m.addSeparator();
    m.addItem (4, "Delete track");

    Component::SafePointer<Component> safeAnchor (&anchor);
    auto* context = &ctx;
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&anchor).withTargetScreenArea (at), [=] (int r)
    {
        if (safeAnchor == nullptr || r == 0)
            return;

        auto& edit = context->edit;
        auto indexOf = [&]
        {
            auto& list = track->isBus() ? edit.buses : edit.tracks;
            for (size_t i = 0; i < list.size(); ++i)
                if (list[i] == track)
                    return (int) i;
            return -1;
        };

        if (r == kOtherColour)
        {
            ColourPicker::show (at, track->colour, [context, track] (Colour c) { track->colour = c; context->edit.touched(); });
        }
        else if (r == 1)
        {
            renameTrack (*context, track);
        }
        else if (r == 5)
        {
            showExportDialog (*context, toExport);
        }
        else if (r == 8)
        {
            duplicateTrack (*context, track->id);
        }
        else if (r == 6)
        {
            // Starts as the song's key there (or A minor), on a strip at the bottom of the track.
            const double bar = edit.beatsPerBar();
            const double from = std::floor (edit.insertMarker / bar + 1.0e-6) * bar;
            KeyChange k { from, 9, Scale::minor };
            if (auto* song = edit.keyAt (from))
                k = { from, song->root, song->scale };
            edit.commitUndoStep();
            edit.setKey (k, track.get());
        }
        else if (r == 7)
        {
            edit.commitUndoStep();
            edit.replaceKeys ({}, 0.0, -1.0, track.get());
        }
        else if (r == 200)
        {
            groupSelectedTracks (*context, track->id);
        }
        else if (r == 201)
        {
            edit.setTrackGroup (track->id, -1);
        }
        else if (r >= 300)
        {
            if ((size_t) (r - 300) < edit.groups.size())
                edit.setTrackGroup (track->id, edit.groups[(size_t) (r - 300)]->id);
        }
        else if (r >= 100)
        {
            track->colour = getTrackPalette()[r - 100];
            edit.touched();
        }
        else if (r == 2 || r == 3)
        {
            edit.moveTrack (track->id, indexOf() + (r == 2 ? -1 : 1));
        }
        else if (r == 4)
        {
            deleteTrack (*context, track);
        }
    });
}

//==============================================================================
void addRingsMenu (PopupMenu& m, AppContext& ctx, int firstId)
{
    PopupMenu rings;
    int n = 0;
    for (auto& t : ctx.edit.rings())
        rings.addItem (firstId + t->id, String (++n) + "  " + t->name);
    if (n > 0)
        m.addSubMenu ("Put on a Ring", rings);
}

bool putOnRing (AppContext& ctx, int ringTrackId, const Clip& clip, bool fromArrangement)
{
    const auto copy = clip;
    const auto why = ctx.engine.putOnRing (ctx.edit.findTrack (ringTrackId), copy, fromArrangement);
    if (why.isNotEmpty() && ctx.showStatus)
        ctx.showStatus (why);
    return why.isEmpty();
}
} // namespace lathe
