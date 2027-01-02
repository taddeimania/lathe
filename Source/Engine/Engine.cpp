#include "Engine.h"
#include "LooperEngine.h"
#include "Mp3Writer.h"
#include "RenderPool.h"
#include "Stretch.h"
#include "LiveStretch.h"
#include "TakeNote.h"
#include "../Host/RemotePlugin.h"
#include "../Devices/LoopEffects.h"
#include <bitset>
#if JUCE_MAC
 #include <sys/sysctl.h>
#endif

namespace lathe
{
//==============================================================================
// Render snapshot
//==============================================================================

/** Fixed delay used for plug-in delay compensation. Processes a stereo buffer in place. */
struct DelayLine
{
    AudioBuffer<float> buffer;
    int size = 0, writePos = 0, delay = 0;

    void prepare (int delaySamples)
    {
        delay = jmax (0, delaySamples);
        size = delay + 1;
        writePos = 0;
        if (delay > 0)
        {
            buffer.setSize (2, size);
            buffer.clear();
        }
    }

    void clear()   { if (delay > 0) buffer.clear(); writePos = 0; }

    /** Carries on from another one of the same length. */
    void takeOver (DelayLine& o) noexcept
    {
        if (delay > 0 && o.delay == delay)
        {
            std::swap (buffer, o.buffer);
            writePos = o.writePos;
        }
    }

    void process (AudioBuffer<float>& io, int n) noexcept
    {
        if (delay <= 0)
            return;

        for (int ch = 0; ch < 2; ++ch)
        {
            auto* data = io.getWritePointer (ch);
            auto* ring = buffer.getWritePointer (ch);
            int w = writePos;

            for (int i = 0; i < n; ++i)
            {
                ring[w] = data[i];
                int r = w - delay;
                if (r < 0) r += size;
                data[i] = ring[r];
                if (++w == size) w = 0;
            }
        }

        writePos = (writePos + n) % size;
    }
};

struct RenderClip
{
    int64 start = 0, end = 0, sourceOffset = 0;
    float gain = 1.0f;
    std::shared_ptr<AudioFileSource> source;
    /** A clip with a tempo or pitch change plays this instead of `source` (sourceOffset is then
        into it), and nothing until it's rendered. */
    std::shared_ptr<StretchedAudio> stretched;
    /** Another clip of the same file (and the same tempo and pitch) ends where this one starts, or
        starts where it ends: they play straight on, with no fade there (a split clip, a loop laid
        end to end, a recorded launch clip's passes). */
    bool joinStart = false, joinEnd = false;
    /** A loop plays its layers instead, from this far into it. */
    std::shared_ptr<loops::LoopPlay> loop;
    int64 loopAt = 0;
};

struct RenderMidi
{
    int64 sample = 0;
    uint8 data[3] {};
    uint8 size = 0;
    /** A note that plays by chance: its on and off share a number (an index into
        RenderTrack::skipped), and the on rolls whether both happen. -1: always. */
    int32 pair = -1;
    float chance = 1.0f;
};

struct RenderPlugin
{
    std::shared_ptr<PluginSlot> slot;
    AudioPluginInstance* processor = nullptr;
    int numChannels = 2;
    int latencyBefore = 0;   // the latency of the plug-ins before it on its track (its input is this late)
};

struct RenderSend
{
    std::shared_ptr<Send> send;
    int busIndex = 0;
};

/** A launch clip, compiled for playback. Its positions count from the start of a pass, in the
    session's units (RenderGraph::unitsPerBeat): samples, or ticks of a beat when the song's tempo
    changes. */
struct RenderSlot
{
    bool filled = false, midi = false;
    /** Audio at its own speed when the song's tempo changes: a pass is so many samples, whatever
        the beat does. `length` (and `followAfter`, when followsAtEnd) is in samples then. */
    bool timed = false, followsAtEnd = false;
    /** Audio that follows a tempo that changes: it's stretched as it plays. */
    bool live = false;
    LiveSource source;
    std::shared_ptr<AudioFileSource> sourceFile;   // keeps source.file
    int64 length = 1;               // a pass
    double lengthPerBeat = 1.0;     // of `length`, for a clip that's `timed`
    bool loop = true;
    double quantizeBeats = -1.0;    // when it launches; -1: the song's setting
    int64 followAfter = 0;          // from its launch to its follow action; 0: none
    FollowAction actionA = FollowAction::none, actionB = FollowAction::none;
    int chanceA = 100, targetA = 0, targetB = 0;   // targets: 0-based rows
    std::vector<RenderMidi> events;  // before `length`, sorted (note-offs first at a sample)
    std::vector<uint8> skipped;      // chance notes (as RenderTrack::skipped)
    RenderClip audio;                // start 0, end `length`
    std::shared_ptr<loops::LoopPlay> looped;   // a loop: its layers play
};

constexpr int kQueuedStop = -2;
constexpr int kSessionFade = 64;    // samples: a launch fades in, a switch fades the old clip out
constexpr int kMaxSegments = 32;
constexpr int64 kNoEpoch = std::numeric_limits<int64>::min();   // (a Free loop can begin a moment before the song does)
constexpr int kLoopSwitch = 256;    // a loop turned round, or retimed, crossfades over this

/** What a track is doing in the session. Lives in its RenderTrack, and installGraph hands it on
    to the next snapshot (rows by scene tag, positions kept in beats), so editing doesn't stop
    what plays. The audio thread changes it, in advanceSession only. */
struct SessionPlay
{
    bool overriding = false;     // the arrangement is silent
    int playing = -1;            // row
    // Times on the session's clock are in its units (RenderGraph::unitsPerBeat); the ones that say
    // so are always in samples.
    int64 launchedAt = 0;        // when it (re)started: pass 0 begins here
    int64 launchedSample = 0;    // ...in samples
    int64 followAt = -1;         // its follow action, -1: none
    int64 followSample = -1;     // ...in samples, for a clip that's `timed` and followed at its end
    LiveVoice* voice = nullptr;  // stretches the clip as it plays (RenderSlot::live)
    LiveVoice* upVoice = nullptr;   // started for the next launch: this row, at this time
    int upRow = -1;
    int64 upAt = -1;
    int queued = -1;             // row, kQueuedStop, or -1
    int64 queuedAt = 0;
    bool queuedRecord = false;   // the queued launch records into an empty slot
    bool awaitingClip = false;   // plays a take that isn't in the snapshot yet
    bool needFlush = false;      // end the held notes at the next chunk (a row went away)
    // recording into a slot
    SlotTake* take = nullptr;
    int recRow = -1;
    int64 recStart = -1, recStopAt = -1;   // in samples
    int64 recStartUnit = 0;                // ...and in the session's units
    // the old clip's fade-out after a switch (audio)
    int tailRow = -1;
    int64 tailElapsed = 0;       // in samples
    int tailLeft = 0;
    LiveVoice* tailVoice = nullptr;
    int64 tailLaunch = 0;        // its launchedAt
    // notes on at the instrument: the launch clip's, and the arrangement's
    std::bitset<128> held, arrHeld;
    float arrGain = 1.0f;        // the arrangement's audio, ramped when it's silenced or comes back
    Random dice;                 // follow actions' chance
    // the looper
    bool stopNow = false;        // the clip stops at the next chunk's start
    int64 epoch = kNoEpoch;      // the queued launch counts its passes from here (a sample; kNoEpoch: from the launch)
    int leadRow = -1;            // what's heard before the queued loop comes in: for which launch, and since when
    int64 leadAt = 0, leadStart = -1;
    int64 fadeInAt = -1;         // it came in part of the way through: a fade from this sample
    int prevLeft = 0;            // the loop as it was before it was turned round or retimed is still fading
    int64 prevLaunched = 0;
    // what was last written to the launch log while recording (logLaunches): which log, the row
    // (-1: none), the arrangement silent, and where the clip's first pass began (song samples)
    int64 logGen = 0;
    int logRow = -1;
    bool logOverriding = false;
    int64 logLaunch = 0;
    bool logArmed = false;

    bool idle() const noexcept
    {
        return ! overriding && playing < 0 && queued == -1 && tailLeft <= 0 && take == nullptr && ! needFlush && arrGain >= 1.0f && ! stopNow;
    }
};

/** A stretch of the chunk in which the track plays one thing. */
struct SessionSegment
{
    int from = 0, to = 0;
    int row = -1;                // the launch clip playing, or -1
    int64 elapsed = 0;           // since it launched, at `from` (the session's units)
    bool arrangement = true;     // the arrangement plays here
    bool flush = false;          // end the launch clip's held notes at `from`
    int64 start = 0, end = 0;    // from and to on the session's clock (its units)
    int64 launchedAt = 0;
    int64 elapsedSamples = 0;    // since it launched, in samples
    LiveVoice* voice = nullptr;
};

struct RenderTrack
{
    std::shared_ptr<Track> track;
    std::shared_ptr<TrackGroup> group;   // read live: group mute/solo
    TrackKind kind = TrackKind::audio;
    std::vector<RenderClip> clips;
    std::vector<RenderMidi> midiEvents;
    std::vector<uint8> skipped;    // per chance note: this time round its on didn't play (audio thread)
    Random chanceDice;             // rolls them (audio thread)
    std::vector<RenderPlugin> plugins;
    std::vector<RenderSend> sends;
    size_t eqAfter = 0;            // the channel EQ runs after this many of plugins (Track::eqIndex)

    int inputChannel = -1;
    bool inputStereo = false;
    int inputTrack = -1;           // index in RenderGraph::tracks: record/monitor what that track plays
    std::vector<int> receivers;    // tracks taking their input from this one
    AudioBuffer<float> tap;        // this block's sound after plug-ins and EQ (when an audio track listens)

    // MIDI tracks: notes are "tapped" right after the last plug-in that generates MIDI (an
    // arpeggiator, a step sequencer...) and before the first instrument; -1 = before any plug-in.
    int midiTapAfter = -1;
    bool recordGenerated = false;  // a plug-in generates notes: record what it hands on, not the input
    String generatorName;
    bool tapMidi = false;          // a MIDI track takes its input from this one
    MidiBuffer midiTap;            // this block's notes at the tap
    int midiInput = -1;            // -1 = all devices, -2 = none, else device index
    int midiInputChannel = 0;      // 0 = every channel of the device(s), else 1..16 only
    MidiOutput* midiOut = nullptr;
    int midiChannel = 1;

    OutputRoute::Kind outKind = OutputRoute::Kind::master;
    int outBus = -1, outChannel = 0;
    bool outStereo = true;

    int latency = 0;
    DelayLine align;     // lines this track up with the slowest one at its level
    DelayLine direct;    // adds the return-track latency for signals going straight out

    int numChannels = 2;
    AudioBuffer<float> buffer;
    MidiBuffer midi;
    MidiBuffer midiPiece, midiSplit;   // a plug-in's pass split for automation (runPlugin)
    AudioBuffer<float> scratch;     // this track's own temp buffer (clip reading), so tracks can render at once
    bool heardElsewhere = false;    // set while rendering, used while mixing (see renderTrack)
    float costUs = 0.0f;            // how long rendering takes (running average), to hand out heavy tracks first

    RecordTake* take = nullptr;       // set while recording
    MidiTake* midiTake = nullptr;
    RecordTake* print = nullptr;      // ...and while this track is being printed (Engine::printWhenRecording)
    bool printedOver = false;         // a print is replacing what's on this one: it's silent meanwhile

    // the session (docs/launch.md)
    std::vector<RenderSlot> slots;    // by row (Edit::scenes)
    SessionPlay session;
    // this chunk, from advanceSession: no segments = the arrangement as always
    std::array<SessionSegment, kMaxSegments> segs;
    int numSegs = 0;
    int tailFrom = 0, tailCount = 0, tailRow = -1;   // the fade-out to render this chunk
    int64 tailElapsed = 0;
    LiveVoice* tailVoice = nullptr;
    int64 tailLaunch = 0;
    std::shared_ptr<LiveVoices> live;  // for clips stretched as they play (RenderSlot::live)
    int liveRow = -1;                  // a launch that's coming: prepareLiveLaunch gets its voice ready
    int64 liveAt = 0;
    int tailDone = 0;                  // samples of the fade already played before this chunk
    int recFrom = 0, recTo = 0;        // the slot recording's samples in this chunk
    SlotTake* recTake = nullptr;
    int64 chunkClock = 0;              // the session clock at the chunk's start, in samples
    float arrGainStart = 1.0f;         // the arrangement's gain at the chunk's start

    // the looper: for a looper track, or one with a loop in a slot
    std::shared_ptr<loops::Ring> ring;
    loops::Setup loopSetup;
    std::shared_ptr<PluginSlot> loopEffects;       // its Loop Effects, whose Fade knob the ring reads
    std::atomic<float>* loopFade = nullptr;
    /** What's set for the ring, with Fade where its knob is now. */
    loops::Setup ringSetup() const noexcept
    {
        auto s = loopSetup;
        if (loopFade != nullptr && ! loopEffects->bypassed.load (std::memory_order_relaxed))
            s.fade = loopFade->load (std::memory_order_relaxed);
        if (s.fade < 0.005f)
            s.fade = 0.0f;
        return s;
    }
    int64 loopSeq = 0;                 // what this snapshot has of what the ring has done
    int loopOffset = 0, loopFreeOffset = 0;   // loops::Turn
    RenderSlot liveLoop;               // the loop that isn't in the song yet, as a slot
    std::shared_ptr<loops::LoopPlay> prevLoop;
    AudioBuffer<float> loopWork, loopMix;
    int leadRow = -1, leadFrom = 0, leadCount = 0, leadSince = 0;   // this chunk's sound before a loop comes in
    int64 leadElapsed = 0;

    /** What a row plays, if anything: the song's clip, or the ring's own loop. */
    const RenderSlot* slotAt (int row) const noexcept
    {
        if (row < 0 || row >= (int) slots.size())
            return nullptr;
        if (ring != nullptr)
        {
            if (ring->liveRow() == row)  return &liveLoop;
            if (ring->isCleared (row))   return nullptr;
        }
        return slots[(size_t) row].filled ? &slots[(size_t) row] : nullptr;
    }
    bool isLoop (int row) const noexcept
    {
        const auto* sl = slotAt (row);
        return ring != nullptr && sl != nullptr && (sl == &liveLoop || sl->looped != nullptr);
    }
};

/** A cue mix: channels are tapped after their plug-ins, before their main fader. */
struct RenderCue
{
    std::shared_ptr<CueMix> cue;
    std::vector<std::shared_ptr<CueLevel>> trackLevels;   // parallel to RenderGraph::tracks; null = not heard directly
    std::vector<std::shared_ptr<CueLevel>> busLevels;     // parallel to RenderGraph::buses
    AudioBuffer<float> trackSum, sum;
    DelayLine trackDelay;   // lines tracks up with the returns (return plug-in latency)
};

/** The automation lanes, compiled for playback (Model/Automation.h). Built on the message
    thread from the edit; swapped in whole (Engine::updateAutomation) so editing a point doesn't
    rebuild the graph. The audio thread only reads it. */
struct AutomationSet
{
    struct Lanes
    {
        const AutoCurve* volume = nullptr;
        const AutoCurve* pan = nullptr;
        const AutoCurve* mute = nullptr;
        std::vector<std::pair<const Send*, const AutoCurve*>> sends;

        const AutoCurve* sendCurve (const Send* s) const noexcept
        {
            for (auto& [send, curve] : sends)
                if (send == s)
                    return curve;
            return nullptr;
        }

        /** A plug-in parameter lane, resolved to what it sets. */
        struct Param
        {
            const PluginSlot* slot = nullptr;
            AudioProcessorParameter* param = nullptr;
            const AutoCurve* curve = nullptr;
            const std::atomic<bool>* overridden = nullptr;
            // How it's set: a built-in device also gets its raw value (what its sound reads); a
            // plug-in run separately gets a change in the next block's table (RemoteShared).
            std::atomic<float>* deviceRaw = nullptr;
            RangedAudioParameter* ranged = nullptr;
            RemotePluginInstance* remote = nullptr;
            int index = 0;
            mutable float last = -1.0f;   // what it was set to last (the track's render thread only)
        };
        std::vector<Param> params;   // in chain order
    };

    std::vector<std::unique_ptr<AutoCurve>> curves;
    // Kept alive while the set is (the parameters belong to their plug-ins). Declared before the
    // watches, so those stop listening first.
    std::vector<std::shared_ptr<PluginSlot>> slots;
    std::vector<std::shared_ptr<std::atomic<bool>>> flags;
    std::vector<std::unique_ptr<AudioProcessorParameter::Listener>> watches;
    std::vector<std::pair<const Track*, Lanes>> byTrack;   // sorted by track

    const Lanes* find (const Track* t) const noexcept
    {
        auto it = std::lower_bound (byTrack.begin(), byTrack.end(), t,
                                    [] (const std::pair<const Track*, Lanes>& e, const Track* k) { return std::less<const Track*>() (e.first, k); });
        return it != byTrack.end() && it->first == t ? &it->second : nullptr;
    }
};

struct RenderGraph
{
    double sampleRate = 0.0;
    int maxBlock = 0;
    TempoMap map;                    // where the song's beats fall
    double samplesPerBeat = 0.0;     // at the song's start: everywhere, when map.isConstant()
    double beatsPerClick = 1.0;
    int clicksPerBar = 4;

    bool loop = false;
    int64 loopStart = 0, loopEnd = 0;
    // for the plug-ins' play head (installGraph hands them over)
    int timeSigNum = 4, timeSigDen = 4;
    double loopStartBeats = 0.0, loopEndBeats = 0.0;

    std::vector<RenderTrack> tracks, buses;
    std::vector<size_t> order;     // processing order of tracks: a track's input source comes first
    // For rendering in parallel: tracks grouped by dependency. Level 0 takes no other track as
    // its input; level n takes its input from level n-1. Each level is sorted heaviest first
    // before it's handed out (audio thread). Buses all depend only on the tracks.
    std::vector<std::vector<size_t>> levels;
    std::vector<size_t> busTasks;
    RenderTrack master;
    int trackLatency = 0, busLatency = 0, masterLatency = 0;

    std::vector<RenderCue> cues;
    AudioBuffer<float> scratch, click;

    // the session: the scenes' tags in row order (to find rows again after a rebuild), and the
    // song's launch quantize
    std::vector<String> sceneUids;
    std::vector<int64> sceneTags;   // their hashes, for the launch log (no strings on the audio thread)
    double launchQuantizeBeats = 4.0;
    double loopStartBeat = 4.0;   // "Loops start on", in beats (0: at once)
    /** What the session's clock counts in: samples, or ticks of a beat when the song's tempo
        changes (inBeats: SessionTime::kTicksPerBeat). `time` is the chunk's (advanceSession). */
    bool inBeats = false;
    double unitsPerBeat = 0.0;
    int64 loopStartTick = 0, loopEndTick = 0;
    SessionTime time;

    std::unique_ptr<AutomationSet> automation;
    // Per-sample work for automation, used only in the ordered mixing pass (never in parallel).
    std::vector<float> autoGain, autoPan, autoMute, autoL, autoR, autoSend;
};

namespace
{
    const AutomationSet::Lanes* lanesFor (const RenderGraph& g, const Track& t) noexcept
    {
        return g.automation != nullptr ? g.automation->find (&t) : nullptr;
    }

    /** A mute lane decides whether the track is muted (instead of its mute button). */
    bool muteFromLane (const RenderGraph& g, const Track& t) noexcept
    {
        const auto* lanes = lanesFor (g, t);
        return lanes != nullptr && lanes->mute != nullptr && ! t.muteOverridden.load();
    }

}

//==============================================================================
// Recording
//==============================================================================
namespace
{
    /** What the disk thread tells the message thread about a take's file. */
    struct DiskState
    {
        std::atomic<bool> failed { false };   // a write didn't work: the disk is full, or gone
        std::atomic<int64> written { 0 };     // samples
        int64 room = -1;                      // tests: the disk is full after this many (-1: it isn't)
    };

    /** The take's WAV writer, noting whether what it's given gets written: JUCE's ThreadedWriter
        drops that answer, so a full disk would go unnoticed until the take was opened. */
    struct TakeWriter : public AudioFormatWriter
    {
        TakeWriter (std::unique_ptr<AudioFormatWriter> w, std::shared_ptr<DiskState> s)
            : AudioFormatWriter (nullptr, w->getFormatName(), w->getSampleRate(), (unsigned int) w->getNumChannels(), (unsigned int) w->getBitsPerSample()),
              writer (std::move (w)), state (std::move (s)) {}

        bool write (const int** data, int numSamples) override
        {
            if (state->failed || (state->room >= 0 && state->written + numSamples > state->room) || ! writer->write (data, numSamples))
            {
                state->failed = true;
                return false;
            }
            state->written += numSamples;
            return true;
        }

        bool flush() override   { return writer->flush(); }

        std::unique_ptr<AudioFormatWriter> writer;
        std::shared_ptr<DiskState> state;
    };
}

struct RecordTake
{
    std::shared_ptr<Track> track;
    File file;
    std::shared_ptr<DiskState> disk = std::make_shared<DiskState>();
    std::unique_ptr<AudioFormatWriter::ThreadedWriter> writer;
    int channel = 0;
    bool stereo = false;
    int offset = 0;              // samples to skip at the start (latency)
    std::atomic<int64> startSample { -1 };   // the message thread notes it while the take runs
    int64 numSamples = 0;
    bool overflow = false;
    // A print: what a ring (`track`) sounds like after its fader, for a track of its own.
    bool print = false;
    int delay = 0;               // how long ago what's heard there left the timeline (samples)
    std::shared_ptr<Track> target;   // the track it goes on, when there's one already
    String targetName;
    int64 firstSound = 0;        // where in the file it begins to be heard

    /** What the ring played in this chunk, from its first sound on. Audio thread. */
    void addPrint (const AudioBuffer<float>& b, int64 pos, int len)
    {
        if (writer == nullptr)
            return;
        if (startSample < 0)
        {
            constexpr float kQuiet = 1.0e-5f;
            if (b.getMagnitude (0, 0, len) < kQuiet && b.getMagnitude (1, 0, len) < kQuiet)
                return;
            int at = 0;
            while (at < len && std::abs (b.getSample (0, at)) < kQuiet && std::abs (b.getSample (1, at)) < kQuiet)
                ++at;
            firstSound = at;
            offset = (int) jmax ((int64) 0, jmin ((int64) delay, recordedFrom + delay - pos));
            startSample = pos - delay + offset;
        }
        if (! writer->write (b.getArrayOfReadPointers(), len))
            overflow = true;
        numSamples += len;
    }
    int64 recordedFrom = 0;      // where Record was pressed

    /** Opens the file; false if it can't be made. The header is brought up to date every second,
        so if Lathe or the computer stops in the middle, the file is good up to then. */
    bool open (const File& f, double sampleRate, TimeSliceThread& diskThread)
    {
        file = f;
        std::unique_ptr<OutputStream> stream (file.createOutputStream());
        if (stream == nullptr)
            return false;
        WavAudioFormat wav;
        auto w = wav.createWriterFor (stream, AudioFormatWriterOptions()
                                                  .withSampleRate (sampleRate)
                                                  .withNumChannels (stereo ? 2 : 1)
                                                  .withBitsPerSample (24));
        if (w == nullptr)
            return false;
        writer = std::make_unique<AudioFormatWriter::ThreadedWriter> (new TakeWriter (std::move (w), disk), diskThread, (int) sampleRate * 4);
        writer->setFlushInterval ((int) sampleRate);
        return true;
    }

    /** Closes the file, and makes numSamples what's really in it. */
    void close()
    {
        writer.reset();   // flushes to disk
        if (disk->failed)
            numSamples = jmin (numSamples, takes::samplesOnDisk (file));
        else
            numSamples = jmin (numSamples, disk->written.load());
    }
};

struct MidiTake
{
    struct Event { int64 sample; uint8 data[3]; uint8 size; double beat = 0.0; /* a slot recording's: from its start */ };
    std::shared_ptr<Track> track;
    std::vector<Event> events;   // reserved up front: the audio thread never reallocates it
    std::atomic<size_t> published { 0 };     // how many of them the message thread can read while it runs
    std::atomic<int64> startSample { -1 };
    int64 endSample = 0;
    int64 offset = 0;            // latency to take off: played notes only (generated ones are on time)
    String generatedBy;          // the plug-in whose notes this is, when recorded on its own track
};

/** A recording into an empty session slot (Engine::launchSlot on an armed track). Made on the
    message thread (it opens the file), filled by the audio thread, and put into the song by
    finishSlotRecordings once the audio thread says it's done. */
struct SlotTake
{
    std::shared_ptr<Track> track;
    String sceneUid;
    bool audio = false;
    RecordTake rec;              // audio
    MidiTake midi;               // MIDI
    int64 offset = 0;            // latency: the take runs this much longer than the clip
    // set by the audio thread, read by the message thread once `state` is done
    int64 startClock = -1, stopClock = -1;
    double beats = 0.0;          // how long it is, when the song's tempo changes
    bool inBeats = false;
    bool loops = false;          // the person launched it again: it plays on from there
    enum { waiting, recording, done, cancelled };
    std::atomic<int> state { waiting };
};

/** A track's SessionStatus, as the audio thread last wrote it. */
struct Engine::SessionCell
{
    std::atomic<int> trackId { -1 }, playing { -1 }, queued { -1 }, recording { -1 };
    std::atomic<bool> stopQueued { false }, recordQueued { false }, overriding { false };
    std::atomic<double> beats { 0.0 };
    std::array<std::atomic<uint64>, Edit::kMaxScenes / 64> filled {};   // which rows hold a clip
};

/** What the session did while Record was on (docs/launch.md, "Recording what you launch"): every
    change in what a track plays, in order. Made on the message thread with room for all of it;
    the audio thread writes it (advanceSession, in order) and finishRecording reads it. */
struct LaunchLog
{
    struct Entry
    {
        int trackId = -1;        // -1: the playhead jumped, so everything stops at `at`
        int64 scene = 0;         // the clip's scene (RenderGraph::sceneTags), when `playing`
        int64 at = 0;            // song sample from which this holds
        int64 launchedAt = 0;    // song sample where the clip's first pass began
        double launchedBeat = 0.0;   // ...and its beat, when the tempo changes
        bool playing = false;    // a launch clip plays
        bool overriding = false; // the arrangement is silent
        bool armed = false;      // the track is armed from here (arm picks what's recorded)
    };
    std::vector<Entry> entries;   // sized up front: the audio thread never reallocates it
    size_t count = 0;
    bool overflow = false;
    int64 gen = 0;                // SessionPlay::logGen: which log a track's last entry went to
    int64 expectedPos = -1;       // where the next chunk should start (a jump means a seek)
    int64 startPos = -1;          // where the recording began on the song's timeline
    /** A track was armed at some point: then only what armed tracks launched, while armed, is
        written. Nothing armed the whole time: every track's launches are. */
    bool anyArmed = false;
    static constexpr size_t kSize = 1 << 16;
};

struct RecordSession
{
    std::vector<std::unique_ptr<RecordTake>> audio;
    std::vector<std::unique_ptr<MidiTake>> midi;
    std::unique_ptr<LaunchLog> launches;   // when the song has launch clips
    int audioOffset = 0;   // samples to skip: input + output + plug-in latency
    int midiOffset = 0;
    bool prints = false;   // the looper's rings are being printed
    std::atomic<int64> from { -1 }, to { -1 };   // ...over these samples of the song
    File noteFile;         // the note of these takes on disk (Engine::noteTakes), once there is one
    uint32 notedAt = 0;
};

//==============================================================================
namespace
{
    /** While a plug-in's pass is split for automation (Engine::runPlugin): how far into the block
        this piece starts, so the plug-in sees its own position. Per render thread. */
    thread_local int64 playHeadPieceOffset = 0;
}

Optional<AudioPlayHead::PositionInfo> HostPlayHead::getPosition() const
{
    PositionInfo info;
    const int64 position = this->position + playHeadPieceOffset;
    info.setTimeSignature (TimeSignature { num, den });
    info.setTimeInSamples (position);
    info.setTimeInSeconds ((double) position / map.getSampleRate());

    const double ppq = map.beatAt ((double) position);
    info.setBpm (map.bpmAt (ppq));
    const double barLength = num * 4.0 / den;
    info.setPpqPosition (ppq);
    info.setPpqPositionOfLastBarStart (std::floor (ppq / barLength) * barLength);
    info.setBarCount ((int64) std::floor (ppq / barLength));
    info.setIsPlaying (playing);
    info.setIsRecording (recording);
    info.setIsLooping (looping);
    if (looping)
        info.setLoopPoints (LoopPoints { loopStartBeats, loopEndBeats });
    return info;
}

double HostPlayHead::beatAhead (int samples) const noexcept
{
    return map.beatAt ((double) (position + playHeadPieceOffset + samples));
}

//==============================================================================
Engine::Engine (PluginHost& h, AudioPool& p, PropertiesFile& settings)
    : host (h), pool (p), props (settings)
{
    diskThread.startThread (Thread::Priority::high);
    deviceManager.addMidiInputDeviceCallback ({}, this);
    midiDeviceConnection = MidiDeviceListConnection::make ([this] { refreshMidiDevices(); });
    sessionCells.reset (new SessionCell[kMaxSessionTracks]);
    loopFeeder = std::make_unique<LoopFeeder> (*this);
    startTimer (50);   // slot recordings go into the song quickly; the rest runs every 500 ms

    // For the thread checks (CI's ThreadSanitizer job): LATHE_TEST_THREADS=n renders on n
    // threads and shares out every block, however small, so every test goes through the
    // parallel path.
    if (const auto forced = SystemStats::getEnvironmentVariable ("LATHE_TEST_THREADS", {}).getIntValue(); forced > 0)
    {
        requestedThreads = forced;
        parallelMinimumUs = -1.0;
    }
}

Engine::~Engine()
{
    stopTimer();
    // Whoever listened may be gone already: telling a half-closed window crashed Lathe as it quit.
    onStatus = nullptr;
    onDeviceChanged = nullptr;
    onRecordingFinished = nullptr;
    onTakesNoted = nullptr;
    onRecordingProblem = nullptr;
    if (cancelCountIn() || recording)
        finishRecording();

    deviceManager.removeAudioCallback (this);
    deviceManager.removeMidiInputDeviceCallback ({}, this);
    // Before deviceManager goes: it destroys the lock its MIDI callback takes before it closes
    // its inputs, so a note arriving in between crashed Lathe as it quit (Windows, 0.20.0).
    closeMidiInputs();
    deviceManager.closeAudioDevice();

    renderPool.reset();
    graph.reset();
    loopJobs.reset();
    edit = nullptr;
    retireRings();
    serviceLoops();   // (what was being recorded goes)
    loopRings.clear();
    loopFeeder.reset();
    for (auto& take : slotTakes)   // recordings into slots that never finished
        if (take->audio && take->rec.writer != nullptr)
        {
            take->rec.writer.reset();
            take->rec.file.deleteFile();
        }
    slotTakes.clear();
    diskThread.stopThread (2000);
}

void Engine::status (const String& s)
{
    if (onStatus)
        onStatus (s);
}

//==============================================================================
bool Engine::isFirstRunCandidate (const String& name, int inputs, int outputs)
{
    if (inputs <= 2 || outputs < 2)
        return false;
    // Devices that pass audio between apps, record the screen or join calls, and the generic
    // ASIO wrappers: picking one on first run means pressing play and hearing nothing.
    static const char* virtualNames[] = {
        "blackhole", "loopback", "soundflower", "aggregate", "multi-output", "zoomaudio", "zoom audio",
        "teams", "krisp", "vb-audio", "vb-cable", "cable input", "cable output", "voicemeeter",
        "background music", "audio hijack", "obs virtual", "nvidia broadcast", "ndi audio", "virtual",
        "asio4all", "fl studio asio", "generic low latency asio" };
    const auto lower = name.toLowerCase();
    for (auto* v : virtualNames)
        if (lower.contains (v))
            return false;
    return true;
}

void Engine::openDevice()
{
    auto saved = props.getXmlValue ("audioDevice");
    const auto error = deviceManager.initialise (256, 256, saved.get(), true);

    if (saved == nullptr)
    {
        // First run: pick the audio interface, meaning the device (ASIO on Windows, Core Audio
        // on the Mac) with the most inputs, if it has more than a laptop's built-in mic and can
        // play sound (isFirstRunCandidate). Use all its channels at a 128-sample buffer.
        // Otherwise keep the system default.
        String bestType, bestName;
        int bestInputs = 2;
        for (auto* type : deviceManager.getAvailableDeviceTypes())
        {
            if (type->getTypeName() != "ASIO" && type->getTypeName() != "CoreAudio")
                continue;
            type->scanForDevices();
            for (auto& name : type->getDeviceNames (true))
            {
                std::unique_ptr<AudioIODevice> probe (type->createDevice (name, name));
                const int inputs = probe != nullptr ? probe->getInputChannelNames().size() : 0;
                const int outputs = probe != nullptr ? probe->getOutputChannelNames().size() : 0;
                if (inputs > bestInputs && isFirstRunCandidate (name, inputs, outputs))
                {
                    bestInputs = inputs;
                    bestType = type->getTypeName();
                    bestName = name;
                }
            }
        }

        if (bestName.isNotEmpty())
        {
            deviceManager.setCurrentAudioDeviceType (bestType, true);
            auto setup = deviceManager.getAudioDeviceSetup();
            setup.inputDeviceName = setup.outputDeviceName = bestName;
            setup.useDefaultInputChannels = setup.useDefaultOutputChannels = false;
            setup.inputChannels.setRange (0, 256, true);
            setup.outputChannels.setRange (0, 256, true);
            setup.bufferSize = 128;
            deviceManager.setAudioDeviceSetup (setup, true);
        }
    }

    if (error.isNotEmpty())
        status ("Audio device: " + error);

    deviceManager.addAudioCallback (this);
    refreshMidiDevices();
}

void Engine::saveDeviceSettings()
{
    if (auto xml = deviceManager.createStateXml())
        props.setValue ("audioDevice", xml.get());
    props.saveIfNeeded();
}

bool Engine::setDeviceRate (double rate)
{
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr || rate <= 0.0)
        return false;
    if (std::abs (device->getCurrentSampleRate() - rate) <= 0.5)
        return true;
    if (! device->getAvailableSampleRates().contains (rate))
        return false;
    auto setup = deviceManager.getAudioDeviceSetup();
    setup.sampleRate = rate;
    // Close the device completely, then open it again at the new rate. Changing the rate
    // of a running device in place races on macOS when input and output are different
    // devices: JUCE's combined device restarts itself from a Core Audio notification
    // thread while the message thread is reopening it, and crashes.
    deviceManager.closeAudioDevice();
    deviceManager.setAudioDeviceSetup (setup, true);
    return deviceManager.getCurrentAudioDevice() != nullptr
           && std::abs (deviceManager.getCurrentAudioDevice()->getCurrentSampleRate() - rate) <= 0.5;
}

bool Engine::isDeviceOpen() const
{
    return deviceManager.getCurrentAudioDevice() != nullptr && deviceManager.getCurrentAudioDevice()->isPlaying();
}

StringArray Engine::getInputChannelNames() const
{
    if (auto* d = deviceManager.getCurrentAudioDevice())
        return d->getInputChannelNames();
    return {};
}

StringArray Engine::getOutputChannelNames() const
{
    if (auto* d = deviceManager.getCurrentAudioDevice())
        return d->getOutputChannelNames();
    return {};
}

StringArray Engine::getMidiOutputNames() const
{
    StringArray names;
    for (auto& d : MidiOutput::getAvailableDevices())
        names.add (d.name);
    return names;
}

String Engine::describeDevice() const
{
    auto* d = deviceManager.getCurrentAudioDevice();
    if (d == nullptr)
        return "No audio device";

    const auto sr = d->getCurrentSampleRate();
    const auto bs = d->getCurrentBufferSizeSamples();
    return d->getName() + "  " + String (sr / 1000.0, 1) + " kHz  " + String (bs) + " samples ("
           + String (1000.0 * bs / jmax (1.0, sr), 1) + " ms)";
}

int Engine::getRecordOffsetSamples() const
{
    const double sr = deviceRate.load();
    const double userMs = props.getDoubleValue ("recordOffsetMs", 0.0);
    return inputLatency + outputLatency + graphLatency + (int) std::lround (userMs * sr / 1000.0);
}

//==============================================================================
void Engine::audioDeviceAboutToStart (AudioIODevice* device)
{
    deviceRate = device->getCurrentSampleRate();
    deviceBlock = device->getCurrentBufferSizeSamples();
    inputLatency = device->getInputLatencyInSamples();
    outputLatency = device->getOutputLatencyInSamples();

    auto mapChannels = [] (const BigInteger& active, int numDevice, int* map)
    {
        int index = 0;
        for (int ch = 0; ch < kMaxChannels; ++ch)
            map[ch] = (ch < numDevice && active[ch]) ? index++ : -1;
    };

    numDeviceInputs = jmin (kMaxChannels, device->getInputChannelNames().size());
    inputCount->store (numDeviceInputs);
    numDeviceOutputs = jmin (kMaxChannels, device->getOutputChannelNames().size());
    mapChannels (device->getActiveInputChannels(), numDeviceInputs, inputMap);
    mapChannels (device->getActiveOutputChannels(), numDeviceOutputs, outputMap);

    const int needed = jmax (8192, deviceBlock.load());
    if (needed > zerosSize)
    {
        zeros.calloc ((size_t) needed);
        zerosSize = needed;
    }

    clickRemaining = 0;

    // The workers render to this device's deadline (and on macOS join its workgroup).
    if (auto wg = device->getWorkgroup(); ! (wg == poolWorkgroup))
    {
        poolWorkgroup = wg;
        poolWorkgroupChanged = true;
    }
    if (MessageManager::getInstanceWithoutCreating() != nullptr && MessageManager::getInstance()->isThisTheMessageThread())
        updatePool();
    else
        poolDirty = true;
    triggerAsyncUpdate();
}

void Engine::audioDeviceStopped()
{
    triggerAsyncUpdate();
}

void Engine::handleAsyncUpdate()
{
    if (poolDirty.exchange (false))
        updatePool();

    {
        SpinLock::ScopedLockType sl (midiLock);
        const double sr = deviceRate.load();
        for (auto& c : collectors)
            c->reset (sr > 0 ? sr : 44100.0);
    }

    rebuild();

    if (onDeviceChanged)
        onDeviceChanged();
}

void Engine::timerCallback()
{
    // A slot recording that's finished goes into the song now, so its loop is heard straight away.
    finishSlotRecordings();
    serviceLoops();
    keepLiveSparesReady (-1, -1, 5);
    watchTakes();
    if (++timerTicks < 10)
        return;
    timerTicks = 0;

    // Playback stopped by itself (setAutoStop): back to the insert marker, as Stop does.
    if (autoStopped.exchange (false) && edit != nullptr && ! playing)
    {
        notesOffRequest = true;
        seekTo (edit->insertMarker);
        edit->sendChangeMessage();
    }

    // Plug-ins can change their latency at any time (lookahead switches etc).
    if (edit != nullptr && ! exporting && latencySignature() != lastLatencySignature)
        rebuild();

    // If the interface went away (unplugged, driver reset), keep trying to get it back.
    if (deviceManager.getCurrentAudioDevice() == nullptr && ! exporting)
    {
        if (--reopenCountdown <= 0)
        {
            reopenCountdown = 4;
            if (auto saved = props.getXmlValue ("audioDevice"))
            {
                const auto err = deviceManager.initialise (256, 256, saved.get(), false);
                if (err.isEmpty() && deviceManager.getCurrentAudioDevice() != nullptr)
                    status ("Audio device reconnected: " + describeDevice());
            }
        }
    }
}

//==============================================================================
void Engine::refreshMidiDevices()
{
    const auto inputs = MidiInput::getAvailableDevices();
    const double sr = deviceRate.load() > 0 ? deviceRate.load() : 44100.0;

    std::vector<std::unique_ptr<MidiMessageCollector>> newCollectors;
    std::vector<MidiBuffer> newBuffers;
    StringArray ids, names;

    for (auto& d : inputs)
    {
        if (! deviceManager.isMidiInputDeviceEnabled (d.identifier))
            deviceManager.setMidiInputDeviceEnabled (d.identifier, true);
        openedMidiInputs.addIfNotAlreadyThere (d.identifier);

        auto c = std::make_unique<MidiMessageCollector>();
        c->reset (sr);
        newCollectors.push_back (std::move (c));
        newBuffers.emplace_back();
        newBuffers.back().ensureSize (8192);
        ids.add (d.identifier);
        names.add (d.name);
    }
    for (int i = 0; i < simulatedIds.size(); ++i)
    {
        auto c = std::make_unique<MidiMessageCollector>();
        c->reset (sr);
        newCollectors.push_back (std::move (c));
        newBuffers.emplace_back();
        newBuffers.back().ensureSize (8192);
        ids.add (simulatedIds[i]);
        names.add (simulatedNames[i]);
    }

    {
        const ScopedLock sl (graphLock);
        SpinLock::ScopedLockType ml (midiLock);
        std::swap (collectors, newCollectors);
        std::swap (liveMidi, newBuffers);
        midiInputIds = ids;
        midiInputNames = names;
    }
    updateClaimed();
    rebuild();

    if (onDeviceChanged)
        onDeviceChanged();
}

void Engine::closeMidiInputs()
{
    // No lock held here: closing a port waits for the callback it may be in, which takes them.
    for (auto& id : openedMidiInputs)
        deviceManager.setMidiInputDeviceEnabled (id, false);
    openedMidiInputs.clear();
}

void Engine::handleIncomingMidiMessage (MidiInput* source, const MidiMessage& m)
{
    if (source != nullptr)
        receiveMidi (source->getIdentifier(), m);
}

void Engine::receiveMidi (const String& id, const MidiMessage& m)
{
    if (m.isActiveSense() || m.isMidiClock())
        return;

    SpinLock::ScopedLockType sl (midiLock);
    for (int i = 0; i < midiInputIds.size(); ++i)
    {
        if (midiInputIds[i] != id || (size_t) i >= collectors.size())
            continue;
        // A control surface's port: everything (SysEx too) goes to the surfaces, which only queue it.
        const auto* filter = (size_t) i < inputFilters.size() ? inputFilters[(size_t) i].get() : nullptr;
        if (((size_t) i < claimedInputs.size() && claimedInputs[(size_t) i]) || filter != nullptr)
            if (auto* l = controlListener.load())
                l->controlMidi (midiInputNames[i], m);
        if (filter != nullptr && filter->keeps (m))
            continue;        // a control a map of your own uses: not a note to play
        if (! m.isSysEx())   // SysEx never reaches tracks
            collectors[(size_t) i]->addMessageToQueue (m);
    }
}

void Engine::setControlListener (ControlListener* l)
{
    // Under the lock, so once this returns no MIDI callback is still using the old one.
    SpinLock::ScopedLockType sl (midiLock);
    controlListener = l;
}

void Engine::setClaimedMidiInputs (const StringArray& portNames)
{
    if (portNames == claimedNames)
        return;
    claimedNames = portNames;
    updateClaimed();
}

void Engine::setFilteredMidiInputs (std::map<String, ControlFilter> filters)
{
    filterNames = std::move (filters);
    updateClaimed();
}

void Engine::ControlFilter::add (bool cc, int channel, int number)
{
    if (channel < 1 || channel > 16 || number < 0 || number > 127)
        return;
    (cc ? ccs : notes).set ((size_t) ((channel - 1) * 128 + number));
}

bool Engine::ControlFilter::keeps (const MidiMessage& m) const noexcept
{
    const auto* d = m.getRawData();
    if (m.getRawDataSize() < 2 || d[0] < 0x80 || d[0] >= 0xf0)
        return false;
    const int type = d[0] & 0xf0, index = (d[0] & 0x0f) * 128 + (d[1] & 0x7f);
    if (type == 0x80 || type == 0x90 || type == 0xa0)
        return notes.test ((size_t) index);
    if (type == 0xb0)
        return ccs.test ((size_t) index);
    return false;
}

void Engine::updateClaimed()
{
    std::vector<char> claimed;
    std::vector<std::shared_ptr<const ControlFilter>> filters;
    for (int i = 0; i < midiInputNames.size(); ++i)
    {
        claimed.push_back (claimedNames.contains (midiInputNames[i]) ? 1 : 0);
        const auto it = filterNames.find (midiInputNames[i]);
        filters.push_back (it != filterNames.end() && ! claimed.back() ? std::make_shared<const ControlFilter> (it->second) : nullptr);
    }
    const ScopedLock sl (graphLock);
    SpinLock::ScopedLockType ml (midiLock);
    std::swap (claimedInputs, claimed);
    std::swap (inputFilters, filters);
}

void Engine::addSimulatedMidiInput (const String& inputId, const String& name)
{
    simulatedIds.add (inputId);
    simulatedNames.add (name);
    refreshMidiDevices();
}

MidiOutput* Engine::getMidiOutput (const String& name)
{
    if (name.isEmpty())
        return nullptr;

    if (auto it = midiOutputs.find (name); it != midiOutputs.end())
        return it->second.get();

    for (auto& d : MidiOutput::getAvailableDevices())
    {
        if (d.name == name)
        {
            if (auto out = MidiOutput::openDevice (d.identifier))
            {
                out->startBackgroundThread();
                auto* raw = out.get();
                midiOutputs[name] = std::move (out);
                return raw;
            }
        }
    }
    return nullptr;
}

//==============================================================================
void Engine::prepareSlot (PluginSlot& slot)
{
    const double sr = deviceRate.load();
    const int bs = deviceBlock.load();

    if (slot.instance == nullptr || sr <= 0 || bs <= 0)
        return;

    if (exactlyEqual (slot.preparedRate, sr) && slot.preparedBlock == bs)
        return;

    if (slot.preparedRate > 0)
        slot.instance->releaseResources();

    slot.instance->setRateAndBufferSizeDetails (sr, bs);
    slot.instance->prepareToPlay (sr, bs);
    slot.preparedRate = sr;
    slot.preparedBlock = bs;
}

String Engine::takeCrashedLoad()
{
    if (loadGuardFile == File() || ! loadGuardFile.existsAsFile())
        return {};
    const auto text = loadGuardFile.loadFileAsString().replace ("\r\n", "\n").trim();
    loadGuardFile.deleteFile();
    return text;   // "<identifier>\n<name>"
}

std::shared_ptr<PluginSlot> Engine::makeSlot (const PluginDescription& saved, const MemoryBlock& state, String& error, bool separate)
{
    auto slot = std::make_shared<PluginSlot>();
    slot->description = saved;

    const double sr = deviceRate.load() > 0 ? deviceRate.load() : 48000.0;
    const int bs = deviceBlock.load() > 0 ? deviceBlock.load() : 512;

    if (auto r = host.resolve (saved); r && ! separate && ! devices::isBuiltIn (*r) && runSeparately.count (r->createIdentifierString()) > 0)
        separate = true;   // it crashed Lathe while loading before: keep it out of Lathe's process

    if (auto resolved = host.resolve (saved); resolved && separate && ! devices::isBuiltIn (*resolved))
    {
        slot->separate = true;
        String why;
        if (auto remote = RemotePluginInstance::create (*resolved, sr, bs, state, why))
        {
            auto* r = remote.get();
            const auto name = resolved->name;
            r->onStopped = [this, name]
            {
                if (onStatus)
                    onStatus (name + " stopped working. It runs separately, so the rest of Lathe is fine. "
                              "Right-click it > Restart to bring it back.");
            };
            slot->description = *resolved;
            slot->instance = std::move (remote);
            slot->instance->setPlayHead (&playHead);
            prepareSlot (*slot);
            return slot;
        }
        // Not loaded inside Lathe instead: a plug-in someone runs separately may be one that
        // crashes. It stays as a missing plug-in (settings kept) until it starts or they turn
        // "Run separately" off.
        slot->savedState = state;
        error = resolved->name + " couldn't run separately: " + why;
        return slot;
    }

    if (auto resolved = host.resolve (saved))
    {
        // If this crashes, the file stays behind and the next start knows which plug-in it was.
        const bool guarded = loadGuardFile != File() && ! devices::isBuiltIn (*resolved);
        if (guarded)
            loadGuardFile.replaceWithText (resolved->createIdentifierString() + "\n" + resolved->name, false, false, "\n");
        String createError;
        slot->instance = host.create (*resolved, sr, bs, createError);
        if (error.isEmpty())
            error = createError;
        if (slot->instance != nullptr)
        {
            slot->description = *resolved;
            slot->instance->setPlayHead (&playHead);
            if (state.getSize() > 0)
                slot->instance->setStateInformation (state.getData(), (int) state.getSize());
            prepareSlot (*slot);
        }
        if (guarded)
            loadGuardFile.deleteFile();
    }

    if (slot->instance == nullptr)
    {
        slot->savedState = state;
        if (error.isEmpty())
            error = saved.name + " isn't installed (or hasn't been scanned)";
    }

    return slot;
}

std::shared_ptr<PluginSlot> Engine::remakeSlot (PluginSlot& slot, bool separate, String& error)
{
    MemoryBlock state;
    if (slot.instance != nullptr)
        slot.instance->getStateInformation (state);
    else
        state = slot.savedState;
    auto fresh = makeSlot (slot.description, state, error, separate);
    fresh->bypassed = slot.bypassed.load();
    fresh->uid = slot.uid;   // the same plug-in: its lanes stay on it
    fresh->paramOverrides = slot.paramOverrides;
    return fresh;
}

Array<int> Engine::latencySignature() const
{
    Array<int> sig;
    if (edit == nullptr)
        return sig;

    auto add = [&sig] (const Track& t)
    {
        int lat = 0;
        for (auto& p : t.plugins)
            if (p->instance != nullptr && ! p->bypassed)
                lat += p->instance->getLatencySamples();
        sig.add (lat);
    };

    for (auto& t : edit->tracks) add (*t);
    for (auto& t : edit->buses)  add (*t);
    add (*edit->master);
    return sig;
}

//==============================================================================
std::unique_ptr<RenderGraph> Engine::buildGraph()
{
    const double sr = deviceRate.load();
    const int bs = deviceBlock.load();

    if (edit == nullptr || sr <= 0 || bs <= 0)
        return {};

    auto g = std::make_unique<RenderGraph>();
    g->sampleRate = sr;
    g->maxBlock = bs;
    g->map = edit->tempoMap (sr);
    g->samplesPerBeat = g->map.startSamplesPerBeat();
    g->beatsPerClick = 4.0 / edit->timeSigDen;
    g->clicksPerBar = edit->timeSigNum;
    g->loop = edit->loopEnabled && edit->loopEnd > edit->loopStart;
    g->loopStart = g->map.samplesAt (edit->loopStart);
    g->loopEnd = g->map.samplesAt (edit->loopEnd);
    g->scratch.setSize (2, bs);
    for (auto& sc : edit->scenes)
    {
        g->sceneUids.push_back (sc.uid);
        g->sceneTags.push_back (sc.uid.hashCode64());
    }
    g->inBeats = ! g->map.isConstant();
    g->unitsPerBeat = g->inBeats ? (double) SessionTime::kTicksPerBeat : g->samplesPerBeat;
    g->loopStartTick = SessionTime::ticks (edit->loopStart);
    g->loopEndTick = SessionTime::ticks (edit->loopEnd);
    g->launchQuantizeBeats = session::quantizeBeats (edit->launchQuantize, edit->beatsPerBar());
    g->loopStartBeat = session::quantizeBeats (edit->loopsStartOn, edit->beatsPerBar());

    std::map<int, int> busIndex;
    for (size_t i = 0; i < edit->buses.size(); ++i)
        busIndex[edit->buses[i]->id] = (int) i;

    auto setup = [&] (RenderTrack& rt, const std::shared_ptr<Track>& t)
    {
        rt.track = t;
        rt.kind = t->kind;
        rt.numChannels = 2;

        const int eqIndex = t->eqIndex();
        for (size_t i = 0; i < t->plugins.size(); ++i)
        {
            auto& slot = t->plugins[i];
            if ((int) i == eqIndex)
                rt.eqAfter = rt.plugins.size();
            if (slot->instance == nullptr)
                continue;   // missing plug-in: audio passes through

            prepareSlot (*slot);
            slot->instance->setPlayHead (&playHead);

            RenderPlugin p;
            p.slot = slot;
            p.processor = slot->instance.get();
            p.numChannels = jmax (2, p.processor->getTotalNumInputChannels(), p.processor->getTotalNumOutputChannels());
            p.latencyBefore = rt.latency;
            rt.numChannels = jmax (rt.numChannels, p.numChannels);
            if (! slot->bypassed)
                rt.latency += p.processor->getLatencySamples();
            rt.plugins.push_back (p);
        }
        if (eqIndex >= (int) t->plugins.size())
            rt.eqAfter = rt.plugins.size();

        rt.buffer.setSize (rt.numChannels, bs);
        rt.buffer.clear();
        rt.midi.ensureSize (4096);
        rt.midiPiece.ensureSize (4096);
        rt.midiSplit.ensureSize (4096);
        rt.scratch.setSize (2, bs);

        if (t->isMidi())
        {
            for (size_t i = 0; i < rt.plugins.size(); ++i)
            {
                if (rt.plugins[i].processor->producesMidi())
                {
                    rt.midiTapAfter = (int) i;
                    rt.generatorName = rt.plugins[i].slot->getName();
                }
                else if (rt.plugins[i].slot->isInstrument())
                {
                    break;   // the instrument: notes after it aren't the track's notes anymore
                }
            }
            rt.recordGenerated = rt.midiTapAfter >= 0;
        }

        rt.outKind = t->output.kind;
        rt.outChannel = t->output.channel;
        rt.outStereo = t->output.stereo;
        if (rt.outKind == OutputRoute::Kind::bus)
        {
            auto it = busIndex.find (t->output.busId);
            if (it != busIndex.end() && ! t->isBus())
                rt.outBus = it->second;
            else
                rt.outKind = OutputRoute::Kind::master;
        }
    };

    // --- returns
    g->buses.resize (edit->buses.size());
    for (size_t i = 0; i < edit->buses.size(); ++i)
        setup (g->buses[i], edit->buses[i]);

    // --- master
    setup (g->master, edit->master);
    g->master.outKind = OutputRoute::Kind::hardware;

    // --- tracks
    StringArray midiNames = midiInputNames;
    g->tracks.resize (edit->tracks.size());
    for (size_t i = 0; i < edit->tracks.size(); ++i)
    {
        auto& t = edit->tracks[i];
        auto& rt = g->tracks[i];
        setup (rt, t);

        rt.group = edit->findGroup (t->groupId);
        rt.inputChannel = t->input.channel;
        rt.inputStereo = t->input.stereo;
        rt.midiChannel = jlimit (1, 16, t->midiChannel);
        rt.midiInput = t->midiInput == "All" ? -1 : t->midiInput == "None" ? -2 : midiNames.indexOf (t->midiInput);
        if (rt.midiInput < -2 || (rt.midiInput >= 0 && rt.midiInput >= (int) collectors.size()))
            rt.midiInput = -2;
        rt.midiInputChannel = jlimit (0, 16, t->midiInputChannel);
        if (t->isMidi())
            rt.midiOut = getMidiOutput (t->midiOutput);

        for (auto& s : t->sends)
            if (auto it = busIndex.find (s->busId); it != busIndex.end())
                rt.sends.push_back ({ s, it->second });

        // audio clips
        for (auto& c : t->clips)
        {
            if (c.kind != ClipKind::audio)
                continue;

            if (auto src = pool.get (c.file))
            {
                if (c.isLoop())
                {
                    RenderClip rc;
                    const double bpm = g->map.bpmAt (c.start);
                    rc.start = g->map.samplesAt (c.start);
                    rc.end = g->map.samplesAt (c.end());
                    rc.gain = Decibels::decibelsToGain (c.gainDb, -100.0f);
                    rc.source = src;
                    rc.loop = makeLoop (c, sr, bpm);
                    rt.loopWork.setSize (4, loops::workSize (bs));
                    rc.loopAt = (int64) std::llround ((double) (c.sourceOffset - c.loopOrigin()) * (c.warp && c.sourceBpm > 0.0 ? c.sourceBpm / bpm : 1.0));
                    if (rc.end > rc.start)
                        rt.clips.push_back (rc);
                    continue;
                }
                RenderClip rc;
                rc.start = g->map.samplesAt (c.start);
                rc.end = g->map.samplesAt (c.end());
                rc.sourceOffset = c.sourceOffset;
                rc.gain = Decibels::decibelsToGain (c.gainDb, -100.0f);
                rc.source = src;
                if (const auto r = stretch::renderFor (c, g->map); r.needed())
                {
                    rc.stretched = pool.getStretches().get (r);
                    rc.sourceOffset = r.offset;
                }
                if (rc.end > rc.start)
                    rt.clips.push_back (rc);
            }
        }
        std::sort (rt.clips.begin(), rt.clips.end(), [] (auto& a, auto& b) { return a.start < b.start; });
        // Clips of one file that touch play straight on, with no fade where they meet.
        for (size_t a = 0; a < rt.clips.size(); ++a)
            for (size_t b = a + 1; b < rt.clips.size() && rt.clips[b].start <= rt.clips[a].end; ++b)
                if (rt.clips[b].start == rt.clips[a].end && rt.clips[b].source == rt.clips[a].source
                    && rt.clips[b].stretched == rt.clips[a].stretched && (rt.clips[b].loop == nullptr) == (rt.clips[a].loop == nullptr) && ! rt.clips[b].joinStart)
                {
                    rt.clips[a].joinEnd = rt.clips[b].joinStart = true;
                    break;
                }

        // Notes that play by chance roll their own dice (a fixed seed in tests).
        rt.chanceDice.setSeed (chanceSeed.load() != 0 ? chanceSeed.load() + t->id : Random::getSystemRandom().nextInt64());
        // ...and so do follow actions (installGraph keeps a playing track's dice going).
        rt.session.dice.setSeed (followSeed.load() != 0 ? followSeed.load() + t->id * 7919 : Random::getSystemRandom().nextInt64());

        // Launch clips, by row.
        if (t->holdsClips())
        {
            const auto chan = (uint8) (rt.midiChannel - 1);
            rt.slots.resize (edit->scenes.size());
            if (auto* lr = ringFor (t, sr))
            {
                rt.ring = lr->ring;
                rt.loopSeq = lr->applied;
                const auto& ls = t->loopSetup;
                rt.loopSetup = { ls.bars, ls.beatsInBar, ls.free, ls.once, ls.onSound, edit->loopsThenAdd,
                                 Decibels::decibelsToGain (ls.sensitivityDb, -100.0f) };
                if (auto slot = loopEffectsOf (*t))
                {
                    rt.loopEffects = slot;
                    rt.loopFade = static_cast<devices::Device&> (*slot->instance).state.getRawParameterValue (devices::loopfx::kFade);
                }
                rt.loopWork.setSize (4, loops::workSize (bs));
                rt.loopMix.setSize (4, bs);
            }
            for (size_t row = 0; row < edit->scenes.size(); ++row)
            {
                auto it = t->slots.find (edit->scenes[row].uid);
                if (it == t->slots.end())
                    continue;
                const auto& c = it->second;
                auto& rs = rt.slots[row];
                rs.midi = c.kind == ClipKind::midi;
                rs.timed = g->inBeats && c.isOwnSpeed();
                rs.length = jmax ((int64) 1, c.isOwnSpeed() ? (int64) std::llround (c.length * edit->slotSamplesPerBeat (c, sr))
                                                            : (int64) std::llround (c.length * g->unitsPerBeat));
                rs.lengthPerBeat = edit->slotSamplesPerBeat (c, sr);
                const auto& l = c.launch;
                rs.loop = l.loop;
                rs.quantizeBeats = l.quantize == LaunchQuantize::song ? -1.0 : session::quantizeBeats (l.quantize, edit->beatsPerBar());
                if (l.hasFollow())
                {
                    rs.followAfter = jmax ((int64) 1, l.followAfter > 0.0 ? (int64) std::llround (l.followAfter * g->unitsPerBeat) : rs.length);
                    rs.followsAtEnd = rs.timed && l.followAfter <= 0.0;
                }
                rs.actionA = l.actionA;
                rs.actionB = l.actionB;
                rs.chanceA = l.actionB == FollowAction::none && l.chanceA >= 100 ? 100 : jlimit (0, 100, l.chanceA);
                rs.targetA = l.targetA - 1;
                rs.targetB = l.targetB - 1;

                if (rs.midi)
                {
                    for (auto& n : c.notes)
                    {
                        if (n.start >= c.length || n.start < 0.0 || ! t->pitchPlays (n.pitch))
                            continue;
                        const auto vel = (uint8) jlimit (1, 127, roundToInt (n.velocity * 127.0f));
                        RenderMidi on  { (int64) std::llround (n.start * g->unitsPerBeat), { (uint8) (0x90 | chan), (uint8) n.pitch, vel }, 3 };
                        RenderMidi off { (int64) std::llround (jmin (n.start + n.length, c.length) * g->unitsPerBeat), { (uint8) (0x80 | chan), (uint8) n.pitch, 0 }, 3 };
                        if (on.sample >= rs.length)
                            continue;
                        if (off.sample <= on.sample)
                            off.sample = on.sample + 1;
                        if (n.chance < 1.0f)
                        {
                            on.pair = off.pair = (int32) rs.skipped.size();
                            on.chance = n.chance;
                            rs.skipped.push_back (0);
                        }
                        rs.events.push_back (on);
                        if (off.sample < rs.length)   // one at the end: the pass's end sends it
                            rs.events.push_back (off);
                    }
                    for (auto& e : c.events)
                    {
                        if (e.beat < 0.0 || e.beat >= c.length || e.size <= 0)
                            continue;
                        RenderMidi m;
                        m.sample = (int64) std::llround (e.beat * g->unitsPerBeat);
                        if (m.sample >= rs.length)
                            continue;
                        m.size = (uint8) e.size;
                        for (int b = 0; b < e.size; ++b)
                            m.data[b] = e.data[b];
                        if (m.data[0] >= 0x80 && m.data[0] < 0xf0)
                            m.data[0] = (uint8) ((m.data[0] & 0xf0) | chan);
                        rs.events.push_back (m);
                    }
                    std::sort (rs.events.begin(), rs.events.end(), [] (const RenderMidi& a, const RenderMidi& b)
                    {
                        if (a.sample != b.sample)
                            return a.sample < b.sample;
                        return (a.data[0] & 0xf0) == 0x80 && (b.data[0] & 0xf0) != 0x80;
                    });
                    rs.filled = true;
                }
                else if (c.isLoop() && rt.ring != nullptr)
                {
                    rs.looped = makeLoop (c, sr, edit->tempo);
                    rs.timed = g->inBeats;
                    rs.length = rs.looped->cycle().whole();
                    rs.audio.gain = Decibels::decibelsToGain (c.gainDb, -100.0f);
                    rs.filled = true;
                }
                else if (auto src = pool.get (c.file))
                {
                    // As an arrangement clip plays (renderClips), from 0 to its length.
                    rs.audio.start = 0;
                    rs.audio.end = rs.length;
                    rs.audio.sourceOffset = c.sourceOffset;
                    rs.audio.gain = Decibels::decibelsToGain (c.gainDb, -100.0f);
                    rs.audio.source = src;
                    if (g->inBeats && c.isWarped())
                    {
                        // Stretched as it plays (LiveStretch.h).
                        rs.live = true;
                        rs.sourceFile = src;
                        rs.source.file = src.get();
                        rs.source.offset = c.sourceOffset;
                        rs.source.perBeat = sr * 60.0 / c.sourceBpm;
                        rs.source.pass = jmax (1.0, c.length * rs.source.perBeat);
                        rs.source.semitones = c.pitchShift();
                        rs.source.loop = rs.loop;
                        rs.source.key = (c.file.getFullPathName() + "|" + String (c.sourceOffset) + "|" + String (rs.source.perBeat, 9) + "|"
                                         + String (rs.source.pass, 6) + "|" + String (rs.source.semitones, 4) + (rs.loop ? "|loop" : "")).hashCode64();
                    }
                    else if (const auto r = stretch::renderFor (c, g->inBeats ? TempoMap (edit->tempo, sr) : g->map); r.needed())
                    {
                        rs.audio.stretched = pool.getStretches().get (r);
                        rs.audio.sourceOffset = r.offset;
                    }
                    rs.filled = true;
                }
                else
                {
                    rs.filled = true;   // its file is missing: it launches and plays silence
                }
            }
        }

        // Voices for the launch clips that are stretched as they play: the ones it had, and more
        // if it needs them.
        if (const auto liveClips = (int) std::count_if (rt.slots.begin(), rt.slots.end(), [] (const RenderSlot& rs) { return rs.live; }); liveClips > 0)
        {
            const auto wanted = (size_t) (jmin (liveClips, LiveVoices::kMaxSpares) + LiveVoices::kExtra);
            const ScopedLock loan (graphLoanLock);
            if (graph != nullptr)
                for (auto& o : graph->tracks)
                    if (o.track == t && o.live != nullptr && exactlyEqual (o.live->sampleRate, sr))
                        rt.live = o.live;
            if (rt.live == nullptr || rt.live->voices.size() < wanted)
            {
                auto more = std::make_shared<LiveVoices>();
                more->sampleRate = sr;
                if (rt.live != nullptr)
                    more->voices = rt.live->voices;
                while (more->voices.size() < wanted)
                    more->voices.push_back (std::make_shared<LiveVoice> (sr));
                rt.live = more;
            }
        }

        // MIDI clips flattened to timestamped events
        const auto chan = (uint8) (rt.midiChannel - 1);
        for (auto& c : t->clips)
        {
            if (c.kind != ClipKind::midi)
                continue;

            for (auto& n : c.notes)
            {
                if (n.start >= c.length || n.start < 0.0 || ! t->pitchPlays (n.pitch))   // a lane muted in the Drum Sequencer
                    continue;

                const double endBeat = jmin (n.start + n.length, c.length);
                const auto vel = (uint8) jlimit (1, 127, roundToInt (n.velocity * 127.0f));
                RenderMidi on  { g->map.samplesAt (c.start + n.start), { (uint8) (0x90 | chan), (uint8) n.pitch, vel }, 3 };
                RenderMidi off { g->map.samplesAt (c.start + endBeat), { (uint8) (0x80 | chan), (uint8) n.pitch, 0 }, 3 };
                if (off.sample <= on.sample)
                    off.sample = on.sample + 1;
                if (n.chance < 1.0f)
                {
                    on.pair = off.pair = (int32) rt.skipped.size();
                    on.chance = n.chance;
                    rt.skipped.push_back (0);
                }
                rt.midiEvents.push_back (on);
                rt.midiEvents.push_back (off);
            }

            for (auto& e : c.events)
            {
                if (e.beat < 0.0 || e.beat >= c.length || e.size <= 0)
                    continue;

                RenderMidi m;
                m.sample = g->map.samplesAt (c.start + e.beat);
                m.size = (uint8) e.size;
                for (int b = 0; b < e.size; ++b)
                    m.data[b] = e.data[b];
                if (m.data[0] >= 0x80 && m.data[0] < 0xf0)
                    m.data[0] = (uint8) ((m.data[0] & 0xf0) | chan);
                rt.midiEvents.push_back (m);
            }
        }

        // Sort by time; at equal times note-offs go first so repeated notes retrigger.
        std::sort (rt.midiEvents.begin(), rt.midiEvents.end(), [] (const RenderMidi& a, const RenderMidi& b)
        {
            if (a.sample != b.sample)
                return a.sample < b.sample;
            const bool aOff = (a.data[0] & 0xf0) == 0x80;
            const bool bOff = (b.data[0] & 0xf0) == 0x80;
            return aOff && ! bOff;
        });
    }

    // --- tracks taking another track as their input. Sources are processed first; a
    // loop (A from B, B from A) is cut where it closes.
    {
        std::map<int, size_t> indexOf;
        for (size_t i = 0; i < g->tracks.size(); ++i)
            indexOf[g->tracks[i].track->id] = i;
        for (size_t i = 0; i < g->tracks.size(); ++i)
        {
            auto& rt = g->tracks[i];
            if (! rt.track->holdsClips() || ! rt.track->input.isTrack())
                continue;
            if (auto it = indexOf.find (rt.track->input.track); it != indexOf.end() && it->second != i
                && (rt.track->isAudio() || g->tracks[it->second].track->isMidi()))
                rt.inputTrack = (int) it->second;
        }

        std::vector<int> state (g->tracks.size(), 0);   // 0 new, 1 visiting, 2 placed
        std::function<void (size_t)> place = [&] (size_t i)
        {
            if (state[i] != 0)
                return;
            state[i] = 1;
            auto& rt = g->tracks[i];
            if (rt.inputTrack >= 0)
            {
                if (state[(size_t) rt.inputTrack] == 1)
                    rt.inputTrack = -1;                  // closes a loop
                else
                    place ((size_t) rt.inputTrack);
            }
            state[i] = 2;
            g->order.push_back (i);
        };
        for (size_t i = 0; i < g->tracks.size(); ++i)
            place (i);

        for (size_t i = 0; i < g->tracks.size(); ++i)
            if (const int src = g->tracks[i].inputTrack; src >= 0)
            {
                auto& s = g->tracks[(size_t) src];
                s.receivers.push_back ((int) i);
                if (g->tracks[i].kind == TrackKind::midi)
                {
                    s.tapMidi = true;
                    s.midiTap.ensureSize (4096);
                }
                else if (s.tap.getNumSamples() == 0)
                {
                    s.tap.setSize (2, bs);
                    s.tap.clear();
                }
            }
    }

    // --- dependency levels for parallel rendering (sources come first in g->order)
    {
        std::vector<int> level (g->tracks.size(), 0);
        for (auto i : g->order)
        {
            const int src = g->tracks[i].inputTrack;
            level[i] = src >= 0 ? level[(size_t) src] + 1 : 0;
            if ((size_t) level[i] >= g->levels.size())
                g->levels.resize ((size_t) level[i] + 1);
            g->levels[(size_t) level[i]].push_back (i);
        }
        for (size_t b = 0; b < g->buses.size(); ++b)
            g->busTasks.push_back (b);
    }

    // --- plug-in delay compensation
    for (auto& rt : g->tracks) g->trackLatency = jmax (g->trackLatency, rt.latency);
    for (auto& rt : g->buses)  g->busLatency = jmax (g->busLatency, rt.latency);
    g->masterLatency = g->master.latency;

    for (auto& rt : g->tracks)
    {
        rt.align.prepare (g->trackLatency - rt.latency);
        rt.direct.prepare (g->busLatency);
    }
    for (auto& rt : g->buses)
        rt.align.prepare (g->busLatency - rt.latency);

    graphLatency = g->trackLatency + g->busLatency + g->masterLatency;
    // The rings: from what you hear to what you play to it, along the tracks their input comes through.
    for (auto& rt : g->tracks)
        if (rt.ring != nullptr && rt.ring->listens)
        {
            int source = 0;
            const auto* from = &rt;
            for (int hops = 0; from->inputTrack >= 0 && hops < 64; ++hops)
            {
                from = &g->tracks[(size_t) from->inputTrack];
                source += from->latency;
            }
            const bool live = from->kind == TrackKind::audio && from->inputChannel >= 0;   // through the interface
            const int late = outputLatency + graphLatency;
            rt.loopOffset = (live ? getRecordOffsetSamples() : late) + source;
            rt.loopFreeOffset = rt.loopOffset - late;
            rt.ring->mono = from == &rt && live && ! rt.inputStereo;
        }
    lastLatencySignature = latencySignature();

    // --- cue mixes
    g->click.setSize (1, bs);
    g->cues.resize (edit->cues.size());
    for (size_t c = 0; c < edit->cues.size(); ++c)
    {
        auto& rc = g->cues[c];
        rc.cue = edit->cues[c];
        rc.trackSum.setSize (2, bs);
        rc.sum.setSize (2, bs);
        rc.trackDelay.prepare (g->busLatency);

        // A track routed into a return is heard through that return, not twice.
        for (size_t i = 0; i < g->tracks.size(); ++i)
            rc.trackLevels.push_back (g->tracks[i].outKind == OutputRoute::Kind::bus ? nullptr
                                                                                       : edit->cueLevel (*rc.cue, *edit->tracks[i]));
        for (size_t i = 0; i < g->buses.size(); ++i)
            rc.busLevels.push_back (edit->cueLevel (*rc.cue, *edit->buses[i]));
    }

    // --- plug-in transport info
    g->timeSigNum = edit->timeSigNum;
    g->timeSigDen = edit->timeSigDen;
    g->loopStartBeats = edit->loopStart;
    g->loopEndBeats = edit->loopEnd;

    // --- automation
    for (auto* v : { &g->autoGain, &g->autoPan, &g->autoMute, &g->autoL, &g->autoR, &g->autoSend })
        v->assign ((size_t) bs, 0.0f);
    g->automation = compileAutomation (*edit, sr);

    return g;
}

namespace
{
/** Listens to an automated plug-in parameter: turning the knob (in Lathe's device panel or the
    plug-in's own window) overrides its lane, as moving a fader does. A gesture (a knob grabbed)
    always counts. A change without one counts when it's on the message thread and isn't a value
    the lane has just played (some plug-ins echo what the host set). */
struct ParamWatch final : public AudioProcessorParameter::Listener
{
    ParamWatch (AudioProcessorParameter& p, std::shared_ptr<std::atomic<bool>> f, Edit& e, const AutoCurve& c,
                const std::atomic<int64>& pos, double rate)
        : param (p), flag (std::move (f)), edit (e), curve (c), position (pos), sampleRate (rate)
    {
        param.addListener (this);
    }
    ~ParamWatch() override   { param.removeListener (this); }

    void parameterValueChanged (int, float v) override
    {
        if (flag->load() || ! MessageManager::existsAndIsCurrentThread())
            return;
        // What the lane played over the last second (messages from a plug-in run separately
        // come a little late), and just ahead.
        const double now = (double) position.load();
        float lo = 1.0f, hi = 0.0f;
        for (int k = 0; k <= 32; ++k)
        {
            const float y = curve.valueAt (now - sampleRate + k * (sampleRate * 1.1 / 32.0));
            lo = jmin (lo, y);
            hi = jmax (hi, y);
        }
        if (v >= lo - 0.002f && v <= hi + 0.002f)
            return;
        takeOver();
    }

    void parameterGestureChanged (int, bool starting) override
    {
        if (starting && ! flag->load())
            takeOver();
    }

    void takeOver()
    {
        flag->store (true);
        edit.sendChangeMessage();   // the lane goes grey; the engine reads the flag
    }

    AudioProcessorParameter& param;
    std::shared_ptr<std::atomic<bool>> flag;
    Edit& edit;
    const AutoCurve& curve;
    const std::atomic<int64>& position;
    double sampleRate;
};
} // namespace

std::unique_ptr<AutomationSet> Engine::compileAutomation (Edit& e, double sr)
{
    auto set = std::make_unique<AutomationSet>();
    const auto map = e.tempoMap (sr);
    const double declick = kAutomationDeclickSeconds * sr;

    for (auto& t : e.allTracks())
    {
        AutomationSet::Lanes lanes;
        bool any = false;
        for (auto& lane : t->automation)
        {
            if (! lane.isActive())
                continue;
            // A parameter changes on the 64-sample grid, and a step lands there as a step (the
            // plug-in smooths its own controls).
            set->curves.push_back (std::make_unique<AutoCurve> (AutoCurve::compile (lane, map, lane.target.kind == AutoKind::param ? 0.0 : declick,
                                                                                    e.beatsPerBar())));
            const auto* curve = set->curves.back().get();
            switch (lane.target.kind)
            {
                case AutoKind::volume: lanes.volume = curve; any = true; break;
                case AutoKind::pan:    lanes.pan = curve; any = true; break;
                case AutoKind::mute:   lanes.mute = curve; any = true; break;
                case AutoKind::send:
                    if (auto send = e.sendFor (*t, lane.target))
                    {
                        lanes.sends.push_back ({ send.get(), curve });
                        any = true;
                    }
                    break;
                case AutoKind::param:
                {
                    auto slot = Edit::pluginFor (*t, lane.target);
                    auto* param = Edit::parameterFor (*t, lane.target);
                    if (slot == nullptr || param == nullptr)
                        break;   // the plug-in is missing, or the parameter is gone: kept, not played
                    AutomationSet::Lanes::Param pl;
                    pl.slot = slot.get();
                    pl.param = param;
                    pl.curve = curve;
                    pl.index = param->getParameterIndex();
                    auto flag = slot->overrideFlag (lane.target.param);
                    pl.overridden = flag.get();
                    if (auto* device = dynamic_cast<devices::Device*> (slot->instance.get()))
                    {
                        pl.ranged = dynamic_cast<RangedAudioParameter*> (param);
                        pl.deviceRaw = pl.ranged != nullptr ? device->state.getRawParameterValue (lane.target.param) : nullptr;
                    }
                    pl.remote = dynamic_cast<RemotePluginInstance*> (slot->instance.get());
                    set->watches.push_back (std::make_unique<ParamWatch> (*param, flag, e, *curve, positionSamples, sr));
                    set->flags.push_back (std::move (flag));
                    set->slots.push_back (slot);
                    lanes.params.push_back (pl);
                    any = true;
                    break;
                }
                default: break;
            }
        }
        // In chain order, so a plug-in's lanes sit together.
        std::stable_sort (lanes.params.begin(), lanes.params.end(), [&] (const auto& a, const auto& b)
        {
            auto order = [&] (const PluginSlot* s) { for (size_t i = 0; i < t->plugins.size(); ++i) if (t->plugins[i].get() == s) return i; return t->plugins.size(); };
            return order (a.slot) < order (b.slot);
        });
        if (any)
            set->byTrack.push_back ({ t.get(), std::move (lanes) });
    }
    std::sort (set->byTrack.begin(), set->byTrack.end(),
               [] (const auto& a, const auto& b) { return std::less<const Track*>() (a.first, b.first); });
    return set;
}

void Engine::updateAutomation()
{
    if (edit == nullptr)
        return;
    const double sr = deviceRate.load();
    if (sr <= 0.0)
        return;
    auto set = compileAutomation (*edit, sr);   // before the lock: the audio thread keeps going
    {
        const ScopedLock sl (graphLock);
        if (exporting || graph == nullptr)
        {
            // The export has the graph: it keeps the lanes it started with; rebuild after.
            if (exporting)
                rebuildAfterExport = true;
            return;   // `set` goes outside the lock
        }
        if (! exactlyEqual (graph->sampleRate, sr))
            return;
        std::swap (graph->automation, set);
    }
    // The old set goes here, on the message thread.
}

namespace
{
    void handOnDelays (RenderGraph& from, RenderGraph& to) noexcept
    {
        for (auto lists : { std::make_pair (&from.tracks, &to.tracks), std::make_pair (&from.buses, &to.buses) })
            for (auto& rt : *lists.second)
                for (auto& o : *lists.first)
                    if (o.track == rt.track)
                    {
                        rt.align.takeOver (o.align);
                        rt.direct.takeOver (o.direct);
                    }
        for (auto& c : to.cues)
            for (auto& o : from.cues)
                if (o.cue == c.cue)
                    c.trackDelay.takeOver (o.trackDelay);
    }
}

/** The recording that's going on carries on in this snapshot's track. */
static void hookTakes (const RecordSession& session, RenderTrack& rt)
{
    for (auto& t : session.audio)
    {
        if (t->track == rt.track)
            (t->print ? rt.print : rt.take) = t.get();
        if (t->print && t->target == rt.track)
            rt.printedOver = true;
    }
    for (auto& t : session.midi)
        if (t->track == rt.track)
            rt.midiTake = t.get();
}

void Engine::installGraph (std::unique_ptr<RenderGraph> g)
{
    std::unique_ptr<RenderGraph> old;
    {
        const ScopedLock sl (graphLock);
        if (exporting)
        {
            rebuildAfterExport = true;
            old = std::move (g);   // export owns the plug-ins right now
        }
        else
        {
            // Hook any active recording takes onto the new snapshot.
            if (g != nullptr && recordSession != nullptr)
            {
                for (auto& rt : g->tracks)
                {
                    hookTakes (*recordSession, rt);
                }
            }

            if (g != nullptr)
            {
                movePositions (g->map);
                if (const auto at = positionSamples.load(); g->loop && at >= g->loopEnd && graph != nullptr && graph->loop && playing.load()
                    && exactlyEqual (g->loopEndBeats, graph->loopEndBeats) && g->map.beatAt ((double) at) < g->loopEndBeats + 0.01)
                    positionSamples = g->loopStart;   // rounded on to the loop's end: it jumps, as it would have
                playHead.map = g->map;
                playHead.num = g->timeSigNum;
                playHead.den = g->timeSigDen;
                playHead.looping = g->loop;
                playHead.loopStartBeats = g->loopStartBeats;
                playHead.loopEndBeats = g->loopEndBeats;
            }

            // What's on its way through the delays that line tracks up isn't lost: with a plug-in's latency
            // in the song, every edit would leave a gap that long (and the looper edits while you play).
            if (graph != nullptr && g != nullptr)
                handOnDelays (*graph, *g);

            // What the session is playing carries on in the new snapshot.
            handOnSession (graph.get(), g.get());
            joinLoops (graph.get(), g.get());

            old = std::move (graph);
            graph = std::move (g);
        }
    }
    // `old` is destroyed here, on the message thread, outside the lock.
}

TempoMap Engine::editMap() const
{
    const double sr = deviceRate.load() > 0 ? deviceRate.load() : 48000.0;
    return edit != nullptr ? edit->tempoMap (sr) : TempoMap (120.0, sr);
}

void Engine::movePositions (const TempoMap& to)
{
    // Called with graphLock held: the audio thread is between blocks.
    if (to == positionMap)
        return;
    const auto from = positionMap;
    positionMap = to;
    auto move = [&] (int64 at) { return (int64) std::llround (to.positionAt (from.beatAt ((double) at))); };

    const auto was = positionSamples.load();
    // Playing, `was` is the first sample that hasn't played: the new place is the first one whose
    // beats haven't, so no note or click right there is lost.
    const auto now = jmax ((int64) 0, playing.load() ? (int64) std::floor (to.positionAt (from.beatAt ((double) was - 0.5)) + 0.5) : move (was));
    positionSamples = now;
    if (const auto s = seekRequest.load(); s >= 0)
        seekRequest = move (s);
    if (const auto s = stopAtSamples.load(); s >= 0)
        stopAtSamples = move (s);

    clockSeq.fetch_add (1, std::memory_order_acq_rel);
    clockPos.store (clockPos.load() == was ? now : move (clockPos.load()), std::memory_order_relaxed);
    if (const auto s = clockLoopStart.load(); s >= 0) clockLoopStart.store (move (s), std::memory_order_relaxed);
    if (const auto s = clockLoopEnd.load(); s >= 0)   clockLoopEnd.store (move (s), std::memory_order_relaxed);
    clockSeq.fetch_add (1, std::memory_order_release);

    if (recordSession == nullptr)
        return;
    // What's been recorded so far stays on the beats it was played on.
    for (auto* at : { &recordSession->from, &recordSession->to })
        if (at->load() >= 0)
            *at = at->load() == was ? now : move (at->load());
    for (auto& t : recordSession->audio)
        if (t->startSample >= 0)
            t->startSample = move (t->startSample);
    for (auto& t : recordSession->midi)
        if (t->startSample >= 0)
        {
            t->startSample = move (t->startSample);
            t->endSample = t->endSample == was ? now : move (t->endSample);
            for (auto& e : t->events)
                e.sample = move (e.sample - t->offset) + t->offset;
        }
    if (auto* log = recordSession->launches.get())
    {
        for (size_t i = 0; i < log->count; ++i)
        {
            log->entries[i].at = move (log->entries[i].at);
            log->entries[i].launchedAt = move (log->entries[i].launchedAt);
        }
        if (log->startPos >= 0)
            log->startPos = move (log->startPos);
        if (log->expectedPos >= 0)
            log->expectedPos = log->expectedPos == was ? now : move (log->expectedPos);
    }
}

/** Loops that begin in this snapshot as if they'd been playing since some time (splitLoop, a fold). Called
    with graphLock held, once the session has been handed on. */
void Engine::joinLoops (RenderGraph* from, RenderGraph* to)
{
    if (to == nullptr)
        return;
    auto in = [] (RenderGraph* g, int id) -> RenderTrack*
    {
        if (g != nullptr)
            for (auto& rt : g->tracks)
                if (rt.track->id == id)
                    return &rt;
        return nullptr;
    };
    for (auto& j : loopJoins)
    {
        auto* rt = in (to, j.trackId);
        auto* source = in (to, j.from >= 0 ? j.from : j.trackId);
        if (rt == nullptr || source == nullptr || source->session.playing < 0 || j.row < 0 || j.row >= (int) rt->slots.size() || rt->slots[(size_t) j.row].looped == nullptr)
            continue;
        auto& s = rt->session;
        // From what it was playing (or nothing) to what it plays now, over a moment.
        auto* was = in (from, j.trackId);
        rt->prevLoop = was != nullptr && was->session.playing >= 0 && was->session.playing < (int) was->slots.size() ? was->slots[(size_t) was->session.playing].looped : nullptr;
        const int64 began = was != nullptr ? (from->inBeats ? was->session.launchedSample : was->session.launchedAt) : sessionClock;
        if (rt->prevLoop == nullptr)
            rt->prevLoop = j.silence;
        const auto at = source->session.launchedAt, sample = source->session.launchedSample;
        if (j.from >= 0 && rt != source)
        {
            s = {};
            s.launchedAt = at;
            s.launchedSample = sample;
        }
        if (j.at != LoopJoin::kAsItWas)
            s.launchedAt = s.launchedSample = j.at;
        s.playing = j.row;
        s.overriding = true;
        s.queued = -1;
        s.fadeInAt = -1;
        // (A fold is the same sound as what it takes the place of: it goes straight over to it.)
        if (j.at != LoopJoin::kAsItWas)
        {
            rt->prevLoop = nullptr;
            rt->track->rtGainValid = false;
        }
        s.prevLaunched = began;
        s.prevLeft = rt->prevLoop != nullptr ? kLoopSwitch : 0;
    }
    if (atLoopJoin)
        atLoopJoin();
    for (auto& p : loopsToQuiet)
        if (p->instance != nullptr)
            p->instance->reset();
}

/** When the rings being folded began, on the session's clock. False if one isn't playing the loop it was. */
bool Engine::readFoldTimes (FoldJob& job, std::vector<int64>& launched)
{
    const ScopedLock sl (graphLock);
    launched.clear();
    if (graph == nullptr || graph->inBeats)
        return false;
    for (size_t i = 0; i < job.ids.size(); ++i)
        for (auto& rt : graph->tracks)
            if (rt.track->id == job.ids[i])
            {
                if (rt.session.playing != job.rows[i] || rt.session.stopNow)
                    return false;
                launched.push_back (rt.session.launchedAt);
            }
    return launched.size() == job.ids.size();
}

void Engine::handOnSession (RenderGraph* from, RenderGraph* to)
{
    // Called with graphLock held: the audio thread isn't using either snapshot.
    auto cancel = [] (SlotTake* take)
    {
        if (take != nullptr && take->state.load() != SlotTake::done)
            take->state = SlotTake::cancelled;
    };

    if (to == nullptr)
    {
        if (from != nullptr)
            for (auto& rt : from->tracks)
                cancel (rt.session.take);
        for (int i = 0; i < kMaxSessionTracks; ++i)
            sessionCells[(size_t) i].trackId = -1;
        return;
    }

    auto rowIn = [] (const RenderGraph& a, const RenderGraph& b, int row) -> int
    {
        if (row < 0 || row >= (int) a.sceneUids.size())
            return row == kQueuedStop ? kQueuedStop : -1;
        const auto& uid = a.sceneUids[(size_t) row];
        for (size_t i = 0; i < b.sceneUids.size(); ++i)
            if (b.sceneUids[i] == uid)
                return (int) i;
        return -1;
    };

    std::set<const RenderTrack*> handedOn;
    for (auto& rt : to->tracks)
    {
        if (from == nullptr)
            break;
        const RenderTrack* old = nullptr;
        for (auto& o : from->tracks)
            if (o.track == rt.track)
                old = &o;
        if (old == nullptr)
            continue;
        handedOn.insert (old);
        rt.session.dice = old->session.dice;   // the rolls carry on
        rt.session.arrHeld = old->session.arrHeld;
        if (rt.ring != nullptr && rt.ring == old->ring)
        {
            // What the ring has recorded and this snapshot has plays from there now.
            auto loopIn = [&] (int64 scene) -> loops::LoopPlay*
            {
                for (size_t r = 0; r < rt.slots.size(); ++r)
                    if (to->sceneTags[r] == scene)
                        return rt.slots[r].looped.get();
                return nullptr;
            };
            for (size_t r = 0; r < old->slots.size(); ++r)
                if (const auto* was = old->slots[r].looped.get())
                    if (auto* now = loopIn (from->sceneTags[r]))
                        for (auto& l : now->layers)
                            for (auto& o : was->layers)
                                if (o.uid == l.uid)
                                    l.rtGain = o.rtGain;
            rt.ring->handOver (rt.loopSeq, loopIn, [&] (int row) { return rowIn (*from, *to, row); });
            rt.liveLoop = old->liveLoop;
        }
        if (old->session.idle())
        {
            for (auto* v : { old->session.voice, old->session.tailVoice, old->session.upVoice })
                if (v != nullptr)
                    v->state.store (LiveVoice::free, std::memory_order_release);
            continue;
        }

        auto s = old->session;
        // Positions are kept in beats, so a tempo change keeps the clip where it was in the bar.
        // (Counted in ticks of a beat, they are already.)
        const double scale = from->unitsPerBeat > 0.0 ? to->unitsPerBeat / from->unitsPerBeat : 1.0;
        const int64 fromClock = from->inBeats ? sessionTick : sessionClock, clockNow = to->inBeats ? sessionTick : sessionClock;
        auto rescale = [&] (int64 at)
        {
            return from->inBeats && to->inBeats ? at : clockNow + (int64) std::llround ((double) (at - fromClock) * scale);
        };
        if (! from->inBeats)
            s.launchedSample = s.launchedAt;
        s.launchedAt = rescale (s.launchedAt);
        s.tailLaunch = rescale (s.tailLaunch);
        s.recStartUnit = rescale (s.recStartUnit);
        const auto ownSpeed = [&] (const RenderTrack& r, int row) { return row >= 0 && row < (int) r.slots.size() && r.slots[(size_t) row].timed; };
        if (! to->inBeats)
        {
            if (ownSpeed (*old, s.playing))
                s.launchedAt = s.launchedSample;   // it carries on where it is in its audio
            if (const auto* sl = old->slotAt (s.playing); sl != nullptr && sl->looped != nullptr && sl->looped->free)
                s.launchedAt = s.launchedSample;   // (off the grid)
            s.launchedSample = s.launchedAt;
        }
        s.followSample = -1;
        s.leadRow = -1;
        if (const int now = rowIn (*from, *to, s.playing); now >= 0 && ! s.stopNow && s.playing < (int) old->slots.size())
            if (const auto *a = old->slots[(size_t) s.playing].looped.get(), *b = rt.slots[(size_t) now].looped.get(); a != nullptr && b != nullptr)
            {
                bool same = a->half == b->half && a->reverse == b->reverse && std::abs (a->length - b->length) < 0.5;
                for (auto& x : a->layers)
                    for (auto& y : b->layers)
                        same = same && (x.uid != y.uid || x.stretched == y.stretched);
                if (! same)
                {
                    rt.prevLoop = old->slots[(size_t) s.playing].looped;
                    s.prevLaunched = old->session.playing >= 0 && ! from->inBeats ? old->session.launchedAt : old->session.launchedSample;
                    s.prevLeft = kLoopSwitch;
                }
                else if (s.prevLeft > 0)
                    rt.prevLoop = old->prevLoop;
            }
        if (rt.prevLoop == nullptr)
            s.prevLeft = 0;
        if (s.followAt >= 0) s.followAt = jmax (clockNow, rescale (s.followAt));
        if (s.queued != -1)  s.queuedAt = jmax (clockNow, rescale (s.queuedAt));

        auto filled = [&] (int row) { return rt.slotAt (row) != nullptr; };
        const bool wasPlaying = s.playing >= 0;
        const int oldRow = s.playing;
        s.playing = rowIn (*from, *to, s.playing);
        if (s.playing >= 0 && filled (s.playing))
        {
            s.awaitingClip = false;
            // Its follow action was turned on or off, or its "after" (or its length) changed, while it
            // plays: due the next time round, counting from its launch.
            const int64 after = rt.slotAt (s.playing)->followAfter;
            const int64 before = oldRow < (int) old->slots.size() ? old->slots[(size_t) oldRow].followAfter : 0;
            if (after <= 0)
                s.followAt = -1;
            else if (rt.slotAt (s.playing)->followsAtEnd)
            {
                const int64 played = jmax ((int64) 0, sessionClock - s.launchedSample);
                s.followSample = s.launchedSample + jmax ((int64) 1, (played + after - 1) / after) * after;
                s.followAt = std::numeric_limits<int64>::max();   // (advanceSession works it out)
            }
            else if (s.followAt < 0 || from->inBeats != to->inBeats || std::abs (rescale (fromClock + before) - (from->inBeats && to->inBeats ? fromClock : clockNow) - after) > 1)
            {
                const int64 played = jmax ((int64) 0, clockNow - s.launchedAt);
                s.followAt = s.launchedAt + jmax ((int64) 1, (played + after - 1) / after) * after;
            }
        }
        else if (s.playing >= 0 && ! s.awaitingClip)
            s.playing = -1;   // its clip was taken out of the slot
        if (wasPlaying && s.playing < 0)
        {
            s.followAt = -1;
            s.awaitingClip = false;
            s.needFlush = true;
        }
        s.tailRow = rowIn (*from, *to, s.tailRow);
        if (s.tailRow < 0 || ! filled (s.tailRow))
            s.tailLeft = 0;
        s.recRow = rowIn (*from, *to, s.recRow);
        if (s.queued >= 0)
        {
            s.queued = rowIn (*from, *to, s.queued);
            if (s.queued < 0 || (! s.queuedRecord && ! filled (s.queued) && s.queued != s.recRow))
                s.queued = -1;
        }
        if (s.take != nullptr && s.recRow < 0)
        {
            cancel (s.take);   // its scene was deleted
            s.take = nullptr;
            s.recStart = s.recStopAt = -1;
        }
        if (s.queuedRecord && (s.take == nullptr || s.queued < 0))
        {
            s.queuedRecord = false;
            s.queued = -1;
        }
        // Its voices come along if the clip still needs them.
        auto release = [] (LiveVoice*& v)
        {
            if (v != nullptr)
                v->state.store (LiveVoice::free, std::memory_order_release);
            v = nullptr;
        };
        const bool live = rt.live != nullptr;
        if (! live || s.playing < 0 || ! rt.slots[(size_t) s.playing].live)
            release (s.voice);
        if (! live || s.tailLeft <= 0)
            release (s.tailVoice);
        release (s.upVoice);
        s.upRow = -1;
        s.upAt = -1;
        rt.session = s;
    }
    // A track that's gone drops its recording.
    if (from != nullptr)
        for (auto& o : from->tracks)
            if (handedOn.count (&o) == 0)
                cancel (o.session.take);

    // Which cell is which track's, and which of its rows hold clips (lock-free for any thread).
    for (int i = 0; i < kMaxSessionTracks; ++i)
    {
        auto& cell = sessionCells[(size_t) i];
        if (i >= (int) to->tracks.size())
        {
            cell.trackId = -1;
            continue;
        }
        const auto& rt = to->tracks[(size_t) i];
        cell.trackId = rt.track->id;
        for (size_t w = 0; w < cell.filled.size(); ++w)
        {
            uint64 bits = 0;
            for (size_t b = 0; b < 64; ++b)
                if (const auto row = w * 64 + b; row < rt.slots.size() && rt.slots[row].filled)
                    bits |= (uint64) 1 << b;
            cell.filled[w] = bits;
        }
    }
}

void Engine::rebuild()
{
    {
        const ScopedLock sl (graphLock);
        if (exporting)
        {
            rebuildAfterExport = true;
            return;
        }
    }

    // A plug-in that's already running needs re-preparing when the device rate or
    // block size changed. Take the current snapshot away from the audio thread first.
    bool reprepare = false;
    const double sr = deviceRate.load();
    const int bs = deviceBlock.load();
    if (edit != nullptr)
    {
        auto check = [&] (const Track& t)
        {
            for (auto& p : t.plugins)
                if (p->instance != nullptr && p->preparedRate > 0 && (! exactlyEqual (p->preparedRate, sr) || p->preparedBlock != bs))
                    reprepare = true;
        };
        for (auto& t : edit->tracks) check (*t);
        for (auto& t : edit->buses)  check (*t);
        check (*edit->master);
    }

    if (reprepare)
        installGraph (nullptr);

    auto g = buildGraph();
    if (g == nullptr && edit != nullptr)   // no audio device: the playhead still follows the tempo
    {
        const ScopedLock sl (graphLock);
        movePositions (editMap());
    }
    installGraph (std::move (g));
    pool.getStretches().purgeUnused();   // renders for clip settings that are gone now
}

void Engine::setEdit (Edit* e)
{
    if (cancelCountIn() || recording)
        finishRecording();

    playing = false;
    recording = false;
    clearAutoStop();
    installGraph (nullptr);
    finishSlotRecordings();   // (any left are cancelled: their files go)
    tempoWaiting = {};
    keepSince = 0;
    cancelFold ({});
    retireRings();
    serviceLoops();
    if (loopNoteFile != File())
        loopNoteFile.deleteFile();
    loopNoteFile = File();
    loopsNoted = {};
    edit = e;
    {
        const ScopedLock sl (graphLock);
        positionSamples = 0;
        positionMap = editMap();
    }
    if (edit != nullptr)
        edit->interfaceInputs = inputCount;
    rebuild();
}

//==============================================================================
// Transport
//==============================================================================
double Engine::getPlayheadBeats() const
{
    if (edit == nullptr)
        return 0.0;
    return positionMap.beatAt ((double) positionSamples.load());
}

double Engine::getDisplayPlayheadBeats() const
{
    const double sr = positionMap.getSampleRate();
    if (edit == nullptr)
        return 0.0;
    int64 pos = 0, loopStart = -1, loopEnd = -1;
    double dueMs = 0.0, blockMs = 0.0;
    bool rolling = false;
    for (int tries = 0; tries < 8; ++tries)
    {
        const auto before = clockSeq.load (std::memory_order_acquire);
        pos = clockPos.load (std::memory_order_relaxed);
        dueMs = clockDueMs.load (std::memory_order_relaxed);
        blockMs = clockBlockMs.load (std::memory_order_relaxed);
        loopStart = clockLoopStart.load (std::memory_order_relaxed);
        loopEnd = clockLoopEnd.load (std::memory_order_relaxed);
        rolling = clockRolling.load (std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_acquire);
        if ((before & 1u) == 0 && before == clockSeq.load (std::memory_order_relaxed))
            break;
    }
    // A seek or Stop since that block, or no audio running: the position as it is.
    if (! rolling || ! playing.load() || seekRequest.load() >= 0 || blockMs <= 0.0)
        return getPlayheadBeats();

    // `pos` is where the playhead is when the next block is due. Before then it's that much
    // behind; after (a late block) it may run on half a block, no more.
    const double ms = jlimit (-blockMs, blockMs * 0.5, Time::getMillisecondCounterHiRes() - dueMs);
    double at = (double) pos + ms * 0.001 * sr;
    if (loopEnd > loopStart && loopStart >= 0 && at < (double) loopStart && pos >= loopStart)
        at = (double) loopEnd - ((double) loopStart - at);   // just before a loop jump: still at the end
    return positionMap.beatAt (jmax (0.0, at));
}

void Engine::seekTo (double beats)
{
    if (edit == nullptr)
        return;
    const auto s = positionMap.samplesAt (jmax (0.0, beats));
    positionSamples = s;
    seekRequest = s;
    clearAutoStop();   // a seek means someone else took over the transport
}

void Engine::setProcessingThreads (int threads)
{
    requestedThreads = jlimit (0, 64, threads);
    if (MessageManager::getInstanceWithoutCreating() == nullptr || MessageManager::getInstance()->isThisTheMessageThread())
        updatePool();
    else
        poolDirty = true;
}

int Engine::autoProcessingThreads()
{
    int cores = SystemStats::getNumPhysicalCpus();
   #if JUCE_MAC
    // Apple silicon: only the performance cores (hw.perflevel0); efficiency cores would set the pace.
    int perf = 0;
    size_t size = sizeof (perf);
    if (sysctlbyname ("hw.perflevel0.physicalcpu", &perf, &size, nullptr, 0) == 0 && perf > 0)
        cores = perf;
   #endif
    return jlimit (1, 16, cores);
}

void Engine::setAutoStop (double stopAtBeats, int loopPasses)
{
    if (edit == nullptr)
        return;
    stopAtSamples = stopAtBeats < 0.0 ? (int64) -1 : positionMap.samplesAt (stopAtBeats);
    loopPassesLeft = jmax (0, loopPasses);
}

double Engine::getAutoStopBeats() const
{
    const auto s = stopAtSamples.load();
    if (s < 0 || edit == nullptr)
        return -1.0;
    return positionMap.beatAt ((double) s);
}

void Engine::play()
{
    // During a count-in the audio thread starts the song, on the downbeat with the recording.
    if (edit == nullptr || playing || isCountingIn())
        return;

    seekTo (edit->insertMarker);
    playing = true;
}

bool Engine::cancelCountIn()
{
    const ScopedLock sl (graphLock);   // the audio callback holds it while it runs
    if (countInLeft.exchange (0) <= 0)
        return false;
    // What was launched meanwhile was waiting for the downbeat: it mustn't start with the next Play.
    takeSessionCommands();
    dropWaitingLaunches (sessionPendingCount);
    return true;
}

void Engine::stop()
{
    if (edit == nullptr)
        return;

    clearAutoStop();

    if (const bool wasCounting = cancelCountIn(); wasCounting || recording)
    {
        finishRecording();
        if (wasCounting)
            return;   // stopped during the count-in: nothing was playing
    }

    if (playing)
    {
        if (std::exchange (arrangeOnStop, false))
            backToArrangement();   // what was printed plays next time, and the loops don't play with it
        playing = false;
        notesOffRequest = true;
        seekTo (edit->insertMarker);
    }
    else
    {
        // Stop again: back to the start.
        edit->insertMarker = 0.0;
        seekTo (0.0);
        edit->sendChangeMessage();
    }
}

void Engine::toggleRecord()
{
    if (cancelCountIn() || recording)   // (pressed again during the count-in: cancel it)
        finishRecording();
    else
        startRecording();
}

int Engine::getCountInBeatsLeft() const
{
    const auto left = countInLeft.load();
    if (left <= 0 || countInSamplesPerClick <= 0.0)
        return 0;
    return (int) std::ceil ((double) left / countInSamplesPerClick - 1.0e-6);
}

void Engine::startRecording()
{
    if (edit == nullptr || recording || isCountingIn())
        return;

    clearAutoStop();   // recording runs until you stop it

    if (deviceRate.load() <= 0.0 || graph == nullptr)
    {
        status ("Can't record: no audio device is running. Check Options > Audio/MIDI Settings.");
        return;
    }

    edit->ensureWorkDir();
    const double sr = deviceRate.load();
    auto session = std::make_unique<RecordSession>();
    session->audioOffset = getRecordOffsetSamples();
    session->midiOffset = outputLatency + graphLatency;
    StringArray skipped;   // why armed tracks won't record
    const bool printing = printWhenRecording.load() && ! edit->rings().empty();
    session->prints = printing;

    for (auto& t : edit->tracks)
    {
        if (! t->arm || (printing && t->looper))
            continue;

        if (t->isAudio())
        {
            auto take = std::make_unique<RecordTake>();
            take->track = t;

            if (t->input.isTrack())
            {
                // Another track's sound, taken inside Lathe: no interface latency. Line it up
                // the way a live MIDI performance is (you play to what you hear), plus the
                // source's own plug-in latency.
                const RenderTrack* src = nullptr;
                for (auto& rt : graph->tracks)
                    if (rt.track->id == t->input.track)
                        src = &rt;
                if (src == nullptr)
                {
                    skipped.add (t->name + " takes its input from a track that isn't there anymore, so it won't record.");
                    continue;
                }
                take->stereo = true;
                take->offset = session->midiOffset + src->latency;
            }
            else
            {
                if (t->input.channel < 0 || t->input.channel >= numDeviceInputs)
                {
                    skipped.add (missingInput (*t) + ", so it won't record. Pick another input on the track.");
                    continue;
                }
                take->channel = t->input.channel;
                take->stereo = t->input.stereo && t->input.channel + 1 < numDeviceInputs;
                take->offset = session->audioOffset;
            }

            take->disk->room = diskRoomForTests;
            int takeNumber = 1;
            for (auto& c : t->clips)
                if (c.kind == ClipKind::audio)
                    ++takeNumber;

            if (! take->open (edit->getAudioDir().getNonexistentChildFile (File::createLegalFileName (t->name) + " " + String (takeNumber), ".wav", false),
                              sr, diskThread))
            {
                skipped.addIfNotAlreadyThere (cantWrite (take->file) + " So nothing can be recorded there.");
                continue;
            }
            session->audio.push_back (std::move (take));
        }
        else if (t->isMidi())
        {
            auto take = std::make_unique<MidiTake>();
            take->track = t;
            take->events.reserve (200000);
            take->offset = session->midiOffset;   // played: you play to what you hear
            for (auto& rt : graph->tracks)
                if (rt.track == t)
                {
                    if (rt.recordGenerated)
                    {
                        take->offset = 0;          // generated in step with the playhead
                        take->generatedBy = rt.generatorName;
                    }
                    else if (rt.inputTrack >= 0 && graph->tracks[(size_t) rt.inputTrack].recordGenerated)
                    {
                        take->offset = 0;
                    }
                }
            session->midi.push_back (std::move (take));
        }
    }

    String printed;
    if (printing)
        if (const auto why = addPrints (*session, printed); why.isNotEmpty())
            skipped.add (why);

    // A song with launch clips: what you launch is recorded onto the arrangement too.
    if (edit->hasSessionClips())
    {
        session->launches = std::make_unique<LaunchLog>();
        session->launches->entries.resize (LaunchLog::kSize);
        // Arm picks the tracks, from the moment each is armed (logLaunches notes it): armed ones
        // record what's launched on them (or their input, if nothing is), the rest play along.
    }

    if (! skipped.isEmpty())
        status (skipped.joinIntoString (" "));
    if (session->audio.empty() && session->midi.empty() && session->launches == nullptr)
    {
        if (skipped.isEmpty())
            status ("Arm a track to record (the round button on the track).");
        return;
    }
    if (skipped.isEmpty())
        status ({});   // what the last try said, if it didn't record
    if (printed.isNotEmpty() && skipped.isEmpty())
        status (printed);
    if (session->audio.empty() && session->midi.empty() && skipped.isEmpty())
        status ("Recording what you launch: the launch clips you play go onto the arrangement.");

    {
        const ScopedLock sl (graphLock);
        if (session->launches != nullptr)
            session->launches->gen = (int64) ++launchLogGen << 20;   // (a seek moves it on by one)
        launchRecording = session->launches != nullptr;
        recordSession = std::move (session);
        if (graph != nullptr)
        {
            for (auto& rt : graph->tracks)
            {
                hookTakes (*recordSession, rt);
            }
        }
        recordStartBeats = playing ? getPlayheadBeats() : edit->insertMarker;

        // From a stop, with count-in on: click first. The audio thread starts playing and
        // recording on the downbeat, in the same block, so the take lines up exactly.
        const int bars = countInBars.load();
        if (! playing && bars > 0 && graph != nullptr && graph->samplesPerBeat > 0.0)
        {
            // It counts at the tempo where the recording starts, all the way.
            countInSamplesPerClick = TempoMap (graph->map.bpmAt (edit->insertMarker), graph->sampleRate).startSamplesPerBeat() * graph->beatsPerClick;
            countInTotal = (int64) std::llround (countInSamplesPerClick * jmax (1, graph->clicksPerBar) * bars);
            seekTo (edit->insertMarker);
            countInLeft = countInTotal;
            return;
        }
        recording = true;
    }

    if (! playing)
        play();
}

namespace
{
    /** Makes a track's arrangement silent from `from` to `to`: its gaps become silent spans. */
    void fillSilence (std::vector<Edit::LaunchSpan>& spans, int trackId, int64 from, int64 to)
    {
        std::vector<Edit::LaunchSpan> mine;
        for (auto& sp : spans)
            if (sp.trackId == trackId)
                mine.push_back (sp);
        std::sort (mine.begin(), mine.end(), [] (auto& a, auto& b) { return a.from < b.from; });
        int64 at = from;
        auto gap = [&] (int64 a, int64 b)
        {
            if (b <= a)
                return;
            Edit::LaunchSpan sp;
            sp.trackId = trackId;
            sp.from = a;
            sp.to = b;
            sp.overriding = true;
            spans.push_back (sp);
        };
        for (auto& sp : mine)
        {
            gap (at, sp.from);
            at = jmax (at, sp.to);
        }
        gap (at, to);
        for (auto& sp : spans)
            if (sp.trackId == trackId)
                sp.overriding = true;
    }
}

bool Engine::isPrinting() const   { return recordSession != nullptr && recordSession->prints; }

double Engine::printMinutes (int64 bytesFree, double sampleRate, int tracks) noexcept
{
    return (double) bytesFree / (jmax (1.0, sampleRate) * 2.0 * 3.0 * jmax (1, tracks)) / 60.0;
}

/** Printing the looper (docs/looper-engine.md): a take for each ring, and for the Input, which is what you
    hear of a loop while you play it. Returns why there are none, if there can't be; `said` is what to say. */
String Engine::addPrints (RecordSession& session, String& said)
{
    const double rate = deviceRate.load();
    const double here = playing ? getPlayheadBeats() : edit->insertMarker;
    std::vector<std::shared_ptr<Track>> tracks = edit->rings();
    int count = (int) tracks.size();
    // The Input, unless it records itself (armed), or has something of its own on the arrangement here.
    if (const auto source = edit->loopSource(); source != nullptr && ! source->arm.load()
        && std::none_of (source->clips.begin(), source->clips.end(), [here] (const Clip& c) { return c.end() > here + 1.0e-6; }))
    {
        tracks.insert (tracks.begin(), source);
        ++count;
    }
    const auto folder = edit->getAudioDir();
    const auto space = folder.getBytesFreeOnVolume();
    const double minutes = printMinutes (space, rate, count);
    if (space >= 0 && minutes < 2.0)
        return "There isn't room on the disk to print the loops: it has " + File::descriptionOfSizeInBytes (space) + " free, and " + String (count)
               + " tracks take about 1 GB an hour each. Make some room, then try again.";

    int ringOffset = 0;
    for (auto& rt : graph->tracks)
        if (rt.ring != nullptr && rt.ring->listens && ringOffset == 0)
            ringOffset = rt.loopOffset;
    for (auto& t : tracks)
    {
        const RenderTrack* rt = nullptr;
        for (auto& r : graph->tracks)
            if (r.track == t)
                rt = &r;
        if (rt == nullptr)
            continue;
        auto take = std::make_unique<RecordTake>();
        take->print = true;
        take->track = t;
        take->stereo = true;
        // A loop plays with the song; what you play to it arrives later, as in the loops it makes.
        take->delay = graph->trackLatency + (t->looper ? 0 : ringOffset - rt->latency);
        take->recordedFrom = positionMap.samplesAt (here);
        take->targetName = t->name + " (printed)";
        for (auto& other : edit->tracks)
            if (other->name == take->targetName && other->isAudio() && ! other->looper && ! other->arm.load())
                take->target = other;
        take->disk->room = diskRoomForTests;
        if (! take->open (folder.getNonexistentChildFile (File::createLegalFileName (take->targetName), ".wav", false), rate, diskThread))
            return cantWrite (take->file) + " So nothing can be printed there.";
        session.audio.push_back (std::move (take));
    }
    said = "Printing the looper: each ring gets one long clip of what you hear, effects included. Press Record again to stop.";
    if (space >= 0 && minutes < 60.0)
        said << " There's room on the disk for about " << roundToInt (minutes) << " minutes.";
    return {};
}

/** The prints go onto their tracks, in place of what was there. Returns how many were heard. */
int Engine::placePrints (RecordSession& session, const TempoMap& map, bool begun)
{
    const int64 from = session.from, to = session.to;
    if (from < 0 || to <= from)
        return 0;
    int placed = 0;
    auto begin = [&]
    {
        if (! begun)
            edit->beginClipEdit();
        begun = true;
    };
    std::shared_ptr<Track> above;
    for (auto& r : edit->rings())
        above = r;
    for (auto& take : session.audio)
    {
        if (! take->print)
            continue;
        if (take->target != nullptr && edit->findTrack (take->target->id) == take->target)
            above = take->target;
        const int64 usable = take->numSamples - take->offset;
        if (take->startSample < 0 || usable <= 0)
            take->file.deleteFile();   // it wasn't heard
        else if (edit->findTrack (take->track->id) != take->track)
            take->file.deleteFile();   // taken out of the song meanwhile
        else
        {
            begin();
            auto& ring = *take->track;
            auto t = take->target;
            if (t == nullptr || edit->findTrack (t->id) != t)
            {
                // After the rings and the prints before it, or beside its ring in a group.
                const bool beside = ring.isAudio() && ring.groupId >= 0;
                t = edit->addTrackBelow (beside ? ring : *above, take->targetName);
                t->groupId = beside ? ring.groupId : -1;
                t->output = ring.output;
                t->colour = ring.colour;
                t->input = {};
                for (auto& s : ring.sends)
                    if (s->levelDb.load() > kSilenceDb)
                    {
                        auto send = std::make_shared<Send>();
                        send->busId = s->busId;
                        send->levelDb = s->levelDb.load();
                        t->sends.push_back (send);
                    }
                above = t;
            }
            // It begins with its first sound: a loop's on a beat, if that's where it came in.
            auto start = take->startSample.load();
            int64 skip = take->offset;
            const auto heard = start + jmax ((int64) 0, take->firstSound - take->offset);
            const auto line = map.samplesAt (std::round (map.beatAt ((double) heard) * 4.0) / 4.0);
            if (line >= start && std::abs (heard - line) <= 96)
            {
                skip += line - start;
                start = line;
            }
            Clip c;
            c.id = edit->newId();
            c.kind = ClipKind::audio;
            c.name = take->file.getFileNameWithoutExtension();
            c.file = take->file;
            c.sourceOffset = skip;
            c.start = map.beatAt ((double) start);
            c.length = map.beatsBetween (start, start + take->numSamples - skip);
            edit->clearRange (*t, jmin (c.start, map.beatAt ((double) from)), jmax (c.end(), map.beatAt ((double) to)));
            t->clips.push_back (c);
            // What the ring had on the arrangement there is in the print too.
            edit->clearRange (ring, map.beatAt ((double) from), map.beatAt ((double) to));
            ++placed;
        }
        if (take->overflow)
            status ("Warning: the disk couldn't keep up while printing; parts of it may be missing.");
    }
    // An earlier print of one that was silent this time is replaced by that silence.
    for (auto& take : session.audio)
        if (placed > 0 && take->print && take->startSample < 0 && take->target != nullptr)
            edit->clearRange (*take->target, map.beatAt ((double) from), map.beatAt ((double) to));
    return placed;
}

void Engine::finishRecording()
{
    std::unique_ptr<RecordSession> session;
    {
        const ScopedLock sl (graphLock);
        recording = false;
        launchRecording = false;
        session = std::move (recordSession);
        if (graph != nullptr)
            for (auto& rt : graph->tracks)
                rt.take = nullptr, rt.midiTake = nullptr, rt.print = nullptr, rt.printedOver = false;
    }

    if (session == nullptr || edit == nullptr)
        return;

    const auto map = positionMap;   // what the takes' positions are counted in
    bool addedAny = false;
    bool overflowed = false;
    String generatedNote;

    // What was launched. An armed track you launched clips on keeps those, not its input; one you
    // launched nothing on keeps its take, as always.
    std::vector<Edit::LaunchSpan> spans;
    std::set<int> launchedOn, tookInput;
    if (session->launches != nullptr && session->launches->count > 0)
    {
        spans = launchSpans (*session->launches);
        for (auto& sp : spans)
            if (sp.sceneUid.isNotEmpty())
                launchedOn.insert (sp.trackId);
    }

    for (auto& take : session->audio)
    {
        take->close();
        if (take->print)
        {
            // (Nothing else of what this track played is written: it's all in the print.)
            spans.erase (std::remove_if (spans.begin(), spans.end(), [&] (const Edit::LaunchSpan& sp) { return sp.trackId == take->track->id; }), spans.end());
            continue;
        }
        if (launchedOn.count (take->track->id) > 0)
        {
            take->file.deleteFile();
            continue;
        }
        tookInput.insert (take->track->id);

        const int64 usable = take->numSamples - take->offset;
        if (take->startSample < 0 || usable <= 0)
        {
            take->file.deleteFile();
            continue;
        }

        if (! addedAny)
            edit->beginClipEdit();

        Clip c;
        c.id = edit->newId();
        c.kind = ClipKind::audio;
        c.name = take->file.getFileNameWithoutExtension();
        c.file = take->file;
        c.sourceOffset = take->offset;
        c.start = map.beatAt ((double) take->startSample);
        c.length = map.beatsBetween (take->startSample, take->startSample + usable);

        edit->clearRange (*take->track, c.start, c.end());
        take->track->clips.push_back (c);
        addedAny = true;
        overflowed |= take->overflow;
    }

    for (auto& take : session->midi)
    {
        if (launchedOn.count (take->track->id) > 0)
            continue;
        tookInput.insert (take->track->id);
        if (take->startSample < 0 || take->events.empty())
            continue;

        const int64 clipStart = take->startSample;
        const double length = map.beatsBetween (clipStart, take->endSample);
        if (length <= 0.0)
            continue;

        if (! addedAny)
            edit->beginClipEdit();

        Clip c;
        c.id = edit->newId();
        c.kind = ClipKind::midi;
        c.name = take->track->name;
        c.start = map.beatAt ((double) clipStart);
        c.length = length;

        auto toBeat = [&] (int64 s) { return jlimit (0.0, length, map.beatsBetween (clipStart, s - take->offset)); };

        std::vector<takes::Event> events;
        events.reserve (take->events.size());
        for (auto& e : take->events)
            events.push_back ({ toBeat (e.sample), { e.data[0], e.data[1], e.data[2] }, e.size });
        takes::fillMidiClip (c, events);

        edit->clearRange (*take->track, c.start, c.end());
        take->track->clips.push_back (c);
        addedAny = true;
        if (take->generatedBy.isNotEmpty())
            generatedNote = "Recorded the notes " + take->generatedBy + " played on \"" + take->track->name + "\". Bypass "
                            + take->generatedBy + " now, or it plays along with the new clip.";
    }

    const int printed = session->prints ? placePrints (*session, map, addedAny) : 0;
    addedAny = addedAny || printed > 0;

    // What was launched goes onto the arrangement, in the same undo step as any takes.
    bool launched = false;
    if (session->launches != nullptr && session->launches->count > 0)
    {
        // A track that recorded its input keeps its take. One that was recording (armed) and had
        // clips launched on it was silent until they played, as a take replaces what's under it:
        // its arrangement is cleared over the whole recording.
        std::set<int> wasRecording;
        for (auto& t : session->audio) if (! t->print) wasRecording.insert (t->track->id);
        for (auto& t : session->midi)  wasRecording.insert (t->track->id);
        spans.erase (std::remove_if (spans.begin(), spans.end(), [&] (const Edit::LaunchSpan& sp) { return tookInput.count (sp.trackId) > 0; }),
                     spans.end());
        for (int id : wasRecording)
            if (launchedOn.count (id) > 0)
                fillSilence (spans, id, session->launches->startPos, session->launches->expectedPos);
        const bool tookTakes = addedAny;
        if (! spans.empty())
        {
            if (! addedAny)
                edit->beginClipEdit();
            const auto changed = edit->writeLaunchRecording (spans, map);
            if (! changed.empty())
            {
                StringArray names;
                for (int id : changed)
                    if (auto t = edit->findTrack (id))
                        names.add ("\"" + t->name + "\"");
                String where = String (names.size()) + " tracks";
                if (names.size() <= 3)
                {
                    const auto last = names[names.size() - 1];
                    names.remove (names.size() - 1);
                    where = names.isEmpty() ? last : names.joinIntoString (", ") + " and " + last;
                }
                edit->labelNextStep ((tookTakes ? "Recorded takes, and launches onto the arrangement on " : "Recorded launches onto the arrangement on ") + where, false);
                status ("What you launched is on the arrangement now (" + where + "), and the tracks play their arrangement again.");
                addedAny = launched = true;
            }
            // So the result plays straight away. (Printing, the loops play on: once the song has stopped.)
            if (! session->prints)
                backToArrangement();
        }
        if (session->launches->overflow)
            status ("Warning: that was a lot of launching in one go; only the first part went onto the arrangement.");
    }

    if (generatedNote.isNotEmpty())
        status (generatedNote);
    if (overflowed)
        status ("Warning: the disk couldn't keep up while recording; parts of the take may be missing.");

    if (addedAny)
        edit->changed();
    if (printed > 0)
    {
        edit->labelNextStep ("Printed " + String (printed) + (printed == 1 ? " track" : " tracks") + " of the looper", false);
        status ("Printed " + String (printed) + (printed == 1 ? " track" : " tracks") + " onto the arrangement, as you heard "
                + (printed == 1 ? "it" : "them") + ", effects and levels included. Undo takes " + (printed == 1 ? "it" : "them") + " away.");
    }
    else if (session->prints && ! addedAny)
        status ("No loop was heard, so nothing was printed.");
    if (session->prints && (printed > 0 || launched))
        arrangeOnStop = true;
    if (launched || printed > 0)
        edit->commitUndoStep();   // one step for the whole recording, under its label

    if (onRecordingFinished)
        onRecordingFinished();
    session->noteFile.deleteFile();   // last: the takes are in the song, and it's been autosaved
    loopsNoted = {};   // (loops still being recorded are noted again)
    loopNoteFile = File();
}

void Engine::useFoundFiles (const std::map<String, File>& found)
{
    if (edit == nullptr || found.empty())
        return;
    edit->relinkAudioFiles (found);   // samplers read their samples again, even at the same path
    bool moved = false;
    for (auto& [path, file] : found)
    {
        pool.refresh (file);
        moved = moved || file.getFullPathName() != path;
    }
    if (moved)
        edit->changed();
    rebuild();
    edit->needsRebuild = false;
    edit->sendChangeMessage();
}

String Engine::missingInput (const Track& t) const
{
    if (t.input.channel < 0)
        return t.name + " has no input selected";
    return t.name + " is set to input " + String (t.input.channel + 1) + ", and your interface has "
           + (numDeviceInputs <= 0 ? String ("no inputs") : numDeviceInputs == 1 ? String ("only 1") : "only " + String (numDeviceInputs));
}

String Engine::cantWrite (const File& f)
{
    if (! f.getParentDirectory().isDirectory())
        return "The disk or folder this song is on is gone. Plug it back in, or keep the song somewhere else with File > Save As.";
    const auto space = f.getParentDirectory().getBytesFreeOnVolume();
    return space >= 0 && space < 2 * 1024 * 1024 && f.getParentDirectory().exists()
               ? String ("The disk is full.")
               : "Lathe can't write to " + f.getParentDirectory().getFullPathName() + ".";
}

bool Engine::isRecordingOn (int trackId) const
{
    if (recordSession != nullptr)
    {
        for (auto& t : recordSession->audio) if (! t->print && t->track->id == trackId) return true;
        for (auto& t : recordSession->midi)  if (t->track->id == trackId) return true;
    }
    for (auto& t : slotTakes)
        if (t->track != nullptr && t->track->id == trackId && t->state.load() == SlotTake::recording)
            return true;
    return false;
}

void Engine::finishAllRecording()
{
    bool looping = false;
    for (auto& ring : loopRings)
        looping = looping || (! ring->retired && ring->ring->busy);
    if (isPlaying() && (isRecording() || ! slotTakes.empty() || looping))
        stop();
    else if (isRecording() || isCountingIn())
        stop();

    // Recordings into slots end with the audio thread's next block.
    if (auto* d = deviceManager.getCurrentAudioDevice(); d != nullptr && d->isPlaying())
    {
        const auto running = [this]
        {
            for (auto& t : slotTakes)
                if (const int s = t->state.load(); s != SlotTake::done && s != SlotTake::cancelled)
                    return true;
            return false;
        };
        for (int i = 0; i < 100 && running(); ++i)
            Thread::sleep (5);
    }
    finishSlotRecordings();
    finishLoops();
}

/** While takes run: notices a disk that stopped taking them, and keeps the note of them that
    brings them back after a crash. */
void Engine::watchTakes()
{
    if (edit == nullptr)
        return;

    for (auto& t : slotTakes)
        if (t->audio && t->rec.disk->failed && ! t->rec.overflow && t->state.load() == SlotTake::recording)
        {
            t->rec.overflow = true;   // said once
            const auto why = cantWrite (t->rec.file);
            const bool kept = t->rec.disk->written > t->offset;
            stop();
            takeWaitsOnDisk = false;
            if (onRecordingProblem)
                onRecordingProblem (why, kept);
            return;
        }

    if (recordSession == nullptr || ! recording)
    {
        noteTakes();   // (loops)
        return;
    }

    for (auto& t : recordSession->audio)
        if (t->disk->failed)
        {
            const auto why = cantWrite (t->file);
            const auto file = t->file;
            const bool noted = recordSession->noteFile != File();
            stop();
            takeWaitsOnDisk = noted && edit->isAway();
            if (onRecordingProblem)
                onRecordingProblem (why, file.existsAsFile());   // (one with nothing in it is gone)
            return;
        }

    noteTakes();
}

void Engine::noteTakes()
{
    takes::Note note;
    String which;
    noteLoops (note, which);
    auto* session = recording ? recordSession.get() : nullptr;
    const auto now = Time::getMillisecondCounter();
    // An audio take is in its file; the note only says where it goes. A MIDI take is nowhere else.
    if (which == loopsNoted
        && (session == nullptr || (session->noteFile != File() && (session->midi.empty() || now - session->notedAt < 5000))))
        return;

    if (session != nullptr)
    {
        for (auto& t : session->audio)
            if (const auto start = t->startSample.load(); start >= 0)
            {
                const auto* to = t->print ? t->target.get() : t->track.get();
                note.audio.push_back ({ to != nullptr ? to->uid : String(), to != nullptr ? to->name : t->targetName, t->file, positionMap.beatAt ((double) start), t->offset });
            }
        for (auto& t : session->midi)
        {
            const auto start = t->startSample.load();
            if (start < 0)
                continue;
            takes::Note::Midi m { t->track->uid, t->track->name, positionMap.beatAt ((double) start), 0.0, {} };
            m.length = positionMap.beatsBetween (start, positionSamples.load());
            const auto n = t->published.load (std::memory_order_acquire);
            for (size_t i = 0; i < n; ++i)
            {
                const auto& e = t->events.data()[i];
                m.events.push_back ({ positionMap.beatsBetween (start, e.sample - t->offset), { e.data[0], e.data[1], e.data[2] }, e.size });
            }
            note.midi.push_back (std::move (m));
        }
    }
    if (note.isEmpty())
    {
        if (loopNoteFile != File() && (session == nullptr || session->noteFile == File()))
            loopNoteFile.deleteFile();   // the loops are in the song, and it's been autosaved
        loopNoteFile = File();
        loopsNoted = {};
        return;   // nothing has started yet
    }

    const auto file = edit->takesFile();
    const auto old = session != nullptr && session->noteFile != File() ? session->noteFile : loopNoteFile;
    const bool first = old == File();
    if (! first && old != file)
        old.deleteFile();   // saved under another name meanwhile
    if (session != nullptr)
    {
        session->notedAt = now;
        session->noteFile = file;
    }
    loopNoteFile = which.isNotEmpty() ? file : File();
    loopsNoted = which;
    file.replaceWithText (JSON::toString (note.toVar(), true));
    if (first && onTakesNoted)
        onTakesNoted();
}

std::vector<Edit::LaunchSpan> Engine::launchSpans (const LaunchLog& log) const
{
    std::vector<Edit::LaunchSpan> spans;
    if (edit == nullptr)
        return spans;
    std::map<int64, String> uids;
    for (auto& sc : edit->scenes)
        uids[sc.uid.hashCode64()] = sc.uid;

    std::map<int, Edit::LaunchSpan> open;
    std::map<int, bool> openArmed;
    auto close = [&] (int trackId, int64 at)
    {
        if (auto it = open.find (trackId); it != open.end())
        {
            it->second.to = at;
            // Once anything was armed, only what armed tracks did while armed is written.
            if (it->second.to > it->second.from && (! log.anyArmed || openArmed[trackId]))
                spans.push_back (it->second);
            open.erase (it);
        }
    };
    auto closeAll = [&] (int64 at)
    {
        std::vector<int> ids;
        for (auto& [id, span] : open)
            ids.push_back (id);
        for (int id : ids)
            close (id, at);
    };
    for (size_t i = 0; i < log.count; ++i)
    {
        const auto& e = log.entries[i];
        if (e.trackId < 0)
        {
            closeAll (e.at);
            continue;
        }
        close (e.trackId, e.at);
        if (! e.playing && ! e.overriding)
            continue;   // back on its arrangement
        Edit::LaunchSpan span;
        span.trackId = e.trackId;
        span.from = e.at;
        span.overriding = e.overriding;
        if (e.playing)
        {
            if (auto it = uids.find (e.scene); it != uids.end())
                span.sceneUid = it->second;
            span.launchedAt = e.launchedAt;
            span.launchedBeat = e.launchedBeat;
        }
        open[e.trackId] = span;
        openArmed[e.trackId] = e.armed;
    }
    closeAll (log.expectedPos);
    return spans;
}

//==============================================================================
// Audio callback
//==============================================================================
void Engine::audioDeviceIOCallbackWithContext (const float* const* in, int numIn,
                                               float* const* out, int numOut,
                                               int n, const AudioIODeviceCallbackContext&)
{
    ScopedNoDenormals noDenormals;
    const double callbackStartMs = Time::getMillisecondCounterHiRes();

    for (int i = 0; i < numOut; ++i)
        if (out[i] != nullptr)
            FloatVectorOperations::clear (out[i], n);

    const ScopedTryLock sl (graphLock);
    if (! sl.isLocked() || graph == nullptr)
        return;

    auto& g = *graph;
    if (! exactlyEqual (g.sampleRate, deviceRate.load()) || g.maxBlock <= 0)
        return;

    // Measuring: time the whole block (what the CPU meter shows), after the warm-up.
    struct BlockTimer
    {
        Engine& e;
        int64 start = 0;
        bool on = false;
        explicit BlockTimer (Engine& en) : e (en)
        {
            if (e.measuring.load (std::memory_order_acquire))
            {
                if (e.measureSkip.load (std::memory_order_relaxed) > 0)
                    e.measureSkip.fetch_sub (1, std::memory_order_relaxed);
                else
                {
                    on = true;
                    e.measureWriting.store (true, std::memory_order_relaxed);
                    start = Time::getHighResolutionTicks();
                }
            }
            e.measureThisBlock = on;
        }
        ~BlockTimer()
        {
            e.measureThisBlock = false;
            if (! on)
                return;
            const int i = e.measureCount.load (std::memory_order_relaxed);
            if (i < (int) e.measureBlocks.size())
            {
                e.measureBlocks[(size_t) i] = (float) ((double) (Time::getHighResolutionTicks() - start)
                                                       * 1.0e6 / (double) Time::getHighResolutionTicksPerSecond());
                e.measureCount.store (i + 1, std::memory_order_release);
            }
            e.measureTrackBlocks.fetch_add (1, std::memory_order_relaxed);
            e.measureWriting.store (false, std::memory_order_release);
        }
    } blockTimer (*this);

    const float* inDev[kMaxChannels] {};
    float* outDev[kMaxChannels] {};

    for (int d = 0; d < numDeviceInputs; ++d)
        inDev[d] = (inputMap[d] >= 0 && inputMap[d] < numIn) ? in[inputMap[d]] : nullptr;
    for (int d = 0; d < numDeviceOutputs; ++d)
        outDev[d] = (outputMap[d] >= 0 && outputMap[d] < numOut) ? out[outputMap[d]] : nullptr;

    for (size_t i = 0; i < collectors.size() && i < liveMidi.size(); ++i)
    {
        liveMidi[i].clear();
        collectors[i]->removeNextBlockOfMessages (liveMidi[i], n);
    }

    // Session commands (launches, stops), for advanceSession.
    takeSessionCommands();
    timeLoopCommands (rawClock, callbackStartMs);

    // Notes to hear (the piano roll), for this block.
    previewCount = 0;
    if (const int ready = previewFifo.getNumReady(); ready > 0)
    {
        const auto scope = previewFifo.read (jmin (ready, (int) previewBlock.size()));
        scope.forEach ([this] (int index) { previewBlock[(size_t) previewCount++] = previewQueue[(size_t) index]; });
    }

    bool notesOff = notesOffRequest.exchange (false);
    int64 pos = positionSamples.load();
    if (const auto s = seekRequest.exchange (-1); s >= 0)
    {
        pos = s;
        notesOff = true;
    }

    bool rolling = playing.load();
    bool rec = recording.load();
    if (! rolling && countInLeft.load() <= 0 && loopsNeedSong (g))
    {
        // A ring was tapped (or heard you play) with the song stopped: it starts here, with the loop.
        playing = rolling = true;
        loopStartsSong = true;
    }

    playHead.playing = rolling;
    playHead.recording = rec;

    int done = 0;

    // Count-in: click (with the song stopped) until the downbeat, then roll and record.
    if (int64 left = countInLeft.load(); left > 0 && ! rolling)
    {
        while (done < n && left > 0)
        {
            const int len = (int) jmin ((int64) (n - done), (int64) g.maxBlock, left);
            countInClickPos = countInTotal - left;
            playHead.position = pos;
            renderChunk (g, pos, len, done, false, inDev, numDeviceInputs, outDev, numDeviceOutputs, true, notesOff);
            countInClickPos = -1;
            notesOff = false;
            done += len;
            const int64 before = left;
            left -= len;
            // Hand the new count back, unless Stop cancelled it meanwhile.
            int64 expected = before;
            if (! countInLeft.compare_exchange_strong (expected, left))
            {
                left = 0;
                done = n;
                break;
            }
            if (left == 0)
            {
                recording = true;
                playing = true;
                rolling = rec = true;
                playHead.playing = playHead.recording = true;
            }
        }
    }

    // Auto-stop (setAutoStop): never while recording.
    int64 stopAt = rec ? (int64) -1 : stopAtSamples.load();
    auto stopHere = [&]
    {
        playing = false;
        rolling = false;
        playHead.playing = false;
        notesOff = true;
        stopAt = -1;
        stopAtSamples = -1;
        loopPassesLeft = 0;
        autoStopped = true;
    };

    while (done < n)
    {
        if (rolling && stopAt >= 0 && pos >= stopAt)
            stopHere();

        int len = jmin (n - done, g.maxBlock);
        if (rolling && g.loop && ! rec && pos < g.loopEnd)
            len = (int) jmin ((int64) len, g.loopEnd - pos);
        if (rolling && stopAt >= 0)
            len = (int) jmin ((int64) len, stopAt - pos);

        playHead.position = pos;
        renderChunk (g, pos, len, done, rolling, inDev, numDeviceInputs, outDev, numDeviceOutputs, true, notesOff);
        notesOff = false;
        done += len;
        if (loopStopsSong)
        {
            loopStopsSong = false;
            if (rolling && ! rec)
            {
                stopHere();
                continue;
            }
        }

        if (rolling)
        {
            pos += len;
            if (g.loop && ! rec && pos == g.loopEnd)
            {
                int passes = loopPassesLeft.load();
                if (passes == 1)
                    stopHere();   // the last pass: stop at the loop end
                else
                {
                    if (passes > 1)
                        loopPassesLeft.compare_exchange_strong (passes, passes - 1);
                    pos = g.loopStart;
                    notesOff = true;
                }
            }
        }
    }

    // A loop jump or auto-stop right at the end of this block: its notes off goes out at the
    // start of the next one (the first sample after the jump), not lost with this block.
    if (notesOff)
        notesOffRequest = true;

    positionSamples = pos;
    rawClock += n;

    // The playhead's clock (getDisplayPlayheadBeats).
    {
        const double blockMs = n * 1000.0 / g.sampleRate;
        const bool looping = rolling && g.loop && ! rec;
        clockSeq.fetch_add (1, std::memory_order_acq_rel);
        clockPos.store (pos, std::memory_order_relaxed);
        clockDueMs.store (callbackStartMs + blockMs, std::memory_order_relaxed);
        clockBlockMs.store (blockMs, std::memory_order_relaxed);
        clockLoopStart.store (looping ? g.loopStart : -1, std::memory_order_relaxed);
        clockLoopEnd.store (looping ? g.loopEnd : -1, std::memory_order_relaxed);
        clockRolling.store (rolling, std::memory_order_relaxed);
        clockSeq.fetch_add (1, std::memory_order_release);
    }

    // The Compare window playing: it replaces what goes out of the master's outputs.
    if (auto* outside = outsideLive.load (std::memory_order_acquire); outside != nullptr && outside->isPlaying() && ! playing.load())
    {
        for (int d = 0; d < numDeviceOutputs; ++d)
            if (outDev[d] != nullptr)
                FloatVectorOperations::clear (outDev[d], n);
        for (int at = 0; at < n; at += kPreviewBlock)
        {
            const int len = jmin (kPreviewBlock, n - at);
            outside->render (outsideScratch, len);
            addToOutput (outsideScratch, len, at, g.master.outChannel, true, outDev, numDeviceOutputs);
        }
    }
}

void Engine::setOutsidePlayer (std::shared_ptr<OutsidePlayer> p)
{
    std::shared_ptr<OutsidePlayer> old;
    {
        const ScopedLock sl (graphLock);   // the audio callback holds it while it runs
        old = std::move (outsideOwner);
        outsideOwner = std::move (p);
        outsideLive.store (outsideOwner.get(), std::memory_order_release);
    }
    // `old` goes here, outside the lock.
}

namespace
{
/** What one block's parallel tasks need (lives on the rendering thread's stack). */
struct BlockJob
{
    Engine* engine;
    RenderGraph* g;
    const std::vector<size_t>* tasks;
    int64 pos;
    int len, offset, numIn;
    bool rolling, realtime, notesOff;
    const float* const* inDev;
};

inline double ticksToUs (int64 ticks) noexcept
{
    static const double scale = 1.0e6 / (double) Time::getHighResolutionTicksPerSecond();
    return (double) ticks * scale;
}

/** Heaviest first, so the long tasks start early and the short ones fill the gaps. */
void sortByCost (std::vector<size_t>& tasks, const std::vector<RenderTrack>& tracks) noexcept
{
    for (size_t i = 1; i < tasks.size(); ++i)   // insertion sort: no allocation, few items
        for (size_t j = i; j > 0 && tracks[tasks[j]].costUs > tracks[tasks[j - 1]].costUs; --j)
            std::swap (tasks[j], tasks[j - 1]);
}

inline void noteCost (RenderTrack& rt, int64 start, bool measure) noexcept
{
    const auto us = (float) ticksToUs (Time::getHighResolutionTicks() - start);
    rt.costUs = rt.costUs <= 0.0f ? us : 0.9f * rt.costUs + 0.1f * us;
    if (measure)   // one thread renders a track in a given block, so a plain add is enough
    {
        auto& m = rt.track->measuredUs;
        m.store (m.load (std::memory_order_relaxed) + us, std::memory_order_relaxed);
    }
}
}

void Engine::renderTrackTimed (RenderGraph& g, RenderTrack& rt, int64 pos, int len, int offset, bool rolling,
                               const float* const* inDev, int numIn, bool realtime, bool notesOff)
{
    const auto start = Time::getHighResolutionTicks();
    renderTrack (g, rt, pos, len, offset, rolling, inDev, numIn, realtime, notesOff);
    noteCost (rt, start, realtime && measureThisBlock.load (std::memory_order_relaxed));
}

void Engine::renderBusTimed (RenderGraph& g, RenderTrack& rt, int64 pos, int len)
{
    const auto start = Time::getHighResolutionTicks();
    renderBus (g, rt, pos, len);
    noteCost (rt, start, measureThisBlock.load (std::memory_order_relaxed));
}

bool Engine::worthSharing (const std::vector<RenderTrack>& tracks) const noexcept
{
    if (renderPool == nullptr || renderPool->getNumWorkers() == 0 || tracks.size() < 2)
        return false;
    // Waking the workers costs a few tens of microseconds: only worth it for real work.
    double total = 0.0;
    for (auto& rt : tracks)
        total += rt.costUs;
    return total >= parallelMinimumUs.load (std::memory_order_relaxed);
}

void Engine::renderTracks (RenderGraph& g, int64 pos, int len, int offset, bool rolling,
                           const float* const* inDev, int numIn, bool realtime, bool notesOff)
{
    if (! worthSharing (g.tracks))
    {
        for (auto i : g.order)   // sources before the tracks that take them as their input
            renderTrackTimed (g, g.tracks[i], pos, len, offset, rolling, inDev, numIn, realtime, notesOff);
        return;
    }

    BlockJob job { this, &g, nullptr, pos, len, offset, numIn, rolling, realtime, notesOff, inDev };
    for (auto& level : g.levels)   // a level only starts once the one it listens to is done
    {
        if (level.size() == 1)
        {
            renderTrackTimed (g, g.tracks[level[0]], pos, len, offset, rolling, inDev, numIn, realtime, notesOff);
            continue;
        }
        sortByCost (level, g.tracks);
        job.tasks = &level;
        renderPool->run ((int) level.size(), [] (void* context, int i)
        {
            auto& j = *static_cast<BlockJob*> (context);
            j.engine->renderTrackTimed (*j.g, j.g->tracks[(*j.tasks)[(size_t) i]], j.pos, j.len, j.offset, j.rolling,
                                        j.inDev, j.numIn, j.realtime, j.notesOff);
        }, &job);
    }
}

void Engine::renderBuses (RenderGraph& g, int64 pos, int len)
{
    if (! worthSharing (g.buses))
    {
        for (auto& rt : g.buses)
            renderBusTimed (g, rt, pos, len);
        return;
    }

    BlockJob job { this, &g, &g.busTasks, pos, len, 0, 0, false, false, false, nullptr };
    sortByCost (g.busTasks, g.buses);
    renderPool->run ((int) g.busTasks.size(), [] (void* context, int i)
    {
        auto& j = *static_cast<BlockJob*> (context);
        j.engine->renderBusTimed (*j.g, j.g->buses[(*j.tasks)[(size_t) i]], j.pos, j.len);
    }, &job);
}

//==============================================================================
void Engine::previewNote (int trackId, int note, float velocity)
{
    PreviewEvent e;
    e.trackId = trackId;
    e.note = (uint8) jlimit (0, 127, note);
    e.velocity = velocity <= 0.0f ? (uint8) 0 : (uint8) jlimit (1, 127, roundToInt (velocity * 127.0f));
    const auto scope = previewFifo.write (1);
    scope.forEach ([this, &e] (int index) { previewQueue[(size_t) index] = e; });
}

//==============================================================================
void Engine::beginMeasurement (int skipBlocks)
{
    measuring = false;
    while (measureWriting.load (std::memory_order_acquire))   // a block still being written down
        Thread::yield();
    if (edit != nullptr)
    {
        for (auto* list : { &edit->tracks, &edit->buses })
            for (auto& t : *list)
                t->measuredUs = 0.0;
    }
    const int block = jmax (16, deviceBlock.load());
    const double rate = jmax (8000.0, deviceRate.load());
    measureBlocks.assign ((size_t) (rate * 120.0 / block) + 16, 0.0f);   // room for two minutes
    measureCount = 0;
    measureTrackBlocks = 0;
    measureSkip = jmax (0, skipBlocks);
    measuring.store (true, std::memory_order_release);
}

Engine::Measured Engine::endMeasurement()
{
    measuring = false;
    Measured m;
    const int count = measureCount.load (std::memory_order_acquire);
    m.blockUs.assign (measureBlocks.begin(), measureBlocks.begin() + jmin (count, (int) measureBlocks.size()));
    m.blockSize = deviceBlock.load();
    m.sampleRate = deviceRate.load();
    m.threads = getActiveProcessingThreads();
    m.trackBlocks = measureTrackBlocks.load();
    return m;
}

//==============================================================================
int Engine::getActiveProcessingThreads() const noexcept
{
    return 1 + poolWorkers;
}

void Engine::updatePool()
{
    const int wanted = requestedThreads.load() == 0 ? autoProcessingThreads() : requestedThreads.load();
    const int workers = jmax (0, wanted - 1);
    const double sr = deviceRate.load();
    const int bs = deviceBlock.load();
    if (workers == poolWorkers && poolRate == sr && poolBlock == bs && ! poolWorkgroupChanged)
        return;

    std::unique_ptr<RenderPool> fresh = workers > 0 ? std::make_unique<RenderPool> (workers, poolWorkgroup, sr, bs) : nullptr;
    {
        const ScopedLock sl (graphLock);
        if (exporting)
        {
            poolDirty = true;   // the export thread is using the pool: swap after it's done
            return;             // (fresh is discarded outside the lock)
        }
        std::swap (renderPool, fresh);
        poolWorkers = workers;
        poolRate = sr;
        poolBlock = bs;
        poolWorkgroupChanged = false;
    }
    // the old pool's threads stop here, outside the lock
}

void Engine::renderChunk (RenderGraph& g, int64 pos, int len, int offset, bool rolling,
                          const float* const* inDev, int numIn, float* const* outDev, int numOut,
                          bool realtime, bool notesOff)
{
    bool anySoloTrack = false, anySoloBus = false;
    for (auto& rt : g.tracks) anySoloTrack = anySoloTrack || rt.track->solo.load() || (rt.group != nullptr && rt.group->solo.load());
    for (auto& rt : g.buses)  anySoloBus = anySoloBus || rt.track->solo.load();

    for (auto& rt : g.buses)
        for (int ch = 0; ch < rt.numChannels; ++ch)
            rt.buffer.clear (ch, 0, len);
    for (int ch = 0; ch < g.master.numChannels; ++ch)
        g.master.buffer.clear (ch, 0, len);
    if (realtime)
        for (auto& c : g.cues)
        {
            c.trackSum.clear (0, len);
            c.sum.clear (0, len);
        }

    // The session plays live only (exports and Bounce render the arrangement).
    if (realtime)
    {
        loopNow.raw = rawClock + offset;
        advanceSession (g, pos, len, rolling);
    }
    else
        for (auto& rt : g.tracks)
            rt.numSegs = 0, rt.tailCount = 0, rt.leadCount = 0, rt.recTake = nullptr;

    renderTracks (g, pos, len, offset, rolling, inDev, numIn, realtime, notesOff);
    for (auto i : g.order)
        mixTrack (g, g.tracks[i], pos, len, offset, outDev, numOut, realtime, anySoloTrack);

    if (realtime)
        for (auto& c : g.cues)
        {
            c.trackDelay.process (c.trackSum, len);
            for (int ch = 0; ch < 2; ++ch)
                c.sum.addFrom (ch, 0, c.trackSum, ch, 0, len);
        }

    if (realtime && rolling)
    {
        if (foldJob != nullptr)
            foldJob->advance (len);
        if (recordSession != nullptr && recordSession->prints && recording.load())
        {
            if (recordSession->from.load (std::memory_order_relaxed) < 0)
                recordSession->from = pos;
            recordSession->to = pos + len;
        }
    }

    renderBuses (g, pos, len);
    for (auto& rt : g.buses)
        mixBus (g, rt, pos, len, offset, outDev, numOut, anySoloBus, realtime);

    // master
    auto& m = g.master;
    m.midi.clear();
    for (size_t i = 0; i < m.plugins.size(); ++i)
    {
        if (i == m.eqAfter)
            m.track->rtEq.process (m.track->eq, m.buffer, len, g.sampleRate);
        runPlugin (g, m, i, m.buffer, len, pos - g.trackLatency - g.busLatency);
    }
    if (m.eqAfter >= m.plugins.size())
        m.track->rtEq.process (m.track->eq, m.buffer, len, g.sampleRate);
    applyFader (g, m, len, ! muteFromLane (g, *m.track) && m.track->mute.load(),
                (double) (pos - g.trackLatency - g.busLatency - g.masterLatency));
    addToOutput (m.buffer, len, offset, m.outChannel, true, outDev, numOut);

    if (! realtime)
        return;

    const bool countingIn = countInClickPos >= 0;
    const bool click = countingIn || (rolling && metronomeOn.load());
    if (click)
    {
        renderMetronome (g, countingIn ? countInClickPos : pos, len);
        if (edit == nullptr || edit->clickInMain.load())
        {
            const auto* c = g.click.getReadPointer (0);
            for (int ch = m.outChannel; ch < m.outChannel + 2; ++ch)
                if (ch >= 0 && ch < numOut && outDev[ch] != nullptr)
                    FloatVectorOperations::add (outDev[ch] + offset, c, len);
        }
    }

    // cue mixes
    for (auto& rc : g.cues)
    {
        auto& cue = *rc.cue;
        if (click)
        {
            const float clickGain = dbToGain (cue.clickDb.load());
            if (clickGain > 0.0f)
                for (int ch = 0; ch < 2; ++ch)
                    rc.sum.addFrom (ch, 0, g.click, 0, 0, len, clickGain);
        }

        const float target = cue.mute.load() ? 0.0f : dbToGain (cue.volumeDb.load());
        if (! cue.rtGainValid)
        {
            cue.rtGain = target;
            cue.rtGainValid = true;
        }
        rc.sum.applyGainRamp (0, len, cue.rtGain, target);
        cue.rtGain = target;

        const float peakL = rc.sum.getMagnitude (0, 0, len);
        const float peakR = rc.sum.getMagnitude (1, 0, len);
        if (peakL > cue.meterL.load()) cue.meterL = peakL;
        if (peakR > cue.meterR.load()) cue.meterR = peakR;

        addToOutput (rc.sum, len, offset, cue.channel.load(), true, outDev, numOut);
    }
}

namespace
{
void panGains (float gain, float pan, float& l, float& r) noexcept
{
    const float theta = (jlimit (-1.0f, 1.0f, pan) + 1.0f) * MathConstants<float>::pi * 0.25f;
    l = gain * jmin (1.0f, MathConstants<float>::sqrt2 * std::cos (theta));
    r = gain * jmin (1.0f, MathConstants<float>::sqrt2 * std::sin (theta));
}

/** Adds a channel to a cue mix at the channel's own cue level and pan. */
void mixIntoCue (AudioBuffer<float>& dest, const AudioBuffer<float>& src, int len, CueLevel& l) noexcept
{
    float targetL, targetR;
    panGains (l.mute.load() ? 0.0f : dbToGain (l.levelDb.load()), l.pan.load(), targetL, targetR);
    if (! l.rtGainValid)
    {
        l.rtGainL = targetL;
        l.rtGainR = targetR;
        l.rtGainValid = true;
    }

    if (l.rtGainL > 0.0f || targetL > 0.0f)
        dest.addFromWithRamp (0, 0, src.getReadPointer (0), len, l.rtGainL, targetL);
    if (l.rtGainR > 0.0f || targetR > 0.0f)
        dest.addFromWithRamp (1, 0, src.getReadPointer (1), len, l.rtGainR, targetR);
    l.rtGainL = targetL;
    l.rtGainR = targetR;
}
} // namespace

namespace
{
    /** out[n] runs from a to b over the block (reaching b at its last sample). */
    void rampInto (float* out, int len, float a, float b) noexcept
    {
        if (exactlyEqual (a, b))
        {
            FloatVectorOperations::fill (out, a, len);
            return;
        }
        const float step = (b - a) / (float) len;
        for (int n = 0; n < len; ++n)
            out[n] = a + step * (float) (n + 1);
    }

    /** Curve values (fader scale) to gains, in place. */
    void curveToGain (float* v, int len) noexcept
    {
        for (int n = 0; n < len; ++n)
            v[n] = dbToGain (faderPosToDb (v[n]));
    }
}

void Engine::applyFader (RenderGraph& g, RenderTrack& rt, int len, bool silenced, double at)
{
    auto& t = *rt.track;
    const auto* lanes = lanesFor (g, t);
    const AutoCurve* volLane  = lanes != nullptr && ! t.volumeOverridden.load() ? lanes->volume : nullptr;
    const AutoCurve* panLane  = lanes != nullptr && ! t.panOverridden.load()    ? lanes->pan : nullptr;
    const AutoCurve* muteLane = lanes != nullptr && ! t.muteOverridden.load()   ? lanes->mute : nullptr;

    const float manualGain = dbToGain (t.volumeDb.load());
    const float manualPan = jlimit (-1.0f, 1.0f, t.pan.load());
    const float silence = silenced ? 0.0f : 1.0f;

    auto meter = [&]
    {
        const float peakL = rt.buffer.getMagnitude (0, 0, len);
        const float peakR = rt.buffer.getMagnitude (1, 0, len);
        if (peakL > t.meterL.load()) t.meterL = peakL;
        if (peakR > t.meterR.load()) t.meterR = peakR;
    };

    if (volLane == nullptr && panLane == nullptr && muteLane == nullptr)
    {
        // No automation playing: the fader as it always was, ramped over the block.
        float targetL, targetR;
        panGains (manualGain * silence, manualPan, targetL, targetR);

        if (! t.rtGainValid)
        {
            t.rtGainL = targetL;
            t.rtGainR = targetR;
            t.rtGainValid = true;
        }

        rt.buffer.applyGainRamp (0, 0, len, t.rtGainL, targetL);
        rt.buffer.applyGainRamp (1, 0, len, t.rtGainR, targetR);
        t.rtGainL = targetL;
        t.rtGainR = targetR;
        t.rtManualGain = manualGain;
        t.rtManualPan = manualPan;
        t.rtSilence = silence;
        t.rtAutoActive = false;
        meter();
        return;
    }

    // Automation: every sample's gain worked out from the lanes (a function of the timeline
    // position only), and the manual parts ramped block to block as above.
    if (! t.rtGainValid)
    {
        t.rtManualGain = manualGain;
        t.rtManualPan = manualPan;
        t.rtSilence = silence;
    }
    float* gain = g.autoGain.data();
    float* pan = g.autoPan.data();
    float* l = g.autoL.data();
    float* r = g.autoR.data();

    if (volLane != nullptr)
    {
        volLane->fill (at, len, gain);
        t.playedVolumeDb = faderPosToDb (gain[len - 1]);
        curveToGain (gain, len);
    }
    else
        rampInto (gain, len, t.rtManualGain, manualGain);

    if (muteLane != nullptr)
    {
        float* m = g.autoMute.data();
        muteLane->fill (at, len, m);
        t.playedMute = m[len - 1] >= 0.5f;
        for (int n = 0; n < len; ++n)
            gain[n] *= 1.0f - m[n];
    }

    if (t.rtSilence < 1.0f || silence < 1.0f)
    {
        const float step = (silence - t.rtSilence) / (float) len;
        for (int n = 0; n < len; ++n)
            gain[n] *= t.rtSilence + step * (float) (n + 1);
    }

    if (panLane != nullptr || ! exactlyEqual (t.rtManualPan, manualPan))
    {
        if (panLane != nullptr)
        {
            panLane->fill (at, len, pan);
            t.playedPan = pan[len - 1];
        }
        else
            rampInto (pan, len, t.rtManualPan, manualPan);
        for (int n = 0; n < len; ++n)
            panGains (gain[n], pan[n], l[n], r[n]);
    }
    else
    {
        float lf, rf;
        panGains (1.0f, manualPan, lf, rf);
        FloatVectorOperations::multiply (l, gain, lf, len);
        FloatVectorOperations::multiply (r, gain, rf, len);
    }

    // Coming from the plain fader (a lane re-enabled, or its first points): no jump.
    if (t.rtGainValid && ! t.rtAutoActive)
    {
        const int fade = jmax (1, jmin (len, (int) (kAutomationDeclickSeconds * g.sampleRate)));
        for (int n = 0; n < fade; ++n)
        {
            const float w = (float) (n + 1) / (float) fade;
            l[n] = t.rtGainL + (l[n] - t.rtGainL) * w;
            r[n] = t.rtGainR + (r[n] - t.rtGainR) * w;
        }
    }

    FloatVectorOperations::multiply (rt.buffer.getWritePointer (0), l, len);
    FloatVectorOperations::multiply (rt.buffer.getWritePointer (1), r, len);
    t.rtGainL = l[len - 1];
    t.rtGainR = r[len - 1];
    t.rtGainValid = true;
    t.rtAutoActive = true;
    t.rtManualGain = manualGain;
    t.rtManualPan = manualPan;
    t.rtSilence = silence;
    meter();
}

void Engine::mixSends (RenderGraph& g, RenderTrack& rt, int len, bool pre, double at)
{
    const auto* lanes = lanesFor (g, *rt.track);
    auto& buf = rt.buffer;
    for (auto& s : rt.sends)
    {
        if (s.send->preFader.load() != pre)
            continue;
        auto& dest = g.buses[(size_t) s.busIndex].buffer;
        const auto* lane = lanes != nullptr && ! s.send->overridden.load() ? lanes->sendCurve (s.send.get()) : nullptr;
        if (lane != nullptr)
        {
            float* gain = g.autoSend.data();
            lane->fill (at, len, gain);
            s.send->playedDb = faderPosToDb (gain[len - 1]);
            curveToGain (gain, len);
            for (int ch = 0; ch < 2; ++ch)
                FloatVectorOperations::addWithMultiply (dest.getWritePointer (ch), buf.getReadPointer (ch), gain, len);
            continue;
        }
        const float gain = dbToGain (s.send->levelDb.load());
        if (gain > 0.0f)
            for (int ch = 0; ch < 2; ++ch)
                dest.addFrom (ch, 0, buf, ch, 0, len, gain);
    }
}

void Engine::addToOutput (const AudioBuffer<float>& buf, int len, int offset, int channel, bool stereo,
                          float* const* outDev, int numOut)
{
    if (outDev == nullptr || channel < 0)
        return;

    if (stereo)
    {
        for (int ch = 0; ch < 2; ++ch)
            if (channel + ch < numOut && outDev[channel + ch] != nullptr)
                FloatVectorOperations::add (outDev[channel + ch] + offset, buf.getReadPointer (ch), len);
    }
    else if (channel < numOut && outDev[channel] != nullptr)
    {
        FloatVectorOperations::addWithMultiply (outDev[channel] + offset, buf.getReadPointer (0), 0.7071f, len);
        FloatVectorOperations::addWithMultiply (outDev[channel] + offset, buf.getReadPointer (1), 0.7071f, len);
    }
}

// A track's block is two halves. renderTrack makes its sound (clips, input, plug-ins, EQ) and
// writes only to the track itself, plus its own tap and record take, so tracks can render on
// different threads at once. mixTrack then adds it into the shared places (cue mixes, sends,
// buses, master, hardware) and has to run in g.order, one track at a time: always summing in
// the same order keeps the output identical to the bit, however the rendering was shared out.
void Engine::runPlugin (RenderGraph& g, RenderTrack& rt, size_t index, AudioBuffer<float>& buf, int len, int64 inputAt)
{
    auto& p = rt.plugins[index];
    // Its parameter lanes (they sit together, in chain order), read where its input left the
    // timeline: after the plug-ins before it, and their latency.
    const AutomationSet::Lanes::Param* first = nullptr;
    int count = 0;
    if (const auto* lanes = lanesFor (g, *rt.track))
    {
        for (auto& pl : lanes->params)
        {
            if (pl.slot == p.slot.get())
            {
                if (first == nullptr)
                    first = &pl;
                ++count;
            }
            else if (first != nullptr)
            {
                break;
            }
        }
    }

    const bool bypassed = p.slot->bypassed.load();
    auto process = [&] (AudioBuffer<float>& view, MidiBuffer& midi)
    {
        if (! bypassed)
            p.processor->processBlock (view, midi);
    };

    if (count == 0)
    {
        AudioBuffer<float> view (buf.getArrayOfWritePointers(), p.numChannels, len);
        process (view, rt.midi);
        return;
    }

    constexpr int64 grid = kParameterGrid;
    const int64 at = inputAt - p.latencyBefore;
    auto cellOf = [] (int64 x) { const int64 r = x % grid; return x - (r < 0 ? r + grid : r); };
    auto set = [] (const AutomationSet::Lanes::Param& pl, float v) noexcept
    {
        pl.last = v;
        pl.param->setValue (v);
        if (pl.deviceRaw != nullptr && pl.ranged != nullptr)
            pl.deviceRaw->store (pl.ranged->convertFrom0to1 (v));
    };

    // A plug-in run separately: each change goes in the block's table with its position, and
    // LatheHost splits the plug-in's pass there (one trip to it per block, as always).
    if (first->remote != nullptr)
    {
        for (int k = 0; k < count; ++k)
        {
            const auto& pl = first[k];
            if (pl.overridden->load (std::memory_order_relaxed))
                continue;
            for (int64 cell = cellOf (at); cell < at + len; cell += grid)
            {
                const float v = pl.curve->valueAt ((double) cell);
                if (exactlyEqual (v, pl.last))
                    continue;
                pl.last = v;
                pl.remote->queueParameter (pl.index, v, (int) jmax ((int64) 0, cell - at));
            }
        }
        AudioBuffer<float> view (buf.getArrayOfWritePointers(), p.numChannels, len);
        process (view, rt.midi);
        return;
    }

    // In this process: if every lane holds still over the block, set them once; otherwise the
    // pass is split on the grid, each piece with its cell's values. The values are a function of
    // the timeline alone, so the sound doesn't depend on the block size.
    bool flat = true;
    for (int k = 0; k < count && flat; ++k)
        if (! first[k].overridden->load (std::memory_order_relaxed))
        {
            const int64 c0 = cellOf (at);
            flat = first[k].curve->isFlat ((double) c0, (int) (at + len - c0));
        }

    if (flat)
    {
        for (int k = 0; k < count; ++k)
            if (! first[k].overridden->load (std::memory_order_relaxed))
                if (const float v = first[k].curve->valueAt ((double) cellOf (at)); ! exactlyEqual (v, first[k].last))
                    set (first[k], v);
        AudioBuffer<float> view (buf.getArrayOfWritePointers(), p.numChannels, len);
        process (view, rt.midi);
        return;
    }

    float* chans[kMaxChannels] {};
    const int numCh = jmin (p.numChannels, buf.getNumChannels(), (int) kMaxChannels);
    rt.midiSplit.clear();
    for (int s = 0; s < len;)
    {
        const int64 cell = cellOf (at + s);
        const int n = (int) jmin ((int64) (len - s), cell + grid - (at + s));
        for (int k = 0; k < count; ++k)
            if (! first[k].overridden->load (std::memory_order_relaxed))
                if (const float v = first[k].curve->valueAt ((double) cell); ! exactlyEqual (v, first[k].last))
                    set (first[k], v);
        for (int ch = 0; ch < numCh; ++ch)
            chans[ch] = buf.getWritePointer (ch, s);
        AudioBuffer<float> view (chans, numCh, n);
        rt.midiPiece.clear();
        rt.midiPiece.addEvents (rt.midi, s, n, -s);
        playHeadPieceOffset = s;
        process (view, rt.midiPiece);
        playHeadPieceOffset = 0;
        rt.midiSplit.addEvents (rt.midiPiece, 0, n, s);
        s += n;
    }
    rt.midi.swapWith (rt.midiSplit);
}

void Engine::renderTrack (RenderGraph& g, RenderTrack& rt, int64 pos, int len, int offset, bool rolling,
                          const float* const* inDev, int numIn, bool realtime, bool notesOff)
{
    auto& t = *rt.track;
    auto& buf = rt.buffer;

    for (int ch = 0; ch < rt.numChannels; ++ch)
        buf.clear (ch, 0, len);
    rt.midi.clear();

    const bool recordingHere = realtime && rolling && recording.load() && (rt.take != nullptr || rt.midiTake != nullptr);
    const int mon = t.monitor.load();
    bool monitorInput = realtime && (mon == (int) Monitor::in || (mon == (int) Monitor::automatic && t.arm.load()));
    // Feeding an armed track (an audio track taking this one as its input): play live, as if
    // armed, so you can perform into the recording without also recording here.
    // While a receiving track monitors this one you hear it there, so it's silent here
    // (otherwise it would play twice).
    bool heardElsewhere = false;
    if (realtime)
        for (int r : rt.receivers)
        {
            auto& rcv = *g.tracks[(size_t) r].track;
            const int rmon = rcv.monitor.load();
            if (rcv.isAudio() && (rmon == (int) Monitor::in || (rmon == (int) Monitor::automatic && rcv.arm.load())))
                heardElsewhere = true;
            if (rcv.arm.load() || rmon == (int) Monitor::in || (rcv.looper && rmon != (int) Monitor::automatic))
                monitorInput = monitorInput || mon == (int) Monitor::automatic;
        }

    // Recording into a session slot (on an armed track), in this chunk's [recFrom, recTo).
    auto* slotTake = realtime && rt.recTake != nullptr && rt.recTo > rt.recFrom ? rt.recTake : nullptr;

    if (rt.kind == TrackKind::audio)
    {
        // Its input: from another track (already processed this block), or from the interface.
        const float* left = nullptr;
        const float* right = nullptr;
        const bool listening = realtime && rt.ring != nullptr && rt.ring->listens;
        if (realtime && (monitorInput || recordingHere || slotTake != nullptr || listening))
        {
            if (rt.inputTrack >= 0)
            {
                const auto& src = g.tracks[(size_t) rt.inputTrack].tap;
                left = src.getReadPointer (0);
                right = src.getReadPointer (1);
            }
            else if (rt.inputChannel >= 0)
            {
                left = rt.inputChannel < numIn && inDev[rt.inputChannel] != nullptr ? inDev[rt.inputChannel] + offset : nullptr;
                right = rt.inputStereo ? (rt.inputChannel + 1 < numIn && inDev[rt.inputChannel + 1] != nullptr ? inDev[rt.inputChannel + 1] + offset : nullptr)
                                       : left;
            }
        }
        // (Before it plays: a loop shorter than the block comes round to what's in it.)
        if (listening)
            rt.ring->listen (left, right, len, rawClock + offset);

        if (rt.printedOver && rolling && realtime && recording.load())
        {
            // (a print is about to replace it)
        }
        else if (rolling && ! recordingHere)
        {
            if (rt.numSegs == 0)
                renderClips (g, rt, pos, len);
            else
            {
                arrangementAudio (g, rt, pos, len);
                sessionAudio (g, rt, len);
            }
        }
        else if (rolling && rt.numSegs > 0)
            sessionAudio (g, rt, len);   // recording (armed): its launch clips play, its arrangement doesn't

        if (realtime && (monitorInput || recordingHere || slotTake != nullptr) && (rt.inputChannel >= 0 || rt.inputTrack >= 0))
        {
            if (recordingHere && rt.take != nullptr && rt.take->writer != nullptr)
            {
                auto* take = rt.take;
                if (take->startSample < 0)
                    take->startSample = pos;

                const float* data[2] = { left != nullptr ? left : zeros.get(),
                                         right != nullptr ? right : zeros.get() };
                if (! take->writer->write (data, len))
                    take->overflow = true;
                take->numSamples += len;
            }

            if (slotTake != nullptr && slotTake->audio && slotTake->rec.writer != nullptr)
            {
                auto& take = slotTake->rec;
                const int n = rt.recTo - rt.recFrom;
                const float* data[2] = { left != nullptr ? left + rt.recFrom : zeros.get(),
                                         right != nullptr ? right + rt.recFrom : zeros.get() };
                if (! take.writer->write (data, n))
                    take.overflow = true;
                take.numSamples += n;
            }

            if (monitorInput)
            {
                if (left != nullptr)  buf.addFrom (0, 0, left, len);
                if (right != nullptr) buf.addFrom (1, 0, right, len);
            }
        }
    }
    else if (rt.kind == TrackKind::midi)
    {
        const int ch = rt.midiChannel;
        if (notesOff)
        {
            rt.session.arrHeld.reset();   // (all notes off ends them)
            rt.session.held.reset();
            rt.midi.addEvent (MidiMessage::controllerEvent (ch, 64, 0), 0);
            rt.midi.addEvent (MidiMessage::allNotesOff (ch), 0);
        }

        // Notes the piano roll wants heard: straight to the instrument, never recorded.
        if (realtime && offset == 0)
            for (int i = 0; i < previewCount; ++i)
                if (const auto& e = previewBlock[(size_t) i]; e.trackId == rt.track->id)
                    rt.midi.addEvent (e.velocity > 0 ? MidiMessage::noteOn (ch, e.note, e.velocity)
                                                     : MidiMessage::noteOff (ch, e.note), 0);

        if (rolling && ! recordingHere && rt.numSegs > 0)
        {
            arrangementMidi (rt, pos, len);   // where the session lets it
            sessionMidi (g, rt, len);
        }
        else if (rolling && recordingHere && rt.numSegs > 0)
            sessionMidi (g, rt, len);            // recording (armed): its launch clips play, its arrangement doesn't
        else if (rolling && ! recordingHere)
        {
            auto& ev = rt.midiEvents;
            auto& held = rt.session.arrHeld;   // (so the session can end them if it takes over)
            auto it = std::lower_bound (ev.begin(), ev.end(), pos, [] (const RenderMidi& e, int64 p) { return e.sample < p; });
            for (; it != ev.end() && it->sample < pos + len; ++it)
            {
                const int type = it->data[0] & 0xf0;
                if (it->pair >= 0)
                {
                    // A hit that plays by chance: roll on its note-on; its note-off follows suit.
                    auto& skip = rt.skipped[(size_t) it->pair];
                    if (type == 0x90)
                        skip = rt.chanceDice.nextFloat() >= it->chance ? 1 : 0;
                    if (skip != 0)
                        continue;
                }
                if (type == 0x90 && it->data[2] > 0)    held.set (it->data[1] & 0x7f);
                else if (type == 0x80 || type == 0x90)
                {
                    if (! held[(size_t) (it->data[1] & 0x7f)])
                        continue;   // it never started here (playback began after it, or the track was in the Launch view)
                    held.reset (it->data[1] & 0x7f);
                }
                rt.midi.addEvent (it->data, it->size, (int) (it->sample - pos));
            }
        }

        auto* take = recordingHere ? rt.midiTake : nullptr;
        if (take != nullptr)
        {
            if (take->startSample < 0)
                take->startSample = pos;
            take->endSample = pos + len;
        }
        // Played notes are recorded as they come in; generated ones where the generator
        // hands them on (after the plug-ins, below).
        auto* inputTake = rt.recordGenerated ? nullptr : take;
        auto* slotMidi = slotTake != nullptr && ! slotTake->audio ? &slotTake->midi : nullptr;
        auto addIncoming = [&] (const uint8* src, int size, int s)
        {
            uint8 data[3] {};
            std::memcpy (data, src, (size_t) size);
            if (data[0] >= 0x80 && data[0] < 0xf0)
                data[0] = (uint8) ((data[0] & 0xf0) | (ch - 1));
            rt.midi.addEvent (data, size, s);
            if (inputTake != nullptr && inputTake->events.size() < inputTake->events.capacity())
            {
                inputTake->events.push_back ({ pos + s, { data[0], data[1], data[2] }, (uint8) size });
                inputTake->published.store (inputTake->events.size(), std::memory_order_release);
            }
            // A slot recording keeps the session clock's time (the clip is cut from it).
            if (slotMidi != nullptr && s >= rt.recFrom && s < rt.recTo && slotMidi->events.size() < slotMidi->events.capacity())
            {
                MidiTake::Event e { rt.chunkClock + s, { data[0], data[1], data[2] }, (uint8) size };
                if (g.inBeats)   // the beat it was played on: its latency back from here
                    e.beat = SessionTime::beats (g.time.tickAt (rt.chunkClock + s) - rt.session.recStartUnit)
                             - (double) slotMidi->offset / jmax (1.0, g.map.samplesBetween (g.map.beatAt ((double) (pos + s)), g.map.beatAt ((double) (pos + s)) + 1.0));
                slotMidi->events.push_back (e);
            }
        };

        if (realtime && (monitorInput || recordingHere || slotMidi != nullptr))
        {
            if (rt.inputTrack >= 0)
            {
                // Another MIDI track's notes (processed earlier this block).
                for (const auto meta : g.tracks[(size_t) rt.inputTrack].midiTap)
                    if (meta.numBytes >= 1 && meta.numBytes <= 3 && meta.samplePosition >= 0 && meta.samplePosition < len)
                        addIncoming (meta.data, meta.numBytes, meta.samplePosition);
            }
            else if (rt.midiInput != -2)
            {
                for (size_t i = 0; i < liveMidi.size(); ++i)
                {
                    if (rt.midiInput >= 0 && (size_t) rt.midiInput != i)
                        continue;
                    if (rt.midiInput == -1 && i < claimedInputs.size() && claimedInputs[i])
                        continue;   // a control surface's port isn't part of All
                    for (const auto meta : liveMidi[i])
                        if (meta.samplePosition >= offset && meta.samplePosition < offset + len && meta.numBytes >= 1 && meta.numBytes <= 3
                            && midiInputChannelPasses (meta.data[0], rt.midiInputChannel))
                            addIncoming (meta.data, meta.numBytes, meta.samplePosition - offset);
                }
            }
        }

        if (realtime && rt.midiOut != nullptr && ! rt.midi.isEmpty())
            rt.midiOut->sendBlockOfMessages (rt.midi,
                                             Time::getMillisecondCounterHiRes() + 1000.0 * (offset + outputLatency) / g.sampleRate,
                                             g.sampleRate);
    }

    // The notes at the tap: for MIDI tracks listening to this one, and for a recording of
    // what a generator plug-in plays.
    auto captureMidi = [&]
    {
        if (rt.kind != TrackKind::midi)
            return;
        if (rt.tapMidi)
        {
            rt.midiTap.clear();
            rt.midiTap.addEvents (rt.midi, 0, len, 0);
        }
        auto* take = recordingHere && rt.recordGenerated ? rt.midiTake : nullptr;
        if (take != nullptr)
            for (const auto meta : rt.midi)
                if (meta.numBytes >= 1 && meta.numBytes <= 3 && take->events.size() < take->events.capacity())
                {
                    MidiTake::Event e { pos + meta.samplePosition, { 0, 0, 0 }, (uint8) meta.numBytes };
                    std::memcpy (e.data, meta.data, (size_t) meta.numBytes);
                    take->events.push_back (e);
                    take->published.store (take->events.size(), std::memory_order_release);
                }
    };
    if (rt.midiTapAfter < 0)
        captureMidi();

    // inserts, with the channel EQ at its place among them
    for (size_t i = 0; i < rt.plugins.size(); ++i)
    {
        if (i == rt.eqAfter)
            t.rtEq.process (t.eq, buf, len, g.sampleRate);
        runPlugin (g, rt, i, buf, len, pos);
        if ((int) i == rt.midiTapAfter)
            captureMidi();
    }

    if (rt.eqAfter >= rt.plugins.size())
        t.rtEq.process (t.eq, buf, len, g.sampleRate);
    if (rt.tap.getNumSamples() >= len)   // an audio track takes this one's sound as its input
        for (int ch = 0; ch < 2; ++ch)
            rt.tap.copyFrom (ch, 0, buf, ch, 0, len);
    rt.align.process (buf, len);
    rt.heardElsewhere = heardElsewhere;
}

void Engine::mixTrack (RenderGraph& g, RenderTrack& rt, int64 pos, int len, int offset, float* const* outDev, int numOut,
                       bool realtime, bool anySolo)
{
    auto& t = *rt.track;
    auto& buf = rt.buffer;
    const bool heardElsewhere = rt.heardElsewhere;

    if (realtime && ! g.cues.empty())
    {
        const auto index = (size_t) (&rt - g.tracks.data());
        for (auto& c : g.cues)
            if (index < c.trackLevels.size() && c.trackLevels[index] != nullptr)
                mixIntoCue (c.trackSum, buf, len, *c.trackLevels[index]);
    }

    const bool groupMuted = rt.group != nullptr && rt.group->mute.load();
    const bool soloed = t.solo.load() || (rt.group != nullptr && rt.group->solo.load())
                        || (rt.inputTrack >= 0 && g.tracks[(size_t) rt.inputTrack].track->solo.load());   // solo the source: hear it here
    // Exporting some tracks: exactly those play, whatever mute and solo say.
    // A mute lane, when one plays, mutes in place of the button (in applyFader, with a declick).
    const bool muted = ! muteFromLane (g, t) && t.mute.load();
    const bool silenced = (! realtime && ! exportOnly.empty()) ? exportOnly.count (t.id) == 0
                                                               : (muted || groupMuted || (anySolo && ! soloed) || heardElsewhere);
    // The sound here left the timeline trackLatency samples ago (it's been lined up with the
    // slowest track): read the lanes there, so automation lands where it was drawn.
    const double at = (double) (pos - g.trackLatency);

    if (! silenced)
        mixSends (g, rt, len, true, at);

    applyFader (g, rt, len, silenced, at);

    if (realtime && rt.print != nullptr && sessionWasRolling && recording.load())
        rt.print->addPrint (buf, pos, len);
    if (realtime && foldJob != nullptr && sessionWasRolling)
        foldJob->add (t.id, buf, rt.chunkClock - g.trackLatency, len);

    mixSends (g, rt, len, false, at);

    if (rt.outKind == OutputRoute::Kind::bus && rt.outBus >= 0)
        for (int ch = 0; ch < 2; ++ch)
            g.buses[(size_t) rt.outBus].buffer.addFrom (ch, 0, buf, ch, 0, len);

    // After this the buffer is aligned with the master bus (it's also the stem).
    rt.direct.process (buf, len);

    if (rt.outKind == OutputRoute::Kind::master)
    {
        for (int ch = 0; ch < 2; ++ch)
            g.master.buffer.addFrom (ch, 0, buf, ch, 0, len);
    }
    else if (rt.outKind == OutputRoute::Kind::hardware && realtime)
    {
        addToOutput (buf, len, offset, rt.outChannel, rt.outStereo, outDev, numOut);
    }
}

// A bus's block, in the same two halves as a track's: renderBus (its plug-ins, on any thread,
// once every track has been mixed into it) and mixBus (into the cue mixes and the master, in
// order).
void Engine::renderBus (RenderGraph& g, RenderTrack& rt, int64 pos, int len)
{
    auto& t = *rt.track;
    rt.midi.clear();

    // What comes in left the timeline trackLatency samples ago (the tracks are lined up).
    for (size_t i = 0; i < rt.plugins.size(); ++i)
    {
        if (i == rt.eqAfter)
            t.rtEq.process (t.eq, rt.buffer, len, g.sampleRate);
        runPlugin (g, rt, i, rt.buffer, len, pos - g.trackLatency);
    }

    if (rt.eqAfter >= rt.plugins.size())
        t.rtEq.process (t.eq, rt.buffer, len, g.sampleRate);
    rt.align.process (rt.buffer, len);
}

void Engine::mixBus (RenderGraph& g, RenderTrack& rt, int64 pos, int len, int offset, float* const* outDev, int numOut, bool anySolo, bool realtime)
{
    auto& t = *rt.track;

    if (realtime && ! g.cues.empty())
    {
        const auto index = (size_t) (&rt - g.buses.data());
        for (auto& c : g.cues)
            if (index < c.busLevels.size() && c.busLevels[index] != nullptr)
                mixIntoCue (c.sum, rt.buffer, len, *c.busLevels[index]);
    }

    const bool muted = ! muteFromLane (g, t) && t.mute.load();
    applyFader (g, rt, len, muted || (anySolo && ! t.solo.load()), (double) (pos - g.trackLatency - g.busLatency));

    if (rt.outKind == OutputRoute::Kind::hardware)
        addToOutput (rt.buffer, len, offset, rt.outChannel, rt.outStereo, outDev, numOut);
    else
        for (int ch = 0; ch < 2; ++ch)
            g.master.buffer.addFrom (ch, 0, rt.buffer, ch, 0, len);
}

void Engine::renderClips (RenderGraph&, RenderTrack& rt, int64 pos, int len)
{
    const int64 windowEnd = pos + len;
    float* tmp[2] = { rt.scratch.getWritePointer (0), rt.scratch.getWritePointer (1) };

    for (auto& c : rt.clips)
    {
        if (c.start >= windowEnd)
            break;
        if (c.end <= pos)
            continue;

        const int64 from = jmax (pos, c.start);
        const int64 to = jmin (windowEnd, c.end);
        const int n = (int) (to - from);
        const int dst = (int) (from - pos);
        const int64 src = c.sourceOffset + (from - c.start);
        if (c.loop != nullptr)
        {
            if (n <= 0)
                continue;
            auto work = std::array<float*, 4> { rt.loopWork.getWritePointer (0), rt.loopWork.getWritePointer (1), rt.loopWork.getWritePointer (2), rt.loopWork.getWritePointer (3) };
            FloatVectorOperations::clear (tmp[0], n);
            FloatVectorOperations::clear (tmp[1], n);
            loops::renderLoop (*c.loop, c.loopAt + from - c.start, n, tmp[0], tmp[1], work.data());
        }
        else
        {

        // A stretched clip plays its render, once there is one.
        const AudioFileSource* source = c.source.get();
        if (c.stretched != nullptr)
            source = c.stretched->isReady() ? c.stretched->audio.get() : nullptr;

        if (n <= 0 || source == nullptr || src >= source->lengthInSamples)
            continue;

        const int numCh = jmin (2, source->numChannels);
        source->reader->read (tmp, numCh, src, n);
        if (numCh == 1)
            FloatVectorOperations::copy (tmp[1], tmp[0], n);
        }

        // Short fades at clip edges so cuts never click (not where it joins a clip of its file).
        const int64 fade = jmin ((int64) 64, (c.end - c.start) / 2);
        if (fade > 0 && ((! c.joinStart && from < c.start + fade) || (! c.joinEnd && to > c.end - fade)))
        {
            for (int i = 0; i < n; ++i)
            {
                const int64 s = from + i;
                float gain = 1.0f;
                if (! c.joinStart && s - c.start < fade) gain = (float) (s - c.start) / (float) fade;
                if (! c.joinEnd && c.end - s < fade)     gain = jmin (gain, (float) (c.end - s) / (float) fade);
                tmp[0][i] *= gain;
                tmp[1][i] *= gain;
            }
        }

        rt.buffer.addFrom (0, dst, tmp[0], n, c.gain);
        rt.buffer.addFrom (1, dst, tmp[1], n, c.gain);
    }
}

void Engine::renderMetronome (RenderGraph& g, int64 pos, int len)
{
    auto* out = g.click.getWritePointer (0);
    FloatVectorOperations::clear (out, len);

    // Each click plays on the sample its beat falls on (counting in, at one tempo throughout).
    const bool countingIn = countInClickPos >= 0;
    const auto map = countingIn ? TempoMap::withSamplesPerBeat (countInSamplesPerClick, g.sampleRate) : TempoMap (g.map);
    const double beatsPerClick = countingIn ? 1.0 : g.beatsPerClick;
    auto sampleOf = [&] (int64 click) { return map.samplesAt ((double) click * beatsPerClick); };
    int64 k = (int64) std::floor (map.beatAt ((double) pos) / beatsPerClick) - 1;
    while (sampleOf (k) < pos)
        ++k;
    int nextStart = len;
    bool nextAccent = false;

    auto findNext = [&]
    {
        const auto s = sampleOf (k);
        nextStart = (s < pos + len) ? (int) jmax ((int64) 0, s - pos) : len;
        nextAccent = (k % jmax (1, g.clicksPerBar)) == 0;
    };
    findNext();

    const double sr = g.sampleRate;
    for (int i = 0; i < len; ++i)
    {
        if (i == nextStart)
        {
            clickFreq = nextAccent ? 1600.0 : 1100.0;
            clickAmp = nextAccent ? 0.45f : 0.3f;
            clickRemaining = (int) (0.03 * sr);
            clickPhase = 0.0;
            ++k;
            findNext();
        }

        if (clickRemaining > 0)
        {
            const float env = clickAmp * (float) clickRemaining / (float) (0.03 * sr);
            const float s = env * (float) std::sin (clickPhase);
            clickPhase += MathConstants<double>::twoPi * clickFreq / sr;
            --clickRemaining;
            out[i] = s;
        }
    }
}

//==============================================================================
// Session (docs/launch.md)
//==============================================================================

void Engine::pushSessionCommand (const SessionCommand& c)
{
    const SpinLock::ScopedLockType sl (sessionPushLock);   // producers only: the audio thread never takes it
    const auto scope = sessionFifo.write (1);
    scope.forEach ([this, &c] (int index) { sessionQueue[(size_t) index] = c; });
}

void Engine::takeSessionCommands()
{
    if (const int ready = sessionFifo.getNumReady(); ready > 0)
    {
        const int room = (int) sessionPending.size() - sessionPendingCount;
        const auto scope = sessionFifo.read (jmin (ready, room));
        scope.forEach ([this] (int index) { sessionPending[(size_t) sessionPendingCount++] = sessionQueue[(size_t) index]; });
    }
}

void Engine::dropWaitingLaunches (int before)
{
    int kept = 0;
    for (int i = 0; i < sessionPendingCount; ++i)
    {
        const auto c = sessionPending[(size_t) i];
        if (i >= before || (c.type != cmdLaunchSlot && c.type != cmdLaunchScene && c.type != cmdLoopPress))
            sessionPending[(size_t) kept++] = c;
        else if (c.take != nullptr)
            c.take->state = SlotTake::cancelled;
    }
    sessionPendingCount = kept;
}

//==============================================================================
// The looper, on the audio thread (docs/looper-engine.md; the rest is in LooperEngine.cpp and Looper.cpp)

namespace
{
    bool loopNeedsSong (const RenderGraph& g, int type, int trackId, int row, loops::Action action) noexcept;
}

/** The track's launch state, as its ring sees it. */
struct LoopPlayer final : public loops::Player
{
    LoopPlayer (const RenderGraph& graph_, RenderTrack& track_, int64 clock_, int64 now_) : g (graph_), rt (track_), clock (clock_), now (now_) {}

    const loops::LoopPlay* loopIn (int row) const noexcept override
    {
        return row >= 0 && row < (int) rt.slots.size() ? rt.slots[(size_t) row].looped.get() : nullptr;
    }
    bool isFilled (int row) const noexcept override      { return row >= 0 && row < (int) rt.slots.size() && rt.slots[(size_t) row].filled; }
    int64 sceneOf (int row) const noexcept override      { return row >= 0 && row < (int) g.sceneTags.size() ? g.sceneTags[(size_t) row] : 0; }
    int playing() const noexcept override                { return rt.session.stopNow ? -1 : rt.session.playing; }
    int64 launchedAt() const noexcept override           { return g.inBeats ? rt.session.launchedSample : rt.session.launchedAt; }
    int queued() const noexcept override                 { return rt.session.queuedRecord || rt.session.queued < 0 ? -1 : rt.session.queued; }
    void play (int row, int64 at, int64 epoch) noexcept override
    {
        auto& s = rt.session;
        s.queued = row;
        s.queuedAt = at <= clock ? now : g.inBeats ? g.time.tickAt (at) : at;
        s.queuedRecord = false;
        s.epoch = epoch;
    }
    void stop() noexcept override
    {
        auto& s = rt.session;
        s.queued = -1;
        s.queuedRecord = false;
        s.epoch = kNoEpoch;
        s.stopNow = s.playing >= 0;
    }
    void silenceArrangement() noexcept override          { rt.session.overriding = true; }
    void stopSong() noexcept override                    { songStops = true; }

    const RenderGraph& g;
    RenderTrack& rt;
    const int64 clock, now;
    bool songStops = false;
};

namespace
{
    bool loopNeedsSong (const RenderGraph& g, int type, int trackId, int row, loops::Action action) noexcept
    {
        if (type != cmdLoopPress && ! (type == cmdLoopAction && action == loops::Action::play))
            return false;
        for (auto& rt : g.tracks)
            if (rt.track->id == trackId && rt.ring != nullptr)
            {
                // (Only read: the clocks don't matter.)
                const LoopPlayer player (g, const_cast<RenderTrack&> (rt), 0, 0);
                return rt.ring->pressNeedsSong (rt.loopSetup, player, row);
            }
        return false;
    }
}

/** When each of the looper's commands happened, on the raw clock: the block about to render starts at `raw`. */
void Engine::timeLoopCommands (int64 raw, double blockStartMs) noexcept
{
    const double rate = deviceRate.load (std::memory_order_relaxed);
    for (int i = 0; i < sessionPendingCount; ++i)
        if (auto& c = sessionPending[(size_t) i]; isLoopCommand (c.type) && c.raw < 0)
        {
            const double ago = c.ago >= 0 ? (double) c.ago : (blockStartMs - c.ms) * 0.001 * rate;
            c.raw = jmax ((int64) 0, raw - (int64) std::llround (jlimit (0.0, 0.25 * rate, ago)));
        }
}

/** With the song stopped: does a ring want it to start? */
bool Engine::loopsNeedSong (const RenderGraph& g) const noexcept
{
    for (int i = 0; i < sessionPendingCount; ++i)
    {
        const auto& c = sessionPending[(size_t) i];
        if (loopNeedsSong (g, c.type, c.trackId, c.row, c.action))
            return true;
    }
    for (auto& rt : g.tracks)
        if (rt.ring != nullptr && rt.ring->heardItsStart())
            return true;
    return false;
}

loops::Turn Engine::loopTurn (const RenderGraph& g, const RenderTrack& rt) const noexcept
{
    auto t = loopNow;
    t.rate = g.sampleRate;
    t.perBeat = g.samplesPerBeat;
    t.bpm = g.sampleRate * 60.0 / jmax (1.0, g.samplesPerBeat);
    t.startBeats = g.loopStartBeat;
    t.heardLate = outputLatency + g.trackLatency + g.busLatency + g.masterLatency;   // (graphLatency is the message thread's)
    t.offset = rt.loopOffset;
    t.freeOffset = rt.loopFreeOffset;
    t.steady = ! g.inBeats;
    return t;
}

void Engine::applyLoopCommand (RenderGraph& g, RenderTrack& rt, const SessionCommand& c)
{
    LoopPlayer player (g, rt, sessionClock, g.inBeats ? sessionTick : sessionClock);
    const auto turn = loopTurn (g, rt);
    if (c.type == cmdLoopPress)
        rt.ring->press (turn, rt.ringSetup(), player, c.row, c.raw);
    else if (c.type == cmdLoopRelease)
        rt.ring->release (turn, player, c.raw);
    else
        rt.ring->act (turn, rt.ringSetup(), player, c.row, c.action);
    loopStopsSong = loopStopsSong || player.songStops;
}

/** A piece of a loop, `elapsed` samples after its first pass began, into the chunk at `from`. `lead`: what's
    heard before it comes in. `fadeIn`: samples since it came in part of the way through (kSessionFade: it
    didn't). `fadeOut`: samples since it was stopped, or -1. */
void Engine::loopAudio (RenderTrack& rt, int row, int64 elapsed, int from, int count, bool lead, bool tail, int fadeIn, int fadeOut)
{
    if (count <= 0 || rt.ring == nullptr)
        return;
    auto& s = rt.session;
    const auto* def = row < (int) rt.slots.size() ? rt.slots[(size_t) row].looped.get() : nullptr;
    float* mix[4] = { rt.loopMix.getWritePointer (0), rt.loopMix.getWritePointer (1), rt.loopMix.getWritePointer (2), rt.loopMix.getWritePointer (3) };
    float* work[4] = { rt.loopWork.getWritePointer (0), rt.loopWork.getWritePointer (1), rt.loopWork.getWritePointer (2), rt.loopWork.getWritePointer (3) };
    FloatVectorOperations::clear (mix[0], count);
    FloatVectorOperations::clear (mix[1], count);
    rt.ring->render (def, row, elapsed, count, mix[0], mix[1], work, lead, tail);

    if (! lead && ! tail && s.prevLeft > 0 && rt.prevLoop != nullptr)
    {
        const int n = jmin (count, s.prevLeft);
        FloatVectorOperations::clear (mix[2], n);
        FloatVectorOperations::clear (mix[3], n);
        rt.ring->render (rt.prevLoop.get(), row, rt.chunkClock + from - s.prevLaunched, n, mix[2], mix[3], work);
        for (int i = 0; i < n; ++i)
        {
            const float old = (float) (s.prevLeft - i) / (float) kLoopSwitch;
            for (int ch = 0; ch < 2; ++ch)
                mix[ch][i] = mix[ch][i] * (1.0f - old) + mix[ch + 2][i] * old;
        }
        s.prevLeft -= n;
    }
    if (fadeIn < kSessionFade || fadeOut >= 0)
        for (int i = 0; i < count; ++i)
        {
            float gain = jmin (1.0f, (float) (fadeIn + i) / (float) kSessionFade);
            if (fadeOut >= 0)
                gain *= jmax (0.0f, 1.0f - (float) (fadeOut + i) / (float) kSessionFade);
            mix[0][i] *= gain;
            mix[1][i] *= gain;
        }
    const float gain = def != nullptr ? rt.slots[(size_t) row].audio.gain : 1.0f;
    rt.buffer.addFrom (0, from, mix[0], count, gain);
    rt.buffer.addFrom (1, from, mix[1], count, gain);
}

namespace
{
    bool onMessageThread()
    {
        auto* mm = MessageManager::getInstanceWithoutCreating();
        return mm != nullptr && mm->isThisTheMessageThread();
    }
}

void Engine::launchSlot (int trackId, int row)
{
    if (row < 0 || row >= Edit::kMaxScenes)
        return;
    if (! onMessageThread())
    {
        // A clip in the slot: straight onto the queue. An empty slot may mean a recording, whose
        // file has to be opened on the message thread.
        for (int i = 0; i < kMaxSessionTracks; ++i)
            if (sessionCells[(size_t) i].trackId.load() == trackId)
            {
                if ((sessionCells[(size_t) i].filled[(size_t) row / 64].load() >> (row % 64)) & 1)
                {
                    pushSessionCommand ({ cmdLaunchSlot, trackId, row, nullptr });
                    if (! playing.load() && ! isCountingIn())
                        MessageManager::callAsync ([this] { if (edit != nullptr && ! playing) play(); });
                    return;
                }
                break;
            }
        MessageManager::callAsync ([this, trackId, row] { launchSlot (trackId, row); });
        return;
    }

    SlotTake* take = nullptr;
    if (edit != nullptr)
        if (auto t = edit->findTrack (trackId); t != nullptr && t->holdsClips() && t->arm.load()
                                                && edit->slotClip (*t, row) == nullptr && row < (int) edit->scenes.size())
        {
            // An empty slot on an armed track: record into it.
            if (auto made = makeSlotTake (*t, row))
            {
                take = made.get();
                slotTakes.push_back (std::move (made));
            }
        }
    if (! playing.load())
        keepLiveSparesReady (trackId, row, 1);
    pushSessionCommand ({ cmdLaunchSlot, trackId, row, take });
    if (edit != nullptr && ! playing)
        play();
}

/** Launch clips that are stretched as they play each keep a voice started at the tempo the song is
    at now (or will start from), so a launch without warning needn't start one on the audio thread. */
void Engine::keepLiveSparesReady (int trackId, int row, int most)
{
    const ScopedLock loan (graphLoanLock);   // an export can't take `graph` away meanwhile
    if (graph == nullptr || edit == nullptr || ! graph->inBeats)
        return;
    // (Otherwise only this thread changes `graph`, and what's read here doesn't change while it's in use.)
    const double beat = getHereBeats();
    const double tempo = graph->map.bpmAt (beat);
    for (auto& rt : graph->tracks)
    {
        if (rt.live == nullptr || (trackId >= 0 && rt.track->id != trackId))
            continue;
        int spares = 0;
        for (int r = 0; r < (int) rt.slots.size() && spares < LiveVoices::kMaxSpares; ++r)
        {
            const auto& slot = rt.slots[(size_t) r];
            if (! slot.live)
                continue;
            ++spares;
            if (row >= 0 && r != row)
                continue;
            LiveVoice* old = nullptr;
            bool good = false;
            for (auto& v : rt.live->voices)
                if (v->state.load (std::memory_order_acquire) == LiveVoice::ready && v->key == slot.source.key)
                {
                    old = v.get();
                    good = good || std::abs (v->tempo / tempo - 1.0) < 0.005;
                }
            if (good)
                continue;
            if (old == nullptr || ! old->claim (LiveVoice::ready, LiveVoice::busy))
            {
                old = nullptr;
                for (auto& v : rt.live->voices)
                    if (old == nullptr && v->claim (LiveVoice::free, LiveVoice::busy))
                        old = v.get();
                // One started for a clip that's gone will do.
                for (auto& v : rt.live->voices)
                    if (old == nullptr && v->state.load (std::memory_order_acquire) == LiveVoice::ready
                        && std::none_of (rt.slots.begin(), rt.slots.end(), [&] (const RenderSlot& x) { return x.live && x.source.key == v->key; })
                        && v->claim (LiveVoice::ready, LiveVoice::busy))
                        old = v.get();
            }
            if (old == nullptr)
                break;
            old->begin (slot.source, 0, 0.0, slot.source.perBeat * tempo / (60.0 * graph->sampleRate));
            while (! old->isReady())
                old->run (slot.source, {});
            old->key = slot.source.key;
            old->tempo = tempo;
            old->state.store (LiveVoice::ready, std::memory_order_release);
            if (--most <= 0)
                return;
        }
    }
}

void Engine::launchScene (int row)
{
    if (row < 0 || row >= Edit::kMaxScenes)
        return;
    if (onMessageThread() && ! playing.load())
        keepLiveSparesReady (-1, row, 1000);
    pushSessionCommand ({ cmdLaunchScene, -1, row, nullptr });
    if (! playing.load() && ! isCountingIn())
    {
        if (onMessageThread())
            play();
        else
            MessageManager::callAsync ([this] { if (edit != nullptr && ! playing) play(); });
    }
}

void Engine::stopTrackClips (int trackId)   { pushSessionCommand ({ cmdStopTrack, trackId, -1, nullptr }); }
void Engine::stopAllClips()                  { pushSessionCommand ({ cmdStopAll, -1, -1, nullptr }); }
void Engine::backToArrangement()             { pushSessionCommand ({ cmdBack, -1, -1, nullptr }); }

Engine::SessionStatus Engine::getSessionStatus (int trackId) const
{
    SessionStatus st;
    for (int i = 0; i < kMaxSessionTracks; ++i)
    {
        auto& c = sessionCells[(size_t) i];
        const int id = c.trackId.load (std::memory_order_relaxed);
        if (id < 0 && i > 0)
            break;
        if (id != trackId)
            continue;
        st.playing = c.playing.load (std::memory_order_relaxed);
        st.queued = c.queued.load (std::memory_order_relaxed);
        st.stopQueued = c.stopQueued.load (std::memory_order_relaxed);
        st.recording = c.recording.load (std::memory_order_relaxed);
        st.recordQueued = c.recordQueued.load (std::memory_order_relaxed);
        st.overriding = c.overriding.load (std::memory_order_relaxed);
        st.beats = c.beats.load (std::memory_order_relaxed);
        break;
    }
    return st;
}

bool Engine::isSessionActive() const
{
    for (int i = 0; i < kMaxSessionTracks; ++i)
    {
        auto& c = sessionCells[(size_t) i];
        if (c.trackId.load (std::memory_order_relaxed) < 0 && i > 0)
            break;
        if (c.overriding.load (std::memory_order_relaxed) || c.playing.load (std::memory_order_relaxed) >= 0
            || c.recording.load (std::memory_order_relaxed) >= 0)
            return true;
    }
    return false;
}

//==============================================================================
// The audio thread's side. advanceSession runs once per chunk, in order, before the tracks render:
// it takes the commands, then walks each track through the chunk event by event (a launch at its
// quantize point, a follow action, a clip's end), cutting the chunk into segments, each playing
// one thing. renderTrack (any render thread) plays the segments. Everything is a function of the
// session clock, so it's the same at any block size and on any number of threads.

namespace
{
    /** A voice that isn't needed any more goes back at the next chunk (what's in this one may
        still play it). */
    void retireVoice (LiveVoice*& v) noexcept
    {
        if (v != nullptr)
            v->retired = true;
        v = nullptr;
    }

    /** Starts a voice on a launch clip, to be heard from session sample `from`. */
    void startLiveVoice (const RenderGraph& g, const RenderSlot& slot, LiveVoice& voice, int64 launchTick, int64 from) noexcept
    {
        const LiveVoice::Path path { &g.time, launchTick, slot.source.perBeat };
        const double at = path.at (from);
        voice.begin (slot.source, from, at, jmax (1.0e-3, (path.at (from + 480) - at) / 480.0));
        voice.launchTick = launchTick;
        voice.started = true;
    }

    /** A slot recording stops at a session sample (and its time in the session's units). */
    void stopSlotRecording (const RenderGraph& g, SessionPlay& s, int64 sample, int64 unit) noexcept
    {
        s.recStopAt = sample;
        if (s.take != nullptr && g.inBeats)
        {
            s.take->inBeats = true;
            s.take->beats = (double) (unit - s.recStartUnit) / g.unitsPerBeat;
        }
    }
}

void Engine::startSessionChunk (RenderGraph& g, int64 pos, int len, bool rolling)
{
    // Where the chunk is on the session's clock, counted in beats: only when the tempo changes.
    auto& time = g.time;
    time.map = &g.map;
    time.pos = pos;
    time.clock = sessionClock;
    sessionTickEnd = sessionTick;
    if (! g.inBeats)
    {
        sessionPos = -1;
        return;
    }
    if (rolling && pos != sessionPos)
    {
        if (sessionPos >= 0 && g.loop && pos == g.loopStart && sessionPos == g.loopEnd)
            sessionOffset += g.loopEndTick - g.loopStartTick;   // round the loop: exactly its length
        else
        {
            // Somewhere new. A sample is where some beat rounds to: the likely one, if it's on a line.
            const double beat = g.map.beatAt ((double) pos), line = std::round (beat * 96.0) / 96.0;
            const int64 offset = sessionTick - SessionTime::ticks (g.map.samplesAt (line) == pos ? line : beat);
            const double sample = (double) SessionTime::kTicksPerBeat / jmax (1.0, g.map.samplesBetween (beat, beat + 1.0));
            // (A tempo edit moves the playhead by less than a sample: the bars are where they were.)
            if (sessionPos < 0 || std::abs ((double) (offset - sessionOffset)) > 1.5 * sample)
                sessionOffset = offset;
        }
    }
    time.offset = sessionOffset;
    const bool looping = g.loop && ! recording.load (std::memory_order_relaxed) && pos < g.loopEnd;
    time.loopStart = g.loopStart;
    time.loopEnd = looping ? g.loopEnd : -1;
    time.loopStartTick = g.loopStartTick;
    time.loopEndTick = g.loopEndTick;
    if (! rolling)
    {
        sessionPos = -1;
        return;
    }
    sessionPos = pos + len;
    // A beat plays on the sample it rounds to, so this chunk's beats end half a sample short of the
    // next one's first.
    sessionTickEnd = jmax (sessionTick, looping && sessionPos == g.loopEnd ? g.loopEndTick + sessionOffset
                                                                           : SessionTime::ticks (g.map.beatAt ((double) sessionPos - 0.5)) + sessionOffset);
}

void Engine::applySessionCommand (RenderGraph& g, const SessionCommand& c, int64 pos, bool immediate)
{
    const int64 now = g.inBeats ? sessionTick : sessionClock;
    // The next point on the song's bar grid (from beat 0) `beats` long, as a session clock time.
    auto quantized = [&] (double beats) -> int64
    {
        if (immediate || beats <= 0.0 || g.samplesPerBeat <= 0.0)
            return now;
        if (g.inBeats)
        {
            const int64 grid = jmax ((int64) 1, SessionTime::ticks (beats)), song = now - sessionOffset;
            return now + jmax ((int64) 0, (song + grid - 1) / grid * grid - song);
        }
        const double grid = beats * g.samplesPerBeat;
        const auto k = (int64) std::ceil ((double) pos / grid - 1.0e-9);
        const auto at = (int64) std::llround ((double) k * grid);
        return now + jmax ((int64) 0, at - pos);
    };
    auto songQuantized = [&] { return quantized (g.launchQuantizeBeats); };

    auto queueStop = [&] (RenderTrack& rt)
    {
        auto& s = rt.session;
        if (s.playing < 0 && s.take == nullptr && s.queued == -1)
            return;
        s.queued = kQueuedStop;
        s.queuedAt = songQuantized();
        s.queuedRecord = false;
    };

    auto launch = [&] (RenderTrack& rt, int row, SlotTake* take)
    {
        auto& s = rt.session;
        if (row >= (int) rt.slots.size())
        {
            if (take != nullptr) take->state = SlotTake::cancelled;
            return;
        }
        const auto* playable = rt.slotAt (row);
        const auto& slot = playable != nullptr ? *playable : rt.slots[(size_t) row];
        s.epoch = kNoEpoch;
        if (s.take != nullptr && s.recRow == row && s.recStart >= 0 && s.recStopAt < 0)
        {
            // Launched again while recording: stop at the next quantize point and loop from there.
            s.queued = row;
            s.queuedAt = songQuantized();
            s.queuedRecord = false;
            if (take != nullptr) take->state = SlotTake::cancelled;
            return;
        }
        if (playable == nullptr)
        {
            if (take != nullptr && (s.take == nullptr || s.recStart < 0))
            {
                if (s.take != nullptr)
                    s.take->state = SlotTake::cancelled;   // a recording queued elsewhere on the track
                s.take = take;
                s.recRow = row;
                s.recStart = s.recStopAt = -1;
                s.queued = row;
                s.queuedAt = songQuantized();
                s.queuedRecord = true;
                return;
            }
            if (take != nullptr)
                take->state = SlotTake::cancelled;
            queueStop (rt);
            return;
        }
        s.queued = row;
        s.queuedAt = quantized (slot.quantizeBeats >= 0.0 ? slot.quantizeBeats : g.launchQuantizeBeats);
        s.queuedRecord = false;
    };

    auto findTrack = [&] (int id) -> RenderTrack*
    {
        for (auto& rt : g.tracks)
            if (rt.track->id == id && rt.track->holdsClips())
                return &rt;
        return nullptr;
    };

    switch (c.type)
    {
        case cmdLoopPress:
        case cmdLoopRelease:
        case cmdLoopAction:
            if (auto* rt = findTrack (c.trackId); rt != nullptr && rt->ring != nullptr)
                applyLoopCommand (g, *rt, c);
            break;
        case cmdLaunchSlot:
            if (auto* rt = findTrack (c.trackId))
                launch (*rt, c.row, c.take);
            else if (c.take != nullptr)
                c.take->state = SlotTake::cancelled;
            break;
        case cmdLaunchScene:
            for (auto& rt : g.tracks)
                if (rt.track->holdsClips())
                {
                    if (rt.slotAt (c.row) != nullptr)
                        launch (rt, c.row, nullptr);
                    else
                        queueStop (rt);
                }
            break;
        case cmdStopTrack:
            if (auto* rt = findTrack (c.trackId))
                queueStop (*rt);
            break;
        case cmdStopAll:
            for (auto& rt : g.tracks)
                if (rt.track->holdsClips())
                    queueStop (rt);
            break;
        case cmdBack:
            for (auto& rt : g.tracks)
            {
                auto& s = rt.session;
                s.overriding = false;
                s.queued = -1;
                s.queuedRecord = false;
                if (rt.ring != nullptr)
                    rt.ring->forgetPlaying();
                if (s.playing >= 0 || s.awaitingClip)
                {
                    if (const auto* sl = rt.slotAt (s.playing); sl != nullptr && ! sl->midi)
                    {
                        s.tailRow = s.playing;
                        s.tailElapsed = sessionClock - s.launchedSample;
                        s.tailLeft = kSessionFade;
                        s.tailLaunch = s.launchedAt;
                        retireVoice (s.tailVoice);
                        std::swap (s.tailVoice, s.voice);
                    }
                    s.playing = -1;
                    s.followAt = -1;
                    s.followSample = -1;
                    s.awaitingClip = false;
                    s.needFlush = true;
                }
                if (s.take != nullptr)
                {
                    if (s.recStart >= 0 && s.recStopAt < 0)
                        stopSlotRecording (g, s, sessionClock, now);   // keeps what it has
                    else if (s.recStart < 0)
                    {
                        s.take->state = SlotTake::cancelled;
                        s.take = nullptr;
                    }
                }
            }
            break;
        default:
            break;
    }
}

void Engine::advanceSession (RenderGraph& g, int64 pos, int len, bool rolling)
{
    const bool started = rolling && ! sessionWasRolling;
    const bool stopped = ! rolling && sessionWasRolling;
    sessionWasRolling = rolling;
    startSessionChunk (g, pos, len, rolling);
    loopNow.clock = sessionClock;
    loopNow.len = len;
    loopNow.rolling = rolling;
    loopNow.started = started;
    loopNow.byTap = started && loopStartsSong;
    loopNow.pos = pos;
    if (rolling)
        loopStartsSong = false;
    if (g.inBeats)
        for (auto& rt : g.tracks)
        {
            if (rt.live != nullptr)
                for (auto& v : rt.live->voices)
                    if (v->state.load (std::memory_order_relaxed) == LiveVoice::playing && v->retired)
                        v->state.store (LiveVoice::free, std::memory_order_release);
            rt.liveRow = -1;
        }

    // The transport stopped: every launch clip stops (the transport's note-offs end their notes);
    // the tracks stay off their arrangement until Back to Arrangement, as in Ableton.
    if (stopped)
        for (auto& rt : g.tracks)
        {
            auto& s = rt.session;
            if (rt.ring != nullptr)
            {
                LoopPlayer player (g, rt, sessionClock, g.inBeats ? sessionTick : sessionClock);
                rt.ring->songStopped (loopTurn (g, rt), player);
                s.stopNow = false;
                s.leadRow = -1;
                s.fadeInAt = -1;
                s.prevLeft = 0;
            }
            s.playing = -1;
            s.followAt = -1;
            s.queued = -1;
            s.queuedRecord = false;
            s.awaitingClip = false;
            s.tailLeft = 0;
            s.followSample = -1;
            retireVoice (s.voice);
            retireVoice (s.tailVoice);
            s.held.reset();
            s.arrHeld.reset();
            if (s.take != nullptr)
            {
                if (s.recStart >= 0)
                {
                    if (s.recStopAt < 0)
                        stopSlotRecording (g, s, sessionClock, sessionTick);
                    s.take->startClock = s.recStart;
                    s.take->stopClock = s.recStopAt >= 0 ? s.recStopAt : sessionClock;
                    s.take->state.store (SlotTake::done, std::memory_order_release);
                }
                else
                    s.take->state = SlotTake::cancelled;
                s.take = nullptr;
                s.recStart = s.recStopAt = -1;
                s.recRow = -1;
            }
        }

    // Commands: while rolling, all of them; while stopped, the ones that need no transport (a
    // launch waits for the transport launchSlot started, or for the end of the count-in). A track's
    // stop goes after the launches before it; Stop All and Back to Arrangement call them all off.
    if (! rolling)
        for (int i = sessionPendingCount; --i >= 0;)
            if (const int type = sessionPending[(size_t) i].type; type == cmdBack || type == cmdStopAll)
            {
                dropWaitingLaunches (i);
                break;
            }
    {
        int kept = 0;
        for (int i = 0; i < sessionPendingCount; ++i)
        {
            const auto& c = sessionPending[(size_t) i];
            // (The looper's wait only for a song that's about to start, and each after the one before it.)
            bool now = isLoopCommand (c.type) && ! loopNeedsSong (g, c.type, c.trackId, c.row, c.action);
            for (int k = 0; k < kept && now; ++k)
                now = ! isLoopCommand (sessionPending[(size_t) k].type) || sessionPending[(size_t) k].trackId != c.trackId;
            if (rolling || now || c.type == cmdBack || c.type == cmdStopAll || (c.type == cmdStopTrack && kept == 0))
                applySessionCommand (g, c, pos, started);
            else
                sessionPending[(size_t) kept++] = c;
        }
        sessionPendingCount = kept;
    }

    // The chunk on the session's clock, in its units (samples, unless the tempo changes).
    const int64 start = g.inBeats ? sessionTick : sessionClock, end = g.inBeats ? sessionTickEnd : sessionClock + (rolling ? len : 0);
    const int64 clock = sessionClock;
    // Which of the chunk's samples a time in it falls on.
    auto sampleAt = [&] (int64 t) -> int
    {
        if (! g.inBeats)
            return (int) (t - start);
        return t >= end ? (rolling ? len : 0) : t <= start ? 0 : (int) jlimit ((int64) 0, (int64) jmax (0, len - 1), g.time.clockAt (t) - clock);
    };
    // ...and a time for one of them (never, if it's after the chunk).
    auto unitAt = [&] (int64 sample) -> int64
    {
        return sample >= clock + len ? std::numeric_limits<int64>::max() : sample <= clock ? start : jlimit (start, end, g.time.tickAt (sample));
    };

    int voicesStarting = 0;
    for (auto& rt : g.tracks)
    {
        auto& s = rt.session;
        rt.numSegs = 0;
        rt.tailCount = 0;
        rt.recTake = nullptr;
        rt.recFrom = rt.recTo = 0;
        rt.chunkClock = clock;
        rt.arrGainStart = s.arrGain;
        rt.leadCount = 0;
        if (rt.ring != nullptr)
        {
            LoopPlayer player (g, rt, sessionClock, g.inBeats ? sessionTick : sessionClock);
            rt.ring->begin (loopTurn (g, rt), rt.ringSetup(), loopChunks, player);
            loopStopsSong = loopStopsSong || player.songStops;
            if (rt.ring->liveRow() >= 0)
            {
                auto& live = rt.liveLoop;
                live.filled = true;
                live.timed = g.inBeats;
                live.length = jmax ((int64) 1, (int64) std::llround (rt.ring->liveLength()));
                live.lengthPerBeat = jmax (1.0, g.samplesPerBeat);
                live.loop = ! rt.ring->once();
            }
        }
        if (s.idle() || ! rt.track->holdsClips())
        {
            retireVoice (s.voice);
            retireVoice (s.tailVoice);
            retireVoice (s.upVoice);
            continue;
        }

        if (s.tailLeft <= 0)
            retireVoice (s.tailVoice);
        if (! rolling)
        {
            // Stopped: nothing plays, the arrangement stays as it is (silent while overriding).
            rt.segs[0] = {};
            rt.segs[0].to = len;
            rt.segs[0].arrangement = ! s.overriding;
            rt.segs[0].flush = s.needFlush;
            rt.numSegs = 1;
            s.needFlush = false;
            s.arrGain = s.overriding ? 0.0f : 1.0f;
            continue;
        }

        auto slotAt = [&rt] (int row) { return rt.slotAt (row); };
        // What's heard of a loop before it comes in.
        if (s.queued >= 0 && ! s.queuedRecord && s.queued != s.playing && rt.isLoop (s.queued))
        {
            const auto lead = rt.ring->leadIn (slotAt (s.queued)->looped.get(), s.queued);
            const int64 at = g.inBeats ? g.time.clockAt (s.queuedAt) : s.queuedAt;
            const int64 from = jmax (clock, at - lead), to = jmin (clock + len, at);
            if (from < to)
            {
                if (s.leadRow != s.queued || s.leadAt != s.queuedAt)
                {
                    s.leadRow = s.queued;
                    s.leadAt = s.queuedAt;
                    s.leadStart = from > at - lead ? from : from - kSessionFade;
                }
                rt.leadRow = s.queued;
                rt.leadFrom = (int) (from - clock);
                rt.leadCount = (int) (to - from);
                rt.leadElapsed = from - (s.epoch != kNoEpoch ? s.epoch : at);
                rt.leadSince = (int) jmin ((int64) kSessionFade, from - s.leadStart);
            }
        }
        auto startTail = [&] (int64 at)
        {
            if (const auto* sl = slotAt (s.playing); sl != nullptr ? ! sl->midi : rt.ring != nullptr && s.playing >= 0)   // (a loop that was cleared)
            {
                const int from = sampleAt (at);
                s.tailRow = s.playing;
                s.tailElapsed = clock + from - s.launchedSample;
                s.tailLeft = kSessionFade;
                s.tailLaunch = s.launchedAt;
                retireVoice (s.tailVoice);
                std::swap (s.tailVoice, s.voice);
                rt.tailFrom = from;
                rt.tailRow = s.tailRow;
                rt.tailElapsed = s.tailElapsed;
                rt.tailDone = 0;
                rt.tailCount = jmin (kSessionFade, len - from);
            }
        };
        bool flushNext = s.needFlush;
        s.needFlush = false;
        auto stopPlaying = [&] (int64 at)
        {
            if (s.playing >= 0)
            {
                startTail (at);
                flushNext = true;
            }
            s.playing = -1;
            s.followAt = -1;
            s.followSample = -1;
            s.awaitingClip = false;
            retireVoice (s.voice);
        };
        if (s.stopNow)
        {
            s.stopNow = false;
            stopPlaying (start);
        }
        auto endRecording = [&] (int64 at, bool loops)
        {
            if (s.take == nullptr || s.recStart < 0 || s.recStopAt >= 0)
                return;
            stopSlotRecording (g, s, clock + sampleAt (at), at);
            s.take->loops = loops;
            if (loops)
            {
                s.playing = s.recRow;
                s.launchedAt = at;
                s.launchedSample = clock + sampleAt (at);
                s.followAt = -1;
                s.followSample = -1;
                s.awaitingClip = true;   // the take becomes the slot's clip a moment later
            }
        };
        // When its follow action is due, counting from `at` (and that sample).
        auto setFollow = [&] (const RenderSlot& sl, int64 at, int64 sample)
        {
            s.followSample = sl.followAfter > 0 && sl.followsAtEnd ? sample + sl.followAfter : -1;
            s.followAt = sl.followAfter <= 0 ? -1 : sl.followsAtEnd ? unitAt (s.followSample) : at + sl.followAfter;
        };
        auto startClip = [&] (int row, int64 at)
        {
            const auto* sl = slotAt (row);
            if (sl == nullptr)
            {
                stopPlaying (at);
                return;
            }
            if (s.playing >= 0)
                startTail (at);
            flushNext = true;
            retireVoice (s.voice);
            s.playing = row;
            s.launchedAt = at;
            s.launchedSample = clock + sampleAt (at);
            s.awaitingClip = false;
            s.overriding = true;
            s.fadeInAt = -1;
            s.prevLeft = 0;
            if (rt.isLoop (row))
            {
                const bool led = s.leadRow == row && s.leadAt == at;
                if (! led)
                    s.fadeInAt = s.launchedSample;
                else if (sl->looped != nullptr)
                    for (auto& l : sl->looped->layers)   // going over the seam: it's cut into, so it fades in
                        if ((double) l.window.last() > l.length)
                            l.rtGain = 0.0f;
                if (s.epoch != kNoEpoch)
                {
                    if (! g.inBeats)   // (then it goes by the sample)
                        s.launchedAt = s.epoch;
                    s.launchedSample = s.epoch;
                }
            }
            s.epoch = kNoEpoch;
            s.leadRow = -1;
            setFollow (*sl, at, s.launchedSample);
            if (sl->live && rt.live != nullptr)
            {
                if (s.upVoice != nullptr && s.upRow == row && s.upAt == at)
                {
                    s.voice = s.upVoice;   // got ready for this
                    s.upVoice = nullptr;
                }
                else if (s.voice = rt.live->take (sl->source.key, g.map.bpmAt (SessionTime::beats (at - g.time.offset))); s.voice != nullptr && s.voice->started)
                    s.voice->moveTo (s.launchedSample);
            }
        };
        auto filledRow = [&] (int from, int step) -> int
        {
            const int n = (int) rt.slots.size();
            for (int k = 1; k <= n; ++k)
            {
                const int r = ((from + step * k) % n + n) % n;
                if (rt.slotAt (r) != nullptr)
                    return r;
            }
            return -1;
        };
        // What a follow action comes to (-1: a slot that isn't there).
        auto rollFollow = [&] (const RenderSlot& sl, Random& dice, FollowAction& action) -> int
        {
            const bool useA = sl.chanceA >= 100 || (sl.chanceA > 0 && dice.nextInt (100) < sl.chanceA);
            action = useA ? sl.actionA : sl.actionB;
            const int target = useA ? sl.targetA : sl.targetB;
            const int n = (int) rt.slots.size();
            int row = -1;
            switch (action)
            {
                case FollowAction::none:
                case FollowAction::stop:     break;
                case FollowAction::again:    row = s.playing; break;
                case FollowAction::next:     row = filledRow (s.playing, 1); break;
                case FollowAction::previous: row = filledRow (s.playing, -1); break;
                case FollowAction::first:    row = filledRow (n - 1, 1); break;
                case FollowAction::last:     row = filledRow (0, -1); break;
                case FollowAction::clip:     row = target >= 0 && target < n ? target : -1; break;
            }
            return row;
        };
        auto follow = [&] (int64 at)
        {
            const auto* sl = slotAt (s.playing);
            if (sl == nullptr)
            {
                s.followAt = -1;
                s.followSample = -1;
                return;
            }
            auto action = FollowAction::none;
            const int row = rollFollow (*sl, s.dice, action);
            // None rolls again next time. (With no follow action there is no next time: a wait of 0
            // samples would go round here for ever.)
            if (action == FollowAction::none)
                setFollow (*sl, at, clock + sampleAt (at));
            else if (action == FollowAction::stop)
                stopPlaying (at);
            else
                startClip (row, at);
        };
        auto addSegment = [&] (int64 from, int64 to, bool flush)
        {
            auto& seg = rt.segs[(size_t) rt.numSegs];
            seg.from = sampleAt (from);
            seg.to = sampleAt (to);
            seg.row = s.awaitingClip ? -1 : s.playing;
            seg.elapsed = from - s.launchedAt;
            seg.arrangement = ! s.overriding;
            seg.flush = flush;
            seg.start = from;
            seg.end = to;
            seg.launchedAt = s.launchedAt;
            seg.elapsedSamples = clock + seg.from - s.launchedSample;
            if (const auto* sl = slotAt (seg.row); sl != nullptr && sl->live && s.voice == nullptr && rt.live != nullptr)
            {
                // It was already playing when the song got its tempo changes.
                s.voice = rt.live->take (0, 0.0);
            }
            seg.voice = s.voice;
        };

        if (s.playing >= 0 && s.followSample >= 0)
            s.followAt = unitAt (s.followSample);
        int64 t = start;
        while (true)
        {
            // The next thing that happens, from t.
            int64 next = end;
            int which = 0;   // 1 queued launch, 2 follow action, 3 the clip's end, 4 the recording's end
            if (s.queued != -1 && jmax (s.queuedAt, t) < next)
            {
                next = jmax (s.queuedAt, t);
                which = 1;
            }
            if (s.playing >= 0 && s.followAt >= 0 && jmax (s.followAt, t) < next)
            {
                next = jmax (s.followAt, t);
                which = 2;
            }
            if (const auto* sl = slotAt (s.playing); sl != nullptr && ! sl->loop && s.followAt < 0)
                if (const int64 over = jmax (sl->timed ? unitAt (s.launchedSample + sl->length) : s.launchedAt + sl->length, t); over < next)
                {
                    next = over;
                    which = 3;
                }

            if (next > t)
            {
                addSegment (t, next, flushNext);
                flushNext = false;
                if (rt.numSegs < kMaxSegments - 1)
                    ++rt.numSegs;
                t = next;
            }
            if (which == 0 || t >= end)
                break;

            if (which == 1)
            {
                const int row = s.queued;
                s.queued = -1;
                if (row == kQueuedStop)
                {
                    endRecording (t, false);
                    stopPlaying (t);
                }
                else if (s.queuedRecord)
                {
                    s.queuedRecord = false;
                    stopPlaying (t);
                    s.overriding = true;
                    s.recStart = clock + sampleAt (t);
                    s.recStartUnit = t;
                    if (s.take != nullptr)
                        s.take->state = SlotTake::recording;
                }
                else if (s.take != nullptr && row == s.recRow && s.recStart >= 0 && s.recStopAt < 0)
                {
                    endRecording (t, true);
                    flushNext = true;
                }
                else
                {
                    endRecording (t, false);
                    startClip (row, t);
                }
            }
            else if (which == 2)
                follow (t);
            else if (which == 3)
                stopPlaying (t);
            // the segment just ended always gets a successor that starts here
            if (rt.numSegs >= kMaxSegments - 1)
            {
                // Too much in one chunk (tiny clips): play the rest as it is now.
                addSegment (t, end, flushNext);
                ++rt.numSegs;
                flushNext = false;
                t = end;
                break;
            }
        }
        if (rt.numSegs == 0)
        {
            addSegment (start, end, flushNext);
            ++rt.numSegs;
        }
        else if (flushNext)
            s.needFlush = true;   // an event right at the chunk's end: its note-offs come first next time

        // A fade-out carrying on from the last chunk (one that started in this chunk is set up).
        if (rt.tailCount == 0 && s.tailLeft > 0 && s.tailRow >= 0)
        {
            rt.tailFrom = 0;
            rt.tailRow = s.tailRow;
            rt.tailDone = kSessionFade - s.tailLeft;
            rt.tailElapsed = s.tailElapsed + rt.tailDone;
            rt.tailCount = jmin (s.tailLeft, len);
        }
        rt.tailVoice = s.tailVoice;
        rt.tailLaunch = s.tailLaunch;
        if (rt.tailCount > 0)
            s.tailLeft = jmax (0, s.tailLeft - rt.tailCount);
        else if (s.tailLeft > 0 && rt.tailFrom >= 0)
            s.tailLeft = 0;

        // The arrangement's gain at the end of the chunk (arrangementAudio ramps it the same way).
        rt.arrGainStart = s.arrGain;
        {
            float gain = s.arrGain;
            for (int i = 0; i < rt.numSegs; ++i)
            {
                const auto& seg = rt.segs[(size_t) i];
                const float target = seg.arrangement ? 1.0f : 0.0f;
                const float step = (float) (seg.to - seg.from) / (float) kSessionFade;
                gain = target > gain ? jmin (target, gain + step) : jmax (target, gain - step);
            }
            s.arrGain = gain;
        }

        // A launch that's coming up, of a clip that's stretched as it plays: which, and when.
        if (rt.live != nullptr)
        {
            int row = s.queued >= 0 && ! s.queuedRecord ? s.queued : -1;
            int64 at = s.queuedAt;
            if (s.playing >= 0 && s.followAt >= 0 && (s.queued == -1 || s.followAt < s.queuedAt))
                if (const auto* sl = slotAt (s.playing))
                {
                    auto dice = s.dice;   // the roll it will get
                    auto action = FollowAction::none;
                    row = rollFollow (*sl, dice, action);
                    at = s.followSample < 0 ? s.followAt
                         : s.followSample - clock < (int64) g.sampleRate ? g.time.tickAt (s.followSample) : std::numeric_limits<int64>::max();
                }
            if (const auto* sl = slotAt (row); sl != nullptr && sl->live && at != std::numeric_limits<int64>::max()
                                               && g.time.clockAt (at) - clock < (int64) g.sampleRate)
            {
                rt.liveRow = row;
                rt.liveAt = at;
            }
            if (s.upVoice != nullptr && (s.upRow != rt.liveRow || s.upAt != rt.liveAt))
                retireVoice (s.upVoice);   // it isn't happening after all
            if (rt.liveRow >= 0 && s.upVoice == nullptr)
            {
                s.upVoice = rt.live->take (0, 0.0);
                s.upRow = rt.liveRow;
                s.upAt = rt.liveAt;
            }
            // A scene starts many: one a chunk, while there's time.
            if (s.upVoice != nullptr && ! s.upVoice->started && ++voicesStarting > 1 && g.time.clockAt (s.upAt) - clock > 4096)
                rt.liveRow = -1;
        }

        // The slot recording's samples in this chunk.
        if (s.take != nullptr && s.recStart >= 0)
        {
            const int64 recEnd = s.recStopAt >= 0 ? s.recStopAt + s.take->offset : clock + len;
            rt.recFrom = (int) jlimit ((int64) 0, (int64) len, s.recStart - clock);
            rt.recTo = (int) jlimit ((int64) 0, (int64) len, recEnd - clock);
            rt.recTake = s.take;
            if (s.recStopAt >= 0 && clock + len >= recEnd)
            {
                // Recorded through the latency after the stop: it's finished.
                s.take->startClock = s.recStart;
                s.take->stopClock = s.recStopAt;
                s.take->state.store (SlotTake::done, std::memory_order_release);
                s.take = nullptr;
                s.recStart = s.recStopAt = -1;
                s.recRow = -1;
            }
        }
    }

    // Recording: what each track played goes into the launch log.
    if (rolling && recordSession != nullptr && recordSession->launches != nullptr && recording.load (std::memory_order_relaxed))
        logLaunches (g, *recordSession->launches, pos, len);

    if (rolling)
    {
        sessionClock += len;
        sessionTick = sessionTickEnd;
    }

    // What each track is doing, for the UI and control surfaces.
    for (size_t i = 0; i < g.tracks.size() && i < (size_t) kMaxSessionTracks; ++i)
    {
        const auto& s = g.tracks[i].session;
        auto& cell = sessionCells[(size_t) i];
        cell.playing.store (s.playing, std::memory_order_relaxed);
        int queued = s.queued >= 0 ? s.queued : -1;
        bool queuedRecord = s.queuedRecord;
        // Launched during a count-in: waiting for the downbeat.
        for (int k = 0; k < sessionPendingCount; ++k)
        {
            const auto& c = sessionPending[(size_t) k];
            if (c.type != cmdLaunchScene && c.trackId != g.tracks[i].track->id)
                continue;
            const auto& slots = g.tracks[i].slots;
            const bool filled = c.type != cmdStopTrack && c.row >= 0 && c.row < (int) slots.size() && slots[(size_t) c.row].filled;
            queuedRecord = ! filled && c.take != nullptr;
            queued = filled || queuedRecord ? c.row : -1;
        }
        cell.queued.store (queued, std::memory_order_relaxed);
        cell.stopQueued.store (s.queued == kQueuedStop, std::memory_order_relaxed);
        cell.recordQueued.store (queuedRecord, std::memory_order_relaxed);
        cell.recording.store (s.take != nullptr && s.recStart >= 0 && s.recStopAt < 0 ? s.recRow : -1, std::memory_order_relaxed);
        cell.overriding.store (s.overriding, std::memory_order_relaxed);
        double beats = 0.0;
        if (const auto* playing_ = g.tracks[i].slotAt (s.playing); playing_ != nullptr && g.samplesPerBeat > 0.0)
        {
            const auto& sl = *playing_;
            const int64 elapsed = jmax ((int64) 0, sl.timed ? sessionClock - s.launchedSample : (g.inBeats ? sessionTick : sessionClock) - s.launchedAt);
            beats = (double) (sl.loop ? elapsed % jmax ((int64) 1, sl.length) : jmin (elapsed, sl.length)) / (sl.timed ? sl.lengthPerBeat : g.unitsPerBeat);
        }
        cell.beats.store (beats, std::memory_order_relaxed);
    }
}

// Recording what you launch: after advanceSession has cut the chunk into segments, every change in
// what a track plays (a launch, a stop, a follow action, Back to Arrangement) is logged at its song
// sample. Tracks recording a take of their own are left out: they record their input instead.
void Engine::logLaunches (RenderGraph& g, LaunchLog& log, int64 pos, int len)
{
    auto add = [&log] (const LaunchLog::Entry& e)
    {
        if (log.count < log.entries.size())
            log.entries[log.count++] = e;
        else
            log.overflow = true;
    };
    if (log.expectedPos >= 0 && pos != log.expectedPos)
    {
        // The playhead jumped (a seek while recording): everything ends where it was, and what's
        // playing starts again from here.
        LaunchLog::Entry cut;
        cut.at = log.expectedPos;
        add (cut);
        ++log.gen;
    }
    log.expectedPos = pos + len;
    if (log.startPos < 0)
        log.startPos = pos;

    for (auto& rt : g.tracks)
    {
        if (! rt.track->holdsClips())
            continue;
        const bool armed = rt.track->arm.load (std::memory_order_relaxed);
        log.anyArmed = log.anyArmed || armed;
        auto& s = rt.session;
        if (s.logGen != log.gen)
        {
            // Not in this log yet: as far as it knows, the track plays its arrangement.
            s.logGen = log.gen;
            s.logRow = -1;
            s.logOverriding = false;
            s.logLaunch = 0;
            s.logArmed = false;
        }
        // (When the tempo changes, `launchedAt` tells launches apart by the song's ticks.)
        auto note = [&] (int row, bool overriding, int64 at, int64 launchedAt, int64 launchedSample)
        {
            if (rt.slotAt (row) == nullptr)
            {
                row = -1;
                launchedAt = 0;
            }
            if (row == s.logRow && overriding == s.logOverriding && launchedAt == s.logLaunch && armed == s.logArmed)
                return;
            s.logArmed = armed;
            s.logRow = row;
            s.logOverriding = overriding;
            s.logLaunch = launchedAt;
            LaunchLog::Entry e;
            e.trackId = rt.track->id;
            e.scene = row >= 0 && row < (int) g.sceneTags.size() ? g.sceneTags[(size_t) row] : 0;
            e.at = at;
            e.launchedAt = launchedSample;
            e.launchedBeat = g.inBeats ? SessionTime::beats (launchedAt) : 0.0;
            e.playing = row >= 0;
            e.overriding = overriding;
            e.armed = armed;
            add (e);
        };
        if (rt.numSegs == 0)
            note (-1, false, pos, 0, 0);
        for (int i = 0; i < rt.numSegs; ++i)
        {
            const auto& seg = rt.segs[(size_t) i];
            if (seg.to > seg.from || i == 0)
                note (seg.row, ! seg.arrangement, pos + seg.from, g.inBeats ? seg.launchedAt - g.time.offset : pos + seg.from - seg.elapsed,
                      pos + seg.from - seg.elapsedSamples);
        }
    }
}

// The arrangement's clips on a track that's in the session: they play where its segments say,
// with a short fade where it's silenced or comes back.
void Engine::arrangementAudio (RenderGraph& g, RenderTrack& rt, int64 pos, int len)
{
    bool anyOn = false;
    for (int i = 0; i < rt.numSegs; ++i)
        anyOn = anyOn || rt.segs[(size_t) i].arrangement;
    float gain = rt.arrGainStart;
    if (! anyOn && gain <= 0.0f)
        return;   // silent all chunk

    renderClips (g, rt, pos, len);
    float* l = rt.buffer.getWritePointer (0);
    float* r = rt.buffer.getWritePointer (1);
    const float step = 1.0f / (float) kSessionFade;
    for (int i = 0; i < rt.numSegs; ++i)
    {
        const auto& seg = rt.segs[(size_t) i];
        const float target = seg.arrangement ? 1.0f : 0.0f;
        for (int n = seg.from; n < seg.to; ++n)
        {
            gain = target > gain ? jmin (target, gain + step) : jmax (target, gain - step);
            l[n] *= gain;
            r[n] *= gain;
        }
    }
}

void Engine::arrangementMidi (RenderTrack& rt, int64 pos, int len)
{
    auto& s = rt.session;
    const uint8 chan = (uint8) (rt.midiChannel - 1);
    auto& ev = rt.midiEvents;
    auto it = std::lower_bound (ev.begin(), ev.end(), pos, [] (const RenderMidi& e, int64 p) { return e.sample < p; });
    int seg = 0;
    bool flushedHere = false;
    for (int i = 0; i < rt.numSegs; ++i)
        if (! rt.segs[(size_t) i].arrangement && s.arrHeld.any())
        {
            // Silenced from here: its held notes end now.
            const int at = rt.segs[(size_t) i].from;
            for (int p = 0; p < 128; ++p)
                if (s.arrHeld[(size_t) p])
                {
                    const uint8 off[3] { (uint8) (0x80 | chan), (uint8) p, 0 };
                    rt.midi.addEvent (off, 3, at);
                }
            s.arrHeld.reset();
            flushedHere = true;
            break;
        }
    ignoreUnused (flushedHere);
    for (; it != ev.end() && it->sample < pos + len; ++it)
    {
        const int at = (int) (it->sample - pos);
        while (seg < rt.numSegs - 1 && at >= rt.segs[(size_t) seg].to)
            ++seg;
        const bool on = rt.numSegs == 0 || rt.segs[(size_t) seg].arrangement;
        const int type = it->data[0] & 0xf0;
        if (! on)
            continue;   // (its held notes were ended where it went silent)
        if (it->pair >= 0)
        {
            auto& skip = rt.skipped[(size_t) it->pair];
            if (type == 0x90)
                skip = rt.chanceDice.nextFloat() >= it->chance ? 1 : 0;
            if (skip != 0)
                continue;
        }
        if (type == 0x90 && it->data[2] > 0)       s.arrHeld.set (it->data[1] & 0x7f);
        else if (type == 0x80 || type == 0x90)
        {
            if (! s.arrHeld[(size_t) (it->data[1] & 0x7f)])
                continue;   // a note that began while it was silent: it never played, so nothing ends
            s.arrHeld.reset (it->data[1] & 0x7f);
        }
        rt.midi.addEvent (it->data, it->size, at);
    }
}

namespace
{
    void flushHeld (std::bitset<128>& held, MidiBuffer& midi, int channel, int at)
    {
        for (int p = 0; p < 128; ++p)
            if (held[(size_t) p])
            {
                const uint8 off[3] { (uint8) (0x80 | (channel - 1)), (uint8) p, 0 };
                midi.addEvent (off, 3, at);
            }
        held.reset();
    }
}

namespace
{
    /** One of a launch clip's notes (or other events), at a sample of the chunk. */
    void playSlotEvent (RenderTrack& rt, RenderSlot& slot, const RenderMidi& e, int at)
    {
        auto& held = rt.session.held;
        const int type = e.data[0] & 0xf0;
        if (e.pair >= 0)
        {
            auto& skip = slot.skipped[(size_t) e.pair];
            if (type == 0x90)
                skip = rt.chanceDice.nextFloat() >= e.chance ? 1 : 0;
            if (skip != 0)
                return;
        }
        if (type == 0x90 && e.data[2] > 0)      held.set (e.data[1] & 0x7f);
        else if (type == 0x80 || type == 0x90)  held.reset (e.data[1] & 0x7f);
        rt.midi.addEvent (e.data, e.size, at);
    }
}

/** sessionMidi when the tempo changes: everything in it is in ticks, and each note goes to the
    sample its tick falls on. */
void Engine::sessionMidiInBeats (const RenderGraph& g, RenderTrack& rt, int len)
{
    auto& s = rt.session;
    for (int i = 0; i < rt.numSegs; ++i)
    {
        const auto& seg = rt.segs[(size_t) i];
        if (seg.flush)
            flushHeld (s.held, rt.midi, rt.midiChannel, jmin (seg.from, len - 1));
        if (seg.row < 0 || seg.row >= (int) rt.slots.size() || ! rt.slots[(size_t) seg.row].filled)
            continue;
        auto& slot = rt.slots[(size_t) seg.row];
        const int64 L = slot.length;
        int64 t = seg.start;
        auto sampleAt = [&] (int64 tick) { return (int) jlimit ((int64) seg.from, (int64) jmax (seg.from, jmin (seg.to, len) - 1), g.time.clockAt (tick) - rt.chunkClock); };
        while (t < seg.end)
        {
            const int64 elapsed = t - seg.launchedAt, phase = slot.loop ? elapsed % L : elapsed;
            if (phase >= L)
                break;
            if (phase == 0)
                flushHeld (s.held, rt.midi, rt.midiChannel, sampleAt (t));
            const int64 count = jmin (seg.end - t, L - phase);
            auto& ev = slot.events;
            auto it = std::lower_bound (ev.begin(), ev.end(), phase, [] (const RenderMidi& e, int64 p) { return e.sample < p; });
            for (; it != ev.end() && it->sample < phase + count; ++it)
                playSlotEvent (rt, slot, *it, sampleAt (t + it->sample - phase));
            t += count;
            if (! slot.loop && t - seg.launchedAt >= L)
            {
                if (t < seg.end)
                    flushHeld (s.held, rt.midi, rt.midiChannel, sampleAt (t));
                else
                    s.needFlush = true;
            }
        }
    }
}

void Engine::sessionMidi (const RenderGraph& g, RenderTrack& rt, int len)
{
    if (g.inBeats)
    {
        sessionMidiInBeats (g, rt, len);
        return;
    }
    auto& s = rt.session;
    for (int i = 0; i < rt.numSegs; ++i)
    {
        const auto& seg = rt.segs[(size_t) i];
        if (seg.flush)
            flushHeld (s.held, rt.midi, rt.midiChannel, seg.from);
        if (seg.row < 0 || seg.row >= (int) rt.slots.size() || ! rt.slots[(size_t) seg.row].filled)
            continue;
        auto& slot = rt.slots[(size_t) seg.row];
        const int64 L = slot.length;
        int n = seg.from;
        int64 elapsed = seg.elapsed;
        while (n < seg.to)
        {
            int64 phase = slot.loop ? elapsed % L : elapsed;
            if (phase >= L)
                break;   // played once and doesn't loop: silent until its follow action
            if (phase == 0)
                flushHeld (s.held, rt.midi, rt.midiChannel, n);   // a new pass: the last one's notes end
            const int count = (int) jmin ((int64) (seg.to - n), L - phase);
            auto& ev = slot.events;
            auto it = std::lower_bound (ev.begin(), ev.end(), phase, [] (const RenderMidi& e, int64 p) { return e.sample < p; });
            for (; it != ev.end() && it->sample < phase + count; ++it)
                playSlotEvent (rt, slot, *it, n + (int) (it->sample - phase));
            n += count;
            elapsed += count;
            if (! slot.loop && elapsed >= L)
            {
                // Its end: its notes end there (at the next chunk's start when that's where it is).
                if (n < len)
                    flushHeld (s.held, rt.midi, rt.midiChannel, n);
                else
                    s.needFlush = true;
            }
        }
    }
}

namespace
{
    /** Adds `count` samples of a launch clip's audio into `out` at `dst`, from `elapsed` samples
        after its launch, with the fade-in after a launch, the fade-out at the end of a clip that
        doesn't loop, and an extra fade-out (fadeFrom >= 0: a switch, fadeFrom samples ago). */
    void addSlotAudio (const RenderSlot& slot, AudioBuffer<float>& out, AudioBuffer<float>& scratch, int dst, int count,
                       int64 elapsed, int fadeFrom)
    {
        const AudioFileSource* source = slot.audio.source.get();
        if (slot.audio.stretched != nullptr)
            source = slot.audio.stretched->isReady() ? slot.audio.stretched->audio.get() : nullptr;
        if (source == nullptr)
            return;
        const int64 L = slot.length;
        const int64 fade = jmin ((int64) kSessionFade, L / 2);
        float* tmp[2] = { scratch.getWritePointer (0), scratch.getWritePointer (1) };
        int done = 0;
        while (done < count)
        {
            const int64 e = elapsed + done;
            const int64 phase = slot.loop ? e % L : e;
            if (phase >= L)
                break;
            const int n = (int) jmin ((int64) (count - done), L - phase);
            const int64 src = slot.audio.sourceOffset + phase;
            if (src < source->lengthInSamples)
            {
                const int numCh = jmin (2, source->numChannels);
                source->reader->read (tmp, numCh, src, n);
                if (numCh == 1)
                    FloatVectorOperations::copy (tmp[1], tmp[0], n);
                for (int i = 0; i < n; ++i)
                {
                    const int64 ei = e + i, ph = phase + i;
                    float gain = 1.0f;
                    if (fade > 0 && ei < fade)                        gain = (float) ei / (float) fade;          // launched
                    if (fade > 0 && ! slot.loop && L - ph < fade)     gain = jmin (gain, (float) (L - ph) / (float) fade);   // its end
                    if (fadeFrom >= 0)                                gain *= jmax (0.0f, 1.0f - (float) (fadeFrom + done + i) / (float) kSessionFade);
                    tmp[0][i] *= gain;
                    tmp[1][i] *= gain;
                }
                out.addFrom (0, dst + done, tmp[0], n, slot.audio.gain);
                out.addFrom (1, dst + done, tmp[1], n, slot.audio.gain);
            }
            done += n;
        }
    }
}

namespace
{
    /** The same for a clip that's stretched as it plays: from session sample `clock`. `endsAt` is
        the session sample it's over at (never, if it loops). */
    void addLiveAudio (const RenderGraph& g, const RenderSlot& slot, LiveVoice& voice, int64 launchTick, AudioBuffer<float>& out,
                       AudioBuffer<float>& scratch, int dst, int count, int64 clock, int64 elapsed, int fadeFrom)
    {
        const LiveVoice::Path path { &g.time, launchTick, slot.source.perBeat };
        if (! voice.started)
        {
            // Nobody saw it coming: all at once. It costs about a millisecond.
            startLiveVoice (g, slot, voice, launchTick, clock);
            while (! voice.isReady())
                voice.run (slot.source, path);
        }
        float* tmp[2] = { scratch.getWritePointer (0), scratch.getWritePointer (1) };
        voice.read (slot.source, path, clock, tmp[0], tmp[1], count);
        const int64 endsAt = slot.loop ? std::numeric_limits<int64>::max() : g.time.clockAt (launchTick + slot.length);
        for (int i = 0; i < count; ++i)
        {
            const int64 e = elapsed + i, left = endsAt - (clock + i);
            float gain = 1.0f;
            if (e < kSessionFade)       gain = (float) jmax ((int64) 0, e) / (float) kSessionFade;
            if (left < kSessionFade)    gain = jmin (gain, (float) jmax ((int64) 0, left) / (float) kSessionFade);
            if (fadeFrom >= 0)          gain *= jmax (0.0f, 1.0f - (float) (fadeFrom + i) / (float) kSessionFade);
            tmp[0][i] *= gain;
            tmp[1][i] *= gain;
        }
        out.addFrom (0, dst, tmp[0], count, slot.audio.gain);
        out.addFrom (1, dst, tmp[1], count, slot.audio.gain);
    }
}

/** A launch that's on its way, of a clip that's stretched as it plays: its voice gets going now, a
    few pieces a block, so there's nothing left to do when it starts. (What it plays is the same
    whenever this happens.) */
void Engine::prepareLiveLaunch (const RenderGraph& g, RenderTrack& rt, int len)
{
    auto* voice = rt.session.upVoice;
    if (rt.liveRow < 0 || voice == nullptr)
        return;
    const auto& slot = rt.slots[(size_t) rt.liveRow];
    const LiveVoice::Path path { &g.time, rt.liveAt, slot.source.perBeat };
    if (! voice->started)
        startLiveVoice (g, slot, *voice, rt.liveAt, g.time.clockAt (rt.liveAt));
    // Twice as fast as it plays, or as fast as it has to be.
    const auto left = jmax ((int64) 1, g.time.clockAt (rt.liveAt) - g.time.clock - len);
    const auto budget = (int64) len * jmax ((int64) 2, voice->toDo() / left + 1);
    for (int64 done = 0; done < budget && ! voice->isReady(); done += LiveVoice::kPiece)
        voice->run (slot.source, path);
}

void Engine::sessionAudio (const RenderGraph& g, RenderTrack& rt, int len)
{
    for (int i = 0; i < rt.numSegs; ++i)
    {
        const auto& seg = rt.segs[(size_t) i];
        if (rt.slotAt (seg.row) == nullptr || seg.to <= seg.from)
            continue;
        if (rt.isLoop (seg.row))
        {
            const auto& s = rt.session;
            const auto since = s.fadeInAt >= 0 ? rt.chunkClock + seg.from - s.fadeInAt : (int64) kSessionFade;
            loopAudio (rt, seg.row, seg.elapsedSamples, seg.from, seg.to - seg.from, false, false, (int) jlimit ((int64) 0, (int64) kSessionFade, since), -1);
            continue;
        }
        const auto& slot = rt.slots[(size_t) seg.row];
        if (! slot.live)
            addSlotAudio (slot, rt.buffer, rt.scratch, seg.from, seg.to - seg.from, seg.elapsedSamples, -1);
        else if (seg.voice != nullptr)
            addLiveAudio (g, slot, *seg.voice, seg.launchedAt, rt.buffer, rt.scratch, seg.from, seg.to - seg.from,
                          rt.chunkClock + seg.from, seg.elapsedSamples, -1);
    }
    if (rt.leadCount > 0 && rt.isLoop (rt.leadRow))
        loopAudio (rt, rt.leadRow, rt.leadElapsed, rt.leadFrom, rt.leadCount, true, false, rt.leadSince, -1);
    if (rt.tailCount > 0 && rt.ring != nullptr && rt.tailRow >= 0 && rt.tailRow < (int) rt.slots.size()
        && (rt.slots[(size_t) rt.tailRow].looped != nullptr || ! rt.slots[(size_t) rt.tailRow].filled))
        loopAudio (rt, rt.tailRow, rt.tailElapsed, rt.tailFrom, jmin (rt.tailCount, len - rt.tailFrom), false, true, kSessionFade, rt.tailDone);
    else if (rt.tailCount > 0 && rt.tailRow >= 0 && rt.tailRow < (int) rt.slots.size() && rt.slots[(size_t) rt.tailRow].filled)
    {
        const auto& slot = rt.slots[(size_t) rt.tailRow];
        const int count = jmin (rt.tailCount, len - rt.tailFrom);
        if (! slot.live)
            addSlotAudio (slot, rt.buffer, rt.scratch, rt.tailFrom, count, rt.tailElapsed, rt.tailDone);
        else if (rt.tailVoice != nullptr && rt.tailVoice->started)
            addLiveAudio (g, slot, *rt.tailVoice, rt.tailLaunch, rt.buffer, rt.scratch, rt.tailFrom, count,
                          rt.chunkClock + rt.tailFrom, rt.tailElapsed, rt.tailDone);
    }
    if (rt.live != nullptr)
        prepareLiveLaunch (g, rt, len);
}

std::unique_ptr<SlotTake> Engine::makeSlotTake (Track& t, int row)
{
    if (edit == nullptr || graph == nullptr || deviceRate.load() <= 0.0 || row < 0 || row >= (int) edit->scenes.size())
        return {};
    edit->ensureWorkDir();
    const double sr = deviceRate.load();
    auto take = std::make_unique<SlotTake>();
    take->track = edit->findTrack (t.id);
    take->sceneUid = edit->scenes[(size_t) row].uid;
    const int midiOffset = outputLatency + graphLatency;

    if (t.isAudio())
    {
        take->audio = true;
        auto& rec = take->rec;
        rec.track = take->track;
        if (t.input.isTrack())
        {
            int srcLatency = 0;
            {
                const ScopedLock sl (graphLock);
                if (graph != nullptr)
                    for (auto& rt : graph->tracks)
                        if (rt.track->id == t.input.track)
                            srcLatency = rt.latency;
            }
            rec.stereo = true;
            take->offset = midiOffset + srcLatency;
        }
        else
        {
            if (t.input.channel < 0 || t.input.channel >= numDeviceInputs)
            {
                status (missingInput (t) + ", so it can't record into the slot. Pick another input on the track.");
                return {};
            }
            rec.channel = t.input.channel;
            rec.stereo = t.input.stereo && t.input.channel + 1 < numDeviceInputs;
            take->offset = getRecordOffsetSamples();
        }
        rec.offset = (int) take->offset;
        if (! rec.open (edit->getAudioDir().getNonexistentChildFile (File::createLegalFileName (t.name) + " " + edit->sceneName (row), ".wav", false),
                        sr, diskThread))
        {
            status (cantWrite (rec.file) + " So nothing can be recorded there.");
            return {};
        }
    }
    else
    {
        auto& m = take->midi;
        m.track = take->track;
        m.events.reserve (200000);
        take->offset = midiOffset;   // played: you play to what you hear
        const ScopedLock sl (graphLock);
        if (graph != nullptr)
            for (auto& rt : graph->tracks)
                if (rt.track.get() == &t && rt.inputTrack >= 0 && graph->tracks[(size_t) rt.inputTrack].recordGenerated)
                    take->offset = 0;   // another track's generator: in step with the playhead
        m.offset = take->offset;
    }
    return take;
}

int Engine::finishSlotRecordings()
{
    int added = 0;
    for (auto it = slotTakes.begin(); it != slotTakes.end();)
    {
        auto& take = **it;
        const int state = take.state.load (std::memory_order_acquire);
        if (state != SlotTake::done && state != SlotTake::cancelled)
        {
            ++it;
            continue;
        }
        if (take.audio && take.rec.writer != nullptr)
            take.rec.close();

        bool used = false;
        if (state == SlotTake::done && edit != nullptr && take.track != nullptr && edit->findTrack (take.track->id) == take.track)
        {
            const int row = edit->sceneIndex (take.sceneUid);
            // Audio plays at its own speed, so its length counts at the song's single tempo; notes
            // are where they were played on the beat.
            const double spb = take.audio ? edit->slotSamplesPerBeat ({}, positionMap.getSampleRate()) : positionMap.startSamplesPerBeat();
            int64 length = take.stopClock - take.startClock;
            if (take.audio && take.rec.disk->failed)
                length = jmin (length, take.rec.numSamples - take.offset);   // the disk filled up: what there is
            if (row >= 0 && length > 0 && edit->slotClip (*take.track, row) == nullptr)
            {
                Clip c;
                c.length = take.inBeats && ! take.audio ? jmax (0.01, take.beats) : (double) length / spb;
                c.name = take.track->name;
                if (take.audio)
                {
                    c.kind = ClipKind::audio;
                    c.file = take.rec.file;
                    c.name = take.rec.file.getFileNameWithoutExtension();
                    c.sourceOffset = take.offset;
                }
                else
                {
                    c.kind = ClipKind::midi;
                    // Pair note-ons with note-offs, as finishRecording does.
                    struct Open { double start = -1.0; float velocity = 0.0f; };
                    std::vector<std::array<Open, 128>> open (16);
                    auto toBeat = [&] (const MidiTake::Event& e)
                    {
                        return jlimit (0.0, c.length, take.inBeats ? e.beat : (double) (e.sample - take.offset - take.startClock) / spb);
                    };
                    for (auto& e : take.midi.events)
                    {
                        const int ch = e.data[0] & 0x0f, type = e.data[0] & 0xf0;
                        const double beat = toBeat (e);
                        if (type == 0x90 && e.data[2] > 0)
                            open[(size_t) ch][e.data[1] & 0x7f] = { beat, e.data[2] / 127.0f };
                        else if (type == 0x80 || type == 0x90)
                        {
                            auto& o = open[(size_t) ch][e.data[1] & 0x7f];
                            if (o.start >= 0.0)
                            {
                                if (beat > o.start)
                                    c.notes.push_back ({ (int) (e.data[1] & 0x7f), o.start, beat - o.start, o.velocity });
                                o.start = -1.0;
                            }
                        }
                        else if (type >= 0xa0 && type <= 0xe0)
                        {
                            MidiEvent me;
                            me.beat = beat;
                            me.size = e.size;
                            std::memcpy (me.data, e.data, 3);
                            c.events.push_back (me);
                        }
                    }
                    for (int ch = 0; ch < 16; ++ch)
                        for (int p = 0; p < 128; ++p)
                            if (const auto& o = open[(size_t) ch][(size_t) p]; o.start >= 0.0 && o.start < c.length)
                                c.notes.push_back ({ p, o.start, c.length - o.start, o.velocity });
                    std::sort (c.notes.begin(), c.notes.end(), [] (auto& a, auto& b) { return a.start < b.start; });
                }
                edit->commitUndoStep();
                if (edit->setSlotClip (*take.track, row, c))
                {
                    used = true;
                    ++added;
                    edit->labelNextStep ("Recorded a launch clip in " + edit->sceneName (row) + " on \"" + take.track->name + "\"", false);
                    edit->changed();
                    edit->commitUndoStep();
                }
            }
        }
        if (! used && take.audio)
            take.rec.file.deleteFile();
        it = slotTakes.erase (it);
    }
    if (added > 0 && onRecordingFinished)
        onRecordingFinished();
    return added;
}

//==============================================================================
// Export
//==============================================================================
String Engine::exportMixName (const String& base, const Edit& edit, const std::set<int>& ids)
{
    StringArray names;
    for (auto& t : edit.tracks)
        if (ids.count (t->id) > 0 && t->holdsClips())
            names.add (t->name);

    if (names.isEmpty())
        return base;
    if (names.size() <= 3)
        return base + " - " + names.joinIntoString (" + ");
    return base + " (" + String (names.size()) + " tracks)";
}

String Engine::formatName (ExportSettings::Format f)
{
    using F = ExportSettings::Format;
    switch (f)
    {
        case F::aiff: return "aiff";
        case F::flac: return "flac";
        case F::mp3:  return "mp3";
        case F::ogg:  return "ogg";
        case F::wav:  break;
    }
    return "wav";
}

bool Engine::parseFormat (const String& name, ExportSettings::Format& out)
{
    using F = ExportSettings::Format;
    const auto n = name.trim().trimCharactersAtStart (".").toLowerCase();
    for (auto f : { F::wav, F::aiff, F::flac, F::mp3, F::ogg })
        if (n == formatName (f))
        {
            out = f;
            return true;
        }
    if (n == "aif")  { out = F::aiff; return true; }
    if (n == "wave") { out = F::wav;  return true; }
    if (n == "vorbis" || n == "ogg vorbis") { out = F::ogg; return true; }
    return false;
}

Result Engine::exportAudio (const ExportSettings& s, const std::function<bool (double)>& progress, StringArray& written)
{
    struct Output
    {
        File file;
        std::unique_ptr<AudioFormatWriter> writer;
        float peak = 0.0f;
        bool isStem = false;
    };
    std::vector<Output> outputs;
    double sr = 0.0;

    auto makeWriter = [&] (const File& f) -> std::unique_ptr<AudioFormatWriter>
    {
        f.deleteFile();
        std::unique_ptr<OutputStream> stream (f.createOutputStream());
        if (stream == nullptr)
            return {};
        using F = ExportSettings::Format;
        auto options = AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2);
        // Only WAV keeps 32-bit float; AIFF and FLAC top out at 24.
        const auto bits = s.format == F::wav ? s.bitDepth : jmin (24, s.bitDepth);
        switch (s.format)
        {
            case F::mp3:
                return makeMp3Writer (std::move (stream), sr, 2, s.kbps, f.getFileNameWithoutExtension());
            case F::ogg:
            {
                // JUCE's Vorbis qualities run 0-10 (64 to 500 kbps on average); these match the bit rates.
                const auto quality = s.kbps >= 320 ? 9 : s.kbps >= 256 ? 8 : s.kbps >= 224 ? 7
                                   : s.kbps >= 192 ? 6 : s.kbps >= 160 ? 5 : 4;
                OggVorbisAudioFormat ogg;
                return ogg.createWriterFor (stream, options.withBitsPerSample (32).withQualityOptionIndex (quality));
            }
            case F::flac:
            {
                FlacAudioFormat flac;
                return flac.createWriterFor (stream, options.withBitsPerSample (bits).withQualityOptionIndex (5));
            }
            case F::aiff:
            {
                AiffAudioFormat aiff;
                return aiff.createWriterFor (stream, options.withBitsPerSample (bits));
            }
            case F::wav:
                break;
        }
        WavAudioFormat wav;
        options = options.withBitsPerSample (bits);
        if (bits == 32)
            options = options.withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint);
        return wav.createWriterFor (stream, options);
    };
    const auto extension = "." + formatName (s.format);

    auto prepare = [&] (const std::vector<RenderTap>& taps, int64) -> Result
    {
        sr = getSampleRate();
        s.folder.createDirectory();
        // Stems are numbered by position in the whole song, so a track's file name never changes.
        std::map<int, int> number;
        int index = 1;
        for (auto& t : edit->tracks) number[t->id] = index++;
        for (auto& t : edit->buses)  number[t->id] = index++;
        for (auto& tap : taps)
        {
            Output o;
            o.isStem = ! tap.isMix;
            if (tap.isMix)
            {
                const auto name = s.trackIds.empty() ? s.baseName : exportMixName (s.baseName, *edit, s.trackIds);
                o.file = s.folder.getChildFile (File::createLegalFileName (name) + extension);
            }
            else
            {
                const auto name = String (number[tap.trackId]).paddedLeft ('0', 2) + " " + tap.name;
                o.file = s.folder.getChildFile (File::createLegalFileName (s.baseName + " - " + name) + extension);
            }
            // Never write over a file that's already there (an earlier export in a folder you
            // chose): "Song (2).wav" instead.
            {
                const auto wanted = o.file;
                for (int n = 2; o.file.exists(); ++n)
                    o.file = wanted.getSiblingFile (wanted.getFileNameWithoutExtension() + " (" + String (n) + ")" + wanted.getFileExtension());
            }
            o.writer = makeWriter (o.file);
            if (o.writer == nullptr)
                return Result::fail ("Couldn't write " + o.file.getFullPathName());
            outputs.push_back (std::move (o));
        }
        return Result::ok();
    };

    auto listen = [&] (int tap, const AudioBuffer<float>& buffer, int start, int count, int64)
    {
        auto& o = outputs[(size_t) tap];
        o.writer->writeFromAudioSampleBuffer (buffer, start, count);
        o.peak = jmax (o.peak, buffer.getMagnitude (start, count));
    };

    const auto result = renderOffline (s, progress, prepare, listen);

    for (auto& o : outputs)
    {
        o.writer.reset();
        // Silent stems (empty tracks, unused returns) aren't worth a file.
        if (result.failed() || (o.isStem && o.peak <= 0.0f))
            o.file.deleteFile();
        else
            written.add (o.file.getFullPathName());
    }
    return result;
}

Result Engine::renderOffline (const ExportSettings& s, const std::function<bool (double)>& progress,
                              const std::function<Result (const std::vector<RenderTap>&, int64)>& prepare,
                              const RenderListener& listen)
{
    if (playing || recording)
        return Result::fail ("Stop playback before exporting.");

    std::unique_ptr<RenderGraph> g;
    {
        const ScopedLock loan (graphLoanLock);
        const ScopedLock sl (graphLock);
        g = std::move (graph);
        exporting = true;
    }

    auto restore = [this, &g]
    {
        const ScopedLock loan (graphLoanLock);
        const ScopedLock sl (graphLock);
        exporting = false;
        if (graph == nullptr)
            graph = std::move (g);
        if (rebuildAfterExport || poolDirty)
        {
            rebuildAfterExport = false;
            triggerAsyncUpdate();
        }
    };

    if (g == nullptr)
    {
        restore();
        return Result::fail ("The audio engine isn't running. Open an audio device first.");
    }

    // Loops: wait for the layers still being made ready in the background.
    while (loopFoldsWaiting)
    {
        bool working = false;
        for (auto& [path, fold] : loopFolds)
            working = working || fold->state.load (std::memory_order_acquire) == loops::Fold::working;
        if (! working)
        {
            loopFoldsWaiting = false;
            g = buildGraph();
            break;
        }
        if (! progress (0.0))
        {
            restore();
            return Result::fail ("Export cancelled.");
        }
        Thread::sleep (5);
    }

    // Clips with a tempo or pitch change: wait for their renders, so the export has them.
    {
        std::vector<std::shared_ptr<StretchedAudio>> waiting;
        for (auto& rt : g->tracks)
            for (auto& c : rt.clips)
                if (c.loop != nullptr)
                    for (auto& l : c.loop->layers)
                        if (l.stretched != nullptr && ! l.stretched->isReady())
                            waiting.push_back (l.stretched);
        for (auto& rt : g->tracks)
            for (auto& c : rt.clips)
                if (c.stretched != nullptr && ! c.stretched->isReady())
                    waiting.push_back (c.stretched);
        String error;
        if (! waiting.empty() && ! pool.getStretches().waitFor (waiting, [&] (double) { return progress (0.0); }, error))
        {
            restore();
            return Result::fail (error == "Cancelled." ? String ("Export cancelled.") : "Couldn't stretch a clip: " + error);
        }
    }

    std::vector<AudioPluginInstance*> processors;
    auto collect = [&] (RenderTrack& rt)
    {
        rt.align.clear();
        rt.direct.clear();
        for (auto& p : rt.plugins)
            processors.push_back (p.processor);
    };
    for (auto& rt : g->tracks) collect (rt);
    for (auto& rt : g->buses)  collect (rt);
    collect (g->master);

    const int64 start = g->map.samplesAt (s.startBeat);
    const int64 length = g->map.wholeSamplesBetween (s.startBeat, s.endBeat) + (int64) (s.tailSeconds * g->sampleRate);
    const int mixLatency = g->trackLatency + g->busLatency + g->masterLatency;
    const int stemLatency = g->trackLatency + g->busLatency;
    const int64 total = length + mixLatency;

    struct Output
    {
        const AudioBuffer<float>* buffer;
        int latency;
    };
    std::vector<Output> outputs;
    std::vector<RenderTap> taps;

    // Limit what plays only if audio/MIDI tracks were picked. Just a return picked:
    // everything plays into it, and only its file is written.
    exportOnly.clear();
    for (auto& t : edit->tracks)
        if (s.trackIds.count (t->id) > 0)
            exportOnly = s.trackIds;

    if (s.mix)
    {
        outputs.push_back ({ &g->master.buffer, mixLatency });
        taps.push_back ({ "Mix", -1, true, false });
    }
    if (s.stems)
    {
        auto addStem = [&] (RenderTrack& rt, bool isReturn)
        {
            if (! s.trackIds.empty() && s.trackIds.count (rt.track->id) == 0)
                return;
            outputs.push_back ({ &rt.buffer, stemLatency });
            taps.push_back ({ rt.track->name, rt.track->id, false, isReturn });
        };
        for (auto& rt : g->tracks) addStem (rt, false);
        for (auto& rt : g->buses)  addStem (rt, true);
    }

    if (auto ready = prepare (taps, length); ready.failed())
    {
        exportOnly.clear();
        restore();
        return ready;
    }

    for (auto* p : processors)
    {
        p->setNonRealtime (true);
        p->reset();
    }
    // Faders start where they're set, not ramping from wherever the live mix last had them
    // (a render that begins with a ramp measures a peak that isn't in the song).
    for (auto& rt : g->tracks) rt.track->rtGainValid = false;
    for (auto& rt : g->buses)  rt.track->rtGainValid = false;
    g->master.track->rtGainValid = false;

    float* noOutputs[1] = { nullptr };
    const float* noInputs[1] = { nullptr };
    bool cancelled = false;

    playHead.playing = true;
    playHead.recording = false;

    int64 rendered = 0;
    int64 pos = start;
    while (rendered < total)
    {
        const int len = (int) jmin ((int64) g->maxBlock, total - rendered);
        playHead.position = pos;
        renderChunk (*g, pos, len, 0, true, noInputs, 0, noOutputs, 0, false, rendered == 0);

        for (size_t i = 0; i < outputs.size(); ++i)
        {
            auto& o = outputs[i];
            // Skip the plug-in latency at the start so everything lines up with the timeline.
            const int64 from = jmax (rendered, (int64) o.latency);
            const int64 to = jmin (rendered + len, (int64) o.latency + length);
            if (to > from)
                listen ((int) i, *o.buffer, (int) (from - rendered), (int) (to - from), from - o.latency);
        }

        pos += len;
        rendered += len;

        if (! progress ((double) rendered / (double) total))
        {
            cancelled = true;
            break;
        }
    }

    for (auto* p : processors)
    {
        p->setNonRealtime (false);
        p->reset();
    }
    for (auto& rt : g->tracks) rt.align.clear(), rt.direct.clear();
    for (auto& rt : g->buses)  rt.align.clear();

    playHead.playing = false;
    exportOnly.clear();
    restore();

    return cancelled ? Result::fail ("Export cancelled.") : Result::ok();
}
} // namespace lathe
