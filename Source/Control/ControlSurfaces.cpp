#include "ControlSurfaces.h"

namespace lathe::control
{
namespace
{
    /** Opens a MIDI output by name for a surface's lights. */
    struct MidiPortOutput : SurfaceOutput
    {
        explicit MidiPortOutput (std::unique_ptr<MidiOutput> o) : out (std::move (o)) {}
        void send (const MidiMessage& m) override   { out->sendMessageNow (m); }
        std::unique_ptr<MidiOutput> out;
    };

    // The APC mk2 RGB pads: the MIDI channel (0-based in the protocol) sets brightness, pulse or blink.
    constexpr int kBright25 = 1, kBright100 = 6, kPulseQuarter = 9, kPulseEighth = 8, kBlinkEighth = 13;
    constexpr int kApcRed = 5, kApcWhite = 3;
    // The Launchpad Pro MK3 (DAW mode): channel 1 static, 2 flashing, 3 pulsing; the same 128 colours.
    constexpr int kLpStatic = 1, kLpFlash = 2, kLpPulse = 3, kLpDarkRed = 6, kLpGreen = 21;

    /** A control was moved by hand: if its lane plays, the lane is overridden from here, and the
        control carries on from what the lane played (no jump). As the mixer's controls do. */
    void takeOver (Edit& edit, Track& t, const AutoTarget& target)
    {
        if (! edit.isAutomated (t, target))
            return;
        if (target.kind == AutoKind::volume)    t.volumeDb = t.playedVolumeDb.load();
        else if (target.kind == AutoKind::pan)  t.pan = t.playedPan.load();
        else if (target.kind == AutoKind::mute) t.mute = t.playedMute.load();
        else if (target.kind == AutoKind::send)
            if (auto s = edit.sendFor (t, target))
                s->levelDb = s->playedDb.load();
        edit.overrideAutomation (t, target);
    }

    /** The selected track, as device knobs target it. */
    ActionSpec selectedTrackSpec()
    {
        ActionSpec a;
        a.action = Action::deviceKnob;
        a.track.kind = TrackTarget::Kind::selected;
        return a;
    }

    String modeWords (const String& group, const String& value)
    {
        static const std::map<String, String> names {
            { "clip_stop", "stop clips" }, { "solo", "solo" }, { "mute", "mute" }, { "arm", "arm tracks" }, { "select", "select tracks" },
            { "volume", "set volume" }, { "pan", "set pan" }, { "send", "set a send" }, { "device", "turn the selected device's knobs" },
        };
        const auto it = names.find (value);
        const auto what = group == "buttons" ? String ("the track buttons ") : group == "faders" ? String ("the faders ")
                        : group == "knobs" ? String ("the knobs ") : "\"" + group + "\" ";
        return what + (it != names.end() ? it->second : value);
    }
}

int apcPaletteIndex (Colour c)
{
    // The pads show colours at full strength, so match the colour's hue at its brightest.
    const float top = (float) jmax (c.getRed(), c.getGreen(), c.getBlue());
    const float scale = top > 0.0f ? 255.0f / top : 1.0f;
    const float r = c.getRed() * scale, g = c.getGreen() * scale, b = c.getBlue() * scale;
    int best = kApcWhite;
    float bestDist = std::numeric_limits<float>::max();
    for (int i = 1; i < 128; ++i)
    {
        const auto p = kApcPalette[i];
        const float dr = (float) ((p >> 16) & 0xff) - r, dg = (float) ((p >> 8) & 0xff) - g, db = (float) (p & 0xff) - b;
        const float d = 2.0f * dr * dr + 4.0f * dg * dg + 3.0f * db * db;
        if (d < bestDist)
        {
            bestDist = d;
            best = i;
        }
    }
    return best;
}

//==============================================================================
ControlSurfaces::ControlSurfaces (Edit& e, Engine& eng, PropertiesFile* s)
    : edit (e), engine (eng), settings (s)
{
    openOutput = [] (const String& name) -> std::unique_ptr<SurfaceOutput>
    {
        for (auto& d : MidiOutput::getAvailableDevices())
            if (d.name == name)
                if (auto o = MidiOutput::openDevice (d.identifier))
                    return std::make_unique<MidiPortOutput> (std::move (o));
        return nullptr;
    };
    engine.setControlListener (this);
}

ControlSurfaces::~ControlSurfaces()
{
    engine.setControlListener (nullptr);
    engine.setClaimedMidiInputs ({});
    stopTimer();
    cancelPendingUpdate();
    for (auto& d : devices)   // the pads go dark when Lathe quits
        stopDevice (*d);
}

int ControlSurfaces::findDevice (const String& idOrName) const
{
    const auto q = idOrName.trim();
    for (size_t i = 0; i < devices.size(); ++i)
        if (devices[i]->map->id.equalsIgnoreCase (q) || devices[i]->map->name.equalsIgnoreCase (q))
            return (int) i;
    return -1;
}

int ControlSurfaces::boxColumns (int device) const   { return jmax (1, devices[(size_t) device]->map->boxColumns()); }
int ControlSurfaces::boxRows (int device) const      { return jmax (1, devices[(size_t) device]->map->boxRows()); }

//==============================================================================
void ControlSurfaces::refresh()
{
    StringArray outs;
    for (auto& d : MidiOutput::getAvailableDevices())
        outs.add (d.name);
    refresh (engine.getMidiInputNames(), outs);
}

void ControlSurfaces::refresh (const StringArray& inputPorts, const StringArray& outputPorts)
{
    lastInputs = inputPorts;
    lastOutputs = outputPorts;
    const auto off = StringArray::fromTokens (settings != nullptr ? settings->getValue ("controlSurfacesOff") : String(), ";", "");

    // The first port that a map's patterns match, trying its patterns in order.
    auto firstMatch = [] (const StringArray& patterns, const StringArray& names) -> String
    {
        for (auto& p : patterns)
            for (auto& n : names)
                if (portMatches (p, n))
                    return n;
        return {};
    };

    std::vector<std::unique_ptr<Device>> next;
    bool anyChange = false;
    for (auto& map : builtinMaps())
    {
        const auto in = firstMatch (map.inputPorts, inputPorts);
        if (in.isEmpty())
            continue;
        const auto out = firstMatch (map.outputPorts, outputPorts);
        std::unique_ptr<Device> d;
        for (auto& old : devices)
            if (old != nullptr && old->map == &map && old->inputPort == in && old->outputPort == out)
                d = std::move (old);
        if (d == nullptr)
        {
            d = std::make_unique<Device>();
            d->map = &map;
            d->inputPort = in;
            d->outputPort = out;
            d->enabled = ! off.contains (map.id);
            d->modes = map.modes;
            if (d->enabled)
                start (*d);
            anyChange = true;
        }
        next.push_back (std::move (d));
    }
    for (auto& old : devices)
        if (old != nullptr)
        {
            stopDevice (*old);   // unplugged: nothing to light, but its port may be back with another name
            anyChange = true;
        }
    devices = std::move (next);

    {
        SpinLock::ScopedLockType sl (portsLock);
        ports.clear();
        for (auto& d : devices)
            ports.add (d->inputPort);
    }
    applyClaims();
    if (devices.empty()) stopTimer();
    else if (! isTimerRunning()) startTimer (30);
    if (anyChange)
        changed();
}

void ControlSurfaces::applyClaims()
{
    engine.setClaimedMidiInputs (claimedInputs());
}

StringArray ControlSurfaces::claimedInputs() const
{
    StringArray out;
    for (auto& d : devices)
        if (d->enabled)
            out.add (d->inputPort);
    return out;
}

void ControlSurfaces::setEnabled (int device, bool on)
{
    if (! isPositiveAndBelow (device, numDevices()))
        return;
    auto& d = *devices[(size_t) device];
    if (settings != nullptr)
    {
        auto off = StringArray::fromTokens (settings->getValue ("controlSurfacesOff"), ";", "");
        off.removeString (d.map->id);
        if (! on)
            off.add (d.map->id);
        off.removeEmptyStrings();
        settings->setValue ("controlSurfacesOff", off.joinIntoString (";"));
    }
    if (d.enabled == on)
        return;
    d.enabled = on;
    if (on) start (d);
    else    stopDevice (d);
    applyClaims();
    changed();
}

void ControlSurfaces::start (Device& d)
{
    d.out = d.outputPort.isNotEmpty() && openOutput ? openOutput (d.outputPort) : nullptr;
    d.sent.clear();
    d.shiftHeld = false;
    for (auto& hello : d.map->hello)   // the APCs' introduction: it answers with its faders' positions
        sendTo (d, MidiMessage::createSysExMessage (static_cast<const uint8*> (hello.getData()) + 1, (int) hello.getSize() - 2));
    clampBox (d);
}

void ControlSurfaces::stopDevice (Device& d)
{
    lightsOff (d.map != nullptr ? (int) (std::find_if (devices.begin(), devices.end(), [&] (auto& p) { return p.get() == &d; }) - devices.begin()) : -1);
    if (d.out != nullptr)
    {
        // lightsOff can't find a device that's already left the list: switch its lights off here.
        for (auto& [key, value] : d.sent)
            if (value != 0)
                d.out->send (key.first == 0x90 ? MidiMessage::noteOn (1, key.second, (uint8) 0) : MidiMessage::controllerEvent (1, key.second, 0));
        d.sent.clear();
        for (auto& bye : d.map->goodbye)
            d.out->send (MidiMessage (bye.getData(), (int) bye.getSize()));
    }
    d.out.reset();
    d.shiftHeld = false;
}

void ControlSurfaces::sendTo (Device& d, const MidiMessage& m)
{
    if (d.out != nullptr)
        d.out->send (m);
}

//==============================================================================
void ControlSurfaces::clampBox (Device& d)
{
    const int cols = jmax (1, d.map->boxColumns()), rows = jmax (1, d.map->boxRows());
    const int scenes = edit.scenes.empty() ? Edit::kDefaultScenes : (int) edit.scenes.size();
    d.trackOffset = jlimit (0, jmax (0, (int) edit.tracks.size() - cols), d.trackOffset);
    d.rowOffset = jlimit (0, jmax (0, scenes - rows), d.rowOffset);
}

bool ControlSurfaces::moveBox (int device, int trackOffset, int rowOffset)
{
    if (! isPositiveAndBelow (device, numDevices()))
        return false;
    auto& d = *devices[(size_t) device];
    const int t = d.trackOffset, r = d.rowOffset;
    d.trackOffset = trackOffset;
    d.rowOffset = rowOffset;
    clampBox (d);
    if (t == d.trackOffset && r == d.rowOffset)
        return false;
    changed();
    return true;
}

String ControlSurfaces::describeBox (int device) const
{
    const auto& d = *devices[(size_t) device];
    const int cols = boxColumns (device), rows = boxRows (device);
    const int lastTrack = jmin ((int) edit.tracks.size(), d.trackOffset + cols);
    String s;
    if (lastTrack <= d.trackOffset)
        s << "no tracks yet";
    else
        s << "tracks " << (d.trackOffset + 1) << "-" << lastTrack << " (" << edit.tracks[(size_t) d.trackOffset]->name
          << (lastTrack - 1 > d.trackOffset ? " to " + edit.tracks[(size_t) lastTrack - 1]->name : String()) << ")";
    s << ", scenes " << (d.rowOffset + 1) << "-" << (d.rowOffset + rows);
    return s;
}

//==============================================================================
void ControlSurfaces::controlMidi (const String& portName, const MidiMessage& m) noexcept
{
    int device = -1;
    {
        SpinLock::ScopedLockType sl (portsLock);
        device = ports.indexOf (portName);
    }
    if (device < 0 || m.getRawDataSize() > (int) sizeof (Incoming::data))
        return;
    {
        SpinLock::ScopedLockType sl (pushLock);
        const auto w = fifo.write (1);
        if (w.blockSize1 + w.blockSize2 == 0)
            return;   // full: a flood of messages; drop the newest
        auto& slot = queue[(size_t) (w.blockSize1 > 0 ? w.startIndex1 : w.startIndex2)];
        slot.device = device;
        slot.size = m.getRawDataSize();
        std::memcpy (slot.data, m.getRawData(), (size_t) slot.size);
    }
    triggerAsyncUpdate();
}

void ControlSurfaces::processPending()
{
    for (;;)
    {
        Incoming in;
        {
            const auto r = fifo.read (1);
            if (r.blockSize1 + r.blockSize2 == 0)
                break;
            in = queue[(size_t) (r.blockSize1 > 0 ? r.startIndex1 : r.startIndex2)];
        }
        if (isPositiveAndBelow (in.device, numDevices()) && in.size > 0)
            handleMidi (in.device, MidiMessage (in.data, in.size));
    }
}

ControlSurfaces::Resolved ControlSurfaces::findControl (const Device& d, const MidiMessage& m) const
{
    Control::Message type;
    if (m.isNoteOnOrOff())    type = Control::Message::note;
    else if (m.isController()) type = Control::Message::cc;
    else return {};
    const int channel = m.getChannel();
    const int number = type == Control::Message::note ? m.getNoteNumber() : m.getControllerNumber();
    const auto& controls = d.map->controls;
    for (size_t i = 0; i < controls.size(); ++i)
    {
        const auto& c = controls[i];
        if (c.message != type || c.channel != channel)
            continue;
        for (int col = 0; col < c.columns; ++col)
            for (int row = 0; row < c.rows; ++row)
                if (c.number + col * c.columnStep + row * c.rowStep == number)
                    return { &c, (int) i, col, row };
    }
    return {};
}

const ActionSpec& ControlSurfaces::actionFor (const Device& d, const Control& c) const
{
    if (d.shiftHeld && c.hasShift)
        return c.shift;
    if (c.modeGroup.isNotEmpty())
        if (auto mode = d.modes.find (c.modeGroup); mode != d.modes.end())
            if (auto it = c.byMode.find (mode->second); it != c.byMode.end())
                return it->second;
    return c.action;
}

std::shared_ptr<Track> ControlSurfaces::trackFor (const Device& d, const ActionSpec& a, int column) const
{
    switch (a.track.kind)
    {
        case TrackTarget::Kind::master:
            return edit.master;
        case TrackTarget::Kind::selected:
        {
            const int id = getSelectedTrack ? getSelectedTrack() : -1;
            for (auto& t : edit.allTracks())
                if (t->id == id)
                    return t;
            return nullptr;
        }
        case TrackTarget::Kind::column:
        case TrackTarget::Kind::boxTrack:
        {
            const int index = d.trackOffset + (a.track.kind == TrackTarget::Kind::column ? column : a.track.number - 1);
            return isPositiveAndBelow (index, (int) edit.tracks.size()) ? edit.tracks[(size_t) index] : nullptr;
        }
    }
    return nullptr;
}

int ControlSurfaces::rowFor (const Device& d, const ActionSpec& a, int row) const
{
    return d.rowOffset + (a.row > 0 ? a.row - 1 : row);
}

void ControlSurfaces::prepareLaunch()
{
    // As the Launch view does: the grid's first scenes, and a change made just now reaches the
    // engine before the launch does.
    if (edit.scenes.empty())
    {
        edit.ensureScenes();
        edit.needsRebuild = true;
    }
    if (edit.needsRebuild)
    {
        edit.needsRebuild = false;
        edit.needsAutomationUpdate = false;
        engine.rebuild();
    }
}

//==============================================================================
void ControlSurfaces::handleMidi (int device, const MidiMessage& m)
{
    if (! isPositiveAndBelow (device, numDevices()))
        return;
    auto& d = *devices[(size_t) device];
    if (! d.enabled)
        return;

    if (m.isSysEx())
    {
        // The APCs' answer to the introduction: F0 47 7F <model> 61 <len> <len> <fader values> F7.
        // It says where the faders are, so they pick up from the first move.
        const auto* s = m.getSysExData();
        if (m.getSysExDataSize() > 6 && s[0] == 0x47 && s[1] == 0x7f && s[3] == 0x61)
            for (int i = 6; i < m.getSysExDataSize(); ++i)
                for (size_t c = 0; c < d.map->controls.size(); ++c)
                {
                    const auto& ctl = d.map->controls[c];
                    if (ctl.message == Control::Message::cc && ctl.kind == Control::Kind::fader && ctl.number == 0x30 + (i - 6))
                        d.pickups[(int) c].controllerValue = s[i] & 0x7f;
                }
        return;
    }

    const auto r = findControl (d, m);
    if (r.control == nullptr)
        return;
    const auto& c = *r.control;
    const auto& a = actionFor (d, c);
    if (c.kind == Control::Kind::button)
    {
        const bool down = m.isNoteOn() || (m.isController() && m.getControllerValue() > 0);
        if (a.action == Action::shift)
        {
            d.shiftHeld = down;
            updateLights();
            return;
        }
        if (down)
            press (d, a, r);
        return;
    }
    move (d, a, r, m.isController() ? m.getControllerValue() : m.getVelocity());
}

void ControlSurfaces::press (Device& d, const ActionSpec& a, const Resolved& r)
{
    const int index = (int) (std::find_if (devices.begin(), devices.end(), [&] (auto& p) { return p.get() == &d; }) - devices.begin());
    auto track = trackFor (d, a, r.column);
    switch (a.action)
    {
        case Action::none: case Action::shift:
        case Action::volume: case Action::pan: case Action::send: case Action::deviceKnob:
            return;
        case Action::play:   engine.togglePlay(); break;
        case Action::stop:   engine.stop(); break;
        case Action::record: engine.toggleRecord(); break;
        case Action::loop:
            edit.loopEnabled = ! edit.loopEnabled;
            edit.changed();
            break;
        case Action::metronome:
            engine.metronomeOn = ! engine.metronomeOn.load();
            if (settings != nullptr)
                settings->setValue ("metronome", engine.metronomeOn.load());
            break;
        case Action::tapTempo:
        {
            const double now = Time::getMillisecondCounterHiRes();
            if (! d.taps.empty() && now - d.taps.back() > 2000.0)
                d.taps.clear();
            d.taps.push_back (now);
            if (d.taps.size() > 5)
                d.taps.erase (d.taps.begin());
            if (d.taps.size() >= 2)
            {
                const double beatMs = (d.taps.back() - d.taps.front()) / (double) (d.taps.size() - 1);
                edit.setTempo (jlimit (20.0, 300.0, std::round (60000.0 / beatMs * 10.0) / 10.0));
            }
            break;
        }
        case Action::undo:
            if (! engine.isRecording())
                edit.undo();
            break;
        case Action::redo:
            if (! engine.isRecording())
                edit.redo();
            break;
        case Action::launchSlot:
        {
            if (track == nullptr || ! track->holdsClips())
                return;
            prepareLaunch();
            const int row = rowFor (d, a, r.row);
            if (! isPositiveAndBelow (row, (int) edit.scenes.size()))
                return;
            if (edit.slotClip (*track, row) == nullptr && ! track->arm.load())
                engine.stopTrackClips (track->id);   // an empty slot is a stop button; it never starts the song
            else
                engine.launchSlot (track->id, row);
            break;
        }
        case Action::launchScene:
        {
            prepareLaunch();
            const int row = rowFor (d, a, r.row);
            if (isPositiveAndBelow (row, (int) edit.scenes.size()))
                engine.launchScene (row);
            break;
        }
        case Action::stopTrack:
            if (track != nullptr && track->holdsClips())
                engine.stopTrackClips (track->id);
            break;
        case Action::stopAll:           engine.stopAllClips(); break;
        case Action::backToArrangement: engine.backToArrangement(); break;
        case Action::moveBox:
            moveBox (index, d.trackOffset + a.columns, d.rowOffset + a.rows);
            break;
        case Action::mute:
            if (track == nullptr)
                return;
            takeOver (edit, *track, AutoTarget::mute());
            track->mute = ! track->mute.load();
            edit.touched();
            break;
        case Action::solo:
        {
            if (track == nullptr || track->isMaster())
                return;
            // As clicking S does: one soloed track (or group) at a time.
            const bool on = ! track->solo.load();
            for (auto& t : edit.tracks) t->solo = false;
            for (auto& g : edit.groups) g->solo = false;
            if (track->isBus())
                for (auto& b : edit.buses) b->solo = false;
            track->solo = on;
            edit.touched();
            break;
        }
        case Action::arm:
            if (track == nullptr || ! track->holdsClips())
                return;
            track->arm = ! track->arm.load();
            edit.touched();
            break;
        case Action::select:
            if (track != nullptr && selectTrack)
                selectTrack (track->id);
            break;
        case Action::setMode:
        {
            auto& mode = d.modes[a.group];
            const auto it = d.map->modes.find (a.group);
            const auto start = it != d.map->modes.end() ? it->second : a.value;
            if (mode == a.value && a.value == "send")          // again: the next return
                d.sendIndex = edit.buses.empty() ? 0 : (d.sendIndex + 1) % (int) edit.buses.size();
            else if (mode == a.value && a.value == "device")   // again: the next device
                ++d.deviceIndex;
            else if (mode == a.value)                          // again: back to where the group starts
                mode = start;
            else
                mode = a.value;
            if (showStatus)
            {
                String extra;
                if (mode == "send" && ! edit.buses.empty())
                    extra = " to \"" + edit.buses[(size_t) (d.sendIndex % (int) edit.buses.size())]->name + "\" (press again for the next return)";
                if (mode == "device")
                    if (auto sel = trackFor (d, selectedTrackSpec(), 0); sel != nullptr && ! sel->plugins.empty())
                        extra = ": " + sel->plugins[(size_t) (d.deviceIndex % (int) sel->plugins.size())]->getName() + " on \"" + sel->name
                              + "\" (press again for the next device)";
                showStatus (d.map->name + ": " + modeWords (a.group, mode) + extra);
            }
            changed();
            break;
        }
    }
    updateLights();
}

void ControlSurfaces::move (Device& d, const ActionSpec& a, const Resolved& r, int value)
{
    if (! isContinuous (a.action))
        return;
    String key;
    std::function<float()> get;
    std::function<void (float)> set;
    auto track = a.action == Action::deviceKnob ? trackFor (d, selectedTrackSpec(), 0)
                                                : trackFor (d, a, r.column);
    if (track == nullptr)
        return;
    auto& t = *track;

    if (a.action == Action::volume)
    {
        key = "volume " + t.uid;
        get = [this, &t] { return dbToFaderPos (edit.isAutomated (t, AutoTarget::volume()) ? t.playedVolumeDb.load() : t.volumeDb.load()); };
        set = [this, &t] (float v) { takeOver (edit, t, AutoTarget::volume()); t.volumeDb = faderPosToDb (v); edit.adjusted(); };
    }
    else if (a.action == Action::pan)
    {
        key = "pan " + t.uid;
        get = [this, &t] { return ((edit.isAutomated (t, AutoTarget::pan()) ? t.playedPan.load() : t.pan.load()) + 1.0f) * 0.5f; };
        set = [this, &t] (float v) { takeOver (edit, t, AutoTarget::pan()); t.pan = jlimit (-1.0f, 1.0f, v * 2.0f - 1.0f); edit.adjusted(); };
    }
    else if (a.action == Action::send)
    {
        if (edit.buses.empty() || ! t.holdsClips())
            return;
        const int n = (int) edit.buses.size();
        const int which = a.send > 0 ? a.send - 1 : d.sendIndex % n;
        if (which >= n)
            return;
        auto bus = edit.buses[(size_t) which];
        const auto target = AutoTarget::send (bus->uid);
        key = "send " + t.uid + " " + bus->uid;
        get = [this, &t, bus, target]
        {
            auto s = t.getSend (bus->id, false);
            return s == nullptr ? 0.0f : dbToFaderPos (edit.isAutomated (t, target) ? s->playedDb.load() : s->levelDb.load());
        };
        set = [this, &t, bus, target] (float v)
        {
            const bool fresh = t.getSend (bus->id, false) == nullptr;
            auto s = t.getSend (bus->id, true);
            takeOver (edit, t, target);
            s->levelDb = faderPosToDb (v);
            if (fresh) edit.changed();   // a new send: the engine has to see it
            else       edit.adjusted();
        };
    }
    else   // deviceKnob
    {
        if (t.plugins.empty())
            return;
        auto slot = t.plugins[(size_t) (d.deviceIndex % (int) t.plugins.size())];
        const auto params = Edit::automatableParameters (*slot);
        if (a.knob < 1 || a.knob > (int) params.size())
            return;
        auto* p = params[(size_t) a.knob - 1];
        const auto target = Edit::parameterTarget (*slot, *p);
        key = "device " + t.uid + " " + slot->uid + " " + Edit::parameterId (*p);
        get = [p] { return p->getValue(); };
        set = [this, &t, p, target] (float v)
        {
            const bool automated = edit.isAutomated (t, target);
            p->beginChangeGesture();   // as turning its knob does (plug-in settings aren't undo steps)
            p->setValueNotifyingHost (jlimit (0.0f, 1.0f, v));
            p->endChangeGesture();
            if (automated)
                edit.overrideAutomation (t, target);
            edit.markDirty();
        };
    }

    const auto& c = *r.control;
    if (c.kind == Control::Kind::endless)
    {
        // Relative: 1..63 up, 65..127 down (two's complement), a step of 1/100 each.
        const int delta = value < 64 ? value : value - 128;
        set (jlimit (0.0f, 1.0f, get() + (float) delta / 100.0f));
        return;
    }

    // Absolute faders and knobs pick up: after the target changes (a box move, a mode, a song,
    // or the mouse moved it) a fader does nothing until it reaches or passes the current value.
    const float v = (float) value / 127.0f, now = get();
    auto& p = d.pickups[r.index];
    if (p.target != key)
    {
        p.target = key;
        p.picked = false;
        p.sentValue = -1.0f;
    }
    if (p.picked && p.sentValue >= 0.0f && std::abs (now - p.sentValue) > 0.01f)
        p.picked = false;   // moved since, by the mouse, undo, automation or another song
    if (! p.picked)
    {
        const float last = p.controllerValue >= 0 ? (float) p.controllerValue / 127.0f : -1.0f;
        const bool close = std::abs (v - now) <= 1.5f / 127.0f;
        const bool crossed = last >= 0.0f && ((last <= now && v >= now) || (last >= now && v <= now));
        p.picked = close || crossed;
    }
    p.controllerValue = value;
    if (! p.picked)
        return;
    set (v);
    p.sentValue = get();
}

//==============================================================================
LightState ControlSurfaces::lightState (const Device& d, const ActionSpec& a, int column, int row) const
{
    auto onIf = [] (bool b) { return b ? LightState::on : LightState::off; };
    switch (a.action)
    {
        case Action::launchSlot:
        {
            auto t = trackFor (d, a, column);
            if (t == nullptr || ! t->holdsClips())
                return LightState::off;
            const int r = rowFor (d, a, row);
            const auto st = engine.getSessionStatus (t->id);
            const auto* clip = r < (int) edit.scenes.size() ? edit.slotClip (*t, r) : nullptr;
            if (st.recording == r)                return LightState::recording;
            if (st.queued == r)                   return LightState::queued;
            if (st.playing == r && clip != nullptr) return LightState::playing;
            if (clip != nullptr)                  return LightState::clip;
            return t->arm.load() ? LightState::armed : LightState::off;
        }
        case Action::launchScene:
        {
            const int r = rowFor (d, a, row);
            bool playing = false, queued = false;
            for (auto& t : edit.tracks)
            {
                const auto st = engine.getSessionStatus (t->id);
                playing = playing || (st.playing == r && edit.slotClip (*t, r) != nullptr);
                queued = queued || st.queued == r;
            }
            return queued ? LightState::blink : onIf (playing);
        }
        case Action::stopTrack:
        {
            auto t = trackFor (d, a, column);
            if (t == nullptr || ! t->holdsClips())
                return LightState::off;
            const auto st = engine.getSessionStatus (t->id);
            return st.stopQueued ? LightState::blink : onIf (st.playing >= 0 || st.recording >= 0);
        }
        case Action::mute:   { auto t = trackFor (d, a, column); return onIf (t != nullptr && t->mute.load()); }
        case Action::solo:   { auto t = trackFor (d, a, column); return onIf (t != nullptr && t->solo.load()); }
        case Action::arm:    { auto t = trackFor (d, a, column); return onIf (t != nullptr && t->holdsClips() && t->arm.load()); }
        case Action::select:
        {
            auto t = trackFor (d, a, column);
            return onIf (t != nullptr && getSelectedTrack && getSelectedTrack() == t->id);
        }
        case Action::setMode:
        {
            const auto it = d.modes.find (a.group);
            return onIf (it != d.modes.end() && it->second == a.value);
        }
        case Action::moveBox:
        {
            // Lit where the box can go.
            Device probe;
            probe.map = d.map;
            probe.trackOffset = d.trackOffset + a.columns;
            probe.rowOffset = d.rowOffset + a.rows;
            const_cast<ControlSurfaces*> (this)->clampBox (probe);
            return onIf (probe.trackOffset != d.trackOffset || probe.rowOffset != d.rowOffset);
        }
        case Action::play:              return onIf (engine.isPlaying());
        case Action::record:            return onIf (engine.isRecording());
        case Action::loop:              return onIf (edit.loopEnabled);
        case Action::metronome:         return onIf (engine.metronomeOn.load());
        case Action::stopAll:
        case Action::backToArrangement: return onIf (engine.isSessionActive());
        case Action::none: case Action::stop: case Action::tapTempo: case Action::undo: case Action::redo:
        case Action::volume: case Action::pan: case Action::send: case Action::deviceKnob: case Action::shift:
            break;
    }
    return LightState::off;
}

void ControlSurfaces::updateLights (bool force)
{
    for (auto& dp : devices)
    {
        auto& d = *dp;
        if (! d.enabled || d.out == nullptr)
            continue;
        clampBox (d);
        if (force)
            d.sent.clear();
        for (auto& c : d.map->controls)
        {
            if (c.lights.style == Lights::Style::none)
                continue;
            const auto& a = actionFor (d, c);
            for (int col = 0; col < c.columns; ++col)
                for (int row = 0; row < c.rows; ++row)
                {
                    const int number = c.number + col * c.columnStep + row * c.rowStep;
                    const auto state = lightState (d, a, col, row);
                    int channel = c.lights.channel > 0 ? c.lights.channel : c.channel, value = 0;
                    bool flashFromDark = false;
                    if (c.lights.style == Lights::Style::apcRgb || c.lights.style == Lights::Style::launchpadRgb)
                    {
                        Colour colour = Colours::white;
                        if (auto t = trackFor (d, a, col))
                        {
                            colour = t->colour;
                            const int r = rowFor (d, a, row);
                            if (r < (int) edit.scenes.size())
                                if (auto* clip = edit.slotClip (*t, r); clip != nullptr && ! clip->launch.colour.isTransparent())
                                    colour = clip->launch.colour;
                        }
                        const int hue = apcPaletteIndex (colour);   // both makers use the same palette
                        const bool emptyQueued = a.action == Action::launchSlot && trackFor (d, a, col) != nullptr
                                              && edit.slotClip (*trackFor (d, a, col), rowFor (d, a, row)) == nullptr;
                        if (c.lights.style == Lights::Style::launchpadRgb)
                        {
                            switch (state)
                            {
                                case LightState::off:       channel = kLpStatic; value = 0; break;
                                case LightState::armed:     channel = kLpStatic; value = kLpDarkRed; break;
                                case LightState::clip:      channel = kLpStatic; value = hue; break;
                                case LightState::playing:   channel = kLpPulse;  value = hue; break;
                                case LightState::queued:    channel = kLpFlash;  value = emptyQueued ? kApcRed : hue; break;
                                case LightState::recording: channel = kLpPulse;  value = kApcRed; break;
                                case LightState::on:        channel = kLpStatic; value = kLpGreen; break;
                                case LightState::blink:     channel = kLpFlash;  value = kLpGreen; break;
                            }
                            // Flashing swaps between the colour set before and this one: set dark first.
                            flashFromDark = channel == kLpFlash;
                        }
                        else switch (state)   // channel (1-based here) = the APC's behaviour channel + 1
                        {
                            case LightState::off:       channel = 1; value = 0; break;
                            case LightState::armed:     channel = kBright25 + 1; value = kApcRed; break;
                            case LightState::clip:      channel = kBright100 + 1; value = hue; break;
                            case LightState::playing:   channel = kPulseQuarter + 1; value = hue; break;
                            case LightState::queued:    channel = kBlinkEighth + 1; value = emptyQueued ? kApcRed : hue; break;
                            case LightState::recording: channel = kPulseEighth + 1; value = kApcRed; break;
                            case LightState::on:        channel = kBright100 + 1; value = kApcWhite; break;
                            case LightState::blink:     channel = kBlinkEighth + 1; value = kApcWhite; break;
                        }
                    }
                    else
                        value = c.lights.lightValue (state);

                    const int status = c.message == Control::Message::note ? 0x90 : 0xb0;
                    const int code = value == 0 ? 0 : (channel << 8) | value;   // off is off, whatever the channel
                    const auto key = std::make_pair (status, number);
                    if (auto it = d.sent.find (key); it != d.sent.end() && it->second == code)
                        continue;   // unchanged
                    d.sent[key] = code;
                    if (flashFromDark)
                        sendTo (d, c.message == Control::Message::note ? MidiMessage::noteOn (kLpStatic, number, (uint8) 0)
                                                                       : MidiMessage::controllerEvent (kLpStatic, number, 0));
                    sendTo (d, c.message == Control::Message::note ? MidiMessage::noteOn (channel, number, (uint8) value)
                                                                   : MidiMessage::controllerEvent (channel, number, value));
                }
        }
    }
}

void ControlSurfaces::lightsOff (int device)
{
    if (! isPositiveAndBelow (device, numDevices()))
        return;
    auto& d = *devices[(size_t) device];
    for (auto& [key, value] : d.sent)
        if (value != 0)
            sendTo (d, key.first == 0x90 ? MidiMessage::noteOn (1, key.second, (uint8) 0) : MidiMessage::controllerEvent (1, key.second, 0));
    d.sent.clear();
}
} // namespace lathe::control
