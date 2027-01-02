#include "Edit.h"

// Song mappings (docs/controllers.md): a controller's control tied to one exact setting in one
// song. The controller side (matching and applying) is in Control/ControlSurfaces.cpp.

namespace lathe
{
namespace
{
    const char* const kMappingKeys[] = { "controller", "port", "controllerName", "midi", "channel", "number", "kind", "label",
                                         "track", "target", "return", "plugin", "param", "paramName" };
}

const StringArray& SongMapping::targets()
{
    static const StringArray t { "volume", "pan", "mute", "solo", "arm", "send", "param",
                                 "loop_ring", "loop_undo", "loop_redo", "loop_stop", "loop_half_speed", "loop_reverse",
                                 "loop_filter", "loop_echo", "loop_space", "loop_fade" };
    return t;
}

var SongMapping::toVar() const
{
    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("controller", controller);
    if (port.isNotEmpty())           o->setProperty ("port", port);
    if (controllerName.isNotEmpty()) o->setProperty ("controllerName", controllerName);
    o->setProperty ("midi", cc ? "cc" : "note");
    o->setProperty ("channel", channel);
    o->setProperty ("number", number);
    o->setProperty ("kind", kind);
    if (label.isNotEmpty())          o->setProperty ("label", label);
    o->setProperty ("track", track);
    o->setProperty ("target", target);
    if (bus.isNotEmpty())            o->setProperty ("return", bus);
    if (plugin.isNotEmpty())         o->setProperty ("plugin", plugin);
    if (param.isNotEmpty())          o->setProperty ("param", param);
    if (paramName.isNotEmpty())      o->setProperty ("paramName", paramName);
    for (auto& e : extras)
        if (! o->hasProperty (e.name))
            o->setProperty (e.name, e.value);
    return var (o.get());
}

bool SongMapping::fromVar (const var& v, SongMapping& out, String& why)
{
    if (! v.isObject())
    {
        why = "a song mapping is an object.";
        return false;
    }
    SongMapping m;
    m.controller = v["controller"].toString().trim();
    m.port = v["port"].toString().trim();
    m.controllerName = v["controllerName"].toString();
    const auto midi = v.getProperty ("midi", "cc").toString().toLowerCase();
    if (midi != "cc" && midi != "note")
    {
        why = "\"midi\" is cc or note.";
        return false;
    }
    m.cc = midi == "cc";
    m.channel = (int) v.getProperty ("channel", 1);
    m.number = (int) v.getProperty ("number", -1);
    m.kind = v.getProperty ("kind", m.cc ? "knob" : "button").toString().toLowerCase();
    m.label = v["label"].toString();
    m.track = v["track"].toString().trim();
    m.target = v["target"].toString().trim().toLowerCase();
    m.bus = v["return"].toString().trim();
    m.plugin = v["plugin"].toString().trim();
    m.param = v["param"].toString().trim();
    m.paramName = v["paramName"].toString();
    if (m.controller.isEmpty() && m.port.isEmpty())
        why = "it names no controller.";
    else if (m.channel < 1 || m.channel > 16 || m.number < 0 || m.number > 127)
        why = "its channel (1-16) or number (0-127) is out of range.";
    else if (! StringArray { "button", "fader", "knob", "endless" }.contains (m.kind))
        why = "\"kind\" is button, fader, knob or endless.";
    else if (m.track.isEmpty() || ! targets().contains (m.target))
        why = "it needs a track and a target (" + targets().joinIntoString (", ") + ").";
    else if (m.target == "send" && m.bus.isEmpty())
        why = "a send needs its return.";
    else if (m.target == "param" && (m.plugin.isEmpty() || m.param.isEmpty()))
        why = "a plug-in parameter needs its plug-in and parameter.";
    else if (m.isButtonTarget() && m.kind != "button")
        why = m.target + " needs a button.";
    else if (! m.isButtonTarget() && m.target != "param" && m.kind == "button")
        why = "a level needs a fader or knob.";   // a plug-in parameter can be a button: it switches it
    if (why.isNotEmpty())
        return false;
    if (auto* o = v.getDynamicObject())
        for (auto& p : o->getProperties())
            if (std::find_if (std::begin (kMappingKeys), std::end (kMappingKeys), [&] (const char* k) { return p.name.toString() == k; })
                == std::end (kMappingKeys))
                m.extras.set (p.name, p.value);
    out = std::move (m);
    return true;
}

void Edit::setSongMapping (const SongMapping& m)
{
    for (auto& existing : songMappings)
        if (existing.sameControl (m))
        {
            existing = m;
            return;
        }
    songMappings.push_back (m);
}

bool Edit::clearSongMapping (const SongMapping& like)
{
    const auto before = songMappings.size();
    songMappings.erase (std::remove_if (songMappings.begin(), songMappings.end(), [&] (const SongMapping& m) { return m.sameControl (like); }),
                        songMappings.end());
    return songMappings.size() != before;
}

String Edit::describeControl (const SongMapping& m)
{
    const String what = m.label.isNotEmpty() ? m.label
                      : (m.cc ? "CC " : "Note ") + String (m.number) + ", channel " + String (m.channel);
    const auto who = m.controllerName.isNotEmpty() ? m.controllerName : m.controller.isNotEmpty() ? m.controller : m.port;
    return what + " on " + who;
}

std::shared_ptr<Track> Edit::mappingTrack (const SongMapping& m) const
{
    if (m.track == "master")
        return master;
    return findTrackByUid (m.track);
}

String Edit::describeTarget (const SongMapping& m) const
{
    auto t = mappingTrack (m);
    const String on = t == nullptr ? String ("(a deleted track)") : t->isMaster() ? String ("the master") : "\"" + t->name + "\"";
    if (m.target == "send")
    {
        String to = "a deleted return";
        for (auto& b : buses)
            if (b->uid == m.bus)
                to = "\"" + b->name + "\"";
        return on + " send to " + to;
    }
    if (m.target == "param")
    {
        String plug = "a removed plug-in", name = m.paramName.isNotEmpty() ? m.paramName : m.param;
        if (t != nullptr)
            for (auto& p : t->plugins)
                if (p->uid == m.plugin)
                {
                    plug = p->getName();
                    for (auto* param : automatableParameters (*p))
                        if (parameterId (*param) == m.param)
                            name = param->getName (64);
                }
        return on + " " + plug + ": " + name;
    }
    if (m.isLoopKnob())
        return on + "'s " + m.target.substring (5, 6).toUpperCase() + m.target.substring (6);
    if (m.isLoopTarget())
        return m.target == "loop_ring" ? on + "'s ring (tap, hold, double-tap)" : on + " " + m.target.fromFirstOccurrenceOf ("loop_", false, false).replaceCharacter ('_', ' ');
    return on + " " + m.target;
}
} // namespace lathe
