#include "Bounce.h"
#include "../Devices/Device.h"
#include "../Devices/Sampler.h"
#include "../Devices/KeysSampler.h"

namespace lathe::bounce
{
Plan plan (const Edit& edit, int groupId)
{
    Plan p;
    p.groupId = groupId;
    auto group = edit.findGroup (groupId);
    if (group == nullptr)
    {
        p.problem = "That group isn't there anymore.";
        return p;
    }
    p.groupName = group->name;
    p.tempo = edit.tempoMap();

    // What reaches the master when the group is soloed: members that play straight to it, and
    // every return or bus they play into or send to (a drum bus, the reverb). Only the group's
    // tracks play in the render, so those returns carry nothing but the group.
    auto findBus = [&] (int id) -> std::shared_ptr<Track>
    {
        for (auto& b : edit.buses)
            if (b->id == id)
                return b;
        return {};
    };
    std::set<int> reached;   // returns and buses the group feeds
    if (auto bus = edit.findGroupBus (groupId))
        reached.insert (bus->id);

    bool anyClip = false;
    p.startBeat = std::numeric_limits<double>::max();
    for (auto& t : edit.groupMembers (groupId))
    {
        p.playing.insert (t->id);
        if (t->output.kind == OutputRoute::Kind::master)
            p.taps.insert (t->id);
        else if (t->output.kind == OutputRoute::Kind::bus)
        {
            if (findBus (t->output.busId) != nullptr)
                reached.insert (t->output.busId);
            else
                p.taps.insert (t->id);   // a return that's gone: the engine plays it to the master
        }
        for (auto& s : t->sends)
            if (s->levelDb.load() > kSilenceDb && findBus (s->busId) != nullptr)
            {
                reached.insert (s->busId);
                p.anySends = true;
            }
        for (auto& c : t->clips)
        {
            anyClip = true;
            p.startBeat = jmin (p.startBeat, c.start);
            p.endBeat = jmax (p.endBeat, c.end());
        }
    }

    // A return plays to the master unless it goes to an interface output (a return can't feed
    // another return; the engine sends one that tries to the master).
    for (auto id : reached)
        if (auto b = findBus (id); b != nullptr && b->output.kind != OutputRoute::Kind::hardware)
        {
            p.playing.insert (id);   // listed, so the render hands out its signal
            p.taps.insert (id);
            p.viaReturns = true;
        }

    if (! anyClip)
        p.problem = "\"" + p.groupName + "\" has no clips to bounce.";
    else if (p.taps.empty())
        p.problem = "Nothing in \"" + p.groupName + "\" reaches the master (its tracks and returns play to interface outputs), so there's nothing to bounce.";
    if (! anyClip)
        p.startBeat = 0.0;
    return p;
}

Bounced render (Engine& engine, const Plan& p, const File& folder, double tailSeconds, const std::function<bool (double)>& progress)
{
    Bounced r;
    r.startBeat = p.startBeat;
    if (p.problem.isNotEmpty())
    {
        r.error = p.problem;
        return r;
    }
    if (! folder.createDirectory())
    {
        r.error = "Couldn't make the project's Audio folder.";
        return r;
    }

    Engine::ExportSettings s;
    s.mix = false;
    s.stems = true;
    s.startBeat = p.startBeat;
    s.endBeat = p.endBeat;
    s.tailSeconds = tailSeconds;
    s.trackIds = p.playing;

    const double sr = engine.getSampleRate();
    r.file = folder.getNonexistentChildFile (File::createLegalFileName (p.groupName) + " bounce", ".wav", false);
    std::unique_ptr<AudioFormatWriter> writer;
    std::vector<bool> wanted;

    AudioBuffer<float> sum;
    int64 sumAt = -1;
    int sumLen = 0;
    int64 lastLoud = -1;
    bool writeFailed = false;

    auto flush = [&]
    {
        if (sumAt < 0 || sumLen <= 0 || writer == nullptr)
            return;
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto* d = sum.getReadPointer (ch);
            for (int i = sumLen; --i >= 0;)
                if (std::abs (d[i]) > 1.0e-4f)   // -80 dB
                {
                    lastLoud = jmax (lastLoud, sumAt + i);
                    break;
                }
        }
        if (! writer->writeFromAudioSampleBuffer (sum, 0, sumLen))
            writeFailed = true;
        sumLen = 0;
    };

    auto prepare = [&] (const std::vector<Engine::RenderTap>& taps, int64) -> juce::Result
    {
        for (auto& t : taps)
            wanted.push_back (p.taps.count (t.trackId) > 0);
        std::unique_ptr<OutputStream> stream (r.file.createOutputStream());
        WavAudioFormat wav;
        if (stream != nullptr)
            writer = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (sr)
                                                                            .withNumChannels (2)
                                                                            .withBitsPerSample (32)
                                                                            .withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint));
        return writer != nullptr ? Result::ok() : Result::fail ("Couldn't create " + r.file.getFileName());
    };

    auto listen = [&] (int tap, const AudioBuffer<float>& b, int start, int count, int64 at)
    {
        if (tap < 0 || tap >= (int) wanted.size() || ! wanted[(size_t) tap])
            return;
        if (at != sumAt)
        {
            flush();
            sumAt = at;
            sumLen = count;
            sum.setSize (2, count, false, false, true);
            sum.clear();
        }
        for (int ch = 0; ch < 2; ++ch)
            sum.addFrom (ch, 0, b, jmin (ch, b.getNumChannels() - 1), start, jmin (count, sumLen));
    };

    const auto done = engine.renderOffline (s, progress ? progress : [] (double) { return true; }, prepare, listen);
    flush();
    writer.reset();

    if (done.failed())
    {
        r.file.deleteFile();
        r.cancelled = done.getErrorMessage().containsIgnoreCase ("cancel");
        r.error = r.cancelled ? String ("Bounce cancelled.") : done.getErrorMessage().replace ("exporting", "bouncing");
        return r;
    }
    if (writeFailed)
    {
        r.file.deleteFile();
        r.error = "Couldn't write " + r.file.getFileName() + " (is the disk full?).";
        return r;
    }
    if (lastLoud < 0)
    {
        r.file.deleteFile();
        r.error = "\"" + p.groupName + "\" is silent, so there's nothing to bounce (is its bus muted?).";
        return r;
    }

    // To the last clip's end at least, and on through any tail (a reverb ringing out).
    const double heard = p.tempo.atRate (sr).beatsFor (p.startBeat, (double) (lastLoud + 1));
    r.lengthBeats = jmax (p.endBeat - p.startBeat, heard);
    return r;
}

std::shared_ptr<Track> place (Edit& edit, const Plan& p, const Bounced& r)
{
    auto group = edit.findGroup (p.groupId);
    auto track = edit.addTrack (TrackKind::audio, p.groupName + " (bounced)");
    track->input = {};   // it plays the bounce; no interface input to record
    if (group != nullptr)
        track->colour = group->colour;

    // Right after the group's last track, outside the group (inside, it would play through the
    // group's bus a second time, and be muted with it).
    auto& list = edit.tracks;
    list.erase (std::remove (list.begin(), list.end(), track), list.end());
    auto at = list.end();
    for (auto it = list.begin(); it != list.end(); ++it)
        if ((*it)->groupId == p.groupId)
            at = it + 1;
    list.insert (at, track);

    Clip c;
    c.id = edit.newId();
    c.kind = ClipKind::audio;
    c.name = r.file.getFileNameWithoutExtension();
    c.file = r.file;
    c.start = r.startBeat;
    c.length = r.lengthBeats;
    track->clips.push_back (c);

    edit.muteGroupInNextStep (p.groupId);
    return track;
}

//==============================================================================
String barsText (const Edit& edit, double from, double to)
{
    const double bpb = edit.beatsPerBar();
    const double a = 1.0 + from / bpb, b = 1.0 + to / bpb;   // b: the bar it stops at
    auto whole = [] (double x) { return std::abs (x - std::round (x)) < 1.0e-6; };
    if (whole (a) && whole (b))
    {
        // As people count them: from bar 5 up to bar 7 is "bars 5-6".
        const int first = roundToInt (a), last = roundToInt (b) - 1;
        return last <= first ? "bar " + String (first) : "bars " + String (first) + "-" + String (last);
    }
    auto text = [] (double x) { return String (x, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); };
    return "bars " + text (a) + " to " + text (b);
}

RangePlan planRange (const Edit& edit, const Edit::TimeRange& range, double sampleRate, double maxSeconds, int64 maxBytes, const String& limitText)
{
    RangePlan p;
    p.tempo = edit.tempoMap();
    p.startBeat = range.from;
    p.endBeat = range.to;
    const auto chosen = edit.rangeTracks (range);
    for (auto& t : chosen)
        p.trackIds.insert (t->id);
    p.seconds = p.tempo.secondsBetween (range.from, range.to);
    p.name = (chosen.size() == 1 ? chosen.front()->name : String ((int) chosen.size()) + " tracks") + " " + barsText (edit, range.from, range.to);

    if (chosen.empty())
    {
        p.problem = "Select a range on an audio or MIDI track first.";
        return p;
    }
    if (range.to <= range.from)
    {
        p.problem = "The range is empty.";
        return p;
    }
    auto secondsText = [] (double s)
    {
        if (s < 60.0)
            return String (s, s < 10.0 ? 2 : 1) + " seconds";
        const int whole = roundToInt (s);
        return String (whole / 60) + ":" + String (whole % 60).paddedLeft ('0', 2);
    };
    const double bytes = p.seconds * jmax (1.0, sampleRate) * 2.0 * 4.0 + 44.0;
    if (p.seconds > maxSeconds + 1.0e-6)
        p.problem = limitText + " samples up to " + String (roundToInt (maxSeconds)) + " seconds, and this range is "
                    + secondsText (p.seconds) + (p.tempo.isSteady (range.from, range.to) ? " at " + String (p.tempo.bpmAt (range.from), 0) + " BPM" : String()) + ". Select fewer bars.";
    else if (bytes > (double) maxBytes)
        p.problem = limitText + " samples up to " + String (maxBytes / 1000000) + " MB, and this range would be "
                    + String (bytes / 1.0e6, 1) + " MB at " + String (roundToInt (sampleRate)) + " Hz. Select fewer bars.";
    return p;
}

Bounced renderRange (Engine& engine, const RangePlan& p, const File& folder, const std::function<bool (double)>& progress)
{
    Bounced r;
    r.startBeat = p.startBeat;
    r.lengthBeats = p.endBeat - p.startBeat;
    if (p.problem.isNotEmpty())
    {
        r.error = p.problem;
        return r;
    }
    if (! folder.createDirectory())
    {
        r.error = "Couldn't make the project's Audio folder.";
        return r;
    }

    Engine::ExportSettings s;
    s.mix = true;
    s.stems = false;
    s.startBeat = p.startBeat;
    s.endBeat = p.endBeat;
    s.tailSeconds = 0.0;
    s.trackIds = p.trackIds;

    const double sr = engine.getSampleRate();
    const auto length = p.tempo.atRate (sr).wholeSamplesBetween (p.startBeat, p.endBeat);
    r.file = folder.getNonexistentChildFile (File::createLegalFileName (p.name), ".wav", false);
    std::unique_ptr<AudioFormatWriter> writer;
    int mixTap = -1;
    int64 written = 0;
    bool loud = false, writeFailed = false;
    AudioBuffer<float> block;

    auto prepare = [&] (const std::vector<Engine::RenderTap>& taps, int64) -> juce::Result
    {
        for (size_t i = 0; i < taps.size(); ++i)
            if (taps[i].isMix)
                mixTap = (int) i;
        if (mixTap < 0)
            return Result::fail ("The render has no mix.");
        std::unique_ptr<OutputStream> stream (r.file.createOutputStream());
        WavAudioFormat wav;
        if (stream != nullptr)
            writer = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (sr)
                                                                            .withNumChannels (2)
                                                                            .withBitsPerSample (32)
                                                                            .withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint));
        return writer != nullptr ? Result::ok() : Result::fail ("Couldn't create " + r.file.getFileName());
    };

    auto listen = [&] (int tap, const AudioBuffer<float>& b, int start, int count, int64 at)
    {
        if (tap != mixTap || writer == nullptr)
            return;
        // Exactly the range: what comes before its start (latency) or after its end is left out.
        int64 from = jmax (at, written), to = jmin (at + count, length);
        if (to <= from)
            return;
        if (from > written)   // a gap (never expected): silence
        {
            AudioBuffer<float> zeros (2, (int) (from - written));
            zeros.clear();
            writeFailed = writeFailed || ! writer->writeFromAudioSampleBuffer (zeros, 0, zeros.getNumSamples());
            written = from;
        }
        const int n = (int) (to - from);
        block.setSize (2, n, false, false, true);
        for (int ch = 0; ch < 2; ++ch)
        {
            block.copyFrom (ch, 0, b, jmin (ch, b.getNumChannels() - 1), start + (int) (from - at), n);
            loud = loud || block.getMagnitude (ch, 0, n) > 1.0e-4f;   // -80 dB
        }
        writeFailed = writeFailed || ! writer->writeFromAudioSampleBuffer (block, 0, n);
        written += n;
    };

    const auto done = engine.renderOffline (s, progress ? progress : [] (double) { return true; }, prepare, listen);
    if (done.wasOk() && writer != nullptr && written < length)
    {
        AudioBuffer<float> zeros (2, (int) (length - written));
        zeros.clear();
        writeFailed = writeFailed || ! writer->writeFromAudioSampleBuffer (zeros, 0, zeros.getNumSamples());
    }
    writer.reset();

    if (done.failed())
    {
        r.file.deleteFile();
        r.cancelled = done.getErrorMessage().containsIgnoreCase ("cancel");
        r.error = r.cancelled ? String ("Bounce cancelled.") : done.getErrorMessage().replace ("exporting", "bouncing");
        return r;
    }
    if (writeFailed)
    {
        r.file.deleteFile();
        r.error = "Couldn't write " + r.file.getFileName() + " (is the disk full?).";
        return r;
    }
    if (! loud)
    {
        r.file.deleteFile();
        r.error = "That range is silent, so there's nothing to bounce (are its tracks muted, or empty there?).";
        return r;
    }
    return r;
}

//==============================================================================
static devices::DrumSampler* drumSamplerIn (const Track& t)
{
    for (auto& p : t.plugins)
        if (auto* d = dynamic_cast<devices::DrumSampler*> (p->instance.get()))
            return d;
    return nullptr;
}

static devices::KeysSampler* keysSamplerIn (const Track& t)
{
    for (auto& p : t.plugins)
        if (auto* k = dynamic_cast<devices::KeysSampler*> (p->instance.get()))
            return k;
    return nullptr;
}

bool hasDrumSampler (const Track& t)   { return t.isMidi() && drumSamplerIn (t) != nullptr; }
bool hasKeysSampler (const Track& t)   { return t.isMidi() && keysSamplerIn (t) != nullptr; }

Loaded loadOntoSampler (Edit& edit, const File& wav, const String& name, const SamplerTarget& target, const MakePlugin& makePlugin, int underTrackId)
{
    Loaded out;
    std::shared_ptr<Track> track;
    auto fail = [&] (const String& why)
    {
        out.error = why;
        if (target.newTrack && track != nullptr)
            edit.removeTrack (track->id);
        wav.deleteFile();
        return out;
    };

    const String deviceId = target.keys ? "keyssampler" : "drumsampler";
    const String deviceName = target.keys ? "Keys Sampler" : "Drum Sampler";
    if (target.newTrack)
    {
        const devices::Info* info = nullptr;
        for (auto& i : devices::all())
            if (i.id == deviceId)
                info = &i;
        if (info == nullptr || ! makePlugin)
            return fail ("Lathe can't make a " + deviceName + " here.");
        // A name no other track has: "Drum Sampler", "Drum Sampler 2"...
        String trackName = deviceName;
        for (int n = 2;; ++n)
        {
            bool taken = false;
            for (auto& t : edit.tracks)
                taken = taken || t->name.equalsIgnoreCase (trackName);
            if (! taken)
                break;
            trackName = deviceName + " " + String (n);
        }
        track = edit.addTrack (TrackKind::midi, trackName);
        // Under the range's last track, so it's next to what it came from.
        if (underTrackId >= 0)
            for (size_t i = 0; i < edit.tracks.size(); ++i)
                if (edit.tracks[i]->id == underTrackId)
                {
                    edit.moveTrack (track->id, (int) i + 1);
                    break;
                }
        String error;
        auto slot = makePlugin (devices::describe (*info), error);
        if (slot == nullptr || slot->instance == nullptr)
            return fail (error.isNotEmpty() ? error : "Lathe couldn't load a " + deviceName + ".");
        insertPluginAt (*track, -1, slot);
    }
    else
    {
        track = edit.findTrack (target.trackId);
        if (track == nullptr || ! track->isMidi())
            return fail ("That track isn't there anymore (or isn't a MIDI track).");
    }
    out.trackId = track->id;

    if (target.keys)
    {
        auto* k = keysSamplerIn (*track);
        if (k == nullptr)
            return fail ("\"" + track->name + "\" has no Keys Sampler.");
        if (auto why = k->loadSample (wav); why.isNotEmpty())
            return fail (why);
        out.label = "Bounced " + name + " to the Keys Sampler";
        k->edited (out.label);
        out.said = "Bounced " + name + " into the Keys Sampler on \"" + track->name + "\". " + k->rootGuessText();
        return out;
    }

    auto* d = drumSamplerIn (*track);
    if (d == nullptr)
        return fail ("\"" + track->name + "\" has no Drum Sampler.");
    int pad = target.pad;
    if (pad < 0)
        pad = d->nextEmptyPad (0);
    if (pad < 0 || pad >= devices::sampler::kNumPads)
        return fail ("Every pad of the Drum Sampler on \"" + track->name + "\" has a sample. Pick a pad to replace.");
    if (auto why = d->loadPad (pad, wav); why.isNotEmpty())
        return fail (why);
    out.pad = pad;
    const auto& info = devices::sampler::pads()[(size_t) pad];
    out.label = "Bounced " + name + " to " + String (info.label);
    d->edited (out.label);
    out.said = "Bounced " + name + " onto " + String (info.label) + " (pad " + String (pad + 1) + ", note " + String (info.note)
               + ") of the Drum Sampler on \"" + track->name + "\".";
    return out;
}
} // namespace lathe::bounce
