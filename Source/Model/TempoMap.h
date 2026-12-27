#pragma once

#include "../Common.h"
#include <memory>
#include <vector>

namespace lathe
{
//==============================================================================
// Where a song's beats fall in time (docs/automation.md, "The tempo lane"). It turns beats into
// samples or seconds and back, for a song at one tempo or one whose tempo changes. A map never
// changes once it's made and is cheap to copy, so any thread can hold and read one.
//
// With one tempo it does the plain sum (beat * samplesPerBeat), so songs without a tempo lane
// play and export exactly as they did before there was one.
//==============================================================================

/** The slowest and fastest a song goes, in beats per minute. */
constexpr double kMinTempo = 20.0, kMaxTempo = 400.0;

class TempoMap
{
public:
    /** From `beat`, the tempo goes evenly (per beat) from `from` to `to` by the next line's beat.
        The last line holds `from`. */
    struct Line { double beat = 0.0, from = 120.0, to = 120.0; };

    /** One tempo throughout. Not explicit on purpose: where a map is asked for, a tempo will do. */
    TempoMap (double bpm = 120.0, double sampleRate = 48000.0);
    static TempoMap withSamplesPerBeat (double samplesPerBeat, double sampleRate);
    /** Lines in order of beat, the first at beat 0. Lines at one tempo throughout make a constant map. */
    static TempoMap withLines (std::vector<Line>, double sampleRate);
    /** The same tempo at another sample rate. */
    TempoMap atRate (double sampleRate) const;

    bool isConstant() const noexcept         { return data == nullptr; }
    double getSampleRate() const noexcept    { return rate; }
    /** The tempo at the song's start (the only one, when it's constant). */
    double startBpm() const noexcept         { return bpm; }
    /** Samples per beat at the song's start: everywhere, when it's constant. */
    double startSamplesPerBeat() const noexcept   { return spb; }

    /** The tempo from a beat on (at a step, the new one). */
    double bpmAt (double beat) const noexcept;
    /** Where a beat falls, in samples from the song's start (with a fraction). */
    double positionAt (double beat) const noexcept;
    /** ...to the nearest sample: where everything on the beat plays. */
    int64 samplesAt (double beat) const noexcept        { return (int64) std::llround (positionAt (beat)); }
    double beatAt (double samples) const noexcept;
    double secondsAt (double beat) const noexcept       { return positionAt (beat) / rate; }
    double beatAtSeconds (double seconds) const noexcept   { return beatAt (seconds * rate); }
    /** How long from one beat to another. */
    double samplesBetween (double fromBeat, double toBeat) const noexcept;
    /** The same in whole samples: from the sample one beat plays on to the sample the other does. */
    int64 wholeSamplesBetween (double fromBeat, double toBeat) const noexcept
    {
        return isConstant() ? (int64) std::llround ((toBeat - fromBeat) * spb) : samplesAt (toBeat) - samplesAt (fromBeat);
    }
    /** How many beats lie between two places in samples. */
    double beatsBetween (int64 from, int64 to) const noexcept
    {
        return isConstant() ? (double) (to - from) / spb : beatAt ((double) to) - beatAt ((double) from);
    }
    double secondsBetween (double fromBeat, double toBeat) const noexcept   { return samplesBetween (fromBeat, toBeat) / rate; }
    /** How many beats that many samples (or seconds) cover from a beat on. */
    double beatsFor (double fromBeat, double samples) const noexcept;
    double beatsForSeconds (double fromBeat, double seconds) const noexcept   { return beatsFor (fromBeat, seconds * rate); }

    /** A stretch of the song on its own, its beats counted from `fromBeat`. */
    TempoMap part (double fromBeat, double toBeat) const;

    /** One tempo all the way from one beat to another? */
    bool isSteady (double fromBeat, double toBeat) const noexcept;
    /** The one tempo that takes as long between two beats. */
    double averageBpm (double fromBeat, double toBeat) const noexcept;
    /** The lowest and highest tempo from one beat to another. */
    Range<double> bpmRange (double fromBeat, double toBeat) const noexcept;
    /** Every stretch, in order (one, when it's constant). */
    std::vector<Line> lines() const;

    bool operator== (const TempoMap&) const noexcept;
    bool operator!= (const TempoMap& o) const noexcept   { return ! operator== (o); }

private:
    struct Stretch
    {
        double beat, from, to;   // as Line
        double end;              // the next one's beat
        double position;         // in samples
        double perBeat;          // how much the tempo goes up a beat (0: steady)
        double at (double beat, double rate) const noexcept;
        double tempoAt (double beat) const noexcept;
    };
    const Stretch& stretchAt (double beat) const noexcept;

    double bpm = 120.0, rate = 48000.0, spb = 24000.0;
    std::shared_ptr<const std::vector<Stretch>> data;   // null: constant
};
} // namespace lathe
