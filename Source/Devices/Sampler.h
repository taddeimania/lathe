#pragma once

#include "Device.h"
#include "../Model/PluginFiles.h"

namespace lathe::devices
{
/** Drum Sampler: 16 pads, one sample each, on the usual drum notes (Sampler.cpp). */
std::unique_ptr<Device> makeDrumSampler();

//==============================================================================
/** The sample engine: what a sample is, how it's loaded and checked, and a voice that plays one.
    The Drum Sampler is built from these, and so is the Keys Sampler (KeysSampler.h: loading, the
    check with its own Limits, and the files in the saved state; it has its own voice). */
namespace sampler
{
/** How long and how big a sample an instrument takes, whichever is hit first. A longer
    recording belongs on an audio track: samples load into memory, and travel with the song. */
struct Limits
{
    double maxSeconds;
    int64 maxBytes;
    const char* takes;   // "Drum Sampler pads": the start of the message
    const char* verb = "take";   // "Drum Sampler pads take", "The Keys Sampler takes"
};
/** Drum Sampler pads: up to 30 seconds or 25 MB. */
inline constexpr Limits kPadLimits { 30.0, 25'000'000, "Drum Sampler pads" };

/** The audio formats Lathe reads (as for clips): WAV, AIFF, FLAC, MP3, Ogg. */
AudioFormatManager& formats();
bool isAudioFile (const File&);
/** Why a file can't go on (empty: it can): not there, not audio Lathe reads, or over the limits,
    "Drum Sampler pads take samples up to 30 seconds (this one is 2:14). Trim it first, or put it
    on an audio track." Any thread. */
String checkFile (const File&, const Limits& = kPadLimits);
/** "0.42 s", "12.5 s", "2:14". */
String lengthText (double seconds);

/** A sample in memory, as it was loaded (never changed after). */
struct Sample
{
    File file;
    String name;                  // the file name without its extension
    AudioBuffer<float> audio;     // one or two channels
    double rate = 48000.0;
    /** Its waveform for drawing: the loudest sample in each of kPeaks columns (0..1). */
    static constexpr int kPeaks = 96;
    std::array<float, kPeaks> peaks {};
    int length() const noexcept    { return audio.getNumSamples(); }
    double seconds() const noexcept   { return rate > 0.0 ? length() / rate : 0.0; }
};

/** Reads a file (checked against `limits`), or reuses a copy already in memory. Message thread. */
std::shared_ptr<const Sample> load (const File&, String& error, const Limits& = kPadLimits);

/** How one sample plays: a pad's controls, in their own units. */
struct Settings
{
    float tune = 0.0f;            // semitones
    float cents = 0.0f;
    float start = 0.0f, end = 1.0f;   // of the sample, 0..1
    float attackMs = 0.0f;
    float decayMs = 0.0f;         // 0: the whole sample (no fade)
    bool gate = false;            // stops (quickly) when the note ends; else plays to the end
    float cutoffHz = 20000.0f;    // low-pass; at the top it's off
    float resonance = 0.0f;       // 0..1
    float velToFilter = 0.0f;     // 0..1: softer notes close the filter, up to five octaves
    float levelDb = 0.0f;
    float pan = 0.0f;             // -1..1
    bool reverse = false;
};

/** Plays one sample once: from start to end (or end to start, reversed), at a pitch, through
    an attack and decay, a low-pass and a level and pan. Everything is worked out per sample,
    so it plays the same in any size of block. Audio thread; no allocation. */
class Voice
{
public:
    void start (const Sample&, const Settings&, float velocity, double sampleRate, int tag);
    /** The note ended: a gated voice fades out (10 ms); a one-shot plays on. */
    void release();
    /** Cut off (a choke, the same pad again, a sample taken away): fades out over `ms`. */
    void fadeOut (float ms);
    /** Adds into l and r. */
    void render (float* l, float* r, int n, const Settings&);
    bool isActive() const noexcept        { return sample != nullptr; }
    bool isFading() const noexcept        { return fadeStep > 0.0f; }
    /** Started at this very sample (nothing of it played yet): a hit at the same instant. */
    bool justStarted() const noexcept     { return sample != nullptr && time == 0; }
    const Sample* playing() const noexcept { return sample; }
    void stop() noexcept                  { sample = nullptr; }
    int tag = -1;                         // the pad it plays (or any number the owner likes)
    uint64 age = 0;                       // when it started, for stealing the oldest

private:
    const Sample* sample = nullptr;
    double rate = 48000.0, pos = 0.0;
    float velocity = 1.0f, velGain = 1.0f, cutoffScale = 1.0f;
    int64 time = 0;                       // samples since the start
    float fade = 1.0f, fadeStep = 0.0f;   // fading out: fade goes to 0 by fadeStep a sample
    bool released = false;
    float gainL = 0.0f, gainR = 0.0f;     // smoothed
    bool gainValid = false;
    float lastCutoff = -1.0f, lastRes = -1.0f;
    struct Svf { float a1 = 0, a2 = 0, a3 = 0, k = 1, ic1 = 0, ic2 = 0; float low (float); } fl, fr;
};

//==============================================================================
/** The Drum Sampler's pads: the note each plays, its drum name in Lathe's note notation, and
    what to call it. The notes are Lathe's drum notes (the Drums kits, the piano roll's drum
    names, the assistant's drum grids), so a drum part plays the same on either. */
struct Pad
{
    int note;
    const char* drum;    // "kick": the notation's name ("" for those it has no name for)
    const char* label;   // "Kick"
};
constexpr int kNumPads = 16;
const std::array<Pad, kNumPads>& pads();
/** The pad a note plays (0-based), or -1. Notes the General MIDI kit has more than one of (a
    second tom, splash and china cymbals) play the nearest pad. */
int padForNote (int note);
/** The note's name as the piano roll shows it, C3 = middle C: 36 is "C1". */
String noteName (int note);

/** A pad's controls: the parameter id for pad (0-based) and control, "p1tune". */
inline const StringArray& controlNames()
{
    static const StringArray names { "tune", "cents", "start", "end", "attack", "decay", "mode", "cutoff",
                                     "resonance", "velfilter", "level", "pan", "reverse", "choke" };
    return names;
}
inline String paramId (int pad, const String& control)   { return "p" + String (pad + 1) + control; }
} // namespace sampler

//==============================================================================
/** Drum Sampler: 16 pads, one sample each. Pads take files up to sampler::kPadLimits, copied
    into the project's Audio folder (DrumSamplerHooks::importSample) so the project, Save As
    and Lathe Cloud keep them like clips. */
class DrumSampler : public Device, public UsesAudioFiles, public UndoableSettings, private AudioProcessorParameter::Listener
{
public:
    DrumSampler();
    ~DrumSampler() override;

    // --- pads (message thread). Pads are 0-based here, 1-based where people see them.
    /** Puts a file on a pad: checks it (length, size, format), brings it into the project, loads
        it. Returns why it couldn't (and changes nothing), or empty. Not an undo step by itself:
        call edited() after. */
    String loadPad (int pad, const File&);
    void clearPad (int pad);
    /** Copies a pad's sample and controls onto another. */
    void copyPad (int from, int to);
    /** Pad from's sample and controls, as copied (for Paste), or {}. */
    struct Clip { std::shared_ptr<const sampler::Sample> sample; File file; std::map<String, float> values; };
    Clip copyOf (int pad) const;
    void paste (int pad, const Clip&);
    std::shared_ptr<const sampler::Sample> sampleOn (int pad) const;
    /** The file a pad plays: set even while it's missing (not pulled yet), so saving keeps it. */
    File fileOn (int pad) const;
    /** The first empty pad from `from` on (wrapping), or -1 if every pad has a sample. */
    int nextEmptyPad (int from = 0) const;
    /** A pad's control in its own units ("tune": semitones). */
    float control (int pad, const String& name) const   { return get (sampler::paramId (pad, name).toRawUTF8()); }
    void setControl (int pad, const String& name, float value)   { set (sampler::paramId (pad, name).toRawUTF8(), value); }
    /** Plays a pad now, as a note would (the panel's click). On = false ends it (for gated pads). */
    void audition (int pad, bool on, float velocity = 0.8f);
    /** Asks the panel to show a pad (the Drum Sequencer's Pad button): the panel picks it up when
        it opens, or on its next tick if it's open. -1: nothing asked. Message thread. */
    int padToShow = -1;
    /** The pad played last (lights up on the panel), and when (ms counter). */
    std::atomic<int> lastHit { -1 };
    std::atomic<uint32> lastHitTime { 0 };

    /** A deliberate change was made (a sample, a kit, a knob let go): it becomes an undo step,
        named `label`, through DrumSamplerHooks::edited. */
    void edited (const String& label);

    // --- kits: a kit is a folder in Lathe's Kits folder with its samples and a .lathekit file.
    struct Kit { String name; File file; bool starter = false; };
    /** The starter kits (rendered from Lathe's own Drums the first time) and the saved ones. */
    static std::vector<Kit> kits();
    static File kitsFolder();
    /** Where kitsFolder() is instead (tests); File() for the usual place in Lathe's folder. */
    static File& kitsFolderOverride();
    /** Saves every pad (samples and controls) and the output level as a kit. Returns an error
        or empty; `saved` is the kit file. */
    String saveKit (const String& name, File& saved);
    /** Loads a kit by name (any case) or file: every pad is replaced. Returns an error or empty. */
    String loadKit (const String& nameOrPath);
    String currentKit;   // the kit loaded last (until a pad changes), for the panel

    // --- Device
    String blurb() const override;
    std::vector<devices::Section> sections() const override   { return {}; }
    String statusLine() const override;
    AudioProcessorEditor* createEditor() override;
    int getNumPrograms() override;
    void setCurrentProgram (int) override;
    const String getProgramName (int) override;
    void prepareToPlay (double, int) override;
    void reset() override;
    double getTailLengthSeconds() const override   { return 1.0; }
    void processBlock (AudioBuffer<float>&, MidiBuffer&) override;
    void getStateInformation (MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // --- UsesAudioFiles, UndoableSettings
    std::vector<File> audioFiles() const override;
    void relinkAudioFiles (const std::map<String, File>& moved) override;
    MemoryBlock undoRecord() const override   { return record; }
    void restoreUndoRecord (const MemoryBlock&) override;

private:
    // A knob let go (or a menu or switch picked) on the panel, or by the assistant: an undo step.
    void parameterValueChanged (int, float) override {}
    void parameterGestureChanged (int index, bool starting) override;

    struct Bank;
    void publish (std::array<std::shared_ptr<const sampler::Sample>, sampler::kNumPads>);
    void freeOldBanks();
    const Bank* acquireBank();
    void noteOn (int pad, float velocity, int at);
    void noteOff (int pad);
    void readSettings();
    MemoryBlock stateWithFiles();

    std::array<std::shared_ptr<const sampler::Sample>, sampler::kNumPads> samples;   // message thread
    std::array<File, sampler::kNumPads> padFiles;
    std::vector<std::unique_ptr<const Bank>> banks;   // every bank not yet freed, the newest last
    std::atomic<const Bank*> published { nullptr }, inUse { nullptr }, inUsePrev { nullptr };
    const Bank* current = nullptr;                    // audio thread

    struct PadParams { std::array<std::atomic<float>*, 14> p {}; };
    std::array<PadParams, sampler::kNumPads> params;
    std::atomic<float>* outputLevel = nullptr;
    std::array<sampler::Settings, sampler::kNumPads> settings;
    std::array<int, sampler::kNumPads> chokeGroup {};
    std::array<sampler::Voice, 32> voices;
    uint64 voiceAge = 0;
    double sr = 48000.0;
    float outGain = 1.0f;
    bool outGainValid = false;
    std::vector<float> right = std::vector<float> (8192, 0.0f);

    AbstractFifo auditionFifo { 64 };
    std::array<int, 64> auditionEvents {};   // pad + 1 (on), -(pad + 1) (off), velocity in the high bits

    MemoryBlock record;   // UndoableSettings
};

/** What the app does for a Drum Sampler (the device doesn't know the project). Message thread.
    Unset (tests): files are used where they are and edits aren't undo steps. */
struct DrumSamplerHooks
{
    /** Brings a file into the project (a copy in its Audio folder, as a WAV at the project's
        rate). Returns the copy, or File() with `error` set. A file already in the project is
        returned as it is. */
    std::function<File (const File&, String& error)> importSample;
    /** A deliberate change: make it an undo step named `label`. */
    std::function<void (DrumSampler&, const String& label)> edited;
    /** For the panel's messages ("Drum Sampler pads take samples up to 30 seconds..."). */
    std::function<void (const String&)> showStatus;
    /** Opens the Drum Sequencer on this Drum Sampler's track, at a pad's lane. */
    std::function<void (DrumSampler&, int pad)> showInSequencer;
};
DrumSamplerHooks& drumSamplerHooks();

/** For the screenshot runs: the Simple 909 kit on its pads, from a temporary kits folder (never
    the person's own) and without copying anything into a project. */
void loadShowcaseKit (DrumSampler&);

/** Files dropped on a Drum Sampler's card or its track: onto the empty pads, in order, as one
    undo step. Returns what happened, for the status bar. */
String dropOntoDrumSampler (DrumSampler&, const Array<File>&);
} // namespace lathe::devices
