#include "Merge.h"
#include "ProjectDiff.h"
#include "../Model/Edit.h"

namespace lathe::cloud
{
namespace
{
using Conflicts = std::vector<MergeConflict>;
using Locate = std::function<DynamicObject* (var& project)>;   // finds the object a list lives in

var copyOf (const var& v)
{
    if (v.isVoid() || v.isUndefined())
        return {};
    if (! v.isObject() && ! v.isArray())
        return v;   // numbers, text, true/false: values already
    return JSON::parse (JSON::toString (v, true));
}

/** What a person would call the same: where a clip's audio lives on this machine, and the
    readable plug-in values (only there when the plug-in loaded), don't count. */
void canonicalise (var& v)
{
    if (auto* o = v.getDynamicObject())
    {
        if (o->hasProperty ("hash") && o->getProperty ("hash").toString().isNotEmpty())
            o->removeProperty ("file");
        if (o->hasProperty ("state"))
            o->removeProperty ("params");
        for (auto& p : o->getProperties())
        {
            var child = p.value;   // shares the object or array it holds, so changes reach it
            canonicalise (child);
        }
    }
    else if (auto* a = v.getArray())
    {
        for (auto& x : *a)
            canonicalise (x);
    }
}

String canonical (const var& v)
{
    if (v.isVoid() || v.isUndefined())
        return "<none>";
    auto c = copyOf (v);
    canonicalise (c);
    return JSON::toString (c, true);
}

bool same (const var& a, const var& b)
{
    return canonical (a) == canonical (b);
}

enum class Side { theirs, yours, conflict };

Side pick (const var& base, const var& yours, const var& theirs)
{
    if (same (yours, theirs) || same (yours, base))
        return Side::theirs;
    if (same (theirs, base))
        return Side::yours;
    return Side::conflict;
}

void setOrRemove (DynamicObject* o, const Identifier& key, const var& value)
{
    if (o == nullptr)
        return;
    if (value.isVoid() || value.isUndefined())
        o->removeProperty (key);
    else
        o->setProperty (key, copyOf (value));
}

var byId (const var& list, int id)
{
    if (auto* a = list.getArray())
        for (auto& x : *a)
            if ((int) x["id"] == id)
                return x;
    return {};
}

int indexOfId (const Array<var>& list, int id)
{
    for (int i = 0; i < list.size(); ++i)
        if ((int) list.getReference (i)["id"] == id)
            return i;
    return -1;
}

Array<int> idsIn (const var& list)
{
    Array<int> out;
    if (auto* a = list.getArray())
        for (auto& x : *a)
            out.add ((int) x["id"]);
    return out;
}

/** Puts item into list after the nearest item before it in `order` that's in the list. */
void insertInOrder (Array<var>& list, const Array<int>& order, const var& item)
{
    const int id = (int) item["id"];
    const int at = order.indexOf (id);
    if (at < 0 || at == order.size() - 1)
    {
        list.add (item);   // added at the end: stays at the end
        return;
    }
    for (int i = at - 1; i >= 0; --i)
    {
        const int idx = indexOfId (list, order[i]);
        if (idx >= 0)
        {
            list.insert (idx + 1, item);
            return;
        }
    }
    list.insert (0, item);
}

Array<var>* listIn (DynamicObject* container, const Identifier& key)
{
    if (container == nullptr)
        return nullptr;
    if (! container->hasProperty (key) || container->getProperty (key).getArray() == nullptr)
        container->setProperty (key, Array<var>());
    return container->getProperty (key).getArray();
}

//==============================================================================
// Ids: one counter makes tracks, returns, the master, clips, groups and monitor mixes, so
// two people adding things on their own computers can make the same id.

void collectIds (const var& p, std::set<int>& out)
{
    if (p["master"].isObject())
        out.insert ((int) p["master"]["id"]);
    for (auto* key : { "tracks", "returns" })
        if (auto* a = p[key].getArray())
            for (auto& t : *a)
            {
                out.insert ((int) t["id"]);
                if (auto* clips = t["clips"].getArray())
                    for (auto& c : *clips)
                        out.insert ((int) c["id"]);
                if (auto* slots = t["slots"].getArray())
                    for (auto& sl : *slots)
                        out.insert ((int) sl["clip"]["id"]);
            }
    for (auto* key : { "groups", "cues" })
        if (auto* a = p[key].getArray())
            for (auto& x : *a)
                out.insert ((int) x["id"]);
}

var renumberYours (const var& base, const var& yours, const var& theirs)
{
    std::set<int> b, y, t;
    collectIds (base, b);
    collectIds (yours, y);
    collectIds (theirs, t);
    int next = 1;
    for (auto* s : { &b, &y, &t })
        if (! s->empty())
            next = jmax (next, *s->rbegin() + 1);

    std::map<int, int> remap;
    for (int id : y)
        if (b.count (id) == 0 && t.count (id) > 0)
            remap[id] = next++;
    if (remap.empty())
        return yours;

    auto out = copyOf (yours);
    auto fix = [&remap] (const var& v, const char* key)
    {
        if (auto* o = v.getDynamicObject(); o != nullptr && o->hasProperty (key))
            if (auto it = remap.find ((int) o->getProperty (key)); it != remap.end())
                o->setProperty (key, it->second);
    };
    auto fixChannel = [&] (const var& c)
    {
        fix (c, "id");
        fix (c, "group");
        fix (c["input"], "track");
        fix (c["output"], "return");
        if (auto* sends = c["sends"].getArray())
            for (auto& s : *sends)
                fix (s, "return");
        if (auto* clips = c["clips"].getArray())
            for (auto& clip : *clips)
                fix (clip, "id");
        if (auto* slots = c["slots"].getArray())
            for (auto& sl : *slots)
                fix (sl["clip"], "id");
    };
    for (auto* key : { "tracks", "returns" })
        if (auto* a = out[key].getArray())
            for (auto& c : *a)
                fixChannel (c);
    fixChannel (out["master"]);
    if (auto* a = out["groups"].getArray())
        for (auto& g : *a)
            fix (g, "id"), fix (g, "bus");
    if (auto* a = out["cues"].getArray())
        for (auto& c : *a)
        {
            fix (c, "id");
            if (auto* levels = c["levels"].getArray())
                for (auto& l : *levels)
                    fix (l, "track");
        }
    return out;
}

//==============================================================================
// Words

String keyName (const String& key)
{
    static const std::map<String, String> names {
        { "volume", "fader" }, { "pan", "pan" }, { "mute", "mute" }, { "solo", "solo" }, { "name", "name" },
        { "colour", "colour" }, { "input", "input" }, { "output", "output" }, { "sends", "sends" }, { "eq", "EQ" },
        { "plugins", "plug-ins" }, { "group", "group" }, { "kind", "track type" }, { "midiInput", "MIDI input" }, { "midiInputChannel", "MIDI input channel" },
        { "midiOutput", "MIDI output" }, { "midiChannel", "MIDI channel" }, { "keys", "key changes" }, { "looper", "looper ring" }, { "loopSetup", "loop settings" } };
    auto it = names.find (key);
    return it != names.end() ? it->second : key;
}

String afterLabel (const String& line)
{
    // describeChanges writes '"Guitar": fader -8.0 dB -> -6.0 dB'; the label is already shown.
    return line.startsWithChar ('"') || line.startsWith ("Master:") ? line.fromFirstOccurrenceOf (": ", false, false) : line;
}

String wordsFor (const var& before, const var& after)
{
    StringArray lines;
    for (auto& l : describeChanges (before, after))
        lines.add (afterLabel (l));
    return lines.isEmpty() ? String ("changed it") : lines.joinIntoString ("; ");
}

var wrapChannel (const String& listKey, const var& channel)
{
    DynamicObject::Ptr p = new DynamicObject();
    if (listKey == "master")
        p->setProperty ("master", channel);
    else
        p->setProperty (listKey, Array<var> { channel });
    return var (p.get());
}

/** What one side did to a channel, compared with the base. */
String channelWords (const String& listKey, const var& base, const var& side, const String& onlyKey = {})
{
    if (! side.isObject())
        return "removed it";
    auto after = copyOf (side);
    if (onlyKey.isNotEmpty())
    {
        after = copyOf (base);
        setOrRemove (after.getDynamicObject(), onlyKey, side[Identifier (onlyKey)]);
    }
    return wordsFor (wrapChannel (listKey, base), wrapChannel (listKey, after));
}

String songWords (const var& base, const var& side, const String& key)
{
    DynamicObject::Ptr b = new DynamicObject(), a = new DynamicObject();
    b->setProperty (key, copyOf (base[Identifier (key)]));
    a->setProperty (key, copyOf (side[Identifier (key)]));
    if (key == "tempoLane")   // its words count in bars
        for (auto* o : { b.get(), a.get() })
            o->setProperty ("timeSignature", copyOf (base["timeSignature"]));
    if (side[Identifier (key)].isVoid())
        return "removed it";
    // The row is already labelled "Tempo": just the numbers.
    const auto words = wordsFor (var (b.get()), var (a.get()));
    if (key == "tempoLane" && words.startsWith ("Tempo changes: "))
        return words.substring (15);
    return (key == "tempo" || key == "tempoLane") && words.startsWith ("Tempo ") && ! words.startsWith ("Tempo change") ? words.substring (6) : words;
}

String channelLabel (const var& ch, const String& listKey)
{
    if (listKey == "master")
        return "Master";
    return "\"" + ch["name"].toString() + "\"" + (listKey == "returns" ? " (return)" : String());
}

String clipLabel (const var& clip)
{
    const auto name = clip["name"].toString();
    return name.isNotEmpty() ? "clip \"" + name + "\"" : String ("a clip");
}

//==============================================================================

class Merger
{
public:
    Merger (const var& b, const var& y, const var& t) : base (b), yours (y), theirs (t) {}

    MergeResult run()
    {
        MergeResult r;
        r.project = copyOf (theirs);
        auto* out = r.project.getDynamicObject();
        if (out == nullptr)
            return r;

        mergeSongSettings (*out);
        // The Launch view's scenes, one at a time by uid (a slot goes by its scene's uid too).
        mergeByKey (*out, "scenes", base["scenes"], yours["scenes"], theirs["scenes"],
                    [] (const var& sc) { return sc["uid"].toString(); },
                    [] (const var& sc) { return sc["name"].toString().isNotEmpty() ? "Scene \"" + sc["name"].toString() + "\"" : String ("A scene"); },
                    [] (var& p) { return p.getDynamicObject(); });
        mergeChannels (*out, "tracks");
        mergeChannels (*out, "returns");
        mergeMaster (*out);
        mergeWholeObjects (*out, "groups", [] (const var& g) { return "Group \"" + g["name"].toString() + "\""; });
        mergeWholeObjects (*out, "cues", [] (const var& c) { return "Monitor mix \"" + c["name"].toString() + "\""; });

        r.conflicts = std::move (conflicts);
        r.yoursChangedAnything = ! same (yours, base);
        return r;
    }

private:
    void conflict (const String& what, const String& y, const String& t, std::function<void (var&)> takeYours)
    {
        conflicts.push_back ({ what, y, t, std::move (takeYours) });
    }

    // --- tempo, time signature, loop...
    void mergeSongSettings (DynamicObject& out)
    {
        static const StringArray lists { "tracks", "returns", "master", "groups", "cues", "notes", "insertMarker", "scenes" };
        StringArray keys;
        for (auto* v : { &base, &yours, &theirs })
            if (auto* o = v->getDynamicObject())
                for (auto& p : o->getProperties())
                    if (! lists.contains (p.name.toString()))
                        keys.addIfNotAlreadyThere (p.name.toString());

        for (auto& key : keys)
        {
            const Identifier k (key);
            const auto side = pick (base[k], yours[k], theirs[k]);
            if (side == Side::conflict && (key == "version" || key == "needs"))
            {
                // Which file format each saved in isn't a choice: the newer one has it all.
                setOrRemove (&out, k, jmax ((int) yours[k], (int) theirs[k]));
                continue;
            }
            if (side == Side::yours || (side == Side::conflict && key == "loop"))   // the loop region is yours to keep
                setOrRemove (&out, k, yours[k]);
            else if (side == Side::conflict)
            {
                const auto mine = copyOf (yours[k]);
                conflict (key == "timeSignature" ? String ("Time signature") : key == "tempo" ? String ("Tempo") : key == "tempoLane" ? String ("Tempo changes") : key == "keys" ? String ("Key changes")
                                                : key == "launchQuantize" ? String ("Launch quantize") : key == "loops" ? String ("Looper settings") : key,
                          songWords (base, yours, key), songWords (base, theirs, key),
                          [k, mine] (var& p) { setOrRemove (p.getDynamicObject(), k, mine); });
            }
        }
    }

    // --- one channel present in all three: per setting, and per clip
    void mergeChannel (DynamicObject& out, const var& b, const var& y, const var& t, const String& listKey, Locate locate)
    {
        const auto label = channelLabel (t, listKey);
        StringArray keys;
        for (auto* v : { &b, &y, &t })
            if (auto* o = v->getDynamicObject())
                for (auto& p : o->getProperties())
                    keys.addIfNotAlreadyThere (p.name.toString());

        for (auto& key : keys)
        {
            if (key == "id")
                continue;
            const Identifier k (key);
            if (key == "clips")
            {
                mergeClips (out, b[k], y[k], t[k], label, locate);
                continue;
            }
            if (key == "slots")
            {
                mergeByKey (out, k, b[k], y[k], t[k],
                            [] (const var& sl) { return sl["scene"].toString(); },
                            [label] (const var& sl) { return label + ": launch clip \"" + sl["clip"]["name"].toString() + "\""; },
                            locate);
                continue;
            }
            if (key == "automation")
            {
                mergeLanes (out, b[k], y[k], t[k], label, locate, y, t);
                continue;
            }
            if (key == "showAutomation" || key == "noteEditor")
            {
                setOrRemove (&out, k, y[k]);   // which lanes you look at, and in which editor, is yours
                continue;
            }
            const auto side = pick (b[k], y[k], t[k]);
            // Record arm and monitoring are how you have your own computer set up.
            if (side == Side::yours || (side == Side::conflict && (key == "arm" || key == "monitor")))
                setOrRemove (&out, k, y[k]);
            else if (side == Side::conflict)
            {
                const auto mine = copyOf (y[k]);
                conflict (label + ": " + keyName (key), channelWords (listKey, b, y, key), channelWords (listKey, b, t, key),
                          [locate, k, mine] (var& p) { setOrRemove (locate (p), k, mine); });
            }
        }
    }

    /** Automation lanes, one at a time (by what they drive): a lane changed on one side takes
        that side's; changed differently on both, you choose. Which lanes show is yours. */
    void mergeLanes (DynamicObject& channel, const var& b, const var& y, const var& t, const String& label, Locate locate,
                     const var& channelY = {}, const var& channelT = {})
    {
        auto keyOf = [] (const var& lane) { return laneKey (lane["target"]); };
        auto content = [] (const var& lane)
        {
            if (! lane.isObject())
                return var();
            auto c = copyOf (lane);
            if (auto* o = c.getDynamicObject())
            {
                o->removeProperty ("shown");
                o->removeProperty ("height");
                // What a parameter lane remembers about its plug-in (names, steps) is a label,
                // not a change: a plug-in update can rename a knob.
                if (auto* to = o->getProperty ("target").getDynamicObject())
                    for (auto* key : { "name", "pluginName", "steps" })
                        to->removeProperty (key);
                if (auto* pts = o->getProperty ("points").getArray(); pts != nullptr && pts->isEmpty()
                    && o->getProperty ("lfo").size() == 0 && o->getProperty ("target")["kind"].toString() != "param")
                    return var();   // an empty lane is only a row someone opened
            }
            return c;
        };
        auto find = [&] (const var& list, const String& key) -> var
        {
            if (auto* a = list.getArray())
                for (auto& l : *a)
                    if (keyOf (l) == key)
                        return l;
            return {};
        };
        StringArray keys;
        for (auto* v : { &b, &y, &t })
            if (auto* a = v->getArray())
                for (auto& l : *a)
                    keys.addIfNotAlreadyThere (keyOf (l));

        Array<var> result;
        for (auto& key : keys)
        {
            const auto lb = find (b, key), ly = find (y, key), lt = find (t, key);
            const auto side = pick (content (lb), content (ly), content (lt));
            var chosen = side == Side::yours ? ly : lt;
            if (side == Side::conflict)
            {
                chosen = lt;
                const auto mine = copyOf (ly);
                const auto name = lt.isObject() ? lt : ly;
                auto words = [&] (const var& lane)
                {
                    if (! content (lane).isObject())
                        return String ("removed it");
                    const int n = lane["points"].size(), lfos = lane["lfo"].size();
                    return "drew " + String (n) + (n == 1 ? " point" : " points")
                           + (lfos > 0 ? String (", ") + String (lfos) + (lfos == 1 ? " LFO" : " LFOs") : String())
                           + (lane.getProperty ("on", true) ? String() : String (", turned off"));
                };
                String what = name["target"]["kind"].toString();
                if (what == "param")
                {
                    // "Poly Synth › Cutoff"
                    String plugin;
                    for (auto* ch : { &channelT, &channelY })
                        if (auto* arr = (*ch)["plugins"].getArray())
                            for (auto& p : *arr)
                                if (plugin.isEmpty() && p["uid"].toString() == name["target"]["plugin"].toString())
                                    if (auto xml = parseXML (p["description"].toString()))
                                        plugin = xml->getStringAttribute ("name");
                    what = (plugin.isNotEmpty() ? plugin : String ("a removed plug-in")) + String::fromUTF8 (" \xe2\x80\xba ")
                           + (name["target"]["name"].toString().isNotEmpty() ? name["target"]["name"].toString() : name["target"]["param"].toString());
                }
                conflict (label + ": " + what + " automation", words (ly), words (lt),
                          [locate, key, mine, keyOf] (var& p)
                          {
                              auto* ch = locate (p);
                              auto* list = listIn (ch, "automation");
                              if (list == nullptr)
                                  return;
                              for (int i = list->size(); --i >= 0;)
                                  if (keyOf ((*list)[i]) == key)
                                      list->remove (i);
                              if (mine.isObject())
                                  list->add (copyOf (mine));
                              // Your lane's LFO regions need the format that has them.
                              if (mine["lfo"].size() > 0)
                                  if (auto* po = p.getDynamicObject())
                                  {
                                      po->setProperty ("version", jmax ((int) p.getProperty ("version", 1), Edit::kLfoFormat));
                                      po->setProperty ("needs", jmax ((int) p.getProperty ("needs", 0), Edit::kLfoFormat));
                                  }
                          });
            }
            if (! chosen.isObject())
                continue;
            auto lane = copyOf (chosen);
            // How you look at it stays yours.
            if (ly.isObject())
                if (auto* o = lane.getDynamicObject())
                {
                    setOrRemove (o, "shown", ly["shown"]);
                    setOrRemove (o, "height", ly["height"]);
                }
            result.add (lane);
        }
        if (result.isEmpty())
            channel.removeProperty ("automation");
        else
            channel.setProperty ("automation", result);
    }

    void mergeClips (DynamicObject& channel, const var& b, const var& y, const var& t, const String& label, Locate locate)
    {
        auto* list = listIn (&channel, "clips");
        if (list == nullptr)
            return;
        const auto yourOrder = idsIn (y);
        std::set<int> ids;
        for (auto* v : { &b, &y, &t })
            for (int id : idsIn (*v))
                ids.insert (id);

        auto clipsOf = [locate] (var& p) { return listIn (locate (p), "clips"); };
        for (int id : ids)
        {
            const auto cb = byId (b, id), cy = byId (y, id), ct = byId (t, id);
            if (! cb.isObject())
            {
                if (cy.isObject() && ! ct.isObject())
                    insertInOrder (*list, yourOrder, copyOf (cy));   // a clip you made
                continue;
            }
            if (! cy.isObject() && ! ct.isObject())
                continue;
            if (! cy.isObject())   // you removed it
            {
                if (same (ct, cb))
                    list->remove (indexOfId (*list, id));
                else
                    conflict (label + ": " + clipLabel (ct), "removed it", "edited it",
                              [clipsOf, id] (var& p) { if (auto* l = clipsOf (p)) l->remove (indexOfId (*l, id)); });
                continue;
            }
            if (! ct.isObject())   // they removed it
            {
                if (! same (cy, cb))
                {
                    const auto mine = copyOf (cy);
                    conflict (label + ": " + clipLabel (cy), "edited it", "removed it",
                              [clipsOf, mine, yourOrder] (var& p) { if (auto* l = clipsOf (p)) insertInOrder (*l, yourOrder, mine); });
                }
                continue;
            }
            const auto side = pick (cb, cy, ct);
            if (side == Side::yours)
                list->set (indexOfId (*list, id), copyOf (cy));
            else if (side == Side::conflict)
            {
                const auto mine = copyOf (cy);
                conflict (label + ": " + clipLabel (ct), "edited it", "edited it too",
                          [clipsOf, id, mine] (var& p) { if (auto* l = clipsOf (p)) l->set (indexOfId (*l, id), mine); });
            }
        }
    }

    /** A list of objects that go by a string key (scenes by uid, slots by their scene's uid), each
        as a whole: changed on one side takes that side's; changed differently on both, you choose.
        Theirs' order, with what you added where you put it. */
    void mergeByKey (DynamicObject& container, const Identifier& key, const var& bl, const var& yl, const var& tl,
                     std::function<String (const var&)> keyOf, std::function<String (const var&)> label, Locate locate)
    {
        if (! bl.isArray() && ! yl.isArray() && ! tl.isArray())
            return;
        auto find = [&keyOf] (const var& list, const String& k) -> var
        {
            if (auto* a = list.getArray())
                for (auto& x : *a)
                    if (keyOf (x) == k)
                        return x;
            return {};
        };
        auto indexIn = [keyOf] (const Array<var>& list, const String& k)   // a copy: conflicts call it later
        {
            for (int i = 0; i < list.size(); ++i)
                if (keyOf (list[i]) == k)
                    return i;
            return -1;
        };
        StringArray yourOrder;
        if (auto* a = yl.getArray())
            for (auto& x : *a)
                yourOrder.add (keyOf (x));
        // Puts an item after the nearest one before it in your order that's in the list.
        auto insert = [indexIn, yourOrder] (Array<var>& list, const var& item, const String& k)
        {
            for (int i = yourOrder.indexOf (k); --i >= 0;)
                if (const int at = indexIn (list, yourOrder[i]); at >= 0)
                {
                    list.insert (at + 1, item);
                    return;
                }
            list.insert (yourOrder.indexOf (k) < 0 ? list.size() : 0, item);
        };
        StringArray keys;
        for (auto* v : { &bl, &yl, &tl })
            if (auto* a = v->getArray())
                for (auto& x : *a)
                    keys.addIfNotAlreadyThere (keyOf (x));

        auto* list = listIn (&container, key);
        auto listOf = [locate, key] (var& p) { return listIn (locate (p), key); };
        for (auto& k : keys)
        {
            const auto b = find (bl, k), y = find (yl, k), t = find (tl, k);
            if (! b.isObject())
            {
                if (y.isObject() && ! t.isObject())
                    insert (*list, copyOf (y), k);   // one you added
                else if (y.isObject() && t.isObject() && ! same (y, t))
                {
                    const auto mine = copyOf (y);
                    conflict (label (t), "added one", "added one too",
                              [listOf, indexIn, k, mine] (var& p) { if (auto* l = listOf (p)) if (const int i = indexIn (*l, k); i >= 0) l->set (i, mine); });
                }
                continue;
            }
            if (! y.isObject() && ! t.isObject())
                continue;
            if (! y.isObject())   // you removed it
            {
                if (same (t, b))
                    list->remove (indexIn (*list, k));
                else
                    conflict (label (t), "removed it", "changed it",
                              [listOf, indexIn, k] (var& p) { if (auto* l = listOf (p)) if (const int i = indexIn (*l, k); i >= 0) l->remove (i); });
                continue;
            }
            if (! t.isObject())   // they removed it
            {
                if (! same (y, b))
                {
                    const auto mine = copyOf (y);
                    conflict (label (y), "changed it", "removed it",
                              [listOf, insert, k, mine] (var& p) { if (auto* l = listOf (p)) insert (*l, mine, k); });
                }
                continue;
            }
            const auto side = pick (b, y, t);
            if (side == Side::yours)
                list->set (indexIn (*list, k), copyOf (y));
            else if (side == Side::conflict)
            {
                const auto mine = copyOf (y);
                conflict (label (t), "changed it", "changed it too",
                          [listOf, indexIn, k, mine] (var& p) { if (auto* l = listOf (p)) if (const int i = indexIn (*l, k); i >= 0) l->set (i, mine); });
            }
        }

        // If you reordered them and they didn't, your order wins.
        StringArray baseOrder, theirOrder, now;
        if (auto* a = bl.getArray()) for (auto& x : *a) baseOrder.add (keyOf (x));
        if (auto* a = tl.getArray()) for (auto& x : *a) theirOrder.add (keyOf (x));
        auto reordered = [] (const StringArray& before, const StringArray& after)
        {
            StringArray x, y;
            for (auto& k : before) if (after.contains (k)) x.add (k);
            for (auto& k : after)  if (before.contains (k)) y.add (k);
            return x != y;
        };
        if (reordered (baseOrder, yourOrder) && ! reordered (baseOrder, theirOrder))
        {
            Array<var> sorted;
            for (auto& k : yourOrder)
                if (const int i = indexIn (*list, k); i >= 0)
                    sorted.add (list->getReference (i));
            for (auto& item : *list)
                if (indexIn (sorted, keyOf (item)) < 0)
                    sorted.add (item);
            *list = sorted;
        }
        if (list->isEmpty())
            container.removeProperty (key);
    }

    // --- tracks and returns
    void mergeChannels (DynamicObject& out, const String& listKey)
    {
        const Identifier key (listKey);
        auto* list = listIn (&out, key);
        const auto bl = base[key], yl = yours[key], tl = theirs[key];
        const auto yourOrder = idsIn (yl);
        std::set<int> ids;
        for (auto* v : { &bl, &yl, &tl })
            for (int id : idsIn (*v))
                ids.insert (id);

        auto listOf = [key] (var& p) { return listIn (p.getDynamicObject(), key); };
        for (int id : ids)
        {
            const auto b = byId (bl, id), y = byId (yl, id), t = byId (tl, id);
            if (! b.isObject())
            {
                if (y.isObject() && ! t.isObject())
                    insertInOrder (*list, yourOrder, copyOf (y));   // a track you added
                continue;
            }
            if (! y.isObject() && ! t.isObject())
                continue;
            if (! y.isObject())   // you removed it
            {
                if (same (t, b))
                    list->remove (indexOfId (*list, id));
                else
                    conflict (channelLabel (t, listKey), "removed it", channelWords (listKey, b, t),
                              [listOf, id] (var& p) { if (auto* l = listOf (p)) l->remove (indexOfId (*l, id)); });
                continue;
            }
            if (! t.isObject())   // they removed it
            {
                if (! same (y, b))
                {
                    const auto mine = copyOf (y);
                    conflict (channelLabel (y, listKey), channelWords (listKey, b, y), "removed it",
                              [listOf, mine, yourOrder] (var& p) { if (auto* l = listOf (p)) insertInOrder (*l, yourOrder, mine); });
                }
                continue;
            }
            const int at = indexOfId (*list, id);
            if (auto* channel = list->getReference (at).getDynamicObject())
                mergeChannel (*channel, b, y, t, listKey, [key, id] (var& p) -> DynamicObject*
                {
                    if (auto* l = listIn (p.getDynamicObject(), key))
                        if (const int i = indexOfId (*l, id); i >= 0)
                            return l->getReference (i).getDynamicObject();
                    return nullptr;
                });
        }

        // If you reordered the tracks and they didn't, your order wins.
        auto reordered = [] (const Array<int>& before, const Array<int>& after)
        {
            Array<int> x, y;
            for (int id : before) if (after.contains (id)) x.add (id);
            for (int id : after)  if (before.contains (id)) y.add (id);
            return x != y;
        };
        const auto baseOrder = idsIn (bl), theirOrder = idsIn (tl);
        if (reordered (baseOrder, yourOrder) && ! reordered (baseOrder, theirOrder))
        {
            Array<var> sorted;
            for (int id : yourOrder)
                if (const int i = indexOfId (*list, id); i >= 0)
                    sorted.add (list->getReference (i));
            for (auto& item : *list)
                if (indexOfId (sorted, (int) item["id"]) < 0)
                    insertInOrder (sorted, theirOrder, item);
            *list = sorted;
        }
    }

    void mergeMaster (DynamicObject& out)
    {
        const auto b = base["master"], y = yours["master"];
        if (! b.isObject() || ! y.isObject() || ! out.getProperty ("master").isObject())
            return;
        if (auto* m = out.getProperty ("master").getDynamicObject())
            mergeChannel (*m, b, y, theirs["master"], "master",
                          [] (var& p) { return p["master"].getDynamicObject(); });
    }

    // --- groups and monitor mixes, each as a whole
    void mergeWholeObjects (DynamicObject& out, const String& listKey, std::function<String (const var&)> label)
    {
        const Identifier key (listKey);
        const auto bl = base[key], yl = yours[key], tl = theirs[key];
        if (! bl.isArray() && ! yl.isArray() && ! tl.isArray())
            return;
        auto* list = listIn (&out, key);
        const auto yourOrder = idsIn (yl);
        std::set<int> ids;
        for (auto* v : { &bl, &yl, &tl })
            for (int id : idsIn (*v))
                ids.insert (id);

        auto listOf = [key] (var& p) { return listIn (p.getDynamicObject(), key); };
        for (int id : ids)
        {
            const auto b = byId (bl, id), y = byId (yl, id), t = byId (tl, id);
            if (! b.isObject())
            {
                if (y.isObject() && ! t.isObject())
                    insertInOrder (*list, yourOrder, copyOf (y));
                continue;
            }
            if (! y.isObject() && ! t.isObject())
                continue;
            if (! y.isObject())
            {
                if (same (t, b))
                    list->remove (indexOfId (*list, id));
                else
                    conflict (label (t), "removed it", "changed it",
                              [listOf, id] (var& p) { if (auto* l = listOf (p)) l->remove (indexOfId (*l, id)); });
                continue;
            }
            if (! t.isObject())
            {
                if (! same (y, b))
                {
                    const auto mine = copyOf (y);
                    conflict (label (y), "changed it", "removed it",
                              [listOf, mine, yourOrder] (var& p) { if (auto* l = listOf (p)) insertInOrder (*l, yourOrder, mine); });
                }
                continue;
            }
            const auto side = pick (b, y, t);
            if (side == Side::yours)
                list->set (indexOfId (*list, id), copyOf (y));
            else if (side == Side::conflict)
            {
                const auto mine = copyOf (y);
                conflict (label (t), "changed it", "changed it too",
                          [listOf, id, mine] (var& p) { if (auto* l = listOf (p)) l->set (indexOfId (*l, id), mine); });
            }
        }
        if (list->isEmpty())
            out.removeProperty (key);
    }

    const var& base;
    const var yours;
    const var& theirs;
    Conflicts conflicts;
};
} // namespace

namespace
{
/** A project's own-speed audio clips, from beats to seconds and back. Their seconds are what
    matters (Edit::retime): merged in beats, a clip measured at one side's tempo would play the
    wrong stretch of audio at the other's. While it's in seconds, "length" holds seconds. */
void clipLengths (const var& project, bool toSeconds)
{
    const auto lane = automation::tempoLaneFromVar (project["tempoLane"]);
    const auto map = automation::tempoMap (lane, (double) project.getProperty ("tempo", 120.0), 48000.0);
    if (auto* tracks = project["tracks"].getArray())
        for (auto& t : *tracks)
            if (auto* clips = t["clips"].getArray())
                for (auto& c : *clips)
                {
                    if (c["kind"].toString() != "audio" || ((bool) c["warp"] && (double) c["bpm"] > 0.0))
                        continue;
                    const double start = c["start"], length = c["length"];
                    // (To a tenth of a microsecond, so the same length at two tempos is the same.)
                    c.getDynamicObject()->setProperty ("length", toSeconds ? std::round (map.secondsBetween (start, start + length) * 1.0e7) / 1.0e7
                                                                           : map.beatsForSeconds (start, length));
                }
}

/** Which lanes show, and how tall, is each person's own: it's no change to the tempo. */
void dropTempoLaneView (const var& project)
{
    if (auto* lane = project["tempoLane"].getDynamicObject())
    {
        lane->removeProperty ("shown");
        lane->removeProperty ("height");
    }
}
} // namespace

static MergeResult mergeSameTempo (const var& base, const var& yours, const var& theirs);

MergeResult mergeProjects (const var& base, const var& yours, const var& theirs)
{
    auto tempoOf = [] (const var& p) { return automation::tempoMap (automation::tempoLaneFromVar (p["tempoLane"]), (double) p.getProperty ("tempo", 120.0), 48000.0); };
    const bool anyLane = base.hasProperty ("tempoLane") || yours.hasProperty ("tempoLane") || theirs.hasProperty ("tempoLane");
    if (! base.isObject() || (! anyLane && tempoOf (base) == tempoOf (yours) && tempoOf (base) == tempoOf (theirs)))
        return mergeSameTempo (base, yours, theirs);

    var b = copyOf (base), y = copyOf (yours), t = copyOf (theirs);
    for (auto* p : { &b, &y, &t })
    {
        clipLengths (*p, true);
        dropTempoLaneView (*p);
    }
    auto result = mergeSameTempo (b, y, t);
    auto finish = [view = copyOf (yours["tempoLane"])] (var& p)
    {
        clipLengths (p, false);
        auto* o = p.getDynamicObject();
        if (o == nullptr || p["tempoLane"]["points"].size() == 0)
            return;
        if (auto* lane = p["tempoLane"].getDynamicObject(); lane != nullptr && view.isObject())
            for (auto* key : { "shown", "height" })
                if (view.hasProperty (key))
                    lane->setProperty (key, view[key]);
        // The format that has them, whichever side they came from.
        o->setProperty ("version", jmax ((int) p.getProperty ("version", 1), Edit::kTempoFormat));
        o->setProperty ("needs", jmax ((int) p.getProperty ("needs", 0), Edit::kTempoFormat));
    };
    finish (result.project);
    // Taking yours can change the tempo, or put in one of your clips: the lengths go by the
    // tempo the song has after it.
    for (auto& c : result.conflicts)
        c.takeYours = [take = std::move (c.takeYours), finish] (var& p)
        {
            clipLengths (p, true);
            take (p);
            finish (p);
        };
    return result;
}

static MergeResult mergeSameTempo (const var& base, const var& yours, const var& theirs)
{
    if (! base.isObject())
    {
        // No common starting point (shouldn't happen for a song that was pushed): keep theirs,
        // and say everything of yours differs.
        MergeResult r;
        r.project = copyOf (theirs);
        r.yoursChangedAnything = ! same (yours, theirs);
        return r;
    }
    // A copy from a Lathe from before automation (format 1) never had the lanes, so their
    // absence isn't you deleting them: they're as in the base.
    var mine = yours;
    if ((int) yours.getProperty ("version", 1) < 2 && (int) base.getProperty ("version", 1) >= 2)
    {
        mine = copyOf (yours);
        auto carry = [] (const var& from, const var& into)
        {
            if (auto* o = into.getDynamicObject(); o != nullptr && from.hasProperty ("automation") && ! o->hasProperty ("automation"))
                o->setProperty ("automation", copyOf (from["automation"]));
        };
        for (auto* key : { "tracks", "returns" })
            if (auto* list = mine[key].getArray())
                for (auto& ch : *list)
                    carry (byId (base[key], (int) ch["id"]), ch);
        if (mine["master"].isObject() && base["master"].isObject())
            carry (base["master"], mine["master"]);
        if (auto* o = mine.getDynamicObject())
        {
            o->setProperty ("version", base["version"]);
            if (base.hasProperty ("needs"))
                o->setProperty ("needs", base["needs"]);
        }
    }
    auto result = Merger (base, renumberYours (base, mine, theirs), theirs).run();
    // A combined song with LFO regions (from either side) needs the format that has them, so
    // older Lathes turn it away rather than drop them.
    if (auto* o = result.project.getDynamicObject())
    {
        bool lfo = false;
        auto check = [&lfo] (const var& ch)
        {
            if (auto* lanes = ch["automation"].getArray())
                for (auto& l : *lanes)
                    lfo = lfo || l["lfo"].size() > 0;
        };
        check (result.project["master"]);
        for (auto* key : { "tracks", "returns" })
            if (auto* list = result.project[key].getArray())
                for (auto& ch : *list)
                    check (ch);
        if (lfo)
        {
            o->setProperty ("version", jmax ((int) result.project.getProperty ("version", 1), Edit::kLfoFormat));
            o->setProperty ("needs", jmax ((int) result.project.getProperty ("needs", 0), Edit::kLfoFormat));
        }
    }
    return result;
}
} // namespace lathe::cloud
