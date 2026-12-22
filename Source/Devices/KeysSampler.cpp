// Keys Sampler: one sample played across the keyboard, repitched from its root note. Built on the
// Drum Sampler's sample engine (Sampler.h: loading, the cap check, the project's import hook and
// the files in the saved state), with its own voice: a loop, an amp and a filter envelope, glide.

#include "KeysSampler.h"
#include "Instruments.h"
#include "Tuner.h"

namespace lathe::devices
{
//==============================================================================
namespace keys
{
String noteName (int note)   { return sampler::noteName (note); }

int noteFrom (const String& raw)
{
    const auto text = raw.trim().toLowerCase().removeCharacters (" ");
    if (text.isEmpty())
        return -1;
    if (text.containsOnly ("0123456789"))
    {
        const int n = text.getIntValue();
        return n >= 0 && n <= 127 ? n : -1;
    }
    static const std::map<juce_wchar, int> steps { { 'c', 0 }, { 'd', 2 }, { 'e', 4 }, { 'f', 5 }, { 'g', 7 }, { 'a', 9 }, { 'b', 11 } };
    auto it = steps.find (text[0]);
    if (it == steps.end())
        return -1;
    int semitone = it->second;
    auto rest = text.substring (1);
    while (rest.isNotEmpty() && (rest[0] == '#' || rest[0] == 'b' || rest[0] == (juce_wchar) 0x266f || rest[0] == (juce_wchar) 0x266d))
    {
        semitone += (rest[0] == '#' || rest[0] == (juce_wchar) 0x266f) ? 1 : -1;
        rest = rest.substring (1);
    }
    if (rest.isEmpty() || ! rest.trimCharactersAtStart ("-").containsOnly ("0123456789") || rest.trimCharactersAtStart ("-").isEmpty())
        return -1;
    const int octave = rest.getIntValue();
    const int n = (octave + 2) * 12 + semitone;   // C3 = 60
    return n >= 0 && n <= 127 ? n : -1;
}

RootGuess guessRoot (const sampler::Sample& s)
{
    RootGuess g;
    const int len = s.length();
    const double rate = s.rate;
    if (len < 1024 || rate <= 0.0)
        return g;
    // A mono mix of its first few seconds, past the attack (which is often noise).
    const int skip = len > (int) (rate * 0.25) ? (int) (rate * 0.03) : 0;
    const int use = jmin (len - skip, (int) (rate * 3.0));
    if (use < 1024)
        return g;
    std::vector<float> mono ((size_t) use, 0.0f);
    const int channels = s.audio.getNumChannels();
    for (int ch = 0; ch < channels; ++ch)
    {
        const float* d = s.audio.getReadPointer (ch, skip);
        for (int i = 0; i < use; ++i)
            mono[(size_t) i] += d[i] / (float) channels;
    }
    const int window = jmin (use, rate > 60000.0 ? 8192 : 4096);
    const int hop = jmax (window / 2, (use - window) / 12 + 1);
    std::vector<float> work, heard;
    int audible = 0;
    for (int at = 0; at + window <= use; at += hop)
    {
        const auto r = tuner::detect (mono.data() + at, window, rate, work, 27.0f, 2100.0f);
        if (r.level >= 1.0e-3f)
            ++audible;
        if (r.hz > 0.0f && r.clarity >= 0.75f)
            heard.push_back ((float) (69.0 + 12.0 * std::log2 ((double) r.hz / 440.0)));
    }
    if (heard.empty())
        return g;
    auto sorted = heard;
    std::sort (sorted.begin(), sorted.end());
    const float median = sorted[sorted.size() / 2];
    double sum = 0.0;
    int agree = 0;
    for (auto n : heard)
        if (std::abs (n - median) <= 0.5f)
        {
            sum += n;
            ++agree;
        }
    // At least half of what it can hear has to be that one pitch.
    if (agree * 2 < jmax (1, audible))
        return g;
    const double exact = sum / agree;
    g.note = jlimit (0, 127, (int) std::lround (exact));
    g.cents = (float) ((exact - g.note) * 100.0);
    return g;
}
} // namespace keys

//==============================================================================
// One note: plays the sample from Start, repitched, around the loop while it's held (and while
// it's let go), through the amp envelope and a low-pass with its own envelope. Everything moves
// per sample, so it plays the same in any size of block. Audio thread; no allocation.
class KeysSampler::Voice
{
public:
    struct Env
    {
        enum Stage { off, attack, decay, sustain, release };
        Stage stage = off;
        float level = 0.0f;
    };
    struct EnvRates
    {
        float attackStep = 2.0f, decayCoef = 0.0f, sustain = 1.0f, releaseCoef = 0.0f;
        static EnvRates of (float attackMs, float decayMs, float sustain, float releaseMs, double rate, float minAttackMs = 0.0f)
        {
            EnvRates e;
            const double a = jmax ((double) attackMs, (double) minAttackMs) * 0.001 * rate;
            e.attackStep = a >= 1.0 ? (float) (1.0 / a) : 2.0f;
            e.decayCoef = (float) std::exp (-6.9077553 / jmax (1.0, (double) decayMs * 0.001 * rate));     // -60 dB at decayMs
            e.sustain = jlimit (0.0f, 1.0f, sustain);
            e.releaseCoef = (float) std::exp (-6.9077553 / jmax (1.0, (double) releaseMs * 0.001 * rate));
            return e;
        }
    };
    static float step (Env& e, const EnvRates& r)
    {
        switch (e.stage)
        {
            case Env::attack:
                e.level += r.attackStep;
                if (e.level >= 1.0f)
                {
                    e.level = 1.0f;
                    e.stage = Env::decay;
                }
                break;
            case Env::decay:
                e.level = r.sustain + (e.level - r.sustain) * r.decayCoef;
                if (std::abs (e.level - r.sustain) < 1.0e-5f)
                {
                    e.level = r.sustain;
                    e.stage = Env::sustain;
                }
                break;
            case Env::sustain:
                e.level = r.sustain;
                break;
            case Env::release:
                e.level *= r.releaseCoef;
                if (e.level < 1.0e-4f)
                {
                    e.level = 0.0f;
                    e.stage = Env::off;
                }
                break;
            case Env::off:
                break;
        }
        return e.level;
    }

    void start (const sampler::Sample& s, int n, float vel, float fromPitch, const Settings& set, double sampleRate)
    {
        sample = &s;
        rate = sampleRate;
        note = n;
        const int len = s.length();
        pos = (double) jlimit (0, len - 2, (int) std::floor (jlimit (0.0f, 1.0f, set.start) * (float) len));
        startedMidway = pos > 0.0;
        pitch = fromPitch;
        glideTo (n, set.glideMs);
        velGain = std::pow (jlimit (0.0f, 1.0f, vel), 1.5f * jlimit (0.0f, 1.0f, set.velocity));
        amp = {};
        filt = {};
        amp.stage = filt.stage = Env::attack;
        fade = 1.0f;
        fadeStep = 0.0f;
        released = false;
        time = 0;
        coefValid = false;
        fl = fr = Svf();
    }

    /** To another note: in glideMs, or at once (Mono, a legato note). */
    void glideTo (int n, float glideMs)
    {
        note = n;
        target = (float) n;
        const double samples = (double) glideMs * 0.001 * rate;
        if (samples >= 1.0 && std::abs (target - pitch) > 1.0e-6f)
            glideStep = (float) (std::abs (target - pitch) / samples);
        else
        {
            pitch = target;
            glideStep = 0.0f;
        }
    }

    void release()
    {
        released = true;
        if (amp.stage != Env::off)
            amp.stage = Env::release;
        if (filt.stage != Env::off)
            filt.stage = Env::release;
    }

    void fadeOut (float ms)
    {
        const float s = 1.0f / jmax (1.0f, ms * 0.001f * (float) rate);
        if (s > fadeStep)
            fadeStep = s;
    }

    bool isActive() const noexcept     { return sample != nullptr; }
    bool isHeld() const noexcept       { return sample != nullptr && ! released && fadeStep <= 0.0f; }
    const sampler::Sample* playing() const noexcept   { return sample; }
    void stop() noexcept               { sample = nullptr; }
    float currentPitch() const noexcept   { return pitch; }
    int note = -1;
    uint64 age = 0;

    void render (float* l, float* r, int n, const Settings& set)
    {
        if (sample == nullptr)
            return;
        const auto& s = *sample;
        const int len = s.length();
        const float* src[2] { s.audio.getReadPointer (0), s.audio.getReadPointer (jmin (1, s.audio.getNumChannels() - 1)) };
        const bool stereo = s.audio.getNumChannels() > 1;

        // Start to end, and the loop inside it.
        const int s0 = jlimit (0, len - 2, (int) std::floor (jlimit (0.0f, 1.0f, set.start) * (float) len));
        const int s1 = jlimit (s0 + 2, len, (int) std::ceil (jlimit (0.0f, 1.0f, set.end) * (float) len));
        const int ls = jlimit (s0, s1, (int) std::floor (jlimit (0.0f, 1.0f, set.loopStart) * (float) len));
        const int le = jlimit (s0, s1, (int) std::ceil (jlimit (0.0f, 1.0f, set.loopEnd) * (float) len));
        const bool looping = set.loop && le - ls >= 32;
        const double loopLen = (double) (le - ls);
        // The crossfade: the end of the loop fades into what comes just before its start, so
        // the jump back lands where the sound already is.
        const double xf = looping ? jmin (jlimit (0.0, 0.5, (double) set.xfade) * loopLen, (double) ls) : 0.0;

        const double baseRatio = s.rate / rate;
        const double offset = (double) set.tune + (double) set.fine * 0.01 - (double) set.root;
        auto incFor = [baseRatio, offset] (float p) { return baseRatio * std::exp2 (((double) p + offset) / 12.0); };
        double inc = incFor (pitch);

        const auto ampRates = EnvRates::of (set.attackMs, set.decayMs, set.sustain, set.releaseMs, rate, startedMidway ? 0.5f : 0.0f);
        const auto filtRates = EnvRates::of (set.fAttackMs, set.fDecayMs, set.fSustain, set.fReleaseMs, rate);
        const bool filtering = set.cutoffHz < 19500.0f || set.resonance > 0.001f || std::abs (set.filterEnv) > 1.0e-4f;
        if (! filtering)
            coefValid = false;
        const float k = 1.414f - 1.3f * jlimit (0.0f, 1.0f, set.resonance);
        const double outFade = 0.002 * rate;

        auto read = [len] (const float* d, double at)
        {
            // 4-point Hermite between the samples either side.
            const int i = (int) std::floor (at);
            const float t = (float) (at - i);
            auto x = [d, len] (int q) { return d[jlimit (0, len - 1, q)]; };
            const float xm1 = x (i - 1), x0 = x (i), x1 = x (i + 1), x2 = x (i + 2);
            const float c1 = 0.5f * (x1 - xm1), c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
            return ((c3 * t + c2) * t + c1) * t + x0;
        };

        for (int i = 0; i < n; ++i)
        {
            if (glideStep > 0.0f)
            {
                if (std::abs (target - pitch) <= glideStep)
                {
                    pitch = target;
                    glideStep = 0.0f;
                }
                else
                    pitch += target > pitch ? glideStep : -glideStep;
                inc = incFor (pitch);
            }

            float env = step (amp, ampRates);
            const float fenv = step (filt, filtRates);
            if (amp.stage == Env::off || (amp.stage == Env::sustain && ampRates.sustain <= 0.0f))
            {
                sample = nullptr;
                return;
            }

            if (! looping)
            {
                const double remaining = (double) s1 - pos;
                if (remaining <= 0.0)
                {
                    sample = nullptr;
                    return;
                }
                if (s1 < len && remaining < outFade * inc)
                    env *= (float) (remaining / (outFade * inc));
            }
            env *= fade * velGain;

            float a = read (src[0], pos), b = stereo ? read (src[1], pos) : a;
            if (looping && xf > 0.0 && pos > (double) le - xf)
            {
                const float t = (float) ((pos - ((double) le - xf)) / xf);
                const double back = pos - loopLen;
                a = a * (1.0f - t) + read (src[0], back) * t;
                b = stereo ? b * (1.0f - t) + read (src[1], back) * t : a;
            }

            if (filtering)
            {
                if (! coefValid || (time & 7) == 0)
                {
                    const float cutoff = jlimit (20.0f, (float) rate * 0.45f, set.cutoffHz * std::exp2 (6.0f * set.filterEnv * fenv));
                    const float g = std::tan (MathConstants<float>::pi * cutoff / (float) rate);
                    for (auto* f : { &fl, &fr })
                    {
                        f->k = k;
                        f->a1 = 1.0f / (1.0f + g * (g + k));
                        f->a2 = g * f->a1;
                        f->a3 = g * f->a2;
                    }
                    coefValid = true;
                }
                a = fl.low (a);
                b = stereo ? fr.low (b) : a;
            }

            l[i] += a * env;
            r[i] += b * env;

            pos += inc;
            if (looping)
                while (pos >= (double) le)
                    pos -= loopLen;
            ++time;
            if (fadeStep > 0.0f)
            {
                fade -= fadeStep;
                if (fade <= 0.0f)
                {
                    sample = nullptr;
                    return;
                }
            }
        }
    }

private:
    struct Svf
    {
        float a1 = 0, a2 = 0, a3 = 0, k = 1, ic1 = 0, ic2 = 0;
        float low (float v0)
        {
            const float v3 = v0 - ic2;
            const float v1 = a1 * ic1 + a2 * v3;
            const float v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0f * v1 - ic1;
            ic2 = 2.0f * v2 - ic2;
            return v2;
        }
    };

    const sampler::Sample* sample = nullptr;
    double rate = 48000.0, pos = 0.0;
    bool startedMidway = false;
    float pitch = 60.0f, target = 60.0f, glideStep = 0.0f;
    float velGain = 1.0f;
    Env amp, filt;
    float fade = 1.0f, fadeStep = 0.0f;
    bool released = false;
    int64 time = 0;
    bool coefValid = false;
    Svf fl, fr;
};

//==============================================================================
KeysSamplerHooks& keysSamplerHooks()
{
    static KeysSamplerHooks hooks;
    return hooks;
}

struct KeysSampler::Held
{
    std::shared_ptr<const sampler::Sample> sample;
};

namespace
{
String signedText (float v, const char* unit)
{
    const int r = roundToInt (v);
    return (r > 0 ? "+" : "") + String (r) + unit;
}

String percentText (float v)   { return String (v * 100.0f, v < 0.1f ? 1 : 0) + "%"; }
String wholePercent (float v)  { return String (roundToInt (v * 100.0f)) + "%"; }
String timeText (float ms)     { return ms < 1000.0f ? msText (ms) : secondsText (ms * 0.001f); }

AudioProcessorValueTreeState::ParameterLayout keysLayout()
{
    AudioProcessorValueTreeState::ParameterLayout l;
    auto num = [&l] (const char* id, const char* name, NormalisableRange<float> range, float def, std::function<String (float)> text,
                     std::function<float (const String&)> fromText = {})
    {
        if (! fromText)
            fromText = [] (const String& s) { return s.getFloatValue(); };
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, range, def,
            AudioParameterFloatAttributes().withStringFromValueFunction ([text] (float v, int) { return text (v); })
                                           .withValueFromStringFunction (fromText)));
    };
    auto note = [&num] (const char* id, const char* name, int def)
    {
        num (id, name, { 0.0f, 127.0f, 1.0f }, (float) def, [] (float v) { return keys::noteName (roundToInt (v)); },
             [] (const String& s) { const int n = keys::noteFrom (s); return n >= 0 ? (float) n : s.getFloatValue(); });
    };
    note ("root", "Root", 60);
    note ("low", "Lowest key", 0);
    note ("high", "Highest key", 127);
    num ("start", "Start", { 0.0f, 1.0f }, 0.0f, percentText);
    num ("end", "End", { 0.0f, 1.0f }, 1.0f, percentText);
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "loop", 1 }, "Loop", false));
    num ("loopstart", "Loop start", { 0.0f, 1.0f }, 0.0f, percentText);
    num ("loopend", "Loop end", { 0.0f, 1.0f }, 1.0f, percentText);
    num ("xfade", "Crossfade", { 0.0f, 0.5f }, 0.0f, wholePercent);
    num ("attack", "Attack", { 0.0f, 10000.0f, 0.0f, 0.3f }, 1.0f, timeText);
    num ("decay", "Decay", { 1.0f, 20000.0f, 0.0f, 0.3f }, 300.0f, timeText);
    num ("sustain", "Sustain", { 0.0f, 1.0f }, 1.0f, wholePercent);
    num ("release", "Release", { 1.0f, 20000.0f, 0.0f, 0.3f }, 200.0f, timeText);
    num ("cutoff", "Cutoff", { 20.0f, 20000.0f, 0.0f, 0.25f }, 20000.0f, [] (float v) { return v >= 19999.0f ? String ("Open") : hzText (v); });
    num ("resonance", "Resonance", { 0.0f, 1.0f }, 0.0f, wholePercent);
    num ("fenv", "Filter envelope", { -1.0f, 1.0f }, 0.0f, [] (float v) { return signedText (v * 100.0f, "%"); });
    num ("fattack", "Filter attack", { 0.0f, 10000.0f, 0.0f, 0.3f }, 1.0f, timeText);
    num ("fdecay", "Filter decay", { 1.0f, 20000.0f, 0.0f, 0.3f }, 300.0f, timeText);
    num ("fsustain", "Filter sustain", { 0.0f, 1.0f }, 0.0f, wholePercent);
    num ("frelease", "Filter release", { 1.0f, 20000.0f, 0.0f, 0.3f }, 200.0f, timeText);
    num ("tune", "Tune", { -48.0f, 48.0f, 1.0f }, 0.0f, [] (float v) { return signedText (v, " st"); });
    num ("fine", "Fine", { -100.0f, 100.0f, 1.0f }, 0.0f, [] (float v) { return signedText (v, " ct"); });
    num ("velocity", "Velocity", { 0.0f, 1.0f }, 1.0f, wholePercent);
    num ("glide", "Glide", { 0.0f, 5000.0f, 0.0f, 0.35f }, 0.0f, [] (float v) { return v < 0.5f ? String ("Off") : timeText (v); });
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "voices", 1 }, "Voices", StringArray { "Poly", "Mono" }, 0));
    l.add (decibels ("level", "Level", -24.0f, 6.0f, 0.0f));
    return l;
}
} // namespace

//==============================================================================
KeysSampler::KeysSampler() : Device ("keyssampler", "Keys Sampler", Kind::instrument, keysLayout())
{
    for (auto& name : keys::controlNames())
        params.push_back (state.getRawParameterValue (name));
    for (int i = 0; i < 32; ++i)
        voices.push_back (std::make_unique<Voice>());
    for (auto* p : getParameters())
        p->addListener (this);
    publish();
    record = stateWithFiles();
}

KeysSampler::~KeysSampler()
{
    for (auto* p : getParameters())
        p->removeListener (this);
    for (auto& v : voices)
        v->stop();
}

void KeysSampler::parameterGestureChanged (int index, bool starting)
{
    if (starting || ! MessageManager::getInstance()->isThisTheMessageThread())
        return;
    if (auto* p = getParameters()[index])
        edited ("Keys Sampler: " + p->getName (64) + " " + p->getCurrentValueAsText());
}

String KeysSampler::blurb() const
{
    return "One sample across the keyboard: a loop to hold notes, envelopes, a filter and glide.";
}

std::unique_ptr<Device> makeKeysSampler()   { return std::make_unique<KeysSampler>(); }

bool KeysSampler::isControlActive (const String& p) const
{
    if (p == "glide")
        return get ("voices") >= 0.5f;
    if (p == "loopstart" || p == "loopend" || p == "xfade")
        return get ("loop") >= 0.5f;
    if (p == "fattack" || p == "fdecay" || p == "fsustain" || p == "frelease")
        return std::abs (get ("fenv")) > 1.0e-4f;
    return true;
}

std::vector<devices::Preset> KeysSampler::presets() const
{
    // Settings of the sound, not of the sample: the root, keys, start, end and loop stay put.
    auto preset = [] (const char* name, std::vector<std::pair<const char*, float>> changes)
    {
        std::vector<std::pair<const char*, float>> values {
            { "attack", 1.0f }, { "decay", 300.0f }, { "sustain", 1.0f }, { "release", 200.0f },
            { "cutoff", 20000.0f }, { "resonance", 0.0f }, { "fenv", 0.0f },
            { "fattack", 1.0f }, { "fdecay", 300.0f }, { "fsustain", 0.0f }, { "frelease", 200.0f },
            { "tune", 0.0f }, { "fine", 0.0f }, { "velocity", 1.0f }, { "glide", 0.0f }, { "voices", 0.0f }, { "level", 0.0f } };
        for (auto& [id, v] : changes)
            for (auto& [vid, value] : values)
                if (String (vid) == id)
                    value = v;
        return devices::Preset { name, values };
    };
    return {
        preset ("Init", {}),
        preset ("Keys", { { "attack", 2.0f }, { "decay", 1500.0f }, { "sustain", 0.55f }, { "release", 450.0f },
                          { "cutoff", 9000.0f }, { "fenv", 0.2f }, { "fdecay", 900.0f } }),
        preset ("Pad", { { "attack", 650.0f }, { "decay", 2500.0f }, { "sustain", 0.8f }, { "release", 1800.0f },
                         { "cutoff", 2800.0f }, { "resonance", 0.15f }, { "fenv", 0.25f }, { "fattack", 1500.0f },
                         { "fdecay", 3000.0f }, { "fsustain", 0.4f }, { "frelease", 1800.0f }, { "velocity", 0.4f } }),
        preset ("Pluck", { { "attack", 0.0f }, { "decay", 380.0f }, { "sustain", 0.0f }, { "release", 250.0f },
                           { "cutoff", 1200.0f }, { "resonance", 0.3f }, { "fenv", 0.55f }, { "fdecay", 260.0f } }),
        preset ("Swell", { { "attack", 1600.0f }, { "decay", 1000.0f }, { "sustain", 1.0f }, { "release", 1500.0f },
                           { "velocity", 0.3f } }),
        preset ("Mono Lead", { { "attack", 3.0f }, { "decay", 450.0f }, { "sustain", 0.8f }, { "release", 160.0f },
                               { "cutoff", 5000.0f }, { "resonance", 0.25f }, { "fenv", 0.3f }, { "fdecay", 400.0f },
                               { "fsustain", 0.3f }, { "glide", 80.0f }, { "voices", 1.0f } }),
        preset ("Mono Bass", { { "attack", 0.0f }, { "decay", 500.0f }, { "sustain", 0.7f }, { "release", 90.0f },
                               { "cutoff", 900.0f }, { "resonance", 0.2f }, { "fenv", 0.5f }, { "fdecay", 220.0f },
                               { "fsustain", 0.2f }, { "glide", 40.0f }, { "voices", 1.0f } }) };
}

void KeysSampler::setCurrentProgram (int i)
{
    const auto list = presets();
    if (! isPositiveAndBelow (i, (int) list.size()))
        return;
    Device::setCurrentProgram (i);
    edited ("Keys Sampler: " + String (list[(size_t) i].name) + " preset");
}

//==============================================================================
// The sample the audio thread plays, swapped in whole. The message thread frees an old one only
// once the audio thread is past it (as the Drum Sampler's banks: inUse, and inUsePrev while
// notes from the one it left fade out).

void KeysSampler::publish()
{
    auto h = std::make_unique<Held>();
    h->sample = current;
    published.store (h.get());
    helds.push_back (std::move (h));
    freeOld();
}

void KeysSampler::freeOld()
{
    const auto* keep = published.load();
    for (auto it = helds.begin(); it != helds.end();)
    {
        const auto* h = it->get();
        if (h != keep && h != inUse.load() && h != inUsePrev.load())
            it = helds.erase (it);
        else
            ++it;
    }
}

const KeysSampler::Held* KeysSampler::acquire()
{
    const auto* p = published.load();
    const auto* now = playing != nullptr ? playing->sample.get() : nullptr;
    if (p == playing)
    {
        if (inUsePrev.load() != nullptr)
        {
            bool stillPlaying = false;
            for (auto& v : voices)
                if (v->isActive() && v->playing() != now)
                    stillPlaying = true;
            if (! stillPlaying)
                inUsePrev.store (nullptr);
        }
        return playing;
    }
    // Anything older than the one we're leaving goes now; the one we're leaving stays while its
    // notes fade.
    for (auto& v : voices)
        if (v->isActive() && v->playing() != now)
            v->stop();
    inUsePrev.store (playing);
    for (;;)
    {
        inUse.store (p);
        const auto* again = published.load();
        if (again == p)
            break;
        p = again;
    }
    for (auto& v : voices)
        if (v->isActive() && v->playing() != p->sample.get())
            v->fadeOut (5.0f);
    playing = p;
    return playing;
}

//==============================================================================
void KeysSampler::prepareToPlay (double rate, int block)
{
    sr = rate;
    if ((int) right.size() < block)
        right.resize ((size_t) block);
    reset();
}

void KeysSampler::reset()
{
    for (auto& v : voices)
        v->stop();
    outGainValid = false;
    stackSize = 0;
    lastNote = -1;
    pedalDown = false;
    deferred.fill (false);
    for (auto& w : sounding)
        w.store (0);
}

void KeysSampler::readSettings()
{
    auto v = [this] (int i) { return params[(size_t) i]->load (std::memory_order_relaxed); };
    auto& s = settings;
    s.root = roundToInt (v (0));
    s.low = roundToInt (v (1));
    s.high = roundToInt (v (2));
    s.start = v (3);
    s.end = v (4);
    s.loop = v (5) >= 0.5f;
    s.loopStart = v (6);
    s.loopEnd = v (7);
    s.xfade = v (8);
    s.attackMs = v (9);
    s.decayMs = v (10);
    s.sustain = v (11);
    s.releaseMs = v (12);
    s.cutoffHz = v (13);
    s.resonance = v (14);
    s.filterEnv = v (15);
    s.fAttackMs = v (16);
    s.fDecayMs = v (17);
    s.fSustain = v (18);
    s.fReleaseMs = v (19);
    s.tune = v (20);
    s.fine = v (21);
    s.velocity = v (22);
    s.glideMs = v (23);
    s.mono = v (24) >= 0.5f;
}

void KeysSampler::startVoice (int note, float velocity, float fromPitch)
{
    Voice* free = nullptr;
    for (auto& v : voices)
        if (! v->isActive())
        {
            free = v.get();
            break;
        }
    if (free == nullptr)
    {
        free = voices[0].get();
        for (auto& v : voices)
            if (v->age < free->age)
                free = v.get();
    }
    free->start (*playing->sample, note, velocity, fromPitch, settings, sr);
    free->age = ++voiceAge;
}

void KeysSampler::noteOn (int note, float velocity)
{
    if (playing == nullptr || playing->sample == nullptr || ! isPositiveAndBelow (note, 128))
        return;
    if (note < settings.low || note > settings.high)
        return;
    deferred[(size_t) note] = false;

    if (settings.mono)
    {
        // The notes held, newest on top.
        for (int i = 0; i < stackSize; ++i)
            if (stack[(size_t) i] == note)
            {
                for (int j = i; j < stackSize - 1; ++j)
                {
                    stack[(size_t) j] = stack[(size_t) j + 1];
                    stackVelocity[(size_t) j] = stackVelocity[(size_t) j + 1];
                }
                --stackSize;
                break;
            }
        if (stackSize < 128)
        {
            stack[(size_t) stackSize] = note;
            stackVelocity[(size_t) stackSize] = velocity;
            ++stackSize;
        }
        // A note held already: legato, it glides over without starting again.
        for (auto& v : voices)
            if (v->isHeld())
            {
                v->glideTo (note, settings.glideMs);
                lastNote = note;
                return;
            }
        // None held: one that's letting go fades, and the new one glides from the last note.
        for (auto& v : voices)
            if (v->isActive())
                v->fadeOut (3.0f);
        const float from = settings.glideMs >= 0.5f && lastNote >= 0 ? (float) lastNote : (float) note;
        startVoice (note, velocity, from);
        lastNote = note;
        return;
    }

    for (auto& v : voices)
        if (v->isHeld() && v->note == note)
            v->release();   // the same note again: the old one lets go
    startVoice (note, velocity, (float) note);
    lastNote = note;
}

void KeysSampler::noteOff (int note)
{
    if (! isPositiveAndBelow (note, 128))
        return;
    if (pedalDown)
    {
        deferred[(size_t) note] = true;
        return;
    }
    if (settings.mono)
    {
        for (int i = 0; i < stackSize; ++i)
            if (stack[(size_t) i] == note)
            {
                for (int j = i; j < stackSize - 1; ++j)
                {
                    stack[(size_t) j] = stack[(size_t) j + 1];
                    stackVelocity[(size_t) j] = stackVelocity[(size_t) j + 1];
                }
                --stackSize;
                break;
            }
        for (auto& v : voices)
            if (v->isHeld() && v->note == note)
            {
                // Back to the note still held under it, or let go.
                if (stackSize > 0)
                {
                    v->glideTo (stack[(size_t) stackSize - 1], settings.glideMs);
                    lastNote = stack[(size_t) stackSize - 1];
                }
                else
                    v->release();
            }
        return;
    }
    for (auto& v : voices)
        if (v->isHeld() && v->note == note)
            v->release();
}

void KeysSampler::pedal (bool down)
{
    pedalDown = down;
    if (! down)
        for (int n = 0; n < 128; ++n)
            if (deferred[(size_t) n])
            {
                deferred[(size_t) n] = false;
                noteOff (n);
            }
}

void KeysSampler::processBlock (AudioBuffer<float>& buffer, MidiBuffer& midi)
{
    ScopedNoDenormals noDenormals;
    buffer.clear();
    const int n = buffer.getNumSamples();
    if (n == 0 || buffer.getNumChannels() == 0)
        return;
    if (right.size() < (size_t) n)
        right.resize ((size_t) n);   // only if the host lied about the block size
    std::fill (right.begin(), right.begin() + n, 0.0f);

    acquire();
    readSettings();

    // The panel's keyboard, at the start of the block.
    {
        const auto scope = auditionFifo.read (auditionFifo.getNumReady());
        auto apply = [this] (int start, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                const int e = auditionEvents[(size_t) (start + i)];
                const int note = (std::abs (e) & 0xff) - 1;
                if (e > 0)
                    noteOn (note, (float) (e >> 8) / 127.0f);
                else
                    noteOff (note);
            }
        };
        apply (scope.startIndex1, scope.blockSize1);
        apply (scope.startIndex2, scope.blockSize2);
    }

    float* l = buffer.getWritePointer (0);
    float* r = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : right.data();
    synth::withMidi (n, midi, [&] (int from, int to)
    {
        for (auto& v : voices)
            if (v->isActive())
                v->render (l + from, r + from, to - from, settings);
    },
    [&] (const MidiMessage& m)
    {
        if (m.isNoteOn())
            noteOn (m.getNoteNumber(), m.getFloatVelocity());
        else if (m.isNoteOff())
            noteOff (m.getNoteNumber());
        else if (m.isSustainPedalOn())
            pedal (true);
        else if (m.isSustainPedalOff())
            pedal (false);
        // All notes off (a loop jump, Stop) lets every note go, pedal and all: they ring out
        // through their release. All sound off silences them at once.
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            for (auto& v : voices)
            {
                if (! v->isActive())
                    continue;
                if (m.isAllSoundOff())
                    v->fadeOut (3.0f);
                else
                    v->release();
            }
            stackSize = 0;
            pedalDown = false;
            deferred.fill (false);
        }
    });

    // The output level, smoothed per sample (so it's the same in any size of block).
    const float target = Decibels::decibelsToGain (params.back()->load (std::memory_order_relaxed), -100.0f);
    if (! outGainValid)
    {
        outGain = target;
        outGainValid = true;
    }
    const float smooth = 1.0f - std::exp (-1.0f / (0.005f * (float) sr));
    for (int i = 0; i < n; ++i)
    {
        outGain += (target - outGain) * smooth;
        l[i] *= outGain;
        r[i] *= outGain;
    }
    if (buffer.getNumChannels() == 1)
        for (int i = 0; i < n; ++i)
            l[i] = 0.5f * (l[i] + r[i]);

    // What's sounding, for the panel's keyboard.
    uint64 bits[2] { 0, 0 };
    for (auto& v : voices)
        if (v->isHeld() && isPositiveAndBelow (v->note, 128))
            bits[v->note / 64] |= (uint64) 1 << (v->note % 64);
    sounding[0].store (bits[0], std::memory_order_relaxed);
    sounding[1].store (bits[1], std::memory_order_relaxed);
}

void KeysSampler::audition (int note, bool on, float velocity)
{
    if (! isPositiveAndBelow (note, 128))
        return;
    const auto scope = auditionFifo.write (1);
    const int e = on ? (note + 1) | (jlimit (1, 127, roundToInt (velocity * 127.0f)) << 8) : -(note + 1);
    if (scope.blockSize1 > 0) auditionEvents[(size_t) scope.startIndex1] = e;
    else if (scope.blockSize2 > 0) auditionEvents[(size_t) scope.startIndex2] = e;
}

//==============================================================================
String KeysSampler::loadSample (const File& f)
{
    if (auto why = sampler::checkFile (f, keys::kLimits); why.isNotEmpty())
        return why;
    String error;
    File inProject = f;
    bool copied = false;
    if (auto& hook = keysSamplerHooks().importSample)
    {
        inProject = hook (f, error);
        if (inProject == File())
            return error.isNotEmpty() ? error : "Lathe couldn't copy " + f.getFileName() + " into the project.";
        copied = inProject != f;
    }
    auto s = sampler::load (inProject, error, keys::kLimits);
    if (s == nullptr)
    {
        if (copied)
            inProject.deleteFile();
        return error;
    }
    current = s;
    sampleFile = inProject;
    // The window and the loop were for the old sound; the root is this one's.
    setControl ("start", 0.0f);
    setControl ("end", 1.0f);
    setControl ("loopstart", 0.0f);
    setControl ("loopend", 1.0f);
    rootGuess = keys::guessRoot (*s);
    setControl ("root", (float) (rootGuess.note >= 0 ? rootGuess.note : 60));
    publish();
    return {};
}

void KeysSampler::clearSample()
{
    current = nullptr;
    sampleFile = File();
    rootGuess = {};
    publish();
}

bool KeysSampler::guessRootAgain()
{
    if (current == nullptr)
        return false;
    rootGuess = keys::guessRoot (*current);
    if (rootGuess.note < 0)
        return false;
    setControl ("root", (float) rootGuess.note);
    return true;
}

String KeysSampler::rootGuessText() const
{
    if (current == nullptr)
        return {};
    if (rootGuess.note < 0)
        return "Lathe couldn't hear one clear pitch in it, so the root is " + keys::noteName (roundToInt (control ("root")))
               + ": set it to the note the sample plays.";
    const int cents = roundToInt (rootGuess.cents);
    return "Root " + keys::noteName (rootGuess.note) + ", guessed from its pitch"
           + (std::abs (cents) >= 5 ? " (" + String (std::abs (cents)) + " cents " + (cents > 0 ? "sharp" : "flat") + ")" : String())
           + ".";
}

void KeysSampler::edited (const String& label)
{
    record = stateWithFiles();
    if (auto& hook = keysSamplerHooks().edited)
        hook (*this, label);
}

//==============================================================================
MemoryBlock KeysSampler::stateWithFiles()
{
    // As the Drum Sampler's: on the message thread, read the parameters ourselves (edited() runs
    // inside a parameter's endChangeGesture(), and copyState() would take the locks the other way
    // round from replaceState()).
    ValueTree tree;
    if (MessageManager::existsAndIsCurrentThread())
    {
        tree = state.state.createCopy();
        for (auto* p : getParameters())
            if (auto* rp = dynamic_cast<RangedAudioParameter*> (p))
            {
                auto child = tree.getChildWithProperty ("id", rp->paramID);
                if (child.isValid())
                    child.setProperty ("value", rp->convertFrom0to1 (rp->getValue()), nullptr);
            }
    }
    else
    {
        tree = state.copyState();
    }
    tree.setProperty ("device", identifier, nullptr);
    tree.setProperty ("preset", currentPreset, nullptr);
    if (rootGuess.note >= 0)
        tree.setProperty ("guessedRoot", rootGuess.note, nullptr);
    MemoryBlock out;
    if (auto xml = tree.createXml())
        copyXmlToBinary (*xml, out);
    std::vector<StateFile> files;
    if (sampleFile != File())
        files.push_back ({ "1", sampleFile.getFullPathName() });
    putStateFiles (out, files);
    return out;
}

void KeysSampler::getStateInformation (MemoryBlock& dest)
{
    dest = stateWithFiles();
}

void KeysSampler::setStateInformation (const void* data, int size)
{
    MemoryBlock mb (data, (size_t) jmax (0, size));
    const auto files = takeStateFiles (mb);
    auto xml = getXmlFromBinary (mb.getData(), (int) mb.getSize());
    if (xml == nullptr)
        return;
    auto tree = ValueTree::fromXml (*xml);
    if (! tree.hasType (state.state.getType()))
        return;
    currentPreset = (int) tree.getProperty ("preset", 0);
    rootGuess = {};
    rootGuess.note = (int) tree.getProperty ("guessedRoot", -1);
    tree.removeProperty ("preset", nullptr);
    tree.removeProperty ("guessedRoot", nullptr);
    state.replaceState (tree);

    // The sample: where the project keeps it. One that isn't there (not pulled yet, moved) is
    // remembered, so saving doesn't lose it, and plays once it's back.
    File wanted;
    for (auto& f : files)
        if (f.key == "1" && f.path.isNotEmpty() && File::isAbsolutePath (f.path))
            wanted = File (f.path);
    sampleFile = wanted;
    String error;
    current = wanted != File() && wanted.existsAsFile() ? sampler::load (wanted, error, keys::kLimits) : nullptr;
    publish();
    record = stateWithFiles();
}

void KeysSampler::restoreUndoRecord (const MemoryBlock& r)
{
    setStateInformation (r.getData(), (int) r.getSize());
    record = r;
}

std::vector<File> KeysSampler::audioFiles() const
{
    if (sampleFile == File())
        return {};
    return { sampleFile };
}

void KeysSampler::relinkAudioFiles (const std::map<String, File>& moved)
{
    if (auto it = moved.find (sampleFile.getFullPathName()); it != moved.end())
    {
        sampleFile = it->second;
        String error;
        if (auto s = sampler::load (it->second, error, keys::kLimits))
            current = s;
        publish();
        record = stateWithFiles();
    }
}

//==============================================================================
void loadShowcaseSample (KeysSampler& k)
{
    // A held C3 on Lathe's own Piano, four seconds of it.
    const auto file = File::getSpecialLocation (File::tempDirectory).getChildFile ("lathe-shots-keys").getChildFile ("Piano C3.wav");
    if (! file.existsAsFile())
    {
        auto piano = makePiano();
        constexpr double rate = 48000.0;
        constexpr int block = 512, total = (int) (rate * 4.0);
        piano->setRateAndBufferSizeDetails (rate, block);
        piano->prepareToPlay (rate, block);
        AudioBuffer<float> out (2, total), buf (2, block);
        out.clear();
        for (int at = 0; at < total; at += block)
        {
            MidiBuffer midi;
            if (at == 0)
                midi.addEvent (MidiMessage::noteOn (1, 60, 0.8f), 0);
            buf.clear();
            piano->processBlock (buf, midi);
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom (ch, at, buf, ch, 0, jmin (block, total - at));
        }
        file.getParentDirectory().createDirectory();
        std::unique_ptr<OutputStream> stream (file.createOutputStream());
        if (stream == nullptr)
            return;
        WavAudioFormat wav;
        if (auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (24)))
            w->writeFromAudioSampleBuffer (out, 0, total);
    }
    auto import = std::move (keysSamplerHooks().importSample);
    keysSamplerHooks().importSample = nullptr;
    k.loadSample (file);
    keysSamplerHooks().importSample = std::move (import);
    k.setControl ("loop", 1.0f);
    k.setControl ("loopstart", 0.35f);
    k.setControl ("loopend", 0.8f);
    k.setControl ("xfade", 0.25f);
    k.setControl ("low", 36.0f);
    k.setControl ("high", 96.0f);
    k.setCurrentProgram (1);   // Keys
}

String dropOntoKeysSampler (KeysSampler& k, const Array<File>& files)
{
    if (files.isEmpty())
        return {};
    const auto& f = files[0];
    if (auto why = k.loadSample (f); why.isNotEmpty())
        return why;
    k.edited ("Keys Sampler: " + f.getFileName());
    String out = f.getFileName() + " is on the Keys Sampler. " + k.rootGuessText();
    if (files.size() > 1)
        out << " The Keys Sampler plays one sample, so only the first was used.";
    return out;
}
} // namespace lathe::devices
