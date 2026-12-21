#pragma once

#include "../Common.h"

namespace lathe::assistant
{
/** What changed in the session since the assistant last looked, made by someone else (the person
    at Lathe, usually). "Structural" is anything but live mixing: tracks, plug-ins and their
    settings, clips and notes, routing, tempo. Faders, pans, mutes, solos, sends, record arm,
    monitoring and the loop are live: people move them while listening. */
struct SessionChange
{
    bool any = false;
    bool structural = false;
    String otherProject;   // set when a different project is open now
    StringArray words;     // as in Lathe's History: "\"Bass\": fader -8.0 dB -> -6.0 dB"

    /** Where the structural change is. `songWide`: anything outside one channel (tempo, the
        list or order of tracks, groups, another project). Otherwise `channels` holds the ids of
        the tracks, returns or master whose own contents changed (clips, plug-ins, routing...). */
    bool songWide = false;
    Array<int> channels;

    /** True when the person's structural change could clash with a call that changes the
        channels `targets` (track ids), or the whole song (`targetsSongWide`). False when there's
        no structural change, or it stayed inside other channels. */
    bool overlaps (const Array<int>& targets, bool targetsSongWide) const;

    /** The changes as a short list for the assistant (at most `maxLines`). */
    String list (int maxLines = 12) const;
};

/** Remembers the session as the assistant last saw it (after each of its tool calls), so the next
    call can tell whether the person changed things in between. */
class SessionWatch
{
public:
    /** The assistant has now seen `project` (Snapshot::capture's project), open from `file`. */
    void seen (const var& project, const File& file);
    void forget()   { has = false; last = var(); lastFile = File(); }
    bool hasBaseline() const   { return has; }

    SessionChange compare (const var& project, const File& file) const;

    /** Tools that change the song, so must not run on an out-of-date picture of it. `args`
        tells apart a tool's calls that only read or play (session get and launch). */
    static bool changesSong (const String& tool, const var& args = {});

private:
    var last;
    File lastFile;
    bool has = false;
};
} // namespace lathe::assistant
