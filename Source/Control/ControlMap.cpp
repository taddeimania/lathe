#include "ControlMap.h"

namespace lathe::control
{
namespace
{
    struct ActionInfo { Action action; const char* name; const char* description; bool continuous; };
    const ActionInfo kActions[] = {
        { Action::none,              "none",                "Does nothing", false },
        { Action::play,              "play",                "Play, or stop if it's playing", false },
        { Action::stop,              "stop",                "Stop", false },
        { Action::record,            "record",              "Record on or off", false },
        { Action::loop,              "loop",                "The loop on or off", false },
        { Action::metronome,         "metronome",           "The metronome on or off", false },
        { Action::tapTempo,          "tap_tempo",           "Tap the tempo", false },
        { Action::undo,              "undo",                "Undo", false },
        { Action::redo,              "redo",                "Redo", false },
        { Action::launchSlot,        "launch_slot",         "Launches a clip in the session box (an empty slot stops the track, or records on an armed track)", false },
        { Action::launchScene,       "launch_scene",        "Launches a row of the session box", false },
        { Action::stopTrack,         "stop_track",          "Stops a track's launch clip", false },
        { Action::stopAll,           "stop_all",            "Stops every launch clip", false },
        { Action::backToArrangement, "back_to_arrangement", "Every track plays its arrangement again", false },
        { Action::moveBox,           "move_box",            "Moves the session box across tracks or down scenes", false },
        { Action::volume,            "volume",              "A track's volume", true },
        { Action::pan,               "pan",                 "A track's pan", true },
        { Action::send,              "send",                "A track's send to a return", true },
        { Action::mute,              "mute",                "Mutes a track, or unmutes it", false },
        { Action::solo,              "solo",                "Solos a track, or unsolos it", false },
        { Action::arm,               "arm",                 "Arms a track for recording, or disarms it", false },
        { Action::select,            "select",              "Selects a track", false },
        { Action::deviceKnob,        "device_knob",         "A knob (1 to 8) of the selected track's chosen device", true },
        { Action::shift,             "shift",               "Shift: held, other controls do their Shift action", false },
        { Action::setMode,           "set_mode",            "Picks what a group of controls does (a mode)", false },
    };

    const ActionInfo* infoFor (Action a)
    {
        for (auto& i : kActions)
            if (i.action == a)
                return &i;
        return nullptr;
    }

    const std::pair<LightState, const char*> kLightNames[] = {
        { LightState::off, "off" }, { LightState::armed, "armed" }, { LightState::clip, "clip" }, { LightState::playing, "playing" },
        { LightState::queued, "queued" }, { LightState::recording, "recording" }, { LightState::on, "on" }, { LightState::blink, "blink" },
    };

    const char* kindName (Control::Kind k)
    {
        switch (k)
        {
            case Control::Kind::button:  return "button";
            case Control::Kind::fader:   return "fader";
            case Control::Kind::knob:    return "knob";
            case Control::Kind::endless: return "endless";
        }
        return "button";
    }

    bool isWhole (const var& v)   { return v.isInt() || v.isInt64() || (v.isDouble() && (double) v == std::floor ((double) v)); }

    /** An integer property in a range, or its default when missing. False (with why) when it's there but wrong. */
    bool readInt (const var& o, const char* key, int lo, int hi, int& out, String& why, const String& where)
    {
        if (! o.hasProperty (key))
            return true;
        const auto v = o[key];
        if (! isWhole (v) || (int) v < lo || (int) v > hi)
        {
            why = where + ": \"" + key + "\" must be a whole number from " + String (lo) + " to " + String (hi) + ".";
            return false;
        }
        out = (int) v;
        return true;
    }

    String hexOf (const MemoryBlock& b)
    {
        String s;
        for (size_t i = 0; i < b.getSize(); ++i)
            s << (i > 0 ? " " : "") << String::toHexString ((int) static_cast<const uint8*> (b.getData())[i]).paddedLeft ('0', 2).toUpperCase();
        return s;
    }

    bool parseHex (const String& text, MemoryBlock& out)
    {
        out.reset();
        for (auto& tok : StringArray::fromTokens (text, " ,", ""))
        {
            if (tok.isEmpty())
                continue;
            if (tok.length() > 2 || ! tok.containsOnly ("0123456789abcdefABCDEF"))
                return false;
            const auto byte = (uint8) tok.getHexValue32();
            out.append (&byte, 1);
        }
        return out.getSize() > 0;
    }

    const char* const kMapKeys[] = { "format", "id", "name", "ports", "modes", "controls", "hello", "goodbye" };
}

//==============================================================================
const char* actionName (Action a) noexcept
{
    if (auto* i = infoFor (a))
        return i->name;
    return "none";
}

std::optional<Action> parseAction (const String& name)
{
    const auto n = name.trim().toLowerCase().replaceCharacter (' ', '_').replaceCharacter ('-', '_');
    for (auto& i : kActions)
        if (n == i.name)
            return i.action;
    return std::nullopt;
}

std::vector<Action> allActions()
{
    std::vector<Action> out;
    for (auto& i : kActions)
        if (i.action != Action::none)
            out.push_back (i.action);
    return out;
}

String describeAction (Action a)
{
    if (auto* i = infoFor (a))
        return i->description;
    return {};
}

bool isContinuous (Action a) noexcept
{
    if (auto* i = infoFor (a))
        return i->continuous;
    return false;
}

const char* lightStateName (LightState s) noexcept
{
    for (auto& [state, name] : kLightNames)
        if (state == s)
            return name;
    return "off";
}

bool ActionSpec::operator== (const ActionSpec& o) const
{
    return action == o.action && track == o.track && row == o.row && send == o.send && knob == o.knob
        && columns == o.columns && rows == o.rows && group == o.group && value == o.value;
}

int Lights::lightValue (LightState s) const
{
    if (auto it = values.find (s); it != values.end())
        return it->second;
    switch (s)
    {
        case LightState::off:       return 0;
        case LightState::armed:     return lightValue (LightState::off);
        case LightState::clip:      return lightValue (LightState::on);
        case LightState::playing:   return lightValue (LightState::on);
        case LightState::queued:    return lightValue (LightState::blink);
        case LightState::recording: return lightValue (LightState::on);
        case LightState::blink:     return lightValue (LightState::on);
        case LightState::on:        return 127;
    }
    return 0;
}

//==============================================================================
bool portMatches (const String& pattern, const String& portName)
{
    return portName.trim().matchesWildcard (pattern.trim(), true);
}

bool Map::matchesInput (const String& portName) const
{
    for (auto& p : inputPorts)
        if (portMatches (p, portName))
            return true;
    return false;
}

bool Map::matchesOutput (const String& portName) const
{
    for (auto& p : outputPorts)
        if (portMatches (p, portName))
            return true;
    return false;
}

namespace
{
    /** Every action a control can run (plain, Shift and per mode). */
    template <typename Fn>
    void forEachAction (const Control& c, Fn&& fn)
    {
        fn (c.action);
        fn (c.shift);
        for (auto& [mode, a] : c.byMode)
            fn (a);
    }

    bool usesTrack (Action a)
    {
        return a == Action::launchSlot || a == Action::stopTrack || a == Action::volume || a == Action::pan || a == Action::send
            || a == Action::mute || a == Action::solo || a == Action::arm || a == Action::select;
    }
}

int Map::boxColumns() const
{
    int n = 0;
    for (auto& c : controls)
        forEachAction (c, [&] (const ActionSpec& a)
        {
            if (! usesTrack (a.action))
                return;
            if (a.track.kind == TrackTarget::Kind::column)
                n = jmax (n, c.columns);
            else if (a.track.kind == TrackTarget::Kind::boxTrack)
                n = jmax (n, a.track.number);
        });
    return n;
}

int Map::boxRows() const
{
    int n = 0;
    for (auto& c : controls)
        forEachAction (c, [&] (const ActionSpec& a)
        {
            if (a.action != Action::launchSlot && a.action != Action::launchScene)
                return;
            n = jmax (n, a.row > 0 ? a.row : c.rows);
        });
    return n;
}

//==============================================================================
var toVar (const ActionSpec& a)
{
    if (a.isNone())
        return "none";
    auto* o = new DynamicObject();
    var v (o);
    o->setProperty ("do", actionName (a.action));
    if (usesTrack (a.action))
    {
        switch (a.track.kind)
        {
            case TrackTarget::Kind::column:   break;
            case TrackTarget::Kind::boxTrack: o->setProperty ("track", a.track.number); break;
            case TrackTarget::Kind::selected: o->setProperty ("track", "selected"); break;
            case TrackTarget::Kind::master:   o->setProperty ("track", "master"); break;
        }
    }
    if (a.row > 0)       o->setProperty ("row", a.row);
    if (a.send > 0)      o->setProperty ("send", a.send);
    if (a.action == Action::deviceKnob) o->setProperty ("knob", a.knob);
    if (a.columns != 0)  o->setProperty ("columns", a.columns);
    if (a.rows != 0)     o->setProperty ("rows", a.rows);
    if (a.group.isNotEmpty()) o->setProperty ("group", a.group);
    if (a.value.isNotEmpty()) o->setProperty ("value", a.value);
    if (o->getProperties().size() == 1)
        return actionName (a.action);   // just the name: "stop_all"
    return v;
}

Result parseActionSpec (const var& v, ActionSpec& out, String& why)
{
    out = {};
    const var o = v.isString() ? var() : v;
    const String name = v.isString() ? v.toString() : v.getProperty ("do", {}).toString();
    if (! v.isString() && ! v.isObject())
    {
        why = "an action is a name (\"stop_all\") or an object with \"do\".";
        return Result::fail (why);
    }
    const auto action = parseAction (name);
    if (! action)
    {
        why = name.isEmpty() ? String ("an action has no \"do\".") : "\"" + name + "\" isn't an action Lathe knows.";
        return Result::fail (why);
    }
    out.action = *action;
    const String where = "\"" + name + "\"";
    if (o.isObject())
    {
        if (o.hasProperty ("track"))
        {
            const auto t = o["track"];
            const auto text = t.toString().trim().toLowerCase();
            if (text == "selected")      out.track.kind = TrackTarget::Kind::selected;
            else if (text == "master")   out.track.kind = TrackTarget::Kind::master;
            else if (isWhole (t) && (int) t >= 1 && (int) t <= 64)
            {
                out.track.kind = TrackTarget::Kind::boxTrack;
                out.track.number = (int) t;
            }
            else
            {
                why = where + ": \"track\" is 1 to 64 (in the session box), \"selected\" or \"master\".";
                return Result::fail (why);
            }
            if (out.track.kind == TrackTarget::Kind::master && out.action != Action::volume && out.action != Action::pan
                && out.action != Action::mute && out.action != Action::select)
            {
                why = where + ": the master has no launch clips, sends, solo or arm.";
                return Result::fail (why);
            }
        }
        if (! readInt (o, "row", 1, 64, out.row, why, where) || ! readInt (o, "send", 1, 64, out.send, why, where)
            || ! readInt (o, "knob", 1, 8, out.knob, why, where) || ! readInt (o, "columns", -64, 64, out.columns, why, where)
            || ! readInt (o, "rows", -64, 64, out.rows, why, where))
            return Result::fail (why);
        out.group = o.getProperty ("group", {}).toString().trim();
        out.value = o.getProperty ("value", {}).toString().trim();
    }
    if (out.action == Action::setMode && (out.group.isEmpty() || out.value.isEmpty()))
    {
        why = where + " needs a \"group\" and a \"value\".";
        return Result::fail (why);
    }
    if (out.action == Action::moveBox && out.columns == 0 && out.rows == 0)
    {
        why = where + " needs \"columns\" or \"rows\" (how far to move).";
        return Result::fail (why);
    }
    return Result::ok();
}

//==============================================================================
namespace
{
    var lightsToVar (const Lights& l)
    {
        auto* o = new DynamicObject();
        var v (o);
        if (l.style == Lights::Style::apcRgb)
            o->setProperty ("style", "apc_mk2_rgb");
        if (l.style == Lights::Style::launchpadRgb)
            o->setProperty ("style", "launchpad_rgb");
        for (auto& [state, value] : l.values)
            o->setProperty (lightStateName (state), value);
        if (l.channel > 0)
            o->setProperty ("channel", l.channel);
        return v;
    }

    bool lightsFromVar (const var& v, Lights& out, String& why, const String& where)
    {
        out = {};
        if (v.isVoid())
            return true;
        if (! v.isObject())
        {
            why = where + ": \"lights\" is an object.";
            return false;
        }
        const auto style = v.getProperty ("style", "values").toString();
        if (style == "apc_mk2_rgb")  out.style = Lights::Style::apcRgb;
        else if (style == "launchpad_rgb") out.style = Lights::Style::launchpadRgb;
        else if (style == "values")  out.style = Lights::Style::values;
        else
        {
            why = where + ": lights style is \"values\", \"apc_mk2_rgb\" or \"launchpad_rgb\", not \"" + style + "\".";
            return false;
        }
        for (auto& [state, name] : kLightNames)
        {
            int value = -1;
            if (! readInt (v, name, 0, 127, value, why, where + " lights"))
                return false;
            if (value >= 0)
                out.values[state] = value;
        }
        return readInt (v, "channel", 1, 16, out.channel, why, where + " lights");
    }

    String describeControl (const Control& c, int index)
    {
        return "control " + String (index + 1) + (c.label.isNotEmpty() ? " (" + c.label + ")" : String());
    }
}

var toVar (const Map& m)
{
    auto* o = new DynamicObject();
    var v (o);
    o->setProperty ("format", m.format);
    o->setProperty ("id", m.id);
    o->setProperty ("name", m.name);
    auto* ports = new DynamicObject();
    Array<var> ins, outs;
    for (auto& p : m.inputPorts)  ins.add (p);
    for (auto& p : m.outputPorts) outs.add (p);
    ports->setProperty ("in", ins);
    ports->setProperty ("out", outs);
    o->setProperty ("ports", var (ports));
    if (! m.modes.empty())
    {
        auto* modes = new DynamicObject();
        for (auto& [group, start] : m.modes)
            modes->setProperty (group, start);
        o->setProperty ("modes", var (modes));
    }
    auto bytes = [] (const std::vector<MemoryBlock>& list)
    {
        Array<var> a;
        for (auto& b : list)
            a.add (hexOf (b));
        return a;
    };
    if (! m.hello.empty())   o->setProperty ("hello", bytes (m.hello));
    if (! m.goodbye.empty()) o->setProperty ("goodbye", bytes (m.goodbye));

    Array<var> controls;
    for (auto& c : m.controls)
    {
        auto* co = new DynamicObject();
        if (c.label.isNotEmpty())
            co->setProperty ("label", c.label);
        co->setProperty ("midi", c.message == Control::Message::note ? "note" : "cc");
        co->setProperty ("channel", c.channel);
        co->setProperty ("number", c.number);
        co->setProperty ("kind", kindName (c.kind));
        if (c.isGrid())
        {
            co->setProperty ("columns", c.columns);
            co->setProperty ("rows", c.rows);
            co->setProperty ("column_step", c.columnStep);
            co->setProperty ("row_step", c.rowStep);
        }
        co->setProperty ("action", toVar (c.action));
        if (c.hasShift)
            co->setProperty ("shift", toVar (c.shift));
        if (c.modeGroup.isNotEmpty())
        {
            co->setProperty ("mode_group", c.modeGroup);
            auto* by = new DynamicObject();
            for (auto& [mode, a] : c.byMode)
                by->setProperty (mode, toVar (a));
            co->setProperty ("by_mode", var (by));
        }
        if (c.lights.style != Lights::Style::none)
            co->setProperty ("lights", lightsToVar (c.lights));
        controls.add (var (co));
    }
    o->setProperty ("controls", controls);
    for (auto& e : m.extras)
        o->setProperty (e.name, e.value);
    return v;
}

Result parseMap (const String& jsonText, Map& out)
{
    var json;
    const auto r = JSON::parse (jsonText, json);
    if (r.failed())
        return Result::fail ("It isn't JSON: " + r.getErrorMessage());
    return parseMap (json, out);
}

Result parseMap (const var& json, Map& out)
{
    if (! json.isObject() || json.isArray())
        return Result::fail ("A controller map is a JSON object.");
    Map m;
    String why;
    if (! json.hasProperty ("format") || ! isWhole (json["format"]))
        return Result::fail ("It has no \"format\" number, so it isn't a Lathe controller map.");
    m.format = (int) json["format"];
    if (m.format > kMapFormat)
        return Result::fail ("It's from a newer Lathe (map format " + String (m.format) + "; this Lathe reads up to " + String (kMapFormat)
                             + "). Update Lathe to use it.");
    if (m.format < 1)
        return Result::fail ("Its format number (" + String (m.format) + ") isn't one Lathe ever wrote.");
    m.format = kMapFormat;
    m.name = json.getProperty ("name", {}).toString().trim();
    m.id = json.getProperty ("id", {}).toString().trim();
    if (m.name.isEmpty())
        return Result::fail ("It has no \"name\" (the controller's name).");
    if (m.id.isEmpty())
        m.id = m.name.toLowerCase().replaceCharacters (" _", "--").retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789-");

    const auto ports = json["ports"];
    auto readPorts = [&] (const var& list, StringArray& to)
    {
        if (auto* a = list.getArray())
            for (auto& p : *a)
                if (p.toString().trim().isNotEmpty())
                    to.add (p.toString().trim());
    };
    readPorts (ports["in"], m.inputPorts);
    readPorts (ports["out"], m.outputPorts);
    if (m.inputPorts.isEmpty())
        return Result::fail ("It names no MIDI input port to match (\"ports\": {\"in\": [...]}).");

    if (auto* modes = json["modes"].getDynamicObject())
        for (auto& p : modes->getProperties())
            if (p.name.toString().isNotEmpty() && p.value.toString().isNotEmpty())
                m.modes[p.name.toString()] = p.value.toString();

    for (auto [key, list] : { std::pair<const char*, std::vector<MemoryBlock>*> { "hello", &m.hello }, { "goodbye", &m.goodbye } })
        if (auto* a = json[key].getArray())
            for (auto& item : *a)
            {
                MemoryBlock b;
                if (! parseHex (item.toString(), b))
                    return Result::fail ("\"" + String (key) + "\" holds bytes in hex (\"F0 47 7F F7\"), not \"" + item.toString() + "\".");
                list->push_back (b);
            }

    const auto* controls = json["controls"].getArray();
    if (controls == nullptr || controls->isEmpty())
        return Result::fail ("It has no \"controls\".");

    std::set<std::tuple<int, int, int>> taken;   // message, channel, number
    for (int i = 0; i < controls->size(); ++i)
    {
        const auto& cv = controls->getReference (i);
        Control c;
        c.label = cv.getProperty ("label", {}).toString();
        const auto where = describeControl (c, i);
        if (! cv.isObject())
            return Result::fail (where + " isn't an object.");
        const auto midi = cv.getProperty ("midi", "note").toString().toLowerCase();
        if (midi == "note")    c.message = Control::Message::note;
        else if (midi == "cc") c.message = Control::Message::cc;
        else return Result::fail (where + ": \"midi\" is \"note\" or \"cc\", not \"" + midi + "\".");
        if (! readInt (cv, "channel", 1, 16, c.channel, why, where) || ! readInt (cv, "number", 0, 127, c.number, why, where)
            || ! readInt (cv, "columns", 1, 64, c.columns, why, where) || ! readInt (cv, "rows", 1, 64, c.rows, why, where)
            || ! readInt (cv, "column_step", -127, 127, c.columnStep, why, where) || ! readInt (cv, "row_step", -127, 127, c.rowStep, why, where))
            return Result::fail (why);
        if (! cv.hasProperty ("number"))
            return Result::fail (where + " has no \"number\" (the note or CC it sends).");
        const auto kind = cv.getProperty ("kind", "button").toString().toLowerCase();
        if (kind == "button")       c.kind = Control::Kind::button;
        else if (kind == "fader")   c.kind = Control::Kind::fader;
        else if (kind == "knob")    c.kind = Control::Kind::knob;
        else if (kind == "endless") c.kind = Control::Kind::endless;
        else return Result::fail (where + ": \"kind\" is button, fader, knob or endless, not \"" + kind + "\".");

        auto readAction = [&] (const var& v, ActionSpec& a, const String& what) -> bool
        {
            if (v.isVoid())
                return true;
            String w;
            if (parseActionSpec (v, a, w).failed())
            {
                why = where + " " + what + ": " + w;
                return false;
            }
            if (a.action == Action::setMode && m.modes.count (a.group) == 0)
            {
                why = where + " " + what + ": the map has no mode group \"" + a.group + "\" (\"modes\").";
                return false;
            }
            if (isContinuous (a.action) && c.kind == Control::Kind::button)
            {
                why = where + " " + what + ": \"" + actionName (a.action) + "\" sets a level, so it needs a fader or knob, not a button.";
                return false;
            }
            if (! isContinuous (a.action) && a.action != Action::none && c.kind != Control::Kind::button)
            {
                why = where + " " + what + ": \"" + actionName (a.action) + "\" is pressed, so it needs a button.";
                return false;
            }
            if (usesTrack (a.action) && a.track.kind == TrackTarget::Kind::column && c.columns <= 1 && ! c.isGrid())
                a.track = { TrackTarget::Kind::boxTrack, 1 };   // a lone control with no track: the box's first
            return true;
        };
        if (! readAction (cv["action"], c.action, "action") || ! readAction (cv["shift"], c.shift, "shift"))
            return Result::fail (why);
        c.hasShift = cv.hasProperty ("shift");
        c.modeGroup = cv.getProperty ("mode_group", {}).toString().trim();
        if (c.modeGroup.isNotEmpty())
        {
            if (m.modes.count (c.modeGroup) == 0)
                return Result::fail (where + ": the map has no mode group \"" + c.modeGroup + "\".");
            if (auto* by = cv["by_mode"].getDynamicObject())
                for (auto& p : by->getProperties())
                {
                    ActionSpec a;
                    if (! readAction (p.value, a, "in mode " + p.name.toString()))
                        return Result::fail (why);
                    c.byMode[p.name.toString()] = a;
                }
        }
        if (! lightsFromVar (cv["lights"], c.lights, why, where))
            return Result::fail (why);

        for (int col = 0; col < c.columns; ++col)
            for (int row = 0; row < c.rows; ++row)
            {
                const int n = c.number + col * c.columnStep + row * c.rowStep;
                if (n < 0 || n > 127)
                    return Result::fail (where + ": its grid runs past MIDI number 0 to 127 (" + String (n) + ").");
                if (! taken.insert ({ (int) c.message, c.channel, n }).second)
                    return Result::fail (where + ": " + String (c.message == Control::Message::note ? "note " : "CC ") + String (n)
                                         + " on channel " + String (c.channel) + " is already another control's.");
            }
        m.controls.push_back (std::move (c));
    }

    if (auto* o = json.getDynamicObject())
        for (auto& p : o->getProperties())
            if (std::find_if (std::begin (kMapKeys), std::end (kMapKeys), [&] (const char* k) { return p.name.toString() == k; }) == std::end (kMapKeys))
                m.extras.set (p.name, p.value);

    out = std::move (m);
    return Result::ok();
}
} // namespace lathe::control
