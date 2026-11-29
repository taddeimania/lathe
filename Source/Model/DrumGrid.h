#pragma once

#include "Edit.h"

namespace lathe
{
//==============================================================================
// DrumGrid: what the Drum Sequencer does to a clip's notes, without the UI, so the editor and
// the assistant's drum_pattern tool share it and it can be tested. There's no separate pattern:
// a lane is a pitch, a step is a slice of the clip (from its start), and a hit is a note of that
// pitch starting in the step. Notes off the grid or of other lengths are left as they are
// (shown where they are, and toggled off like any hit in their step).
//==============================================================================
namespace drumgrid
{
    using Notes = std::vector<Note>;

    /** The steps in a clip: whole steps from its start, plus a last partial one if it doesn't divide. */
    int numSteps (double clipLength, double step);
    /** The step a beat falls in. */
    int stepOf (double beat, double step);
    /** The notes of a pitch that start in step k (indices into notes). */
    std::vector<int> hitsIn (const Notes&, int pitch, int k, double step);
    /** Is a note on the grid (starts on a step and lasts at most a step)? */
    bool onGrid (const Note&, double step);

    /** Adds a hit (velocity 0..1, a step long) to an empty step, or takes every hit out of a
        step that has one. Returns true if it added. */
    bool toggle (Notes&, int pitch, int k, double step, float velocity);
    /** Paints: a hit in step k (if it hasn't one), or none there. Returns whether it changed. */
    bool setHit (Notes&, int pitch, int k, double step, bool on, float velocity);
    /** Sets the velocity of every hit in step k. Returns whether there was one. */
    bool setVelocity (Notes&, int pitch, int k, double step, float velocity);
    /** Sets how likely every hit in step k is to play (0.01..1). Returns whether there was one. */
    bool setChance (Notes&, int pitch, int k, double step, float chance);
    /** The same for every hit of a lane in the clip. Returns how many. */
    int setLaneChance (Notes&, int pitch, double clipLength, float chance);

    /** A lane with a length of its own: its notes in the first `loopBeats` repeat through the
        clip, in place of what was after (exact starts, lengths, velocities and chances copied).
        Notes starting past the clip's end are left alone. */
    void applyLoop (Notes&, int pitch, double loopBeats, double clipLength);
    /** The step a click on step k edits: within the lane's loop (Clip::laneLoops), else k. */
    int sourceStep (const Clip&, int pitch, int k, double step);
    /** After editing a lane: repeats its loop again, if it has one. */
    void keepLoop (Clip&, int pitch);
    /** Gives a lane its own length (in beats; 0 or the clip's length: none) and repeats it. */
    void setLoop (Clip&, int pitch, double loopBeats);

    /** How busy a rolled lane is. */
    enum class Density { sparse, medium, busy };
    /** The dice: a new random part for a lane, in place of its hits. It suits the drum (hats
        busier than kicks, snares and claps on the backbeat, cymbals now and then) and the beat
        (downbeats likelier than off-beats), with livelier velocities on the off-beats.
        `drum` is the notation's name ("hat"), or "" for any other. Returns how many hits. */
    int randomize (Notes&, int pitch, const String& drum, double step, double clipLength, double beatsPerBar,
                   Density, Random&);

    /** A lane: a pitch, what to call it, and (for a Drum Sampler) its pad and sample. */
    struct Lane
    {
        int pitch = 36;
        String name;      // "Kick" or the sample's name; "Kick" for Drums
        String drum;      // the notation's drum name ("kick"), or ""
        String sample;    // the pad's sample (Drum Sampler), "" when empty or not one
        int pad = -1;     // 0-based Drum Sampler pad, or -1
        bool empty = false;   // a Drum Sampler pad without a sample
        bool extra = false;   // a pitch the clip uses that isn't one of the lanes it'd have anyway
    };
    /** A Drum Sampler's 16 pads (in pad order, named after their samples: sampleNames[pad], ""
        for empty pads), else Lathe's Drums notes; then any other pitch the notes use. */
    std::vector<Lane> lanes (const Notes&, const std::array<String, 16>* sampleNames);
    /** The lane a key names: its pad number (1-16, Drum Sampler only), drum name ("kick", "bd"),
        label or sample name (any case), or note ("C1", 36). -1 if none. */
    int findLane (const std::vector<Lane>&, const var& key);

    /** Steps (0..1/16 of a beat: 0.25 is a 16th) by name: "1/16", "1/8", "1/32", "1/4", "1/8T",
        "1/16T". 0 if it isn't one. */
    double stepFromName (const String&);
    String stepName (double step);

    /** A lane as text, one character per step (notation grid characters): . rest, x hit (100),
        X accent (120), o ghost (45), else 1-9 (14 to 127). Several hits in a step: the loudest. */
    String laneText (const Notes&, int pitch, int steps, double step);
    /** A lane's chances, one character per step: . no hit, x always (100%), 1-9 10% to 90%
        (rounded to the nearest; several hits in a step: the likeliest). */
    String chanceText (const Notes&, int pitch, int steps, double step);
    /** Sets a lane's chances from such text (looping like writeLane; . leaves a step as it is).
        Fails (and changes nothing) on a character it doesn't know. */
    Result writeChance (Notes&, int pitch, const String& text, double step, double clipLength);
    /** Velocity (1-127) of a step character, 0 for a rest, -1 if it isn't one. */
    int velocityOf (juce_wchar);
    /** Replaces a lane's hits in the clip with text (spaces and | ignored; it loops to fill the
        clip). Every note of that pitch starting in the clip goes first. Fails (and changes
        nothing) on a character it doesn't know. */
    Result writeLane (Notes&, int pitch, const String& text, double step, double clipLength);
} // namespace drumgrid
} // namespace lathe
