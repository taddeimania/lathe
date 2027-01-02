#pragma once

#include "../Model/Edit.h"
#include "AudioPool.h"
#include "Looper.h"
#include "PluginHost.h"

namespace lathe::takes { struct Note; }

namespace lathe
{
class RenderPool;
struct RenderGraph;
struct RenderTrack;
struct AutomationSet;
struct RecordSession;
struct RecordTake;
struct MidiTake;
struct SlotTake;
struct LaunchLog;

/** Tempo and position for plug-ins (tempo-synced delays, arpeggiators, ...). */
struct HostPlayHead : public AudioPlayHead
{
    Optional<PositionInfo> getPosition() const override;

    /** The beat and tempo `samples` past where the block starts: for a plug-in whose block is
        sent in pieces (RemotePlugin). */
    double beatAhead (int samples) const noexcept;
    double bpmAhead (int samples) const noexcept   { return map.bpmAt (beatAhead (samples)); }

    TempoMap map;   // the song's, at the engine's rate; changed only with the graph lock held
    int num = 4, den = 4;
    int64 position = 0;
    bool playing = false, recording = false, looping = false;
    double loopStartBeats = 0.0, loopEndBeats = 0.0;
};

//==============================================================================
class Engine : public AudioIODeviceCallback,
               private MidiInputCallback,
               private AsyncUpdater,
               private Timer
{
public:
    Engine (PluginHost&, AudioPool&, PropertiesFile&);
    ~Engine() override;

    AudioDeviceManager deviceManager;

    /** Opens the saved audio device, or on first run the interface with the most inputs. */
    void openDevice();
    /** First run: could this device be the person's audio interface? It must play sound (two or
        more outputs) and have more inputs than a laptop's mic, and not be a virtual device that
        routes audio between apps (they often have many inputs and play nothing you can hear). */
    static bool isFirstRunCandidate (const String& name, int inputs, int outputs);
    void saveDeviceSettings();

    void setEdit (Edit*);
    Edit* getEdit() const noexcept   { return edit; }

    /** Rebuilds the render snapshot. Call (on the message thread) after any change to the edit. */
    void rebuild();
    /** Plays the edit's automation lanes as they are now, without rebuilding the rest (after
        Edit::automationChanged; rebuild() covers them too). Message thread. */
    void updateAutomation();

    // --- transport (message thread)
    /** Nothing during a count-in: the song starts when it ends. */
    void play();
    void stop();
    /** During a count-in it cancels it, as Stop does. */
    void togglePlay()                  { if (isPlaying() || isCountingIn()) stop(); else play(); }
    void toggleRecord();
    /** Record prints the looper: each ring, and the Input, is recorded as it sounds (after its plug-ins, fader
        and pan) onto an audio track of its own, "<ring> (printed)", one clip each. The Looper view sets it while
        it's showing. Armed tracks still record their input, and the other tracks' launches are written as always. */
    std::atomic<bool> printWhenRecording { false };
    bool isPrinting() const;
    /** How many minutes of this many stereo tracks fit in this many bytes. */
    static double printMinutes (int64 bytesFree, double sampleRate, int tracks) noexcept;
    /** Ends whatever is being recorded, into launch slots too, and puts it in the song: before the
        song is closed or replaced. Message thread. */
    void finishAllRecording();
    /** A take is being recorded onto this track (or counted in). Message thread. */
    bool isRecordingOn (int trackId) const;
    bool isPlaying() const noexcept    { return playing.load(); }
    bool isRecording() const noexcept  { return recording.load(); }
    /** Recording, in a song with launch clips: what's launched goes onto the arrangement when
        recording stops (docs/launch.md, "Recording what you launch"). Any thread. */
    bool isRecordingLaunches() const noexcept   { return recording.load() && launchRecording.load(); }
    double getPlayheadBeats() const;
    void keepLiveSparesForTests()   { keepLiveSparesReady (-1, -1, 5); }   // what the timer does, where no messages are pumped
    /** The beat the tempo box, tap tempo and the assistant mean by "here": the playhead while it
        plays, else where Play starts from. */
    double getHereBeats() const   { return edit == nullptr ? 0.0 : playing ? getPlayheadBeats() : edit->insertMarker; }
    /** Where to draw the playhead now (message thread), in beats. The position itself only moves
        once per audio block, and a busy computer runs blocks unevenly, so drawn as it is the line
        jumps in uneven steps. This moves it smoothly between blocks, at the speed of the clock,
        from when each block was due (the device's steady rhythm, not when it finished). */
    double getDisplayPlayheadBeats() const;
    void seekTo (double beats);
    std::atomic<bool> metronomeOn { false };
    /** Bars of click before recording starts (when you press record while stopped). 0 = off. */
    std::atomic<int> countInBars { 0 };
    /** Clicking before a recording: the playhead waits at the start marker. */
    bool isCountingIn() const noexcept   { return countInLeft.load() > 0; }
    /** Beats left in the count-in (rounded up), for the display. */
    int getCountInBeatsLeft() const;
    /** Where the current (or last) recording started, in beats. */
    std::atomic<double> recordStartBeats { 0.0 };

    /** Lets playback stop by itself, exactly on the sample (message thread; call after play()):
        when the playhead reaches `stopAtBeats` (negative: no stop point), or at the loop end
        once the loop has played `loopPasses` times (0: loop as long as it plays; counts the
        first pass from wherever playback is). Stop, record and any seek cancel it. When it
        stops, the playhead goes back to the insert marker, as Stop does. */
    void setAutoStop (double stopAtBeats, int loopPasses);
    void clearAutoStop() noexcept           { stopAtSamples = -1; loopPassesLeft = 0; }
    /** Where playback will stop by itself, in beats (negative: it won't). */
    double getAutoStopBeats() const;
    /** Loop passes left (this one included) before playback stops at the loop end; 0 = no limit. */
    int getLoopPassesLeft() const noexcept  { return loopPassesLeft.load(); }

    // --- the Launch view (docs/launch.md): launching launch clips
    // Any thread (the UI, a control surface's MIDI, the assistant): each call puts a command on a
    // lock-free queue that the audio thread takes at the start of its next block, and works out
    // the exact sample from the song's bar grid. Launching while stopped starts the transport
    // from the insert marker (as Play does) with the clip right away. Not undo steps.
    /** Launches the clip in a slot (row 0-based) at its quantize point; launching a playing clip
        starts it again there. An empty slot stops the track, or on an armed track records into
        it (launching it again stops the recording at the next quantize point, and the take loops
        from there). During a count-in it waits, and starts on the downbeat with the recording
        (so does a scene). Recording needs the take file opened on the message thread: from another
        thread, an empty slot is handed to the message thread. */
    void launchSlot (int trackId, int row);
    /** Launches every track's clip in the row; tracks with an empty slot there stop. */
    void launchScene (int row);
    /** Stops the track's launch clip at the next quantize point (the song's). Its arrangement
        stays silent until Back to Arrangement. */
    void stopTrackClips (int trackId);
    /** Stops every track's launch clip at the next quantize point. */
    void stopAllClips();
    /** Right away: every track stops its launch clip and plays its arrangement again. */
    void backToArrangement();

    /** What a track is doing in the session, for the UI and control surfaces' lights. Any
        thread, lock-free (the audio thread writes it every block). Rows are 0-based. */
    struct SessionStatus
    {
        int playing = -1;            // the row playing, or -1
        int queued = -1;             // the row that launches at the next quantize point, or -1
        bool stopQueued = false;     // ...or the track stops there
        int recording = -1;          // the row being recorded into, or -1
        bool recordQueued = false;   // queued is a recording that hasn't started yet
        bool overriding = false;     // the arrangement is silent (until Back to Arrangement)
        double beats = 0.0;          // how far into the current pass, in beats
    };
    SessionStatus getSessionStatus (int trackId) const;
    /** Is any track playing the session, or kept off its arrangement? (Back to Arrangement lit.) */
    bool isSessionActive() const;
    /** The seed for follow actions' chance, from the next rebuild: 0 (the usual) rolls
        differently every time; tests set one to get the same rolls. */
    std::atomic<int64> followSeed { 0 };
    /** Puts finished slot recordings into the song (one undo step each). Message thread; the
        engine's timer calls it, tests call it themselves. Returns how many it added. */
    int finishSlotRecordings();
    static constexpr int kMaxSessionTracks = 256;

    // --- the looper (docs/looper-engine.md, LooperEngine.cpp). A ring is an audio track with its looper flag on.
    // Any thread, like the launches above; what a tap means is worked out on the audio thread, for the
    // moment the button went down.
    /** The ring's button goes down, and comes up. Row -1: the loop the ring is on (the one playing, or
        the last one used); a row picks that scene's. Every press needs its release. `samplesAgo` is for
        tests: when it happened, counted back from the next block (-1: by the clock). `atMs`: when it happened, by
        Time::getMillisecondCounterHiRes, for a pedal that was heard a moment ago (-1: now). */
    void loopPress (int trackId, int row = -1, int samplesAgo = -1, double atMs = -1.0);
    void loopRelease (int trackId, int samplesAgo = -1, double atMs = -1.0);
    /** What a menu or another button asks for, straight away. None of these starts a recording of a loop;
        `layer` starts or ends adding a layer to the one playing. */
    void loopAction (int trackId, loops::Action, int row = -1);
    struct LoopStatus
    {
        loops::State state = loops::State::empty;
        int row = -1;                 // the loop the button means
        int layers = 0, undone = 0;   // heard (or muted), and there to bring back
        double beats = 0.0;           // how far into the loop (or the recording; below 0 before it starts)
        double length = 0.0;          // the loop's, in beats as it's played; 0 while it isn't known
        float level = 0.0f;           // the loudest its input has been since this was last asked
        bool busy = false;            // something of it isn't in the song yet
    };
    /** Message thread. `takeLevel`: starts `level` again from nothing; only the Loop view does, as it's the one drawing it. */
    LoopStatus getLoopStatus (int trackId, bool takeLevel = false);
    /** A ring's other buttons, from the Loop view, a pedal or a pad: takes off the newest layer, brings one back,
        stops, and plays at half speed or backwards, or not (an undo step; not while it's recording). */
    enum class RingButton { undo, redo, stop, half, reverse };
    void pressRingButton (int trackId, RingButton);
    /** Puts what the rings have recorded, undone and cleared into the song (an undo step each), and keeps
        them supplied. Message thread; the engine's timer calls it, tests call it themselves. Returns how
        many changes it made. */
    int serviceLoops();
    /** Changes the song's tempo at a beat. With loops in the song that follow it, it waits until they've
        been stretched to fit and nothing is being recorded, then changes on a bar; `isTempoWaiting` until then.
        One undo step, made when it happens. Returns false if it's waiting. Message thread. */
    bool changeTempo (double beat, double bpm);
    /** Tests, which render faster than a disk writes: waits until the recordings so far are in their files. */
    void waitForLoopFiles();

    // --- loops into songs (docs/looper-engine.md, "Into a song"). Message thread.
    /** The slots that are playing, for Edit::keepAsScene. */
    std::vector<Edit::SlotRef> playingClips() const;
    /** What's playing as a scene of its own (Edit::keepAsScene), as one undo step; says so in the status line,
        and returns that. A loop that's just closing is waited for: then it's kept a moment later. `row` gets the
        scene's row, or -1. */
    String keepScene (const String& name = {}, int* row = nullptr);
    /** A ring is closing its loop, or putting it in the song. */
    bool isLoopGoingIn();
    /** Gives a playing loop's layers a ring each (Edit::splitLayers); they play on, in time. An undo step.
        Returns what went wrong, or nothing. */
    String splitLoop (int trackId, int row);
    /** Folds rings into one: records what they sound like together for as long as they take to come round
        together, then puts that in `into` as one loop, in time, and empties the others. They play on
        meanwhile, and nothing changes if one of them does something else. An undo step, when it's done.
        Returns why it can't, or nothing. */
    String startFold (int intoTrackId, const std::vector<int>& trackIds);
    void cancelFold (const String& why = {});
    struct FoldStatus { bool going = false; int into = -1; std::vector<int> tracks; double progress = 0.0, secondsLeft = 0.0; };
    FoldStatus getFoldStatus() const;
    /** Puts a clip on a ring as its loop, replacing what's there; it starts on the next start point if the song
        is playing. MIDI can't go on one (bounce it first). An undo step. Returns why not, or nothing. */
    String putOnRing (const std::shared_ptr<Track>& ring, const Clip&, bool fromArrangement);
    /** The row a ring's button works on: the loop it has, or where it would record. */
    int ringRow (const Track&);
    bool isTempoWaiting() const noexcept     { return tempoWaiting.bpm > 0.0; }
    double getWaitingTempo() const noexcept  { return tempoWaiting.bpm; }

    // --- multi-core (docs/multicore.md)
    /** How many threads render tracks: 1 = only the audio thread (the old engine), 0 = auto
        (autoProcessingThreads()), or a number. Safe to call any time; takes effect at the next block. */
    void setProcessingThreads (int threads);
    int getProcessingThreads() const noexcept   { return requestedThreads.load(); }
    /** What "auto" means on this machine: one per performance core (all cores elsewhere), at most 16. */
    static int autoProcessingThreads();
    /** For tests: share out even tiny blocks (normally only blocks with real work are). */
    void setAlwaysShareWork (bool always) noexcept   { parallelMinimumUs = always ? -1.0 : 60.0; }
    /** Threads rendering right now (1 = only the audio thread). */
    int getActiveProcessingThreads() const noexcept;

    // --- hearing notes (the piano roll)
    /** Plays a note on a MIDI track's instrument right away, whether or not the track is
        armed or the transport is running, so you can hear a note before drawing it.
        Velocity 0..1; 0 ends the note. Never recorded. Message thread. */
    void previewNote (int trackId, int note, float velocity);
    /** The seed for notes that play by chance (Note::chance), from the next rebuild: 0 (the
        usual) rolls differently every time; tests set one to get the same rolls. */
    std::atomic<int64> chanceSeed { 0 };

    // --- playing something other than the song (the Compare window)
    /** Plays instead of the song while it says it's playing: what the master would send to the
        interface is replaced by what this renders. Audio thread: render() must not block or
        allocate; it fills two channels of `out` (len <= kPreviewBlock) and returns false when
        it isn't playing, which leaves the song's output alone. */
    struct OutsidePlayer
    {
        virtual ~OutsidePlayer() = default;
        virtual bool isPlaying() const noexcept = 0;
        virtual void render (AudioBuffer<float>& out, int len) noexcept = 0;
    };
    static constexpr int kPreviewBlock = 4096;
    /** Plug-in parameter lanes set their parameters on this grid of the timeline (samples). */
    static constexpr int kParameterGrid = 64;
    /** Installs (or, with nullptr, removes) the player. Message thread; once it returns, the
        audio thread no longer uses the old one. */
    void setOutsidePlayer (std::shared_ptr<OutsidePlayer>);

    // --- measuring (the AI assistant's measure_performance tool)
    /** Starts timing every audio block and every track, after skipping the first `skipBlocks`
        (a warm-up). Message thread. */
    void beginMeasurement (int skipBlocks);
    struct Measured
    {
        std::vector<float> blockUs;   // time each measured block took, in microseconds
        int blockSize = 0;
        double sampleRate = 0.0;
        int threads = 1;
        int64 trackBlocks = 0;        // blocks the per-track figures cover
    };
    /** Stops timing and hands over what was measured. Per-track times are in each Track's
        measuredUs (summed over Measured::trackBlocks blocks). Message thread. */
    Measured endMeasurement();
    bool isMeasuring() const noexcept   { return measuring.load(); }

    // --- device info
    double getSampleRate() const noexcept   { return deviceRate.load(); }
    int getBlockSize() const noexcept       { return deviceBlock.load(); }
    bool isDeviceOpen() const;
    /** Switches the interface to this sample rate if it can do it. True if it's running at it now. */
    bool setDeviceRate (double rate);
    StringArray getInputChannelNames() const;
    StringArray getOutputChannelNames() const;
    StringArray getMidiInputNames() const   { return midiInputNames; }
    /** Opens every MIDI input that's plugged in (at startup, and when one comes or goes). */
    void refreshMidiDevices();
    /** Closes every MIDI input refreshMidiDevices() opened. Part of closing down: see ~Engine. */
    void closeMidiInputs();
    StringArray getMidiOutputNames() const;

    // --- control surfaces (Control/ControlSurfaces.h)
    /** Gets every message (SysEx too) from a claimed input, on the MIDI thread: queue it and return. */
    struct ControlListener
    {
        virtual ~ControlListener() = default;
        virtual void controlMidi (const String& portName, const MidiMessage&) noexcept = 0;
    };
    /** Installs (or with nullptr removes) the listener. Message thread. */
    void setControlListener (ControlListener*);
    /** The inputs a control surface uses (by port name): they're left out of a track's "All" MIDI
        input, so pads don't play notes, and their messages go to the listener. A track that picks
        one by name still hears it. Message thread. */
    void setClaimedMidiInputs (const StringArray& portNames);
    StringArray getClaimedMidiInputs() const   { return claimedNames; }
    /** The controls a map of your own uses on an input (docs/controllers.md): only these messages
        are kept from tracks, the rest of the controller plays as usual. */
    struct ControlFilter
    {
        std::bitset<16 * 128> notes, ccs;   // channel (0-15) * 128 + number
        void add (bool cc, int channel1to16, int number);
        /** A note (on, off or poly pressure) or CC this filter keeps? */
        bool keeps (const MidiMessage&) const noexcept;
        bool empty() const noexcept   { return notes.none() && ccs.none(); }
    };
    /** Inputs (by port name) a map of your own uses: every message goes to the listener, and the
        ones the filter keeps don't reach tracks. Message thread. */
    void setFilteredMidiInputs (std::map<String, ControlFilter>);
    /** An incoming message from the input with this identifier: what the MIDI callback does, so
        tests can play MIDI in without a device. Any thread but the audio thread. */
    void receiveMidi (const String& inputId, const MidiMessage&);
    /** For tests: an input with no device behind it, kept until the engine goes. Message thread. */
    void addSimulatedMidiInput (const String& inputId, const String& name);

    double getCpuUsage() const              { return deviceManager.getCpuUsage(); }
    int getRecordOffsetSamples() const;
    int getGraphLatency() const noexcept    { return graphLatency; }
    String describeDevice() const;

    // --- plug-ins
    /** Loads a plug-in (or a placeholder that keeps its state if it isn't installed). */
    /** `separate`: run it in its own process (LatheHost), so its crash can't take Lathe down.
        Lathe's own devices always run inside. A plug-in that won't start separately is loaded
        the usual way, with `error` saying so. */
    /** A ring's Loop Effects (the knobs under it), or null: it gets one the first time a knob is turned. */
    static std::shared_ptr<PluginSlot> loopEffectsOf (const Track&);
    /** ...making it if there's none, last in the chain (an undo step). Message thread. */
    std::shared_ptr<PluginSlot> needLoopEffects (const std::shared_ptr<Track>&);
    /** One of the knobs under a ring (devices::loopfx's ids), 0..1 along its travel: what it's at now, lanes and all. */
    static float loopKnob (const Track&, const char* id);
    static AudioProcessorParameter* loopKnobParameter (const Track&, const char* id);
    /** Turns it, as turning it by hand does: its lane, if it has one, is overridden. `gesture` false: the caller
        says when the turning begins and ends (a drag is one undo step). Message thread. */
    void setLoopKnob (const std::shared_ptr<Track>&, const char* id, float value, bool gesture = true);
    std::shared_ptr<PluginSlot> makeSlot (const PluginDescription&, const MemoryBlock& state, String& error, bool separate = false);

    /** Crash-loop guard. While a plug-in loads inside Lathe, its id is written to this file and
        removed once it's loaded. If Lathe crashes during the load (a plug-in that can't take
        settings saved on another computer, say), the file is still there next time:
        takeCrashedLoad() returns the plug-in, and the caller adds it to `runSeparately`, so the
        song opens instead of crashing again. Empty file: no guard (tests, benchmarks). */
    File loadGuardFile;
    /** Plug-ins (identifier strings) that always run separately, whatever the song says. */
    std::set<String> runSeparately;
    /** The plug-in that was loading when Lathe last crashed, if any (and clears the guard). */
    String takeCrashedLoad();
    /** Turns "Run separately" on or off: a new slot with the same settings, the other way. */
    std::shared_ptr<PluginSlot> remakeSlot (PluginSlot& slot, bool separate, String& error);
    void prepareSlot (PluginSlot&);
    PluginHost& getPluginHost() noexcept   { return host; }
    /** Missing audio that has been found (Model/Missing.h): full path the song had -> where it is
        now (the same path when the file simply came back). Not an undo step, and undo keeps to the
        new places. Message thread. */
    void useFoundFiles (const std::map<String, File>&);
    AudioPool& getPool() noexcept          { return pool; }

    // --- export
    struct ExportSettings
    {
        bool mix = true, stems = true;
        double startBeat = 0.0, endBeat = 0.0;
        double tailSeconds = 2.0;
        /** wav: 16, 24 or 32-bit float. aiff and flac: 16 or 24 (32 is written as 24).
            mp3 and ogg are lossy: `kbps` sets the size (mp3 constant, ogg about that on average). */
        enum class Format { wav, aiff, flac, mp3, ogg };
        Format format = Format::wav;
        int bitDepth = 24;               // 16, 24 or 32 (float)
        int kbps = 320;                  // mp3: 320, 256, 192 or 128. ogg: 128 to 320
        File folder;
        String baseName;
        /** Empty: everything, as you hear it. Otherwise the ids of the tracks to export:
            only those audio/MIDI tracks play (even if muted or not soloed), and only the
            tracks and returns/buses listed here get stems. Returns and buses not listed
            still carry what the listed tracks send them into the mix. If only returns or
            buses are listed, every track plays and just their stems are limited. */
        std::set<int> trackIds;
    };
    /** Renders offline. Runs on a background thread; progress returns false to cancel. */
    Result exportAudio (const ExportSettings&, const std::function<bool (double)>& progress, StringArray& writtenFiles);

    /** One signal an offline render hands out: the mix, or one track's, return's or bus's own (its stem). */
    struct RenderTap
    {
        String name;          // "Mix", or the track's name
        int trackId = -1;     // -1 for the mix
        bool isMix = false;
        bool isReturn = false;
    };
    /** Receives a stretch of one tap's audio: the tap's index, the buffer, where in it, how many
        samples, and where that is on the timeline (samples from the start of the render). */
    using RenderListener = std::function<void (int tap, const AudioBuffer<float>&, int start, int count, int64 timelineSample)>;
    /** Renders offline exactly as exportAudio does (s.mix and s.stems say which taps; folder,
        baseName and bitDepth aren't used), handing every tap to `listen` instead of writing files.
        `prepare` gets the taps before the render starts and can refuse it. Background thread. */
    Result renderOffline (const ExportSettings&, const std::function<bool (double)>& progress,
                          const std::function<Result (const std::vector<RenderTap>&, int64 lengthSamples)>& prepare,
                          const RenderListener& listen);
    bool isExporting() const noexcept   { return exporting.load(); }
    /** "wav", "aiff", "flac", "mp3", "ogg": the file extension (no dot), and the name the
        assistant and settings use. */
    static String formatName (ExportSettings::Format);
    /** The other way; false if `name` isn't one (case doesn't matter, "aif" means aiff). */
    static bool parseFormat (const String& name, ExportSettings::Format& out);
    /** The mix file name for an export of some tracks: "Song - Drums + Bass", "Song (5 tracks)". */
    static String exportMixName (const String& baseName, const Edit&, const std::set<int>& trackIds);

    // --- notifications (message thread)
    std::function<void (const String&)> onStatus;
    std::function<void()> onDeviceChanged;
    std::function<void()> onRecordingFinished;
    /** A recording has begun and there's a note of it on disk (Edit::takesFile): the song it
        belongs to should be on disk too. */
    std::function<void()> onTakesNoted;
    /** The recording had to stop, and why: the disk is full. `kept`: what was recorded up to then is
        in the song (false: there was no room for any of it). */
    std::function<void (const String& why, bool kept)> onRecordingProblem;
    /** In onRecordingProblem: the song's disk was pulled out with the take on it, and the take's note
        beside the song. takes::recover puts it on its track once the disk is back. */
    bool takeWaitsOnDisk = false;
    int64 diskRoomForTests = -1;   // samples a take can write before the disk is "full"
    void watchTakesForTests()   { watchTakes(); }   // what the timer does, where no messages are pumped

    // --- AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels,
                                           int numSamples, const AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (AudioIODevice*) override;
    void audioDeviceStopped() override;

    static constexpr int kMaxChannels = 64;

private:
    void handleIncomingMidiMessage (MidiInput*, const MidiMessage&) override;
    void handleAsyncUpdate() override;
    void timerCallback() override;

    std::shared_ptr<OutsidePlayer> outsideOwner;          // message thread
    std::atomic<OutsidePlayer*> outsideLive { nullptr };  // what the audio thread reads
    AudioBuffer<float> outsideScratch { 2, kPreviewBlock };

    std::unique_ptr<RenderGraph> buildGraph();
    std::unique_ptr<AutomationSet> compileAutomation (Edit&, double sampleRate);
    void installGraph (std::unique_ptr<RenderGraph>);
    void handOnSession (RenderGraph* from, RenderGraph* to);
    MidiOutput* getMidiOutput (const String& name);
    void startRecording();
    void finishRecording();
    String addPrints (RecordSession&, String& said);
    int placePrints (RecordSession&, const TempoMap&, bool begun);
    void watchTakes();
    void noteTakes();
    void noteLoops (takes::Note&, String& which) const;
    void finishLoops();
    File loopNoteFile;          // the note, when loops are in it...
    String loopsNoted;          // ...and which
    String missingInput (const Track&) const;
    static String cantWrite (const File&);
    /** The launch log as spans per track, for Edit::writeLaunchRecording. Message thread. */
    std::vector<Edit::LaunchSpan> launchSpans (const LaunchLog&) const;
    Array<int> latencySignature() const;
    void status (const String&);

    // rendering (audio thread, or the export thread while the device is detached)
    void renderChunk (RenderGraph&, int64 pos, int len, int offset, bool rolling,
                      const float* const* inDev, int numIn, float* const* outDev, int numOut,
                      bool realtime, bool notesOff);
    void renderTracks (RenderGraph&, int64 pos, int len, int offset, bool rolling,
                       const float* const* inDev, int numIn, bool realtime, bool notesOff);
    void renderTrack (RenderGraph&, RenderTrack&, int64 pos, int len, int offset, bool rolling,
                      const float* const* inDev, int numIn, bool realtime, bool notesOff);
    void mixTrack (RenderGraph&, RenderTrack&, int64 pos, int len, int offset, float* const* outDev, int numOut, bool realtime, bool anySolo);
    void renderBuses (RenderGraph&, int64 pos, int len);
    void renderTrackTimed (RenderGraph&, RenderTrack&, int64 pos, int len, int offset, bool rolling,
                           const float* const* inDev, int numIn, bool realtime, bool notesOff);
    void renderBusTimed (RenderGraph&, RenderTrack&, int64 pos, int len);
    bool worthSharing (const std::vector<RenderTrack>&) const noexcept;
    void updatePool();
    void renderBus (RenderGraph&, RenderTrack&, int64 pos, int len);
    /** One plug-in's pass over a block, with its parameter lanes read at `inputAt` (where the
        sound reaching the track's first plug-in left the timeline) less the latency before it.
        With lanes moving, it's split on a kParameterGrid-sample grid of the timeline. */
    void runPlugin (RenderGraph&, RenderTrack&, size_t index, AudioBuffer<float>&, int len, int64 inputAt);
    void mixBus (RenderGraph&, RenderTrack&, int64 pos, int len, int offset, float* const* outDev, int numOut, bool anySolo, bool realtime);
    /** The fader, pan and mute, with their automation lanes read at timeline sample `at` (the
        position the sound at the fader comes from, after plug-in delay compensation). */
    void applyFader (RenderGraph&, RenderTrack&, int len, bool silenced, double at);
    /** Adds the track's sends of one kind (pre- or post-fader) into their returns. */
    void mixSends (RenderGraph&, RenderTrack&, int len, bool pre, double at);
    void renderClips (RenderGraph&, RenderTrack&, int64 pos, int len);
    // the session (audio thread): advanceSession works out, once per chunk and in order, what
    // each track plays when (RenderTrack's segments); the tracks then render from them in parallel.
    struct SessionCommand
    {
        int type = 0, trackId = -1, row = -1;
        SlotTake* take = nullptr;
        // the looper's: when it happened (milliseconds, or samples before the block), then on the raw clock
        double ms = 0.0;
        int ago = -1;
        int64 raw = -1;
        loops::Action action = loops::Action::none;
    };
    void pushSessionCommand (const SessionCommand&);
    void advanceSession (RenderGraph&, int64 pos, int len, bool rolling);
    void startSessionChunk (RenderGraph&, int64 pos, int len, bool rolling);
    void applySessionCommand (RenderGraph&, const SessionCommand&, int64 pos, bool immediate);
    void logLaunches (RenderGraph&, LaunchLog&, int64 pos, int len);
    // the looper's side of it
    struct LoopRing;
    void timeLoopCommands (int64 raw, double blockStartMs) noexcept;
    bool loopsNeedSong (const RenderGraph&) const noexcept;
    loops::Turn loopTurn (const RenderGraph&, const RenderTrack&) const noexcept;
    void applyLoopCommand (RenderGraph&, RenderTrack&, const SessionCommand&);
    void loopAudio (RenderTrack&, int row, int64 elapsed, int from, int count, bool lead, bool tail, int fadeIn, int fadeOut);
    // ...and the message thread's
    LoopRing* ringFor (const std::shared_ptr<Track>&, double rate);
    std::shared_ptr<loops::LoopPlay> makeLoop (const Clip&, double rate, double bpm);
    std::shared_ptr<loops::Fold> foldFor (const File&, const loops::Window&, double length, const std::vector<LoopFade>& fades);
    bool applyLoopEvent (LoopRing&, const loops::Event&);
    bool supplyLoops();
    void retireRings();
    void checkWaitingTempo();
    void arrangementAudio (RenderGraph&, RenderTrack&, int64 pos, int len);
    void arrangementMidi (RenderTrack&, int64 pos, int len);
    void sessionAudio (const RenderGraph&, RenderTrack&, int len);
    void sessionMidi (const RenderGraph&, RenderTrack&, int len);
    void sessionMidiInBeats (const RenderGraph&, RenderTrack&, int len);
    void prepareLiveLaunch (const RenderGraph&, RenderTrack&, int len);
    /** Message thread: see LiveStretch.h. All tracks and rows for -1; at most `most` of them now. */
    void keepLiveSparesReady (int trackId, int row, int most);
    std::unique_ptr<SlotTake> makeSlotTake (Track&, int row);
    void renderMetronome (RenderGraph&, int64 pos, int len);   // into RenderGraph::click
    static void addToOutput (const AudioBuffer<float>&, int len, int offset, int channel, bool stereo, float* const* outDev, int numOut);

    PluginHost& host;
    AudioPool& pool;
    PropertiesFile& props;
    Edit* edit = nullptr;

    CriticalSection graphLock;                 // held by the audio callback while it renders
    // An export takes `graph` away and puts it back on its own thread, holding this. So the message
    // thread, which is the only one to change `graph` otherwise, holds it to read `graph` without
    // graphLock. The audio thread never takes it. Taken before graphLock, never after.
    CriticalSection graphLoanLock;
    std::unique_ptr<RenderGraph> graph;
    std::unique_ptr<RecordSession> recordSession;   // guarded by graphLock

    // live MIDI input: one collector per device
    SpinLock midiLock;
    std::vector<std::unique_ptr<MidiMessageCollector>> collectors;   // guarded by graphLock + midiLock
    std::vector<MidiBuffer> liveMidi;                                // audio thread
    StringArray midiInputIds, midiInputNames;
    StringArray openedMidiInputs;   // every input ever opened, unplugged ones too (message thread)
    std::vector<char> claimedInputs;   // parallel to collectors: a control surface's (guarded like them)
    StringArray claimedNames;          // message thread
    std::vector<std::shared_ptr<const ControlFilter>> inputFilters;   // parallel to collectors (guarded by midiLock)
    std::map<String, ControlFilter> filterNames;                      // message thread
    StringArray simulatedIds, simulatedNames;   // tests' inputs (message thread)
    std::atomic<ControlListener*> controlListener { nullptr };
    void updateClaimed();               // message thread: claimedInputs from claimedNames
    std::map<String, std::unique_ptr<MidiOutput>> midiOutputs;
    MidiDeviceListConnection midiDeviceConnection;

    std::atomic<bool> playing { false }, recording { false }, exporting { false };
    std::atomic<bool> launchRecording { false };   // the record session has a launch log
    int64 launchLogGen = 0;                        // message thread: one per recording
    std::set<int> exportOnly;   // during an export of some tracks: the ids that play (export thread only)
    std::atomic<bool> notesOffRequest { false };
    std::atomic<int> requestedThreads { 0 };
    // multi-core: the worker pool. Swapped only under graphLock, and never while exporting
    // (the export thread uses it without the lock); poolDirty asks for a swap later.
    std::unique_ptr<RenderPool> renderPool;
    int poolWorkers = 0, poolBlock = 0;
    double poolRate = 0.0;
    AudioWorkgroup poolWorkgroup;
    bool poolWorkgroupChanged = false;
    std::atomic<bool> poolDirty { false };
    std::atomic<double> parallelMinimumUs { 60.0 };
    // hearing notes: the message thread queues them, the audio thread takes them at the start
    // of each block, and the tracks (on any render thread) read that block's list
    struct PreviewEvent { int trackId = -1; uint8 note = 0, velocity = 0; };
    AbstractFifo previewFifo { 256 };
    std::array<PreviewEvent, 256> previewQueue;
    std::array<PreviewEvent, 64> previewBlock;
    int previewCount = 0;

    // the session's commands: any thread pushes (producers take the spin lock among themselves),
    // the audio thread takes them into `sessionPending` at the start of each block
    AbstractFifo sessionFifo { 256 };
    std::array<SessionCommand, 256> sessionQueue;
    SpinLock sessionPushLock;
    std::array<SessionCommand, 256> sessionPending;   // audio thread
    int sessionPendingCount = 0;
    void takeSessionCommands();      // sessionFifo -> sessionPending (audio thread, or with graphLock held)
    void dropWaitingLaunches (int before);   // the launches among sessionPending's first `before` (the same)
    int64 sessionClock = 0;          // audio thread: samples the transport has rolled (session time)
    // the looper: every sample the device has handed over, rolling or not; this chunk as the rings see it
    int64 rawClock = 0;
    loops::Turn loopNow;
    bool loopStartsSong = false, loopStopsSong = false;
    loops::ChunkStore loopChunks;
    struct LoopFeeder;
    std::unique_ptr<LoopFeeder> loopFeeder;
    std::vector<std::unique_ptr<LoopRing>> loopRings;   // message thread
    struct FoldJob;
    std::unique_ptr<FoldJob> foldJob;   // guarded by graphLock
    /** A track that plays a loop from the next snapshot on, as if it had since `at` (or since the track `from` has). */
    struct LoopJoin
    {
        static constexpr int64 kAsItWas = std::numeric_limits<int64>::min();
        int trackId = -1, row = -1, from = -1;
        int64 at = kAsItWas;
        std::shared_ptr<loops::LoopPlay> silence;   // what it was playing before, when that's nothing
    };
    uint32 keepSince = 0;               // keepScene is waiting for a loop, since then (ms), to be called this
    String keepName;
    std::vector<LoopJoin> loopJoins;    // message thread, until the snapshot is installed
    std::function<void()> atLoopJoin;   // ...and what has to happen at that very moment (a few settings)
    std::vector<std::shared_ptr<PluginSlot>> loopsToQuiet;   // ...and the devices whose echoes end there: they're in the fold
    void joinLoops (RenderGraph* from, RenderGraph* to);
    bool readFoldTimes (FoldJob&, std::vector<int64>& launched);
    void serviceFold();
    bool arrangeOnStop = false;         // something was printed: once the song stops, it plays the arrangement
    std::map<String, std::shared_ptr<loops::Fold>> loopFolds;
    bool loopFoldsWaiting = false;
    struct { double beat = 0.0, bpm = 0.0; std::vector<std::shared_ptr<StretchedAudio>> renders; } tempoWaiting;
    bool sessionWasRolling = false;
    // The same clock in ticks of a beat, which the session goes by when the song's tempo changes
    // (SessionTime): this chunk's start and end, what to add to the song's ticks for them, and the
    // song sample the next chunk should start at (-1: not known).
    int64 sessionTick = 0, sessionTickEnd = 0, sessionOffset = 0, sessionPos = -1;
    struct SessionCell;
    std::unique_ptr<SessionCell[]> sessionCells;      // kMaxSessionTracks, by the graph's track order
    std::vector<std::unique_ptr<SlotTake>> slotTakes;  // message thread owns; the audio thread uses them
    int timerTicks = 0;

    // measuring: the message thread sets it up and reads it; the audio thread records
    std::atomic<bool> measuring { false };
    std::atomic<int> measureSkip { 0 }, measureCount { 0 };
    std::atomic<int64> measureTrackBlocks { 0 };
    std::vector<float> measureBlocks;   // sized before measuring starts, written by the audio thread
    std::atomic<bool> measureThisBlock { false }, measureWriting { false };   // the audio thread is timing this block (read by workers)
    // auto-stop (setAutoStop): set on the message thread, reached and cleared by the audio thread
    std::atomic<int64> stopAtSamples { -1 };
    std::atomic<int> loopPassesLeft { 0 };
    std::atomic<bool> autoStopped { false };   // the audio thread stopped; the timer moves the playhead back
    std::atomic<int64> positionSamples { 0 }, seekRequest { -1 };
    /** The tempo the positions above are counted in. When the song's tempo changes, the new
        snapshot brings the new map and movePositions keeps the playhead (and everything else kept
        in samples) on its beat. The message thread reads it; changed there with graphLock held. */
    TempoMap positionMap;
    TempoMap editMap() const;
    void movePositions (const TempoMap&);
    // For getDisplayPlayheadBeats: the position at the end of the last block, when that will be
    // "now" (the block's start plus its length), and the loop it wraps in. Written by the audio
    // thread between two bumps of clockSeq (odd while writing), read by the message thread.
    std::atomic<uint32> clockSeq { 0 };
    std::atomic<int64> clockPos { 0 }, clockLoopStart { -1 }, clockLoopEnd { -1 };
    std::atomic<double> clockDueMs { 0.0 }, clockBlockMs { 0.0 };
    std::atomic<bool> clockRolling { false };
    std::atomic<double> deviceRate { 0.0 };
    std::atomic<int> deviceBlock { 0 };
    bool rebuildAfterExport = false;

    // device channel maps: device channel index -> callback array index (or -1)
    int inputMap[kMaxChannels] {}, outputMap[kMaxChannels] {};
    int numDeviceInputs = 0, numDeviceOutputs = 0;
    std::shared_ptr<std::atomic<int>> inputCount = std::make_shared<std::atomic<int>> (0);   // the same, for Edit::interfaceInputs
    int inputLatency = 0, outputLatency = 0;

    int graphLatency = 0;
    Array<int> lastLatencySignature;
    TimeSliceThread diskThread { "Lathe disk writer" };
    std::unique_ptr<ThreadPool> loopJobs;   // folds (loops::renderFold)
    HostPlayHead playHead;
    int reopenCountdown = 0;

    // count-in: samples of click left before recording starts (set on the message thread,
    // counted down and finished by the audio thread)
    std::atomic<int64> countInLeft { 0 };
    bool cancelCountIn();            // and what was launched during it; false if there was none
    int64 countInTotal = 0;
    double countInSamplesPerClick = 0.0;
    int64 countInClickPos = -1;      // audio thread: where in the count-in this block's click is

    // metronome voice (audio thread)
    double clickPhase = 0.0, clickFreq = 1000.0;
    int clickRemaining = 0;
    float clickAmp = 0.0f;

    // zero input for missing channels
    HeapBlock<float> zeros;
    int zerosSize = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Engine)
};
} // namespace lathe
