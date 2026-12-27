#pragma once

#include "../Common.h"
#include "TempoMap.h"
#include <set>

namespace lathe
{
//==============================================================================
// Automation: lanes of points that move a control over the song (docs/automation.md).
//
// A lane belongs to a track (or return, bus, or the master) and drives one control: its volume,
// pan or mute, or a send level. Points sit at song positions in beats and hold a value in the
// control's own units (dB, -1..1 pan, 0/1 mute). Between points the value travels in a straight
// line, a bend, or holds until the next one (a step). Volume and send curves run on the
// fader's scale (dbToFaderPos), so a straight line sounds like pushing the fader steadily.
//
// Nothing here touches the audio thread: the engine compiles lanes into AutoCurves (positions
// in samples, values on the curve's scale) and reads those.
//==============================================================================

enum class AutoShape { linear = 0, curve = 1, step = 2 };

struct AutoPoint
{
    double beat = 0.0;
    float value = 0.0f;                    // in the lane's own units
    AutoShape shape = AutoShape::linear;   // how it travels to the next point
    float tension = 0.0f;                  // -1..1 for `curve`: < 0 starts slow, > 0 starts fast

    bool operator== (const AutoPoint& o) const noexcept
    {
        return exactlyEqual (beat, o.beat) && exactlyEqual (value, o.value) && shape == o.shape && exactlyEqual (tension, o.tension);
    }
    bool operator!= (const AutoPoint& o) const noexcept   { return ! operator== (o); }
};

/** What a lane drives. `param`: a plug-in's parameter (0.17.1). `tempo`: the song's tempo, in
    BPM: the song has one such lane (Edit::tempoLane, 0.30.0), and tracks never do. `unknown`: a lane from a newer
    Lathe. It's kept exactly as it was read and written back, never played or edited. */
enum class AutoKind { volume, pan, mute, send, param, tempo, unknown };

struct AutoTarget
{
    AutoKind kind = AutoKind::volume;
    String bus;      // send: the return's uid
    String plugin;   // param: the plug-in slot's uid (PluginSlot::uid, unique on its track)
    String param;    // param: the parameter's id (a device's parameter id, a VST3's ParamID)
    String name;     // param: the parameter's name when the lane was made (shown if it's gone)
    int steps = 0;   // param: a switch or a menu has this many values (and the lane steps); 0: continuous

    /** Same lane: kind and what it drives (not the remembered name or steps). */
    bool operator== (const AutoTarget& o) const noexcept   { return kind == o.kind && bus == o.bus && plugin == o.plugin && param == o.param; }
    bool operator!= (const AutoTarget& o) const noexcept   { return ! operator== (o); }

    static AutoTarget volume()                   { return { AutoKind::volume, {}, {}, {}, {}, 0 }; }
    static AutoTarget pan()                      { return { AutoKind::pan, {}, {}, {}, {}, 0 }; }
    static AutoTarget mute()                     { return { AutoKind::mute, {}, {}, {}, {}, 0 }; }
    static AutoTarget tempo()                    { return { AutoKind::tempo, {}, {}, {}, {}, 0 }; }
    static AutoTarget send (const String& uid)   { return { AutoKind::send, uid, {}, {}, {}, 0 }; }
    static AutoTarget parameter (const String& pluginUid, const String& paramId, const String& paramName, int steps = 0)
    {
        return { AutoKind::param, {}, pluginUid, paramId, paramName, steps >= 2 ? steps : 0 };
    }
};

/** An LFO region's waveform. */
enum class LfoShape { sine = 0, triangle, sawUp, sawDown, square, randomSteps, smoothRandom };
/** Which way it moves from the drawn line: both ways, up only, down only. */
enum class LfoDirection { around = 0, above, below };

/** A stretch of a lane whose value is generated (docs/automation.md, "LFO regions"): a
    waveform riding on the lane's drawn line. The drawn value is the centre; the LFO adds an
    offset on the curve's scale, clamped to the control's range (and snapped to a switch's
    steps). It's a pure function of song position: cycles count from the region's start, and
    the random shapes take their values from the seed and the cycle's number. */
struct LfoRegion
{
    double start = 0.0, end = 4.0;     // beats
    LfoShape shape = LfoShape::sine;
    bool synced = true;                // true: `rate`; false: `hz`
    String rate = "1/8";               // "1/32".."1/2", "1bar".."8bar", + "d" (dotted) or "t" (triplet)
    float hz = 1.0f;                   // free rate, kLfoMinHz..kLfoMaxHz
    float depth = 0.5f;                // 0..1 of the control's whole range (peak to peak)
    float phase = 0.0f;                // 0..1 of a cycle, where it starts
    float width = 0.5f;                // square: the part of a cycle spent high, 0.05..0.95
    LfoDirection direction = LfoDirection::around;
    uint32 seed = 1;                   // the random shapes' values
    var extras;                        // keys from a newer Lathe, written back as they were

    /** Same content (what undo and Cloud compare). */
    bool operator== (const LfoRegion& o) const;
    bool operator!= (const LfoRegion& o) const   { return ! operator== (o); }
};

constexpr float kLfoMinHz = 0.01f, kLfoMaxHz = 40.0f;
/** The shortest region, in beats. */
constexpr double kLfoMinBeats = 0.125;

struct AutoLane
{
    AutoTarget target;
    std::vector<AutoPoint> points;   // in order of beat; two may share a beat (a jump)
    std::vector<LfoRegion> lfos;     // in order of start, never overlapping (0.26.0)
    bool on = true;                  // off: ignored, the control keeps its own value
    bool shown = true;               // drawn under the track while the track shows its lanes
    float height = 52.0f;            // its row in the arrangement
    var raw;                         // unknown lanes: what was read, written back as it was
    var extras;                      // known lanes: keys from a newer Lathe, written back as they were

    bool isKnown() const noexcept    { return target.kind != AutoKind::unknown; }
    /** Has points or LFO regions (a lane with neither is only a row someone opened). */
    bool hasContent() const noexcept { return ! points.empty() || ! lfos.empty(); }
    /** Plays: on, known and has content. (An overridden control is the engine's business.) */
    bool isActive() const noexcept   { return on && isKnown() && hasContent(); }
    /** The drawn value at a beat, in the lane's units (no declick, no LFO: the line). */
    float valueAt (double beat) const;
    /** What plays at a beat, in the lane's units: the line plus any LFO region over it (no
        declick). The song's beats per bar and tempo give the LFOs' rates. */
    float playedAt (double beat, double beatsPerBar, const TempoMap& tempo) const;
    /** The LFO region at a beat (start <= beat < end), or -1. */
    int lfoAt (double beat) const noexcept;
    /** Same content (what undo and Cloud compare): points, target and on; not the view state. */
    bool sameContent (const AutoLane& o) const;
};

namespace automation
{
    // --- units
    // Plug-in parameters store the parameter's normalised value, 0..1, and run straight on it
    // (the plug-in's own knob scale). Their text comes from the plug-in (Edit::formatLaneValue).
    /** The control's lowest and highest value and its resting value, in its own units. */
    float minValue (AutoKind) noexcept;
    float maxValue (AutoKind) noexcept;
    float defaultValue (AutoKind) noexcept;
    float clampValue (AutoKind, float) noexcept;
    /** Also snaps a switch's or menu's parameter to one of its values. */
    float clampValue (const AutoTarget&, float) noexcept;
    /** Its value on the curve's scale (0..1 for volume, sends and mute; -1..1 pan), and back. */
    float toCurve (AutoKind, float value) noexcept;
    float fromCurve (AutoKind, float curve) noexcept;
    /** Discrete controls (mute, a plug-in's switches and menus) always step. */
    bool isDiscrete (AutoKind) noexcept;
    bool isDiscrete (const AutoTarget&) noexcept;
    /** "-6.0 dB", "-inf dB", "25% L", "C", "on" / "off". */
    String formatValue (AutoKind, float value);
    /** Reads "-6", "-6 dB", "-inf", "25L", "30% R", "C", "center", "on", "off", "muted"...
        False if it isn't one. */
    bool parseValue (AutoKind, const String&, float& out);
    /** "Volume", "Pan", "Mute", "Send", "Parameter" (callers add the return's or plug-in's name). */
    String kindName (AutoKind);
    String kindId (AutoKind);   // "volume", "pan", "mute", "send", "param"
    AutoKind kindFromId (const String&) noexcept;

    // --- the shape of a segment
    /** Where a segment's value has got to, 0..1, a fraction t of the way along it. */
    float shapeAt (AutoShape, float tension, float t) noexcept;

    // --- editing (all keep the points in order and values in range)
    void sort (AutoLane&);
    /** Adds a point and returns its index (after any already at that beat). */
    int addPoint (AutoLane&, AutoPoint);
    void removePoints (AutoLane&, const std::set<int>& indices);
    /** Moves the chosen points by a number of beats and an amount on the curve's scale, as one
        block: they keep their spacing and never cross the unchosen points next to them, and
        never go before beat 0. Returns the indices the moved points have afterwards. */
    std::set<int> movePoints (AutoLane&, const std::set<int>& indices, double beats, float curveDelta);
    /** Replaces everything from `from` up to (not including) `to` with `list` (beats from `from`
        to `to`). The value at `from` is kept up to it, and the value the lane had at `to` carries
        on from there, unless `list` has a point right at `to` (then that carries on, until the
        lane's next point). to < 0: to the end. */
    void replaceRange (AutoLane&, std::vector<AutoPoint> list, double from, double to);
    /** Takes out the points from `from` up to `to`, keeping the lane's values at both edges
        (so the rest still plays the same). to < 0: to the end. */
    void clearRange (AutoLane&, double from, double to);
    /** A ramp from `start` at `from` to `end` at `to`, replacing the points between. Before it
        the lane plays as it did; after it, it heads from `end` for its next point. */
    void ramp (AutoLane&, double from, double to, float start, float end, AutoShape, float tension = 0.0f);
    /** The point indices between two beats (inclusive). */
    std::set<int> pointsIn (const AutoLane&, double from, double to);

    // --- ranges (range selection: copy, cut, paste; docs/arranging.md, "Selecting a range")
    /** The lane's drawn line from `from` to `to` as points, beats counted from `from`: its points
        in there, plus a point at each edge holding the line's value there (unless a point sits
        right on it), so replaceRange puts it back exactly. Empty when the lane has no points. */
    std::vector<AutoPoint> pointsOver (const AutoLane&, double from, double to);
    /** The LFO regions over `from`..`to`, cut at the edges and moved to count from `from`; a cut
        start keeps its waveform where it was (its phase moves on). */
    std::vector<LfoRegion> lfosOver (const AutoLane&, double from, double to, double beatsPerBar, const TempoMap& tempo);
    /** Takes the LFO regions out of `from`..`to`: ones inside go, ones across an edge are cut
        there (a region across both becomes two), their waveforms staying where they were.
        Returns whether any changed. */
    bool cutLfos (AutoLane&, double from, double to, double beatsPerBar, const TempoMap& tempo);

    // --- LFO regions (all keep them in order and apart)
    /** "sine", "triangle", "saw_up", "saw_down", "square", "random", "smooth_random"; and back
        (false if it isn't one). */
    String lfoShapeId (LfoShape);
    bool lfoShapeFromId (const String&, LfoShape&);
    /** "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "Random Steps", "Smooth Random". */
    String lfoShapeName (LfoShape);
    String lfoDirectionId (LfoDirection);   // "around", "above", "below"
    bool lfoDirectionFromId (const String&, LfoDirection&);
    /** Every synced rate, slowest last: "1/32t", "1/32", "1/32d", ... "8bar". */
    const StringArray& lfoRateIds();
    /** A synced rate's cycle in beats (0 if it isn't one). */
    double lfoRateBeats (const String& id, double beatsPerBar);
    /** "1/8", "1/8 dotted", "1/4 triplet", "1 bar", "2 bars". */
    String lfoRateName (const String& id);
    /** Reads "1/8", "1/8d", "1/8 dotted", "1/16 triplet", "2 bars", "1 bar", "2.5 Hz". Sets
        synced and rate, or hz. False if it isn't one. */
    bool parseLfoRate (const String&, LfoRegion&);
    /** "1/8" or "2.5 Hz". */
    String lfoRateText (const LfoRegion&);
    /** One cycle, in beats. */
    double lfoPeriodBeats (const LfoRegion&, double beatsPerBar, double tempo);
    /** How far through its waveform a region is at a beat, in cycles from its start (its phase
        not added), and the beat a number of cycles comes to. A synced region goes by the beat;
        a free one goes by the clock, so through a tempo change its cycles stay as long. */
    double lfoCyclesAt (const LfoRegion&, double beat, double beatsPerBar, const TempoMap& tempo);
    double lfoBeatAt (const LfoRegion&, double cycles, double beatsPerBar, const TempoMap& tempo);

    /** The waveform, -1..1, at a position in cycles (from the region's start, phase added).
        edge: how long a jump (a square's edges, a saw's reset, a random step) takes, in cycles
        (0: instant). */
    float lfoWave (const LfoRegion&, double cycles, double edge) noexcept;
    /** The value on the curve's scale with the LFO over `base` (also on the curve's scale),
        wave -1..1, clamped to the control's range and snapped to its steps if it has any. */
    float lfoApply (const AutoTarget&, const LfoRegion&, float base, float wave, float amount = 1.0f) noexcept;
    /** The curve's lowest and highest value (0..1; pan -1..1). */
    float curveMin (AutoKind) noexcept;
    float curveMax (AutoKind) noexcept;
    /** How many values a discrete control has (mute 2, a switch's steps), else 0. */
    int curveSteps (const AutoTarget&) noexcept;

    /** A new region's settings for a lane (a fresh seed): a gentle sine; a square that mutes,
        all the way, on mute; full depth on a switch. */
    LfoRegion defaultLfo (const AutoTarget&, double start, double end);
    /** Adds a region from `from` to `to` (beats), with r's settings. Regions it covers go;
        ones it overlaps are trimmed back to it (keeping their waveform where it was). Returns
        its index, or -1 if it's too short. */
    int addLfo (AutoLane&, LfoRegion r, double beatsPerBar, const TempoMap& tempo);
    /** Moves or resizes a region, kept off its neighbours and beat 0, at least kLfoMinBeats.
        Its waveform starts at its start, so it moves with it. */
    void setLfoSpan (AutoLane&, int index, double start, double end);
    void removeLfo (AutoLane&, int index);
    /** Turns a region into ordinary points that play it closely (step points on a discrete
        control), and removes the region. */
    void flattenLfo (AutoLane&, int index, double beatsPerBar, const TempoMap& tempo);
    /** A new random seed (never the one it has). */
    void rerollLfo (LfoRegion&);
    /** Keeps the regions in order, apart, in range and at least kLfoMinBeats. */
    void sortLfos (AutoLane&);
    /** A region's settings from a file or the assistant ({"start", "end", "shape", ...}); keys
        it doesn't know go in extras. */
    var lfoToVar (const LfoRegion&);
    LfoRegion lfoFromVar (const var&);

    // --- files
    var toVar (const AutoLane&);
    /** A lane from a file. Lanes this Lathe doesn't know come back as kind `unknown`, holding
        the original in `raw`. */
    AutoLane fromVar (const var&);
    /** The song's tempo lane from a file (Edit::tempoLane): `fromVar` doesn't make one, so a
        track's lane that says "tempo" is kept as it is and never plays. */
    AutoLane tempoLaneFromVar (const var&);

    // --- the song's tempo lane (Edit::tempoLane)
    /** The tempo over the song: the lane's points while it's on and has any, else one tempo. */
    TempoMap tempoMap (const AutoLane& tempoLane, double songTempo, double sampleRate);
}

//==============================================================================
/** A lane compiled for playback: positions in samples, values on the curve's scale, steps
    and jumps turned into short ramps (declicks) so nothing clicks. Built on the message
    thread; the audio thread only reads it (valueAt and fill don't allocate). */
struct AutoCurve
{
    AutoKind kind = AutoKind::volume;
    struct Node { double x; float y; AutoShape shape; float tension; };
    std::vector<Node> nodes;

    /** An LFO region in samples (its settings in `region`, its period worked out). */
    struct Lfo
    {
        double x0, x1, period;
        LfoRegion region;
        /** Synced, over a change of tempo: its cycle in beats (0: it's `period` all along), and
            the beat it starts on. */
        double periodBeats = 0.0, startBeat = 0.0;
    };
    std::vector<Lfo> lfos;   // in order, apart
    AutoTarget target;       // what clamps and snaps the LFOs
    double declick = 0.0;
    TempoMap map;            // for the LFOs with periodBeats

    /** declick: how long a step or a jump takes, in samples (0: instant). The song's beats per
        bar and the sample rate give the LFOs' rates. */
    static AutoCurve compile (const AutoLane&, const TempoMap&, double declick, double beatsPerBar);
    /** ...at one tempo. */
    static AutoCurve compile (const AutoLane&, double samplesPerBeat, double declick,
                              double beatsPerBar = 4.0, double sampleRate = 48000.0);

    bool empty() const noexcept   { return nodes.empty(); }
    float valueAt (double x) const noexcept;
    /** out[n] = valueAt (x0 + n) for n in [0, len). */
    void fill (double x0, int len, float* out) const noexcept;
    /** True if the value doesn't change over [x0, x0 + len). */
    bool isFlat (double x0, int len) const noexcept;

private:
    float lineAt (double x) const noexcept;               // the points alone
    const Lfo* lfoNear (double x) const noexcept;         // the region x is in (or its declick tail)
    double lfoCycles (const Lfo&, double x) const noexcept;
    float lfoValue (const Lfo&, double x, float line) const noexcept;
    float snappedAt (double x) const noexcept;            // discrete: line + LFO, snapped, no declick
    float withLfo (double x, float line) const noexcept;  // the value at x, given the line there
    bool touchesLfo (double x0, int len) const noexcept;  // a region (or its declick tail) in [x0, x0 + len)
};

/** How long a step or jump takes in playback: 3 ms. */
constexpr double kAutomationDeclickSeconds = 0.003;

} // namespace lathe
