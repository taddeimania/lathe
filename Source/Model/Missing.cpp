#include "Missing.h"
#include "PluginFiles.h"

namespace lathe::missing
{
namespace
{
String counted (int n, const String& one)   { return String (n) + " " + one + (n == 1 ? "" : "s"); }

/** Seconds into its file that an arrangement clip plays. */
double secondsInto (const Edit& edit, const Clip& c)
{
    const double from = edit.sampleRate > 0.0 ? (double) c.sourceOffset / edit.sampleRate : 0.0;
    return from + (c.isWarped() ? c.length * 60.0 / c.sourceBpm : edit.tempoMap().secondsBetween (c.start, c.end()));
}

/** How many folders above the file have the same names, from the file up. */
int sharedFolders (File a, File b)
{
    int n = 0;
    for (;;)
    {
        const auto pa = a.getParentDirectory(), pb = b.getParentDirectory();
        if (pa == a || pb == b || ! pa.getFileName().equalsIgnoreCase (pb.getFileName()))
            return n;
        a = pa;
        b = pb;
        ++n;
    }
}
} // namespace

String List::summary() const
{
    StringArray parts;
    if (! audio.empty())
        parts.add (audio.size() == 1 ? audio.front().file.getFileName() : counted ((int) audio.size(), "audio file"));
    if (plugins.size() <= 2)
        for (auto& p : plugins)
            parts.add (p.name);
    else
        parts.add (counted ((int) plugins.size(), "plug-in"));
    if (parts.isEmpty())
        return {};
    const auto last = parts[parts.size() - 1];
    const bool one = audio.size() + plugins.size() == 1;
    parts.remove (parts.size() - 1);
    return (parts.isEmpty() ? last : parts.joinIntoString (", ") + " and " + last) + (one ? " is missing" : " are missing");
}

bool List::operator== (const List& o) const
{
    return std::equal (audio.begin(), audio.end(), o.audio.begin(), o.audio.end(),
                       [] (const AudioFile& a, const AudioFile& b) { return a.file == b.file && a.usedBy == b.usedBy; })
        && std::equal (plugins.begin(), plugins.end(), o.plugins.begin(), o.plugins.end(),
                       [] (const Plugin& a, const Plugin& b) { return a.name == b.name && a.maker == b.maker && a.tracks == b.tracks; });
}

List find (const Edit& edit, const std::set<int>& onlyTracks)
{
    List list;
    std::map<String, bool> there;           // each file is looked for once
    std::map<String, size_t> index;
    auto entry = [&] (const File& f) -> AudioFile*
    {
        const auto path = f.getFullPathName();
        if (path.isEmpty())
            return nullptr;
        auto it = there.find (path);
        if (it == there.end())
            it = there.emplace (path, f.existsAsFile()).first;
        if (it->second)
            return nullptr;
        if (index.count (path) == 0)
        {
            index[path] = list.audio.size();
            list.audio.push_back ({ f, {}, 0.0 });
        }
        return &list.audio[index[path]];
    };

    for (auto& t : edit.allTracks())
    {
        if (! onlyTracks.empty() && t->holdsClips() && onlyTracks.count (t->id) == 0)
            continue;

        std::map<String, std::pair<int, int>> counts;
        for (auto& c : t->clips)
            if (c.kind == ClipKind::audio)
                if (auto* a = entry (c.file))
                {
                    a->secondsUsed = jmax (a->secondsUsed, secondsInto (edit, c));
                    ++counts[c.file.getFullPathName()].first;
                }
        for (auto& [uid, c] : t->slots)
            if (c.kind == ClipKind::audio)
                if (entry (c.file) != nullptr)
                    ++counts[c.file.getFullPathName()].second;
        // A loop's other layers.
        auto layers = [&] (const Clip& c, bool launch)
        {
            for (size_t i = 1; i < c.layers.size(); ++i)
                if (const auto& f = c.layers[i].file; f != c.file && entry (f) != nullptr)
                    ++(launch ? counts[f.getFullPathName()].second : counts[f.getFullPathName()].first);
        };
        for (auto& c : t->clips) layers (c, false);
        for (auto& [uid, c] : t->slots) layers (c, true);
        for (auto& [path, n] : counts)
        {
            StringArray how;
            if (n.first > 0)  how.add (counted (n.first, "clip"));
            if (n.second > 0) how.add (counted (n.second, "launch clip"));
            list.audio[index[path]].usedBy.add ("\"" + t->name + "\" (" + how.joinIntoString (", ") + ")");
        }

        for (auto& p : t->plugins)
        {
            if (auto* u = dynamic_cast<UsesAudioFiles*> (p->instance.get()))
                for (auto& f : u->audioFiles())
                    if (auto* a = entry (f))
                        a->usedBy.addIfNotAlreadyThere ("\"" + t->name + "\" (" + p->getName() + ")");
            if (! p->isMissing())
                continue;
            const auto& d = p->description;
            auto it = std::find_if (list.plugins.begin(), list.plugins.end(),
                                    [&d, name = p->getName()] (const Plugin& x) { return x.name == name && x.maker == d.manufacturerName && x.format == d.pluginFormatName; });
            if (it == list.plugins.end())
                it = list.plugins.insert (list.plugins.end(), { p->getName(), d.manufacturerName, d.pluginFormatName, {} });
            it->tracks.addIfNotAlreadyThere (t->name);
        }
    }
    return list;
}

Search search (const std::vector<AudioFile>& wanted, const File& folder, const std::function<bool()>& keepGoing, bool deep)
{
    Search result;
    std::map<String, std::vector<File>> named;   // lower-case name -> files that have it
    for (auto& w : wanted)
        named[w.file.getFileName().toLowerCase()];
    if (named.empty() || ! folder.isDirectory())
        return result;

    for (const auto& item : RangedDirectoryIterator (folder, deep, "*", File::findFiles | File::ignoreHiddenFiles, File::FollowSymlinks::no))
    {
        if (keepGoing && ! keepGoing())
        {
            result.stopped = true;
            break;
        }
        if (auto it = named.find (item.getFile().getFileName().toLowerCase()); it != named.end())
            it->second.push_back (item.getFile());
    }

    AudioFormatManager formats;
    formats.registerBasicFormats();
    for (auto& w : wanted)
    {
        std::vector<File> best;
        int most = -1;
        bool tooShort = false;
        for (auto& f : named[w.file.getFileName().toLowerCase()])
        {
            std::unique_ptr<AudioFormatReader> reader (formats.createReaderFor (f));
            if (reader == nullptr || reader->sampleRate <= 0.0)
                continue;   // the right name, but not audio
            if ((double) reader->lengthInSamples / reader->sampleRate < w.secondsUsed - 0.05)
            {
                tooShort = true;
                continue;
            }
            const int shared = sharedFolders (w.file, f);
            if (shared > most)
                best.clear();
            if (shared >= most)
                best.push_back (f);
            most = jmax (most, shared);
        }
        // Copies of one file are all the right one.
        const bool same = ! best.empty() && std::all_of (best.begin() + 1, best.end(),
                                                         [&] (const File& f) { return f.getSize() == best.front().getSize() && f.hasIdenticalContentTo (best.front()); });
        if (same)
            result.found[w.file.getFullPathName()] = best.front();
        else if (! best.empty() || tooShort)
            result.unsure.add (w.file.getFileName());
    }
    return result;
}

bool playsInPlace (const File& file, const File& songFolder, double sampleRate)
{
    if (songFolder == File() || ! file.isAChildOf (songFolder) || ! file.hasFileExtension ("wav"))
        return false;
    WavAudioFormat wav;
    std::unique_ptr<AudioFormatReader> reader (wav.createReaderFor (file.createInputStream().release(), true));
    return reader != nullptr && std::abs (reader->sampleRate - sampleRate) < 0.5;
}
} // namespace lathe::missing
