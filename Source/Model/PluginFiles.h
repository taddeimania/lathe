#pragma once

#include "../Common.h"

namespace lathe
{
//==============================================================================
// What a plug-in can tell the project about itself beyond its settings. Lathe's own sampler
// uses these; Edit, Save As and Lathe Cloud look for them on every plug-in instance.
//==============================================================================

/** A plug-in that plays audio files of the project's (the Drum Sampler's pad samples). Its files
    live in the project's Audio folder like recorded and imported clips, so Save As copies them,
    Lathe Cloud pushes and pulls them with the clips' audio, and a missing one is reported.

    In the saved state the files are a "Samples" element of the state's XML (see below), which
    the project file keeps outside the state as a "samples" list with paths relative to the
    project, the same way clips keep theirs. */
struct UsesAudioFiles
{
    virtual ~UsesAudioFiles() = default;
    /** The files it plays now, in no particular order. Message thread. */
    virtual std::vector<File> audioFiles() const = 0;
    /** The project's audio moved (Save As copied it): full path before -> where it is now. */
    virtual void relinkAudioFiles (const std::map<String, File>& moved) = 0;
};

/** A plug-in whose settings are undo steps (Lathe's other plug-ins' settings aren't). It keeps a
    record of its settings as of its last deliberate change (a sample loaded, a pad's knob let go,
    a kit loaded), so automation moving its knobs during playback isn't an undo step. */
struct UndoableSettings
{
    virtual ~UndoableSettings() = default;
    /** The settings as of the last deliberate change. Message thread. */
    virtual MemoryBlock undoRecord() const = 0;
    /** Back to a record (undo or redo). Message thread. */
    virtual void restoreUndoRecord (const MemoryBlock&) = 0;
};

/** The audio files in a plug-in's saved state, by key (a Drum Sampler pad: "1" to "16").
    The state is JUCE binary XML holding <Samples><Sample key=".." path=".."/></Samples>; any
    other state has none. */
struct StateFile
{
    String key;
    String path;   // as the state holds it: a full path
};
/** Takes the files out of a saved state (so the project can keep them its own way). */
std::vector<StateFile> takeStateFiles (MemoryBlock& state);
/** Puts files (full paths) into a saved state, replacing any it had. */
void putStateFiles (MemoryBlock& state, const std::vector<StateFile>&);
} // namespace lathe
