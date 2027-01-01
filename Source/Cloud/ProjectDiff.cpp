#include "ProjectDiff.h"
#include "../Model/Edit.h"
#include "../Model/ChannelEq.h"

namespace lathe::cloud
{
namespace
{
const Array<var>& arrayOf (const var& v)
{
    static const Array<var> empty;
    if (auto* a = v.getArray())
        return *a;
    return empty;
}

bool same (const var& a, const var& b)
{
    return JSON::toString (a, true) == JSON::toString (b, true);
}

bool near (double a, double b, double tolerance = 0.01)
{
    return std::abs (a - b) <= tolerance;
}

String db (double v)
{
    if (v <= kSilenceDb + 0.01)
        return "-inf dB";
    return (v > 0.0 ? "+" : "") + String (v, 1) + " dB";
}

String panText (double p)
{
    const int v = roundToInt (p * 50.0);
    return v == 0 ? String ("C") : String (std::abs (v)) + (v < 0 ? "L" : "R");
}

String hz (double f)
{
    return f >= 1000.0 ? String (f / 1000.0, f >= 10000.0 ? 1 : 2) + " kHz" : String (roundToInt (f)) + " Hz";
}

String quoted (const String& s)
{
    return "\"" + s + "\"";
}

String describeOutput (const var& o, const std::map<int, String>& returnNames)
{
    const auto kind = o["kind"].toString();
    if (kind == "return")
    {
        auto it = returnNames.find ((int) o["return"]);
        return it != returnNames.end() ? it->second : String ("a return");
    }
    if (kind == "hardware")
        return "Out " + String ((int) o["channel"] + 1) + ((bool) o["stereo"] ? "/" + String ((int) o["channel"] + 2) : String());
    return "Master";
}

void diffEq (const var& a, const var& b, StringArray& changes, const var& pluginsAfter = {})
{
    if (same (a, b))
        return;
    if ((bool) a["on"] != (bool) b["on"])
        changes.add (String ("EQ ") + ((bool) b["on"] ? "on" : "off"));
    const int posA = a.hasProperty ("position") ? (int) a["position"] : -1;
    const int posB = b.hasProperty ("position") ? (int) b["position"] : -1;
    if (posA != posB)
    {
        String after = "plug-in " + String (posB);
        if (posB > 0 && posB <= arrayOf (pluginsAfter).size())
            if (auto xml = parseXML (arrayOf (pluginsAfter)[posB - 1]["description"].toString()))
                if (auto n = xml->getStringAttribute ("name"); n.isNotEmpty())
                    after = n;
        changes.add (posB < 0 ? String ("EQ moved after the plug-ins")
                     : posB == 0 ? String ("EQ moved before the plug-ins")
                                 : "EQ moved after " + after);
    }

    const auto& ba = arrayOf (a["bands"]);
    const auto& bb = arrayOf (b["bands"]);
    for (int i = 0; i < bb.size(); ++i)
    {
        const var before = i < ba.size() ? ba[i] : var();
        const var& after = bb.getReference (i);
        if (same (before, after))
            continue;

        const auto name = ChannelEq::bandName (i);
        const bool isCut = i == 0 || i == ChannelEq::numBands - 1;
        if ((bool) before["on"] != (bool) after["on"])
        {
            changes.add ("EQ " + name + ((bool) after["on"] ? " on at " + hz ((double) after["freq"]) : String (" off")));
            continue;
        }
        String c = "EQ " + name + " " + hz ((double) after["freq"]);
        if (! isCut)
            c << " " << db ((double) after["gain"]);
        if (! near ((double) before["gain"], (double) after["gain"]) && ! isCut)
            c << " (was " << db ((double) before["gain"]) << ")";
        else if (! near ((double) before["freq"], (double) after["freq"], 0.5))
            c << " (was " << hz ((double) before["freq"]) << ")";
        else if (! near ((double) before["q"], (double) after["q"]))
            c << ", width Q " << String ((double) after["q"], 2);
        changes.add (c);
    }
}

void diffPluginParams (const String& name, const var& a, const var& b, StringArray& changes)
{
    StringArray moved;
    if (auto* objB = b.getDynamicObject())
    {
        for (auto& p : objB->getProperties())
        {
            const auto before = a[p.name].toString();
            const auto after = p.value.toString();
            if (before != after)
                moved.add (p.name.toString() + " " + (before.isNotEmpty() ? before + " -> " : String()) + after);
        }
    }
    if (moved.isEmpty())
    {
        changes.add (name + " settings changed");
        return;
    }
    String c = name + ": " + moved.joinIntoString (", ", 0, 4);
    if (moved.size() > 4)
        c << " (+" << (moved.size() - 4) << " more)";
    changes.add (c);
}

/** A sampler's pads (a plug-in's "samples"): which sample went on or came off which pad. A
    sampler with one sample (the Keys Sampler) says which sample it plays now. */
void diffSamples (const String& name, const var& a, const var& b, StringArray& changes, bool oneSample = false)
{
    auto byPad = [] (const var& list)
    {
        std::map<int, std::pair<String, String>> out;   // pad -> file name, hash
        for (auto& s : arrayOf (list))
            out[(int) s["pad"]] = { s["file"].toString().replaceCharacter ('\\', '/').fromLastOccurrenceOf ("/", false, false),
                                    s["hash"].toString() };
        return out;
    };
    const auto before = byPad (a), after = byPad (b);
    StringArray moved;
    std::set<int> pads;
    for (auto& [p, f] : before) pads.insert (p);
    for (auto& [p, f] : after)  pads.insert (p);
    for (const int p : pads)
    {
        const auto x = before.find (p), y = after.find (p);
        if (y == after.end())
            moved.add (oneSample ? String ("sample cleared") : "pad " + String (p) + " cleared");
        else if (x == before.end() || x->second.first != y->second.first
                 || (x->second.second.isNotEmpty() && y->second.second.isNotEmpty() && x->second.second != y->second.second))
        {
            // Already a bare file name; drop the extension as text (a File built from "/Snare.wav"
            // isn't absolute on Windows, and kept the slash).
            const auto& file = y->second.first;
            const auto bare = file.containsChar ('.') ? file.upToLastOccurrenceOf (".", false, false) : file;
            moved.add (oneSample ? "sample " + bare : bare + " on pad " + String (p));
        }
    }
    if (moved.isEmpty())
        return;
    String c = name + ": " + moved.joinIntoString (", ", 0, 4);
    if (moved.size() > 4)
        c << " (+" << (moved.size() - 4) << " more)";
    changes.add (c);
}

void diffPlugins (const var& a, const var& b, StringArray& changes)
{
    const auto& pa = arrayOf (a);
    const auto& pb = arrayOf (b);

    auto nameOf = [] (const var& p)
    {
        if (auto xml = parseXML (p["description"].toString()))
            if (auto n = xml->getStringAttribute ("name"); n.isNotEmpty())
                return n;
        return String ("Plug-in");
    };

    StringArray namesA, namesB;
    for (auto& p : pa) namesA.add (nameOf (p));
    for (auto& p : pb) namesB.add (nameOf (p));

    if (namesA == namesB)
    {
        for (int i = 0; i < pb.size(); ++i)
        {
            const auto& x = pa.getReference (i);
            const auto& y = pb.getReference (i);
            if ((bool) x["bypassed"] != (bool) y["bypassed"])
                changes.add (namesB[i] + ((bool) y["bypassed"] ? " bypassed" : " back on"));
            const int before = changes.size();
            diffSamples (namesB[i], x["samples"], y["samples"], changes, y["description"].toString().contains ("\"lathe:keyssampler\""));
            // A new sample isn't also "settings changed" unless a knob moved too.
            if (x["state"].toString() != y["state"].toString()
                && (changes.size() == before || JSON::toString (x["params"]) != JSON::toString (y["params"])))
                diffPluginParams (namesB[i], x["params"], y["params"], changes);
        }
        return;
    }

    StringArray added (namesB), removed (namesA);
    for (auto& n : namesA) { const int i = added.indexOf (n); if (i >= 0) added.remove (i); }
    for (auto& n : namesB) { const int i = removed.indexOf (n); if (i >= 0) removed.remove (i); }
    for (auto& n : added)   changes.add ("added " + n);
    for (auto& n : removed) changes.add ("removed " + n);
    if (added.isEmpty() && removed.isEmpty())
        changes.add ("plug-in order changed");
}

/** Two clips are the same if everything but where their audio lives matches. Audio is
    compared by hash when both know it, else by file name (each machine keeps its own copy). */
bool sameClip (const var& x, const var& y)
{
    auto normalised = [] (const var& c)
    {
        var copy = JSON::parse (JSON::toString (c, true));
        if (auto* o = copy.getDynamicObject())
        {
            o->removeProperty ("hash");
            o->setProperty ("file", c["file"].toString().replaceCharacter ('\\', '/').fromLastOccurrenceOf ("/", false, false));
        }
        if (auto* layers = copy["layers"].getArray())   // a loop's, the same way
            for (auto& l : *layers)
                if (auto* o = l.getDynamicObject())
                {
                    o->removeProperty ("hash");
                    o->setProperty ("file", l["file"].toString().replaceCharacter ('\\', '/').fromLastOccurrenceOf ("/", false, false));
                }
        return copy;
    };
    const auto hx = x["hash"].toString(), hy = y["hash"].toString();
    if (hx.isNotEmpty() && hy.isNotEmpty() && hx != hy)
        return false;
    if (x["layers"].size() != y["layers"].size())
        return false;
    for (int i = 0; i < x["layers"].size(); ++i)
        if (const auto a = x["layers"][i]["hash"].toString(), b = y["layers"][i]["hash"].toString(); a.isNotEmpty() && b.isNotEmpty() && a != b)
            return false;
    return same (normalised (x), normalised (y));
}

void diffClips (const var& a, const var& b, StringArray& changes)
{
    std::map<int, var> before, after;
    for (auto& c : arrayOf (a)) before[(int) c["id"]] = c;
    for (auto& c : arrayOf (b)) after[(int) c["id"]] = c;

    int added = 0, removed = 0, edited = 0;
    for (auto& [id, c] : after)
    {
        auto it = before.find (id);
        if (it == before.end())                 ++added;
        else if (! sameClip (it->second, c))    ++edited;
    }
    for (auto& [id, c] : before)
        if (after.count (id) == 0)
            ++removed;

    auto plural = [] (int n, const char* word) { return String (n) + " " + word + (n == 1 ? "" : "s"); };
    if (added > 0)   changes.add (plural (added, "new clip"));
    if (removed > 0) changes.add (plural (removed, "clip") + " removed");
    if (edited > 0)  changes.add (plural (edited, "clip") + " edited");
}

void diffSends (const var& a, const var& b, const std::map<int, String>& returnNames, StringArray& changes)
{
    std::map<int, var> before, after;
    for (auto& s : arrayOf (a)) before[(int) s["return"]] = s;
    for (auto& s : arrayOf (b)) after[(int) s["return"]] = s;

    for (auto& [id, s] : after)
    {
        const double levelBefore = before.count (id) ? (double) before[id]["level"] : (double) kSilenceDb;
        const double levelAfter = (double) s["level"];
        if (! near (levelBefore, levelAfter))
        {
            auto it = returnNames.find (id);
            changes.add ("send to " + (it != returnNames.end() ? it->second : String ("return")) + " "
                         + db (levelBefore) + " -> " + db (levelAfter));
        }
    }
}

} // namespace

/** What a lane drives, as a key: its kind and target, not the remembered name or steps. */
String laneKey (const var& target)
{
    const auto kind = target["kind"].toString();
    if (! StringArray { "volume", "pan", "mute", "send", "param" }.contains (kind))
        return JSON::toString (target, true);   // a newer Lathe's: all of it
    return target["kind"].toString() + "|" + target["bus"].toString() + "|" + target["plugin"].toString() + "|" + target["param"].toString();
}

namespace
{
/** What's said about a song's automation lanes: "volume automation added (bars 9-17, 6 points)",
    "pan automation changed in bars 12-14", "send to Verb automation removed". View state (which
    lanes show) and empty lanes don't count. */
struct DiffContext
{
    double beatsPerBar = 4.0;
    std::map<String, String> returnNamesByUid;
    std::map<String, String> sceneNames;   // the Launch view's scenes by uid: "scene 3 \"Chorus\""
};

/** The Launch view's clips on a track, slot by slot (by their scene's uid). */
void diffSlots (const var& a, const var& b, const DiffContext& dc, StringArray& changes)
{
    std::map<String, var> before, after;
    for (auto& sl : arrayOf (a)) before[sl["scene"].toString()] = sl["clip"];
    for (auto& sl : arrayOf (b)) after[sl["scene"].toString()] = sl["clip"];
    auto where = [&dc] (const String& uid)
    {
        auto it = dc.sceneNames.find (uid);
        return it != dc.sceneNames.end() ? it->second : String ("a removed scene");
    };
    StringArray added, removed, edited;
    for (auto& [uid, c] : after)
    {
        auto it = before.find (uid);
        if (it == before.end())                    added.add (where (uid));
        else if (! sameClip (it->second, c))       edited.add (where (uid));
    }
    for (auto& [uid, c] : before)
        if (after.count (uid) == 0)
            removed.add (where (uid));
    auto list = [] (const StringArray& w, const String& one, const String& many)
    {
        return w.size() <= 2 ? one + " in " + w.joinIntoString (" and ") : String (w.size()) + " " + many;
    };
    if (! added.isEmpty())   changes.add (list (added, "new launch clip", "new launch clips"));
    if (! removed.isEmpty()) changes.add (list (removed, "launch clip removed", "launch clips removed").replace ("launch clip removed in", "launch clip removed from"));
    if (! edited.isEmpty())  changes.add (list (edited, "launch clip changed", "launch clips changed"));
}

void diffAutomation (const var& a, const var& b, const DiffContext& dc, StringArray& changes,
                     const var& pluginsBefore = {}, const var& pluginsAfter = {})
{
    struct Lane { var data; String name; };
    auto lanesOf = [&] (const var& list, const var& plugins, const var& otherPlugins)
    {
        std::map<String, Lane> out;
        for (auto& l : arrayOf (list))
        {
            const auto target = l["target"];
            const auto kind = target["kind"].toString();
            const bool known = kind == "volume" || kind == "pan" || kind == "mute" || kind == "send" || kind == "param";
            if (known && arrayOf (l["points"]).isEmpty() && arrayOf (l["lfo"]).isEmpty())
                continue;
            String name = kind;
            if (kind == "send")
            {
                auto it = dc.returnNamesByUid.find (target["bus"].toString());
                name = "send to " + (it != dc.returnNamesByUid.end() ? it->second : String ("a return"));
            }
            else if (kind == "param")
            {
                // "Poly Synth › Cutoff": the plug-in by its tag (in this copy, or the other).
                String plugin;
                for (auto* list2 : { &plugins, &otherPlugins })
                    for (auto& p : arrayOf (*list2))
                        if (plugin.isEmpty() && p["uid"].toString() == target["plugin"].toString())
                            if (auto xml = parseXML (p["description"].toString()))
                                plugin = xml->getStringAttribute ("name");
                const auto param = target["name"].toString().isNotEmpty() ? target["name"].toString() : "parameter " + target["param"].toString();
                name = (plugin.isNotEmpty() ? plugin : String ("a removed plug-in")) + String::fromUTF8 (" \xe2\x80\xba ") + param;
            }
            else if (! known)
                name = "a newer Lathe's";
            out[laneKey (target)] = { l, name };
        }
        return out;
    };
    const auto before = lanesOf (a, pluginsBefore, pluginsAfter), after = lanesOf (b, pluginsAfter, pluginsBefore);

    auto bar = [&] (double beat) { return (int) std::floor (beat / dc.beatsPerBar + 1.0e-9) + 1; };
    auto bars = [&] (double from, double to)
    {
        const int x = bar (from), y = jmax (x, bar (to));
        return x == y ? "bar " + String (x) : "bars " + String (x) + "-" + String (y);
    };
    auto span = [] (const Array<var>& pts, double& lo, double& hi)
    {
        for (auto& p : pts)
            if (auto* pa = p.getArray(); pa != nullptr && ! pa->isEmpty())
            {
                lo = jmin (lo, (double) (*pa)[0]);
                hi = jmax (hi, (double) (*pa)[0]);
            }
    };

    for (auto& [key, lane] : after)
    {
        const auto& pts = arrayOf (lane.data["points"]);
        auto it = before.find (key);
        if (it == before.end())
        {
            double lo = 1.0e12, hi = -1.0e12;
            span (pts, lo, hi);
            changes.add (lane.name + " automation added" + (pts.isEmpty() ? String()
                         : " (" + bars (lo, hi) + ", " + String (pts.size()) + (pts.size() == 1 ? " point)" : " points)")));
            continue;
        }
        const auto& old = it->second.data;
        const bool onBefore = old.getProperty ("on", true), onAfter = lane.data.getProperty ("on", true);
        if (onBefore != onAfter)
            changes.add (lane.name + " automation turned " + (onAfter ? "on" : "off"));
        if (! same (old["points"], lane.data["points"]))
        {
            // Where it changed: the points only one side has.
            const auto& was = arrayOf (old["points"]);
            double lo = 1.0e12, hi = -1.0e12;
            Array<var> differ;
            for (auto& p : pts)  { bool found = false; for (auto& q : was) found = found || same (p, q); if (! found) differ.add (p); }
            for (auto& q : was)  { bool found = false; for (auto& p : pts) found = found || same (p, q); if (! found) differ.add (q); }
            span (differ, lo, hi);
            changes.add (lane.name + " automation changed" + (lo <= hi ? " in " + bars (lo, hi) : String()));
        }
        if (! same (old["lfo"], lane.data["lfo"]))
        {
            // Where: the regions only one side has, as they are on either side.
            const auto& was = arrayOf (old["lfo"]);
            const auto& now = arrayOf (lane.data["lfo"]);
            double lo = 1.0e12, hi = -1.0e12;
            auto mark = [&] (const Array<var>& from, const Array<var>& other)
            {
                for (auto& r : from)
                {
                    bool found = false;
                    for (auto& q : other) found = found || same (r, q);
                    if (! found)
                    {
                        lo = jmin (lo, (double) r["start"]);
                        hi = jmax (hi, (double) r["end"] - 1.0e-6);
                    }
                }
            };
            mark (now, was);
            mark (was, now);
            const String what = now.size() > was.size() ? " LFO added" : now.size() < was.size() ? " LFO removed" : " LFO changed";
            changes.add (lane.name + what + (lo <= hi ? " in " + bars (lo, hi) : String()));
        }
    }
    for (auto& [key, lane] : before)
        if (after.count (key) == 0)
            changes.add (lane.name + " automation removed");
}

/** Every channel (track, return, master) keyed by id, plus what kind it is. */
struct Channel { var data; String role; };

std::map<int, Channel> channelsOf (const var& project)
{
    std::map<int, Channel> out;
    for (auto& t : arrayOf (project["tracks"]))  out[(int) t["id"]] = { t, "track" };
    for (auto& t : arrayOf (project["returns"])) out[(int) t["id"]] = { t, "return" };
    if (project["master"].isObject())
        out[(int) project["master"]["id"]] = { project["master"], "master" };
    return out;
}

StringArray channelChanges (const var& a, const var& b, const std::map<int, String>& returnNames, const DiffContext& dc)
{
    StringArray c;
    if (a["name"].toString() != b["name"].toString())
        c.add ("renamed from " + quoted (a["name"].toString()));
    if (! near ((double) a["volume"], (double) b["volume"]))
        c.add ("fader " + db ((double) a["volume"]) + " -> " + db ((double) b["volume"]));
    if (! near ((double) a["pan"], (double) b["pan"]))
        c.add ("pan " + panText ((double) a["pan"]) + " -> " + panText ((double) b["pan"]));
    if ((bool) a["mute"] != (bool) b["mute"])
        c.add ((bool) b["mute"] ? "muted" : "unmuted");
    if ((bool) a["solo"] != (bool) b["solo"])
        c.add ((bool) b["solo"] ? "soloed" : "unsoloed");
    if (! same (a["input"], b["input"]))
        c.add ("input changed");
    if (! same (a["output"], b["output"]))
        c.add ("output -> " + describeOutput (b["output"], returnNames));
    if (a["midiChannel"] != b["midiChannel"] || a["midiOutput"] != b["midiOutput"] || a["midiInput"] != b["midiInput"]
        || a["midiInputChannel"] != b["midiInputChannel"])
        c.add ("MIDI routing changed");
    if (a["group"] != b["group"])
        c.add (b.hasProperty ("group") ? "moved to a group" : "left its group");
    if (a["colour"] != b["colour"])
        c.add ("new colour");
    diffSends (a["sends"], b["sends"], returnNames, c);
    diffEq (a["eq"], b["eq"], c, b["plugins"]);
    diffPlugins (a["plugins"], b["plugins"], c);
    diffClips (a["clips"], b["clips"], c);
    diffSlots (a["slots"], b["slots"], dc, c);
    if (a.hasProperty ("looper") != b.hasProperty ("looper"))
        c.add (b.hasProperty ("looper") ? "made a ring in the looper" : "no longer a ring in the looper");
    else if (! same (a["loopSetup"], b["loopSetup"]))
        c.add ("loop settings changed");
    diffAutomation (a["automation"], b["automation"], dc, c, a["plugins"], b["plugins"]);
    return c;
}
} // namespace

StringArray describeChanges (const var& before, const var& after)
{
    StringArray lines;
    if (! before.isObject())
    {
        lines.add ("First version: " + String (arrayOf (after["tracks"]).size()) + " tracks, "
                   + String (arrayOf (after["returns"]).size()) + " returns");
        return lines;
    }

    // --- song settings
    if (! near ((double) before["tempo"], (double) after["tempo"]))
        lines.add ("Tempo " + String ((double) before["tempo"], 1) + " -> " + String ((double) after["tempo"], 1) + " BPM");
    if (const auto a = automation::tempoLaneFromVar (before["tempoLane"]), b = automation::tempoLaneFromVar (after["tempoLane"]);
        a.points != b.points || (b.hasContent() && a.on != b.on))
    {
        double beatsPerBar = 4.0;
        for (auto* v : { &before, &after })
            if (const auto& sig = arrayOf ((*v)["timeSignature"]); sig.size() >= 2 && (int) sig[1] > 0)
                beatsPerBar = (int) sig[0] * 4.0 / (int) sig[1];
        lines.add (describeTempoStep (a, b, beatsPerBar));
    }
    if (! same (before["timeSignature"], after["timeSignature"]))
    {
        const auto& sig = arrayOf (after["timeSignature"]);
        if (sig.size() >= 2)
            lines.add ("Time signature -> " + String ((int) sig[0]) + "/" + String ((int) sig[1]));
        else
            lines.add ("Time signature changed");
    }
    if (! same (before["loop"], after["loop"]))
        lines.add ((bool) after["loop"]["enabled"] != (bool) before["loop"]["enabled"]
                       ? String ("Loop ") + ((bool) after["loop"]["enabled"] ? "on" : "off")
                       : String ("Loop region moved"));

    std::map<int, String> returnNames;
    for (auto& r : arrayOf (after["returns"]))  returnNames[(int) r["id"]] = r["name"].toString();
    for (auto& r : arrayOf (before["returns"])) returnNames.insert ({ (int) r["id"], r["name"].toString() });
    DiffContext dc;
    for (auto& r : arrayOf (after["returns"]))  dc.returnNamesByUid[r["uid"].toString()] = r["name"].toString();
    for (auto& r : arrayOf (before["returns"])) dc.returnNamesByUid.insert ({ r["uid"].toString(), r["name"].toString() });
    if (const auto& sig = arrayOf (after["timeSignature"]); sig.size() >= 2 && (int) sig[1] > 0)
        dc.beatsPerBar = (int) sig[0] * 4.0 / (int) sig[1];

    // --- the Launch view: launch quantize and scenes
    auto sceneLabel = [] (const var& sc, int row)
    {
        return "scene " + String (row + 1) + (sc["name"].toString().isNotEmpty() ? " " + quoted (sc["name"].toString()) : String());
    };
    for (int i = 0; i < arrayOf (before["scenes"]).size(); ++i)
        dc.sceneNames[arrayOf (before["scenes"])[i]["uid"].toString()] = sceneLabel (arrayOf (before["scenes"])[i], i);
    for (int i = 0; i < arrayOf (after["scenes"]).size(); ++i)
        dc.sceneNames[arrayOf (after["scenes"])[i]["uid"].toString()] = sceneLabel (arrayOf (after["scenes"])[i], i);
    if (before.getProperty ("launchQuantize", "1 bar") != after.getProperty ("launchQuantize", "1 bar"))
        lines.add ("Launch quantize -> " + after.getProperty ("launchQuantize", "1 bar").toString());
    if (! same (before["loops"], after["loops"]))
        lines.add ("Looper settings changed");
    if (! same (before["scenes"], after["scenes"]))
    {
        std::map<String, var> sa, sb;
        StringArray orderA, orderB;
        for (auto& sc : arrayOf (before["scenes"])) { sa[sc["uid"].toString()] = sc; orderA.add (sc["uid"].toString()); }
        for (auto& sc : arrayOf (after["scenes"]))  { sb[sc["uid"].toString()] = sc; orderB.add (sc["uid"].toString()); }
        int addedScenes = 0, removedScenes = 0;
        for (int i = 0; i < orderB.size(); ++i)
        {
            auto it = sa.find (orderB[i]);
            if (it == sa.end())
                ++addedScenes;
            else if (it->second["name"].toString() != sb[orderB[i]]["name"].toString())
                lines.add ("Scene " + String (i + 1) + " renamed " + quoted (sb[orderB[i]]["name"].toString()));
        }
        for (auto& uid : orderA)
            if (sb.count (uid) == 0)
                ++removedScenes;
        if (addedScenes > 0)
            lines.add ("+ " + String (addedScenes) + (addedScenes == 1 ? " scene" : " scenes"));
        if (removedScenes > 0)
            lines.add ("- " + String (removedScenes) + (removedScenes == 1 ? " scene" : " scenes") + " removed");
        StringArray keptA, keptB;
        for (auto& u : orderA) if (sb.count (u) > 0) keptA.add (u);
        for (auto& u : orderB) if (sa.count (u) > 0) keptB.add (u);
        if (keptA != keptB)
            lines.add ("Scene order changed");
    }

    // --- channels, in the new project's order, then removed ones
    const auto a = channelsOf (before), b = channelsOf (after);
    auto label = [] (const Channel& ch)
    {
        if (ch.role == "master") return String ("Master");
        return quoted (ch.data["name"].toString()) + (ch.role == "return" ? " (return)" : String());
    };

    std::vector<int> order;
    for (auto& t : arrayOf (after["tracks"]))  order.push_back ((int) t["id"]);
    for (auto& t : arrayOf (after["returns"])) order.push_back ((int) t["id"]);
    if (after["master"].isObject())            order.push_back ((int) after["master"]["id"]);

    for (int id : order)
    {
        const auto& ch = b.at (id);
        auto it = a.find (id);
        if (it == a.end())
        {
            String kind = ch.role == "return" ? "return" : ch.data["kind"].toString() + " track";
            lines.add ("+ " + quoted (ch.data["name"].toString()) + " (new " + kind + ")");
            continue;
        }
        const auto changes = channelChanges (it->second.data, ch.data, returnNames, dc);
        if (! changes.isEmpty())
            lines.add (label (ch) + ": " + changes.joinIntoString ("; "));
    }
    for (auto& [id, ch] : a)
        if (b.count (id) == 0)
            lines.add ("- " + label (ch) + " removed");

    // --- order, groups, monitor mixes
    auto ids = [] (const var& list)
    {
        Array<int> out;
        for (auto& t : arrayOf (list))
            out.add ((int) t["id"]);
        return out;
    };
    auto common = [] (Array<int> x, const Array<int>& keep)
    {
        x.removeIf ([&] (int v) { return ! keep.contains (v); });
        return x;
    };
    const auto oldOrder = ids (before["tracks"]), newOrder = ids (after["tracks"]);
    if (common (oldOrder, newOrder) != common (newOrder, oldOrder))
        lines.add ("Track order changed");

    if (! same (before["groups"], after["groups"]))
        lines.add ("Groups changed");

    std::map<int, var> cuesA, cuesB;
    for (auto& c : arrayOf (before["cues"])) cuesA[(int) c["id"]] = c;
    for (auto& c : arrayOf (after["cues"]))  cuesB[(int) c["id"]] = c;
    for (auto& [id, c] : cuesB)
    {
        auto it = cuesA.find (id);
        if (it == cuesA.end())                  lines.add ("+ Monitor mix " + quoted (c["name"].toString()));
        else if (! same (it->second, c))        lines.add ("Monitor mix " + quoted (c["name"].toString()) + " changed");
    }
    for (auto& [id, c] : cuesA)
        if (cuesB.count (id) == 0)
            lines.add ("- Monitor mix " + quoted (c["name"].toString()) + " removed");

    return lines;
}

String summariseChanges (const var& before, const var& after)
{
    const auto lines = describeChanges (before, after);
    return lines.isEmpty() ? String ("No changes") : lines.joinIntoString ("\n");
}
} // namespace lathe::cloud
