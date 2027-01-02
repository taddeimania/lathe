#pragma once

#include "../Common.h"

namespace lathe
{
//==============================================================================
// The looper's model (docs/looper-engine.md). A loop is a launch clip with layers, on an audio track
// whose `looper` flag makes it a ring. Everything here is saved with the song, undone, and found
// again when its files go missing, as any clip is.
//==============================================================================

/** What Fade was while a layer was being added: for this many times round, what was there already lost
    `amount` (0..1) each time. */
struct LoopFade
{
    int rounds = 1;
    float amount = 0.0f;
    bool operator== (const LoopFade& o) const noexcept   { return rounds == o.rounds && ! (amount < o.amount || amount > o.amount); }
};

/** A layer's, in order; the last one goes on for as long as the layer does. Nothing is changed in any
    recording: this is how much quieter the layers before this one play, and its own earlier rounds. */
namespace loopfade
{
    float amountIn (const std::vector<LoopFade>&, int64 round) noexcept;
    /** How much of what was there before is left after this many times round (1: all of it). */
    float leftAfter (const std::vector<LoopFade>&, double rounds) noexcept;
    bool any (const std::vector<LoopFade>&) noexcept;
}

/** One recording in a loop. It plays `length` samples of its file from `offset`, the first of them
    at loop position `start`; longer than the loop, it goes round on top of itself (a layer that was
    left adding). Just outside both ends it fades over `fade` samples more of the file. */
struct LoopLayer
{
    int64 uid = 0;
    File file;
    int64 offset = 0, start = 0, length = 0;   // in samples, at the tempo it was recorded at
    int fade = 0;
    float gainDb = 0.0f;
    bool muted = false;
    /** Undone, and kept so it can be brought back; the next layer recorded drops it. */
    bool undone = false;
    /** How the loop was going round when this was recorded: it's stored as it was played. */
    bool half = false, reverse = false;
    double bpm = 0.0;          // the song's tempo then
    int pass = 0;              // which time round the loop it began in
    std::vector<LoopFade> fades;   // how the ones before it sank while it was added; empty: they didn't

    bool operator== (const LoopLayer& o) const noexcept;
    bool operator!= (const LoopLayer& o) const noexcept   { return ! (*this == o); }
};

/** What a clip that's a loop has besides its layers. */
struct LoopInfo
{
    double length = 0.0;       // beats, once round at normal speed (0: Free, see samples)
    int64 samples = 0;         // Free: exactly this long, whatever the tempo
    int bars = 0;              // as it was set: 0 Auto, or a number of bars
    int beatsInBar = 4;
    bool half = false, reverse = false;
    /** How much darker older layers get each time round (0..1). Kept for later: nothing uses it yet.
        (How much quieter is each layer's own: LoopLayer::fades.) */
    float wear = 0.0f;

    bool isFree() const noexcept   { return samples > 0; }
    bool operator== (const LoopInfo& o) const noexcept;
    bool operator!= (const LoopInfo& o) const noexcept   { return ! (*this == o); }
};

/** What's set for a ring's next recording (Track::loopSetup). */
struct LoopSetup
{
    int bars = 0;              // 0: Auto (close it where you tap), else it closes itself
    int beatsInBar = 4;        // 1..32
    bool free = false;         // off the grid: starts at once, ends exactly where you tap
    bool once = false;         // plays once a tap instead of round and round
    bool onSound = false;      // recording starts when it hears you
    float sensitivityDb = -30.0f;   // ...this loud

    static const Array<int>& barChoices();   // 1, 2, 3, 4, 8, 16, 32
    bool isDefault() const noexcept   { return *this == LoopSetup(); }
    bool operator== (const LoopSetup& o) const noexcept;
    bool operator!= (const LoopSetup& o) const noexcept   { return ! (*this == o); }
    var toVar() const;
    static LoopSetup fromVar (const var&);
    /** "Auto of 4 beats", "2 bars of 8 beats", "Free". */
    String describe() const;
};

/** A number for a layer that no other has (the rings number their own the same way). */
int64 newLoopUid();

struct Clip;

/** How many times round a layer is, and how loud a loop's layer number `index` still is under the ones
    added after it (1: as it was recorded). */
double roundsOf (const Clip& loop, const LoopLayer&, double sampleRate);
float leftOfLayer (const Clip& loop, size_t index, double sampleRate);

//==============================================================================
/** What the Loop view draws, worked out without drawing it. */
namespace loopview
{
    /** The Loop view has up to this many rings (keys 1 to 8). */
    constexpr int kMaxRings = 8, kUsualRings = 5;

    /** A loop going round: how long once round takes, and how far into it it is (beats, as played). */
    struct Going { double period = 4.0, beats = 0.0; };
    /** Beats until they all start again at the same moment; nothing with fewer than two, or when they
        never do (one started off the beat), or not for a very long time. */
    std::optional<double> togetherIn (const std::vector<Going>&);
    /** How often loops this long (beats) come round together, whenever each began; nothing when they never do. */
    std::optional<double> togetherEvery (const std::vector<double>& periods);

    /** A layer's loudness round its loop: raises each of `bins` (the loop from its start, forwards, at
        normal speed) to the loudest of the recording there. `peak` gives the loudest between two samples
        of the layer's file. */
    void addLayer (std::vector<float>& bins, const Clip& loop, const LoopLayer&, double sampleRate,
                   const std::function<float (int64 from, int64 to)>& peak);
}
} // namespace lathe
