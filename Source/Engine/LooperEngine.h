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
