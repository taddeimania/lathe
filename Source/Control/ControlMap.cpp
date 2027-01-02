#include "ControlMap.h"
#include "../Devices/LoopEffects.h"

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
        { Action::deleteClip,        "delete_clip",         "Deletes the clip in a slot of the session box", false },
        { Action::duplicateClip,     "duplicate_clip",      "Copies a slot's clip into the next free slot below it", false },
        { Action::doubleClip,        "double_clip",         "Doubles a MIDI clip in a slot: twice as long, its notes played twice", false },
        { Action::quantizeClip,      "quantize_clip",       "Quantizes a MIDI clip's notes in a slot to 1/16 notes", false },
        { Action::volume,            "volume",              "A track's volume", true },
        { Action::pan,               "pan",                 "A track's pan", true },
        { Action::send,              "send",                "A track's send to a return", true },
        { Action::mute,              "mute",                "Mutes a track, or unmutes it", false },
        { Action::solo,              "solo",                "Solos a track, or unsolos it", false },
        { Action::arm,               "arm",                 "Arms a track for recording, or disarms it", false },
        { Action::select,            "select",              "Selects a track", false },
        { Action::deviceKnob,        "device_knob",         "A knob (1 to 8) of the selected track's chosen device", true },
        { Action::selectSend,        "select_send",         "Picks the return that Send mode works on", false },
        { Action::shift,             "shift",               "Shift: held, other controls do their Shift action", false },
        { Action::setMode,           "set_mode",            "Picks what a group of controls does (a mode)", false },
        { Action::holdMode,          "hold_mode",           "Picks a mode while held, and goes back when let go (Clear, Duplicate)", false },
        { Action::loopRing,          "loop_ring",           "A ring in the looper, as its button: tap, hold or double-tap", false },
        { Action::loopUndo,          "loop_undo",           "Takes the newest layer off a loop", false },
        { Action::loopRedo,          "loop_redo",           "Brings back a loop's layer", false },
        { Action::loopStop,          "loop_stop",           "Stops a loop", false },
        { Action::loopHalf,          "loop_half_speed",     "Plays a loop at half speed, or not", false },
        { Action::loopReverse,       "loop_reverse",        "Plays a loop backwards, or not", false },
        { Action::loopVolume,        "loop_volume",         "A ring's volume", true },
        { Action::loopFilter,        "loop_filter",         "A ring's Filter: darker to the left, thinner to the right", true },
        { Action::loopEcho,          "loop_echo",           "A ring's Echo", true },
        { Action::loopSpace,         "loop_space",          "A ring's Space", true },
        { Action::loopFade,          "loop_fade",           "A ring's Fade: how much older layers lose each time round while you add one", true },
        { Action::looperLayout,      "looper_layout",       "Turns the controller's Looper layout on or off: its pads are the rings", false },
        { Action::loopKeepScene,     "loop_keep_scene",     "Keeps what's playing as a new scene", false },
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

    const char* const kMapKeys[] = { "format", "id", "name", "ports", "modes", "controls", "hello", "goodbye", "mode_messages" };
}

const char* kindName (Control::Kind k) noexcept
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

std::optional<Control::Kind> parseKind (const String& text)
{
    const auto k = text.trim().toLowerCase();
    if (k == "button")  return Control::Kind::button;
    if (k == "fader")   return Control::Kind::fader;
    if (k == "knob")    return Control::Kind::knob;
    if (k == "endless" || k == "endless knob" || k == "encoder") return Control::Kind::endless;
    return std::nullopt;
}

String describeKind (Control::Kind k)
{
    return k == Control::Kind::endless ? String ("endless knob") : String (kindName (k));
}

bool Control::sends (Message type, int ch, int n, int& column, int& row) const noexcept
{
    if (type != message || ch != channel)
        return false;
    for (int col = 0; col < columns; ++col)
        for (int r = 0; r < rows; ++r)
            if (numberAt (col, r) == n)
            {
                column = col;
                row = r;
                return true;
            }
    return false;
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
    return action == o.action && track == o.track && row == o.row && send == o.send && knob == o.knob && ring == o.ring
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
        for (auto& a : c.looper)
            fn (a);
        for (auto& [mode, a] : c.looperByMode)
            fn (a);
    }

}

bool usesTrack (Action a) noexcept
{
    return a == Action::launchSlot || a == Action::stopTrack || a == Action::volume || a == Action::pan || a == Action::send
        || a == Action::mute || a == Action::solo || a == Action::arm || a == Action::select || a == Action::deleteClip || a == Action::duplicateClip
        || a == Action::doubleClip || a == Action::quantizeClip;
}

bool usesRow (Action a) noexcept
{
    return a == Action::launchSlot || a == Action::launchScene || a == Action::deleteClip || a == Action::duplicateClip
        || a == Action::doubleClip || a == Action::quantizeClip;
}

bool usesRing (Action a) noexcept   { return a >= Action::loopRing && a <= Action::loopFade; }

const char* loopKnobParam (Action a) noexcept
{
    switch (a)
    {
        case Action::loopFilter: return devices::loopfx::kFilter;
        case Action::loopEcho:   return devices::loopfx::kEcho;
        case Action::loopSpace:  return devices::loopfx::kSpace;
        case Action::loopFade:   return devices::loopfx::kFade;
        default: return nullptr;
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
            else if (a.track.kind == TrackTarget::Kind::boxTrack)   // in a grid: where it starts
                n = jmax (n, a.track.number + c.columns - 1);
        });
    return n;
}

int Map::boxRows() const
{
    int n = 0;
    for (auto& c : controls)
        forEachAction (c, [&] (const ActionSpec& a)
        {
            if (! usesRow (a.action))
                return;
            n = jmax (n, a.row > 0 ? a.row + c.rows - 1 : c.rows);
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
    if (usesRing (a.action)) o->setProperty ("ring", a.ring);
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
            || ! readInt (o, "knob", 1, 8, out.knob, why, where) || ! readInt (o, "ring", 1, 8, out.ring, why, where) || ! readInt (o, "columns", -64, 64, out.columns, why, where)
            || ! readInt (o, "rows", -64, 64, out.rows, why, where))
            return Result::fail (why);
        out.group = o.getProperty ("group", {}).toString().trim();
        out.value = o.getProperty ("value", {}).toString().trim();
    }
    if ((out.action == Action::setMode || out.action == Action::holdMode) && (out.group.isEmpty() || out.value.isEmpty()))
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
        if (l.style == Lights::Style::level)
            o->setProperty ("style", "level");
        for (auto& [state, value] : l.values)
            o->setProperty (lightStateName (state), value);
        if (l.channel > 0)
            o->setProperty ("channel", l.channel);
        if (l.colourChannel > 0)
            o->setProperty ("colour_channel", l.colourChannel);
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
        else if (style == "level")   out.style = Lights::Style::level;
        else
        {
            why = where + ": lights style is \"values\", \"level\", \"apc_mk2_rgb\" or \"launchpad_rgb\", not \"" + style + "\".";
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
        return readInt (v, "channel", 1, 16, out.channel, why, where + " lights")
            && readInt (v, "colour_channel", 1, 16, out.colourChannel, why, where + " lights");
    }

    String describeControl (const Control& c, int index)
    {
        return (index >= 0 ? "control " + String (index + 1) : String ("the control")) + (c.label.isNotEmpty() ? " (" + c.label + ")" : String());
    }

    var bytesToVar (const std::vector<MemoryBlock>& list)
    {
        Array<var> a;
        for (auto& b : list)
            a.add (hexOf (b));
        return a;
    }

    bool bytesFromVar (const var& v, std::vector<MemoryBlock>& out, const String& key, String& why)
    {
        out.clear();
        if (v.isVoid())
            return true;
        auto* a = v.getArray();
        if (a == nullptr)
        {
            why = "\"" + key + "\" is a list of messages in hex (\"F0 47 7F F7\").";
            return false;
        }
        for (auto& item : *a)
        {
            MemoryBlock b;
            if (! parseHex (item.toString(), b))
            {
                why = "\"" + key + "\" holds bytes in hex (\"F0 47 7F F7\"), not \"" + item.toString() + "\".";
                return false;
            }
            out.push_back (b);
        }
        return true;
    }

    bool parseControlAt (const var& cv, const Map& m, int index, Control& c, String& why)
    {
        c = {};
        c.label = cv.getProperty ("label", {}).toString();
        const auto where = describeControl (c, index);
        if (! cv.isObject())
        {
            why = where + " isn't an object.";
            return false;
        }
        const auto midi = cv.getProperty ("midi", "note").toString().toLowerCase();
        if (midi == "note")    c.message = Control::Message::note;
        else if (midi == "cc") c.message = Control::Message::cc;
        else
        {
            why = where + ": \"midi\" is \"note\" or \"cc\", not \"" + midi + "\".";
            return false;
        }
        if (! readInt (cv, "channel", 1, 16, c.channel, why, where) || ! readInt (cv, "number", 0, 127, c.number, why, where)
            || ! readInt (cv, "columns", 1, 64, c.columns, why, where) || ! readInt (cv, "rows", 1, 64, c.rows, why, where)
            || ! readInt (cv, "column_step", -127, 127, c.columnStep, why, where) || ! readInt (cv, "row_step", -127, 127, c.rowStep, why, where))
            return false;
        if (! cv.hasProperty ("number"))
        {
            why = where + " has no \"number\" (the note or CC it sends).";
            return false;
        }
        const auto kindText = cv.getProperty ("kind", "button").toString();
        if (auto k = parseKind (kindText))
            c.kind = *k;
        else
        {
            why = where + ": \"kind\" is button, fader, knob or endless, not \"" + kindText + "\".";
            return false;
        }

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
            if ((a.action == Action::setMode || a.action == Action::holdMode) && m.modes.count (a.group) == 0)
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
            return false;
        c.hasShift = cv.hasProperty ("shift");
        c.modeGroup = cv.getProperty ("mode_group", {}).toString().trim();
        if (c.modeGroup.isNotEmpty())
        {
            if (m.modes.count (c.modeGroup) == 0)
            {
                why = where + ": the map has no mode group \"" + c.modeGroup + "\".";
                return false;
            }
            if (auto* by = cv["by_mode"].getDynamicObject())
                for (auto& p : by->getProperties())
                {
                    ActionSpec a;
                    if (! readAction (p.value, a, "in mode " + p.name.toString()))
                        return false;
                    c.byMode[p.name.toString()] = a;
                }
        }
        if (auto* rows = cv["looper"].getArray())
        {
            if (rows->isEmpty() || rows->size() > c.rows)
            {
                why = where + ": \"looper\" has an action for each of its " + String (c.rows) + (c.rows == 1 ? " row." : " rows.");
                return false;
            }
            for (auto& row : *rows)
                if (! readAction (row, c.looper.emplace_back(), "in the Looper layout"))
                    return false;
        }
        else if (cv.hasProperty ("looper") && ! readAction (cv["looper"], c.looper.emplace_back(), "in the Looper layout"))
            return false;
        if (auto* by = cv["looper_by_mode"].getDynamicObject())
        {
            if (c.modeGroup.isEmpty())
            {
                why = where + ": \"looper_by_mode\" needs a \"mode_group\".";
                return false;
            }
            for (auto& p : by->getProperties())
                if (! readAction (p.value, c.looperByMode[p.name.toString()], "in the Looper layout, mode " + p.name.toString()))
                    return false;
        }
        if (! lightsFromVar (cv["lights"], c.lights, why, where))
            return false;
        if (c.lights.style == Lights::Style::level && c.kind == Control::Kind::button)
        {
            why = where + ": \"level\" lights are for a fader or knob.";
            return false;
        }
        for (int col = 0; col < c.columns; ++col)
            for (int row = 0; row < c.rows; ++row)
                if (const int n = c.numberAt (col, row); n < 0 || n > 127)
                {
                    why = where + ": its grid runs past MIDI number 0 to 127 (" + String (n) + ").";
                    return false;
                }
        return true;
    }
}

var toVar (const Control& c)
{
    auto* co = new DynamicObject();
    var v (co);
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
    if (c.looper.size() == 1)
        co->setProperty ("looper", toVar (c.looper.front()));
    else if (! c.looper.empty())
    {
        Array<var> rows;
        for (auto& a : c.looper)
            rows.add (toVar (a));
        co->setProperty ("looper", rows);
    }
    if (! c.looperByMode.empty())
    {
        auto* by = new DynamicObject();
        for (auto& [mode, a] : c.looperByMode)
            by->setProperty (mode, toVar (a));
        co->setProperty ("looper_by_mode", var (by));
    }
    if (c.lights.style != Lights::Style::none)
        co->setProperty ("lights", lightsToVar (c.lights));
    return v;
}

bool parseControl (const var& v, const Map& m, Control& out, String& why)
{
    Control c;
    if (! parseControlAt (v, m, -1, c, why))
        return false;
    out = std::move (c);
    return true;
}

bool fitsInMap (const Control& c, const Map& m, int except, String& why)
{
    std::set<std::tuple<int, int, int>> taken;   // message, channel, number
    for (size_t i = 0; i < m.controls.size(); ++i)
        if ((int) i != except)
        {
            const auto& o = m.controls[i];
            for (int col = 0; col < o.columns; ++col)
                for (int row = 0; row < o.rows; ++row)
                    taken.insert ({ (int) o.message, o.channel, o.numberAt (col, row) });
        }
    std::set<int> mine;
    for (int col = 0; col < c.columns; ++col)
        for (int row = 0; row < c.rows; ++row)
        {
            const int n = c.numberAt (col, row);
            if (n < 0 || n > 127)
            {
                why = "its grid runs past MIDI number 0 to 127 (" + String (n) + ").";
                return false;
            }
            if (taken.count ({ (int) c.message, c.channel, n }) || ! mine.insert (n).second)
            {
                why = String (c.message == Control::Message::note ? "note " : "CC ") + String (n) + " on channel " + String (c.channel)
                    + " is already another control's.";
                return false;
            }
        }
    return true;
}

String describeMessage (const Control& c)
{
    const String what = c.message == Control::Message::note ? "note" : "CC";
    if (! c.isGrid())
        return what + " " + String (c.number) + ", channel " + String (c.channel);
    const int last = c.numberAt (c.columns - 1, c.rows - 1);
    return what + (c.message == Control::Message::note ? "s " : "s ") + String (c.number) + " to " + String (last) + ", channel "
         + String (c.channel) + " (" + String (c.columns) + " x " + String (c.rows) + ")";
}

String describeSpec (const ActionSpec& a, bool grid)
{
    auto trackWords = [&]() -> String
    {
        switch (a.track.kind)
        {
            case TrackTarget::Kind::column:   return grid ? "each one's own track in the session box" : "track 1 in the session box";
            case TrackTarget::Kind::boxTrack: return grid ? "tracks from " + String (a.track.number) + " in the session box"
                                                          : "track " + String (a.track.number) + " in the session box";
            case TrackTarget::Kind::selected: return "the selected track";
            case TrackTarget::Kind::master:   return "the master";
        }
        return {};
    };
    auto rowWords = [&]() -> String
    {
        if (a.row > 0)
            return grid ? "rows from " + String (a.row) : "row " + String (a.row);
        return grid ? "each one's own row" : "row 1";
    };
    switch (a.action)
    {
        case Action::none:              return "nothing";
        case Action::launchSlot:        return "launch the clip at " + trackWords() + ", " + rowWords();
        case Action::launchScene:       return "launch " + rowWords() + " of the session box";
        case Action::stopTrack:         return "stop " + trackWords();
        case Action::volume:            return "volume of " + trackWords();
        case Action::pan:               return "pan of " + trackWords();
        case Action::send:              return (a.send > 0 ? "send " + String (a.send) : String ("the picked send")) + " of " + trackWords();
        case Action::mute:              return "mute " + trackWords();
        case Action::solo:              return "solo " + trackWords();
        case Action::arm:               return "arm " + trackWords();
        case Action::select:            return "select " + trackWords();
        case Action::deviceKnob:        return "knob " + String (a.knob) + " of the selected track's device";
        case Action::moveBox:
        {
            StringArray parts;
            if (a.columns != 0) parts.add (String (std::abs (a.columns)) + (std::abs (a.columns) == 1 ? " track " : " tracks ") + (a.columns > 0 ? "right" : "left"));
            if (a.rows != 0)    parts.add (String (std::abs (a.rows)) + (std::abs (a.rows) == 1 ? " scene " : " scenes ") + (a.rows > 0 ? "down" : "up"));
            return "move the session box " + parts.joinIntoString (" and ");
        }
        case Action::setMode:           return "mode \"" + a.group + "\": " + a.value;
        case Action::holdMode:          return "mode \"" + a.group + "\": " + a.value + " while held";
        case Action::deleteClip:        return "delete the clip at " + trackWords() + ", " + rowWords();
        case Action::duplicateClip:     return "duplicate the clip at " + trackWords() + ", " + rowWords();
        case Action::doubleClip:        return "double the clip at " + trackWords() + ", " + rowWords();
        case Action::quantizeClip:      return "quantize the clip at " + trackWords() + ", " + rowWords();
        case Action::selectSend:        return grid ? "pick the return (each one its own" + (a.send > 1 ? ", from " + String (a.send) : String()) + ")"
                                                    : "pick return " + String (jmax (1, a.send)) + " for Send mode";
        case Action::loopRing: case Action::loopUndo: case Action::loopRedo: case Action::loopStop: case Action::loopHalf: case Action::loopReverse:
        case Action::loopVolume: case Action::loopFilter: case Action::loopEcho: case Action::loopSpace: case Action::loopFade:
        {
            const auto which = grid ? "the looper's rings (each one its own" + (a.ring > 1 ? ", from " + String (a.ring) : String()) + ")" : "ring " + String (a.ring) + " in the looper";
            switch (a.action)
            {
                case Action::loopUndo:    return "undo a layer on " + which;
                case Action::loopRedo:    return "bring back a layer on " + which;
                case Action::loopStop:    return "stop " + which;
                case Action::loopHalf:    return "half speed on " + which;
                case Action::loopReverse: return "reverse " + which;
                case Action::loopVolume:  return "volume of " + which;
                case Action::loopFilter:  return "Filter on " + which;
                case Action::loopEcho:    return "Echo on " + which;
                case Action::loopSpace:   return "Space on " + which;
                case Action::loopFade:    return "Fade on " + which;
                default:                  return which + ": tap, hold or double-tap";
            }
        }
        case Action::play: case Action::stop: case Action::record: case Action::loop: case Action::metronome:
        case Action::tapTempo: case Action::undo: case Action::redo: case Action::stopAll: case Action::backToArrangement: case Action::shift:
        case Action::looperLayout: case Action::loopKeepScene:
            break;
    }
    return describeAction (a.action).toLowerCase();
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
    if (! m.modeMessages.empty())
    {
        auto* mm = new DynamicObject();
        for (auto& [group, values] : m.modeMessages)
        {
            auto* g = new DynamicObject();
            for (auto& [value, list] : values)
                g->setProperty (value, bytesToVar (list));
            mm->setProperty (group, var (g));
        }
        o->setProperty ("mode_messages", var (mm));
    }
    if (! m.hello.empty())   o->setProperty ("hello", bytesToVar (m.hello));
    if (! m.goodbye.empty()) o->setProperty ("goodbye", bytesToVar (m.goodbye));

    Array<var> controls;
    for (auto& c : m.controls)
        controls.add (toVar (c));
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
    if (m.id.isEmpty() || m.id.length() > 64 || ! m.id.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_"))
        return Result::fail ("Its \"id\" is letters, digits, - and _ (up to 64), not \"" + m.id + "\".");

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

    if (! bytesFromVar (json["hello"], m.hello, "hello", why) || ! bytesFromVar (json["goodbye"], m.goodbye, "goodbye", why))
        return Result::fail (why);
    if (auto* mm = json["mode_messages"].getDynamicObject())
        for (auto& g : mm->getProperties())
        {
            if (m.modes.count (g.name.toString()) == 0)
                return Result::fail ("\"mode_messages\" names a mode group the map hasn't got (\"" + g.name.toString() + "\").");
            if (auto* values = g.value.getDynamicObject())
                for (auto& val : values->getProperties())
                    if (! bytesFromVar (val.value, m.modeMessages[g.name.toString()][val.name.toString()], "mode_messages", why))
                        return Result::fail (why);
        }

    const auto* controls = json["controls"].getArray();
    if (controls == nullptr)
        return Result::fail ("It has no \"controls\" (a list, which may be empty).");

    for (int i = 0; i < controls->size(); ++i)
    {
        Control c;
        if (! parseControlAt (controls->getReference (i), m, i, c, why))
            return Result::fail (why);
        if (! fitsInMap (c, m, -1, why))
            return Result::fail (describeControl (c, i) + ": " + why);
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
