#pragma once

#include "Engine.h"

/** Bounce Group to Audio Track: what a track group plays, rendered once onto a new audio track.

    It's what the group sends to the master, as you'd hear it with the group soloed: its tracks
    that play to the master (after their faders and pans), plus every return or bus they play
    into or send to (the group bus, a drum bus, the reverb) after its plug-ins and fader, carrying
    only the group. Everything stops before the master's own plug-ins and fader. The render is
    the export's, so it lines up sample for sample with the song. */
namespace lathe::bounce
{
struct Plan
{
    int groupId = -1;
    String groupName;
    std::set<int> playing;      // the members, and the returns/buses they feed: what the render lists
    std::set<int> taps;         // the signals added up: whatever of those plays to the master
    double startBeat = 0.0;     // the first member clip's start
    double endBeat = 0.0;       // the last one's end
    TempoMap tempo;             // the song's
    bool viaReturns = false;    // some of it comes through a return or bus (the group bus, a drum bus, a reverb)
    bool anySends = false;      // a member sends to a return (so its share of it is in the bounce)
    String problem;             // why it can't be bounced (no clips, say); empty if it can
};

/** Message thread. */
Plan plan (const Edit&, int groupId);

struct Bounced
{
    File file;
    double startBeat = 0.0, lengthBeats = 0.0;
    String error;
    bool cancelled = false;
};

/** Renders `plan` into a new 32-bit float WAV in `folder` (the project's Audio folder). The file
    goes on to `tailSeconds` past the last clip; the length stops where the sound does. Any
    thread but the audio thread (it calls Engine::renderOffline). */
Bounced render (Engine&, const Plan&, const File& folder, double tailSeconds,
               const std::function<bool (double)>& progress = {});

/** Adds "<group> (bounced)" right under the group (not in it), in the group's colour, with the
    file as one clip, and mutes the group as part of the step (undo unmutes it). Doesn't call
    Edit::changed() or commit the step. Returns the new track. */
std::shared_ptr<Track> place (Edit&, const Plan&, const Bounced&);

//==============================================================================
/** Bounce Selection to Sample (docs/arranging.md, "Bounce a range to a sampler"): what a range's
    tracks play over it, as you'd hear them with just those tracks soloed (their sends and the
    returns they go through, the master's plug-ins and fader), rendered into a WAV the length of
    the range, with no tail, for a Drum Sampler pad or the Keys Sampler. */
struct RangePlan
{
    std::set<int> trackIds;
    double startBeat = 0.0, endBeat = 0.0;
    TempoMap tempo;            // the song's
    double seconds = 0.0;      // how long the sample is
    String name;               // the file's name: "Drums bars 5-6", "3 tracks bars 5-6"
    String problem;            // why it can't be bounced (too long, no tracks); empty if it can
};

/** The bars a range covers, as people count them: from bar 5 up to bar 7 is "bars 5-6", one bar
    "bar 5"; off the bar lines "bars 5.5 to 6.25". */
String barsText (const Edit&, double fromBeat, double toBeat);

/** maxSeconds and maxBytes: the sampler's cap (a stereo 32-bit float WAV at `sampleRate` has to
    fit in both). `limitText`: whose cap it is, for the message ("Drum Sampler pads take"). */
RangePlan planRange (const Edit&, const Edit::TimeRange&, double sampleRate, double maxSeconds, int64 maxBytes, const String& limitText);

/** Renders `plan` into a new stereo 32-bit float WAV in `folder` (the project's Audio folder),
    exactly the range's length. Any thread but the audio thread; the engine mustn't be playing. */
Bounced renderRange (Engine&, const RangePlan&, const File& folder, const std::function<bool (double)>& progress = {});

/** Where a bounced range goes: a track's Drum Sampler pad or Keys Sampler, or a new MIDI track
    with one. */
struct SamplerTarget
{
    int trackId = -1;        // the track with the sampler (ignored with newTrack)
    bool newTrack = false;   // a new MIDI track with the sampler, under the range's last track
    bool keys = false;       // the Keys Sampler, else the Drum Sampler
    int pad = -1;            // Drum Sampler: 0-15, -1 = the first empty pad
};
struct Loaded
{
    String error;            // empty: it worked
    int trackId = -1, pad = -1;
    String label;            // the undo step's name ("Bounced Drums bars 5-6 to Kick")
    String said;             // what happened, in a sentence
};
/** Loads a bounced file onto its target, as the sampler's own Load does (copied into the project
    if it isn't there, checked against the sampler's cap) and tells the sampler it was edited. A
    new track's sampler comes from makePlugin. On failure nothing is left changed (a new track is
    taken out again) and the file is deleted. Makes no undo step itself: call Edit::changed() and
    commit after. Message thread. */
using MakePlugin = std::function<std::shared_ptr<PluginSlot> (const PluginDescription&, String& error)>;
Loaded loadOntoSampler (Edit&, const File& wav, const String& name, const SamplerTarget&, const MakePlugin&, int underTrackId = -1);
/** Does the track have a Drum Sampler (or a Keys Sampler) to bounce onto? */
bool hasDrumSampler (const Track&);
bool hasKeysSampler (const Track&);
} // namespace lathe::bounce
