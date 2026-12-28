#include "TakeNote.h"

namespace lathe::takes
{
void fillMidiClip (Clip& c, const std::vector<Event>& events)
{
    struct Open { double start = -1.0; float velocity = 0.0f; };
    std::vector<std::array<Open, 128>> open (16);

    for (auto& e : events)
    {
        const int ch = e.data[0] & 0x0f, type = e.data[0] & 0xf0, pitch = e.data[1] & 0x7f;
        const double beat = jlimit (0.0, c.length, e.beat);

        if (type == 0x90 && e.data[2] > 0)
        {
            open[(size_t) ch][(size_t) pitch] = { beat, e.data[2] / 127.0f };
        }
        else if (type == 0x80 || type == 0x90)
        {
            auto& o = open[(size_t) ch][(size_t) pitch];
            if (o.start >= 0.0)
            {
                c.notes.push_back ({ pitch, o.start, jmax (0.01, beat - o.start), o.velocity });
                o.start = -1.0;
            }
        }
        else if (type >= 0xa0 && type <= 0xe0)
        {
            MidiEvent me;
            me.beat = beat;
            me.size = e.size;
            std::memcpy (me.data, e.data, 3);
            c.events.push_back (me);
        }
    }

    for (auto& channel : open)
        for (int p = 0; p < 128; ++p)
            if (const auto& o = channel[(size_t) p]; o.start >= 0.0)
                c.notes.push_back ({ p, o.start, jmax (0.01, c.length - o.start), o.velocity });

    std::sort (c.notes.begin(), c.notes.end(), [] (auto& a, auto& b) { return a.start < b.start; });
}

var Note::toVar() const
{
    Array<var> audioList, midiList;
    for (auto& a : audio)
    {
        DynamicObject::Ptr o = new DynamicObject();
        o->setProperty ("track", a.trackUid);
        o->setProperty ("name", a.trackName);
        o->setProperty ("file", a.file.getFullPathName());
        o->setProperty ("start", a.start);
        o->setProperty ("offset", a.offset);
        audioList.add (var (o.get()));
    }
    for (auto& m : midi)
    {
        MemoryOutputStream packed;
        for (auto& e : m.events)
        {
            packed.writeDouble (e.beat);
            packed.write (e.data, 3);
            packed.writeByte ((char) e.size);
        }
        DynamicObject::Ptr o = new DynamicObject();
        o->setProperty ("track", m.trackUid);
        o->setProperty ("name", m.trackName);
        o->setProperty ("start", m.start);
        o->setProperty ("length", m.length);
        o->setProperty ("events", Base64::toBase64 (packed.getData(), packed.getDataSize()));
        midiList.add (var (o.get()));
    }
    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("format", "lathe-takes");
    o->setProperty ("audio", audioList);
    o->setProperty ("midi", midiList);
    return var (o.get());
}

Note Note::fromVar (const var& v)
{
    Note note;
    if (v.getProperty ("format", {}).toString() != "lathe-takes")
        return note;
    if (const auto* list = v["audio"].getArray())
        for (auto& a : *list)
        {
            const auto path = a["file"].toString();
            if (File::isAbsolutePath (path))
                note.audio.push_back ({ a["track"].toString(), a["name"].toString(), File (path),
                                        jmax (0.0, (double) a["start"]), jmax ((int64) 0, (int64) a["offset"]) });
        }
    if (const auto* list = v["midi"].getArray())
        for (auto& m : *list)
        {
            Midi take { m["track"].toString(), m["name"].toString(), jmax (0.0, (double) m["start"]), (double) m["length"], {} };
            MemoryOutputStream packed;
            if (! Base64::convertFromBase64 (packed, m["events"].toString()))
                continue;
            MemoryInputStream in (packed.getData(), packed.getDataSize(), false);
            while (in.getNumBytesRemaining() >= 12)
            {
                Event e;
                e.beat = in.readDouble();
                in.read (e.data, 3);
                e.size = (uint8) jlimit (1, 3, (int) in.readByte());
                if (std::isfinite (e.beat))
                    take.events.push_back (e);
            }
            note.midi.push_back (std::move (take));
        }
    return note;
}

int64 samplesOnDisk (const File& wav, double* sampleRate)
{
    WavAudioFormat format;
    auto in = wav.createInputStream();
    if (in == nullptr)
        return 0;
    std::unique_ptr<AudioFormatReader> reader (format.createReaderFor (in.release(), true));
    if (reader == nullptr || reader->sampleRate <= 0.0)
        return 0;
    if (sampleRate != nullptr)
        *sampleRate = reader->sampleRate;
    const auto frame = (int64) jmax (1u, reader->numChannels * reader->bitsPerSample / 8);
    return jmin (reader->lengthInSamples, wav.getSize() / frame);
}

StringArray recover (Edit& edit, const Note& note)
{
    StringArray names;
    auto trackFor = [&edit] (const String& uid, const String& name, TrackKind kind) -> std::shared_ptr<Track>
    {
        for (auto& t : edit.tracks)
            if (uid.isNotEmpty() && t->uid == uid && t->kind == kind)
                return t;
        for (auto& t : edit.tracks)   // a song from before tracks had tags
            if (t->name == name && t->kind == kind)
                return t;
        return edit.addTrack (kind, name);   // made after the song was last saved
    };
    auto put = [&] (Track& t, Clip c)
    {
        if (names.isEmpty())
            edit.beginClipEdit();
        c.id = edit.newId();
        edit.clearRange (t, c.start, c.end());
        t.clips.push_back (std::move (c));
        names.addIfNotAlreadyThere (t.name);
    };

    for (auto& a : note.audio)
    {
        double rate = 0.0;
        const auto file = a.file.existsAsFile() ? a.file : edit.getAudioDir().getChildFile (a.file.getFileName());   // (the folder moved)
        const int64 usable = samplesOnDisk (file, &rate) - a.offset;
        if (usable <= 0)
            continue;
        const auto map = edit.tempoMap (rate);
        const auto from = map.samplesAt (a.start);
        Clip c;
        c.kind = ClipKind::audio;
        c.name = file.getFileNameWithoutExtension();
        c.file = file;
        c.sourceOffset = a.offset;
        c.start = a.start;
        c.length = map.beatsBetween (from, from + usable);
        put (*trackFor (a.trackUid, a.trackName, TrackKind::audio), std::move (c));
    }
    for (auto& m : note.midi)
    {
        if (m.events.empty() || ! (m.length > 0.0))
            continue;
        auto t = trackFor (m.trackUid, m.trackName, TrackKind::midi);
        Clip c;
        c.kind = ClipKind::midi;
        c.name = t->name;
        c.start = m.start;
        c.length = m.length;
        fillMidiClip (c, m.events);
        put (*t, std::move (c));
    }

    if (! names.isEmpty())
    {
        edit.labelNextStep ("Recovered recording", false);
        edit.changed();
        edit.commitUndoStep();
    }
    return names;
}
} // namespace lathe::takes
