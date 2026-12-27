#pragma once

#include "../Common.h"
#include "../Model/TempoMap.h"
#include "AudioPool.h"
#include <atomic>
#include <memory>
#include <vector>

namespace lathe
{
//==============================================================================
// Launch clips that follow a tempo that changes (docs/launch.md). A launch clip can start anywhere
// and loop over a change, so it can't be rendered ahead as an arrangement clip is: it's stretched
// as it plays, on the audio thread. A LiveVoice is one stretcher doing that. They're all made on
// the message thread (they never allocate afterwards), and each has to run for a moment before its
// first sample is any good: a launch that's coming gets a voice started ahead of it, a little each
// block (Engine::prepareLiveLaunch), and every clip keeps one started for a launch without warning
// (Engine::keepLiveSparesReady).
//==============================================================================

/** The session's clock against the song's beats, for one chunk (audio thread). The session runs on
    through the song's loop: its time is counted in ticks, a whole number to the beat, so launches,
    loops and follow actions never drift from the bars. */
struct SessionTime
{
    /** Divides by 2 to 10, so triplets and quintuplets come out whole. About 0.0003 of a sample. */
    static constexpr int64 kTicksPerBeat = 82575360;

    const TempoMap* map = nullptr;
    int64 pos = 0;                // the chunk's first sample in the song
    int64 clock = 0;              // ...on the session's clock, in samples
    int64 offset = 0;             // what to add to the song's ticks for the session's
    int64 loopStart = 0, loopEnd = -1, loopStartTick = 0, loopEndTick = 0;   // -1: it doesn't loop

    static int64 ticks (double beats) noexcept   { return (int64) std::llround (beats * (double) kTicksPerBeat); }
    static double beats (int64 t) noexcept       { return (double) t / (double) kTicksPerBeat; }

    /** The session tick a sample of the session's clock falls on, now or later (through the loop). */
    int64 tickAt (int64 n) const noexcept;
    /** ...and the sample a tick plays on. */
    int64 clockAt (int64 tick) const noexcept;
};

/** What a voice plays. */
struct LiveSource
{
    const AudioFileSource* file = nullptr;
    int64 offset = 0;          // where a pass starts in the file
    double pass = 1.0;         // how much of the file one pass covers, in samples
    double perBeat = 24000.0;  // samples of the file to a beat
    double semitones = 0.0;
    bool loop = true;
    int64 key = 0;             // the same for two sources that play the same

    void read (AudioBuffer<float>& into, int64 from, int count) const noexcept;
};

class LiveVoice
{
public:
    explicit LiveVoice (double sampleRate);
    ~LiveVoice();

    /** Free: nobody's. Ready: started for a clip (`key`, at `tempo`), waiting. Busy: the message
        thread is starting it. Playing: the audio thread's. */
    enum State { free, ready, busy, playing };
    std::atomic<int> state { free };
    bool claim (int from, int to) noexcept   { return state.compare_exchange_strong (from, to, std::memory_order_acq_rel); }

    /** Where in the source (in samples from the launch, over every pass) a session sample is. */
    struct Path
    {
        const SessionTime* time = nullptr;   // null: at an even `rate` from `first`
        int64 launchTick = 0;
        double perBeat = 24000.0;
        double at (int64 n) const noexcept   { return SessionTime::beats (time->tickAt (n) - launchTick) * perBeat; }
    };

    /** Gets it ready to be heard from session sample `first`: call run() until isReady(). */
    void begin (const LiveSource&, int64 first, double sourceAtFirst, double rate) noexcept;
    bool isReady() const noexcept            { return next >= first; }
    /** How many samples it still has to run through before that. */
    int64 toDo() const noexcept              { return jmax ((int64) 0, first - next); }
    /** Makes one more piece. */
    void run (const LiveSource&, const Path&) noexcept;
    /** A voice started without knowing when it will be heard: it's from here. */
    void moveTo (int64 newFirst) noexcept    { next += newFirst - first; first = newFirst; }
    /** Its audio for `count` samples from session sample `n`, made as needed. */
    void read (const LiveSource&, const Path&, int64 n, float* left, float* right, int count) noexcept;

    int64 getFirst() const noexcept          { return first; }

    int64 key = 0;            // LiveSource::key it was started for
    double tempo = 0.0;       // the song's, that it was started at
    int64 launchTick = 0;     // the launch it was started for (audio thread)
    bool started = false;     // begin() was called for what it's about to play (audio thread)
    bool retired = false;     // it goes back at the next chunk (audio thread)

    static constexpr int kPiece = 64;

private:
    struct Stretcher;
    std::unique_ptr<Stretcher> st;
    AudioBuffer<float> in, out;
    int64 first = 0, next = 0;       // `out` holds the piece before `next`
    int64 fed = 0;                   // how far into the source it has been given
    double sourceAtFirst = 0.0, leadRate = 1.0, semis = 0.0;
};

/** A track's voices. */
struct LiveVoices
{
    double sampleRate = 0.0;
    std::vector<std::shared_ptr<LiveVoice>> voices;
    static constexpr int kExtra = 5;        // besides one a clip: playing, fading out, starting...
    static constexpr int kMaxSpares = 16;   // clips that keep one started, a track

    /** For the audio thread: one started for this source at about this tempo; else any that can be
        had, not started. Null when they're all playing. */
    LiveVoice* take (int64 key, double tempo) noexcept;
};
} // namespace lathe
