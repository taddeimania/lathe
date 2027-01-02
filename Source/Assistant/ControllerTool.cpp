#include "AssistantTools.h"
#include "AssistantShared.h"
#include "../Control/ControlSurfaces.h"

// The `controller_map` tool (docs/controllers.md): 1:1 with Settings > Control surfaces and the
// map's list. It lists the controllers plugged in, the maps (built in and yours) and the actions a
// control can run; reads, sets and clears a map's controls; picks a port's map; and reads, sets and
// clears the open song's song mappings. Learning needs hands on the controller, so the person does it.

namespace lathe::assistant
{
namespace
{
var obj()   { return var (new DynamicObject()); }
void set (var& o, const char* key, const var& value)   { o.getDynamicObject()->setProperty (key, value); }
String q (const String& s)   { return "\"" + s + "\""; }

var describeControls (const control::Map& m)
{
    using namespace control;
    Array<var> list;
    for (size_t i = 0; i < m.controls.size(); ++i)
    {
        const auto& c = m.controls[i];
        var o = obj();
        set (o, "index", (int) i + 1);
        if (c.label.isNotEmpty())
            set (o, "label", c.label);
        set (o, "midi", describeMessage (c));
        set (o, "kind", describeKind (c.kind));
        set (o, "does", describeSpec (c.action, c.isGrid()));
        if (c.hasShift)
            set (o, "with_shift", describeSpec (c.shift, c.isGrid()));
        if (c.modeGroup.isNotEmpty())
        {
            var by = obj();
            for (auto& [mode, a] : c.byMode)
                set (by, mode.toRawUTF8(), describeSpec (a, c.isGrid()));
            set (o, "mode_group", c.modeGroup);
            set (o, "by_mode", by);
        }
        if (! c.looper.empty())
        {
            Array<var> rows;
            for (auto& a : c.looper)
                rows.add (describeSpec (a, c.isGrid()));
            set (o, "in_looper_layout", rows.size() == 1 ? rows.getFirst() : var (rows));
            if (! c.looperByMode.empty())
            {
                var by = obj();
                for (auto& [mode, a] : c.looperByMode)
                    set (by, mode.toRawUTF8(), describeSpec (a, c.isGrid()));
                set (o, "in_looper_layout_by_mode", by);
            }
        }
        if (c.lights.style == Lights::Style::values)
        {
            var lights = obj();
            for (auto& [state, value] : c.lights.values)
                set (lights, lightStateName (state), value);
            set (o, "lights", lights);
        }
        else if (c.lights.style != Lights::Style::none)
            set (o, "lights", c.lights.style == Lights::Style::level ? "level" : "the controller's colours");
        list.add (o);
    }
    return list;
}
}

var Tools::controllerMap (const var& args, String& status)
{
    using namespace control;
    const auto action = args.getProperty ("action", "list").toString().trim().toLowerCase();
    if (action == "learn")
        return toolText ("Learning needs hands on the controller, so the person does it: Settings > Control surfaces > Map, then click "
                         "something in Lathe and move a control. You can set a control directly with set_control.", true);
    if (action == "song_mappings")
        return songMappingsAction (args, status);
    if (surfaces == nullptr)
        return toolText ("Control surfaces aren't available here.", true);

    // A map: by id or name; or the map of a port; or, with one controller using a map, that one.
    auto findMap = [this, &args] (String& error) -> std::shared_ptr<const Map>
    {
        const auto key = args.getProperty ("map", {}).toString().trim();
        if (key.isNotEmpty())
        {
            if (auto m = surfaces->findMap (key))
                return m;
            for (auto& m : surfaces->allMaps())
                if (m->name.equalsIgnoreCase (key))
                    return m;
            if (const auto id = surfaces->mapIdForPort (key); id.isNotEmpty())
                return surfaces->findMap (id);
            error = "No map called " + q (key) + ". controller_map list shows them.";
            return nullptr;
        }
        std::shared_ptr<const Map> only;
        int n = 0;
        for (int i = 0; i < surfaces->numDevices(); ++i)
            if (surfaces->getDevice (i).enabled)
            {
                only = surfaces->getDevice (i).map;
                ++n;
            }
        if (n == 1)
            return only;
        error = n == 0 ? "Say which map (\"map\": its id or name)." : "More than one controller has a map: say which with \"map\".";
        return nullptr;
    };
    auto mine = [] (const std::shared_ptr<const Map>& m, String& error)
    {
        if (m != nullptr && m->builtin)
            error = q (m->name) + " is built into Lathe, so it can't be changed. new_map with copy_of " + q (m->id) + " makes a copy of your own.";
        return error.isEmpty();
    };

    if (action == "list")
    {
        var o = obj();
        Array<var> controllers;
        for (auto& port : surfaces->controllerPorts())
        {
            var c = obj();
            set (c, "port", port);
            const auto id = surfaces->mapIdForPort (port);
            if (auto m = id.isNotEmpty() ? surfaces->findMap (id) : nullptr)
            {
                set (c, "map", m->id);
                set (c, "map_name", m->name + (m->builtin ? " (built in)" : " (yours)"));
            }
            else
                set (c, "map", "none");
            for (int i = 0; i < surfaces->numDevices(); ++i)
                if (const auto& d = surfaces->getDevice (i); d.inputPort == port && surfaces->hasLooperLayout (d))
                    set (c, "looper_layout", d.looperLayout);
            controllers.add (c);
        }
        set (o, "controllers", controllers);
        Array<var> maps;
        for (auto& m : surfaces->allMaps())
        {
            var mo = obj();
            set (mo, "id", m->id);
            set (mo, "name", m->name);
            set (mo, "built_in", m->builtin);
            set (mo, "controls", (int) m->controls.size());
            Array<var> ports;
            for (auto& p : m->inputPorts) ports.add (p);
            set (mo, "matches_ports", ports);
            maps.add (mo);
        }
        set (o, "maps", maps);
        if (auto* u = surfaces->getUserMaps())
        {
            set (o, "your_maps_folder", "Documents/Lathe/Controllers");
            Array<var> problems;
            for (auto& p : u->problems())
                problems.add (p.file.getFileName() + ": " + p.why);
            if (! problems.isEmpty())
                set (o, "files_not_read", problems);
        }
        Array<var> actions;
        for (auto a : allActions())
        {
            var ao = obj();
            set (ao, "name", actionName (a));
            set (ao, "does", describeAction (a));
            set (ao, "needs", isContinuous (a) ? "a fader or knob" : "a button");
            actions.add (ao);
        }
        set (o, "actions", actions);
        set (o, "light_states", "off, clip (has a clip), playing, queued, recording; also armed, on, blink");
        if (! edit.songMappings.empty())
            set (o, "song_mappings", (int) edit.songMappings.size());
        return toolText (JSON::toString (o, true, 4));
    }

    if (action == "looper_layout")
    {
        const bool on = ! args.hasProperty ("on") || (bool) args["on"];
        const auto which = args.getProperty ("map", args.getProperty ("port", {})).toString().trim();
        StringArray names;
        for (int i = 0; i < surfaces->numDevices(); ++i)
        {
            const auto& d = surfaces->getDevice (i);
            if (d.enabled && surfaces->hasLooperLayout (d)
                && (which.isEmpty() || d.map->id.equalsIgnoreCase (which) || d.map->name.equalsIgnoreCase (which) || d.inputPort == which))
            {
                surfaces->setLooperLayout (i, on);
                names.add (d.map->name);
            }
        }
        if (names.isEmpty())
            return toolText (which.isEmpty() ? String ("No controller that's plugged in has a Looper layout.") : q (which) + " isn't a plugged in controller with a Looper layout.", true);
        status = "AI assistant: turned the Looper layout " + String (on ? "on" : "off");
        return toolText ("The Looper layout is " + String (on ? "on" : "off") + " on " + names.joinIntoString (", ") + "."
                         + (on && edit.rings().empty() ? " It shows once the Looper has rings." : "") + " It changes again when the Looper comes on screen or goes.");
    }

    if (action == "assign")
    {
        const auto port = args.getProperty ("port", {}).toString().trim();
        if (! surfaces->controllerPorts().contains (port))
            return toolText ("No controller is plugged in on " + q (port) + ". controller_map list shows the ports.", true);
        const auto key = args.getProperty ("map", "none").toString().trim();
        String id;
        if (! key.equalsIgnoreCase ("none"))
        {
            String error;
            auto m = findMap (error);
            if (m == nullptr)
                return toolText (error, true);
            id = m->id;
        }
        surfaces->assignMap (port, id);
        status = "AI assistant: " + port + " uses " + (id.isEmpty() ? String ("no map") : id);
        return toolText (port + (id.isEmpty() ? String (" uses no map now: it's an ordinary MIDI input.") : " uses " + q (id) + " now.")
                         + " (As Settings > Control surfaces; kept on this computer, not in the song.)");
    }

    if (action == "new_map")
    {
        const auto port = args.getProperty ("port", {}).toString().trim();
        if (port.isNotEmpty() && ! surfaces->controllerPorts().contains (port))
            return toolText ("No controller is plugged in on " + q (port) + ".", true);
        String copyOf;
        if (args.hasProperty ("copy_of"))
        {
            auto from = surfaces->findMap (args["copy_of"].toString().trim());
            if (from == nullptr)
                return toolText ("No map called " + q (args["copy_of"].toString()) + " to copy.", true);
            copyOf = from->id;
        }
        const auto name = args.getProperty ("name", {}).toString().trim();
        if (port.isEmpty() && copyOf.isEmpty() && name.isEmpty())
            return toolText ("new_map needs a port (the controller it's for), a name, or copy_of.", true);
        String id;
        if (port.isEmpty() && copyOf.isEmpty())
        {
            // No controller yet: a map for a port of that name.
            if (auto r = surfaces->newUserMap ({}, {}, name, id); r.failed())
                return toolText (r.getErrorMessage(), true);
        }
        else if (auto r = surfaces->newUserMap (port, copyOf, name, id); r.failed())
            return toolText (r.getErrorMessage(), true);
        status = "AI assistant: started the controller map " + id;
        return toolText ("Started the map " + q (id) + (port.isNotEmpty() ? " for " + port + ", which uses it now" : String())
                         + ". Add controls with set_control. Saved in Documents/Lathe/Controllers (on this computer, not in the song).");
    }

    String error;
    auto map = findMap (error);
    if (map == nullptr)
        return toolText (error, true);

    if (action == "get")
    {
        var o = obj();
        set (o, "map", map->id);
        set (o, "name", map->name);
        set (o, "built_in", map->builtin);
        set (o, "controls", describeControls (*map));
        set (o, "file", toVar (*map));
        return toolText (JSON::toString (o, true, 4));
    }

    if (action == "delete_map")
    {
        if (! mine (map, error))
            return toolText (error, true);
        if (auto r = surfaces->removeUserMap (map->id); r.failed())
            return toolText (r.getErrorMessage(), true);
        status = "AI assistant: deleted the controller map " + map->id;
        return toolText ("Deleted " + q (map->name) + " (its file went to the bin).");
    }

    if (action == "set_control")
    {
        if (! mine (map, error))
            return toolText (error, true);
        Control c;
        String why;
        if (! parseControl (args["control"], *map, c, why))
            return toolText ("That control isn't right: " + why
                             + " A control is {\"midi\": \"cc\", \"channel\": 1, \"number\": 21, \"kind\": \"knob\", \"label\": \"Knob 1\", "
                               "\"action\": {\"do\": \"volume\", \"track\": 1}}, as in a map file (docs/controllers.md).", true);
        Map m = *map;
        int at = -1;
        if (args.hasProperty ("index"))
        {
            at = (int) args["index"] - 1;
            if (! isPositiveAndBelow (at, (int) m.controls.size()))
                return toolText ("There's no control " + args["index"].toString() + " (the map has " + String ((int) m.controls.size()) + ").", true);
        }
        // Another control on the same messages: asked about, as learning does.
        std::vector<int> clash;
        for (size_t i = 0; i < m.controls.size(); ++i)
            if ((int) i != at)
            {
                Map one;
                one.controls = { m.controls[i] };
                if (! fitsInMap (c, one, -1, why))
                    clash.push_back ((int) i);
            }
        if (! clash.empty() && ! (bool) args.getProperty ("replace", false))
        {
            const auto& e = m.controls[(size_t) clash.front()];
            return toolText ("Control " + String (clash.front() + 1) + (e.label.isNotEmpty() ? " (" + q (e.label) + ")" : String())
                             + " already uses " + describeMessage (c) + ": " + describeSpec (e.action, e.isGrid())
                             + ". Ask the person, then send it again with \"replace\": true to replace it.", true);
        }
        if (at >= 0)
            m.controls[(size_t) at] = c;
        else
            m.controls.push_back (c);
        for (auto it = clash.rbegin(); it != clash.rend(); ++it)
            m.controls.erase (m.controls.begin() + *it);
        if (auto r = surfaces->updateUserMap (m); r.failed())
            return toolText (r.getErrorMessage(), true);
        status = "AI assistant: mapped " + describeMessage (c) + " on " + map->name;
        return toolText (describeMessage (c) + " now does: " + describeSpec (c.action, c.isGrid())
                         + (clash.empty() ? String() : " (it replaced " + String ((int) clash.size()) + (clash.size() == 1 ? " control)" : " controls)"))
                         + ". Saved in " + q (map->name) + " (on this computer, not in the song, so not an undo step).");
    }

    if (action == "clear_control")
    {
        if (! mine (map, error))
            return toolText (error, true);
        Map m = *map;
        int at = -1;
        if (args.hasProperty ("index"))
            at = (int) args["index"] - 1;
        else if (args.hasProperty ("number"))
        {
            const auto type = args.getProperty ("midi", "cc").toString().equalsIgnoreCase ("note") ? Control::Message::note : Control::Message::cc;
            int col = 0, row = 0;
            for (size_t i = 0; i < m.controls.size(); ++i)
                if (m.controls[i].sends (type, (int) args.getProperty ("channel", 1), (int) args["number"], col, row))
                    at = (int) i;
        }
        if (! isPositiveAndBelow (at, (int) m.controls.size()))
            return toolText ("Say which control: \"index\" (get lists them) or \"midi\", \"channel\" and \"number\".", true);
        const auto gone = m.controls[(size_t) at];
        m.controls.erase (m.controls.begin() + at);
        if (auto r = surfaces->updateUserMap (m); r.failed())
            return toolText (r.getErrorMessage(), true);
        status = "AI assistant: cleared a control on " + map->name;
        return toolText ("Cleared " + (gone.label.isNotEmpty() ? q (gone.label) + " (" + describeMessage (gone) + ")" : describeMessage (gone))
                         + " from " + q (map->name) + ". It's an ordinary MIDI control again.");
    }

    return toolText ("action is list, get, set_control, clear_control, looper_layout, new_map, delete_map, assign or song_mappings.", true);
}

var Tools::songMappingsSummary() const
{
    Array<var> list;
    for (auto& m : edit.songMappings)
    {
        var o = obj();
        set (o, "control", Edit::describeControl (m));
        set (o, "controller", m.controller);
        set (o, "midi", m.cc ? "cc" : "note");
        set (o, "channel", m.channel);
        set (o, "number", m.number);
        set (o, "kind", m.kind);
        set (o, "sets", edit.describeTarget (m));
        if (surfaces != nullptr && surfaces->deviceForMapping (m) < 0)
            set (o, "connected", false);
        list.add (o);
    }
    return list;
}

var Tools::songMappingsAction (const var& args, String& status)
{
    const auto op = args.getProperty ("op", "get").toString().trim().toLowerCase();
    if (op == "get")
    {
        if (edit.songMappings.empty())
            return toolText ("This song has no song mappings. op set ties a controller's control to one exact setting in this song.");
        return toolText (JSON::toString (songMappingsSummary(), true, 4));
    }

    // The control: on a controller (a map's id or name, or a port), and its message.
    SongMapping m;
    const auto who = args.getProperty ("controller", {}).toString().trim();
    if (surfaces != nullptr)
    {
        for (int i = 0; i < surfaces->numDevices(); ++i)
        {
            const auto& d = surfaces->getDevice (i);
            if (who.isEmpty() ? surfaces->numDevices() == 1
                              : (d.map->id.equalsIgnoreCase (who) || d.map->name.equalsIgnoreCase (who) || d.inputPort == who))
            {
                m.controller = d.map->id;
                m.port = d.inputPort;
                m.controllerName = d.map->name;
            }
        }
    }
    if (m.controller.isEmpty() && who.isNotEmpty())
        m.controller = who;   // not plugged in now: kept by name
    m.cc = ! args.getProperty ("midi", "cc").toString().equalsIgnoreCase ("note");
    m.channel = (int) args.getProperty ("channel", 1);
    m.number = (int) args.getProperty ("number", -1);

    if (op == "clear")
    {
        if ((bool) args.getProperty ("all", false))
        {
            if (edit.songMappings.empty())
                return toolText ("This song has no song mappings.");
            edit.songMappings.clear();
            edit.labelNextStep ("Removed song mappings", true);
        }
        else
        {
            if (m.controller.isEmpty() || m.number < 0)
                return toolText ("Say which control: controller, midi, channel and number (op get lists them), or \"all\": true.", true);
            if (! edit.clearSongMapping (m))
                return toolText ("This song has no mapping for that control. op get lists them.", true);
            edit.labelNextStep ("Removed a song mapping", true);
        }
        edit.touched();
        edit.commitUndoStep();
        if (surfaces != nullptr)
            surfaces->songMappingsChanged();
        status = "AI assistant: removed a song mapping";
        return toolText ("Removed. The control does what its map says again (one undo step).");
    }
    if (op != "set")
        return toolText ("song_mappings op is get, set or clear.", true);

    if (m.controller.isEmpty())
        return toolText ("Say which controller (its map's id or name, or its port): controller_map list shows them.", true);
    auto track = findTrack (args.getProperty ("track", {}));
    if (track == nullptr)
        return toolText ("Say which track (its name or id; \"master\" for the master).", true);
    m.track = track->isMaster() ? String ("master") : track->uid;
    m.target = args.getProperty ("target", {}).toString().trim().toLowerCase();
    if (m.target == "plugin" || m.target == "parameter")
        m.target = "param";
    if (m.target == "send")
    {
        auto bus = findTrack (args.getProperty ("return", {}));
        if (bus == nullptr || ! bus->isBus())
            return toolText ("A send needs its \"return\" (the return track's name).", true);
        m.bus = bus->uid;
    }
    if (m.target == "param")
    {
        const auto plugName = args.getProperty ("plugin", {}).toString().trim();
        const auto paramName = args.getProperty ("param", {}).toString().trim();
        std::shared_ptr<PluginSlot> slot;
        for (auto& p : track->plugins)
            if (plugName.isEmpty() ? track->plugins.size() == 1 : p->getName().equalsIgnoreCase (plugName) || p->uid == plugName)
                slot = p;
        if (slot == nullptr)
            return toolText ("Say which plug-in on " + q (track->name) + " (\"plugin\": its name).", true);
        AudioProcessorParameter* found = nullptr;
        for (auto* p : Edit::automatableParameters (*slot))
            if (p->getName (64).equalsIgnoreCase (paramName) || Edit::parameterId (*p) == paramName)
                found = p;
        if (found == nullptr)
            return toolText (q (slot->getName()) + " has no parameter called " + q (paramName) + ". get_plugin_params lists them.", true);
        m.plugin = slot->uid;
        m.param = Edit::parameterId (*found);
        m.paramName = found->getName (64);
    }
    m.kind = args.getProperty ("kind", m.isButtonTarget() || ! m.cc ? "button" : "knob").toString().trim().toLowerCase();
    String why;
    SongMapping checked;
    if (! SongMapping::fromVar (m.toVar(), checked, why))
        return toolText ("That mapping isn't right: " + why, true);
    edit.setSongMapping (checked);
    const auto label = "Mapped " + Edit::describeControl (checked) + " in this song";
    edit.labelNextStep (label, true);
    edit.touched();
    edit.commitUndoStep();
    if (surfaces != nullptr)
        surfaces->songMappingsChanged();
    status = "AI assistant: " + label;
    return toolText (Edit::describeControl (checked) + " now sets " + edit.describeTarget (checked)
                     + ", in this song only: it wins over the map's action for that control while the song is open. Saved with the song (one undo step)."
                     + (surfaces != nullptr && surfaces->deviceForMapping (checked) < 0
                            ? " That controller isn't connected with a map now, so it works once it is." : String()));
}
} // namespace lathe::assistant
