#pragma once

#include "Sampler.h"

namespace lathe::devices
{
/** Keys Sampler: one sample played across the keyboard, repitched from its root note (KeysSampler.cpp). */
std::unique_ptr<Device> makeKeysSampler();

namespace keys
{
/** The Keys Sampler takes samples up to 60 seconds or 50 MB, whichever comes first. */
inline constexpr sampler::Limits kLimits { 60.0, 50'000'000, "The Keys Sampler", "takes" };

/** Its controls (parameter ids), in their own units:
    root, low, high: notes (0-127, C3 = middle C = 60); start, end, loopstart, loopend: of the
    sample, 0..1; loop: on/off; xfade: the loop's crossfade, 0..0.5 of the loop; attack, decay,
    release, fattack, fdecay, frelease: ms; sustain, fsustain: 0..1; cutoff: Hz; resonance: 0..1;
    fenv: the filter envelope's amount, -1..1 (+-6 octaves); tune: semitones; fine: cents;
    velocity: how much velocity changes the level, 0..1; glide: ms (Mono); voices: 0 Poly,
    1 Mono; level: the output, dB. */
inline const StringArray& controlNames()
{
    static const StringArray names { "root", "low", "high", "start", "end", "loop", "loopstart", "loopend", "xfade",
                                     "attack", "decay", "sustain", "release", "cutoff", "resonance", "fenv",
                                     "fattack", "fdecay", "fsustain", "frelease", "tune", "fine", "velocity",
                                     "glide", "voices", "level" };
    return names;
}

/** The root note a sample plays, by its pitch (the Tuner's pitch detection over its first few
    seconds). note is -1 when there's no one clear pitch (a chord, noise, a drum). */
struct RootGuess
{
    int note = -1;
    float cents = 0.0f;   // how far off that note it is
};
RootGuess guessRoot (const sampler::Sample&);

/** A note's name as the piano roll shows it, C3 = middle C: 60 is "C3". */
String noteName (int note);
/** A note from a name ("C3", "f#2", "Bb4") or number (60, "60"); -1 if it isn't one. */
int noteFrom (const String&);
} // namespace keys

//==============================================================================
/** Keys Sampler: one sample, played across the keyboard from its root note, with a loop so held
    notes sustain, an amp and a filter envelope, and glide in Mono. It takes files up to
    keys::kLimits, copied into the project's Audio folder (KeysSamplerHooks::importSample) so the
    project, Save As and Lathe Cloud keep the sample like a clip's audio. */
class KeysSampler : public Device, public UsesAudioFiles, public UndoableSettings, private AudioProcessorParameter::Listener
{
public:
    KeysSampler();
    ~KeysSampler() override;

    // --- the sample (message thread)
    /** Checks a file (length, size, format), brings it into the project, loads it and guesses its
        root note (rootGuess says how that went). The start, end and loop points start afresh.
        Returns why it couldn't (and changes nothing), or empty. Not an undo step by itself: call
        edited() after. */
    String loadSample (const File&);
    void clearSample();
    std::shared_ptr<const sampler::Sample> sample() const   { return current; }
    /** The file it plays: set even while it's missing (not pulled yet), so saving keeps it. */
    File file() const   { return sampleFile; }
    /** What the last loadSample (or guessRootAgain) heard. */
    keys::RootGuess rootGuess;
    /** Guesses the root from the sample again and sets it. False (nothing changed) if there's no
        one clear pitch. */
    bool guessRootAgain();
    /** "Root A2, guessed from its pitch (12 cents sharp)." or why it couldn't guess. */
    String rootGuessText() const;

    /** A control in its own units ("tune": semitones). */
    float control (const String& name) const   { return get (name.toRawUTF8()); }
    void setControl (const String& name, float value)   { set (name.toRawUTF8(), value); }
    /** Plays a note now (the panel's keyboard). On = false ends it. */
    void audition (int note, bool on, float velocity = 0.8f);
    /** The notes sounding (held, not yet let go), for the panel's keyboard: bit n of word n / 64. */
    std::array<std::atomic<uint64>, 2> sounding {};

    /** A deliberate change was made (a sample, a preset, a knob let go): it becomes an undo step,
        named `label`, through KeysSamplerHooks::edited. */
    void edited (const String& label);

    // --- Device
    String blurb() const override;
    std::vector<devices::Section> sections() const override   { return {}; }
    std::vector<devices::Preset> presets() const override;
    bool isControlActive (const String& param) const override;
    AudioProcessorEditor* createEditor() override;
    void setCurrentProgram (int) override;
    void prepareToPlay (double, int) override;
    void reset() override;
    double getTailLengthSeconds() const override   { return 2.0; }
    void processBlock (AudioBuffer<float>&, MidiBuffer&) override;
    void getStateInformation (MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // --- UsesAudioFiles, UndoableSettings
    std::vector<File> audioFiles() const override;
    void relinkAudioFiles (const std::map<String, File>& moved) override;
    MemoryBlock undoRecord() const override   { return record; }
    void restoreUndoRecord (const MemoryBlock&) override;

    /** How one voice plays, read from the parameters once a block (audio thread). */
    struct Settings
    {
        int root = 60, low = 0, high = 127;
        float start = 0.0f, end = 1.0f;
        bool loop = false;
        float loopStart = 0.0f, loopEnd = 1.0f, xfade = 0.0f;
        float attackMs = 1.0f, decayMs = 300.0f, sustain = 1.0f, releaseMs = 200.0f;
        float cutoffHz = 20000.0f, resonance = 0.0f, filterEnv = 0.0f;
        float fAttackMs = 1.0f, fDecayMs = 300.0f, fSustain = 0.0f, fReleaseMs = 200.0f;
        float tune = 0.0f, fine = 0.0f, velocity = 1.0f, glideMs = 0.0f;
        bool mono = false;
    };

    class Voice;

private:
    void parameterValueChanged (int, float) override {}
    void parameterGestureChanged (int index, bool starting) override;

    struct Held;
    void publish();
    void freeOld();
    const Held* acquire();
    void readSettings();
    void noteOn (int note, float velocity);
    void noteOff (int note);
    void pedal (bool down);
    void startVoice (int note, float velocity, float fromPitch);
    MemoryBlock stateWithFiles();

    std::shared_ptr<const sampler::Sample> current;   // message thread
    File sampleFile;
    std::vector<std::unique_ptr<const Held>> helds;   // every one not yet freed, the newest last
    std::atomic<const Held*> published { nullptr }, inUse { nullptr }, inUsePrev { nullptr };
    const Held* playing = nullptr;                    // audio thread

    std::vector<std::atomic<float>*> params;   // in controlNames() order
    Settings settings;
    std::vector<std::unique_ptr<Voice>> voices;
    uint64 voiceAge = 0;
    double sr = 48000.0;
    float outGain = 1.0f;
    bool outGainValid = false;
    std::vector<float> right = std::vector<float> (8192, 0.0f);

    // Mono: the notes held, the last first; and the pitch the last note played at (for glide).
    std::array<int, 128> stack {};
    std::array<float, 128> stackVelocity {};
    int stackSize = 0;
    int lastNote = -1;
    // The sustain pedal: notes let go while it's down end when it comes up.
    bool pedalDown = false;
    std::array<bool, 128> deferred {};

    AbstractFifo auditionFifo { 64 };
    std::array<int, 64> auditionEvents {};   // note + 1 (on), -(note + 1) (off), velocity in the high bits

    MemoryBlock record;   // UndoableSettings
};

/** What the app does for a Keys Sampler (the device doesn't know the project). Message thread.
    Unset (tests): files are used where they are and edits aren't undo steps. */
struct KeysSamplerHooks
{
    /** Brings a file into the project (as the Drum Sampler's hook does). */
    std::function<File (const File&, String& error)> importSample;
    /** A deliberate change: make it an undo step named `label`. */
    std::function<void (KeysSampler&, const String& label)> edited;
    /** For the panel's messages. */
    std::function<void (const String&)> showStatus;
};
KeysSamplerHooks& keysSamplerHooks();

/** For the screenshot runs: a note of Lathe's own Piano, rendered into a temporary file (never
    the person's own folders) and loaded, without copying anything into a project. */
void loadShowcaseSample (KeysSampler&);

/** Files dropped on a Keys Sampler's card or its track: the first audio file becomes its sample,
    as one undo step. Returns what happened, for the status bar. */
String dropOntoKeysSampler (KeysSampler&, const Array<File>&);
} // namespace lathe::devices
