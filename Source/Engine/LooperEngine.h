#pragma once

#include "Engine.h"

// What the engine keeps for the looper on the message thread: for Engine.cpp and LooperEngine.cpp only.

namespace lathe
{
enum SessionCommandType { cmdLaunchSlot = 1, cmdLaunchScene, cmdStopTrack, cmdStopAll, cmdBack, cmdLoopPress, cmdLoopRelease, cmdLoopAction };
inline bool isLoopCommand (int type) noexcept   { return type >= cmdLoopPress && type <= cmdLoopAction; }

/** A looper track's ring and the recordings it has been given (message thread). */
struct Engine::LoopRing
{
    std::shared_ptr<Track> track;
    std::shared_ptr<loops::Ring> ring;
    std::vector<std::unique_ptr<loops::Take>> takes;
    int64 applied = 0;       // the last of its events that's in the song
    bool retired = false;    // the audio thread has nothing to do with it any more
    int64 doneUid = 0;       // the last recording of its that got there
};

/** Rings being folded into one (Engine::startFold): what they play, after their faders, added up from when
    this is made for once round of all of them together. The audio thread writes it, and the message thread
    reads it once it's full. */
struct Engine::FoldJob
{
    int into = -1, beatsInBar = 4;
    std::vector<int> ids, rows;
    std::vector<Clip> clips;            // as they were: a loop that's changed since can't be folded
    std::vector<int64> launched;        // when each began (session clock)
    double tempo = 120.0, rate = 48000.0, beats = 0.0, length = 0.0;   // once round together
    int64 whole = 0;
    int fade = 0;
    AudioBuffer<float> sum;
    int64 from = std::numeric_limits<int64>::min();   // the session clock at its first sample
    std::atomic<int64> got { 0 };

    void add (int id, const AudioBuffer<float>& b, int64 clock, int len) noexcept
    {
        if (std::find (ids.begin(), ids.end(), id) == ids.end())
            return;
        if (from == std::numeric_limits<int64>::min())
            from = clock;
        const int64 at = clock - from;
        const int n = (int) jmin ((int64) len, (int64) sum.getNumSamples() - at);
        if (at >= 0 && n > 0)
            for (int ch = 0; ch < 2; ++ch)
                sum.addFrom (ch, (int) at, b, ch, 0, n);
    }
    void advance (int len) noexcept
    {
        if (from != std::numeric_limits<int64>::min() && got.load (std::memory_order_relaxed) < (int64) sum.getNumSamples())
            got.store (got.load (std::memory_order_relaxed) + len, std::memory_order_release);
    }
    bool isFull() const noexcept   { return got.load (std::memory_order_acquire) >= (int64) sum.getNumSamples(); }
};

/** Keeps pieces of memory ready for the rings (on the disk thread). */
struct Engine::LoopFeeder : private TimeSliceClient
{
    explicit LoopFeeder (Engine& e) : engine (e)   { engine.diskThread.addTimeSliceClient (this); }
    ~LoopFeeder() override                         { engine.diskThread.removeTimeSliceClient (this); }
    void feed()
    {
        const ScopedLock sl (lock);
        engine.loopChunks.fill (kPieces);
    }
    std::atomic<bool> wanted { false };
    static constexpr int kPieces = 32;   // 20 seconds of one ring

private:
    int useTimeSlice() override
    {
        if (wanted)
            feed();
        return 20;
    }
    Engine& engine;
    CriticalSection lock;
};
} // namespace lathe
