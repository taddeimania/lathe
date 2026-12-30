#pragma once

#include "Edit.h"

namespace lathe::missing
{
//==============================================================================
// What a song uses that isn't on this computer: audio files that have been moved or deleted, and
// plug-ins that aren't installed. The bar under the transport, File > Missing Files and Plug-ins,
// the export dialog and the assistant's missing_files tool all go by this.
//==============================================================================

struct AudioFile
{
    File file;            // where the song expects it
    StringArray usedBy;   // "Lead Vox" (2 clips), "Drums" (Drum Sampler)
    /** How far into the file the song plays, in seconds: a shorter file can't be the right one
        for sure. 0: not known (a sampler's). */
    double secondsUsed = 0.0;
};

struct Plugin
{
    String name, maker, format;
    StringArray tracks;   // the tracks it's on
};

struct List
{
    std::vector<AudioFile> audio;
    std::vector<Plugin> plugins;
    bool empty() const noexcept   { return audio.empty() && plugins.empty(); }
    /** "2 audio files and Serum 2 are missing" (no full stop). Empty when nothing is. */
    String summary() const;
    bool operator== (const List&) const;
    bool operator!= (const List& o) const   { return ! (*this == o); }
};

/** Looks at the disk once per file. With track ids: only what those tracks, the returns and the
    master use (an export of some tracks). Message thread. */
List find (const Edit&, const std::set<int>& onlyTracks = {});

struct Search
{
    std::map<String, File> found;   // the missing file's full path -> where it is now
    /** Files with the right name that may not be the right ones: several different ones, or one
        that's too short for what the song plays. Left for the person to pick. */
    StringArray unsure;
    bool stopped = false;           // keepGoing said so: there may be more
};

/** Looks for missing files by name in a folder and (unless `deep` is off) everything in it. Of several with the same
    name it takes the one whose folders match best ("My Song/Audio/Kick.wav"); different files that
    match equally well are `unsure`, never a guess. Any thread. */
Search search (const std::vector<AudioFile>&, const File& folder, const std::function<bool()>& keepGoing = {}, bool deep = true);

/** Can the song play this file where it is: a WAV at the song's sample rate, inside its folder?
    Any other is copied into the song's Audio folder, so it can't go missing again. Any thread. */
bool playsInPlace (const File&, const File& songFolder, double sampleRate);
} // namespace lathe::missing
