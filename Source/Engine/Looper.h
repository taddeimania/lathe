#pragma once

#include "AudioPool.h"
#include "Stretch.h"

namespace lathe::loops
{
//==============================================================================
// The looper's engine (docs/looper-engine.md). A loop is a launch clip with layers, and the Launch
// view's own machinery plays it; what's here is what a looper needs on top: an input that's
// always being kept, recording into memory so a loop comes round on the very sample it closes,
// layers, and what a tap, a hold and a double-tap mean.
//
// Three clocks, all in samples:
//   raw    every sample the interface has handed over, whether or not the song runs
//   clock  the session's clock: only while the song runs
//   loop   from the start of a loop's first pass
//==============================================================================

/** How one length repeats when it isn't a whole number of samples (4 beats at 133 BPM): pass k
    starts on the nearest sample, so a loop is still on the grid after an hour. */
struct Cycle
{
    double length = 1.0;

    int64 startOf (int64 pass) const noexcept    { return (int64) std::llround ((double) pass * length); }
    int64 lengthOf (int64 pass) const noexcept   { return startOf (pass + 1) - startOf (pass); }
    int64 whole() const noexcept                 { return jmax ((int64) 1, (int64) std::llround (length)); }
    void find (int64 at, int64& pass, int64& within) const noexcept
    {
        pass = (int64) std::floor ((double) at / length);
        while (startOf (pass) > at)       --pass;
        while (startOf (pass + 1) <= at)  ++pass;
        within = at - startOf (pass);
    }
};

/** Which part of a recording a layer plays, and where in the loop: `length` samples from
    `offset`, the first of them at loop position `start` (before the loop's own start when it's
    negative: a pickup, heard at the end of each pass). Longer than the loop, it goes round and is
    heard on top of itself. Outside each end it fades over `fade` more samples of the recording. */
struct Window
{
    int64 offset = 0, start = 0, length = 0;
    int fade = 0;

    int64 first() const noexcept   { return start - fade; }
    int64 last() const noexcept    { return start + length + fade; }
    float gainAt (int64 at) const noexcept
    {
        if (at < start)             return at < start - fade ? 0.0f : (float) (at - start + fade) / (float) jmax (1, fade);
        if (at < start + length)    return 1.0f;
        return at >= start + length + fade ? 0.0f : (float) (start + length + fade - at) / (float) jmax (1, fade);
    }
    int passes (double loopLength) const noexcept   { return 1 + (int) ((double) (last() - first()) / jmax (1.0, loopLength)); }
};

/** The crossfade at a loop's seam: 5 ms, less for a very short loop. */
int seamFade (double sampleRate, double loopLength) noexcept;
constexpr double kMinFreeSeconds = 0.02, kMaxSeconds = 600.0;
constexpr int kMaxLayers = 1024;

//==============================================================================
/** Memory for recordings, in pieces made on another thread so the audio thread only picks them up. */
struct Chunk
{
    static constexpr int kSize = 1 << 15;
    float data[2][kSize] {};
};

class ChunkStore
{
public:
    ~ChunkStore();
    /** Makes sure this many are waiting. One thread at a time, not the audio thread. */
    void fill (int wanted);
    Chunk* take() noexcept;       // audio thread; null if there are none
    int getNumReady() const noexcept   { return fifo.getNumReady(); }
    static constexpr int kMost = 256;
private:
    AbstractFifo fifo { kMost + 1 };
    std::array<Chunk*, kMost + 1> ready {};
};

/** Audio in memory. A piece that isn't there is silence. */
struct Tape
{
    std::vector<Chunk*> chunks;   // sized up front

    ~Tape()   { clear(); }
    void clear();                 // not on the audio thread
    bool ensure (int64 from, int64 to, ChunkStore&) noexcept;   // false: out of memory for now
    /** Both add. `keep`: how much of what's there stays under each sample (null: all of it). */
    void write (int64 at, const float* l, const float* r, int n, const float* keep = nullptr) noexcept;
    void read (int64 at, float* l, float* r, int n, float gain = 1.0f) const noexcept;
};

/** What a layer going round on top of itself keeps of its earlier rounds, sample by sample: in memory while it's
    recorded, and the same again when it's made from its file. */
class FadeWalk
{
public:
    FadeWalk (const std::vector<LoopFade>& f, const Window& w, double loopLength) noexcept : fades (f), window (w), length (jmax (1.0, loopLength)) {}
    /** At a place on the window's own line (window.start: where the layer begins). */
    float keepAt (int64 at) noexcept;
private:
    const std::vector<LoopFade>& fades;
    const Window window;
    const double length;
    int64 from = 0, to = -1;     // the round worked out last
    float now = 0.0f, before = 0.0f;
};

/** One recording: what's in memory, and the WAV being written beside it by the disk thread, which
    opens the file when the first sound comes (so a tap that turns out to be a stop leaves none). */
class Take : private TimeSliceClient
{
public:
    Take (TimeSliceThread&, double sampleRate);
    ~Take() override;

    /** Where its file goes, and what it's called: any time before it starts. */
    void setTarget (const File& folder, const String& name);
    // set before the audio thread gets it
    int64 room = -1;             // tests: the disk is full after this many samples

    // the audio thread
    Tape tape;
    int channels = 2;
    int64 silence = 0;           // samples of nothing before what's in the file's queue
    /** What it is, for the note that brings it back after a crash: set before `started`. */
    struct Origin
    {
        bool first = true, free = false, once = false, half = false, reverse = false;
        int64 uid = 0, scene = 0;
        int row = 0, bars = 0, beatsInBar = 4, pass = 0;
        int64 offset = 0, start = 0;   // as the layer's (LoopLayer)
        double perBeat = 24000.0, bpm = 120.0;
        double length = 0.0;           // a layer: its loop's, in samples as it was going round
        float fade = 0.0f;             // a layer: what Fade was when it began
    } origin;
    /** What Fade was each time round, for a layer (room is kept for many changes: the audio thread never allocates).
        The message thread may read it once the recording has been sent. */
    std::vector<LoopFade> fades;
    void addFade (float amount) noexcept;
    void push (const float* l, const float* r, int n) noexcept;
    void end() noexcept          { ended.store (true, std::memory_order_release); }
    std::atomic<bool> overflow { false };
    std::atomic<bool> dropped { false };    // not wanted: the message thread deletes it
    std::atomic<bool> inUse { false };      // the audio thread (or the song's snapshot) plays its tape
    std::atomic<bool> started { false };

    // any other thread
    /** Everything is in the file, or as much of it as could be. */
    bool isWritten() const noexcept   { return closed.load (std::memory_order_acquire); }
    bool isCaughtUp() const noexcept  { return fifo.getNumReady() == 0 || hasFailed(); }   // (tests)
    bool hasFailed() const noexcept   { return failed.load (std::memory_order_acquire); }
    int64 getWritten() const noexcept { return written.load (std::memory_order_acquire); }
    File getFile() const;
    /** Stops writing and deletes the file. */
    void discard();

private:
    int useTimeSlice() override;
    void openFile();

    TimeSliceThread& thread;
    const double rate;
    AbstractFifo fifo;
    std::vector<float> queue[2];
    std::atomic<bool> ended { false }, closed { false }, failed { false };
    std::atomic<int64> written { 0 };
    int64 padded = 0, flushedAt = 0;
    std::unique_ptr<AudioFormatWriter> writer;
    mutable CriticalSection fileLock;
    File file, folder;
    String name;
};

//==============================================================================
/** A layer worn down to one pass: for one that went round many times (Edit's layer that was left
    adding). Made in the background, and kept with the stretched audio. */
struct Fold
{
    enum State { working = 0, ready = 1, failed = 2 };
    File file;
    Window window;               // in `file`
    std::atomic<int> state { working };
};
/** More passes than this are folded. */
constexpr int kFoldPasses = 6;
Window foldWindow (double loopLength, int fade) noexcept;
File foldFileFor (const File& source, const Window&, double loopLength, const std::vector<LoopFade>& = {});
Result renderFold (const File& source, const Window&, double loopLength, const File& dest, const std::function<bool()>& stop = {},
                   const std::vector<LoopFade>& = {});

/** One layer, ready to play. */
struct LayerPlay
{
    int64 uid = 0;
    Window window;
    double length = 1.0;         // the loop's length where this was recorded: at half speed it's twice as long
    bool half = false, reverse = false;
    float gain = 1.0f;
    float leaves = 1.0f;         // how much is left of the layers before it, now that this one's been added (Fade)
    bool muted = false, undone = false;
    std::shared_ptr<AudioFileSource> source;
    std::shared_ptr<StretchedAudio> stretched;
    std::shared_ptr<Fold> fold;
    bool waiting = false;        // its fold isn't ready: nothing to play from the file yet
    const Tape* tape = nullptr;  // from memory instead
    bool ring = false;
    mutable float rtGain = 1.0f; // where its gain is now (the track's render thread)

    const AudioFileSource* file() const noexcept
    {
        return stretched != nullptr ? (stretched->isReady() ? stretched->audio.get() : nullptr) : source.get();
    }
};

/** A loop, ready to play: read-only once it's made, apart from the layers' rtGain. */
struct LoopPlay
{
    double length = 1.0;         // at normal speed
    bool half = false, reverse = false, free = false, once = false;
    std::vector<LayerPlay> layers;

    Cycle cycle() const noexcept   { return { half ? length * 2.0 : length }; }
    /** How long before its start a pass is already heard (a pickup, or just the seam). */
    int64 leadIn() const noexcept;
    bool isReady() const noexcept;
};

/** What a loop sounds like, `n` samples from `within` a pass (which doesn't end before them): adds
    into l and r. `onlyLead`: just what's heard before the loop comes round. `work`: 2 channels of
    workSize (n) samples. Nothing here allocates. */
int workSize (int n) noexcept;
void addLayer (const LayerPlay&, bool half, bool reverse, double loopLength, int64 passLength, int64 within, int n,
               float* l, float* r, float* const* work, float from, float to, bool onlyLead = false) noexcept;

/** A loop by itself, from `elapsed` samples after its first pass began (in the arrangement, and its exports):
    adds into l and r. */
void renderLoop (const LoopPlay&, int64 elapsed, int n, float* l, float* r, float* const* work) noexcept;

//==============================================================================
/** What's set for a ring, for the audio thread. */
struct Setup
{
    int bars = 0;                // 0: Auto
    int beats = 4;               // in a bar
    bool free = false, once = false, onSound = false, thenAdd = false;
    float threshold = 0.03f;
    float fade = 0.0f;           // what older layers lose each time round, now
};

enum class State { empty = 0, listening, armed, recording, closing, starting, playing, adding, stopped };
/** "Recording", "Adding a layer"... */
String stateName (State);

enum class Action { none = 0, play, stop, undo, redo, clear, cancel, layer };

/** What the audio thread tells the message thread, in order. */
struct Event
{
    enum Type { none = 0, recorded, layerAdded, undid, redid, cleared, nothingHeard };
    int type = none;
    int64 seq = 0, uid = 0, scene = 0;
    Take* take = nullptr;
    Window window;
    double length = 0.0;         // the loop's, in samples, at normal speed
    double beats = 0.0;          // ...in beats (0: Free)
    double bpm = 0.0;
    bool half = false, reverse = false, free = false, once = false;
    int bars = 0, beatsInBar = 4, pass = 0;
};

/** One chunk, as the looper sees it. */
struct Turn
{
    int64 clock = 0, raw = 0;
    int len = 0;
    bool rolling = false, started = false;   // started: the song's first chunk
    double rate = 48000.0, perBeat = 24000.0, bpm = 120.0;
    int64 pos = 0;               // on the song's timeline
    double startBeats = 4.0;     // "Loops start on"; 0: none
    int64 heardLate = 0;         // how long after it's rendered a sound is heard
    int64 offset = 0;            // ...and after that, how long until what's played to it arrives
    int64 freeOffset = 0;        // from a sound to its arrival
    bool steady = true;          // one tempo
    bool byTap = false;          // a tap started the song

    int64 rawAt (int64 at) const noexcept     { return at - clock + raw; }
    int64 clockAt (int64 at) const noexcept   { return at - raw + clock; }
};

/** What plays the loops: the track's launch state (Engine::advanceSession). */
struct Player
{
    virtual ~Player() = default;
    virtual const LoopPlay* loopIn (int row) const noexcept = 0;   // null: none there
    virtual bool isFilled (int row) const noexcept = 0;            // with any clip
    virtual int64 sceneOf (int row) const noexcept = 0;
    virtual int playing() const noexcept = 0;
    virtual int64 launchedAt() const noexcept = 0;
    virtual int queued() const noexcept = 0;
    /** Plays from `at` (now, if that's gone by), as if it had started at `epoch`. */
    virtual void play (int row, int64 at, int64 epoch) noexcept = 0;
    virtual void stop() noexcept = 0;
    virtual void silenceArrangement() noexcept = 0;
    virtual void stopSong() noexcept = 0;
};

//==============================================================================
/** A ring: one looper track's input, its recordings that aren't in the song yet, and the button.
    Kept from one snapshot of the song to the next. */
class Ring
{
public:
    Ring (double sampleRate, bool listens);
    ~Ring();

    const double rate;
    const bool listens;          // keeps its input (a looper track; not just a track with a loop in it)

    /** Recordings ready to use, got ready by the message thread, and the ones it owns. */
    void addSpare (Take*);
    int getNumSpares() const noexcept   { return spares.getNumReady(); }
    AbstractFifo events { 129 };
    std::array<Event, 129> eventQueue;

    // --- the audio thread, before the tracks render
    void begin (const Turn&, const Setup&, ChunkStore&, Player&) noexcept;
    void press (const Turn&, const Setup&, Player&, int row, int64 raw) noexcept;
    void release (const Turn&, Player&, int64 raw) noexcept;
    void act (const Turn&, const Setup&, Player&, int row, Action) noexcept;
    /** The song stopped: recordings that have no length go, a layer ends here. */
    /** The song plays its arrangement next, not this. */
    void forgetPlaying() noexcept   { resume = false; }
    void songStopped (const Turn&, Player&) noexcept;
    /** Would pressing start the song? */
    bool pressNeedsSong (const Setup&, const Player&, int row) const noexcept;
    bool heardItsStart() const noexcept   { return onSoundStopped; }
    State getState (const Player&, int64 clock) const noexcept;

    /** A loop that isn't in the song yet, for the launch state to play (row -1: none). */
    int liveRow() const noexcept          { return live.row; }
    double liveLength() const noexcept    { return live.length; }
    bool isCleared (int r) const noexcept { return clearedRow >= 0 && r == clearedRow; }
    bool once() const noexcept            { return live.once; }

    /** A new snapshot of the song holds everything up to this event: recordings that are in it
        play from there now. `find` gives the snapshot's loop in a scene. With the audio thread out. */
    void handOver (int64 appliedSeq, const std::function<LoopPlay* (int64 scene)>& find,
                   const std::function<int (int oldRow)>& rowNow);

    // --- while the track renders
    void listen (const float* l, const float* r, int n, int64 raw) noexcept;
    /** The loop in `row`, `elapsed` samples after its start: adds into l and r. */
    void render (const LoopPlay*, int row, int64 elapsed, int n, float* l, float* r, float* const* work,
                 bool onlyLead = false, bool fading = false) noexcept;   // fading: after a stop, whatever has become of it
    int64 leadIn (const LoopPlay*, int row) const noexcept;
    /** The input is one channel: recordings are mono files. (The audio thread, before the tracks render.) */
    bool mono = false;

    // --- for the screen: any thread
    std::atomic<int> shownState { 0 }, shownRow { -1 }, shownLayers { 0 }, shownUndone { 0 };
    std::atomic<double> shownBeats { 0.0 }, shownLength { 0.0 };   // in samples when Free
    std::atomic<float> shownLevel { 0.0f };
    std::atomic<bool> busy { false };   // something of it isn't in the song yet
    std::atomic<bool> recordingNow { false };
    // why a tap didn't record (the message thread says so, and clears them)
    std::atomic<bool> noRoom { false };        // nothing was ready to record into
    std::atomic<bool> tempoChanges { false };  // the song has a tempo lane
    std::atomic<bool> outOfMemory { false };

private:
    struct Live   // a recording under way, or not yet in the song
    {
        Take* take = nullptr;
        bool first = false, sent = false, dropped = false;
        int row = -1;
        int64 scene = 0;
        int64 from = 0, next = 0, until = -1;   // raw: its first sample, the next to come, and the end (-1: still going)
        int64 streamAt = 0;        // where `from` is, on the loop's own clock
        int64 begun = 0, endAt = -1;   // layers: on the loop's clock
        int64 pickup = 0;          // sound from before the loop's start, for its end...
        bool onTop = false;        // ...on top of what's played there (else instead of it)
        // first ones: how the loop was made
        bool free = false, once = false;
        int bars = 0, beats = 4;
        double perBeat = 24000.0, bpm = 120.0;
        int64 rounds = 0;          // layers: how many times round take->fades has
        int64 goneAt = -1;         // dropped: when its fade-out is surely over
        float peak = 0.0f;
        int64 seq = 0;
        LayerPlay play;
    };
    struct Change { int64 uid = 0, seq = 0; bool undone = false; };

    Live* newLive() noexcept;
    void drop (Live&) noexcept;
    Live* find (int64 uid) noexcept;
    void send (Event) noexcept;
    bool isUndone (const LayerPlay&) const noexcept;
    /** How much a layer on its way into the song leaves of the ones before it, at a place on the loop's clock. */
    float leavesAt (const Live&, int64 at) const noexcept;
    void setUndone (int64 uid, int64 scene, bool) noexcept;
    bool hasLoop (const Player&, int row) const noexcept;
    bool flip (const Player&, bool undo, bool either) noexcept;
    void beginRecording (const Turn&, const Setup&, Player&, int row, int64 start, int64 arrival, int64 pickup, bool onTop = false) noexcept;
    int64 runUp (const Turn&) const noexcept;
    void closeAt (const Turn&, Player&, int64 end) noexcept;
    void closeOnBar (const Turn&, Player&, int64 heard) noexcept;
    void cancelRecording (Player&) noexcept;
    void startLayer (const Turn&, Player&, int64 at) noexcept;
    void endLayer (const Turn&, int64 at) noexcept;
    void dropLayer (Live*) noexcept;
    void playIt (const Turn&, const Setup&, Player&, int64 heard) noexcept;
    void clear (Player&) noexcept;
    void endLive() noexcept;
    void hold (const Turn&, Player&) noexcept;
    void chooseRow (const Player&, int asked) noexcept;
    void heard (const Turn&, const Setup&, Player&) noexcept;
    double passLength (const Player&) const noexcept;
    int64 gridStart (const Turn&, int64 heard) const noexcept;
    double beatAt (const Turn&, int64 clock) const noexcept;
    int64 clockAtBeat (const Turn&, double beat) const noexcept;
    void finishTakes (const Turn&, Player&) noexcept;
    void pull (Live&, int64 upTo) noexcept;

    // the input, always being kept
    std::vector<float> input[2];
    int64 inputMask = 0, inputFrom = -1, inputTo = -1;

    AbstractFifo spares { 17 };
    std::array<Take*, 17> spareTakes {};
    std::array<Live, 24> lives;
    std::array<Change, 48> changes;
    int numChanges = 0;
    int64 seq = 0, nextUid = 0;
    float fadeNow = 0.0f;        // the Fade knob, as of this chunk

    int row = -1;                // the loop the button means
    struct { int row = -1; double length = 0.0; bool once = false; int64 silentBefore = 0; } live, tail;   // tail: one that's gone, fading out
    int clearedRow = -1;
    int64 clearedSeq = 0;

    struct Rec
    {
        bool on = false, tapped = false, free = false, once = false, thenAdd = false, silenced = false;
        Live* take = nullptr;
        int64 start = 0, end = -1, arrival = 0;   // on the clock; arrival: raw, of the start's sound
        double length = 0.0;
        int bars = 0, beats = 4;
        double perBeat = 24000.0, bpm = 120.0;
    } rec;
    Live* dub = nullptr;
    int64 lastFirst = 0;         // the last loop recorded, so a double-tap can still cancel it

    bool listening = false;
    int64 listenFrom = 0;
    float listenThreshold = 1.0f;
    int64 onset = -1;            // raw: where it heard something
    bool onSoundStopped = false; // the song has to start: it heard something
    bool resume = false;         // was playing when the song stopped

    bool down = false, holdDone = false, startedSong = false;
    int64 downAt = 0, lastPress = -1;
    State was = State::empty, firstWas = State::empty;
    int64 pressLayer = 0;        // the layer the last press started
    int64 endedLayer = 0;        // ...or ended
    bool undoneWas = false;
};
} // namespace lathe::loops
