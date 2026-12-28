#pragma once
#include "../Model/Edit.h"

namespace lathe::takes
{
/** One MIDI message of a take: in beats from its start, latency already off. */
struct Event
{
    double beat = 0.0;
    uint8 data[3] {};
    uint8 size = 0;
};

/** Pairs note-ons with note-offs into `c`'s notes (a note still held ends with the clip), and puts
    controllers and the like into its events. c.length is set already. */
void fillMidiClip (Clip& c, const std::vector<Event>&);

/** A note, beside the song, of the takes that are being recorded right now (Edit::takesFile). It's
    gone when the recording stops, so one left behind means Lathe closed in the middle of a take:
    opening the song offers to put the takes in. An audio take is its WAV and where it goes; a MIDI
    take has no file of its own, so what was played so far is in the note. */
struct Note
{
    struct Audio { String trackUid, trackName; File file; double start = 0.0; int64 offset = 0; };
    struct Midi  { String trackUid, trackName; double start = 0.0, length = 0.0; std::vector<Event> events; };
    std::vector<Audio> audio;
    std::vector<Midi> midi;

    bool isEmpty() const   { return audio.empty() && midi.empty(); }
    var toVar() const;
    static Note fromVar (const var&);
};

/** How many samples of a WAV are really there: a crash or a full disk can leave less than its
    header says. 0 if it can't be read. */
int64 samplesOnDisk (const File& wav, double* sampleRate = nullptr);

/** Puts a note's takes into the song, where they were being recorded, as one undo step. Returns
    the names of the tracks that got one. */
StringArray recover (Edit&, const Note&);
} // namespace lathe::takes
