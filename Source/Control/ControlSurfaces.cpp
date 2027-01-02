#include "ControlSurfaces.h"
#include "../Model/NoteEdit.h"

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
    loadAssignments();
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

namespace
{
    /** The built-in maps as shared pointers that own nothing (they live as long as Lathe). */
    const std::vector<std::shared_ptr<const Map>>& builtinShared()
    {
        static const std::vector<std::shared_ptr<const Map>> list = []
        {
            std::vector<std::shared_ptr<const Map>> out;
            for (auto& m : builtinMaps())
                out.push_back (std::shared_ptr<const Map> (std::shared_ptr<const Map>(), &m));
            return out;
        }();
        return list;
    }
}

void ControlSurfaces::setUserMaps (UserMaps* u)
{
    userMaps = u;
}

std::shared_ptr<const Map> ControlSurfaces::findMap (const String& id) const
{
    for (auto& m : builtinShared())
        if (m->id.equalsIgnoreCase (id.trim()))
            return m;
    return userMaps != nullptr ? userMaps->find (id) : nullptr;
}

std::vector<std::shared_ptr<const Map>> ControlSurfaces::allMaps() const
{
    auto out = builtinShared();
    if (userMaps != nullptr)
        for (auto& m : userMaps->maps())
            out.push_back (m);
    return out;
}

void ControlSurfaces::loadAssignments()
{
    assignments.clear();
    if (settings == nullptr)
        return;
    if (auto* o = JSON::parse (settings->getValue ("controllerMaps")).getDynamicObject())
        for (auto& p : o->getProperties())
            assignments[p.name.toString()] = p.value.toString();
}

void ControlSurfaces::saveAssignments()
{
    if (settings == nullptr)
        return;
    auto* o = new DynamicObject();
    var v (o);
    for (auto& [port, id] : assignments)
        o->setProperty (port, id);
    settings->setValue ("controllerMaps", JSON::toString (v, true));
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

    // Which map each port gets: the one picked for it in Settings, else a built-in map that matches
    // it (each built-in map on the first port its patterns match, as they're written to pick the
    // controller's control port), else one of yours that matches it.
    std::vector<std::pair<std::shared_ptr<const Map>, String>> wanted;
    std::set<String> taken;
    for (auto& [port, id] : assignments)
        if (inputPorts.contains (port))
        {
            taken.insert (port);
            if (id != "none")
                if (auto m = findMap (id))
                    wanted.push_back ({ m, port });
        }
    auto autoMatch = [&] (const std::shared_ptr<const Map>& m)
    {
        for (auto& w : wanted)
            if (w.first->id == m->id)
                return;   // picked for a port already
        const auto in = firstMatch (m->inputPorts, inputPorts);
        if (in.isEmpty() || taken.count (in) > 0)
            return;
        taken.insert (in);
        wanted.push_back ({ m, in });
    };
    for (auto& m : builtinShared())
        autoMatch (m);
    if (userMaps != nullptr)
        for (auto& m : userMaps->maps())
            autoMatch (m);

    std::vector<std::unique_ptr<Device>> next;
    bool anyChange = false;
    for (auto& [map, in] : wanted)
    {
        const auto out = firstMatch (map->outputPorts, outputPorts);
        std::unique_ptr<Device> d;
        for (auto& old : devices)
            if (old != nullptr && old->map->id == map->id && old->inputPort == in && old->outputPort == out)
                d = std::move (old);
        if (d == nullptr)
        {
            d = std::make_unique<Device>();
            d->map = map;
            d->inputPort = in;
            d->outputPort = out;
            d->enabled = ! off.contains (map->id);
            d->modes = map->modes;
            d->looperLayout = looperOnScreen;
            if (d->enabled)
                start (*d);
            anyChange = true;
        }
        else if (d->map != map)
        {
            // The same map, edited: its controls may have moved, so pickups start again; modes it
            // no longer has go, new ones start where the map says.
            if (d->enabled && d->out != nullptr)
                for (auto& [key, value] : d->sent)   // what it lit may not be a control any more
                    if (value != 0)
                        d->out->send ((key.first & 0xf0) == 0x90 ? MidiMessage::noteOn ((key.first & 0x0f) + 1, key.second, (uint8) 0)
                                                                 : MidiMessage::controllerEvent ((key.first & 0x0f) + 1, key.second, 0));
            d->sent.clear();
            d->map = map;
            d->pickups.clear();
            for (auto it = d->modes.begin(); it != d->modes.end();)
                it = map->modes.count (it->first) ? std::next (it) : d->modes.erase (it);
            for (auto& [group, startValue] : map->modes)
                d->modes.insert ({ group, startValue });
            clampBox (*d);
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

    // Learning carries on into the same map on the same port, or stops if it's gone.
    if (learning.device >= 0)
    {
        learning.device = -1;
        for (size_t i = 0; i < devices.size(); ++i)
            if (devices[i]->map->id == learning.mapId && devices[i]->enabled)
                learning.device = (int) i;
        if (learning.device < 0)
            learning = {};
    }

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

String ControlSurfaces::mapIdForPort (const String& port) const
{
    for (auto& d : devices)
        if (d->inputPort == port && d->enabled)
            return d->map->id;
    return {};
}

void ControlSurfaces::assignMap (const String& port, const String& mapId)
{
    assignments[port] = mapId.isEmpty() ? String ("none") : mapId;
    if (settings != nullptr && mapId.isNotEmpty())
    {
        // Picking a built-in map turns it on again if it was switched off.
        auto offList = StringArray::fromTokens (settings->getValue ("controlSurfacesOff"), ";", "");
        offList.removeString (mapId);
        offList.removeEmptyStrings();
        settings->setValue ("controlSurfacesOff", offList.joinIntoString (";"));
    }
    saveAssignments();
    refresh (lastInputs, lastOutputs);
}

Result ControlSurfaces::updateUserMap (const Map& m)
{
    if (userMaps == nullptr)
        return Result::fail ("Lathe has nowhere to keep maps of your own here.");
    if (auto existing = findMap (m.id); existing != nullptr && existing->builtin)
        return Result::fail ("\"" + existing->name + "\" is built into Lathe: make a copy of it to change it.");
    if (auto r = userMaps->save (m); r.failed())
        return r;
    refresh (lastInputs, lastOutputs);
    return Result::ok();
}

Result ControlSurfaces::newUserMap (const String& port, const String& copyOfMapId, const String& name, String& idOut)
{
    if (userMaps == nullptr)
        return Result::fail ("Lathe has nowhere to keep maps of your own here.");
    Map m;
    if (copyOfMapId.isNotEmpty())
    {
        auto from = findMap (copyOfMapId);
        if (from == nullptr)
            return Result::fail ("There's no map called \"" + copyOfMapId + "\".");
        m = *from;
        m.builtin = false;
        m.name = name.isNotEmpty() ? name : from->name + " (mine)";
    }
    else
    {
        m.name = name.isNotEmpty() ? name : port;
        m.inputPorts = { port };
        m.outputPorts = { port };
        if (port.startsWithIgnoreCase ("MIDIIN"))   // Windows names a device's second port MIDIIN2 (...) / MIDIOUT2 (...)
            m.outputPorts.add ("MIDIOUT" + port.substring (6));
    }
    m.format = kMapFormat;
    m.id = userMaps->uniqueId (m.name);
    if (auto r = userMaps->save (m); r.failed())
        return r;
    idOut = m.id;
    if (port.isNotEmpty())
        assignMap (port, m.id);
    return Result::ok();
}

Result ControlSurfaces::removeUserMap (const String& id)
{
    if (userMaps == nullptr || userMaps->find (id) == nullptr)
        return Result::fail ("You have no map called \"" + id + "\".");
    if (learning.mapId.equalsIgnoreCase (id))
        endLearn();
    if (auto r = userMaps->remove (id); r.failed())
        return r;
    for (auto it = assignments.begin(); it != assignments.end();)
        it = it->second.equalsIgnoreCase (id) ? assignments.erase (it) : std::next (it);
    saveAssignments();
    refresh (lastInputs, lastOutputs);
    return Result::ok();
}

int ControlSurfaces::deviceForMapping (const SongMapping& m) const
{
    for (size_t i = 0; i < devices.size(); ++i)
        if (devices[i]->enabled && (devices[i]->map->id == m.controller || (m.port.isNotEmpty() && devices[i]->inputPort == m.port)))
            return (int) i;
    return -1;
}

void ControlSurfaces::timerCallback()
{
    if (edit.songMappings != appliedMappings)   // another song, an undo, a mapping learned or cleared
        applyClaims();
    updateLights();
}

void ControlSurfaces::applyClaims()
{
    engine.setClaimedMidiInputs (claimedInputs());
    // A map of your own keeps only its own controls (and the song's mappings) from tracks: the
    // rest of the controller plays as usual.
    appliedMappings = edit.songMappings;
    std::map<String, Engine::ControlFilter> filters;
    for (size_t i = 0; i < devices.size(); ++i)
    {
        const auto& d = *devices[i];
        if (! d.enabled || d.map->builtin || (int) i == learning.device)
            continue;
        auto& f = filters[d.inputPort];
        for (auto& c : d.map->controls)
            for (int col = 0; col < c.columns; ++col)
                for (int row = 0; row < c.rows; ++row)
                    f.add (c.message == Control::Message::cc, c.channel, c.numberAt (col, row));
        for (auto& m : edit.songMappings)
            if (deviceForMapping (m) == (int) i)
                f.add (m.cc, m.channel, m.number);
    }
    engine.setFilteredMidiInputs (std::move (filters));
}

StringArray ControlSurfaces::claimedInputs() const
{
    // The built-in maps take their control port whole (it has nothing to play), and so does a port
    // while you're learning a map on it.
    StringArray out;
    for (size_t i = 0; i < devices.size(); ++i)
        if (devices[i]->enabled && (devices[i]->map->builtin || (int) i == learning.device))
            out.add (devices[i]->inputPort);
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
    letGoOfRings (d);
    lightsOff (d.map != nullptr ? (int) (std::find_if (devices.begin(), devices.end(), [&] (auto& p) { return p.get() == &d; }) - devices.begin()) : -1);
    if (d.out != nullptr)
    {
        // lightsOff can't find a device that's already left the list: switch its lights off here.
        for (auto& [key, value] : d.sent)
            if (value != 0)
                d.out->send ((key.first & 0xf0) == 0x90 ? MidiMessage::noteOn ((key.first & 0x0f) + 1, key.second, (uint8) 0)
                                                        : MidiMessage::controllerEvent ((key.first & 0x0f) + 1, key.second, 0));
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
        slot.ms = Time::getMillisecondCounterHiRes();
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
        {
            const ScopedValueSetter<double> when (arrivedMs, in.ms, -1.0);
            handleMidi (in.device, MidiMessage (in.data, in.size));
        }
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

void ControlSurfaces::looperShown (bool shown)
{
    if (shown == looperOnScreen)
        return;
    for (int i = 0; i < numDevices(); ++i)
        setLooperLayout (i, shown);
    looperOnScreen = shown;
}

void ControlSurfaces::setLooperLayout (int device, bool on)
{
    if (! isPositiveAndBelow (device, numDevices()) || devices[(size_t) device]->looperLayout == on)
        return;
    devices[(size_t) device]->looperLayout = on;   // (a ring that's held stays held: isRingHeld)
    updateLights();
    changed();
}

bool ControlSurfaces::usesLooperLayout (const Device& d) const
{
    return d.looperLayout && hasLooperLayout (d) && ! edit.rings().empty();
}

bool ControlSurfaces::hasLooperLayout (const Device& d)
{
    return std::any_of (d.map->controls.begin(), d.map->controls.end(), [] (const Control& c) { return ! c.looper.empty(); });
}

int ControlSurfaces::actionRow (const Device& d, const Control& c, int row) const
{
    return c.looper.size() > 1 && ! (d.shiftHeld && c.hasShift) && usesLooperLayout (d) ? 0 : row;
}

const ActionSpec& ControlSurfaces::actionFor (const Device& d, const Control& c, int row) const
{
    if (d.shiftHeld && c.hasShift)
        return c.shift;
    if (! c.looper.empty() && usesLooperLayout (d))
    {
        if (auto mode = d.modes.find (c.modeGroup); c.modeGroup.isNotEmpty() && mode != d.modes.end())
            if (auto it = c.looperByMode.find (mode->second); it != c.looperByMode.end())
                return it->second;
        return c.looper[(size_t) jlimit (0, (int) c.looper.size() - 1, row)];
    }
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
            // A grid's pad acts on its own column: from the box's first track, or from track N.
            const int index = d.trackOffset + column + (a.track.kind == TrackTarget::Kind::column ? 0 : a.track.number - 1);
            return isPositiveAndBelow (index, (int) edit.tracks.size()) ? edit.tracks[(size_t) index] : nullptr;
        }
    }
    return nullptr;
}

int ControlSurfaces::rowFor (const Device& d, const ActionSpec& a, int row) const
{
    return d.rowOffset + row + (a.row > 0 ? a.row - 1 : 0);   // a grid's from its row, or from row N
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
    if (device == learning.device)
    {
        learnFrom (device, m);
        return;
    }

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

    if (isRingHeld (d, m))   // let go of a ring, even if Shift, a mode or the song has changed what the button does
    {
        ringButton (d, m, nullptr);
        return;
    }
    if (applySongMapping (d, m))   // the open song's mapping of this control wins over the map's
        return;
    auto r = findControl (d, m);
    if (r.control == nullptr)
        return;
    const auto& c = *r.control;
    const auto a = actionFor (d, c, r.row);   // (a copy: what it does can change the map or the layout)
    r.row = actionRow (d, c, r.row);
    if (c.kind == Control::Kind::button)
    {
        if (a.action == Action::loopRing)
        {
            ringButton (d, m, ringFor (a, r.column, r.row));
            return;
        }
        const bool down = m.isNoteOn() || (m.isController() && m.getControllerValue() > 0);
        if (a.action == Action::shift)
        {
            d.shiftHeld = down;
            updateLights();
            return;
        }
        if (! down)
        {
            // Let go of Clear or Duplicate (with or without Shift, whichever was pressed):
            // its group goes back to where it starts.
            for (auto* held : { &c.action, &c.shift })
                if (held->action == Action::holdMode)
                    if (auto mode = d.modes.find (held->group); mode != d.modes.end() && mode->second == held->value)
                    {
                        const auto start = d.map->modes.find (held->group);
                        mode->second = start != d.map->modes.end() ? start->second : String();
                        sendModeMessages (d, held->group);
                        updateLights();
                    }
            return;
        }
        press (d, a, r);
        return;
    }
    move (d, a, r, m.isController() ? m.getControllerValue() : m.getVelocity());
}

//==============================================================================
namespace
{
    /** The message a button sends, whether it's pressed or let go. */
    int buttonKey (const MidiMessage& m)
    {
        return (m.isController() ? 1 << 16 : 0) | m.getChannel() << 8 | (m.isController() ? m.getControllerNumber() : m.getNoteNumber());
    }
}

std::shared_ptr<Track> ControlSurfaces::ringFor (const ActionSpec& a, int column, int row) const
{
    const auto rings = edit.rings();
    const int which = a.ring - 1 + column + row;
    return isPositiveAndBelow (which, (int) rings.size()) ? rings[(size_t) which] : nullptr;
}

bool ControlSurfaces::isRingHeld (const Device& d, const MidiMessage& m) const
{
    return (m.isNoteOnOrOff() || m.isController()) && d.heldRings.count (buttonKey (m)) > 0;
}

void ControlSurfaces::ringButton (Device& d, const MidiMessage& m, const std::shared_ptr<Track>& track)
{
    const int value = m.isController() ? m.getControllerValue() : m.isNoteOn() ? (int) m.getVelocity() : 0;
    // A pad is down at any velocity. A pedal that sends its travel is down past halfway.
    const bool down = m.isController() ? value >= 64 : value > 0;
    const int key = buttonKey (m);
    if (auto held = d.heldRings.find (key); held != d.heldRings.end())
    {
        const auto was = held->second;
        if (down && value != was.value)
        {
            held->second.value = value;   // a pedal on its way down, or back up
            return;
        }
        engine.loopRelease (was.trackId, -1, arrivedMs);
        d.heldRings.erase (held);
        if (down)   // pressed again and never let go: a button that only sends its presses
        {
            d.heldRings[key] = { was.trackId, value };
            engine.loopPress (was.trackId, -1, -1, arrivedMs);
        }
        return;
    }
    if (! down || track == nullptr)
        return;
    prepareLaunch();
    d.heldRings[key] = { track->id, value };
    engine.loopPress (track->id, -1, -1, arrivedMs);
}

void ControlSurfaces::letGoOfRings (Device& d)
{
    for (auto& [key, held] : d.heldRings)
        engine.loopRelease (held.trackId);
    d.heldRings.clear();
}

void ControlSurfaces::pressLoopButton (Action a, const Track& t)
{
    using B = Engine::RingButton;
    engine.pressRingButton (t.id, a == Action::loopUndo ? B::undo : a == Action::loopRedo ? B::redo : a == Action::loopHalf ? B::half
                                  : a == Action::loopReverse ? B::reverse : B::stop);
}

LightState ControlSurfaces::ringLight (Action a, const Track& t) const
{
    const auto st = engine.getLoopStatus (t.id);
    const auto* c = st.row >= 0 && st.row < (int) edit.scenes.size() ? edit.slotClip (t, st.row) : nullptr;
    auto onIf = [] (bool b) { return b ? LightState::on : LightState::off; };
    using S = loops::State;
    switch (a)
    {
        case Action::loopUndo:    return onIf (st.layers > 1);
        case Action::loopRedo:    return onIf (st.undone > 0);
        case Action::loopStop:    return onIf (st.state == S::playing || st.state == S::adding || st.state == S::recording);
        case Action::loopHalf:    return onIf (c != nullptr && c->loop.half);
        case Action::loopReverse: return onIf (c != nullptr && c->loop.reverse);
        default: break;
    }
    switch (st.state)
    {
        case S::empty:     return LightState::armed;
        case S::listening: case S::armed: case S::starting:  return LightState::queued;
        case S::recording: case S::closing: case S::adding:  return LightState::recording;
        case S::playing:   return LightState::playing;
        case S::stopped:   return LightState::clip;
    }
    return LightState::off;
}

void ControlSurfaces::press (Device& d, const ActionSpec& a, const Resolved& r)
{
    const int index = (int) (std::find_if (devices.begin(), devices.end(), [&] (auto& p) { return p.get() == &d; }) - devices.begin());
    auto track = trackFor (d, a, r.column);
    switch (a.action)
    {
        case Action::none: case Action::shift:
        case Action::volume: case Action::pan: case Action::send: case Action::deviceKnob:
        case Action::loopVolume: case Action::loopFilter: case Action::loopEcho: case Action::loopSpace: case Action::loopFade:
        case Action::loopRing:   // (ringButton)
            return;
        case Action::looperLayout:
            if (! hasLooperLayout (d))
                break;
            d.looperLayout = ! d.looperLayout;
            if (showStatus)
                showStatus (d.map->name + ": " + (! d.looperLayout ? "the Looper layout is off" : edit.rings().empty() ? "the Looper layout is on, once the Looper has rings"
                                                                                                                       : "the pads are the Looper's rings"));
            changed();
            break;
        case Action::loopUndo: case Action::loopRedo: case Action::loopStop: case Action::loopHalf: case Action::loopReverse:
            if (auto ring = ringFor (a, r.column, r.row))
                pressLoopButton (a.action, *ring);
            break;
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
                engine.changeTempo (engine.getHereBeats(), jlimit (20.0, 300.0, std::round (60000.0 / beatMs * 10.0) / 10.0));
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
        case Action::loopKeepScene:
            prepareLaunch();
            engine.keepScene();
            break;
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
        case Action::deleteClip: case Action::duplicateClip: case Action::doubleClip: case Action::quantizeClip:
            if (track == nullptr || ! editSlot (d, a.action, *track, rowFor (d, a, r.row)))
                return;
            break;
        case Action::selectSend:
        {
            const int which = jmax (0, a.send - 1) + r.row + r.column;
            if (! isPositiveAndBelow (which, (int) edit.buses.size()))
                return;
            d.sendIndex = which;
            if (showStatus)
                showStatus (d.map->name + ": sends to \"" + edit.buses[(size_t) which]->name + "\"");
            changed();
            break;
        }
        case Action::holdMode:
            d.modes[a.group] = a.value;
            sendModeMessages (d, a.group);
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
            sendModeMessages (d, a.group);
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

bool ControlSurfaces::editSlot (Device& d, Action action, Track& track, int row)
{
    if (! track.holdsClips() || ! isPositiveAndBelow (row, (int) edit.scenes.size()) || engine.isRecording())
        return false;
    auto* clip = edit.slotClip (track, row);
    if (clip == nullptr)
        return false;
    auto say = [&] (const String& text) { if (showStatus) showStatus (d.map->name + ": " + text); };
    const String name = "\"" + (clip->name.isNotEmpty() ? clip->name : track.name) + "\"";
    String label;
    if ((action == Action::doubleClip || action == Action::quantizeClip) && clip->kind != ClipKind::midi)
    {
        say (String (action == Action::doubleClip ? "only a MIDI clip can be doubled" : "only a MIDI clip can be quantized") + " from here");
        return false;
    }
    edit.commitUndoStep();
    switch (action)
    {
        case Action::deleteClip:
            edit.clearSlot (track, row);
            label = "Deleted a launch clip";
            break;
        case Action::duplicateClip:
            if (edit.duplicateSlots ({ { track.id, row } }).empty())
                return false;
            label = "Duplicated a launch clip";
            break;
        case Action::doubleClip:
        {
            // As Shift + Duplicate does in Live: the loop twice as long, the notes played again.
            const auto notes = clip->notes;
            for (auto n : notes)
            {
                n.start += clip->length;
                clip->notes.push_back (n);
            }
            clip->length *= 2.0;
            label = "Doubled a launch clip";
            break;
        }
        case Action::quantizeClip:
        {
            noteedit::QuantizeOptions q;
            q.gridStep = 0.25;
            q.ends = false;   // keep lengths, as Live's Quantise button does
            noteedit::quantize (clip->notes, {}, q);
            label = "Quantized a launch clip";
            break;
        }
        default:
            return false;
    }
    edit.labelNextStep (label, false);
    edit.changed();
    say (label.replace ("a launch clip", name));
    return true;
}

void ControlSurfaces::sendModeMessages (Device& d, const String& group)
{
    const auto g = d.map->modeMessages.find (group);
    if (g == d.map->modeMessages.end())
        return;
    const auto v = g->second.find (d.modes[group]);
    if (v == g->second.end())
        return;
    for (auto& bytes : v->second)
        if (bytes.getSize() > 0)
            sendTo (d, MidiMessage (bytes.getData(), (int) bytes.getSize()));
}

std::optional<ControlSurfaces::Level> ControlSurfaces::levelFor (Device& d, const ActionSpec& a, int column)
{
    if (! isContinuous (a.action))
        return std::nullopt;
    auto track = a.action == Action::deviceKnob ? trackFor (d, selectedTrackSpec(), 0) : usesRing (a.action) ? ringFor (a, column, 0) : trackFor (d, a, column);
    if (track == nullptr)
        return std::nullopt;
    SongMapping m;   // the same setting, said exactly
    m.track = track->isMaster() ? String ("master") : track->uid;
    if (a.action == Action::volume || a.action == Action::loopVolume) m.target = "volume";
    else if (usesRing (a.action))     m.target = actionName (a.action);
    else if (a.action == Action::pan) m.target = "pan";
    else if (a.action == Action::send)
    {
        if (edit.buses.empty() || ! track->holdsClips())
            return std::nullopt;
        const int n = (int) edit.buses.size();
        const int which = a.send > 0 ? a.send - 1 : d.sendIndex % n;
        if (which >= n)
            return std::nullopt;
        m.target = "send";
        m.bus = edit.buses[(size_t) which]->uid;
    }
    else   // deviceKnob
    {
        if (track->plugins.empty())
            return std::nullopt;
        auto slot = track->plugins[(size_t) (d.deviceIndex % (int) track->plugins.size())];
        const auto params = Edit::automatableParameters (*slot);
        if (a.knob < 1 || a.knob > (int) params.size())
            return std::nullopt;
        m.target = "param";
        m.plugin = slot->uid;
        m.param = Edit::parameterId (*params[(size_t) a.knob - 1]);
    }
    return levelFor (m);
}

std::optional<ControlSurfaces::Level> ControlSurfaces::levelFor (const SongMapping& m)
{
    auto track = edit.mappingTrack (m);
    if (track == nullptr)
        return std::nullopt;
    auto& t = *track;
    Level l;
    if (m.target == "volume")
    {
        l.key = "volume " + t.uid;
        l.get = [this, track] { return dbToFaderPos (edit.isAutomated (*track, AutoTarget::volume()) ? track->playedVolumeDb.load() : track->volumeDb.load()); };
        l.set = [this, track] (float v) { takeOver (edit, *track, AutoTarget::volume()); track->volumeDb = faderPosToDb (v); edit.adjusted(); };
        return l;
    }
    if (m.target == "pan")
    {
        l.key = "pan " + t.uid;
        l.get = [this, track] { return ((edit.isAutomated (*track, AutoTarget::pan()) ? track->playedPan.load() : track->pan.load()) + 1.0f) * 0.5f; };
        l.set = [this, track] (float v) { takeOver (edit, *track, AutoTarget::pan()); track->pan = jlimit (-1.0f, 1.0f, v * 2.0f - 1.0f); edit.adjusted(); };
        return l;
    }
    if (m.target == "send")
    {
        std::shared_ptr<Track> bus;
        for (auto& b : edit.buses)
            if (b->uid == m.bus)
                bus = b;
        if (bus == nullptr || ! t.holdsClips())
            return std::nullopt;
        const auto target = AutoTarget::send (bus->uid);
        l.key = "send " + t.uid + " " + bus->uid;
        l.get = [this, track, bus, target]
        {
            auto s = track->getSend (bus->id, false);
            return s == nullptr ? 0.0f : dbToFaderPos (edit.isAutomated (*track, target) ? s->playedDb.load() : s->levelDb.load());
        };
        l.set = [this, track, bus, target] (float v)
        {
            const bool fresh = track->getSend (bus->id, false) == nullptr;
            auto s = track->getSend (bus->id, true);
            takeOver (edit, *track, target);
            s->levelDb = faderPosToDb (v);
            if (fresh) edit.changed();   // a new send: the engine has to see it
            else       edit.adjusted();
        };
        return l;
    }
    if (m.isLoopKnob())
    {
        const auto action = parseAction (m.target);
        const auto* id = action ? loopKnobParam (*action) : nullptr;
        if (id == nullptr || ! t.isAudio())
            return std::nullopt;
        l.key = m.target + " " + t.uid;
        l.get = [track, id] { return Engine::loopKnob (*track, id); };
        l.set = [this, track, id] (float v) { engine.setLoopKnob (track, id, v); };   // (its effects come with the first turn)
        return l;
    }
    if (m.target == "param")
    {
        for (auto& slot : t.plugins)
            if (slot->uid == m.plugin)
                for (auto* p : Edit::automatableParameters (*slot))
                    if (Edit::parameterId (*p) == m.param)
                    {
                        const auto target = Edit::parameterTarget (*slot, *p);
                        l.key = "device " + t.uid + " " + slot->uid + " " + m.param;
                        // The slot keeps the parameter alive for as long as these are used (one message).
                        l.get = [p] { return p->getValue(); };
                        l.set = [this, track, p, target] (float v)
                        {
                            const bool automated = edit.isAutomated (*track, target);
                            p->beginChangeGesture();   // as turning its knob does (plug-in settings aren't undo steps)
                            p->setValueNotifyingHost (jlimit (0.0f, 1.0f, v));
                            p->endChangeGesture();
                            if (automated)
                                edit.overrideAutomation (*track, target);
                            edit.markDirty();
                        };
                        return l;
                    }
    }
    return std::nullopt;
}

void ControlSurfaces::move (Device& d, const ActionSpec& a, const Resolved& r, int value)
{
    if (auto level = levelFor (d, a, r.column))
        setLevel (d, r.index, r.control->kind, *level, value, r.control->lights.style != Lights::Style::level);
}

void ControlSurfaces::setLevel (Device& d, int pickupKey, Control::Kind kind, const Level& level, int value, bool pickUp)
{
    if (kind == Control::Kind::endless)
    {
        // Relative: 1..63 up, 65..127 down (two's complement), a step of 1/100 each.
        const int delta = value < 64 ? value : value - 128;
        level.set (jlimit (0.0f, 1.0f, level.get() + (float) delta / 100.0f));
        return;
    }

    // Absolute faders and knobs pick up: after the target changes (a box move, a mode, a song,
    // or the mouse moved it) a fader does nothing until it reaches or passes the current value.
    // One whose lights show the level (the Launchpad's LED faders) goes straight there.
    const float v = (float) value / 127.0f, now = level.get();
    auto& p = d.pickups[pickupKey];
    if (p.target != level.key)
    {
        p.target = level.key;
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
        p.picked = ! pickUp || close || crossed;
    }
    p.controllerValue = value;
    if (! p.picked)
        return;
    level.set (v);
    p.sentValue = level.get();
}

bool ControlSurfaces::applySongMapping (Device& d, const MidiMessage& m)
{
    if (edit.songMappings.empty() || ! (m.isNoteOnOrOff() || m.isController()))
        return false;
    const bool cc = m.isController();
    const int number = cc ? m.getControllerNumber() : m.getNoteNumber();
    for (size_t i = 0; i < edit.songMappings.size(); ++i)
    {
        const auto sm = edit.songMappings[i];   // a copy: setting a level can change the song
        if (sm.cc != cc || sm.channel != m.getChannel() || sm.number != number
            || ! (sm.controller == d.map->id || (sm.port.isNotEmpty() && sm.port == d.inputPort)))
            continue;
        const int value = cc ? m.getControllerValue() : (m.isNoteOn() ? m.getVelocity() : 0);
        if (sm.target == "loop_ring")
        {
            auto track = edit.mappingTrack (sm);
            ringButton (d, m, track != nullptr && track->looper ? track : nullptr);
            return true;
        }
        if (sm.kind == "button")
        {
            if (value == 0)
                return true;   // let go
            auto track = edit.mappingTrack (sm);
            if (track == nullptr)
                return true;
            if (const auto action = parseAction (sm.target); action && usesRing (*action) && ! isContinuous (*action))
                pressLoopButton (*action, *track);
            else if (sm.target == "mute")
            {
                takeOver (edit, *track, AutoTarget::mute());
                track->mute = ! track->mute.load();
                edit.touched();
            }
            else if (sm.target == "solo" && ! track->isMaster())
            {
                track->solo = ! track->solo.load();
                edit.touched();
            }
            else if (sm.target == "arm" && track->holdsClips())
            {
                track->arm = ! track->arm.load();
                edit.touched();
            }
            else if (auto level = levelFor (sm))   // a plug-in switch: on, or off
                level->set (level->get() >= 0.5f ? 0.0f : 1.0f);
            updateLights();
            return true;
        }
        if (auto level = levelFor (sm))
        {
            const auto kind = sm.kind == "endless" ? Control::Kind::endless : sm.kind == "fader" ? Control::Kind::fader : Control::Kind::knob;
            setLevel (d, -1 - (int) i, kind, *level, value, true);
        }
        return true;
    }
    return false;
}

//==============================================================================
LightState ControlSurfaces::lightState (const Device& d, const ActionSpec& a, int column, int row) const
{
    auto onIf = [] (bool b) { return b ? LightState::on : LightState::off; };
    switch (a.action)
    {
        case Action::launchSlot:
        case Action::deleteClip: case Action::duplicateClip: case Action::doubleClip: case Action::quantizeClip:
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
        case Action::setMode: case Action::holdMode:
        {
            const auto it = d.modes.find (a.group);
            return onIf (it != d.modes.end() && it->second == a.value);
        }
        case Action::selectSend:
        {
            // Each return in its colour; the one Send mode works on pulses.
            const int which = jmax (0, a.send - 1) + row + column, n = (int) edit.buses.size();
            if (! isPositiveAndBelow (which, n))
                return LightState::off;
            return d.sendIndex % n == which ? LightState::playing : LightState::clip;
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
        case Action::loopRing: case Action::loopUndo: case Action::loopRedo: case Action::loopStop: case Action::loopHalf: case Action::loopReverse:
        {
            auto t = ringFor (a, column, row);
            return t != nullptr ? ringLight (a.action, *t) : LightState::off;
        }
        case Action::looperLayout:      return onIf (d.looperLayout);
        case Action::loopVolume: case Action::loopFilter: case Action::loopEcho: case Action::loopSpace: case Action::loopFade:
            break;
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
            for (int col = 0; col < c.columns; ++col)
                for (int onPad = 0; onPad < c.rows; ++onPad)
                {
                    const auto& a = actionFor (d, c, onPad);
                    const int number = c.number + col * c.columnStep + onPad * c.rowStep;
                    const int row = actionRow (d, c, onPad);
                    int channel = c.lights.channel > 0 ? c.lights.channel : c.channel, value = 0;
                    if (c.lights.style == Lights::Style::level)
                    {
                        // A fader made of lights: show where its level is now.
                        const auto level = levelFor (d, a, col);
                        value = level ? jlimit (0, 127, roundToInt (level->get() * 127.0f)) : 0;
                        if (c.lights.colourChannel > 0)
                        {
                            // Its colour: the track's (the selected track's for a device knob); dark with no level.
                            auto t = a.action == Action::deviceKnob ? trackFor (d, selectedTrackSpec(), 0) : usesRing (a.action) ? ringFor (a, col, 0) : trackFor (d, a, col);
                            const int hue = level && t != nullptr ? jmax (1, apcPaletteIndex (t->colour)) : 0;
                            const auto key = std::make_pair (0xb0 | (c.lights.colourChannel - 1), number);
                            if (auto it = d.sent.find (key); it == d.sent.end() || it->second != hue)
                            {
                                d.sent[key] = hue;
                                sendTo (d, MidiMessage::controllerEvent (c.lights.colourChannel, number, hue));
                            }
                        }
                        const int status = (c.message == Control::Message::note ? 0x90 : 0xb0) | (channel - 1);
                        const auto key = std::make_pair (status, number);
                        if (auto it = d.sent.find (key); it != d.sent.end() && it->second == value)
                            continue;
                        d.sent[key] = value;
                        sendTo (d, c.message == Control::Message::note ? MidiMessage::noteOn (channel, number, (uint8) value)
                                                                       : MidiMessage::controllerEvent (channel, number, value));
                        continue;
                    }
                    auto state = lightState (d, a, col, row);
                    if (usesRing (a.action) && state == LightState::on && c.lights.style != Lights::Style::values)
                        state = LightState::clip;   // the buttons under a ring are in its colour too
                    bool flashFromDark = false;
                    if (c.lights.style == Lights::Style::apcRgb || c.lights.style == Lights::Style::launchpadRgb)
                    {
                        Colour colour = Colours::white;
                        if (a.action == Action::selectSend)
                        {
                            const int which = jmax (0, a.send - 1) + row + col;
                            if (isPositiveAndBelow (which, (int) edit.buses.size()))
                                colour = edit.buses[(size_t) which]->colour;
                        }
                        else if (usesRing (a.action))
                        {
                            if (auto ring = ringFor (a, col, row))
                                colour = ring->colour;
                        }
                        else if (auto t = usesTrack (a.action) ? trackFor (d, a, col) : nullptr)   // scene buttons, modes: white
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
            sendTo (d, (key.first & 0xf0) == 0x90 ? MidiMessage::noteOn ((key.first & 0x0f) + 1, key.second, (uint8) 0)
                                                  : MidiMessage::controllerEvent ((key.first & 0x0f) + 1, key.second, 0));
    d.sent.clear();
}
//==============================================================================
// Learn (docs/controllers.md)
namespace
{
    /** What a learned control is called in the map's list until you rename it. */
    String shortLabel (const ActionSpec& a)
    {
        auto words = [] (Action x)
        {
            const auto n = String (actionName (x)).replaceCharacter ('_', ' ');
            return n.substring (0, 1).toUpperCase() + n.substring (1);
        };
        auto track = [&]() -> String
        {
            switch (a.track.kind)
            {
                case TrackTarget::Kind::selected: return " (selected track)";
                case TrackTarget::Kind::master:   return " (master)";
                case TrackTarget::Kind::boxTrack: return " " + String (a.track.number);
                case TrackTarget::Kind::column:   return {};
            }
            return {};
        };
        switch (a.action)
        {
            case Action::launchSlot:  return "Pad " + String (a.track.number) + "-" + String (jmax (1, a.row));
            case Action::launchScene: return "Scene " + String (jmax (1, a.row));
            case Action::deviceKnob:  return "Device knob " + String (a.knob);
            case Action::loopRing:    return "Ring " + String (a.ring);
            case Action::loopUndo: case Action::loopRedo: case Action::loopStop: case Action::loopHalf: case Action::loopReverse:
            case Action::loopVolume: case Action::loopFilter: case Action::loopEcho: case Action::loopSpace: case Action::loopFade:
                return words (a.action) + " " + String (a.ring);
            case Action::send:        return "Send" + (a.send > 0 ? " " + String (a.send) : String()) + track();
            default: break;
        }
        return words (a.action) + (usesTrack (a.action) ? track() : String());
    }
}

Result ControlSurfaces::beginLearn (const String& port)
{
    if (userMaps == nullptr)
        return Result::fail ("Lathe has nowhere to keep maps of your own here.");
    if (! lastInputs.contains (port))
        return Result::fail ("\"" + port + "\" isn't plugged in.");
    String id;
    std::shared_ptr<const Map> current;
    for (auto& d : devices)
        if (d->inputPort == port && d->enabled)
            current = d->map;
    String said;
    if (current != nullptr && ! current->builtin)
        id = current->id;
    else
    {
        // A built-in map isn't changed: learning goes into a copy of it, which the port then uses.
        if (auto r = newUserMap (port, current != nullptr ? current->id : String(), {}, id); r.failed())
            return r;
        said = current != nullptr ? " (a copy of the built-in map, so the built-in one stays as it is)" : String (" (a new map)");
    }
    learning = {};
    learning.mapId = id;
    for (size_t i = 0; i < devices.size(); ++i)
        if (devices[i]->map->id == id && devices[i]->inputPort == port)
        {
            if (! devices[i]->enabled)
                setEnabled ((int) i, true);
            learning.device = (int) i;
        }
    if (learning.device < 0)
    {
        learning = {};
        return Result::fail ("Couldn't start learning on \"" + port + "\".");
    }
    letGoOfRings (*devices[(size_t) learning.device]);
    applyClaims();
    changed();
    if (onLearned)
        onLearned ("Learning into \"" + devices[(size_t) learning.device]->map->name + "\"" + said
                   + ". Click something in Lathe, then move a control on " + port + ".");
    return Result::ok();
}

void ControlSurfaces::setLearnTarget (const LearnTarget& t)
{
    if (learning.device < 0)
        return;
    learning.target = t;
    learning.lastHeard.reset();
    learning.values.clear();
    learning.toldToClick = false;
}

void ControlSurfaces::endLearn()
{
    if (learning.device < 0)
        return;
    learning = {};
    applyClaims();
    changed();
}

void ControlSurfaces::learnFrom (int device, const MidiMessage& m)
{
    const auto h = hear (m);
    if (! h)
        return;
    auto& d = *devices[(size_t) device];

    // More from the control learned just now: a fader moving, or an endless knob turning, which
    // shows itself after a few steps.
    if (learning.lastHeard && learning.lastHeard->message == h->message && learning.lastHeard->channel == h->channel
        && learning.lastHeard->number == h->number)
    {
        if (h->message != Control::Message::cc)
            return;
        learning.values.push_back (h->value);
        if (! looksEndless (learning.values))
            return;
        if (learning.songMapping)
        {
            for (auto sm : edit.songMappings)
                if (sm.sameControl ({ d.map->id, d.inputPort, {}, true, h->channel, h->number }) && (sm.kind == "fader" || sm.kind == "knob"))
                {
                    sm.kind = "endless";
                    edit.setSongMapping (sm);
                    edit.touched();
                    if (onLearned) onLearned (Edit::describeControl (sm) + " is an endless knob: it turns the setting up and down from where it is.");
                }
            return;
        }
        if (isPositiveAndBelow (learning.lastControl, (int) d.map->controls.size()))
        {
            const auto& c = d.map->controls[(size_t) learning.lastControl];
            if ((c.kind == Control::Kind::fader || c.kind == Control::Kind::knob) && c.message == Control::Message::cc && c.number == h->number
                && c.channel == h->channel)
            {
                Map map = *d.map;
                map.controls[(size_t) learning.lastControl].kind = Control::Kind::endless;
                const auto label = map.controls[(size_t) learning.lastControl].label;
                if (updateUserMap (map).wasOk() && onLearned)
                    onLearned ((label.isNotEmpty() ? label : String ("It")) + " is an endless knob: it turns things up and down from where they are.");
            }
        }
        return;
    }

    if (! learning.target)
    {
        if (! learning.toldToClick && onLearned)
            onLearned ("Click something in Lathe first (a slot, a fader, Play...), then move the control.");
        learning.toldToClick = true;
        return;
    }
    const auto target = *learning.target;
    learning.target.reset();   // one control per click
    learnInto (d.map->id, *h, target, false);
}

void ControlSurfaces::learnInto (const String& mapId, Heard h, LearnTarget target, bool replace)
{
    int device = -1;
    for (size_t i = 0; i < devices.size(); ++i)
        if (devices[i]->map->id == mapId)
            device = (int) i;
    if (device < 0)
        return;
    auto& d = *devices[(size_t) device];
    auto say = [this] (const String& text) { if (onLearned) onLearned (text); };
    const bool note = h.message == Control::Message::note;
    learning.lastHeard = h;
    learning.values = { h.value };

    // This song only: a song mapping, saved in the song (an undo step).
    if (target.songOnly && target.song)
    {
        SongMapping sm = *target.song;
        sm.controller = d.map->id;
        sm.port = d.inputPort;
        sm.controllerName = d.map->name;
        sm.cc = ! note;
        sm.channel = h.channel;
        sm.number = h.number;
        if (note && ! sm.isButtonTarget() && sm.target != "param")
        {
            say ("A pad or key can't set a level: move a fader or knob.");
            return;
        }
        sm.kind = sm.isButtonTarget() || note ? "button" : target.fader ? "fader" : "knob";
        int col = 0, row = 0;
        for (auto& c : d.map->controls)
            if (c.sends (h.message, h.channel, h.number, col, row) && c.label.isNotEmpty())
                sm.label = c.isGrid() ? c.label + " " + String (col + 1) + "-" + String (row + 1) : c.label;
        edit.setSongMapping (sm);
        edit.touched();
        learning.songMapping = true;
        applyClaims();
        say (Edit::describeControl (sm) + " now sets " + edit.describeTarget (sm) + ", in this song only.");
        return;
    }
    if (target.action.isNone())
    {
        say ("That can only be mapped for this song: click it again and pick \"This song only\".");
        return;
    }

    Control c;
    c.message = h.message;
    c.channel = h.channel;
    c.number = h.number;
    const bool level = isContinuous (target.action.action);
    if (level && note)
    {
        say ("A pad or key can't set a level: move a fader or knob.");
        return;
    }
    c.kind = level ? (target.fader ? Control::Kind::fader : Control::Kind::knob) : Control::Kind::button;
    c.action = target.action;
    c.label = shortLabel (target.action);

    Map map = *d.map;
    int existing = -1, col = 0, row = 0;
    for (size_t i = 0; i < map.controls.size(); ++i)
        if (map.controls[i].sends (c.message, c.channel, c.number, col, row))
            existing = (int) i;
    int last = learning.lastControl;
    if (existing >= 0)
    {
        const auto& e = map.controls[(size_t) existing];
        if (! e.isGrid() && e.action == c.action && e.kind == c.kind && ! e.hasShift && e.modeGroup.isEmpty())
        {
            learning.lastControl = existing;
            say (describeMessage (c) + " already does that.");
            return;
        }
        if (! replace)
        {
            const auto question = describeMessage (c) + " is already "
                                + (e.label.isNotEmpty() ? "\"" + e.label + "\"" : String ("mapped")) + ": "
                                + describeSpec (e.action, e.isGrid())
                                + (e.isGrid() ? " (it's one pad of a grid of " + String (e.columns * e.rows) + ", and the whole grid goes)" : String())
                                + ". Replace it with " + target.label + "?";
            if (! askReplace)
            {
                say (question.upToFirstOccurrenceOf (":", false, false) + ", so nothing changed.");
                return;
            }
            askReplace (question, [safe = WeakReference<ControlSurfaces> (this), mapId, h, target] (bool yes)
            {
                if (safe == nullptr)
                    return;
                if (yes)
                    safe->learnInto (mapId, h, target, true);
                else if (safe->onLearned)
                    safe->onLearned ("Kept it as it was.");
            });
            return;
        }
        map.controls.erase (map.controls.begin() + existing);
        if (last == existing)    last = -1;
        else if (last > existing) --last;
    }
    map.controls.push_back (c);
    int added = (int) map.controls.size() - 1;
    String said = describeMessage (c) + " now does: " + target.label + ".";

    // Grid fill: this and the control learned before it, if their numbers make a regular grid.
    if (isPositiveAndBelow (last, added))
    {
        Map without = map;
        without.controls.erase (without.controls.begin() + added);
        without.controls.erase (without.controls.begin() + last);
        if (auto grid = fillGrid (map.controls[(size_t) last], c, without))
        {
            without.controls.push_back (*grid);
            map = without;
            added = (int) map.controls.size() - 1;
            said = "Filled a grid: " + describeMessage (*grid) + ", " + describeSpec (grid->action, true) + ".";
        }
    }
    learning.lastControl = added;
    learning.songMapping = false;
    if (auto r = updateUserMap (map); r.failed())
    {
        say (r.getErrorMessage());
        return;
    }
    if (target.fader && level && ! usesRing (target.action.action))
        said << " A fader in Lathe maps by its place in the session box, not that one track.";
    say (said);
}
} // namespace lathe::control
