// Drum Sampler: 16 pads, one sample each, on Lathe's drum notes; and the sample engine under it
// (loading and checking a sample, a voice that plays one), which a keyboard sampler can reuse.

#include "Sampler.h"
#include "Instruments.h"

namespace lathe
{
//==============================================================================
// Files in a plug-in's saved state (Model/PluginFiles.h).
std::vector<StateFile> takeStateFiles (MemoryBlock& state)
{
    std::vector<StateFile> out;
    auto xml = AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    if (xml == nullptr)
        return out;
    auto* list = xml->getChildByName ("Samples");
    if (list == nullptr)
        return out;
    for (auto* s : list->getChildWithTagNameIterator ("Sample"))
        out.push_back ({ s->getStringAttribute ("key"), s->getStringAttribute ("path") });
    xml->removeChildElement (list, true);
    state.reset();
    AudioProcessor::copyXmlToBinary (*xml, state);
    return out;
}

void putStateFiles (MemoryBlock& state, const std::vector<StateFile>& files)
{
    auto xml = AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    if (xml == nullptr)
        return;
    if (auto* old = xml->getChildByName ("Samples"))
        xml->removeChildElement (old, true);
    if (! files.empty())
    {
        auto* list = xml->createNewChildElement ("Samples");
        for (auto& f : files)
        {
            auto* s = list->createNewChildElement ("Sample");
            s->setAttribute ("key", f.key);
            s->setAttribute ("path", f.path);
        }
    }
    state.reset();
    AudioProcessor::copyXmlToBinary (*xml, state);
}
} // namespace lathe

namespace lathe::devices
{
namespace sampler
{
//==============================================================================
AudioFormatManager& formats()
{
    static AudioFormatManager fm;
    static bool once = [] { fm.registerBasicFormats(); return true; }();
    ignoreUnused (once);
    return fm;
}

bool isAudioFile (const File& f)   { return f.hasFileExtension ("wav;aif;aiff;flac;mp3;ogg"); }

String lengthText (double s)
{
    if (s < 10.0)
        return String (s, 2) + " s";
    if (s < 60.0)
        return String (s, 1) + " s";
    const int whole = (int) std::round (s);
    return String (whole / 60) + ":" + String (whole % 60).paddedLeft ('0', 2);
}

static String sizeText (int64 bytes)
{
    const double mb = (double) bytes / 1.0e6;
    return mb < 10.0 ? String (mb, 1) + " MB" : String (roundToInt (mb)) + " MB";
}

String checkFile (const File& f, const Limits& limits)
{
    if (! f.existsAsFile())
        return "There's no file called " + f.getFileName() + " there.";
    if (! isAudioFile (f))
        return f.getFileName() + " isn't an audio file Lathe reads (WAV, AIFF, FLAC, MP3 or Ogg).";
    const auto tail = String (". Trim it first, or put it on an audio track.");
    const int64 bytes = f.getSize();
    if (bytes > limits.maxBytes)
        return String (limits.takes) + " " + limits.verb + " samples up to " + sizeText (limits.maxBytes) + " (this one is " + sizeText (bytes) + ")" + tail;
    std::unique_ptr<AudioFormatReader> r (formats().createReaderFor (f));
    if (r == nullptr || r->sampleRate <= 0.0 || r->numChannels == 0)
        return "Lathe can't read " + f.getFileName() + " as audio.";
    const double seconds = (double) r->lengthInSamples / r->sampleRate;
    if (seconds > limits.maxSeconds + 1.0e-6)
        return String (limits.takes) + " " + limits.verb + " samples up to " + String (roundToInt (limits.maxSeconds)) + " seconds (this one is "
               + lengthText (seconds) + ")" + tail;
    if (r->lengthInSamples < 2)
        return f.getFileName() + " has no audio in it.";
    return {};
}

std::shared_ptr<const Sample> load (const File& f, String& error, const Limits& limits)
{
    // The same file (unchanged) is loaded once, however many pads or devices use it.
    struct Cached { std::weak_ptr<const Sample> sample; Time modified; int64 size = 0; };
    static std::map<String, Cached> cache;
    const auto key = f.getFullPathName();
    if (auto it = cache.find (key); it != cache.end())
        if (auto s = it->second.sample.lock(); s != nullptr && it->second.modified == f.getLastModificationTime() && it->second.size == f.getSize())
            return s;

    error = checkFile (f, limits);
    if (error.isNotEmpty())
        return {};
    std::unique_ptr<AudioFormatReader> r (formats().createReaderFor (f));
    if (r == nullptr)
    {
        error = "Lathe can't read " + f.getFileName() + " as audio.";
        return {};
    }
    auto s = std::make_shared<Sample>();
    s->file = f;
    s->name = f.getFileNameWithoutExtension();
    s->rate = r->sampleRate;
    const int n = (int) r->lengthInSamples;
    const int channels = jmin (2, (int) r->numChannels);
    s->audio.setSize (channels, n);
    r->read (&s->audio, 0, n, 0, true, channels > 1);
    for (int c = 0; c < Sample::kPeaks; ++c)
    {
        const int from = (int) ((int64) n * c / Sample::kPeaks), to = jmax (from + 1, (int) ((int64) n * (c + 1) / Sample::kPeaks));
        float peak = 0.0f;
        for (int ch = 0; ch < channels; ++ch)
            peak = jmax (peak, s->audio.getMagnitude (ch, from, jmin (n, to) - from));
        s->peaks[(size_t) c] = jmin (1.0f, peak);
    }
    for (auto it = cache.begin(); it != cache.end();)   // forget what's gone
        it = it->second.sample.expired() ? cache.erase (it) : std::next (it);
    cache[key] = { s, f.getLastModificationTime(), f.getSize() };
    return s;
}

//==============================================================================
float Voice::Svf::low (float v0)
{
    const float v3 = v0 - ic2;
    const float v1 = a1 * ic1 + a2 * v3;
    const float v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2.0f * v1 - ic1;
    ic2 = 2.0f * v2 - ic2;
    return v2;
}

void Voice::start (const Sample& s, const Settings& set, float vel, double sampleRate, int t)
{
    sample = &s;
    rate = sampleRate;
    tag = t;
    pos = 0.0;
    time = 0;
    fade = 1.0f;
    fadeStep = 0.0f;
    released = false;
    gainValid = false;
    velocity = jlimit (0.0f, 1.0f, vel);
    // Velocity to level as Lathe's Drums do: 64 is about -9 dB, 32 about -20 dB.
    velGain = std::pow (velocity, 1.5f);
    // Softer notes close the filter: up to five octaves at the softest.
    cutoffScale = std::pow (2.0f, -5.0f * jlimit (0.0f, 1.0f, set.velToFilter) * (1.0f - velocity));
    lastCutoff = lastRes = -1.0f;
    fl = fr = Svf();
}

void Voice::release()   { released = true; }

void Voice::fadeOut (float ms)
{
    const float step = 1.0f / jmax (1.0f, ms * 0.001f * (float) rate);
    if (step > fadeStep)
        fadeStep = step;
}

void Voice::render (float* l, float* r, int n, const Settings& set)
{
    if (sample == nullptr)
        return;
    const int len = sample->length();
    const float* src[2] { sample->audio.getReadPointer (0), sample->audio.getReadPointer (jmin (1, sample->audio.getNumChannels() - 1)) };
    const bool stereo = sample->audio.getNumChannels() > 1;

    // The window: start to end of the sample (at least two samples of it).
    int s0 = jlimit (0, len - 2, (int) std::floor (jlimit (0.0f, 1.0f, set.start) * (float) len));
    int s1 = jlimit (s0 + 2, len, (int) std::ceil (jlimit (0.0f, 1.0f, set.end) * (float) len));
    const double windowLen = (double) (s1 - s0);
    const double inc = sample->rate / rate * std::pow (2.0, (set.tune + set.cents * 0.01) / 12.0);

    // A cut start or end would click: a short fade where the window doesn't meet the sample's own ends.
    const bool cutIn = set.reverse ? s1 < len : s0 > 0;
    const bool cutOut = set.reverse || s1 < len;   // backwards, it ends on the (loud) start of the sound
    const double attack = jmax ((double) set.attackMs * 0.001 * rate, cutIn ? 0.0005 * rate : 0.0);
    const double decay = set.decayMs > 0.0f ? (double) set.decayMs * 0.001 * rate : 0.0;
    const double outFade = 0.002 * rate * inc;   // in the sample's own samples

    // Level and pan (equal power), smoothed over about 5 ms.
    const float g = Decibels::decibelsToGain (set.levelDb, -100.0f) * velGain;
    const float p = jlimit (-1.0f, 1.0f, set.pan);
    const float tl = g * std::sqrt (0.5f * (1.0f - p)) * MathConstants<float>::sqrt2;
    const float tr = g * std::sqrt (0.5f * (1.0f + p)) * MathConstants<float>::sqrt2;
    if (! gainValid)
    {
        gainL = tl;
        gainR = tr;
        gainValid = true;
    }
    const float smooth = 1.0f - std::exp (-1.0f / (0.005f * (float) rate));

    // The low-pass: off at the top with no resonance.
    const float cutoff = jlimit (20.0f, (float) rate * 0.45f, set.cutoffHz * cutoffScale);
    const float res = jlimit (0.0f, 1.0f, set.resonance);
    const bool filtering = set.cutoffHz * cutoffScale < 19500.0f || res > 0.001f;
    if (filtering && (! approximatelyEqual (cutoff, lastCutoff) || ! approximatelyEqual (res, lastRes)))
    {
        lastCutoff = cutoff;
        lastRes = res;
        const float gg = std::tan (MathConstants<float>::pi * cutoff / (float) rate);
        const float k = 1.414f - 1.3f * res;
        for (auto* f : { &fl, &fr })
        {
            f->k = k;
            f->a1 = 1.0f / (1.0f + gg * (gg + k));
            f->a2 = gg * f->a1;
            f->a3 = gg * f->a2;
        }
    }

    if (set.gate && released && fadeStep <= 0.0f)
        fadeOut (10.0f);

    auto read = [len] (const float* d, double at)
    {
        // 4-point Hermite between the samples either side.
        const int i = (int) std::floor (at);
        const float t = (float) (at - i);
        auto s = [d, len] (int k) { return d[jlimit (0, len - 1, k)]; };
        const float xm1 = s (i - 1), x0 = s (i), x1 = s (i + 1), x2 = s (i + 2);
        const float c1 = 0.5f * (x1 - xm1), c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    };

    for (int i = 0; i < n; ++i)
    {
        const double remaining = windowLen - pos;
        if (remaining <= 0.0)
        {
            sample = nullptr;
            return;
        }
        float env = 1.0f;
        const double t = (double) time;
        if (attack > 0.0 && t < attack)
            env = (float) (t / attack);
        if (decay > 0.0)
        {
            const double after = jmax (0.0, t - attack);
            const float d = (float) std::exp (-after * 6.9077553 / decay);   // -60 dB at `decay`
            if (d < 1.0e-4f)
            {
                sample = nullptr;
                return;
            }
            env *= d;
        }
        if (cutOut && remaining < outFade)
            env *= (float) (remaining / outFade);
        env *= fade;

        const double at = set.reverse ? (double) (s1 - 1) - pos : (double) s0 + pos;
        float a = read (src[0], at), b = stereo ? read (src[1], at) : a;
        if (filtering)
        {
            a = fl.low (a);
            b = stereo ? fr.low (b) : a;
        }
        gainL += (tl - gainL) * smooth;
        gainR += (tr - gainR) * smooth;
        l[i] += a * env * gainL;
        r[i] += b * env * gainR;

        pos += inc;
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

//==============================================================================
const std::array<Pad, kNumPads>& pads()
{
    static const std::array<Pad, kNumPads> list { {
        { 36, "kick", "Kick" },       { 38, "snare", "Snare" },        { 37, "rim", "Rim" },          { 39, "clap", "Clap" },
        { 42, "hat", "Closed hat" },  { 44, "phat", "Pedal hat" },     { 46, "ohat", "Open hat" },    { 54, "tamb", "Tambourine" },
        { 41, "ltom", "Low tom" },    { 45, "mtom", "Mid tom" },       { 48, "htom", "High tom" },    { 56, "cowbell", "Cowbell" },
        { 49, "crash", "Crash" },     { 51, "ride", "Ride" },          { 35, "", "Kick 2" },          { 40, "", "Snare 2" } } };
    return list;
}

int padForNote (int note)
{
    for (int i = 0; i < kNumPads; ++i)
        if (pads()[(size_t) i].note == note)
            return i;
    switch (note)   // the General MIDI kit's others, on the nearest pad (as Lathe's Drums play them)
    {
        case 43: return padForNote (41);
        case 47: return padForNote (45);
        case 50: return padForNote (48);
        case 52: case 55: case 57: return padForNote (49);
        case 53: case 59: return padForNote (51);
        default: return -1;
    }
}

String noteName (int note)
{
    return MidiMessage::getMidiNoteName (note, true, true, 3);
}
} // namespace sampler

//==============================================================================
DrumSamplerHooks& drumSamplerHooks()
{
    static DrumSamplerHooks hooks;
    return hooks;
}

struct DrumSampler::Bank
{
    std::array<std::shared_ptr<const sampler::Sample>, sampler::kNumPads> pads;
    bool has (const sampler::Sample* s) const
    {
        for (auto& p : pads)
            if (p.get() == s)
                return true;
        return false;
    }
};

namespace
{
using namespace sampler;

String signedText (float v, const char* unit)
{
    const int r = roundToInt (v);
    return (r > 0 ? "+" : "") + String (r) + unit;
}

String quoted (const String& s)   { return "\"" + s + "\""; }

String percentText (float v)   { return String (v * 100.0f, v < 0.1f ? 1 : 0) + "%"; }

AudioProcessorValueTreeState::ParameterLayout samplerLayout()
{
    AudioProcessorValueTreeState::ParameterLayout l;
    for (int i = 0; i < kNumPads; ++i)
    {
        const String who = pads()[(size_t) i].label;
        auto id = [i] (const char* c) { return paramId (i, c); };
        auto name = [&who] (const char* c) { return who + " " + c; };
        auto add = [&l] (std::unique_ptr<RangedAudioParameter> p) { l.add (std::move (p)); };
        auto num = [] (const String& pid, const String& n, NormalisableRange<float> range, float def, std::function<String (float)> text)
        {
            return std::make_unique<AudioParameterFloat> (ParameterID { pid, 1 }, n, range, def,
                AudioParameterFloatAttributes().withStringFromValueFunction ([text] (float v, int) { return text (v); })
                                               .withValueFromStringFunction ([] (const String& s) { return s.getFloatValue(); }));
        };
        add (num (id ("tune"), name ("tune"), { -24.0f, 24.0f, 1.0f }, 0.0f, [] (float v) { return signedText (v, " st"); }));
        add (num (id ("cents"), name ("cents"), { -100.0f, 100.0f, 1.0f }, 0.0f, [] (float v) { return signedText (v, " ct"); }));
        add (num (id ("start"), name ("start"), { 0.0f, 1.0f }, 0.0f, percentText));
        add (num (id ("end"), name ("end"), { 0.0f, 1.0f }, 1.0f, percentText));
        add (num (id ("attack"), name ("attack"), { 0.0f, 1000.0f, 0.0f, 0.35f }, 0.0f, msText));
        add (num (id ("decay"), name ("decay"), { 5.0f, 10000.0f, 0.0f, 0.3f }, 10000.0f, [] (float v)
        {
            return v >= 9999.0f ? String ("Full") : v < 1000.0f ? msText (v) : secondsText (v * 0.001f);
        }));
        add (std::make_unique<AudioParameterChoice> (ParameterID { id ("mode"), 1 }, name ("mode"), StringArray { "One-shot", "Gate" }, 0));
        add (num (id ("cutoff"), name ("cutoff"), { 20.0f, 20000.0f, 0.0f, 0.25f }, 20000.0f, [] (float v)
        {
            return v >= 19999.0f ? String ("Open") : hzText (v);
        }));
        add (num (id ("resonance"), name ("resonance"), { 0.0f, 1.0f }, 0.0f, [] (float v) { return String (roundToInt (v * 100.0f)) + "%"; }));
        add (num (id ("velfilter"), name ("velocity to filter"), { 0.0f, 1.0f }, 0.0f, [] (float v) { return String (roundToInt (v * 100.0f)) + "%"; }));
        add (num (id ("level"), name ("level"), { -36.0f, 12.0f }, 0.0f, [] (float v)
        {
            const float r = std::round (v * 10.0f) / 10.0f;
            return (r > 0.0f ? "+" : "") + String (r, 1) + " dB";
        }));
        add (num (id ("pan"), name ("pan"), { -1.0f, 1.0f }, 0.0f, [] (float v)
        {
            const int p = roundToInt (v * 100.0f);
            return p == 0 ? String ("C") : String (std::abs (p)) + (p < 0 ? "% L" : "% R");
        }));
        add (std::make_unique<AudioParameterBool> (ParameterID { id ("reverse"), 1 }, name ("reverse"), false));
        // The hats cut each other off: a closed (or pedal) hat stops an open one.
        const int defChoke = (i >= 4 && i <= 6) ? 1 : 0;
        add (std::make_unique<AudioParameterChoice> (ParameterID { id ("choke"), 1 }, name ("choke group"),
                                                     StringArray { "Off", "1", "2", "3", "4", "5", "6", "7", "8" }, defChoke));
    }
    l.add (decibels ("level", "Level", -24.0f, 6.0f, 0.0f));
    return l;
}

/** A starter kit: Lathe's own Drums, rendered onto pads. */
struct Starter
{
    const char* name;
    const char* prefix;   // the files' names start with it: "909 Kick.wav"
    int kit;
};
constexpr Starter kStarters[] { { "Simple 909", "909", 0 }, { "Simple 808", "808", 1 } };

/** Renders one hit of Lathe's Drums: kit, note, and tweaks. Trims the silence after it. */
AudioBuffer<float> renderDrum (int kit, int note, const std::vector<std::pair<const char*, float>>& tweaks)
{
    auto drums = makeDrums();
    drums->set ("kit", (float) kit);
    drums->set ("level", 0.0f);
    for (auto& [id, v] : tweaks)
        drums->set (id, v);
    constexpr double rate = 48000.0;
    constexpr int block = 512, most = (int) (rate * 4.0);
    drums->setRateAndBufferSizeDetails (rate, block);
    drums->prepareToPlay (rate, block);
    AudioBuffer<float> out (2, most), buf (2, block);
    out.clear();
    for (int at = 0; at < most; at += block)
    {
        MidiBuffer midi;
        if (at == 0)
            midi.addEvent (MidiMessage::noteOn (10, note, 1.0f), 0);
        buf.clear();
        drums->processBlock (buf, midi);
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, at, buf, ch, 0, jmin (block, most - at));
    }
    // Trimmed where it's 60 dB below its peak, with a short fade.
    const float floor = 0.001f * jmax (out.getMagnitude (0, 0, most), out.getMagnitude (1, 0, most));
    int last = 0;
    for (int i = most - 1; i >= 0; --i)
        if (std::abs (out.getSample (0, i)) > floor || std::abs (out.getSample (1, i)) > floor)
        {
            last = i;
            break;
        }
    const int fadeLen = (int) (rate * 0.02);
    const int length = jmin (most, last + fadeLen);
    AudioBuffer<float> trimmed (2, jmax (2, length));
    for (int ch = 0; ch < 2; ++ch)
    {
        trimmed.copyFrom (ch, 0, out, ch, 0, trimmed.getNumSamples());
        const int from = jmax (0, trimmed.getNumSamples() - fadeLen);
        trimmed.applyGainRamp (ch, from, trimmed.getNumSamples() - from, 1.0f, 0.0f);
    }
    return trimmed;
}

bool writeWav (const File& f, const AudioBuffer<float>& b, double rate)
{
    f.deleteFile();
    std::unique_ptr<OutputStream> stream (f.createOutputStream());
    if (stream == nullptr)
        return false;
    WavAudioFormat wav;
    auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (b.getNumChannels()).withBitsPerSample (24));
    return w != nullptr && w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

File kitFile (const String& name)
{
    return DrumSampler::kitsFolder().getChildFile (File::createLegalFileName (name)).getChildFile (File::createLegalFileName (name) + ".lathekit");
}

/** Makes a starter kit's folder (its samples and .lathekit) if it isn't there. */
String ensureStarter (const Starter& s)
{
    const auto file = kitFile (s.name);
    if (file.existsAsFile())
        return {};
    const auto folder = file.getParentDirectory();
    if (! folder.createDirectory())
        return "Lathe couldn't make the kit folder " + folder.getFullPathName() + ".";
    // Pad, note to render, tweaks. The tambourine pad stays empty: Lathe's Drums have none.
    struct Hit { int pad; int note; std::vector<std::pair<const char*, float>> tweaks; const char* file; };
    const std::vector<Hit> hits {
        { 0, 36, {}, "Kick" }, { 1, 38, {}, "Snare" }, { 2, 37, {}, "Rim" }, { 3, 39, {}, "Clap" },
        { 4, 42, {}, "Closed Hat" }, { 5, 42, { { "hatDecay", 0.5f }, { "hatTone", 0.35f } }, "Pedal Hat" }, { 6, 46, {}, "Open Hat" },
        { 8, 41, {}, "Low Tom" }, { 9, 45, {}, "Mid Tom" }, { 10, 48, {}, "High Tom" }, { 11, 56, {}, "Cowbell" },
        { 12, 49, {}, "Crash" }, { 13, 51, {}, "Ride" },
        { 14, 36, { { "kickTune", -3.0f }, { "kickDecay", 1.6f } }, "Kick 2" },
        { 15, 38, { { "snareTune", 2.0f }, { "snap", 0.85f } }, "Snare 2" } };
    DynamicObject::Ptr kit = new DynamicObject();
    kit->setProperty ("format", 1);
    kit->setProperty ("name", s.name);
    kit->setProperty ("starter", true);
    kit->setProperty ("level", 0.0);
    Array<var> list;
    for (auto& h : hits)
    {
        const String name = String (s.prefix) + " " + h.file + ".wav";
        if (! writeWav (folder.getChildFile (name), renderDrum (s.kit, h.note, h.tweaks), 48000.0))
            return "Lathe couldn't write the kit's samples in " + folder.getFullPathName() + ".";
        DynamicObject::Ptr pad = new DynamicObject();
        pad->setProperty ("pad", h.pad + 1);
        pad->setProperty ("file", name);
        list.add (var (pad.get()));
    }
    kit->setProperty ("pads", list);
    return file.replaceWithText (JSON::toString (var (kit.get()), false)) ? String() : "Lathe couldn't write " + file.getFullPathName() + ".";
}
} // namespace

//==============================================================================
DrumSampler::DrumSampler() : Device ("drumsampler", "Drum Sampler", Kind::instrument, samplerLayout())
{
    for (int i = 0; i < kNumPads; ++i)
        for (int c = 0; c < controlNames().size(); ++c)
            params[(size_t) i].p[(size_t) c] = state.getRawParameterValue (paramId (i, controlNames()[c]));
    outputLevel = state.getRawParameterValue ("level");
    for (auto* p : getParameters())
        p->addListener (this);
    publish (samples);
    record = stateWithFiles();
}

void DrumSampler::parameterGestureChanged (int index, bool starting)
{
    if (starting || ! MessageManager::getInstance()->isThisTheMessageThread())
        return;
    if (auto* p = getParameters()[index])
        edited ("Drum Sampler: " + p->getName (64) + " " + p->getCurrentValueAsText());
}

DrumSampler::~DrumSampler()
{
    for (auto* p : getParameters())
        p->removeListener (this);
    for (auto& v : voices)
        v.stop();
}

String DrumSampler::blurb() const
{
    return "16 pads, one sample each, on the usual drum notes: your own kick, snare and hats.";
}

String DrumSampler::statusLine() const   { return {}; }

std::unique_ptr<Device> makeDrumSampler()   { return std::make_unique<DrumSampler>(); }

//==============================================================================
// Banks: the samples the audio thread plays, swapped in whole. The message thread frees a bank
// only once the audio thread is past it (hazard pointers: inUse, and inUsePrev while sounds
// from the bank it left fade out).

void DrumSampler::publish (std::array<std::shared_ptr<const Sample>, kNumPads> list)
{
    auto bank = std::make_unique<Bank>();
    bank->pads = std::move (list);
    published.store (bank.get());
    banks.push_back (std::move (bank));
    freeOldBanks();
}

void DrumSampler::freeOldBanks()
{
    const auto* keep1 = published.load();
    for (auto it = banks.begin(); it != banks.end();)
    {
        const auto* b = it->get();
        if (b != keep1 && b != inUse.load() && b != inUsePrev.load())
            it = banks.erase (it);
        else
            ++it;
    }
}

const DrumSampler::Bank* DrumSampler::acquireBank()
{
    const auto* p = published.load();
    if (p == current)
    {
        // Let go of the bank left behind once nothing from it is still fading out.
        if (inUsePrev.load() != nullptr)
        {
            bool stillPlaying = false;
            for (auto& v : voices)
                if (v.isActive() && (current == nullptr || ! current->has (v.playing())))
                    stillPlaying = true;
            if (! stillPlaying)
                inUsePrev.store (nullptr);
        }
        return current;
    }
    // Anything older than the bank we're leaving goes now; the bank we're leaving stays while
    // its sounds fade.
    if (const auto* prev = inUsePrev.load())
        for (auto& v : voices)
            if (v.isActive() && (current == nullptr || ! current->has (v.playing())) && ! prev->has (v.playing()))
                v.stop();
    for (auto& v : voices)
        if (v.isActive() && (current == nullptr || ! current->has (v.playing())))
            v.stop();
    inUsePrev.store (current);
    for (;;)
    {
        inUse.store (p);
        const auto* again = published.load();
        if (again == p)
            break;
        p = again;
    }
    for (auto& v : voices)
        if (v.isActive() && ! p->has (v.playing()))
            v.fadeOut (5.0f);
    current = p;
    return current;
}

//==============================================================================
void DrumSampler::prepareToPlay (double rate, int block)
{
    sr = rate;
    if ((int) right.size() < block)
        right.resize ((size_t) block);
    reset();
}

void DrumSampler::reset()
{
    for (auto& v : voices)
        v.stop();
    outGainValid = false;
}

void DrumSampler::readSettings()
{
    for (int i = 0; i < kNumPads; ++i)
    {
        auto& p = params[(size_t) i].p;
        auto& s = settings[(size_t) i];
        auto v = [&p] (int c) { return p[(size_t) c]->load (std::memory_order_relaxed); };
        s.tune = v (0);
        s.cents = v (1);
        s.start = v (2);
        s.end = v (3);
        s.attackMs = v (4);
        s.decayMs = v (5) >= 9999.0f ? 0.0f : v (5);
        s.gate = v (6) >= 0.5f;
        s.cutoffHz = v (7);
        s.resonance = v (8);
        s.velToFilter = v (9);
        s.levelDb = v (10);
        s.pan = v (11);
        s.reverse = v (12) >= 0.5f;
        chokeGroup[(size_t) i] = roundToInt (v (13));
    }
}

void DrumSampler::noteOn (int pad, float velocity, int)
{
    if (current == nullptr || ! isPositiveAndBelow (pad, kNumPads))
        return;
    // A second kick, snare or pedal hat with nothing on it plays the first one, as on the Drums.
    if (current->pads[(size_t) pad] == nullptr)
    {
        const int note = pads()[(size_t) pad].note;
        const int fallback = note == 35 ? 36 : note == 40 ? 38 : note == 44 ? 42 : -1;
        if (fallback < 0)
            return;
        pad = padForNote (fallback);
    }
    const auto* s = current->pads[(size_t) pad].get();
    if (s == nullptr)
        return;

    const int group = chokeGroup[(size_t) pad];
    for (auto& v : voices)
    {
        if (! v.isActive())
            continue;
        if (v.tag == pad)
            v.fadeOut (3.0f);   // the same pad again: like a drum machine's channel
        // A choke cuts what was already playing, never a hit at the same instant: an open and a
        // closed hat on the same step both start (whichever the part lists first), and the next
        // closed hat cuts the open one, as on a drum machine.
        else if (group > 0 && chokeGroup[(size_t) v.tag] == group && ! v.justStarted())
            v.fadeOut (6.0f);
    }
    sampler::Voice* free = nullptr;
    for (auto& v : voices)
        if (! v.isActive())
        {
            free = &v;
            break;
        }
    if (free == nullptr)
    {
        free = &voices[0];
        for (auto& v : voices)
            if (v.age < free->age)
                free = &v;
    }
    free->start (*s, settings[(size_t) pad], velocity, sr, pad);
    free->age = ++voiceAge;
    lastHit = pad;
    lastHitTime = Time::getMillisecondCounter();
}

void DrumSampler::noteOff (int pad)
{
    for (auto& v : voices)
        if (v.isActive() && v.tag == pad)
            v.release();
}

void DrumSampler::processBlock (AudioBuffer<float>& buffer, MidiBuffer& midi)
{
    ScopedNoDenormals noDenormals;
    buffer.clear();
    const int n = buffer.getNumSamples();
    if (n == 0 || buffer.getNumChannels() == 0)
        return;
    if (right.size() < (size_t) n)
        right.resize ((size_t) n);   // only if the host lied about the block size
    std::fill (right.begin(), right.begin() + n, 0.0f);

    acquireBank();
    readSettings();

    // The panel's clicks, at the start of the block.
    {
        const auto scope = auditionFifo.read (auditionFifo.getNumReady());
        auto apply = [this] (int start, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                const int e = auditionEvents[(size_t) (start + i)];
                const int pad = (std::abs (e) & 0xff) - 1;
                if (e > 0)
                    noteOn (pad, (float) (e >> 8) / 127.0f, 0);
                else
                    noteOff (pad);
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
            if (v.isActive())
                v.render (l + from, r + from, to - from, settings[(size_t) v.tag]);
    },
    [&] (const MidiMessage& m)
    {
        if (m.isNoteOn())
            noteOn (padForNote (m.getNoteNumber()), m.getFloatVelocity(), 0);
        else if (m.isNoteOff())
        {
            if (const int pad = padForNote (m.getNoteNumber()); pad >= 0)
                noteOff (pad);
        }
        // All notes off (a loop jump, Stop) is a note-off for every pad: one-shots play on to
        // their end, gated pads stop as they would. All sound off silences everything at once.
        else if (m.isAllSoundOff())
        {
            for (auto& v : voices)
                if (v.isActive())
                    v.fadeOut (3.0f);
        }
        else if (m.isAllNotesOff())
            for (auto& v : voices)
                if (v.isActive())
                    v.release();
    });

    // The output level, smoothed per sample (so it's the same in any size of block).
    const float target = Decibels::decibelsToGain (outputLevel->load (std::memory_order_relaxed), -100.0f);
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
}

void DrumSampler::audition (int pad, bool on, float velocity)
{
    if (! isPositiveAndBelow (pad, kNumPads))
        return;
    const auto scope = auditionFifo.write (1);
    const int e = on ? (pad + 1) | (jlimit (1, 127, roundToInt (velocity * 127.0f)) << 8) : -(pad + 1);
    if (scope.blockSize1 > 0) auditionEvents[(size_t) scope.startIndex1] = e;
    else if (scope.blockSize2 > 0) auditionEvents[(size_t) scope.startIndex2] = e;
}

//==============================================================================
String DrumSampler::loadPad (int pad, const File& file)
{
    if (! isPositiveAndBelow (pad, kNumPads))
        return "There are 16 pads: pick 1 to 16.";
    if (auto why = checkFile (file); why.isNotEmpty())
        return why;
    String error;
    File inProject = file;
    bool copied = false;
    if (auto& hook = drumSamplerHooks().importSample)
    {
        inProject = hook (file, error);
        if (inProject == File())
            return error.isNotEmpty() ? error : "Lathe couldn't copy " + file.getFileName() + " into the project.";
        copied = inProject != file;
    }
    auto s = sampler::load (inProject, error);
    if (s == nullptr)
    {
        if (copied)
            inProject.deleteFile();
        return error;
    }
    const bool replacing = samples[(size_t) pad] != nullptr;
    samples[(size_t) pad] = s;
    padFiles[(size_t) pad] = inProject;
    if (replacing)
    {
        // The window was for the old sound.
        setControl (pad, "start", 0.0f);
        setControl (pad, "end", 1.0f);
    }
    currentKit = {};
    publish (samples);
    return {};
}

void DrumSampler::clearPad (int pad)
{
    if (! isPositiveAndBelow (pad, kNumPads))
        return;
    samples[(size_t) pad] = nullptr;
    padFiles[(size_t) pad] = File();
    currentKit = {};
    publish (samples);
}

DrumSampler::Clip DrumSampler::copyOf (int pad) const
{
    Clip c;
    if (! isPositiveAndBelow (pad, kNumPads))
        return c;
    c.sample = samples[(size_t) pad];
    c.file = padFiles[(size_t) pad];
    for (auto& name : controlNames())
        c.values[name] = control (pad, name);
    return c;
}

void DrumSampler::paste (int pad, const Clip& c)
{
    if (! isPositiveAndBelow (pad, kNumPads))
        return;
    samples[(size_t) pad] = c.sample;
    padFiles[(size_t) pad] = c.sample != nullptr ? c.sample->file : c.file;
    for (auto& [name, v] : c.values)
        setControl (pad, name, v);
    currentKit = {};
    publish (samples);
}

void DrumSampler::copyPad (int from, int to)
{
    if (from != to)
        paste (to, copyOf (from));
}

std::shared_ptr<const Sample> DrumSampler::sampleOn (int pad) const
{
    return isPositiveAndBelow (pad, kNumPads) ? samples[(size_t) pad] : nullptr;
}

File DrumSampler::fileOn (int pad) const
{
    return isPositiveAndBelow (pad, kNumPads) ? padFiles[(size_t) pad] : File();
}

int DrumSampler::nextEmptyPad (int from) const
{
    for (int k = 0; k < kNumPads; ++k)
    {
        const int i = (from + k) % kNumPads;
        if (padFiles[(size_t) i] == File())
            return i;
    }
    return -1;
}

void DrumSampler::edited (const String& label)
{
    record = stateWithFiles();
    if (auto& hook = drumSamplerHooks().edited)
        hook (*this, label);
}

//==============================================================================
MemoryBlock DrumSampler::stateWithFiles()
{
    // On the message thread, read the parameters ourselves instead of copyState(): edited()
    // runs inside a parameter's endChangeGesture(), which holds that parameter's listener
    // lock, and copyState() takes the state's lock, the reverse of the order replaceState()
    // takes them in (setStateInformation, undo). The state's tree only changes on the
    // message thread, so there it needs no lock. Anywhere else, copyState() as before.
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
    tree.setProperty ("kit", currentKit, nullptr);
    tree.setProperty ("preset", currentPreset, nullptr);
    MemoryBlock out;
    if (auto xml = tree.createXml())
        copyXmlToBinary (*xml, out);
    std::vector<StateFile> files;
    for (int i = 0; i < kNumPads; ++i)
        if (padFiles[(size_t) i] != File())
            files.push_back ({ String (i + 1), padFiles[(size_t) i].getFullPathName() });
    putStateFiles (out, files);
    return out;
}

void DrumSampler::getStateInformation (MemoryBlock& dest)
{
    dest = stateWithFiles();
}

void DrumSampler::setStateInformation (const void* data, int size)
{
    MemoryBlock mb (data, (size_t) jmax (0, size));
    const auto files = takeStateFiles (mb);
    auto xml = getXmlFromBinary (mb.getData(), (int) mb.getSize());
    if (xml == nullptr)
        return;
    auto tree = ValueTree::fromXml (*xml);
    if (! tree.hasType (state.state.getType()))
        return;
    currentKit = tree.getProperty ("kit").toString();
    currentPreset = (int) tree.getProperty ("preset", 0);
    tree.removeProperty ("kit", nullptr);
    tree.removeProperty ("preset", nullptr);
    state.replaceState (tree);

    // The samples: where the project keeps them. One that isn't there (not pulled yet, moved)
    // is remembered, so saving doesn't lose it, and plays once it's back.
    std::array<File, kNumPads> wanted;
    for (auto& f : files)
    {
        const int pad = f.key.getIntValue() - 1;
        if (isPositiveAndBelow (pad, kNumPads) && f.path.isNotEmpty() && File::isAbsolutePath (f.path))
            wanted[(size_t) pad] = File (f.path);
    }
    for (int i = 0; i < kNumPads; ++i)
    {
        padFiles[(size_t) i] = wanted[(size_t) i];
        String error;
        samples[(size_t) i] = wanted[(size_t) i] != File() && wanted[(size_t) i].existsAsFile() ? sampler::load (wanted[(size_t) i], error)
                                                                                                 : nullptr;
    }
    publish (samples);
    record = stateWithFiles();
}

void DrumSampler::restoreUndoRecord (const MemoryBlock& r)
{
    setStateInformation (r.getData(), (int) r.getSize());
    record = r;
}

std::vector<File> DrumSampler::audioFiles() const
{
    std::vector<File> out;
    for (auto& f : padFiles)
        if (f != File() && std::find (out.begin(), out.end(), f) == out.end())
            out.push_back (f);
    return out;
}

void DrumSampler::relinkAudioFiles (const std::map<String, File>& moved)
{
    bool any = false;
    for (int i = 0; i < kNumPads; ++i)
        if (auto it = moved.find (padFiles[(size_t) i].getFullPathName()); it != moved.end())
        {
            padFiles[(size_t) i] = it->second;
            String error;
            if (auto s = sampler::load (it->second, error))
                samples[(size_t) i] = s;
            any = true;
        }
    if (any)
    {
        publish (samples);
        record = stateWithFiles();
    }
}

//==============================================================================
// Kits.

File& DrumSampler::kitsFolderOverride()
{
    static File f;
    return f;
}

File DrumSampler::kitsFolder()
{
    return kitsFolderOverride() != File() ? kitsFolderOverride() : getUserDir().getChildFile ("Kits");
}

std::vector<DrumSampler::Kit> DrumSampler::kits()
{
    std::vector<Kit> out;
    for (auto& s : kStarters)
        out.push_back ({ s.name, kitFile (s.name), true });
    Array<File> saved;
    for (auto& folder : kitsFolder().findChildFiles (File::findDirectories, false))
        for (auto& f : folder.findChildFiles (File::findFiles, false, "*.lathekit"))
            saved.add (f);
    std::sort (saved.begin(), saved.end(), [] (const File& a, const File& b)
    {
        return a.getFileNameWithoutExtension().compareNatural (b.getFileNameWithoutExtension()) < 0;
    });
    for (auto& f : saved)
    {
        const auto name = f.getFileNameWithoutExtension();
        if (std::none_of (out.begin(), out.end(), [&] (const Kit& k) { return k.name.equalsIgnoreCase (name); }))
            out.push_back ({ name, f, false });
    }
    return out;
}

String DrumSampler::saveKit (const String& rawName, File& saved)
{
    const auto name = File::createLegalFileName (rawName.trim());
    if (name.isEmpty())
        return "Give the kit a name.";
    for (auto& s : kStarters)
        if (name.equalsIgnoreCase (s.name))
            return quoted (name) + " is one of Lathe's starter kits: give yours another name.";
    bool any = false;
    for (auto& f : padFiles)
        any = any || f != File();
    if (! any)
        return "There's nothing on the pads to save.";
    const auto file = kitFile (name);
    const auto folder = file.getParentDirectory();
    if (! folder.createDirectory())
        return "Lathe couldn't make the kit folder " + folder.getFullPathName() + ".";

    // Saving over a kit: its old samples go (only the ones its own file names).
    if (auto old = JSON::parse (file); old.isObject())
        if (auto* list = old["pads"].getArray())
            for (auto& p : *list)
                if (auto f = p["file"].toString(); f.isNotEmpty() && ! f.containsAnyOf ("/\\"))
                    folder.getChildFile (f).deleteFile();

    DynamicObject::Ptr kit = new DynamicObject();
    kit->setProperty ("format", 1);
    kit->setProperty ("name", name);
    kit->setProperty ("level", get ("level"));
    Array<var> list;
    std::set<String> taken;
    for (int i = 0; i < kNumPads; ++i)
    {
        DynamicObject::Ptr pad = new DynamicObject();
        pad->setProperty ("pad", i + 1);
        if (const auto& src = padFiles[(size_t) i]; src.existsAsFile())
        {
            auto dest = folder.getChildFile (src.getFileName());
            for (int k = 2; taken.count (dest.getFileName().toLowerCase()) > 0; ++k)
                dest = folder.getChildFile (src.getFileNameWithoutExtension() + " " + String (k) + src.getFileExtension());
            taken.insert (dest.getFileName().toLowerCase());
            if (! src.copyFileTo (dest))
                return "Lathe couldn't copy " + src.getFileName() + " into the kit.";
            pad->setProperty ("file", dest.getFileName());
        }
        DynamicObject::Ptr controls = new DynamicObject();
        for (auto& c : controlNames())
            controls->setProperty (Identifier (c), control (i, c));
        pad->setProperty ("controls", var (controls.get()));
        list.add (var (pad.get()));
    }
    kit->setProperty ("pads", list);
    if (! file.replaceWithText (JSON::toString (var (kit.get()), false)))
        return "Lathe couldn't write " + file.getFullPathName() + ".";
    saved = file;
    currentKit = name;
    return {};
}

String DrumSampler::loadKit (const String& nameOrPath)
{
    File file;
    for (auto& k : kits())
        if (k.name.equalsIgnoreCase (nameOrPath.trim()))
        {
            file = k.file;
            for (auto& s : kStarters)
                if (k.starter && k.name == s.name)
                    if (auto why = ensureStarter (s); why.isNotEmpty())
                        return why;
        }
    if (file == File() && File::isAbsolutePath (nameOrPath))
        file = File (nameOrPath);
    if (file == File() || ! file.existsAsFile())
    {
        StringArray names;
        for (auto& k : kits())
            names.add (quoted (k.name));
        return "No kit called " + quoted (nameOrPath) + ". There's " + names.joinIntoString (", ") + ".";
    }
    const auto kit = JSON::parse (file);
    if (! kit.isObject())
        return file.getFileName() + " isn't a kit Lathe can read.";

    const auto folder = file.getParentDirectory();
    std::array<var, kNumPads> byPad;
    if (auto* list = kit["pads"].getArray())
        for (auto& p : *list)
            if (const int i = (int) p["pad"] - 1; isPositiveAndBelow (i, kNumPads))
                byPad[(size_t) i] = p;

    // Check every sample first, so a kit with a bad one changes nothing.
    for (auto& p : byPad)
        if (auto f = p["file"].toString(); f.isNotEmpty())
            if (auto why = checkFile (folder.getChildFile (f)); why.isNotEmpty())
                return "The kit can't load: " + why;

    StringArray problems;
    for (int i = 0; i < kNumPads; ++i)
    {
        const auto& p = byPad[(size_t) i];
        // Every control back to where the kit has it (or where a new pad starts).
        for (auto& c : controlNames())
        {
            auto* param = state.getParameter (paramId (i, c));
            const auto v = p["controls"][Identifier (c)];
            set (paramId (i, c).toRawUTF8(), v.isVoid() ? param->convertFrom0to1 (param->getDefaultValue()) : (float) (double) v);
        }
        if (auto f = p["file"].toString(); f.isNotEmpty())
        {
            if (auto why = loadPad (i, folder.getChildFile (f)); why.isNotEmpty())
                problems.add (sampler::pads()[(size_t) i].label + String (": ") + why);
        }
        else
            clearPad (i);
        // loadPad starts a replaced sample's window afresh: the kit's own window wins.
        for (auto* c : { "start", "end" })
            if (const auto v = p["controls"][c]; ! v.isVoid())
                setControl (i, c, (float) (double) v);
    }
    set ("level", kit.hasProperty ("level") ? (float) (double) kit["level"] : 0.0f);
    currentKit = kit["name"].toString().isNotEmpty() ? kit["name"].toString() : file.getFileNameWithoutExtension();
    return problems.isEmpty() ? String() : "Loaded, except: " + problems.joinIntoString ("; ");
}

void loadShowcaseKit (DrumSampler& d)
{
    auto& folder = DrumSampler::kitsFolderOverride();
    const auto before = folder;
    if (folder == File())
        folder = File::getSpecialLocation (File::tempDirectory).getChildFile ("lathe-shots-kits");
    auto import = std::move (drumSamplerHooks().importSample);
    drumSamplerHooks().importSample = nullptr;
    d.loadKit ("Simple 909");
    drumSamplerHooks().importSample = std::move (import);
    folder = before;
}

int DrumSampler::getNumPrograms()   { return (int) kits().size(); }

const String DrumSampler::getProgramName (int i)
{
    const auto list = kits();
    return isPositiveAndBelow (i, (int) list.size()) ? list[(size_t) i].name : String();
}

void DrumSampler::setCurrentProgram (int i)
{
    const auto list = kits();
    if (! isPositiveAndBelow (i, (int) list.size()))
        return;
    currentPreset = i;
    const auto why = loadKit (list[(size_t) i].name);
    edited ("Drum Sampler: " + list[(size_t) i].name + " kit");
    if (why.isNotEmpty() && drumSamplerHooks().showStatus)
        drumSamplerHooks().showStatus (why);
}
} // namespace lathe::devices
