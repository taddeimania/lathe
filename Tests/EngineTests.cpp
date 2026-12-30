// Headless engine tests: a fake audio device drives the real audio callback.
// Build with -DLATHE_BUILD_TESTS=ON and run LatheTests.

#include "Engine/Engine.h"
#include "Engine/TakeNote.h"
#include "Devices/Device.h"
#include "Devices/Instruments.h"
#include "Devices/Tuner.h"
#include "Devices/Sampler.h"
#include "Devices/KeysSampler.h"
#include "Devices/Reverb/Types.h"
#include "Engine/ClipJoin.h"
#include "Engine/Stretch.h"
#include "Patcher/Updater.h"
#include "Cloud/ProjectDiff.h"
#include "Cloud/Revisions.h"
#include "Cloud/Merge.h"
#include "Model/DrumGrid.h"
#include "Cloud/Packing.h"
#include "Cloud/Milestones.h"
#include "Cloud/CrashReports.h"
#include "Cloud/Contact.h"
#include "Assistant/AssistantServer.h"
#include "Assistant/AssistantTools.h"
#include "Assistant/MixAnalysis.h"
#include "Assistant/SessionWatch.h"
#include "Assistant/AssistantService.h"
#include "Assistant/Notation.h"
#include "Model/MidiImport.h"
#include "Model/Chords.h"
#include "Model/NoteEdit.h"
#include "Model/MidiExport.h"
#include "Bench/Benchmark.h"
#include "UI/Mixer.h"
#include "UI/TransportBar.h"
#include "UI/CloudUI.h"
#include "Demo/Welcome.h"
#include "UI/CloudLinks.h"
#include "UI/UndoHistory.h"
#include "UI/PlayAlong.h"
#include "UI/GettingStartedCard.h"
#include "UI/StripLayout.h"
#include "UI/GlobalKeys.h"
#include "Model/StemFolder.h"
#include "Model/AudioToMidi.h"
#include "Engine/Bounce.h"
#include "Compare/Compare.h"
#include "Control/ControlSurfaces.h"
#include <thread>
#include <bitset>
#include "Host/RemotePlugin.h"
#if ! JUCE_WINDOWS
 #include <sys/stat.h>
#endif
#if ! JUCE_WINDOWS
 #include <unistd.h>
#endif

using namespace lathe;

namespace
{
int failures = 0;

void check (bool ok, const String& what)
{
    std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
    if (! ok)
        ++failures;
}

/** Minimal device: fixed rate/block, reports latencies, never actually runs. */
class FakeDevice : public AudioIODevice
{
public:
    FakeDevice (int ins, int outs, int inLat, int outLat, int block = 256)
        : AudioIODevice ("Fake", "Fake"), numIns (ins), numOuts (outs), inLatency (inLat), outLatency (outLat), blockSize (block) {}

    StringArray getOutputChannelNames() override  { StringArray s; for (int i = 0; i < numOuts; ++i) s.add ("Out " + String (i + 1)); return s; }
    StringArray getInputChannelNames() override   { StringArray s; for (int i = 0; i < numIns; ++i) s.add ("In " + String (i + 1)); return s; }
    Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
    Array<int> getAvailableBufferSizes() override  { return { blockSize }; }
    int getDefaultBufferSize() override            { return blockSize; }
    String open (const BigInteger&, const BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override                         { return true; }
    void start (AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override                      { return true; }
    String getLastError() override                 { return {}; }
    int getCurrentBufferSizeSamples() override     { return blockSize; }
    double getCurrentSampleRate() override         { return 48000.0; }
    int getCurrentBitDepth() override              { return 24; }
    BigInteger getActiveOutputChannels() const override { BigInteger b; b.setRange (0, numOuts, true); return b; }
    BigInteger getActiveInputChannels() const override  { BigInteger b; b.setRange (0, numIns, true); return b; }
    int getOutputLatencyInSamples() override       { return outLatency; }
    int getInputLatencyInSamples() override        { return inLatency; }

private:
    int numIns, numOuts, inLatency, outLatency, blockSize;
};

/** Pure delay "plug-in" that reports its latency, for testing compensation. */
/** A MIDI generator (like an arpeggiator): plays one note on its own, from
    sample `on` to sample `off` of the song, whatever comes in. */
class NoteGenerator : public AudioPluginInstance
{
public:
    NoteGenerator (int64 onAt, int64 offAt)
        : AudioPluginInstance (BusesProperties().withOutput ("Out", AudioChannelSet::stereo())), on (onAt), off (offAt) {}

    void fillInPluginDescription (PluginDescription& d) const override { d.name = "Gen"; d.pluginFormatName = "Test"; }
    const String getName() const override         { return "Gen"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (AudioBuffer<float>& b, MidiBuffer& midi) override
    {
        midi.clear();
        auto* head = getPlayHead();
        const auto pos = head != nullptr ? head->getPosition() : Optional<AudioPlayHead::PositionInfo>();
        if (! pos.hasValue() || ! pos->getIsPlaying() || ! pos->getTimeInSamples().hasValue())
            return;
        const int64 start = *pos->getTimeInSamples();
        if (on >= start && on < start + b.getNumSamples())   midi.addEvent (MidiMessage::noteOn (1, 64, (uint8) 100), (int) (on - start));
        if (off >= start && off < start + b.getNumSamples()) midi.addEvent (MidiMessage::noteOff (1, 64), (int) (off - start));
    }
    double getTailLengthSeconds() const override  { return 0; }
    bool acceptsMidi() const override             { return true; }
    bool producesMidi() const override            { return true; }
    AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override               { return false; }
    int getNumPrograms() override                 { return 1; }
    int getCurrentProgram() override              { return 0; }
    void setCurrentProgram (int) override {}
    const String getProgramName (int) override    { return {}; }
    void changeProgramName (int, const String&) override {}
    void getStateInformation (MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}

private:
    int64 on, off;
};

/** A "synth": swallows the notes it gets (as instruments do). */
class NoteEater : public NoteGenerator
{
public:
    NoteEater() : NoteGenerator (-1, -1) {}
    bool producesMidi() const override { return false; }
    void processBlock (AudioBuffer<float>&, MidiBuffer& midi) override   { midi.clear(); }
};

/** A "synth" that counts the notes it gets. */
class NoteCounter : public NoteEater
{
public:
    void processBlock (AudioBuffer<float>&, MidiBuffer& midi) override
    {
        for (const auto m : midi)
        {
            const auto msg = m.getMessage();
            if (msg.isNoteOn())       { ++ons; lastNote = msg.getNoteNumber(); lastVelocity = msg.getVelocity(); }
            else if (msg.isNoteOff()) ++offs;
        }
        midi.clear();
    }
    std::atomic<int> ons { 0 }, offs { 0 }, lastNote { -1 }, lastVelocity { 0 };
};

/** Takes a steady few hundred microseconds per block, like a real plug-in would. */
class Spinner : public NoteEater
{
public:
    explicit Spinner (double microseconds) : us (microseconds) {}
    void processBlock (AudioBuffer<float>&, MidiBuffer&) override
    {
        const auto until = Time::getHighResolutionTicks() + (int64) (us * 1.0e-6 * (double) Time::getHighResolutionTicksPerSecond());
        while (Time::getHighResolutionTicks() < until) {}
    }
    double us;
};

class LatencyPlugin : public AudioPluginInstance
{
public:
    explicit LatencyPlugin (int samples)
        : AudioPluginInstance (BusesProperties().withInput ("In", AudioChannelSet::stereo()).withOutput ("Out", AudioChannelSet::stereo())),
          delay (samples)
    {
        setLatencySamples (samples);
    }

    void fillInPluginDescription (PluginDescription& d) const override { d.name = "Latency"; d.pluginFormatName = "Test"; }
    const String getName() const override         { return "Latency"; }
    void prepareToPlay (double, int) override     { ring.setSize (2, delay + 1); ring.clear(); pos = 0; }
    void releaseResources() override {}
    void processBlock (AudioBuffer<float>& b, MidiBuffer&) override
    {
        const int size = delay + 1;
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                ring.setSample (ch, pos, b.getSample (ch, i));
                b.setSample (ch, i, ring.getSample (ch, (pos + 1) % size));
            }
            pos = (pos + 1) % size;
        }
    }
    double getTailLengthSeconds() const override  { return 0; }
    bool acceptsMidi() const override             { return false; }
    bool producesMidi() const override            { return false; }
    AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override               { return false; }
    int getNumPrograms() override                 { return 1; }
    int getCurrentProgram() override              { return 0; }
    void setCurrentProgram (int) override {}
    const String getProgramName (int) override    { return {}; }
    void changeProgramName (int, const String&) override {}
    void getStateInformation (MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}

private:
    int delay, pos = 0;
    AudioBuffer<float> ring;
};

/** Clips everything to +-0.3: a plain nonlinear plug-in, so the order of things around it shows. */
class ClipPlugin : public LatencyPlugin
{
public:
    ClipPlugin() : LatencyPlugin (0) {}
    void processBlock (AudioBuffer<float>& b, MidiBuffer&) override
    {
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            FloatVectorOperations::clip (b.getWritePointer (ch), b.getReadPointer (ch), -0.3f, 0.3f, b.getNumSamples());
    }
};

File writeImpulseWav (const File& f, int length, int impulseAt)
{
    AudioBuffer<float> b (1, length);
    b.clear();
    b.setSample (0, impulseAt, 0.5f);
    f.deleteFile();
    std::unique_ptr<OutputStream> stream (f.createOutputStream());
    WavAudioFormat wav;
    auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (24));
    w->writeFromAudioSampleBuffer (b, 0, length);
    return f;
}

/** Runs n callbacks, returns the left output channel concatenated. */
std::vector<float> runCallbacks (Engine& engine, int blocks, const AudioBuffer<float>* input = nullptr)
{
    std::vector<float> out;
    AudioBuffer<float> outs (2, 256), ins (2, 256);
    for (int b = 0; b < blocks; ++b)
    {
        ins.clear();
        if (input != nullptr)
            for (int ch = 0; ch < 2; ++ch)
                ins.copyFrom (ch, 0, *input, ch, b * 256, 256);
        engine.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {});
        out.insert (out.end(), outs.getReadPointer (0), outs.getReadPointer (0) + 256);
    }
    return out;
}

int peakIndex (const std::vector<float>& v)
{
    int best = -1;
    float bestValue = 0.0f;
    for (size_t i = 0; i < v.size(); ++i)
        if (std::abs (v[i]) > bestValue + 1.0e-6f) { bestValue = std::abs (v[i]); best = (int) i; }
    return best;
}

/** Plays a constant 1.0 on both channels (an audio track's source for gain checks). */
class DcPlugin : public LatencyPlugin
{
public:
    DcPlugin() : LatencyPlugin (0) {}
    void processBlock (AudioBuffer<float>& b, MidiBuffer&) override
    {
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            FloatVectorOperations::fill (b.getWritePointer (ch), 1.0f, b.getNumSamples());
    }
};

/** A plug-in parameter for the automation tests: plain, 0..1, id "gain". */
class GainParam : public AudioPluginInstance::HostedParameter
{
public:
    String getParameterID() const override        { return "gain"; }
    float getValue() const override               { return value.load(); }
    void setValue (float v) override              { value = v; }
    float getDefaultValue() const override        { return 1.0f; }
    String getName (int n) const override         { return String ("Gain").substring (0, n); }
    String getLabel() const override              { return {}; }
    float getValueForText (const String& t) const override   { return t.getFloatValue(); }
    std::atomic<float> value { 1.0f };
};

/** Multiplies by its Gain parameter, read once per pass (as most plug-ins read their knobs). */
class ParamGainPlugin : public LatencyPlugin
{
public:
    ParamGainPlugin() : LatencyPlugin (0)
    {
        auto p = std::make_unique<GainParam>();
        gain = p.get();
        addHostedParameter (std::move (p));
    }
    void processBlock (AudioBuffer<float>& b, MidiBuffer&) override
    {
        b.applyGain (gain->getValue());
        ++passes;
    }
    GainParam* gain = nullptr;
    int passes = 0;
};

std::shared_ptr<PluginSlot> makeTestSlot (std::unique_ptr<AudioPluginInstance> p, const String& name)
{
    auto slot = std::make_shared<PluginSlot>();
    slot->instance = std::move (p);
    slot->description.name = name;
    return slot;
}

/** What the engine plays, both channels, `total` samples in blocks of `block` (from the start). */
struct Played { std::vector<float> l, r; };

Played renderLive (PluginHost& host, AudioPool& pool, PropertiesFile& props, Edit& e, int block, int total, int threads = 1,
                   const std::function<void (Engine&, int64)>& beforeBlock = {})
{
    Engine eng (host, pool, props);
    eng.setProcessingThreads (threads);
    eng.setAlwaysShareWork (threads != 1);
    eng.setEdit (&e);
    FakeDevice dev (2, 2, 0, 0, block);
    eng.audioDeviceAboutToStart (&dev);
    for (auto& t : e.allTracks())
        for (auto& p : t->plugins)
            eng.prepareSlot (*p);
    eng.rebuild();
    // Each run starts fresh, as an export does (tracks keep the last run's fader smoothing).
    for (auto& t : e.allTracks())
        t->rtGainValid = false;
    e.insertMarker = 0.0;
    eng.play();
    Played out;
    AudioBuffer<float> outs (2, block);
    for (int64 done = 0; done < total; done += block)
    {
        if (beforeBlock)
            beforeBlock (eng, done);
        eng.audioDeviceIOCallbackWithContext (nullptr, 0, outs.getArrayOfWritePointers(), 2, block, {});
        out.l.insert (out.l.end(), outs.getReadPointer (0), outs.getReadPointer (0) + block);
        out.r.insert (out.r.end(), outs.getReadPointer (1), outs.getReadPointer (1) + block);
    }
    out.l.resize ((size_t) total);
    out.r.resize ((size_t) total);
    eng.stop();
    eng.audioDeviceStopped();
    eng.setEdit (nullptr);
    return out;
}

/** The mix rendered offline (export's path), from `startBeat` for `beats` beats. */
Played renderMix (PluginHost& host, AudioPool& pool, PropertiesFile& props, Edit& e, int block, double startBeat, double beats)
{
    Engine eng (host, pool, props);
    eng.setEdit (&e);
    FakeDevice dev (2, 2, 0, 0, block);
    eng.audioDeviceAboutToStart (&dev);
    eng.rebuild();
    Engine::ExportSettings s;
    s.mix = true;
    s.stems = false;
    s.startBeat = startBeat;
    s.endBeat = startBeat + beats;
    s.tailSeconds = 0.0;
    Played out;
    eng.renderOffline (s, [] (double) { return true; },
                       [&] (const std::vector<Engine::RenderTap>&, int64 length)
                       {
                           out.l.assign ((size_t) length, 0.0f);
                           out.r.assign ((size_t) length, 0.0f);
                           return Result::ok();
                       },
                       [&] (int, const AudioBuffer<float>& b, int start, int count, int64 at)
                       {
                           for (int i = 0; i < count; ++i)
                           {
                               out.l[(size_t) (at + i)] = b.getSample (0, start + i);
                               out.r[(size_t) (at + i)] = b.getSample (1, start + i);
                           }
                       });
    eng.audioDeviceStopped();
    eng.setEdit (nullptr);
    return out;
}

bool sameSamples (const std::vector<float>& a, const std::vector<float>& b, size_t from = 0, size_t count = SIZE_MAX, size_t bFrom = 0)
{
    count = jmin (count, a.size() - jmin (a.size(), from), b.size() - jmin (b.size(), bFrom));
    return count > 0 && std::memcmp (a.data() + from, b.data() + bFrom, count * sizeof (float)) == 0;
}

/** The largest difference from what the lane says, over samples [from, to). */
float worstError (const std::vector<float>& got, int64 from, int64 to, const std::function<float (int64)>& want, int64* where = nullptr)
{
    float worst = 0.0f;
    for (int64 n = from; n < to && n < (int64) got.size(); ++n)
    {
        const float d = std::abs (got[(size_t) n] - want (n));
        if (d > worst)
        {
            worst = d;
            if (where != nullptr) *where = n;
        }
    }
    return worst;
}

/** LFO regions on automation lanes (0.26.0). */
void automationLfoTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    constexpr double spb = 24000.0;   // 120 BPM at 48 kHz
    const int declick = (int) (kAutomationDeclickSeconds * 48000.0);
    auto noPlugins = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };
    auto near = [] (float a, float b, float tol = 1.0e-5f) { return std::abs (a - b) <= tol; };

    std::cout << "Automation: LFO regions (shapes, rates, riding the line)" << std::endl;
    {
        LfoRegion r;
        auto wave = [&] (LfoShape s, double c) { r.shape = s; return automation::lfoWave (r, c, 0.0); };
        check (near (wave (LfoShape::sine, 0.0), 0.0f) && near (wave (LfoShape::sine, 0.25), 1.0f) && near (wave (LfoShape::sine, 0.75), -1.0f)
                   && near (wave (LfoShape::sine, 3.25), 1.0f),
               "sine: 0, up at a quarter, down at three quarters, every cycle");
        check (near (wave (LfoShape::triangle, 0.25), 1.0f) && near (wave (LfoShape::triangle, 0.5), 0.0f) && near (wave (LfoShape::triangle, 0.75), -1.0f)
                   && near (wave (LfoShape::triangle, 0.125), 0.5f),
               "triangle: straight lines between its corners");
        check (near (wave (LfoShape::sawUp, 0.0), -1.0f) && near (wave (LfoShape::sawUp, 0.75), 0.5f)
                   && near (wave (LfoShape::sawDown, 0.0), 1.0f) && near (wave (LfoShape::sawDown, 0.25), 0.5f),
               "saw up climbs, saw down falls");
        r.width = 0.25f;
        check (wave (LfoShape::square, 0.1) == 1.0f && wave (LfoShape::square, 0.3) == -1.0f && wave (LfoShape::square, 1.2) == 1.0f,
               "square: up for its width, then down");
        r.width = 0.5f;
        r.seed = 7;
        const float a0 = wave (LfoShape::randomSteps, 2.1), a1 = wave (LfoShape::randomSteps, 2.9), b0 = wave (LfoShape::randomSteps, 3.1);
        check (a0 == a1 && a0 != b0 && std::abs (a0) <= 1.0f && std::abs (b0) <= 1.0f, "random steps: one value a cycle, a new one the next");
        check (near (wave (LfoShape::smoothRandom, 3.0), b0) && near (wave (LfoShape::smoothRandom, 2.0), a0)
                   && std::abs (wave (LfoShape::smoothRandom, 2.999) - b0) < 1.0e-3f,
               "smooth random glides from each cycle's value to the next");
        check (std::abs (automation::lfoWave (r, 0.001, 0.01) - automation::lfoWave (r, 0.001, 0.0)) > 0.1f || r.shape != LfoShape::sawUp,
               "a jump can take a little time (the declick)");

        AutoTarget pan = AutoTarget::pan();
        LfoRegion q;
        q.depth = 0.5f;
        q.direction = LfoDirection::around;
        check (near (automation::lfoApply (pan, q, 0.0f, 1.0f), 0.5f) && near (automation::lfoApply (pan, q, 0.0f, -1.0f), -0.5f),
               "around the line: half the depth each way (depth is of the whole range)");
        q.direction = LfoDirection::above;
        check (near (automation::lfoApply (pan, q, 0.0f, -1.0f), 0.0f) && near (automation::lfoApply (pan, q, 0.0f, 1.0f), 1.0f), "above the line: up from it only");
        q.direction = LfoDirection::below;
        check (near (automation::lfoApply (pan, q, 0.0f, 1.0f), -1.0f) && near (automation::lfoApply (pan, q, 0.0f, -1.0f), 0.0f), "below the line: down from it only");
        q.direction = LfoDirection::around;
        q.depth = 1.0f;
        check (automation::lfoApply (AutoTarget::volume(), q, 0.9f, 1.0f) == 1.0f && automation::lfoApply (AutoTarget::volume(), q, 0.1f, -1.0f) == 0.0f,
               "it never goes past the control's range");

        check (automation::lfoRateBeats ("1/8", 4.0) == 0.5 && automation::lfoRateBeats ("1/8d", 4.0) == 0.75
                   && std::abs (automation::lfoRateBeats ("1/4t", 4.0) - 2.0 / 3.0) < 1.0e-12 && automation::lfoRateBeats ("2bar", 3.0) == 6.0
                   && automation::lfoRateBeats ("8bar", 4.0) == 32.0 && automation::lfoRateBeats ("1/32", 4.0) == 0.125
                   && automation::lfoRateBeats ("1/3", 4.0) == 0.0,
               "rates: 1/32 to 8 bars, dotted and triplet, bars in the song's time signature");
        LfoRegion pr;
        const bool parsed = automation::parseLfoRate ("1/16 triplet", pr) && pr.synced && pr.rate == "1/16t"
                         && automation::parseLfoRate ("2 bars", pr) && pr.rate == "2bar"
                         && automation::parseLfoRate ("1/8 dotted", pr) && pr.rate == "1/8d"
                         && automation::parseLfoRate ("2.5 Hz", pr) && ! pr.synced && near (pr.hz, 2.5f)
                         && ! automation::parseLfoRate ("fast", pr) && ! automation::parseLfoRate ("1/5", pr);
        check (parsed, "rates in words: \"1/16 triplet\", \"2 bars\", \"1/8 dotted\", \"2.5 Hz\" (and not \"fast\")");
        check (std::abs (automation::lfoPeriodBeats (pr, 4.0, 120.0) - 0.8) < 1.0e-9, "a free rate: 2.5 Hz at 120 BPM is 0.8 of a beat");
        check (automation::lfoRateName ("1/8d") == "1/8 dotted" && automation::lfoRateName ("1bar") == "1 bar" && automation::lfoRateName ("4bar") == "4 bars",
               "rate names: \"1/8 dotted\", \"1 bar\", \"4 bars\"");

        // Riding a ramp: a pan sweep with a 1/4 triangle over it.
        AutoLane lane;
        lane.target = AutoTarget::pan();
        automation::addPoint (lane, { 0.0, -0.5f });
        automation::addPoint (lane, { 8.0, 0.5f });
        LfoRegion tri;
        tri.start = 0.0;
        tri.end = 8.0;
        tri.shape = LfoShape::triangle;
        tri.rate = "1/4";
        tri.depth = 0.2f;
        check (automation::addLfo (lane, tri, 4.0, 120.0) == 0, "an LFO goes on the lane");
        bool rides = true;
        for (double b : { 0.25, 2.25, 4.75, 6.5, 7.25 })
        {
            const float w = automation::lfoWave (tri, b / 1.0, 0.0);
            rides = rides && near (lane.playedAt (b, 4.0, 120.0), lane.valueAt (b) + w * 0.2f, 1.0e-5f);
        }
        check (rides && near (lane.playedAt (2.25, 4.0, 120.0), -0.5f + 2.25f / 8.0f + 0.2f, 1.0e-5f), "it rides on the drawn line: the line is its centre");
        check (lane.playedAt (8.5, 4.0, 120.0) == lane.valueAt (8.5), "after it, the line plays as drawn");

        // Regions stay apart: one over another's middle trims it, keeping its waveform in place.
        LfoRegion inner = tri;
        inner.start = 2.0;
        inner.end = 3.0;
        inner.shape = LfoShape::sine;
        const float before6 = lane.playedAt (6.3, 4.0, 120.0);
        automation::addLfo (lane, inner, 4.0, 120.0);
        check (lane.lfos.size() == 3 && lane.lfos[0].end == 2.0 && lane.lfos[1].start == 2.0 && lane.lfos[2].start == 3.0
                   && near (lane.playedAt (6.3, 4.0, 120.0), before6, 1.0e-5f),
               "an LFO over another's middle splits it, and the rest keeps its waveform where it was");
        automation::setLfoSpan (lane, 1, 1.0, 5.0);
        check (lane.lfos[1].start == 2.0 && lane.lfos[1].end == 3.0, "moving or resizing stops at its neighbours");
        automation::removeLfo (lane, 1);
        check (lane.lfos.size() == 2 && lane.lfoAt (2.5) == -1 && lane.lfoAt (3.5) == 1, "removing one leaves the line under it");

        // isFlat: never inside a region.
        AutoLane flat;
        flat.target = AutoTarget::volume();
        automation::addPoint (flat, { 0.0, -6.0f });
        LfoRegion sq = automation::defaultLfo (flat.target, 4.0, 8.0);
        automation::addLfo (flat, sq, 4.0, 120.0);
        const auto fc = AutoCurve::compile (flat, spb, declick, 4.0, 48000.0);
        check (fc.isFlat (0.0, 4096) && ! fc.isFlat (4.0 * spb + 100.0, 64) && ! fc.isFlat (4.0 * spb - 32.0, 64) && fc.isFlat (8.0 * spb + 10.0, 512),
               "a curve isn't flat where an LFO plays (and is elsewhere)");
        // Discrete targets snap to their steps.
        AutoTarget menu = AutoTarget::parameter ("p-1", "mode", "Mode", 4);
        AutoLane ml;
        ml.target = menu;
        automation::addPoint (ml, { 0.0, 0.5f });
        LfoRegion mt;
        mt.start = 0.0;
        mt.end = 8.0;
        mt.shape = LfoShape::triangle;
        mt.depth = 1.0f;
        automation::addLfo (ml, mt, 4.0, 120.0);
        const auto mc = AutoCurve::compile (ml, spb, 0.0, 4.0, 48000.0);
        bool snapped = true;
        std::set<int> seen;
        for (double x = 0.0; x < 8.0 * spb; x += 997.0)
        {
            const float v = mc.valueAt (x);
            const int k = roundToInt (v * 3.0f);
            snapped = snapped && std::abs (v * 3.0f - (float) k) < 1.0e-5f;
            seen.insert (k);
        }
        check (snapped && seen.size() >= 3, "a menu's LFO snaps to its choices (it visits all " + String ((int) seen.size()) + ")");

        // Random shapes are the same every time; a re-roll changes them.
        AutoLane rl;
        rl.target = AutoTarget::pan();
        automation::addPoint (rl, { 0.0, 0.0f });
        LfoRegion rr;
        rr.start = 0.0;
        rr.end = 16.0;
        rr.shape = LfoShape::randomSteps;
        rr.depth = 1.0f;
        rr.seed = 12345;
        automation::addLfo (rl, rr, 4.0, 120.0);
        const auto c1 = AutoCurve::compile (rl, spb, declick, 4.0, 48000.0);
        const auto c2 = AutoCurve::compile (rl, spb, declick, 4.0, 48000.0);
        std::vector<float> f1 (8192), f2 (8192);
        c1.fill (3.0 * spb, 8192, f1.data());
        c2.fill (3.0 * spb, 8192, f2.data());
        bool same = std::memcmp (f1.data(), f2.data(), f1.size() * sizeof (float)) == 0;
        int differ = 0;
        auto rolled = rl;
        automation::rerollLfo (rolled.lfos[0]);
        for (double b = 0.25; b < 16.0; b += 0.5)
            differ += rl.playedAt (b, 4.0, 120.0) != rolled.playedAt (b, 4.0, 120.0) ? 1 : 0;
        check (same && rolled.lfos[0].seed != 12345u && differ > 20, "random steps play the same values every time; re-roll picks new ones (" + String (differ) + "/32 changed)");
        bool fillMatches = true;
        for (int n = 0; n < 8192; n += 37)
            fillMatches = fillMatches && f1[(size_t) n] == c1.valueAt (3.0 * spb + n);
        check (fillMatches, "a block filled at once equals the value read sample by sample, to the bit");

        // Flatten: points that play it closely, and the region goes.
        AutoLane fl;
        fl.target = AutoTarget::pan();
        automation::addPoint (fl, { 0.0, -0.6f });
        automation::addPoint (fl, { 8.0, 0.6f, AutoShape::curve, 0.5f });
        automation::addPoint (fl, { 12.0, 0.0f });
        for (auto shape : { LfoShape::sine, LfoShape::triangle, LfoShape::square, LfoShape::sawUp, LfoShape::smoothRandom, LfoShape::randomSteps })
        {
            auto f = fl;
            LfoRegion s2;
            s2.start = 1.0;
            s2.end = 9.0;
            s2.shape = shape;
            s2.rate = "1/8d";
            s2.depth = 0.4f;
            s2.phase = 0.1f;
            s2.seed = 99;
            automation::addLfo (f, s2, 4.0, 120.0);
            auto flatOne = f;
            automation::flattenLfo (flatOne, 0, 4.0, 120.0);
            float worst = 0.0f;
            int bad = 0;
            for (double b = 0.0; b < 12.0; b += 0.00731)
            {
                const float d = std::abs (f.playedAt (b, 4.0, 120.0) - flatOne.valueAt (b));
                // Right at a jump the two can sit on either side of it.
                if (d > 0.02f) ++bad;
                else worst = jmax (worst, d);
            }
            check (flatOne.lfos.empty() && bad <= 3 && worst < 0.02f,
                   "flattening a " + automation::lfoShapeName (shape).toLowerCase() + " matches it closely (worst " + String (worst, 4) + ", "
                       + String ((int) flatOne.points.size()) + " points, " + String (bad) + " off at jumps)");
        }
        AutoLane mf;
        mf.target = AutoTarget::mute();
        automation::addPoint (mf, { 0.0, 0.0f });
        LfoRegion ms;
        ms.start = 0.0;
        ms.end = 4.0;
        ms.shape = LfoShape::square;
        ms.rate = "1/4";
        ms.depth = 1.0f;
        ms.direction = LfoDirection::above;
        automation::addLfo (mf, ms, 4.0, 120.0);
        auto mflat = mf;
        automation::flattenLfo (mflat, 0, 4.0, 120.0);
        bool exact = true;
        for (double b = 0.05; b < 5.0; b += 0.1)
            exact = exact && mf.playedAt (b, 4.0, 120.0) == mflat.valueAt (b);
        check (exact && mflat.points.size() >= 8, "flattening a mute stutter gives step points that mute and unmute in the same places");
    }

    // The engine: a session that plays a constant 1.0, so the output is the gain.
    Edit e;
    e.workDir = dir.getChildFile ("automation-lfo");
    e.sampleRate = 48000.0;
    e.tempo = 120.0;
    auto dc = e.addTrack (TrackKind::audio, "DC");
    dc->input.channel = -1;
    dc->plugins.push_back (makeTestSlot (std::make_unique<DcPlugin>(), "DC"));
    const int total = (int) (4.0 * spb);
    {
        auto& v = e.laneFor (*dc, AutoTarget::volume());
        v.points.clear();
        automation::addPoint (v, { 0.0, faderPosToDb (0.4f) });
        automation::addPoint (v, { 4.0, faderPosToDb (0.7f) });
        LfoRegion s;
        s.start = 1.0;
        s.end = 3.0;
        s.shape = LfoShape::sine;
        s.rate = "1/8";
        s.depth = 0.2f;
        automation::addLfo (v, s, 4.0, 120.0);
    }
    auto line = [&] (int64 n) { return 0.4f + 0.3f * (float) ((double) n / (4.0 * spb)); };
    auto wantVol = [&] (int64 n)
    {
        const double beat = (double) n / spb;
        float c = line (n);
        if (beat >= 1.0 && beat < 3.0)
            c += (float) std::sin (MathConstants<double>::twoPi * (beat - 1.0) / 0.5) * 0.1f;
        return dbToGain (faderPosToDb (c));
    };

    std::cout << "Automation: LFO regions (playback)" << std::endl;
    {
        const auto p256 = renderLive (host, pool, props, e, 256, total);
        int64 at = 0;
        const float inside = worstError (p256.l, (int64) spb + declick, (int64) (3.0 * spb) - declick, wantVol, &at);
        const float outside = jmax (worstError (p256.l, 0, (int64) spb, wantVol), worstError (p256.l, (int64) (3.0 * spb) + 1, total, wantVol));
        check (inside < 1.0e-4f && outside < 2.0e-6f,
               "a 1/8 sine on a volume ramp plays sample for sample (worst " + String (inside, 7) + " at " + String (at) + "; outside " + String (outside, 7) + ")");
        bool smooth = true;
        for (int64 n = (int64) spb - 10; n < (int64) spb + declick + 10; ++n)
            smooth = smooth && std::abs (p256.l[(size_t) n] - p256.l[(size_t) n - 1]) < 0.01f;
        check (smooth, "it fades in over the declick at the region's start (no click)");
        const auto p64 = renderLive (host, pool, props, e, 64, total);
        const auto p997 = renderLive (host, pool, props, e, 997, total);
        check (sameSamples (p256.l, p64.l) && sameSamples (p256.l, p997.l), "the same at block sizes 64, 256 and 997, to the bit");
        const auto mix = renderMix (host, pool, props, e, 256, 0.0, 4.0);
        check (sameSamples (p256.l, mix.l), "an export plays the LFO exactly as playback does");
        const auto part = renderMix (host, pool, props, e, 997, 1.37, 1.0);
        check (sameSamples (p256.l, part.l, (size_t) (1.37 * spb), (size_t) spb), "a render that starts inside the region matches");

        // Seeking: a jump lands on the right value.
        const int seekAt = 256 * 30;
        const auto ps = renderLive (host, pool, props, e, 256, total, 1, [&] (Engine& eng, int64 done) { if (done == seekAt) eng.seekTo (2.25); });
        float seekErr = 0.0f;
        for (int i = 0; i < 4000; ++i)
            seekErr = jmax (seekErr, std::abs (ps.l[(size_t) (seekAt + i)] - p256.l[(size_t) (2.25 * spb) + (size_t) i]));
        check (seekErr < 1.0e-6f, "after a seek it plays what's at the new position (worst " + String (seekErr, 8) + ")");

        // Loops restart it in phase.
        e.loopEnabled = true;
        e.loopStart = 0.0;
        e.loopEnd = 2.0;
        const auto pl = renderLive (host, pool, props, e, 256, total);
        float loopErr = 0.0f;
        for (int64 n = 0; n < (int64) (2.0 * spb); ++n)
            loopErr = jmax (loopErr, std::abs (pl.l[(size_t) (n + 2.0 * spb)] - p256.l[(size_t) n]));
        check (loopErr < 1.0e-6f, "a loop plays the LFO again from the same place in its cycle (worst " + String (loopErr, 8) + ")");
        e.loopEnabled = false;

        // Four threads: more tracks, a random LFO on pan.
        auto dc2 = e.addTrack (TrackKind::audio, "DC 2");
        dc2->input.channel = -1;
        dc2->plugins.push_back (makeTestSlot (std::make_unique<DcPlugin>(), "DC"));
        auto& pan = e.laneFor (*dc2, AutoTarget::pan());
        pan.points.clear();
        automation::addPoint (pan, { 0.0, 0.0f });
        LfoRegion rnd;
        rnd.start = 0.5;
        rnd.end = 3.5;
        rnd.shape = LfoShape::randomSteps;
        rnd.rate = "1/16";
        rnd.depth = 0.8f;
        rnd.seed = 4242;
        automation::addLfo (pan, rnd, 4.0, 120.0);
        const auto one = renderLive (host, pool, props, e, 256, total, 1);
        const auto four = renderLive (host, pool, props, e, 256, total, 4);
        check (sameSamples (one.l, four.l) && sameSamples (one.r, four.r), "four threads play LFOs identically to one, to the bit");
        e.removeTrack (dc2->id);

        // Mute: a square stutters, with the declick on every step.
        e.removeLane (*dc, AutoTarget::volume());
        dc->volumeDb = 0.0f;
        auto& m = e.laneFor (*dc, AutoTarget::mute());
        m.points.clear();
        automation::addPoint (m, { 0.0, 0.0f });
        automation::addLfo (m, automation::defaultLfo (AutoTarget::mute(), 0.0, 4.0), 4.0, 120.0);
        Edit::findLane (*dc, AutoTarget::mute())->lfos[0].rate = "1/4";
        const auto pm = renderLive (host, pool, props, e, 256, total);
        float jump = 0.0f;
        for (size_t n = 1; n < (size_t) total; ++n)
            jump = jmax (jump, std::abs (pm.l[n] - pm.l[n - 1]));
        const auto q = [&] (double beat) { return pm.l[(size_t) (beat * spb)]; };
        check (near (q (0.25), 0.0f, 1.0e-6f) && near (q (0.75), 1.0f, 1.0e-6f) && near (q (1.25), 0.0f, 1.0e-6f) && near (q (3.75), 1.0f, 1.0e-6f)
                   && near (q (4.0 - 1.0 / spb), 1.0f, 1.0e-6f),
               "a square on mute stutters: muted for the first half of each beat (" + String (q (0.25)) + " " + String (q (0.75)) + " "
                   + String (q (1.25)) + " " + String (q (3.75)) + " " + String (q (4.0 - 1.0 / spb)) + ")");
        check (jump <= 0.0626f, "...and each step ramps over the declick, as a drawn one does (biggest step " + String (jump, 4) + ")");
        const auto pm4 = renderMix (host, pool, props, e, 333, 0.0, 4.0);
        check (sameSamples (pm.l, pm4.l), "...and an export stutters in the same samples");
        e.removeLane (*dc, AutoTarget::mute());
    }

    std::cout << "Automation: LFO regions on a plug-in parameter" << std::endl;
    {
        Edit pe;
        pe.workDir = dir.getChildFile ("automation-lfo-params");
        pe.sampleRate = 48000.0;
        pe.tempo = 120.0;
        auto t = pe.addTrack (TrackKind::audio, "DC");
        t->input.channel = -1;
        t->plugins.push_back (makeTestSlot (std::make_unique<DcPlugin>(), "DC"));
        auto gainSlot = makeTestSlot (std::make_unique<ParamGainPlugin>(), "Gainer");
        t->plugins.push_back (gainSlot);
        auto* gain = dynamic_cast<ParamGainPlugin*> (gainSlot->instance.get());
        const auto target = Edit::parameterTarget (*gainSlot, *gain->gain);
        auto& lane = pe.laneFor (*t, target);
        lane.points.clear();
        automation::addPoint (lane, { 0.0, 0.2f });
        automation::addPoint (lane, { 4.0, 0.8f });
        LfoRegion tr;
        tr.start = 1.0;
        tr.end = 3.0;
        tr.shape = LfoShape::triangle;
        tr.rate = "1/8";
        tr.depth = 0.3f;
        automation::addLfo (lane, tr, 4.0, 120.0);
        const auto curve = AutoCurve::compile (*Edit::findLane (*t, target), spb, 0.0, 4.0, 48000.0);
        auto cell = [] (int64 n) { return n - ((n % Engine::kParameterGrid) + Engine::kParameterGrid) % Engine::kParameterGrid; };
        const auto p256 = renderLive (host, pool, props, pe, 256, total);
        const float err = worstError (p256.l, 0, total, [&] (int64 n) { return curve.valueAt ((double) cell (n)); });
        const double b = 1.0625;   // an eighth of a cycle in: a quarter of the way up the triangle... and back
        check (err < 1.0e-6f && std::abs (curve.valueAt (b * spb) - (0.2f + 0.6f * (float) (b / 4.0) + 0.5f * 0.15f)) < 1.0e-4f,
               "an LFO on a plug-in's knob plays on the 64-sample grid, riding the line (worst " + String (err, 8) + ")");
        const auto p997 = renderLive (host, pool, props, pe, 997, total);
        check (sameSamples (p256.l, p997.l), "...the same at any block size");
        check (sameSamples (p256.l, renderMix (host, pool, props, pe, 256, 0.0, 4.0).l), "...and in an export");
    }

    std::cout << "Automation: LFO regions (files, Lathe Cloud, undo)" << std::endl;
    {
        Edit fe;
        auto vox = fe.addTrack (TrackKind::audio, "Vox");
        auto& v = fe.laneFor (*vox, AutoTarget::volume());
        automation::addPoint (v, { 8.0, -12.0f });
        const auto noLfo = fe.toVar (false);
        check ((int) noLfo["version"] == 2 && (int) noLfo["needs"] == 2, "a song with lanes but no LFO is still format 2 (0.17-0.25 open it)");
        check (cloud::requiredAppVersion (noLfo) == "0.17.0", "...and any Lathe since 0.17 can push it");

        LfoRegion a;
        a.start = 4.0;
        a.end = 8.0;
        a.shape = LfoShape::square;
        a.synced = false;
        a.hz = 3.5f;
        a.width = 0.3f;
        a.depth = 0.25f;
        a.phase = 0.125f;
        a.direction = LfoDirection::below;
        a.seed = 3000000000u;
        LfoRegion b2;
        b2.start = 12.0;
        b2.end = 16.0;
        b2.shape = LfoShape::smoothRandom;
        b2.rate = "1/4t";
        b2.seed = 77;
        automation::addLfo (v, a, 4.0, 120.0);
        automation::addLfo (v, b2, 4.0, 120.0);
        auto saved = fe.toVar (false);
        check ((int) saved["version"] == 3 && (int) saved["needs"] == 3,
               "a song with an LFO is format 3 and needs it, so 0.25 and older refuse it rather than drop the LFO");
        check (cloud::requiredAppVersion (saved) == "0.26.0", "pushing it requires Lathe 0.26.0");
        auto lfoJson = saved["tracks"][0]["automation"][0]["lfo"];
        check (lfoJson.size() == 2 && lfoJson[0]["shape"].toString() == "square" && (double) lfoJson[0]["hz"] == 3.5
                   && lfoJson[1]["rate"].toString() == "1/4t" && lfoJson[0]["direction"].toString() == "below",
               "regions are saved in the lane: " + JSON::toString (lfoJson[0], true));
        // Keys from a newer Lathe, in a region and on the lane.
        if (auto* o = lfoJson[0].getDynamicObject()) o->setProperty ("swing", 0.25);
        if (auto* o = saved["tracks"][0]["automation"][0].getDynamicObject()) o->setProperty ("curveMode", "log");
        Edit back;
        check (back.loadFrom (saved, File(), noPlugins).wasOk(), "it opens again");
        const auto* bl = Edit::findLane (*back.tracks[0], AutoTarget::volume());
        bool same = bl != nullptr && bl->lfos.size() == 2;
        if (same)
        {
            auto ea = a;
            ea.extras = bl->lfos[0].extras;
            same = bl->lfos[0] == ea && bl->lfos[1] == b2;
        }
        check (same, "every setting comes back (shape, free rate, width, depth, phase, direction, seed)");
        const auto again = back.toVar (false);
        check ((double) again["tracks"][0]["automation"][0]["lfo"][0]["swing"] == 0.25
                   && again["tracks"][0]["automation"][0]["curveMode"].toString() == "log",
               "keys a newer Lathe added to a region or a lane are written back as they were");
        auto future = JSON::parse (JSON::toString (saved));   // a copy (a var shares its object)
        future.getDynamicObject()->setProperty ("needs", Edit::kFormatVersion + 1);
        check (Edit().loadFrom (future, File(), noPlugins).failed(), "a song that needs a newer format than 3 is refused");
        check ((int) saved["needs"] > Edit::kAutomationFormat, "(a Lathe that reads format 2 at most refuses needs 3)");

        // Cloud: a change to a region is a change; the summary says so; merging keeps them.
        const auto summary = cloud::summariseChanges (noLfo, saved);
        check (summary.contains ("volume LFO added in bars 2-4"), "the change summary says where an LFO went: " + summary.replace ("\n", " / "));
        auto lessDeep = v;
        lessDeep.lfos[0].depth = 0.5f;
        check (! v.sameContent (lessDeep), "a region's settings are part of the lane's content");
        Edit theirsEdit;
        theirsEdit.loadFrom (noLfo, File(), noPlugins);
        automation::addPoint (theirsEdit.laneFor (*theirsEdit.tracks[0], AutoTarget::pan()), { 4.0, 0.5f });
        const auto merged = cloud::mergeProjects (noLfo, saved, theirsEdit.toVar (false));
        check (merged.conflicts.empty() && merged.project["tracks"][0]["automation"].size() == 2
                   && merged.project["tracks"][0]["automation"][0]["lfo"].size() == 2 && (int) merged.project["needs"] == 3,
               "merging keeps your LFOs with their new lane, and the combined song needs format 3 (" + String ((int) merged.conflicts.size()) + " "
                   + String (merged.project["tracks"][0]["automation"].size()) + " " + String (merged.project["tracks"][0]["automation"][0]["lfo"].size())
                   + " " + merged.project["needs"].toString() + ")");

        // Undo: adding, editing and removing are one step each.
        Edit u;
        auto ut = u.addTrack (TrackKind::audio, "Bass");
        auto& ul = u.laneFor (*ut, AutoTarget::pan());
        automation::addPoint (ul, { 4.0, 0.5f });
        u.automationChanged();
        u.commitUndoStep();
        const int depth = u.getUndoDepth();
        auto stepOf = [&] (std::function<void (AutoLane&)> f)
        {
            u.commitUndoStep();
            f (*Edit::findLane (*ut, AutoTarget::pan()));
            u.automationChanged();
            u.commitUndoStep();
        };
        stepOf ([&] (AutoLane& l) { automation::addLfo (l, automation::defaultLfo (l.target, 0.0, 4.0), 4.0, 120.0); });
        check (u.getUndoDepth() == depth + 1 && u.getDoneSteps().back().label.contains ("Pan automation"),
               "adding an LFO is one undo step (\"" + u.getDoneSteps().back().label + "\")");
        stepOf ([] (AutoLane& l) { l.lfos[0].depth = 0.9f; });
        stepOf ([] (AutoLane& l) { automation::rerollLfo (l.lfos[0]); });
        stepOf ([] (AutoLane& l) { automation::flattenLfo (l, 0, 4.0, 120.0); });
        check (u.getUndoDepth() == depth + 4 && Edit::findLane (*ut, AutoTarget::pan())->lfos.empty(), "editing, re-rolling and flattening are a step each");
        u.undo();
        check (Edit::findLane (*ut, AutoTarget::pan())->lfos.size() == 1, "undo brings the flattened LFO back");
        u.undo();
        u.undo();
        check (near (Edit::findLane (*ut, AutoTarget::pan())->lfos[0].depth, 0.3f), "...and its earlier depth");
        u.undo();
        check (Edit::findLane (*ut, AutoTarget::pan())->lfos.empty(), "...and undoing the add takes it away");
        u.redo();
        check (Edit::findLane (*ut, AutoTarget::pan())->lfos.size() == 1, "redo puts it back");
    }

    std::cout << "Automation: LFO regions (the AI assistant)" << std::endl;
    {
        Edit s;
        s.tempo = 120.0;
        auto lead = s.addTrack (TrackKind::audio, "Lead");
        Engine eng (host, pool, props);
        eng.setEdit (&s);
        assistant::Tools tools (s, eng);
        String status;
        auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
        auto change = [&] (const String& json) { return tools.call ("edit_session", JSON::parse (R"({"changes":)" + json + "}"), status); };
        s.commitUndoStep();
        const int depth = s.getUndoDepth();

        auto r = change (R"([{"action":"set_automation","track":"Lead","lane":"pan","from_bar":1,"to_bar":9,"start":"50% L","end":"50% R"},
                             {"action":"set_lfo","track":"Lead","lane":"pan","from_bar":3,"to_bar":5,"wave":"triangle","rate":"1/8 dotted","depth":40}])");
        check (! (bool) r["isError"] && text (r).contains ("triangle at 1/8 dotted, depth 40%"), "set_lfo adds an LFO over a sweep: " + text (r).replace ("\n", " / "));
        check (s.getUndoDepth() == depth + 1, "...in one undo step");
        // Look the lane up after each call: a call that fails puts every lane back as it was.
        auto panLane = [&] { return Edit::findLane (*lead, AutoTarget::pan()); };
        const AutoLane* pl = panLane();
        check (pl != nullptr && pl->lfos.size() == 1 && pl->lfos[0].start == 8.0 && pl->lfos[0].end == 16.0 && pl->lfos[0].rate == "1/8d"
                   && near (pl->lfos[0].depth, 0.4f) && pl->lfos[0].shape == LfoShape::triangle,
               "it's on the lane from bar 3 to bar 5");
        const auto d = JSON::parse (text (tools.call ("describe_track", JSON::parse (R"({"track":"Lead"})"), status)));
        const auto lfo0 = d["automation"][0]["lfos"][0];
        check ((int) lfo0["lfo"] == 1 && lfo0["wave"].toString() == "triangle" && lfo0["rate"].toString() == "1/8 dotted"
                   && lfo0["depth"].toString() == "40%" && std::abs ((double) lfo0["from_bar"] - 3.0) < 1.0e-9,
               "describe_track lists it: " + JSON::toString (lfo0, true));
        const auto sess = JSON::parse (text (tools.call ("describe_session", var (new DynamicObject()), status)));
        check (sess["tracks"][0]["automation"].toString().contains ("1 LFO"), "describe_session mentions it: " + sess["tracks"][0]["automation"].toString());

        r = change (R"([{"action":"set_lfo","track":"Lead","lane":"pan","lfo":"edit","lfo_index":1,"wave":"random","depth":"60%","from_bar":4,"to_bar":7}])");
        pl = panLane();
        check (! (bool) r["isError"] && pl->lfos[0].shape == LfoShape::randomSteps && near (pl->lfos[0].depth, 0.6f) && pl->lfos[0].start == 12.0
                   && pl->lfos[0].end == 24.0,
               "set_lfo edit changes its wave and depth, and moves it: " + text (r));
        const auto seed = pl->lfos[0].seed;
        r = change (R"([{"action":"set_lfo","track":"Lead","lane":"pan","lfo":"reroll","at_bar":5}])");
        pl = panLane();
        check (! (bool) r["isError"] && pl->lfos[0].seed != seed, "set_lfo reroll gives it new random values");
        r = change (R"([{"action":"set_lfo","track":"Lead","lane":"pan","lfo":"edit","rate":"2.5 Hz","direction":"above"}])");
        pl = panLane();
        check (! (bool) r["isError"] && ! pl->lfos[0].synced && near (pl->lfos[0].hz, 2.5f) && pl->lfos[0].direction == LfoDirection::above,
               "a lane with one LFO needs no index; free rates in Hz");
        r = change (R"([{"action":"set_lfo","track":"Lead","lane":"pan","from_bar":2,"to_bar":3,"wave":"wobbly"}])");
        pl = panLane();
        check ((bool) r["isError"] && text (r).contains ("\"wave\""), "an unknown wave is refused: " + text (r));
        r = change (R"([{"action":"set_lfo","track":"Lead","lane":"pan","from_bar":1,"to_bar":2,"rate":"1/5"}])");
        pl = panLane();
        check ((bool) r["isError"] && pl->lfos.size() == 1, "...as is a rate it can't read, and nothing changes");
        const auto pointsBefore = pl->points.size();
        r = change (R"([{"action":"set_lfo","track":"Lead","lane":"pan","lfo":"flatten","lfo_index":1}])");
        pl = panLane();
        check (! (bool) r["isError"] && pl->lfos.empty() && pl->points.size() > pointsBefore + 10, "set_lfo flatten turns it into points: " + text (r));
        r = change (R"([{"action":"set_lfo","track":"Lead","lane":"pan","lfo":"remove"}])");
        pl = panLane();
        check ((bool) r["isError"] && text (r).contains ("no LFO"), "removing when there's none says so");
        r = change (R"([{"action":"set_lfo","track":"Lead","lane":"mute","from_bar":2,"to_bar":4,"rate":"1/16"}])");
        pl = panLane();
        const auto* ml = Edit::findLane (*lead, AutoTarget::mute());
        check (! (bool) r["isError"] && ml != nullptr && ml->lfos.size() == 1 && ml->lfos[0].shape == LfoShape::square && near (ml->lfos[0].depth, 1.0f),
               "an LFO on mute starts as a full-depth square (a stutter)");
        r = change (R"([{"action":"set_lfo","track":"Lead","lane":"mute","lfo":"remove","at_bar":3}])");
        pl = panLane();
        check (! (bool) r["isError"] && Edit::findLane (*lead, AutoTarget::mute())->lfos.empty(), "set_lfo remove takes it away");
        r = change (R"([{"action":"set_lfo","track":"Lead","lane":"volume","from_bar":1,"to_bar":9},
                        {"action":"clear_automation","track":"Lead","lane":"volume","from_bar":3,"to_bar":5}])");
        const auto* vl = Edit::findLane (*lead, AutoTarget::volume());
        check (! (bool) r["isError"] && vl->lfos.size() == 2 && vl->lfos[0].end == 8.0 && vl->lfos[1].start == 16.0,
               "clear_automation over part of an LFO cuts it out of there");
        eng.setEdit (nullptr);
    }
}

void automationTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    constexpr double spb = 24000.0;   // 120 BPM at 48 kHz
    const int declick = (int) (kAutomationDeclickSeconds * 48000.0);
    auto noPlugins = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };

    std::cout << "Automation: lanes" << std::endl;
    {
        AutoLane vol;
        vol.target = AutoTarget::volume();
        automation::addPoint (vol, { 4.0, kSilenceDb });
        automation::addPoint (vol, { 0.0, 0.0f });
        check (vol.points.size() == 2 && vol.points[0].beat == 0.0, "points stay in order of beat");
        const float mid = vol.valueAt (2.0);
        check (std::abs (mid - faderPosToDb (0.375f)) < 1.0e-4f,
               "volume runs in a straight line on the fader's scale (half way: " + String (mid, 2) + " dB)");
        check (vol.valueAt (-1.0) == 0.0f && vol.valueAt (9.0) == kSilenceDb, "before the first point and after the last, the lane holds");

        AutoLane pan;
        pan.target = AutoTarget::pan();
        automation::addPoint (pan, { 0.0, -1.0f, AutoShape::step });
        automation::addPoint (pan, { 2.0, 1.0f });
        check (pan.valueAt (1.99) == -1.0f && pan.valueAt (2.0) == 1.0f, "a step holds until the next point");
        AutoLane bend;
        bend.target = AutoTarget::pan();
        automation::addPoint (bend, { 0.0, 0.0f, AutoShape::curve, 0.8f });
        automation::addPoint (bend, { 1.0, 1.0f });
        check (bend.valueAt (0.25) > 0.5f, "a curve with positive tension starts fast");

        {
            float v = 0.0f;
            const bool ok = automation::parseValue (AutoKind::pan, "L", v) && v == -1.0f
                            && automation::parseValue (AutoKind::pan, "right", v) && v == 1.0f
                            && automation::parseValue (AutoKind::pan, "30% L", v) && std::abs (v + 0.3f) < 1.0e-6f
                            && automation::parseValue (AutoKind::pan, "C", v) && v == 0.0f
                            && automation::parseValue (AutoKind::volume, "-inf", v) && v == kSilenceDb
                            && automation::parseValue (AutoKind::volume, "-6 dB", v) && v == -6.0f
                            && ! automation::parseValue (AutoKind::pan, "loud", v);
            check (ok, "values in words: L, right, 30% L, C, -inf, -6 dB");
        }

        AutoLane mute;
        mute.target = AutoTarget::mute();
        automation::addPoint (mute, { 0.0, 0.3f, AutoShape::linear });
        check (mute.points[0].value == 0.0f && mute.points[0].shape == AutoShape::step, "mute is on or off and always steps");

        // Replacing a range keeps what plays on either side.
        AutoLane r;
        r.target = AutoTarget::volume();
        automation::addPoint (r, { 0.0, -10.0f });
        automation::addPoint (r, { 16.0, -10.0f });
        automation::replaceRange (r, { { 4.0, 0.0f }, { 6.0, 0.0f } }, 4.0, 8.0);
        check (std::abs (r.valueAt (3.999) - -10.0f) < 0.01f && std::abs (r.valueAt (5.0)) < 0.01f
                   && std::abs (r.valueAt (8.0) - -10.0f) < 0.01f && std::abs (r.valueAt (12.0) - -10.0f) < 0.01f,
               "replacing bars keeps the lane before and after them");
        automation::ramp (r, 8.0, 12.0, 0.0f, -20.0f, AutoShape::linear);
        check (std::abs (r.valueAt (8.0)) < 0.01f && std::abs (r.valueAt (12.0) - -20.0f) < 0.01f, "a ramp runs from its start to its end");
        const float at13 = r.valueAt (13.0), at3 = r.valueAt (3.0);
        automation::clearRange (r, 4.0, 13.0);
        check (automation::pointsIn (r, 4.01, 12.99).empty() && std::abs (r.valueAt (13.0) - at13) < 0.01f
                   && std::abs (r.valueAt (3.0) - at3) < 0.01f && std::abs (r.valueAt (16.0) - -10.0f) < 0.01f,
               "clearing a range takes its points out and keeps what follows");

        // Moving points keeps them in order.
        AutoLane m;
        m.target = AutoTarget::pan();
        for (double b : { 0.0, 1.0, 2.0, 3.0 })
            automation::addPoint (m, { b, 0.0f });
        automation::movePoints (m, { 1, 2 }, 5.0, 0.5f);
        check (m.points[1].beat == 2.0 && m.points[2].beat == 3.0 && m.points[3].beat == 3.0,
               "moved points go as far as the next point and no further");
        check (std::abs (m.points[1].value - 0.5f) < 1.0e-6f, "moving up raises the value");
        automation::movePoints (m, { 0 }, -3.0, 0.0f);
        check (m.points[0].beat == 0.0, "points never go before the start");

        // Files.
        Edit e;
        auto t = e.addTrack (TrackKind::audio, "Vox");
        auto ret = e.addTrack (TrackKind::bus, "Verb");
        t->getSend (ret->id, true)->levelDb = -12.0f;
        t->volumeDb = -3.0f;
        auto& lane = e.laneFor (*t, AutoTarget::volume());
        check (lane.points.size() == 1 && lane.points[0].value == -3.0f, "a new lane starts at the fader's value");
        automation::addPoint (lane, { 8.0, -12.0f, AutoShape::curve, -0.5f });
        automation::addPoint (e.laneFor (*t, AutoTarget::send (ret->uid)), { 4.0, 0.0f });
        t->showAutomation = true;
        auto saved = e.toVar (false);
        // A lane and a property from a newer Lathe.
        if (auto* tracks = saved["tracks"].getArray())
            if (auto* o = (*tracks)[0].getDynamicObject())
            {
                auto lanes = o->getProperty ("automation");
                DynamicObject::Ptr future = new DynamicObject();
                DynamicObject::Ptr target = new DynamicObject();
                target->setProperty ("kind", "param");
                target->setProperty ("plugin", "p-1234");
                future->setProperty ("target", var (target.get()));
                future->setProperty ("points", Array<var> { var (Array<var> { 1.0, 0.5 }) });
                lanes.getArray()->add (var (future.get()));
                o->setProperty ("sidechain", "kick");
            }
        saved.getDynamicObject()->setProperty ("tempoMap", Array<var> { 1, 2 });
        check ((int) saved["version"] == 2 && (int) saved["needs"] == 2, "a song with automation is format 2 and says it needs it");

        Edit back;
        check (back.loadFrom (saved, File(), noPlugins).wasOk(), "it opens again");
        auto bt = back.tracks[0];
        const auto* bl = Edit::findLane (*bt, AutoTarget::volume());
        check (bl != nullptr && bl->points.size() == 2 && bl->points[1].shape == AutoShape::curve && bl->points[1].tension == -0.5f
                   && bt->showAutomation,
               "lanes come back with their points, shapes and view");
        check (Edit::findLane (*bt, AutoTarget::send (back.buses[0]->uid)) != nullptr, "a send lane finds its return by tag");
        check (bt->automation.size() == 3 && ! bt->automation[2].isKnown(), "a lane from a newer Lathe is kept, not played");
        const auto again = back.toVar (false);
        check (again["tracks"][0]["automation"][2]["target"]["kind"].toString() == "param"
                   && again["tracks"][0]["sidechain"].toString() == "kick" && again["tempoMap"].isArray(),
               "...and written back as it was, with the other things a newer Lathe saved");

        auto future = saved;
        future.getDynamicObject()->setProperty ("needs", Edit::kFormatVersion + 1);
        Edit refuse;
        const auto r3 = refuse.loadFrom (future, File(), noPlugins);
        check (r3.failed() && r3.getErrorMessage().contains ("newer"), "a file that needs a newer Lathe is refused: " + r3.getErrorMessage());

        Edit plain;
        plain.addTrack (TrackKind::audio, "Gtr");
        auto old = plain.toVar (false);
        check (! old.hasProperty ("needs"), "a song without automation doesn't need format 2");
        old.getDynamicObject()->setProperty ("version", 1);
        Edit v1;
        check (v1.loadFrom (old, File(), noPlugins).wasOk() && v1.tracks[0]->automation.empty(), "a version 1 song opens with no lanes");

        // Undo: a lane edit is one step; view changes aren't steps.
        Edit u;
        auto ut = u.addTrack (TrackKind::audio, "Bass");
        u.commitUndoStep();
        const int depth = u.getUndoDepth();
        auto& ul = u.laneFor (*ut, AutoTarget::pan());
        automation::addPoint (ul, { 4.0, 1.0f });
        u.automationChanged();
        u.commitUndoStep();
        check (u.getUndoDepth() == depth + 1 && u.getDoneSteps().back().label.contains ("Pan automation"),
               "drawing a lane is one undo step (\"" + u.getDoneSteps().back().label + "\")");
        Edit::findLane (*ut, AutoTarget::pan())->shown = false;
        u.automationChanged();
        u.commitUndoStep();
        check (u.getUndoDepth() == depth + 1, "hiding a lane isn't an undo step");
        u.undo();
        check (ut->automation.empty(), "undo takes the lane away");
        u.redo();
        check (Edit::findLane (*ut, AutoTarget::pan()) != nullptr && Edit::findLane (*ut, AutoTarget::pan())->points.size() == 2,
               "redo puts it back");

        // Overrides.
        auto& ol = u.laneFor (*ut, AutoTarget::volume());
        automation::addPoint (ol, { 4.0, -6.0f });
        check (u.isAutomated (*ut, AutoTarget::volume()) && u.overrideAutomation (*ut, AutoTarget::volume())
                   && u.isOverridden (*ut, AutoTarget::volume()) && ! u.isAutomated (*ut, AutoTarget::volume()),
               "moving an automated fader overrides its lane");
        check (u.describeOverridden() == "Bass volume", "the warning names it: " + u.describeOverridden());
        u.reenableAutomation();
        check (u.overriddenLanes().empty() && u.isAutomated (*ut, AutoTarget::volume()), "re-enabling puts the lane back in charge");
        check (! u.overrideAutomation (*ut, AutoTarget::mute()), "a control without a lane isn't overridden");
    }

    std::cout << "Automation: Lathe Cloud" << std::endl;
    {
        Edit a;
        auto vox = a.addTrack (TrackKind::audio, "Vox");
        auto verb = a.addTrack (TrackKind::bus, "Verb");
        vox->getSend (verb->id, true)->levelDb = -10.0f;
        const auto plain = a.toVar (false);
        check (cloud::requiredAppVersion (plain).isEmpty(), "a song without automation can be pushed by any Lathe");

        auto& v = a.laneFor (*vox, AutoTarget::volume());
        automation::addPoint (v, { 32.0, 0.0f });
        automation::addPoint (v, { 40.0, -12.0f });
        const auto withLane = a.toVar (false);
        check (cloud::requiredAppVersion (withLane) == "0.17.0", "a song with automation needs Lathe 0.17 to push");
        const auto added = cloud::summariseChanges (plain, withLane);
        check (added.contains ("\"Vox\": volume automation added (bars 1-11, 3 points)"), "the change summary says a lane was added: " + added);

        Edit::findLane (*vox, AutoTarget::volume())->points[2].value = -6.0f;
        automation::addPoint (a.laneFor (*vox, AutoTarget::send (verb->uid)), { 16.0, 0.0f });
        a.laneFor (*a.master, AutoTarget::volume());
        automation::ramp (*Edit::findLane (*a.master, AutoTarget::volume()), 64.0, 72.0, 0.0f, kSilenceDb, AutoShape::linear);
        const auto edited = a.toVar (false);
        const auto changed = cloud::summariseChanges (withLane, edited);
        check (changed.contains ("volume automation changed in bar 11") && changed.contains ("send to Verb automation added")
                   && changed.contains ("Master: volume automation added (bars 1-19"),
               "...and what changed where, by bar: " + changed.replace ("\n", " / "));
        Edit::findLane (*vox, AutoTarget::volume())->shown = false;
        vox->showAutomation = true;
        check (cloud::summariseChanges (edited, a.toVar (false)) == "No changes", "showing or hiding lanes isn't a change");
        Edit::findLane (*vox, AutoTarget::volume())->on = false;
        check (cloud::summariseChanges (edited, a.toVar (false)).contains ("volume automation turned off"), "turning a lane off is");
        Edit::findLane (*vox, AutoTarget::volume())->on = true;

        // Merging: lanes are merged one at a time.
        const auto base = a.toVar (false);
        auto change = [&] (const var& from, std::function<void (Edit&)> f)
        {
            Edit e;
            e.loadFrom (from, File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
            f (e);
            return e.toVar (false);
        };
        const auto yours = change (base, [] (Edit& e) { automation::addPoint (*Edit::findLane (*e.tracks[0], AutoTarget::volume()), { 48.0, -3.0f }); });
        const auto theirs = change (base, [] (Edit& e)
        {
            auto& p = e.laneFor (*e.tracks[0], AutoTarget::pan());
            automation::addPoint (p, { 8.0, -1.0f });
        });
        auto merged = cloud::mergeProjects (base, yours, theirs);
        Edit m;
        m.loadFrom (merged.project, File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
        check (merged.conflicts.empty() && Edit::findLane (*m.tracks[0], AutoTarget::volume())->points.size() == 4
                   && Edit::findLane (*m.tracks[0], AutoTarget::pan()) != nullptr,
               "your volume lane and their pan lane on the same track both stay");

        const auto theirsToo = change (base, [] (Edit& e) { Edit::findLane (*e.tracks[0], AutoTarget::volume())->points.clear(); });
        auto clash = cloud::mergeProjects (base, yours, theirsToo);
        check (clash.conflicts.size() == 1 && clash.conflicts[0].what.contains ("volume automation"),
               "both changing the same lane is a conflict to choose (" + (clash.conflicts.empty() ? String() : clash.conflicts[0].what) + ")");
        if (! clash.conflicts.empty())
        {
            clash.conflicts[0].takeYours (clash.project);
            Edit k;
            k.loadFrom (clash.project, File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
            const auto* kl = Edit::findLane (*k.tracks[0], AutoTarget::volume());
            check (kl != nullptr && kl->points.size() == 4, "...and keeping yours puts your lane back");
        }

        // A copy from a Lathe before automation (format 1, no lanes) didn't delete them.
        auto old = change (base, [] (Edit& e) { e.tracks[0]->volumeDb = -4.0f; });
        if (auto* o = old.getDynamicObject())
        {
            o->setProperty ("version", 1);
            o->removeProperty ("needs");
        }
        for (auto* key : { "tracks", "returns" })
            if (auto* list = old[key].getArray())
                for (auto& ch : *list)
                    if (auto* co = ch.getDynamicObject())
                        co->removeProperty ("automation");
        old["master"].getDynamicObject()->removeProperty ("automation");
        auto fromOld = cloud::mergeProjects (base, old, base);
        Edit fo;
        fo.loadFrom (fromOld.project, File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
        check (fromOld.conflicts.empty() && fo.tracks[0]->volumeDb.load() == -4.0f && Edit::findLane (*fo.tracks[0], AutoTarget::volume()) != nullptr
                   && Edit::findLane (*fo.master, AutoTarget::volume()) != nullptr,
               "a copy made before automation keeps its other changes and doesn't take the lanes away");
        auto deleted = change (base, [] (Edit& e) { for (auto& t : e.allTracks()) t->automation.clear(); });
        auto fromNew = cloud::mergeProjects (base, deleted, base);
        Edit fn;
        fn.loadFrom (fromNew.project, File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
        check (! fn.hasAutomation(), "deleting every lane in 0.17 does delete them");

        // A song opened from before automation stays format 1 until it gets a lane.
        auto v1 = plain;
        v1.getDynamicObject()->setProperty ("version", 1);
        Edit reopened;
        reopened.loadFrom (v1, File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
        check ((int) reopened.toVar (false)["version"] == 1, "a format 1 song saved again without automation stays format 1");
        automation::addPoint (reopened.laneFor (*reopened.tracks[0], AutoTarget::pan()), { 4.0, 1.0f });
        check ((int) reopened.toVar (false)["version"] == 2, "...and becomes format 2 with its first lane");
    }

    std::cout << "Automation: the AI assistant" << std::endl;
    {
        Edit s;
        s.tempo = 120.0;
        auto lead = s.addTrack (TrackKind::audio, "Lead");
        auto verb = s.addTrack (TrackKind::bus, "Verb");
        lead->volumeDb = -3.0f;
        Engine eng (host, pool, props);
        eng.setEdit (&s);
        assistant::Tools tools (s, eng);
        String status;
        auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
        auto change = [&] (const String& json) { return tools.call ("edit_session", JSON::parse (R"({"changes":)" + json + "}"), status); };
        s.commitUndoStep();
        const int depth = s.getUndoDepth();

        auto r = change (R"([{"action":"set_automation","track":"Master","lane":"volume","from_bar":65,"to_bar":69,"start":0,"end":"-inf","shape":"curve","bend":-0.4},
                             {"action":"set_automation","track":"Lead","lane":"volume","from_bar":33,"to_bar":41,
                              "points":[{"bar":33,"value":-2},{"bar":40.75,"value":"-2 dB"},{"bar":41,"value":-6}]}])");
        check (! (bool) r["isError"], "set_automation writes a fade-out and a ride: " + text (r).replace ("\n", " / "));
        check (s.getUndoDepth() == depth + 1, "...in one undo step");
        const auto* fade = Edit::findLane (*s.master, AutoTarget::volume());
        check (fade != nullptr && std::abs (fade->valueAt (64.0 * 4.0)) < 0.01f && fade->valueAt (68.0 * 4.0) <= kSilenceDb
                   && fade->points[(size_t) fade->points.size() - 2].shape == AutoShape::curve,
               "the master fades from 0 dB at bar 65 to silence at bar 69, on a curve");
        const auto* ride = Edit::findLane (*lead, AutoTarget::volume());
        check (ride != nullptr && std::abs (ride->valueAt (0.0) - -3.0f) < 0.01f && std::abs (ride->valueAt (36.0 * 4.0) - -2.0f) < 0.01f
                   && std::abs (ride->valueAt (41.0 * 4.0) - -6.0f) < 0.01f,
               "the ride starts from the fader's level and lands where it was asked");

        const auto d = JSON::parse (text (tools.call ("describe_track", JSON::parse (R"({"track":"Lead"})"), status)));
        const auto lane0 = d["automation"][0];
        check (lane0["lane"].toString() == "volume" && lane0["state"].toString() == "playing" && lane0["points"].size() == 5
                   && lane0["points"][4]["value"].toString() == "-6.0 dB" && std::abs ((double) lane0["points"][4]["bar"] - 41.0) < 1.0e-6,
               "describe_track lists the lane and its points in bars and dB");
        const auto sess = JSON::parse (text (tools.call ("describe_session", var (new DynamicObject()), status)));
        check (sess["master"]["automation"].toString().startsWith ("volume ("), "describe_session says which tracks have automation: " + sess["master"]["automation"].toString());

        lead->volumeOverridden = true;
        const auto d2 = JSON::parse (text (tools.call ("describe_track", JSON::parse (R"({"track":"Lead"})"), status)));
        check (d2["automation"][0]["state"].toString().startsWith ("overridden"), "an overridden lane says so");
        r = change (R"([{"action":"set_automation","track":"Lead","lane":"pan","points":[{"bar":1,"value":"30% L"},{"bar":9,"value":"wide"}]}])");
        check ((bool) r["isError"], "a pan value Lathe can't read is refused: " + text (r));
        r = change (R"([{"action":"set_automation","track":"Lead","lane":"pan","points":[{"bar":1,"value":"30% L"},{"bar":9,"value":0.5}]},
                        {"action":"set_automation","track":"Lead","lane":"volume","from_bar":17,"to_bar":18,"points":[{"bar":17,"value":-10}]}])");
        check (! (bool) r["isError"] && text (r).contains ("plays the lane again") && ! lead->volumeOverridden.load(),
               "writing an overridden lane puts it back in charge, and says so");
        const auto* pan = Edit::findLane (*lead, AutoTarget::pan());
        check (pan != nullptr && std::abs (pan->valueAt (0.0) - -0.3f) < 1.0e-4f && std::abs (pan->valueAt (32.0) - 0.5f) < 1.0e-4f, "pan values in words and numbers");

        r = change (R"([{"action":"set_automation","track":"Lead","lane":"send","return":"Verb","points":[{"bar":1,"value":-20}]}])");
        check ((bool) r["isError"] && text (r).contains ("set_send"), "a send lane needs the send first: " + text (r));
        r = change (R"([{"action":"set_send","track":"Lead","return":"Verb","level_db":"off"},
                        {"action":"set_automation","track":"Lead","lane":"send to Verb","points":[{"bar":1,"value":"-inf"},{"bar":57,"value":-8}]}])");
        check (! (bool) r["isError"] && Edit::findLane (*lead, AutoTarget::send (verb->uid)) != nullptr, "...then it rides the send");

        r = change (R"([{"action":"clear_automation","track":"Lead","lane":"pan"}])");
        check (! (bool) r["isError"] && Edit::findLane (*lead, AutoTarget::pan())->points.empty(), "clear_automation takes a lane away");
        r = change (R"([{"action":"clear_automation","track":"Lead","lane":"mute"}])");
        check ((bool) r["isError"], "...and says when there's nothing to clear");

        // A failed change leaves every lane as it was.
        const auto before = s.toVar (false);
        r = change (R"([{"action":"set_automation","track":"Lead","lane":"volume","points":[{"bar":2,"value":-1}]},
                        {"action":"set_tempo","bpm":9999}])");
        check ((bool) r["isError"] && cloud::summariseChanges (before, s.toVar (false)) == "No changes", "if one change fails, no lane changes");
        eng.setEdit (nullptr);
    }

    // A session that plays a constant 1.0: the output is the gain.
    Edit e;
    e.workDir = dir.getChildFile ("automation");
    e.sampleRate = 48000.0;
    e.tempo = 120.0;
    auto dc = e.addTrack (TrackKind::audio, "DC");
    dc->input.channel = -1;
    dc->plugins.push_back (makeTestSlot (std::make_unique<DcPlugin>(), "DC"));

    const int total = (int) (4.0 * spb);
    // Look the lane up each time: adding another lane to the track moves the list.
    e.laneFor (*dc, AutoTarget::volume());
    auto vol = [&]() -> AutoLane& { return *Edit::findLane (*dc, AutoTarget::volume()); };
    vol().points.clear();
    automation::addPoint (vol(), { 1.0, 0.0f });
    automation::addPoint (vol(), { 3.0, kSilenceDb });
    auto wantVol = [&] (int64 n)
    {
        const double beat = (double) n / spb;
        const float pos = beat <= 1.0 ? 0.75f : beat >= 3.0 ? 0.0f : 0.75f * (float) (1.0 - (beat - 1.0) / 2.0);
        return dbToGain (faderPosToDb (pos));
    };

    std::cout << "Automation: playback" << std::endl;
    {
        const auto p256 = renderLive (host, pool, props, e, 256, total);
        int64 at = 0;
        const float err = worstError (p256.l, 0, total, wantVol, &at);
        check (err < 2.0e-6f, "a volume fade plays sample for sample (worst " + String (err, 8) + " at sample " + String (at) + ")");
        check (sameSamples (p256.l, p256.r), "...on both channels");
        const auto p64 = renderLive (host, pool, props, e, 64, total);
        const auto p997 = renderLive (host, pool, props, e, 997, total);
        check (sameSamples (p256.l, p64.l) && sameSamples (p256.l, p997.l), "the same at block sizes 64, 256 and 997, to the bit");

        // Offline: export, analyze_mix and compare_mix render this way.
        const auto mix = renderMix (host, pool, props, e, 256, 0.0, 4.0);
        check (sameSamples (p256.l, mix.l), "an export plays the fade exactly as playback does");
        const auto part = renderMix (host, pool, props, e, 256, 1.5, 1.0);
        check (sameSamples (p256.l, part.l, (size_t) (1.5 * spb), (size_t) spb), "a render that starts in the middle of the fade matches");

        // Multi-core: more tracks, rendered on four threads.
        auto dc2 = e.addTrack (TrackKind::audio, "DC 2");
        dc2->input.channel = -1;
        dc2->plugins.push_back (makeTestSlot (std::make_unique<DcPlugin>(), "DC"));
        auto& pan = e.laneFor (*dc2, AutoTarget::pan());
        pan.points.clear();
        automation::addPoint (pan, { 0.0, -1.0f });
        automation::addPoint (pan, { 4.0, 1.0f });
        dc2->volumeDb = -6.0f;
        const auto one = renderLive (host, pool, props, e, 256, total, 1);
        const auto four = renderLive (host, pool, props, e, 256, total, 4);
        check (sameSamples (one.l, four.l) && sameSamples (one.r, four.r), "four threads play automation identically to one, to the bit");

        // Pan: the second track sweeps left to right.
        float worst = 0.0f;
        for (int64 n = 0; n < total; n += 101)
        {
            float l, r;
            const float p = (float) (-1.0 + 2.0 * (double) n / (4.0 * spb));
            const float theta = (p + 1.0f) * MathConstants<float>::pi * 0.25f;
            l = dbToGain (-6.0f) * jmin (1.0f, MathConstants<float>::sqrt2 * std::cos (theta));
            r = dbToGain (-6.0f) * jmin (1.0f, MathConstants<float>::sqrt2 * std::sin (theta));
            worst = jmax (worst, std::abs (one.l[(size_t) n] - wantVol (n) - l), std::abs (one.r[(size_t) n] - wantVol (n) - r));
        }
        check (worst < 2.0e-5f, "a pan lane sweeps across, sample for sample (worst " + String (worst, 7) + ")");
        e.removeTrack (dc2->id);
    }

    std::cout << "Automation: mute, sends, returns, master" << std::endl;
    {
        vol().points.clear();   // flat: the fader
        auto& mute = e.laneFor (*dc, AutoTarget::mute());
        mute.points.clear();
        automation::addPoint (mute, { 0.0, 0.0f });
        automation::addPoint (mute, { 2.0, 1.0f });
        automation::addPoint (mute, { 3.0, 0.0f });
        const auto p = renderLive (host, pool, props, e, 256, total);
        const auto s = (size_t) (2.0 * spb);
        check (std::abs (p.l[s - 1] - 1.0f) < 1.0e-6f && p.l[s + (size_t) declick] == 0.0f && p.l[s + (size_t) declick / 2] > 0.3f && p.l[s + (size_t) declick / 2] < 0.7f,
               "a mute lane mutes at the drawn sample, over a 3 ms declick (" + String (p.l[s - 1]) + " " + String (p.l[s + (size_t) declick / 2]) + " " + String (p.l[s + (size_t) declick]) + " " + String (p.l[100]) + ")");
        check (std::abs (p.l[(size_t) (3.0 * spb) + (size_t) declick + 1] - 1.0f) < 1.0e-6f, "...and unmutes again");
        dc->mute = true;
        const auto still = renderLive (host, pool, props, e, 256, total);
        check (sameSamples (p.l, still.l), "while it plays, the lane decides, not the mute button");
        dc->mute = false;
        e.removeLane (*dc, AutoTarget::mute());

        // A send lane: the track's own fader off, a pre-fader send riding up into a return.
        auto verb = e.addTrack (TrackKind::bus, "Verb");
        auto send = dc->getSend (verb->id, true);
        send->preFader = true;
        send->levelDb = kSilenceDb;
        dc->volumeDb = kSilenceDb;
        auto& sl = e.laneFor (*dc, AutoTarget::send (verb->uid));
        sl.points.clear();
        automation::addPoint (sl, { 1.0, kSilenceDb });
        automation::addPoint (sl, { 3.0, 0.0f });
        const auto ps = renderLive (host, pool, props, e, 256, total);
        auto wantSend = [&] (int64 n)
        {
            const double beat = (double) n / spb;
            const float pos = beat <= 1.0 ? 0.0f : beat >= 3.0 ? 0.75f : 0.75f * (float) ((beat - 1.0) / 2.0);
            return dbToGain (faderPosToDb (pos));
        };
        int64 sw = 0;
        const float se = worstError (ps.l, 0, total, wantSend, &sw);
        check (se < 2.0e-6f, "a send lane rides the level into its return (worst " + String (se, 8) + " at " + String (sw) + ": " + String (ps.l[(size_t) sw]) + " want " + String (wantSend (sw)) + ")");

        // A return's fader lane, and the master's.
        dc->volumeDb = 0.0f;
        e.removeLane (*dc, AutoTarget::send (verb->uid));
        send->levelDb = 0.0f;
        auto& rl = e.laneFor (*verb, AutoTarget::volume());
        rl.points.clear();
        automation::addPoint (rl, { 0.0, kSilenceDb });
        auto& ml = e.laneFor (*e.master, AutoTarget::volume());
        ml.points.clear();
        automation::addPoint (ml, { 1.0, 0.0f });
        automation::addPoint (ml, { 3.0, kSilenceDb });
        const auto pm = renderLive (host, pool, props, e, 256, total);
        const float me = worstError (pm.l, 0, total, wantVol);
        check (me < 2.0e-6f, "a master fade-out, with the return's lane holding it silent (worst " + String (me, 8) + ")");

        // Plug-in delay compensation: a 300-sample plug-in on the master. The fade still starts
        // where it was drawn on the timeline (the output is 300 samples late, all of it).
        e.master->plugins.push_back (makeTestSlot (std::make_unique<LatencyPlugin> (300), "Latency"));
        const auto pl = renderLive (host, pool, props, e, 256, total);
        const float le = worstError (pl.l, 300, total, [&] (int64 n) { return wantVol (n - 300); });
        check (le < 2.0e-6f, "with plug-in latency on the master, the fade lands on the drawn beat (worst " + String (le, 8) + ")");
        const auto ml2 = renderMix (host, pool, props, e, 256, 0.0, 4.0);
        check (worstError (ml2.l, 0, total, wantVol) < 2.0e-6f, "...and an export lines it up with the timeline");
        e.master->plugins.clear();
        e.removeLane (*e.master, AutoTarget::volume());
        e.removeLane (*verb, AutoTarget::volume());
        dc->sends.clear();
        e.removeTrack (verb->id);
    }

    std::cout << "Automation: overrides, live edits, loops" << std::endl;
    {
        automation::addPoint (vol(), { 1.0, 0.0f });
        automation::addPoint (vol(), { 3.0, kSilenceDb });
        dc->volumeDb = -12.0f;
        dc->volumeOverridden = true;
        const auto po = renderLive (host, pool, props, e, 256, total);
        check (std::abs (po.l[(size_t) (2.0 * spb)] - dbToGain (-12.0f)) < 1.0e-6f, "an overridden lane: the fader plays");
        const int reenableAt = (int) (2.0 * spb) / 256 * 256;
        const auto pr = renderLive (host, pool, props, e, 256, total, 1,
                                    [&] (Engine&, int64 done) { if (done == reenableAt) dc->volumeOverridden = false; });
        check (std::abs (pr.l[(size_t) reenableAt - 1] - dbToGain (-12.0f)) < 1.0e-6f
                   && std::abs (pr.l[(size_t) reenableAt + (size_t) declick + 10] - wantVol (reenableAt + declick + 10)) < 2.0e-6f,
               "re-enabling goes back to the lane, without a jump");
        bool smooth = true;
        for (int n = reenableAt; n < reenableAt + declick; ++n)
            smooth = smooth && std::abs (pr.l[(size_t) n] - pr.l[(size_t) n - 1]) < 0.01f;
        check (smooth, "...fading across over 3 ms");

        // Editing a lane while it plays: the next block has it.
        const int editAt = (int) (1.5 * spb) / 256 * 256;
        const auto pe = renderLive (host, pool, props, e, 256, total, 1, [&] (Engine& eng, int64 done)
        {
            if (done == editAt)
            {
                vol().points.clear();
                automation::addPoint (vol(), { 0.0, -6.0f });
                eng.updateAutomation();
            }
        });
        check (std::abs (pe.l[(size_t) editAt + 300] - dbToGain (-6.0f)) < 1.0e-6f && std::abs (pe.l[(size_t) editAt - 1] - wantVol (editAt - 1)) < 2.0e-6f,
               "a lane edited while it plays is heard from the next block (" + String (pe.l[(size_t) editAt + 300]) + " vs " + String (dbToGain (-6.0f)) + ", " + String (pe.l[(size_t) editAt - 1]) + " vs " + String (wantVol (editAt - 1)) + ")");

        // Loops: after jumping back, the lane is read where the playhead is.
        vol().points.clear();
        automation::addPoint (vol(), { 0.0, 0.0f });
        automation::addPoint (vol(), { 2.0, kSilenceDb });
        e.loopEnabled = true;
        e.loopStart = 0.0;
        e.loopEnd = 2.0;
        const auto pl = renderLive (host, pool, props, e, 256, total);
        const float loopErr = worstError (pl.l, (int64) (2.0 * spb), (int64) (2.0 * spb) + 2000,
                                          [&] (int64 n) { return dbToGain (faderPosToDb (0.75f * (float) (1.0 - (double) (n - 2.0 * spb) / (2.0 * spb)))); });
        check (pl.l[(size_t) (2.0 * spb) - 1] < 1.0e-3f && loopErr < 2.0e-6f, "after a loop jump the lane starts again from the loop start (" + String (pl.l[(size_t) (2.0 * spb) - 1]) + ", " + String (loopErr) + ")");
        e.loopEnabled = false;
    }

    // --- 0.17.1: plug-in parameter lanes
    std::cout << "Automation: plug-in parameters (model, files, undo)" << std::endl;
    {
        Edit pe;
        auto synth = pe.addTrack (TrackKind::audio, "Synth");
        auto a = makeTestSlot (std::make_unique<ParamGainPlugin>(), "Gainer");
        auto b = makeTestSlot (std::make_unique<ParamGainPlugin>(), "Gainer");
        b->uid = a->uid;
        insertPluginAt (*synth, -1, a);
        insertPluginAt (*synth, -1, b);
        check (a->uid.startsWith ("p-") && a->uid.length() == 18 && a->uid != b->uid, "plug-ins have tags, unique on their track (" + a->uid + ")");

        auto* gp = a->instance->getParameters()[0];
        const auto target = Edit::parameterTarget (*a, *gp);
        check (target.kind == AutoKind::param && target.plugin == a->uid && target.param == "gain" && target.name == "Gain",
               "a parameter lane goes by the plug-in's tag and the parameter's id");
        gp->setValue (0.8f);
        auto& lane = pe.laneFor (*synth, target);
        check (lane.points.size() == 1 && std::abs (lane.points[0].value - 0.8f) < 1.0e-6f, "a new parameter lane starts at the knob's value");
        automation::addPoint (lane, { 8.0, 0.2f });
        check (pe.laneName (*synth, target) == String::fromUTF8 ("Gainer \xe2\x80\xba Gain") && pe.formatLaneValue (*synth, target, 0.5f).isNotEmpty(),
               "its name is the plug-in and the parameter: " + pe.laneName (*synth, target));

        AutoTarget sw = AutoTarget::parameter (a->uid, "mode", "Mode", 3);
        AutoLane steps;
        steps.target = sw;
        automation::addPoint (steps, { 0.0, 0.3f, AutoShape::linear });
        automation::addPoint (steps, { 4.0, 0.9f });
        check (steps.points[0].value == 0.5f && steps.points[1].value == 1.0f && steps.points[0].shape == AutoShape::step
                   && steps.valueAt (3.9) == 0.5f,
               "a menu's lane snaps to its choices and steps between them");

        // Reordering keeps the lane on its plug-in.
        moveInChain (*synth, 0, 1);
        check (Edit::pluginFor (*synth, target) == a && Edit::parameterFor (*synth, target) == gp, "moving the plug-in along the chain keeps its lane on it");

        // Files: round trip, and a song saved by 0.17.0 (no tags) finds its plug-in again.
        auto saved = pe.toVar (false);
        auto makeGain = [] (const PluginDescription&, const MemoryBlock&, bool) { return makeTestSlot (std::make_unique<ParamGainPlugin>(), "Gainer"); };
        Edit back;
        check (back.loadFrom (saved, File(), makeGain).wasOk(), "a song with a parameter lane opens again");
        auto bt = back.tracks[0];
        const auto* bl = Edit::findLane (*bt, target);
        check (bl != nullptr && bl->isKnown() && bl->points.size() == 2 && bl->target.name == "Gain" && Edit::parameterFor (*bt, target) != nullptr
                   && bt->plugins[1]->uid == a->uid,
               "...with the lane on the same plug-in, by its tag");
        auto old = saved;
        if (auto* plugins = old["tracks"][0]["plugins"].getArray())
            for (auto& pv : *plugins)
                pv.getDynamicObject()->removeProperty ("uid");
        check (old["tracks"][0]["automation"][0]["target"]["pluginName"].toString() == "Gainer", "a lane notes its plug-in's name too");
        Edit fromOld;
        check (fromOld.loadFrom (old, File(), makeGain).wasOk() && Edit::parameterFor (*fromOld.tracks[0], target) != nullptr,
               "a song saved by a Lathe that drops plug-in tags still finds the lane's plug-in");

        // Removing the plug-in takes its lanes; undo brings both back.
        pe.commitUndoStep();
        removePluginSlot (*synth, a);
        pe.removePluginLanes (*synth, *a);
        pe.changed();
        pe.commitUndoStep();
        check (Edit::findLane (*synth, target) == nullptr, "removing a plug-in removes its automation");
        pe.undo();
        check (Edit::findLane (*synth, target) != nullptr && Edit::pluginFor (*synth, target) == a, "...and undo brings the plug-in back with its lanes");

        // Overrides, for parameters.
        check (pe.isAutomated (*synth, target) && pe.overrideAutomation (*synth, target) && pe.isOverridden (*synth, target),
               "turning an automated knob overrides its lane");
        check (pe.describeOverridden().contains ("Gain"), "the warning names it: " + pe.describeOverridden());
        pe.reenableAutomation (synth.get());
        check (! pe.isOverridden (*synth, target), "re-enabling the track's lanes includes its plug-ins'");

        // Cloud: the summary names the plug-in and parameter; pushes need 0.17.1.
        Edit c1;
        auto ct = c1.addTrack (TrackKind::audio, "Pad");
        auto cs = makeTestSlot (std::make_unique<ParamGainPlugin>(), "Gainer");
        cs->description.name = "Gainer";
        insertPluginAt (*ct, -1, cs);
        const auto base = c1.toVar (false);
        const auto ctarget = Edit::parameterTarget (*cs, *cs->instance->getParameters()[0]);
        auto& cl = c1.laneFor (*ct, ctarget);
        automation::addPoint (cl, { 16.0, 0.1f });
        const auto withLane = c1.toVar (false);
        const auto words = cloud::summariseChanges (base, withLane);
        check (words.contains (String::fromUTF8 ("Gainer \xe2\x80\xba Gain automation added")), "the change summary names the plug-in and parameter: " + words);
        check (cloud::requiredAppVersion (withLane) == "0.17.1", "a song with parameter lanes needs Lathe 0.17.1 to push");

        // Merge: theirs moved a point; yours renamed nothing but has the lane under another
        // remembered name (a plug-in update): still the same lane.
        auto copyOf = [] (const var& v) { return JSON::parse (JSON::toString (v, true)); };
        auto yours = copyOf (withLane);
        yours["tracks"][0]["automation"][0]["target"].getDynamicObject()->setProperty ("name", "Gain (new name)");
        Edit c2;
        c2.loadFrom (withLane, File(), makeGain);
        automation::addPoint (*Edit::findLane (*c2.tracks[0], ctarget), { 24.0, 0.6f });
        const auto theirs = c2.toVar (false);
        const auto merged = cloud::mergeProjects (withLane, yours, theirs);
        int lanesAfter = 0;
        for (auto& l : *merged.project["tracks"][0]["automation"].getArray())
            lanesAfter += l["target"]["kind"].toString() == "param" ? 1 : 0;
        check (merged.conflicts.empty() && lanesAfter == 1 && merged.project["tracks"][0]["automation"][0]["points"].size() == 3,
               "merging goes by the lane's plug-in and parameter, not the name it remembers");
        auto mine = copyOf (withLane);
        mine["tracks"][0]["automation"][0].getDynamicObject()->setProperty ("points", Array<var> { var (Array<var> { 0.0, 0.5 }) });
        const auto clash = cloud::mergeProjects (withLane, mine, theirs);
        check (clash.conflicts.size() == 1 && clash.conflicts[0].what.contains (String::fromUTF8 ("Gainer \xe2\x80\xba Gain automation")),
               "changed on both sides, the conflict names it: " + (clash.conflicts.empty() ? String() : clash.conflicts[0].what));
    }

    std::cout << "Automation: plug-in parameters (playback)" << std::endl;
    {
        Edit pe;
        pe.workDir = dir.getChildFile ("automation-params");
        pe.sampleRate = 48000.0;
        pe.tempo = 120.0;
        auto t = pe.addTrack (TrackKind::audio, "DC");
        t->input.channel = -1;
        t->plugins.push_back (makeTestSlot (std::make_unique<DcPlugin>(), "DC"));
        auto gainSlot = makeTestSlot (std::make_unique<ParamGainPlugin>(), "Gainer");
        t->plugins.push_back (gainSlot);
        auto* gain = dynamic_cast<ParamGainPlugin*> (gainSlot->instance.get());
        const auto target = Edit::parameterTarget (*gainSlot, *gain->gain);
        gain->gain->setValue (1.0f);
        auto& lane = pe.laneFor (*t, target);
        lane.points.clear();
        automation::addPoint (lane, { 1.0, 1.0f });
        automation::addPoint (lane, { 3.0, 0.0f });
        const int total = (int) (4.0 * spb);
        const auto curve = AutoCurve::compile (*Edit::findLane (*t, target), spb, 0.0);
        auto cell = [] (int64 n) { return n - ((n % Engine::kParameterGrid) + Engine::kParameterGrid) % Engine::kParameterGrid; };
        auto want = [&] (int64 n) { return curve.valueAt ((double) cell (n)); };

        const auto p256 = renderLive (host, pool, props, pe, 256, total);
        int64 at = 0;
        const float err = worstError (p256.l, 0, total, want, &at);
        check (err < 1.0e-6f, "a parameter lane plays on the 64-sample grid, sample for sample (worst " + String (err, 8) + " at " + String (at) + ")");
        check (std::abs (p256.l[(size_t) (2.0 * spb)] - 0.5f) < 0.01f, "...half way down at bar 1 beat 3");
        const auto p997 = renderLive (host, pool, props, pe, 997, total);
        const auto p64 = renderLive (host, pool, props, pe, 64, total);
        check (sameSamples (p256.l, p997.l) && sameSamples (p256.l, p64.l), "the same at block sizes 64, 256 and 997, to the bit");
        const auto mix = renderMix (host, pool, props, pe, 256, 0.0, 4.0);
        check (sameSamples (p256.l, mix.l), "an export plays it exactly as playback does");
        const auto part = renderMix (host, pool, props, pe, 997, 1.5, 1.0);
        check (sameSamples (p256.l, part.l, (size_t) (1.5 * spb), (size_t) spb), "a render that starts in the middle matches");

        // Several tracks on four threads.
        for (int i = 0; i < 3; ++i)
        {
            auto o = pe.addTrack (TrackKind::audio, "DC " + String (i));
            o->plugins.push_back (makeTestSlot (std::make_unique<DcPlugin>(), "DC"));
            auto g2 = makeTestSlot (std::make_unique<ParamGainPlugin>(), "Gainer");
            o->plugins.push_back (g2);
            auto& l2 = pe.laneFor (*o, Edit::parameterTarget (*g2, *g2->instance->getParameters()[0]));
            l2.points.clear();
            automation::addPoint (l2, { 0.5 * i, 0.0f });
            automation::addPoint (l2, { 2.0 + i, 1.0f, AutoShape::curve, 0.4f });
            o->volumeDb = -12.0f;
        }
        const auto one = renderLive (host, pool, props, pe, 256, total, 1);
        const auto four = renderLive (host, pool, props, pe, 256, total, 4);
        check (sameSamples (one.l, four.l) && sameSamples (one.r, four.r), "four threads play parameter lanes identically to one, to the bit");
        while (pe.tracks.size() > 1)
            pe.removeTrack (pe.tracks.back()->id);

        // Latency before the plug-in: its lane is read where its input left the timeline.
        t->plugins.insert (t->plugins.begin() + 1, makeTestSlot (std::make_unique<LatencyPlugin> (100), "Latency"));
        const auto pd = renderLive (host, pool, props, pe, 256, total);
        const float latErr = worstError (pd.l, 100, total, [&] (int64 n) { return want (n - 100); });
        check (latErr < 1.0e-6f, "with latency before the plug-in, its lane still lands on the drawn beat (worst " + String (latErr, 8) + ")");
        t->plugins.erase (t->plugins.begin() + 1);

        // Turning the knob overrides the lane (ParamWatch hears the gesture), and re-enabling
        // puts the lane back.
        const int grabAt = (int) (1.5 * spb) / 256 * 256;
        const auto po = renderLive (host, pool, props, pe, 256, total, 1, [&] (Engine&, int64 done)
        {
            if (done == grabAt)
            {
                gain->gain->beginChangeGesture();
                gain->gain->setValueNotifyingHost (0.25f);
                gain->gain->endChangeGesture();
            }
        });
        check (pe.isOverridden (*t, target), "grabbing an automated knob overrides its lane");
        check (std::abs (po.l[(size_t) grabAt + 500] - 0.25f) < 1.0e-6f && std::abs (po.l[(size_t) total - 1] - 0.25f) < 1.0e-6f,
               "...and from then on the knob's own value plays");
        pe.reenableAutomation (t.get(), &target);
        const auto pb = renderLive (host, pool, props, pe, 256, total);
        check (worstError (pb.l, 0, total, want) < 1.0e-6f, "re-enabled, the lane plays again");

        // A value change from the plug-in that's just what the lane played (an echo) isn't a grab.
        const auto pecho = renderLive (host, pool, props, pe, 256, total, 1, [&] (Engine& eng, int64 done)
        {
            if (done == grabAt)
                gain->gain->sendValueChangedMessageToListeners (curve.valueAt ((double) eng.getPlayheadBeats() * spb));
        });
        check (! pe.isOverridden (*t, target) && worstError (pecho.l, 0, total, want) < 1.0e-6f, "a plug-in echoing the lane's value doesn't override it");

        // Lanes off, or a lane for a plug-in that's gone, play nothing.
        Edit::findLane (*t, target)->on = false;
        gain->gain->setValue (0.6f);
        const auto poff = renderLive (host, pool, props, pe, 256, 2048);
        check (std::abs (poff.l[2000] - 0.6f) < 1.0e-6f, "a lane that's off leaves the knob where it is");
        Edit::findLane (*t, target)->on = true;

        // A built-in device: its sound reads the raw value, which the lane sets too.
        auto sat = std::shared_ptr<PluginSlot> (new PluginSlot());
        for (auto& info : devices::all())
            if (info.id == "saturator")
            {
                sat->description = devices::describe (info);
                sat->instance = info.create();
            }
        auto* device = dynamic_cast<devices::Device*> (sat->instance.get());
        check (device != nullptr, "the Saturator loads");
        if (device != nullptr)
        {
            t->plugins.push_back (sat);
            auto* mixParam = device->state.getParameter ("mix");
            const auto mt = Edit::parameterTarget (*sat, *mixParam);
            auto& ml = pe.laneFor (*t, mt);
            ml.points.clear();
            automation::addPoint (ml, { 0.0, 0.0f });
            automation::addPoint (ml, { 2.0, 1.0f });
            const auto mc = AutoCurve::compile (*Edit::findLane (*t, mt), spb, 0.0);
            float worst = 0.0f;
            renderLive (host, pool, props, pe, 64, (int) spb, 1, [&] (Engine&, int64 done)
            {
                if (done > 0)   // after the block before: the value its last grid cell set
                    worst = jmax (worst, std::abs (device->get ("mix") - mc.valueAt ((double) (done - 64))));
            });
            check (worst < 1.0e-6f, "a device's knob follows its lane, in the value its sound reads (worst " + String (worst, 8) + ")");
            check (std::abs (mixParam->getValue() - device->get ("mix")) < 1.0e-6f, "...and in the parameter the panel shows");
            Edit::findLane (*t, mt)->points.clear();
            t->plugins.pop_back();
        }
    }

    std::cout << "Automation: plug-in parameters (the AI assistant)" << std::endl;
    {
        Edit s;
        s.tempo = 120.0;
        auto lead = s.addTrack (TrackKind::audio, "Lead");
        auto sat = std::shared_ptr<PluginSlot> (new PluginSlot());
        for (auto& info : devices::all())
            if (info.id == "saturator")
            {
                sat->description = devices::describe (info);
                sat->instance = info.create();
            }
        insertPluginAt (*lead, -1, sat);
        Engine eng (host, pool, props);
        eng.setEdit (&s);
        assistant::Tools tools (s, eng);
        String status;
        auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
        auto change = [&] (const String& json) { return tools.call ("edit_session", JSON::parse (R"({"changes":)" + json + "}"), status); };

        auto r = change (R"([{"action":"set_automation","track":"Lead","lane":"plugin","plugin":"Saturator","param":"Output","from_bar":5,"to_bar":9,"start":-12,"end":"0 dB"}])");
        check (! (bool) r["isError"] && text (r).contains ("-12.0 dB"), "set_automation ramps a plug-in's knob, in its own units: " + text (r));
        auto* outParam = dynamic_cast<devices::Device*> (sat->instance.get())->state.getParameter ("output");
        const auto target = Edit::parameterTarget (*sat, *outParam);
        const auto* lane = Edit::findLane (*lead, target);
        check (lane != nullptr && std::abs (lane->valueAt (16.0) - outParam->convertTo0to1 (-12.0f)) < 1.0e-4f
                   && std::abs (lane->valueAt (32.0) - outParam->convertTo0to1 (0.0f)) < 1.0e-4f,
               "...from -12 dB at bar 5 to 0 dB at bar 9");
        {
            Edit k;
            auto kt = k.addTrack (TrackKind::midi, "Keys");
            auto poly = std::make_shared<PluginSlot>();
            for (auto& info : devices::all())
                if (info.id == "poly") { poly->description = devices::describe (info); poly->instance = info.create(); }
            insertPluginAt (*kt, -1, poly);
            assistant::Tools kTools (k, eng);
            const auto kr = kTools.call ("edit_session", JSON::parse (R"({"changes":[{"action":"set_automation","track":"Keys","lane":"plugin:Poly Synth/Cutoff","points":[{"bar":1,"value":"8 kHz"},{"bar":2,"value":"300 Hz"}]}]})"), status);
            auto* cut = dynamic_cast<devices::Device*> (poly->instance.get())->state.getParameter ("cutoff");
            const auto* kl = Edit::findLane (*kt, Edit::parameterTarget (*poly, *cut));
            check (! (bool) kr["isError"] && kl != nullptr && std::abs (cut->convertFrom0to1 (kl->points[0].value) - 8000.0f) < 1.0f
                       && std::abs (cut->convertFrom0to1 (kl->points[1].value) - 300.0f) < 1.0f,
                   "values with units: \"8 kHz\" on a knob in Hz is 8000 Hz");
        }
        r = change (R"([{"action":"set_automation","track":"Lead","lane":"plugin:Saturator/Mix","points":[{"bar":1,"value":"25%"},{"bar":3,"value":"100%"}]}])");
        check (! (bool) r["isError"], "\"plugin:Saturator/Mix\" names a lane too: " + text (r));
        r = change (R"([{"action":"set_automation","track":"Lead","lane":"plugin","plugin":"Saturator","param":"Wobble","points":[{"bar":1,"value":1}]}])");
        check ((bool) r["isError"] && text (r).contains ("Wobble"), "a parameter that isn't there is refused: " + text (r));

        const auto d = JSON::parse (text (tools.call ("describe_track", JSON::parse (R"({"track":"Lead"})"), status)));
        bool listed = false;
        for (auto& l : *d["automation"].getArray())
            listed = listed || (l["lane"].toString() == "plugin:Saturator/Output" && l["points"][2]["value"].toString() == "-12.0 dB");
        check (listed, "describe_track lists the lane as plugin:Saturator/Output, with values in dB: " + JSON::toString (d["automation"], true));

        r = tools.call ("set_plugin_params", JSON::parse (R"({"track":"Lead","plugin":"Saturator","params":[{"param":"Output","value":-3}]})"), status);
        check (! (bool) r["isError"] && text (r).contains ("overridden") && s.isOverridden (*lead, target),
               "turning an automated knob with set_plugin_params overrides its lane, and says so");
        r = change (R"([{"action":"clear_automation","track":"Lead","lane":"plugin","plugin":"Saturator","param":"Output"}])");
        check (! (bool) r["isError"] && Edit::findLane (*lead, target)->points.empty() && ! s.isOverridden (*lead, target),
               "clear_automation takes a parameter lane away");
        r = change (R"([{"action":"remove_plugin","track":"Lead","plugin":"Saturator"}])");
        bool anyParamLane = false;
        for (auto& l : lead->automation)
            anyParamLane = anyParamLane || l.target.kind == AutoKind::param;
        check (! (bool) r["isError"] && ! anyParamLane, "remove_plugin takes its lanes with it");
        eng.setEdit (nullptr);
    }

    std::cout << "Automation: plug-in parameters (VST3, inside Lathe and run separately)" << std::endl;
    if (auto fixtures = File (SystemStats::getEnvironmentVariable ("LATHE_TEST_VST3_DIR", {})); fixtures.isDirectory()
        && RemotePluginInstance::hostExecutable().existsAsFile())
    {
        VST3PluginFormat vst3;
        OwnedArray<PluginDescription> found;
        vst3.findAllTypesForFile (found, fixtures.getChildFile ("FlakyFixture.vst3").getFullPathName());
        check (! found.isEmpty(), "FlakyFixture is there to test with");
        for (const bool separate : { false, true })
        {
            if (found.isEmpty())
                break;
            const String how = separate ? " (run separately)" : " (inside Lathe)";
            Edit pe;
            pe.sampleRate = 48000.0;
            pe.tempo = 120.0;
            auto t = pe.addTrack (TrackKind::audio, "DC");
            t->input.channel = -1;
            t->plugins.push_back (makeTestSlot (std::make_unique<DcPlugin>(), "DC"));
            String error;
            auto slot = std::make_shared<PluginSlot>();
            slot->description = *found[0];
            slot->separate = separate;
            if (separate)
                slot->instance = RemotePluginInstance::create (*found[0], 48000.0, 997, {}, error);
            else
                slot->instance = vst3.createInstanceFromDescription (*found[0], 48000.0, 997, error);
            check (slot->instance != nullptr, "it loads" + how + " " + error);
            if (slot->instance == nullptr)
                continue;
            t->plugins.push_back (slot);
            AudioProcessorParameter* g = nullptr;
            for (auto* p : slot->instance->getParameters())
                if (p->getName (64).trim() == "Gain")
                    g = p;
            check (g != nullptr, "its Gain parameter is there" + how + " (id " + (g != nullptr ? Edit::parameterId (*g) : String()) + ")");
            if (g == nullptr)
                continue;
            static String insideId;
            if (! separate)
                insideId = Edit::parameterId (*g);
            else
                check (Edit::parameterId (*g) == insideId, "a parameter has the same id run separately as inside Lathe, so lanes follow a switch");

            const auto target = Edit::parameterTarget (*slot, *g);
            auto& lane = pe.laneFor (*t, target);
            lane.points.clear();
            automation::addPoint (lane, { 0.25, 1.0f });
            automation::addPoint (lane, { 1.0, 0.2f, AutoShape::curve, -0.5f });
            automation::addPoint (lane, { 1.5, 0.7f, AutoShape::step });
            automation::addPoint (lane, { 1.75, 0.3f });
            const int total = (int) (2.0 * spb);
            const auto curve = AutoCurve::compile (*Edit::findLane (*t, target), spb, 0.0);
            // The fixture's Gain is a JUCE AudioParameterFloat made from a min and max, which snaps
            // to steps of 0.01.
            auto want = [&] (int64 n)
            {
                const int64 c = n - ((n % Engine::kParameterGrid) + Engine::kParameterGrid) % Engine::kParameterGrid;
                return std::round (curve.valueAt ((double) c) * 100.0f) / 100.0f;
            };
            const auto p256 = renderLive (host, pool, props, pe, 256, total);
            int64 at = 0;
            const float err = worstError (p256.l, 0, total, want, &at);
            check (err < 1.0e-5f, "a VST3's parameter follows its lane on the 64-sample grid" + how + " (worst " + String (err, 8) + " at " + String (at) + ")");

            const auto p997 = renderLive (host, pool, props, pe, 997, total);
            check (sameSamples (p256.l, p997.l), "...the same at block sizes 256 and 997" + how);
            const auto mix = renderMix (host, pool, props, pe, 256, 0.0, 2.0);
            check (sameSamples (p256.l, mix.l), "...and in an export" + how);
            check (std::abs (g->getValue() - curve.valueAt ((double) total - 1)) < 0.02f, "the parameter shows what the lane played" + how);
            t->plugins.clear();   // the remote plug-in's process goes now
        }
    }
    else
        std::cout << "  (skipped: no LATHE_TEST_VST3_DIR or LatheHost)" << std::endl;

    // --- 0.26.0: LFO regions
    automationLfoTests (host, pool, props, dir);
}

} // namespace

//==============================================================================
// Drum Sampler.

File writeSampleWav (const File& f, const std::vector<float>& left, const std::vector<float>* right = nullptr,
                     double rate = 48000.0, int bits = 24)
{
    f.getParentDirectory().createDirectory();
    AudioBuffer<float> b (right != nullptr ? 2 : 1, (int) left.size());
    for (int i = 0; i < (int) left.size(); ++i)
    {
        b.setSample (0, i, left[(size_t) i]);
        if (right != nullptr)
            b.setSample (1, i, (*right)[(size_t) i]);
    }
    f.deleteFile();
    std::unique_ptr<OutputStream> stream (f.createOutputStream());
    WavAudioFormat wav;
    auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (b.getNumChannels()).withBitsPerSample (bits));
    w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return f;
}

/** A Drum Sampler on its own: MIDI at absolute sample positions, in blocks of `block`. */
Played renderSampler (devices::DrumSampler& d, const std::vector<std::pair<int, MidiMessage>>& events, int total, int block = 256)
{
    d.prepareToPlay (48000.0, block);
    Played out;
    AudioBuffer<float> buf (2, block);
    for (int at = 0; at < total; at += block)
    {
        MidiBuffer midi;
        for (auto& [pos, m] : events)
            if (pos >= at && pos < at + block)
                midi.addEvent (m, pos - at);
        d.processBlock (buf, midi);
        out.l.insert (out.l.end(), buf.getReadPointer (0), buf.getReadPointer (0) + block);
        out.r.insert (out.r.end(), buf.getReadPointer (1), buf.getReadPointer (1) + block);
    }
    out.l.resize ((size_t) total);
    out.r.resize ((size_t) total);
    return out;
}

void midiInputChannelTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    std::cout << "MIDI input channel" << std::endl;
    const auto noPlugins = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };

    // Which messages reach a track listening to one channel.
    {
        auto passes = [] (const MidiMessage& m, int ch) { return midiInputChannelPasses (m.getRawData()[0], ch); };
        const MidiMessage on3 = MidiMessage::noteOn (3, 60, 0.8f), off3 = MidiMessage::noteOff (3, 60),
                          on4 = MidiMessage::noteOn (4, 60, 0.8f), cc3 = MidiMessage::controllerEvent (3, 1, 64),
                          cc4 = MidiMessage::controllerEvent (4, 1, 64), bend3 = MidiMessage::pitchWheel (3, 9000),
                          bend4 = MidiMessage::pitchWheel (4, 9000), touch4 = MidiMessage::channelPressureChange (4, 50),
                          poly4 = MidiMessage::aftertouchChange (4, 60, 50), prog4 = MidiMessage::programChange (4, 2);
        bool all = true;
        for (auto& m : { on3, off3, on4, cc3, cc4, bend3, bend4, touch4, poly4, prog4 })
            all = all && passes (m, 0);
        check (all, "All channels (0) lets every channel through, as before");
        check (passes (on3, 3) && passes (off3, 3) && passes (cc3, 3) && passes (bend3, 3),
               "on channel 3, channel 3's notes, CC and pitch bend reach the track");
        check (! passes (on4, 3) && ! passes (cc4, 3) && ! passes (bend4, 3) && ! passes (touch4, 3) && ! passes (poly4, 3) && ! passes (prog4, 3),
               "...and channel 4's notes, CC, pitch bend, aftertouch and program changes don't");
        check (passes (MidiMessage::midiClock(), 3) && passes (MidiMessage::midiStart(), 3) && passes (MidiMessage::songPositionPointer (8), 3),
               "clock, start and song position pass whatever the channel");
        check (passes (MidiMessage::noteOn (16, 60, 0.5f), 16) && ! passes (MidiMessage::noteOn (1, 60, 0.5f), 16)
                   && passes (MidiMessage::noteOn (1, 60, 0.5f), 1),
               "channels 1 and 16 are the ends of the range");
    }

    // Saved with the song; songs from before open as All.
    {
        Edit e;
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto bass = e.addTrack (TrackKind::midi, "Bass");
        check (keys->midiInputChannel == 0, "a new MIDI track hears all channels");
        const auto plain = e.toVar (false);
        check (! plain["tracks"][0].hasProperty ("midiInputChannel"), "All isn't written, so older songs save as they were");
        bass->midiInputChannel = 10;
        const auto saved = e.toVar (false);
        check ((int) saved["tracks"][1]["midiInputChannel"] == 10, "a chosen channel is saved");

        Edit back;
        check (back.loadFrom (JSON::parse (JSON::toString (saved)), File(), noPlugins).wasOk()
                   && back.tracks.size() == 2 && back.tracks[0]->midiInputChannel == 0 && back.tracks[1]->midiInputChannel == 10,
               "it opens again with Bass on channel 10 and Keys on all");
        check (! back.tracks[1]->extras.contains ("midiInputChannel"), "...read, not kept as a newer Lathe's extra");

        auto old = plain;
        old["tracks"][1].getDynamicObject()->removeProperty ("midiInputChannel");
        Edit fromOld;
        check (fromOld.loadFrom (old, File(), noPlugins).wasOk() && fromOld.tracks[1]->midiInputChannel == 0, "an old song opens as All channels");
        auto wild = saved;
        wild["tracks"][1].getDynamicObject()->setProperty ("midiInputChannel", 99);
        Edit fromWild;
        check (fromWild.loadFrom (wild, File(), noPlugins).wasOk() && fromWild.tracks[1]->midiInputChannel == 16, "an out-of-range channel is kept in range");

        // Cloud: a change summary says so; a template (how a track's set-up is copied) keeps it.
        check (cloud::summariseChanges (plain, saved).contains ("MIDI routing changed"),
               "Lathe Cloud's change summary names it: " + cloud::summariseChanges (plain, saved).replace ("\n", " / "));
        check (cloud::summariseChanges (saved, saved) == "No changes", "...and an unchanged one isn't a change");
        check ((int) e.toVar (true)["tracks"][1]["midiInputChannel"] == 10, "a template keeps the channel");
    }

    // Undo.
    {
        Edit u;
        auto t = u.addTrack (TrackKind::midi, "Lead");
        u.commitUndoStep();
        const int depth = u.getUndoDepth();
        t->midiInputChannel = 2;
        u.commitUndoStep();
        check (u.getUndoDepth() == depth + 1 && u.getDoneSteps().back().label.contains ("Input of"),
               "choosing a channel is one undo step (\"" + u.getDoneSteps().back().label + "\")");
        u.undo();
        check (t->midiInputChannel == 0, "undo puts All back");
        u.redo();
        check (t->midiInputChannel == 2, "redo puts channel 2 back");
    }

    // The AI assistant reads and sets it.
    {
        Edit s;
        auto lead = s.addTrack (TrackKind::midi, "Lead");
        s.addTrack (TrackKind::audio, "Vox");
        Engine eng (host, pool, props);
        eng.setEdit (&s);
        assistant::Tools tools (s, eng);
        String status;
        auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
        auto change = [&] (const String& json) { return tools.call ("edit_session", JSON::parse (R"({"changes":)" + json + "}"), status); };
        auto describe = [&] { return JSON::parse (text (tools.call ("describe_track", JSON::parse (R"({"track":"Lead"})"), status))); };
        s.commitUndoStep();
        const int depth = s.getUndoDepth();

        auto d = describe();
        check (d["midi_input_channel"].toString() == "all" && d["input"].toString().contains ("all channels"),
               "describe_track says a MIDI track hears all channels: " + d["input"].toString());
        auto r = change (R"([{"action":"set_input","track":"Lead","midi_input_channel":5}])");
        check (! (bool) r["isError"] && lead->midiInputChannel == 5 && s.getUndoDepth() == depth + 1,
               "set_input with midi_input_channel 5 sets it, in one undo step: " + text (r));
        d = describe();
        check ((int) d["midi_input_channel"] == 5 && d["input"].toString().contains ("channel 5 only"), "describe_track reads it back: " + d["input"].toString());
        r = change (R"([{"action":"set_input","track":"Lead","midi_input":"all","midi_input_channel":"12"}])");
        check (! (bool) r["isError"] && lead->midiInputChannel == 12 && lead->midiInput == "All", "with midi_input, both change: " + text (r));
        r = change (R"([{"action":"set_input","track":"Lead","midi_input_channel":"all"}])");
        check (! (bool) r["isError"] && lead->midiInputChannel == 0, "\"all\" goes back to every channel");
        for (auto bad : { R"([{"action":"set_input","track":"Lead","midi_input_channel":17}])", R"([{"action":"set_input","track":"Lead","midi_input_channel":0}])",
                          R"([{"action":"set_input","track":"Lead","midi_input_channel":"seven"}])", R"([{"action":"set_input","track":"Vox","midi_input_channel":1}])" })
        {
            r = change (bad);
            check ((bool) r["isError"], "refused: " + text (r));
        }
        check (lead->midiInputChannel == 0, "a refused change leaves the channel alone");
        s.undo();
        check (lead->midiInputChannel == 12, "undo takes the assistant's change back");
        eng.setEdit (nullptr);
    }
}

//==============================================================================
// The Drum Sequencer: a clip's notes as steps (Model/DrumGrid), the editor a track opens in, and
// the assistant's drum_pattern tool.

/** Closing Lathe closes its MIDI inputs before the device manager goes. Needs a virtual MIDI
    port, so macOS only: Windows has none without a driver, and CI's Linux has no sequencer. */
void midiInputCloseTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    std::cout << "Closing MIDI inputs" << std::endl;
   #if JUCE_MAC
    const String name ("LatheTests Port " + String::toHexString (Random::getSystemRandom().nextInt()));
    auto port = MidiOutput::createNewDevice (name);
    const auto find = [&] () -> String
    {
        for (auto& d : MidiInput::getAvailableDevices())
            if (d.name.contains (name))
                return d.identifier;
        return {};
    };
    if (port == nullptr || find().isEmpty())
    {
        std::cout << "  (skipped: no virtual MIDI ports here)" << std::endl;
        return;
    }
    const auto id = find();

    {
        Engine e (host, pool, props);
        e.refreshMidiDevices();
        check (e.deviceManager.isMidiInputDeviceEnabled (id), "a plugged-in MIDI input is opened");
        e.closeMidiInputs();
        bool anyOpen = false;
        for (auto& d : MidiInput::getAvailableDevices())
            anyOpen = anyOpen || e.deviceManager.isMidiInputDeviceEnabled (d.identifier);
        check (! anyOpen, "closing the inputs closes every one");
        e.refreshMidiDevices();
        check (e.deviceManager.isMidiInputDeviceEnabled (id), "and they can be opened again");
    }

    // Messages keep coming while Lathe closes. (Pressure 0, not notes: other apps hear this port.)
    std::atomic<bool> done { false };
    std::thread player ([&] { while (! done) port->sendMessageNow (MidiMessage::channelPressureChange (16, 0)); });
    for (int i = 0; i < 20; ++i)
    {
        Engine e (host, pool, props);
        e.refreshMidiDevices();
        Thread::sleep (2);
    }
    done = true;
    player.join();
    check (true, "Lathe closes while MIDI is coming in");
   #else
    ignoreUnused (host, pool, props);
    std::cout << "  (skipped: no virtual MIDI ports here)" << std::endl;
   #endif
}

void drumSequencerTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    using devices::DrumSampler;
    namespace dg = drumgrid;
    std::cout << "Drum Sequencer" << std::endl;
    const auto noPlugins = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };

    // Steps: toggling, painting and velocity edit the clip's own notes.
    {
        std::vector<Note> n;
        check (dg::numSteps (4.0, 0.25) == 16 && dg::numSteps (3.5, 0.25) == 14 && dg::numSteps (1.1, 0.25) == 5 && dg::numSteps (4.0, 1.0 / 6.0) == 24,
               "a bar of 4/4 is 16 sixteenths (7/8: 14), a clip that doesn't divide gets a last partial step, 1/16T: 24");
        check (dg::toggle (n, 36, 4, 0.25, 100.0f / 127.0f) && n.size() == 1 && n[0].pitch == 36 && std::abs (n[0].start - 1.0) < 1.0e-9
                   && std::abs (n[0].length - 0.25) < 1.0e-9 && roundToInt (n[0].velocity * 127.0f) == 100,
               "clicking an empty step adds a hit a step long, at velocity 100");
        dg::toggle (n, 38, 0, 0.25, 0.8f);
        check (n.size() == 2 && n[0].pitch == 38 && n[1].pitch == 36, "notes stay in order of start");
        check (! dg::toggle (n, 36, 4, 0.25, 0.8f) && n.size() == 1 && n[0].pitch == 38, "clicking it again takes it out");
        check (dg::setHit (n, 42, 2, 0.25, true, 0.5f) && ! dg::setHit (n, 42, 2, 0.25, true, 0.5f) && n.size() == 2,
               "painting over a step that has a hit leaves it as it is");
        check (dg::setVelocity (n, 42, 2, 0.25, 0.25f) && std::abs (n[1].velocity - 0.25f) < 1.0e-6 && ! dg::setVelocity (n, 42, 3, 0.25, 0.9f),
               "a step's velocity changes; an empty step has none to change");

        // Notes off the grid, or long ones, are kept and belong to the step they start in.
        std::vector<Note> played { { 36, 0.27, 0.2, 0.7f }, { 38, 1.0, 1.5, 0.6f }, { 42, 0.5, 0.25, 0.5f } };
        check (dg::hitsIn (played, 36, 1, 0.25) == std::vector<int> { 0 } && ! dg::onGrid (played[0], 0.25) && ! dg::onGrid (played[1], 0.25)
                   && dg::onGrid (played[2], 0.25),
               "a hit played a little late is in the step it starts in, and shown as off the grid; a long note too");
        auto copy = played;
        dg::setHit (copy, 36, 1, 0.25, true, 1.0f);
        check (copy.size() == 3 && std::abs (copy[0].start - 0.27) < 1.0e-9, "painting over it leaves the played note as it was");
        check (! dg::toggle (copy, 36, 1, 0.25, 1.0f) && copy.size() == 2, "clicking its step takes it out like any hit");
        dg::toggle (copy, 36, 2, 0.25, 1.0f);
        bool longKept = false, hatKept = false;
        for (auto& note : copy)
        {
            longKept = longKept || (note.pitch == 38 && std::abs (note.start - 1.0) < 1.0e-9 && std::abs (note.length - 1.5) < 1.0e-9);
            hatKept = hatKept || (note.pitch == 42 && std::abs (note.start - 0.5) < 1.0e-9);
        }
        check (copy.size() == 3 && longKept && hatKept, "other notes keep their exact starts and lengths");

        // As text, in the notation's characters.
        std::vector<Note> beat;
        check (dg::writeLane (beat, 36, "x... x... | X..o 9...", 0.25, 8.0).wasOk() && beat.size() == 10,
               "a lane's text loops to fill the clip (2 bars from 1)");
        check (dg::laneText (beat, 36, 32, 0.25) == "x...x...X..o9...x...x...X..o9...",
               "...and reads back the same: " + dg::laneText (beat, 36, 32, 0.25));
        check (dg::velocityOf ('x') == 100 && dg::velocityOf ('X') == 120 && dg::velocityOf ('o') == 45 && dg::velocityOf ('9') == 127
                   && dg::velocityOf ('1') == 14 && dg::velocityOf ('.') == 0 && dg::velocityOf ('-') == 0 && dg::velocityOf ('k') == -1,
               "x 100, X 120, o 45, 1-9 up to 127, . and - rests");
        auto before = beat;
        check (dg::writeLane (beat, 36, "x.?.", 0.25, 8.0).failed() && beat.size() == before.size(), "an unknown character changes nothing");
        beat.push_back ({ 38, 0.3, 0.1, 0.5f });
        check (dg::writeLane (beat, 36, "....", 0.25, 8.0).wasOk() && beat.size() == 1 && beat[0].pitch == 38, "dots clear a lane and leave the others");
        check (dg::stepFromName ("1/16") == 0.25 && dg::stepFromName ("1/8T") == 1.0 / 3.0 && dg::stepFromName ("1/5") == 0.0
                   && dg::stepName (1.0 / 6.0) == "1/16T",
               "resolutions by name");

        // Chance: how likely a hit is to play each time round.
        std::vector<Note> maybe;
        dg::writeLane (maybe, 42, "xxxx", 0.25, 4.0);
        check (dg::setChance (maybe, 42, 1, 0.25, 0.5f) && std::abs (maybe[1].chance - 0.5f) < 1.0e-6 && maybe[0].chance == 1.0f,
               "a step's chance changes, the others stay always");
        check (dg::chanceText (maybe, 42, 4, 0.25) == "x5xx" && dg::chanceText (maybe, 36, 4, 0.25) == "....", "chances as text: x5xx");
        check (dg::writeChance (maybe, 42, "x2", 0.25, 1.0).wasOk() && dg::chanceText (maybe, 42, 4, 0.25) == "x2x2", "...and written from text, looping");
        check (dg::writeChance (maybe, 42, "x?", 0.25, 1.0).failed() && dg::chanceText (maybe, 42, 4, 0.25) == "x2x2", "a wrong character changes nothing");
        check (dg::setLaneChance (maybe, 42, 1.0, 0.75f) == 4 && dg::chanceText (maybe, 42, 4, 0.25) == "8888", "a whole lane at once (75% reads as 8)");
        auto split = maybe;
        noteedit::splitAtGrid (split, { 0 }, 0.125);
        check (split.size() == maybe.size() + 1 && split.back().chance == 0.75f, "splitting a note keeps its chance");

        // The dice: a new part that suits the drum, the same for the same seed.
        auto rollOnce = [] (const String& drum, dg::Density density, int64 seed)
        {
            std::vector<Note> n { { 38, 1.0, 0.25, 0.8f }, { 42, 0.0, 0.25, 0.8f } };
            Random dice (seed);
            dg::randomize (n, 42, drum, 0.25, 16.0, 4.0, density, dice);
            return n;
        };
        auto a = rollOnce ("hat", dg::Density::medium, 7), b = rollOnce ("hat", dg::Density::medium, 7);
        bool same = a.size() == b.size();
        for (size_t i = 0; same && i < a.size(); ++i)
            same = a[i].start == b[i].start && a[i].velocity == b[i].velocity;
        check (same && a.size() > 2, "the same seed rolls the same part");
        check (std::count_if (a.begin(), a.end(), [] (const Note& n) { return n.pitch == 38; }) == 1, "rolling a lane leaves the other lanes alone");
        auto count = [] (const std::vector<Note>& n) { return (int) std::count_if (n.begin(), n.end(), [] (const Note& x) { return x.pitch == 42; }); };
        int sparse = 0, busy = 0, crash = 0;
        for (int64 seed = 1; seed <= 20; ++seed)
        {
            sparse += count (rollOnce ("hat", dg::Density::sparse, seed));
            busy += count (rollOnce ("hat", dg::Density::busy, seed));
            crash += count (rollOnce ("crash", dg::Density::medium, seed));
        }
        check (sparse < busy && crash < sparse, "busy rolls more hits than sparse, and a crash fewer than hats: "
                   + String (sparse) + " / " + String (busy) + " / " + String (crash) + " over 20 rolls");
        int onBackbeat = 0, snares = 0;
        for (int64 seed = 1; seed <= 20; ++seed)
            for (auto& n : rollOnce ("snare", dg::Density::medium, seed))
                if (n.pitch == 42)
                {
                    ++snares;
                    onBackbeat += std::abs (std::fmod (n.start, 2.0) - 1.0) < 1.0e-6 ? 1 : 0;
                }
        // A lane with its own length: its first steps repeat through the clip (polyrhythms).
        {
            Clip pc;
            pc.kind = ClipKind::midi;
            pc.length = 4.0;   // 16 sixteenths
            dg::writeLane (pc.notes, 36, "x...", 0.25, 4.0);
            dg::writeLane (pc.notes, 42, "xx.", 0.25, 0.75);
            pc.notes.push_back ({ 42, 2.0, 0.25, 0.5f });   // something past its first pass, to be replaced
            dg::setLoop (pc, 42, 0.75);
            check (dg::laneText (pc.notes, 42, 16, 0.25) == "xx.xx.xx.xx.xx.x" && dg::laneText (pc.notes, 36, 16, 0.25) == "x...x...x...x...",
                   "a 3-step hat repeats through a 16-step bar against the kick: " + dg::laneText (pc.notes, 42, 16, 0.25));
            check (dg::sourceStep (pc, 42, 7, 0.25) == 1 && dg::sourceStep (pc, 42, 15, 0.25) == 0 && dg::sourceStep (pc, 36, 7, 0.25) == 7,
                   "a click on a repeat edits the step it repeats; other lanes as they are");
            dg::setChance (pc.notes, 42, dg::sourceStep (pc, 42, 4, 0.25), 0.25, 0.5f);
            dg::setVelocity (pc.notes, 42, 0, 0.25, 0.3f);
            dg::keepLoop (pc, 42);
            check (dg::chanceText (pc.notes, 42, 16, 0.25) == "x5.x5.x5.x5.x5.x" && dg::laneText (pc.notes, 42, 16, 0.25).startsWith ("3x.3x."),
                   "edits to the first pass follow into every repeat: " + dg::chanceText (pc.notes, 42, 16, 0.25));
            dg::setLoop (pc, 42, 0.0);
            check (pc.laneLoops.empty() && dg::laneText (pc.notes, 42, 16, 0.25) == "3x.3x.3x.3x.3x.3", "back to the whole clip, the notes stay");
        }
        check (snares > 0 && onBackbeat * 2 > snares, "a rolled snare is mostly on the backbeat: " + String (onBackbeat) + " of " + String (snares));
    }

    // Lanes: a Drum Sampler's 16 pads named after their samples, else Lathe's drum notes, plus
    // any other pitch the clip uses.
    {
        std::array<String, 16> names;
        names[0] = "My Kick";
        names[4] = "Tight Hat";
        std::vector<Note> notes { { 36, 0.0, 0.25, 0.8f }, { 43, 1.0, 0.25, 0.8f }, { 70, 2.0, 0.25, 0.8f } };
        auto pads = dg::lanes (notes, &names);
        check (pads.size() == 18 && pads[0].pitch == 36 && pads[0].pad == 0 && pads[0].sample == "My Kick" && ! pads[0].empty
                   && pads[1].pitch == 38 && pads[1].empty && pads[14].name == "Kick 2" && pads[14].pitch == 35,
               "a Drum Sampler's rows are its 16 pads in order, empty ones marked; Kick 2 and Snare 2 too");
        check (pads[16].extra && pads[16].pitch == 43 && pads[17].pitch == 70, "notes no pad is on still get rows");
        auto plain = dg::lanes (notes, nullptr);
        check (plain.size() == 16 && plain[0].name == "Kick" && plain[0].pad < 0 && plain[4].drum == "hat",
               "without one: Lathe's 14 drum notes, then the clip's others");
        check (dg::findLane (pads, "kick") == 0 && dg::findLane (pads, "tight hat") == 4 && dg::findLane (pads, "hh") == 4
                   && dg::findLane (pads, 5) == 4 && dg::findLane (pads, "C1") == 0 && dg::findLane (pads, 36) == 0
                   && dg::findLane (pads, "Kick 2") == 14 && dg::findLane (pads, 70) == 17 && dg::findLane (pads, "zither") == -1,
               "a lane by drum name, sample, alias, pad number, note name or number");
        check (dg::findLane (plain, 5) == -1 && dg::findLane (plain, 42) == 4, "without a Drum Sampler, numbers are notes");
    }

    // Which editor a track opens in: saved with the song, a view (not an undo step).
    {
        Edit e;
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto drums = e.addTrack (TrackKind::midi, "Drums");
        auto drumSlot = std::make_shared<PluginSlot>();
        drumSlot->description.fileOrIdentifier = "lathe:drumsampler";
        drumSlot->description.isInstrument = true;
        drums->plugins.push_back (drumSlot);
        check (keys->effectiveNoteView() == NoteView::pianoRoll && drums->effectiveNoteView() == NoteView::drums,
               "a track opens in the piano roll, a Drum Sampler's in the Drum Sequencer");
        const auto plain = e.toVar (false);
        check (! plain["tracks"][0].hasProperty ("noteEditor") && ! plain["tracks"][1].hasProperty ("noteEditor"),
               "nothing is written until it's chosen, so older songs save as they were");
        e.commitUndoStep();
        const int depth = e.getUndoDepth();
        keys->noteView = NoteView::drums;
        drums->noteView = NoteView::pianoRoll;
        e.markDirty();
        e.commitUndoStep();
        check (e.getUndoDepth() == depth, "choosing an editor isn't an undo step");
        const auto saved = e.toVar (false);
        check (saved["tracks"][0]["noteEditor"].toString() == "drums" && saved["tracks"][1]["noteEditor"].toString() == "pianoRoll", "the choice is saved");
        Edit back;
        check (back.loadFrom (JSON::parse (JSON::toString (saved)), File(), noPlugins).wasOk()
                   && back.tracks[0]->noteView == NoteView::drums && back.tracks[1]->noteView == NoteView::pianoRoll
                   && ! back.tracks[0]->extras.contains ("noteEditor"),
               "and read back");
        Edit old;
        check (old.loadFrom (plain, File(), noPlugins).wasOk() && old.tracks[0]->noteView == NoteView::automatic
                   && old.tracks[0]->effectiveNoteView() == NoteView::pianoRoll,
               "an old song opens in the piano roll");
        check (cloud::summariseChanges (plain, saved) == "No changes", "it isn't a change to the song in Lathe Cloud's summary");
        auto merged = cloud::mergeProjects (plain, saved, plain);
        check (merged.conflicts.empty() && merged.project["tracks"][0]["noteEditor"].toString() == "drums",
               "merging keeps your choice of editor");

        // Muted lanes leave their notes out of what plays, and aren't saved.
        drums->mutedPitches.insert (42);
        drums->soloPitches.insert (36);
        check (drums->pitchPlays (36) && ! drums->pitchPlays (38) && ! drums->pitchPlays (42), "a soloed lane plays alone; a muted lane doesn't");
        drums->soloPitches.insert (42);
        check (! drums->pitchPlays (42), "muting wins over soloing");
        check (! JSON::toString (e.toVar (false)).containsIgnoreCase ("mute") || ! JSON::toString (e.toVar (false)).contains ("Pitches"),
               "lane mutes aren't saved");

        // A note's chance is saved as a fifth number, only when it's less than always.
        Clip cl;
        cl.id = e.newId();
        cl.kind = ClipKind::midi;
        cl.length = 4.0;
        cl.notes = { { 36, 0.0, 0.25, 0.8f }, { 42, 0.5, 0.25, 0.6f, 0.5f } };
        drums->clips.push_back (cl);
        const auto withChance = e.toVar (false);
        const auto savedNotes = withChance["tracks"][1]["clips"][0]["notes"];
        check (savedNotes[0].size() == 4 && savedNotes[1].size() == 5 && std::abs ((double) savedNotes[1][4] - 0.5) < 1.0e-6,
               "only the note that plays by chance gets a fifth number");
        Edit chancy;
        check (chancy.loadFrom (JSON::parse (JSON::toString (withChance)), File(), noPlugins).wasOk()
                   && chancy.tracks[1]->clips[0].notes[1].chance == 0.5f && chancy.tracks[1]->clips[0].notes[0].chance == 1.0f,
               "and it's read back");
        drums->clips.back().laneLoops[42] = 0.75;
        const auto withLoop = e.toVar (false);
        Edit looped;
        check (looped.loadFrom (JSON::parse (JSON::toString (withLoop)), File(), noPlugins).wasOk()
                   && looped.tracks[1]->clips[0].laneLoops.size() == 1 && looped.tracks[1]->clips[0].laneLoops[42] == 0.75
                   && ! withChance["tracks"][1]["clips"][0].hasProperty ("laneLoops"),
               "a lane's own length is saved with its clip (only when there is one)");
        drums->clips.back().laneLoops.clear();
        check (cloud::requiredAppVersion (withChance) == "0.19.0" && cloud::requiredAppVersion (saved) != "0.19.0",
               "a song with chances needs Lathe 0.19 to push (older ones would play them every time)");
        e.commitUndoStep();
        const int d0 = e.getUndoDepth();
        e.beginClipEdit();
        drums->clips[0].notes[1].chance = 0.25f;
        e.changed();
        e.commitUndoStep();
        check (e.getUndoDepth() == d0 + 1, "changing a chance is an undo step");
        e.undo();
        check (drums->clips[0].notes[1].chance == 0.5f, "...and undo puts it back");
    }

    // The engine leaves a muted lane's notes out.
    {
        const auto sdir = dir.getChildFile ("sequencer");
        sdir.createDirectory();
        auto& hooks = devices::drumSamplerHooks();
        hooks = {};
        const auto kickWav = writeSampleWav (sdir.getChildFile ("Kick.wav"), std::vector<float> (2400, 0.25f));
        const auto snareWav = writeSampleWav (sdir.getChildFile ("Snare.wav"), std::vector<float> (2400, 0.5f));
        Edit e;
        e.tempo = 120.0;
        Engine eng (host, pool, props);
        const auto* info = [] { for (auto& i : devices::all()) if (i.id == "drumsampler") return &i; return (const devices::Info*) nullptr; }();
        String err;
        auto slot = eng.makeSlot (devices::describe (*info), {}, err);
        auto t = e.addTrack (TrackKind::midi, "Drums");
        t->plugins.push_back (slot);
        auto* d = dynamic_cast<DrumSampler*> (slot->instance.get());
        check (d != nullptr && d->loadPad (0, kickWav).isEmpty() && d->loadPad (1, snareWav).isEmpty(), "a Drum Sampler with a kick and a snare");
        Clip c;
        c.id = e.newId();
        c.kind = ClipKind::midi;
        c.name = "Beat";
        c.start = 0.0;
        c.length = 4.0;
        c.notes = { { 36, 0.0, 0.25, 100.0f / 127.0f }, { 38, 1.0, 0.25, 100.0f / 127.0f } };
        t->clips.push_back (c);
        auto level = [] (const std::vector<float>& v, int from, int to)
        {
            float peak = 0.0f;
            for (int i = from; i < to && i < (int) v.size(); ++i)
                peak = jmax (peak, std::abs (v[(size_t) i]));
            return peak;
        };
        auto both = renderMix (host, pool, props, e, 256, 0.0, 2.0);   // a beat is 24000 samples at 120 BPM
        t->mutedPitches.insert (36);
        auto noKick = renderMix (host, pool, props, e, 256, 0.0, 2.0);
        check (level (both.l, 0, 2000) > 0.01f && level (both.l, 24000, 26000) > 0.01f, "both hits play");
        check (level (noKick.l, 0, 2000) < 1.0e-6f && level (noKick.l, 24000, 26000) > 0.01f, "with the kick's lane muted, only the snare plays");
        t->mutedPitches.clear();
        t->soloPitches.insert (36);
        auto onlyKick = renderMix (host, pool, props, e, 256, 0.0, 2.0);
        check (level (onlyKick.l, 0, 2000) > 0.01f && level (onlyKick.l, 24000, 26000) < 1.0e-6f, "with it soloed, only the kick");
        t->soloPitches.clear();

        // Chance: a kick on every beat for 16 bars at 50% plays about half of them; the same seed plays the same ones.
        {
            Edit ce;
            ce.tempo = 120.0;
            auto slot2 = eng.makeSlot (devices::describe (*info), {}, err);
            auto ct = ce.addTrack (TrackKind::midi, "Chancy");
            ct->plugins.push_back (slot2);
            dynamic_cast<DrumSampler*> (slot2->instance.get())->loadPad (0, kickWav);
            Clip cc;
            cc.id = ce.newId();
            cc.kind = ClipKind::midi;
            cc.length = 64.0;
            for (int b = 0; b < 64; ++b)
                cc.notes.push_back ({ 36, (double) b, 0.25, 1.0f, b % 2 == 0 ? 0.5f : 1.0f });
            ct->clips.push_back (cc);
            auto heard = [&] (int64 seed)
            {
                Engine e2 (host, pool, props);
                e2.chanceSeed = seed;
                e2.setEdit (&ce);
                FakeDevice dev (2, 2, 0, 0, 512);
                e2.audioDeviceAboutToStart (&dev);
                e2.rebuild();
                Engine::ExportSettings es;
                es.mix = true;
                es.stems = false;
                es.startBeat = 0.0;
                es.endBeat = 64.0;
                es.tailSeconds = 0.0;
                std::vector<float> l;
                e2.renderOffline (es, [] (double) { return true; },
                                  [&] (const std::vector<Engine::RenderTap>&, int64 length) { l.assign ((size_t) length, 0.0f); return Result::ok(); },
                                  [&] (int, const AudioBuffer<float>& buf, int start, int n, int64 at)
                                  {
                                      for (int i = 0; i < n; ++i)
                                          l[(size_t) (at + i)] = buf.getSample (0, start + i);
                                  });
                e2.audioDeviceStopped();
                e2.setEdit (nullptr);
                String pattern;
                for (int b = 0; b < 64; ++b)
                    pattern << (level (l, b * 24000, b * 24000 + 1000) > 0.01f ? "x" : ".");
                return pattern;
            };
            const auto first = heard (5), again = heard (5), other = heard (6);
            int always = 0, sometimes = 0;
            for (int b = 0; b < 64; ++b)
                (b % 2 == 0 ? sometimes : always) += first[b] == 'x' ? 1 : 0;
            check (always == 32, "the beats that always play, play: " + first);
            check (sometimes >= 6 && sometimes <= 26, "about half the 50% beats play: " + String (sometimes) + " of 32");
            check (first == again && first != other, "the same seed rolls the same; another rolls differently");
        }

        // The assistant: drum_pattern reads and writes the part by pad, and sets the editor.
        assistant::Tools tools (e, eng);
        String status;
        auto call = [&] (const String& json) { return tools.call ("drum_pattern", JSON::parse (json), status); };
        auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
        auto r = call (R"({"track":"Drums"})");
        auto got = JSON::parse (text (r));
        check (! (bool) r["isError"] && got["lanes_from"].toString().contains ("Drum Sampler") && got["lanes"].size() == 2
                   && got["lanes"][0]["sample"].toString() == "Kick" && got["lanes"][0]["pad"].toString() == "1"
                   && got["lanes"][0]["steps"].toString() == "x... .... .... ...." && got["lanes"][1]["steps"].toString() == ".... x... .... ....",
               "get reads the part by pad, named after the samples: " + text (r));
        check (got["empty_pads"].toString().contains ("3 Rim") && got["note_editor"].toString() == "drum_sequencer", "...lists the empty pads and the editor");

        e.commitUndoStep();
        const int depth = e.getUndoDepth();
        r = call (R"({"track":"Drums","action":"set","lanes":{"Snare":"....X...","hat":"x.x.x.x.x.x.x.x.","2":"....X..."}})");
        check (! (bool) r["isError"] && e.getUndoDepth() == depth + 1 && e.getDoneSteps().back().byAssistant,
               "set writes lanes by sample, drum name or pad number in one undo step: " + text (r).upToFirstOccurrenceOf ("\n", false, false));
        const auto& notes = t->clips[0].notes;
        int hats = 0, snares = 0, kicks = 0;
        for (auto& n : notes)
        {
            hats += n.pitch == 42 ? 1 : 0;
            snares += n.pitch == 38 ? 1 : 0;
            kicks += n.pitch == 36 ? 1 : 0;
        }
        check (hats == 8 && snares == 2 && kicks == 1, "the snare's 8 steps loop over the bar, the hats fill it, the kick stays: "
                   + String (hats) + " hats, " + String (snares) + " snares, " + String (kicks) + " kick");
        r = call (R"({"track":"Drums","action":"set","lanes":{"kick":"x.?."}})");
        check ((bool) r["isError"] && e.getUndoDepth() == depth + 1 && kicks == 1, "a mistake changes nothing: " + text (r));
        r = call (R"({"track":"Drums","action":"set","lanes":{"zither":"x..."}})");
        check ((bool) r["isError"] && text (r).contains ("Tight") == false && text (r).contains ("1 Kick (Kick)"), "an unknown lane lists the lanes: " + text (r));
        r = call (R"({"track":"Drums","action":"set","lanes":{"kick":"x..."},"clear_others":true,"resolution":"1/8"})");
        check (! (bool) r["isError"] && t->clips[0].notes.size() == 2 && std::abs (t->clips[0].notes[1].start - 2.0) < 1.0e-9,
               "clear_others leaves only the lanes given; 1/8 steps");
        e.undo();
        check (t->clips[0].notes.size() == 11, "undo puts the part back");

        r = call (R"({"track":"Drums","action":"set","chance":{"hat":"x.5.","snare":50}})");
        got = JSON::parse (text (call (R"({"track":"Drums"})")));
        String hatChance, kickChance;
        for (auto& l : *got["lanes"].getArray())
        {
            if (l["lane"].toString() == "Closed hat") hatChance = l["chance"].toString();
            if (l["lane"].toString() == "Kick") kickChance = l["chance"].toString();
        }
        check (! (bool) r["isError"] && hatChance == "x.5. x.5. x.5. x.5." && kickChance.isEmpty(),
               "set chance per step or for a whole lane; get shows it only where it's used: " + hatChance);
        r = call (R"({"track":"Drums","action":"set","lengths":{"hat":3},"lanes":{"hat":"x.x"}})");
        got = JSON::parse (text (call (R"({"track":"Drums"})")));
        String hatSteps;
        int hatLength = 0;
        for (auto& l : *got["lanes"].getArray())
            if (l["lane"].toString() == "Closed hat")
            {
                hatSteps = l["steps"].toString();
                hatLength = (int) l.getProperty ("length", 0);
            }
        check (! (bool) r["isError"] && hatLength == 3 && hatSteps == "x.xx .xx. xx.x x.xx" && t->clips[0].laneLoops.count (42) == 1,
               "lengths gives a lane its own length, for polyrhythms: " + hatSteps);
        r = call (R"({"track":"Drums","action":"set","lengths":{"hat":"clip"}})");
        check (! (bool) r["isError"] && t->clips[0].laneLoops.empty(), "\"clip\" puts it back to the whole clip");
        r = call (R"({"track":"Drums","action":"set","lengths":{"hat":"three"}})");
        check ((bool) r["isError"], "a length that isn't a number is refused");
        r = call (R"({"track":"Drums","action":"set","chance":{"kick":150}})");
        check ((bool) r["isError"], "a chance over 100 is refused");
        const auto beforeRoll = t->clips[0].notes;
        r = call (R"({"track":"Drums","action":"randomize","lanes":["hat"],"density":"busy","seed":3})");
        check (! (bool) r["isError"] && text (r).contains ("Closed hat") && e.getDoneSteps().back().byAssistant, "randomize rolls a lane: "
                   + text (r).upToFirstOccurrenceOf ("\n", false, false));
        e.undo();
        check (t->clips[0].notes.size() == beforeRoll.size(), "undo takes the roll back");
        r = call (R"({"track":"Drums","action":"randomize","lanes":["hat"],"density":"wild"})");
        check ((bool) r["isError"], "an unknown density is refused");
        const auto list = JSON::parse (text (tools.call ("get_notes", JSON::parse (R"({"track":"Drums","format":"list"})"), status)));
        bool listed = false;
        for (auto& n : *list["notes"].getArray())
            listed = listed || (int) n.getProperty ("chance", 100) == 50;
        check (listed, "get_notes lists a note's chance");

        r = call (R"({"track":"Drums","action":"mute","mute":["hat"],"solo":[]})");
        check (! (bool) r["isError"] && t->mutedPitches == std::set<int> { 42 } && t->soloPitches.empty(), "mute silences a lane while editing");
        got = JSON::parse (text (call (R"({"track":"Drums"})")));
        bool shown = false;
        for (auto& l : *got["lanes"].getArray())
            shown = shown || (l["lane"].toString() == "Closed hat" && l["silent"].toString().contains ("muted"));
        check (shown, "get says so");
        call (R"({"track":"Drums","action":"mute"})");
        check (t->mutedPitches.empty(), "empty lists unmute");

        e.commitUndoStep();
        const int viewDepth = e.getUndoDepth();
        r = call (R"({"track":"Drums","action":"set_view","view":"piano_roll"})");
        e.commitUndoStep();
        check (! (bool) r["isError"] && t->noteView == NoteView::pianoRoll && e.getUndoDepth() == viewDepth, "set_view chooses the editor (not an undo step)");
        auto desc = JSON::parse (text (tools.call ("describe_track", JSON::parse (R"({"track":"Drums"})"), status)));
        check (desc["note_editor"].toString() == "piano_roll", "describe_track reads it back");
        r = call (R"({"track":"Drums","action":"set_view","view":"auto"})");
        check (t->noteView == NoteView::automatic && t->effectiveNoteView() == NoteView::drums, "auto: the Drum Sequencer, for a Drum Sampler");
        r = call (R"({"track":"Drums","action":"set_view","view":"sideways"})");
        check ((bool) r["isError"], "an unknown view is refused");
        Array<int> ids;
        check (tools.channelsTouched ("drum_pattern", JSON::parse (R"({"track":"Drums","action":"set"})"), ids) && ids.size() == 1,
               "it changes one channel, for the assistant's change summary");

        // Without a Drum Sampler: Lathe's drum notes, and other notes the clip has.
        auto keys = e.addTrack (TrackKind::midi, "Perc");
        Clip k = c;
        k.id = e.newId();
        k.notes = { { 42, 0.0, 0.25, 0.8f }, { 75, 0.5, 0.25, 0.8f }, { 36, 0.27, 0.1, 0.5f } };
        keys->clips.push_back (k);
        got = JSON::parse (text (call (R"({"track":"Perc"})")));
        check (got["lanes_from"].toString().contains ("drum notes") && got["lanes"].size() == 3 && got["off_grid"].size() == 1
                   && got["note_editor"].toString() == "piano_roll",
               "without a Drum Sampler: drum notes, the clip's other notes, and what's off the grid: " + JSON::toString (got["lanes"], true));
        r = call (R"({"track":"Perc","action":"set","lanes":{"D#4":"x"}})");
        check (! (bool) r["isError"] && keys->clips[0].notes.size() == 3 + 15, "a lane by note name, on a part with other notes");
        eng.setEdit (nullptr);
    }
}

void drumSamplerTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    using devices::DrumSampler;
    namespace smp = devices::sampler;
    std::cout << "Drum Sampler" << std::endl;

    const auto sdir = dir.getChildFile ("sampler");
    sdir.createDirectory();
    DrumSampler::kitsFolderOverride() = sdir.getChildFile ("Kits");   // never the real Documents folder
    auto& hooks = devices::drumSamplerHooks();
    hooks = {};

    auto near = [] (float a, float b, float tol = 1.0e-4f) { return std::abs (a - b) <= tol; };
    auto dc = [] (float v, int n) { return std::vector<float> ((size_t) n, v); };
    auto sounding = [] (const std::vector<float>& v, size_t from = 0)
    {
        int n = 0;
        for (size_t i = from; i < v.size(); ++i)
            if (std::abs (v[i]) > 1.0e-6f)
                ++n;
        return n;
    };
    std::vector<float> ramp (4800), nyquist (4800);
    for (int i = 0; i < 4800; ++i)
    {
        ramp[(size_t) i] = 0.8f * (float) (i + 1) / 4800.0f;
        nyquist[(size_t) i] = (i % 2 == 0) ? 0.25f : -0.25f;
    }
    const auto kickWav = writeSampleWav (sdir.getChildFile ("In/Kick.wav"), dc (0.25f, 4800));
    const auto snareWav = writeSampleWav (sdir.getChildFile ("In/Snare.wav"), dc (0.5f, 4800));
    const auto rampWav = writeSampleWav (sdir.getChildFile ("In/Ramp.wav"), ramp);
    const auto buzzWav = writeSampleWav (sdir.getChildFile ("In/Buzz.wav"), nyquist);
    const auto openWav = writeSampleWav (sdir.getChildFile ("In/Open.wav"), dc (0.25f, 48000));
    const auto hatWav = writeSampleWav (sdir.getChildFile ("In/Hat.wav"), dc (0.1f, 480));
    auto on = [] (int note, float vel = 1.0f) { return MidiMessage::noteOn (10, note, vel); };
    auto off = [] (int note) { return MidiMessage::noteOff (10, note); };

    // The pads are on Lathe's drum notes, so drum parts play the same as on the Drums.
    {
        bool all = true;
        for (const int n : { 36, 37, 38, 39, 42, 44, 46, 41, 45, 48, 49, 51, 54, 56 })   // every drum name in the notation
            all = all && smp::padForNote (n) >= 0 && smp::pads()[(size_t) smp::padForNote (n)].note == n;
        check (all, "every drum the notation names (kick C1 36 ... cowbell 56) has a pad on its note");
        check (smp::noteName (36) == "C1" && smp::pads()[0].note == 36 && String (smp::pads()[0].drum) == "kick"
                   && smp::padForNote (43) == smp::padForNote (41) && smp::padForNote (57) == smp::padForNote (49) && smp::padForNote (60) == -1,
               "pad 1 is the kick on C1; the General MIDI kit's extra toms and cymbals play the nearest pad");
        const auto* info = [] { for (auto& i : devices::all()) if (i.id == "drumsampler") return &i; return (const devices::Info*) nullptr; }();
        check (info != nullptr && info->kind == devices::Kind::instrument && info->name == "Drum Sampler",
               "Drum Sampler is one of Lathe's built-in instruments");
    }

    std::cout << "Drum Sampler: playback" << std::endl;
    {
        DrumSampler d;
        check (d.loadPad (0, kickWav).isEmpty() && d.loadPad (1, snareWav).isEmpty() && d.sampleOn (0) != nullptr
                   && d.sampleOn (0)->name == "Kick" && near ((float) d.sampleOn (0)->seconds(), 0.1f),
               "pads take samples (name and length known)");
        auto out = renderSampler (d, { { 0, on (36) } }, 6000);
        check (near (out.l[100], 0.25f) && near (out.r[100], 0.25f) && sounding (out.l) == 4800,
               "C1 plays the kick pad: the sample as it is, all of it (" + String (sounding (out.l)) + " samples)");
        out = renderSampler (d, { { 0, on (38) } }, 6000);
        check (near (out.l[100], 0.5f), "D1 plays the snare pad");
        out = renderSampler (d, { { 0, on (39) } }, 6000);
        check (sounding (out.l) == 0, "a note on an empty pad (the clap) is silent");
        out = renderSampler (d, { { 0, on (36, 0.5f) } }, 6000);
        check (near (out.l[100], 0.25f * std::pow (64.0f / 127.0f, 1.5f), 1.0e-3f), "velocity scales the level, as on the Drums");

        d.setControl (0, "tune", 12.0f);
        out = renderSampler (d, { { 0, on (36) } }, 6000);
        check (std::abs (sounding (out.l) - 2400) <= 2, "tune +12 plays it an octave up, in half the time (" + String (sounding (out.l)) + ")");
        d.setControl (0, "tune", 0.0f);
        d.setControl (0, "cents", 100.0f);
        out = renderSampler (d, { { 0, on (36) } }, 6000);
        check (std::abs (sounding (out.l) - roundToInt (4800.0 / std::pow (2.0, 1.0 / 12.0))) <= 2, "+100 cents is a semitone up");
        d.setControl (0, "cents", 0.0f);

        d.loadPad (2, rampWav);   // the rim
        d.setControl (2, "start", 0.5f);
        d.setControl (2, "end", 0.75f);
        out = renderSampler (d, { { 0, on (37) } }, 6000);
        check (std::abs (sounding (out.l) - 1200) <= 2 && near (out.l[100], ramp[2500], 0.002f),
               "start and end play just that part of the sample (" + String (sounding (out.l)) + " samples)");
        d.setControl (2, "start", 0.0f);
        d.setControl (2, "end", 1.0f);
        d.setControl (2, "reverse", 1.0f);
        out = renderSampler (d, { { 0, on (37) } }, 6000);
        check (near (out.l[10], ramp[4789], 0.002f) && out.l[10] > out.l[2400] && out.l[2400] > out.l[4000] && sounding (out.l) <= 4801,
               "reverse plays it backwards, from the end");
        d.setControl (2, "reverse", 0.0f);

        // The hats: the closed hat cuts the open hat off (choke group 1).
        d.loadPad (6, openWav);
        d.loadPad (4, hatWav);
        check (roundToInt (d.control (4, "choke")) == 1 && roundToInt (d.control (6, "choke")) == 1 && roundToInt (d.control (0, "choke")) == 0,
               "the hats start in choke group 1, the rest in none");
        out = renderSampler (d, { { 0, on (46) }, { 4800, on (42) } }, 12000);
        check (near (out.l[4000], 0.25f) && sounding (out.l, 6000) == 0, "the closed hat chokes the open hat");
        // On the same step, both play, whichever the part lists first; the next closed hat cuts it.
        out = renderSampler (d, { { 0, on (46) }, { 0, on (42) }, { 4800, on (42) } }, 12000);
        const auto other = renderSampler (d, { { 0, on (42) }, { 0, on (46) }, { 4800, on (42) } }, 12000);
        check (near (out.l[100], 0.35f) && near (out.l[2000], 0.25f) && sounding (out.l, 6000) == 0
                   && [&] { for (size_t i = 0; i < out.l.size(); ++i) if (std::abs (out.l[i] - other.l[i]) > 1.0e-6f) return false; return true; }(),
               "an open and a closed hat on the same step both sound, in either order, until the next closed hat");
        d.setControl (6, "choke", 0.0f);
        out = renderSampler (d, { { 0, on (46) }, { 4800, on (42) } }, 12000);
        check (near (out.l[8000], 0.25f), "with its choke group off, the open hat rings on");
        d.setControl (6, "choke", 1.0f);

        out = renderSampler (d, { { 0, on (46) }, { 2400, off (46) } }, 12000);
        check (near (out.l[8000], 0.25f), "one-shot (the default) plays on after the note ends");
        d.setControl (6, "mode", 1.0f);
        out = renderSampler (d, { { 0, on (46) }, { 2400, off (46) } }, 12000);
        check (near (out.l[2000], 0.25f) && sounding (out.l, 2400 + 600) == 0, "gate stops it when the note ends");
        d.setControl (6, "mode", 0.0f);
        d.setControl (6, "decay", 100.0f);
        out = renderSampler (d, { { 0, on (46) } }, 12000);
        check (out.l[100] > 0.2f && out.l[2400] < out.l[100] && out.l[4790] < 0.25f * 0.0015f && sounding (out.l, 6600) == 0,
               "decay fades it out (-60 dB at 100 ms)");
        d.setControl (6, "decay", 10000.0f);
        out = renderSampler (d, { { 0, on (46) } }, 12000);
        check (near (out.l[11000], 0.25f), "decay at Full plays the whole sample");
        d.setControl (6, "attack", 50.0f);
        out = renderSampler (d, { { 0, on (46) } }, 6000);
        check (near (out.l[1200], 0.125f, 0.002f) && near (out.l[4000], 0.25f), "attack fades it in");
        d.setControl (6, "attack", 0.0f);

        d.loadPad (3, buzzWav);   // the clap: a tone at the top of the range
        out = renderSampler (d, { { 0, on (39) } }, 4800);
        float open = 0.0f, shut = 0.0f;
        for (int i = 1000; i < 3000; ++i) open = jmax (open, std::abs (out.l[(size_t) i]));
        d.setControl (3, "cutoff", 1000.0f);
        out = renderSampler (d, { { 0, on (39) } }, 4800);
        for (int i = 1000; i < 3000; ++i) shut = jmax (shut, std::abs (out.l[(size_t) i]));
        check (open > 0.24f && shut < 0.002f, "the filter: open passes the top, at 1 kHz it's gone");
        d.setControl (3, "cutoff", 20000.0f);

        d.setControl (1, "pan", -1.0f);
        out = renderSampler (d, { { 0, on (38) } }, 2000);
        check (out.l[500] > 0.7f && std::abs (out.r[500]) < 1.0e-4f, "pan left puts the pad on the left");
        d.setControl (1, "pan", 0.0f);
        d.setControl (1, "level", -6.0206f);
        out = renderSampler (d, { { 0, on (38) } }, 2000);
        check (near (out.l[500], 0.25f, 1.0e-3f), "a pad's level");
        d.setControl (1, "level", 0.0f);

        // The same in any size of block: a busy pattern, blocks of 256 and of 61.
        std::vector<std::pair<int, MidiMessage>> pattern;
        for (int k = 0; k < 16; ++k)
        {
            pattern.push_back ({ k * 1500, on (k % 2 == 0 ? 36 : 42, 0.4f + 0.035f * (float) k) });
            if (k % 4 == 1) pattern.push_back ({ k * 1500 + 700, on (46) });
            if (k % 3 == 0) pattern.push_back ({ k * 1500 + 300, on (37, 0.7f) });
        }
        const auto a = renderSampler (d, pattern, 30000, 256), b = renderSampler (d, pattern, 30000, 61);
        check (sounding (a.l) > 10000 && sameSamples (a.l, b.l) && sameSamples (a.r, b.r), "it plays the same in any size of block");

        d.copyPad (0, 14);
        check (d.fileOn (14) == d.fileOn (0) && d.sampleOn (14) == d.sampleOn (0), "copy a pad onto another (sample and controls)");
        out = renderSampler (d, { { 0, on (35) } }, 2000);
        check (near (out.l[100], 0.25f), "and Kick 2 (35) plays it");
        d.clearPad (14);
        out = renderSampler (d, { { 0, on (35) } }, 2000);
        check (d.fileOn (14) == File() && near (out.l[100], 0.25f), "an empty Kick 2 plays the kick, as the Drums do");
        check (d.nextEmptyPad() == 5, "the next empty pad");
    }

    std::cout << "Drum Sampler: the cap" << std::endl;
    {
        check (smp::kPadLimits.maxSeconds == 30.0 && smp::kPadLimits.maxBytes == 25000000, "the cap is one constant: 30 seconds or 25 MB");
        DrumSampler d;
        const auto longWav = writeSampleWav (sdir.getChildFile ("In/Long take.wav"), dc (0.1f, 48000 * 134));
        const auto why = d.loadPad (0, longWav);
        check (why == "Drum Sampler pads take samples up to 30 seconds (this one is 2:14). Trim it first, or put it on an audio track."
                   && d.fileOn (0) == File(), "a pad refuses a sample over 30 seconds, and says why: " + why);
        const auto thirty = writeSampleWav (sdir.getChildFile ("In/Thirty.wav"), dc (0.1f, 48000 * 30));
        check (d.loadPad (0, thirty).isEmpty(), "30 seconds exactly is fine");
        std::vector<float> big ((size_t) (192000 * 20), 0.1f);
        const auto bigWav = writeSampleWav (sdir.getChildFile ("In/Big.wav"), big, &big, 192000.0, 32);
        const auto why2 = d.loadPad (1, bigWav);
        check (why2.startsWith ("Drum Sampler pads take samples up to 25 MB (this one is 31 MB)") && d.fileOn (1) == File(),
               "and one over 25 MB: " + why2);
        check (d.loadPad (2, sdir.getChildFile ("In/nothing.wav")).isNotEmpty() && d.loadPad (2, dir.getChildFile ("test.settings")).contains ("isn't an audio file"),
               "a missing file or one that isn't audio is refused");
        longWav.deleteFile();
        bigWav.deleteFile();
        big = {};
    }

    std::cout << "Drum Sampler: in a song" << std::endl;
    {
        const auto songDir = sdir.getChildFile ("Song");
        Edit e;
        e.projectFile = songDir.getChildFile ("Song.lathe");
        e.workDir = songDir;
        e.sampleRate = 48000.0;
        e.tempo = 120.0;
        hooks.importSample = [&pool, &e] (const File& f, String& error)
        {
            e.ensureWorkDir();
            return pool.importOnce (f, e.getAudioDir(), 48000.0, error);
        };
        hooks.edited = [&e] (DrumSampler&, const String& label)
        {
            e.labelNextStep (label, false);
            e.touched();
        };
        Engine eng (host, pool, props);
        const auto* info = [] { for (auto& i : devices::all()) if (i.id == "drumsampler") return &i; return (const devices::Info*) nullptr; }();
        String err;
        auto slot = eng.makeSlot (devices::describe (*info), {}, err);
        auto t = e.addTrack (TrackKind::midi, "Drums");
        t->plugins.push_back (slot);
        auto* dp = dynamic_cast<DrumSampler*> (slot->instance.get());
        check (dp != nullptr, "the engine makes a Drum Sampler from its description");
        auto& d = *dp;
        e.commitUndoStep();
        e.clearUndo();

        check (d.loadPad (0, kickWav).isEmpty() && d.fileOn (0) == e.getAudioDir().getChildFile ("Kick.wav")
                   && d.fileOn (0).hasIdenticalContentTo (kickWav) && kickWav.existsAsFile(),
               "a pad's sample is copied into the project's Audio folder, like an imported clip");
        d.edited ("Drum Sampler: Kick.wav on Kick");
        e.commitUndoStep();
        d.loadPad (1, snareWav);
        d.loadPad (4, hatWav);
        d.loadPad (6, openWav);
        d.loadPad (2, rampWav);
        d.edited ("Drum Sampler: 4 samples");
        e.commitUndoStep();
        check (d.loadPad (1, snareWav).isEmpty() && ! e.getAudioDir().getChildFile ("Snare 2.wav").exists(), "the same file again isn't copied twice");
        check (e.getDoneSteps().size() == 2 && e.getDoneSteps()[0].label == "Drum Sampler: Kick.wav on Kick", "loading samples is an undo step");
        e.undo();
        check (d.fileOn (1) == File() && d.fileOn (0) != File(), "undo takes the samples off again");
        e.redo();
        check (d.fileOn (1) != File() && d.sampleOn (6) != nullptr, "redo puts them back");
        {
            auto* p = d.state.getParameter ("p2tune");
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 (-3.0f));
            p->endChangeGesture();
            e.commitUndoStep();
            check (e.getDoneSteps().back().label.startsWith ("Drum Sampler: Snare tune"), "letting go of a pad's knob is an undo step: " + e.getDoneSteps().back().label);
            e.undo();
            check (near (d.control (1, "tune"), 0.0f), "undo puts the knob back");
            e.redo();
            check (near (d.control (1, "tune"), -3.0f), "and redo");
            const int depth = e.getUndoDepth();
            d.state.getRawParameterValue ("p1level")->store (-12.0f);   // what automation does while it plays
            e.commitUndoStep();
            check (e.getUndoDepth() == depth, "automation moving a knob isn't an undo step");
            d.state.getRawParameterValue ("p1level")->store (0.0f);
        }

        // A beat, live (two block sizes, one and four cores) and offline: the same samples.
        Clip c;
        c.id = e.newId();
        c.kind = ClipKind::midi;
        c.start = 0.0;
        c.length = 8.0;
        for (int k = 0; k < 16; ++k)
        {
            c.notes.push_back ({ 42, k * 0.5, 0.25, 0.5f + 0.03f * (float) k });
            if (k % 4 == 0) c.notes.push_back ({ 36, k * 0.5, 0.25, 1.0f });
            if (k % 4 == 2) c.notes.push_back ({ 38, k * 0.5, 0.25, 0.8f });
            if (k % 8 == 7) c.notes.push_back ({ 46, k * 0.5 + 0.25, 0.5, 0.9f });
            if (k % 5 == 0) c.notes.push_back ({ 37, k * 0.5 + 0.125, 0.25, 0.6f });
        }
        t->clips.push_back (c);
        // And a lane on a pad's knob: automatable like any device's.
        auto* cutoff = d.state.getParameter ("p5cutoff");
        auto& lane = e.laneFor (*t, Edit::parameterTarget (*slot, *cutoff));
        automation::addPoint (lane, { 0.0, 1.0f });
        automation::addPoint (lane, { 8.0, 0.2f });
        e.automationChanged();
        const int total = 24000 * 8;
        const auto a = renderLive (host, pool, props, e, 256, total, 1);
        const auto b = renderLive (host, pool, props, e, 64, total, 4);
        const auto m = renderMix (host, pool, props, e, 512, 0.0, 8.0);
        check (sounding (a.l) > 50000 && sameSamples (a.l, b.l) && sameSamples (a.r, b.r),
               "a beat plays the same, sample for sample, in blocks of 256 on one core and of 64 on four");
        check (sameSamples (a.l, m.l) && sameSamples (a.r, m.r), "and offline (export) the same");

        // Saving: the samples by their place in the project, like clips' audio.
        const auto json = JSON::toString (e.toVar (false));
        const auto saved = JSON::parse (json);
        const auto samples = saved["tracks"][0]["plugins"][0]["samples"];
        check (samples.size() == 5 && samples[0]["pad"].toString() == "1" && samples[0]["file"].toString() == "Audio/Kick.wav"
                   && ! json.contains (songDir.getFullPathName()) && ! json.contains (sdir.getFullPathName()),
               "the project keeps the pads' samples relative to its folder (no full paths)");
        check (e.toVar (true)["tracks"][0]["plugins"][0]["samples"][0]["file"].toString() == d.fileOn (0).getFullPathName(),
               "a template keeps full paths to them: a song made from it has no folder yet");
        d.setControl (4, "choke", 3.0f);
        auto factory = [&eng] (const PluginDescription& desc, const MemoryBlock& state, bool separate)
        {
            String error;
            return eng.makeSlot (desc, state, error, separate);
        };
        {
            // The project folder moved (or another computer): the samples are found in it.
            const auto moved = sdir.getChildFile ("Moved");
            songDir.copyDirectoryTo (moved);
            Edit back;
            back.workDir = moved;
            back.loadFrom (JSON::parse (JSON::toString (e.toVar (false))), moved, factory);
            auto* d2 = back.tracks.empty() || back.tracks[0]->plugins.empty() ? nullptr
                     : dynamic_cast<DrumSampler*> (back.tracks[0]->plugins[0]->instance.get());
            check (d2 != nullptr && d2->fileOn (0) == moved.getChildFile ("Audio/Kick.wav") && d2->sampleOn (0) != nullptr
                       && d2->sampleOn (6) != nullptr && d2->fileOn (5) == File() && near (d2->control (1, "tune"), -3.0f)
                       && roundToInt (d2->control (4, "choke")) == 3,
                   "saved and opened again (in a moved folder): every pad's sample and controls");
            const auto again = renderLive (host, pool, props, back, 256, total, 1);
            d.setControl (4, "choke", 1.0f);
            d2->setControl (4, "choke", 1.0f);
            d.reset();      // the last render's open hat is still ringing (the engine only prepares a plug-in again for a new block size)
            d2->reset();
            const auto first = renderLive (host, pool, props, e, 256, total, 1);
            const auto second = renderLive (host, pool, props, back, 256, total, 1);
            check (sameSamples (first.l, second.l) && sameSamples (first.r, second.r), "and it plays the same");
            ignoreUnused (again);
            moved.getChildFile ("Audio/Hat.wav").deleteFile();
            Edit missing;
            missing.workDir = moved;
            missing.loadFrom (JSON::parse (JSON::toString (back.toVar (false))), moved, factory);
            auto* d3 = dynamic_cast<DrumSampler*> (missing.tracks[0]->plugins[0]->instance.get());
            check (d3->sampleOn (4) == nullptr && d3->fileOn (4) == moved.getChildFile ("Audio/Hat.wav")
                       && JSON::toString (missing.toVar (false)).contains ("Audio/Hat.wav"),
                   "a missing sample is silent but kept, so saving doesn't lose it");
        }

        {
            // Save As copies the project's audio into the new folder; the pads follow their copies.
            DrumSampler s2;
            s2.loadPad (0, d.fileOn (0));
            const auto copy = sdir.getChildFile ("Saved As/Audio/Kick.wav");
            copy.getParentDirectory().createDirectory();
            d.fileOn (0).copyFileTo (copy);
            check (s2.audioFiles().size() == 1 && s2.audioFiles()[0] == d.fileOn (0), "a Drum Sampler lists the audio it plays (for Save As)");
            s2.relinkAudioFiles ({ { d.fileOn (0).getFullPathName(), copy } });
            MemoryBlock st;
            s2.getStateInformation (st);
            const auto files = takeStateFiles (st);
            check (s2.fileOn (0) == copy && s2.sampleOn (0) != nullptr && files.size() == 1 && File (files[0].path) == copy,
                   "and plays (and saves) the copies after Save As");

            // Its undo steps follow the copies too.
            Edit u;
            auto ut = u.addTrack (TrackKind::midi, "Drums");
            auto dev = std::make_unique<DrumSampler>();
            auto* pads = dev.get();
            ut->plugins.push_back (makeTestSlot (std::move (dev), "Drum Sampler"));
            pads->loadPad (0, d.fileOn (0));
            pads->edited ("Load a sample");
            u.clearUndo();
            pads->loadPad (1, d.fileOn (0));
            pads->edited ("Load a sample");
            u.changed();
            u.commitUndoStep();
            const int depth = u.getUndoDepth();
            u.relinkAudioFiles ({ { d.fileOn (0).getFullPathName(), copy } });
            u.commitUndoStep();
            check (depth == 1 && u.getUndoDepth() == 1, "Save As isn't an undo step for a Drum Sampler");
            u.undo();
            check (pads->fileOn (0) == copy && pads->fileOn (1) == File() && pads->sampleOn (0) != nullptr, "undo after Save As keeps its pads on the copies");
            u.redo();
            check (pads->fileOn (0) == copy && pads->fileOn (1) == copy, "and so does redo");
        }

        // Lathe Cloud: the samples go in the push with the clips' audio.
        {
            cloud::LocalStore store (e.projectFile);
            auto snap = cloud::Snapshot::capture (e);
            check (snap.finish (store).wasOk(), "a song with a Drum Sampler can be pushed");
            const auto list = snap.project["tracks"][0]["plugins"][0]["samples"];
            const auto kickHash = cloud::sha256OfFile (d.fileOn (0));
            check (list[0]["hash"].toString() == kickHash && list[0]["file"].toString() == "Audio/Kick.wav"
                       && std::any_of (snap.audio.begin(), snap.audio.end(), [&] (const cloud::Snapshot::Audio& x) { return x.file == d.fileOn (0); }),
                   "each pad's sample is a content-hashed blob in the push, like a clip's audio");
            const auto rev = cloud::keepWorkingCopy (store, snap, "me", "with samples");
            check (rev.blobs.contains (kickHash), "the revision keeps the samples");
            check (cloud::requiredAppVersion (snap.project) == "0.18.0",
                   "a song with samples on a Drum Sampler needs Lathe 0.18 to push (older ones would drop them)");
            var opened;
            check (cloud::prepareRevision (nullptr, store, rev, opened, {}).wasOk()
                       && opened["tracks"][0]["plugins"][0]["samples"][0]["file"].toString() == "Audio/Kick.wav",
                   "and opening the revision finds them");

            Edit other;
            other.workDir = songDir;
            other.loadFrom (JSON::parse (JSON::toString (e.toVar (false))), songDir, factory);
            auto* od = dynamic_cast<DrumSampler*> (other.tracks[0]->plugins[0]->instance.get());
            od->loadPad (0, snareWav);
            od->clearPad (6);
            const auto changes = cloud::describeChanges (snap.project, cloud::Snapshot::capture (other).project).joinIntoString (" / ");
            check (changes.contains ("Drum Sampler: Snare on pad 1, pad 7 cleared") && ! changes.contains ("settings changed"),
                   "the change summary says which pad got which sample: " + changes);
            d.fileOn (2).moveFileTo (d.fileOn (2).getSiblingFile ("gone.tmp"));
            auto broken = cloud::Snapshot::capture (e);
            check (broken.finish (store).getErrorMessage().contains ("Ramp.wav"), "a missing sample stops a push, like a missing clip");
            d.fileOn (2).getSiblingFile ("gone.tmp").moveFileTo (d.fileOn (2));
        }

        // The assistant: one tool for pads, controls and kits; describe_track reads it all back.
        {
            assistant::Tools tools (e, eng);
            String status;
            auto call = [&] (const String& json) { return tools.call ("drum_sampler", JSON::parse (json), status); };
            auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
            auto q = [] (const File& f) { return JSON::toString (f.getFullPathName()); };
            e.commitUndoStep();
            const int before = e.getUndoDepth();
            auto r = call (R"({"track":"Drums","action":"load_sample","pad":"clap","path":)" + q (buzzWav) + "}");
            check (! (bool) r["isError"] && d.fileOn (3) == e.getAudioDir().getChildFile ("Buzz.wav") && text (r).contains ("Clap (pad 4, D#1)"),
                   "load_sample puts a file on a pad by its drum name, copied into the project: " + text (r));
            check (e.getUndoDepth() == before + 1 && e.getDoneSteps().back().byAssistant, "as one undo step, the assistant's");
            r = call (R"({"track":"Drums","action":"set_pad","pad":"C1","controls":{"tune":-2,"fine":15,"decay":"300 ms","mode":"gate","cutoff":"2 kHz","reverse":true,"choke":2,"pan":-0.5,"level":"-3 dB","start":"10%"}})");
            check (! (bool) r["isError"] && near (d.control (0, "tune"), -2.0f) && near (d.control (0, "cents"), 15.0f)
                       && std::abs (d.control (0, "decay") - 300.0f) < 1.0f && d.control (0, "mode") >= 0.5f
                       && std::abs (d.control (0, "cutoff") - 2000.0f) < 5.0f && d.control (0, "reverse") >= 0.5f
                       && roundToInt (d.control (0, "choke")) == 2 && near (d.control (0, "pan"), -0.5f, 0.01f)
                       && near (d.control (0, "level"), -3.0f, 0.01f) && near (d.control (0, "start"), 0.1f, 0.001f),
                   "set_pad sets any of a pad's controls, in their own units: " + text (r));
            r = call (R"({"track":"Drums","action":"set_pad","pad":1,"controls":{"tune":5,"wobble":3}})");
            check ((bool) r["isError"] && near (d.control (0, "tune"), -2.0f), "an unknown control changes nothing");
            r = call (R"({"track":"Drums","action":"set_pad","pad":1,"controls":{"decay":"full","cutoff":"open","choke":"off","mode":"one-shot","reverse":false}})");
            check (! (bool) r["isError"] && d.control (0, "decay") >= 9999.0f && d.control (0, "cutoff") >= 19999.0f
                       && roundToInt (d.control (0, "choke")) == 0 && d.control (0, "mode") < 0.5f, "and words for the ends: full, open, off, one-shot");
            r = call (R"({"track":"Drums","action":"copy_pad","pad":"snare","to":"Snare 2"})");
            check (! (bool) r["isError"] && d.fileOn (15) == d.fileOn (1) && near (d.control (15, "tune"), -3.0f), "copy_pad");
            r = call (R"({"track":"Drums","action":"clear_pad","pad":40})");
            check (! (bool) r["isError"] && d.fileOn (15) == File(), "clear_pad, by note");
            const auto longWav = writeSampleWav (sdir.getChildFile ("In/Whole song.wav"), dc (0.1f, 48000 * 45));
            r = call (R"({"track":"Drums","action":"load_sample","pad":2,"path":)" + q (longWav) + "}");
            check ((bool) r["isError"] && text (r).contains ("up to 30 seconds (this one is 45.0 s)") && d.fileOn (1) != longWav
                       && ! e.getAudioDir().getChildFile ("Whole song.wav").exists(),
                   "the cap applies to the assistant too: " + text (r));
            longWav.deleteFile();

            auto desc = JSON::parse (text (tools.call ("describe_track", JSON::parse (R"({"track":"Drums"})"), status)));
            const auto ds = desc["plugins"][0]["drum_sampler"];
            check (ds["pads"].size() == 16 && (int) ds["pads"][0]["note"] == 36 && ds["pads"][0]["note_name"].toString() == "C1"
                       && ds["pads"][0]["drum"].toString() == "kick" && ds["pads"][0]["sample"].toString() == "Kick.wav"
                       && std::abs ((double) ds["pads"][0]["seconds"] - 0.1) < 0.001 && ds["pads"][1]["controls"]["tune"].toString() == "-3 st"
                       && ds["pads"][5]["sample"].isVoid() && ds["limits"].toString().contains ("30 seconds"),
                   "describe_track shows every pad: note, drum name, sample, length and controls");

            r = call (R"({"track":"Drums","action":"save_kit","name":"Band Kit"})");
            const auto kitFile = DrumSampler::kitsFolder().getChildFile ("Band Kit/Band Kit.lathekit");
            check (! (bool) r["isError"] && kitFile.existsAsFile() && kitFile.getSiblingFile ("Kick.wav").existsAsFile(),
                   "save_kit saves the pads (and their samples) as a kit in Lathe's Kits folder");
            r = call (R"({"track":"Drums","action":"load_kit","name":"simple 909"})");
            check (! (bool) r["isError"] && d.currentKit == "Simple 909" && d.sampleOn (0) != nullptr && d.sampleOn (0)->name == "909 Kick"
                       && d.fileOn (0).isAChildOf (e.getAudioDir()) && d.fileOn (7) == File() && d.sampleOn (12) != nullptr
                       && d.sampleOn (0)->seconds() > 0.2 && d.sampleOn (0)->seconds() < 4.0 && near (d.control (1, "tune"), 0.0f),
                   "load_kit loads a starter kit (rendered from Lathe's own Simple 909): " + text (r));
            const auto kick909 = renderSampler (d, { { 0, on (36) } }, 4800);
            float peak = 0.0f;
            for (auto v : kick909.l) peak = jmax (peak, std::abs (v));
            check (peak > 0.3f, "its kick sounds (peak " + String (peak, 2) + ")");
            r = call (R"({"track":"Drums","action":"load_kit","name":"Band Kit"})");
            check (! (bool) r["isError"] && d.sampleOn (0) != nullptr && d.sampleOn (0)->name == "Kick" && near (d.control (1, "tune"), -3.0f)
                       && d.fileOn (6) != File() && d.fileOn (5) == File(),
                   "and loads a saved kit back: samples and controls");
            r = tools.call ("drum_sampler", JSON::parse (R"({"track":"Drums","action":"list_kits"})"), status);
            check (text (r).contains ("Simple 909") && text (r).contains ("Simple 808") && text (r).contains ("Band Kit"), "list_kits");
            r = call (R"({"track":"Drums","action":"load_kit","name":"Nope"})");
            check ((bool) r["isError"] && text (r).contains ("Simple 808"), "an unknown kit is refused, naming the kits");
            auto other = e.addTrack (TrackKind::midi, "Keys");
            r = call (R"({"track":"Keys","action":"load_sample","pad":1,"path":)" + q (kickWav) + "}");
            check ((bool) r["isError"] && text (r).contains ("add_plugin"), "a track without one says how to add it");
            e.removeTrack (other->id);
            Array<int> ids;
            check (tools.channelsTouched ("drum_sampler", JSON::parse (R"({"track":"Drums","action":"clear_pad","pad":1})"), ids) && ids.size() == 1,
                   "the tool changes just its track");
        }
        hooks = {};
    }
    DrumSampler::kitsFolderOverride() = dir.getChildFile ("Kits");
}

/** A Keys Sampler on its own: MIDI at absolute sample positions, in blocks of `block`, at `rate`. */
Played renderKeys (devices::KeysSampler& k, const std::vector<std::pair<int, MidiMessage>>& events, int total, int block = 256,
                   double rate = 48000.0)
{
    k.prepareToPlay (rate, block);
    Played out;
    AudioBuffer<float> buf (2, block);
    for (int at = 0; at < total; at += block)
    {
        MidiBuffer midi;
        for (auto& [pos, m] : events)
            if (pos >= at && pos < at + block)
                midi.addEvent (m, pos - at);
        k.processBlock (buf, midi);
        out.l.insert (out.l.end(), buf.getReadPointer (0), buf.getReadPointer (0) + block);
        out.r.insert (out.r.end(), buf.getReadPointer (1), buf.getReadPointer (1) + block);
    }
    out.l.resize ((size_t) total);
    out.r.resize ((size_t) total);
    return out;
}

/** The frequency of a stretch of a signal, from its rising zero crossings (interpolated). */
double frequencyOf (const std::vector<float>& v, int from, int to, double rate)
{
    double first = -1.0, last = -1.0;
    int crossings = 0;
    for (int i = jmax (1, from); i < jmin (to, (int) v.size()); ++i)
        if (v[(size_t) i - 1] < 0.0f && v[(size_t) i] >= 0.0f)
        {
            const double at = (i - 1) + (double) v[(size_t) i - 1] / ((double) v[(size_t) i - 1] - (double) v[(size_t) i]);
            if (first < 0.0)
                first = at;
            last = at;
            ++crossings;
        }
    return crossings > 1 && last > first ? (crossings - 1) * rate / (last - first) : 0.0;
}

/** How loud one frequency is in a stretch of a signal (its amplitude, by correlation). */
double amplitudeAt (const std::vector<float>& v, int from, int to, double hz, double rate)
{
    double re = 0.0, im = 0.0;
    for (int i = from; i < to; ++i)
    {
        const double ph = MathConstants<double>::twoPi * hz * i / rate;
        re += v[(size_t) i] * std::cos (ph);
        im += v[(size_t) i] * std::sin (ph);
    }
    return 2.0 * std::sqrt (re * re + im * im) / jmax (1, to - from);
}

/** All notes off (a loop jump, Stop) ends notes the way a note-off does: one-shot drum hits play
    on, held notes ring out through their release. All sound off is the one that cuts. */
void allNotesOffTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    using devices::DrumSampler;
    using devices::KeysSampler;
    std::cout << "All notes off: notes finish, all sound off cuts" << std::endl;

    const auto adir = dir.getChildFile ("allnotesoff");
    adir.deleteRecursively();
    adir.createDirectory();
    devices::drumSamplerHooks() = {};
    devices::keysSamplerHooks() = {};

    auto near = [] (float a, float b, float tol = 1.0e-4f) { return std::abs (a - b) <= tol; };
    auto sounding = [] (const std::vector<float>& v, size_t from = 0, size_t to = SIZE_MAX)
    {
        int n = 0;
        for (size_t i = from; i < jmin (to, v.size()); ++i)
            if (std::abs (v[i]) > 1.0e-6f)
                ++n;
        return n;
    };
    auto peak = [] (const std::vector<float>& v, size_t from, size_t to)
    {
        float p = 0.0f;
        for (size_t i = from; i < jmin (to, v.size()); ++i)
            p = jmax (p, std::abs (v[i]));
        return p;
    };
    const auto ano = MidiMessage::allNotesOff (10), aso = MidiMessage::allSoundOff (10);
    auto firstDiff = [] (const std::vector<float>& a, const std::vector<float>& b, size_t from, size_t count)
    {
        for (size_t i = from; i < jmin (from + count, a.size(), b.size()); ++i)
            if (a[i] != b[i])
                return String ((int64) i) + ": " + String (a[i], 6) + " vs " + String (b[i], 6);
        return String ("none");
    };
    const auto openWav = writeSampleWav (adir.getChildFile ("In/Open.wav"), std::vector<float> (48000, 0.25f));
    const auto flatWav = writeSampleWav (adir.getChildFile ("In/Flat.wav"), std::vector<float> (48000, 0.5f));

    // The Drum Sampler: a one-shot pad plays to its end, a gated pad stops.
    {
        DrumSampler d;
        d.loadPad (6, openWav);   // the open hat, one-shot
        auto out = renderSampler (d, { { 0, MidiMessage::noteOn (10, 46, 1.0f) }, { 2400, ano } }, 60000);
        check (near (out.l[8000], 0.25f) && near (out.l[47000], 0.25f) && sounding (out.l, 48100) == 0,
               "Drum Sampler: a one-shot pad plays to its end through all notes off");
        out = renderSampler (d, { { 0, MidiMessage::noteOn (10, 46, 1.0f) }, { 2400, aso } }, 12000);
        check (near (out.l[2000], 0.25f) && sounding (out.l, 2400 + 300) == 0, "...and all sound off stops it within a few ms");
        d.setControl (6, "mode", 1.0f);
        out = renderSampler (d, { { 0, MidiMessage::noteOn (10, 46, 1.0f) }, { 2400, ano } }, 12000);
        check (near (out.l[2000], 0.25f) && sounding (out.l, 2400 + 600) == 0, "a gated pad stops at all notes off, as at its note-off");
    }

    // The Keys Sampler: notes go into their release, the pedal doesn't hold them.
    {
        KeysSampler k;
        k.loadSample (flatWav);
        k.setControl ("attack", 0.0f);
        k.setControl ("sustain", 1.0f);
        k.setControl ("release", 200.0f);
        auto out = renderKeys (k, { { 0, MidiMessage::noteOn (1, 60, 1.0f) }, { 4800, MidiMessage::allNotesOff (1) } }, 48000);
        const float held = peak (out.l, 4000, 4800);
        check (held > 0.1f && peak (out.l, 4800 + 2400, 4800 + 2600) > held * 0.05f && peak (out.l, 4800 + 2400, 4800 + 2600) < held
                   && peak (out.l, 4800 + 24000, 48000) < held * 0.001f,
               "Keys Sampler: all notes off lets the note ring out through its release, not cut it");
        out = renderKeys (k, { { 0, MidiMessage::noteOn (1, 60, 1.0f) }, { 100, MidiMessage::controllerEvent (1, 64, 127) },
                               { 4800, MidiMessage::allNotesOff (1) } }, 48000);
        check (peak (out.l, 4800 + 24000, 48000) < held * 0.001f, "...and the sustain pedal doesn't keep it going");
        out = renderKeys (k, { { 0, MidiMessage::noteOn (1, 60, 1.0f) }, { 4800, MidiMessage::allSoundOff (1) } }, 12000);
        check (sounding (out.l, 4800 + 300) == 0, "all sound off cuts it within a few ms");
    }

    // The synths: the same, through their own envelopes.
    for (const char* id : { "poly", "bass" })
    {
        const auto* info = [id] { for (auto& i : devices::all()) if (i.id == id) return &i; return (const devices::Info*) nullptr; }();
        auto render = [&] (const MidiMessage& end)
        {
            auto inst = devices::create (devices::describe (*info));
            if (auto* dev = dynamic_cast<devices::Device*> (inst.get()))
            {
                dev->set ("release", 100.0f);    // a short release, so it's over well inside the render
                if (String (id) == "poly")
                    dev->set ("chorus", 0.0f);   // the chorus's own 50 ms echo isn't a note
            }
            inst->prepareToPlay (48000.0, 256);
            std::vector<float> l;
            AudioBuffer<float> buf (2, 256);
            for (int at = 0; at < 48000; at += 256)
            {
                MidiBuffer midi;
                if (at == 0)    midi.addEvent (MidiMessage::noteOn (1, 48, 1.0f), 0);
                if (at == 9728) midi.addEvent (end, 0);
                buf.clear();
                inst->processBlock (buf, midi);
                l.insert (l.end(), buf.getReadPointer (0), buf.getReadPointer (0) + 256);
            }
            return l;
        };
        const auto rel = render (MidiMessage::allNotesOff (1)), cut = render (MidiMessage::allSoundOff (1));
        const float before = peak (rel, 8000, 9728);
        check (before > 0.01f && peak (rel, 9728 + 240, 9728 + 1200) > before * 0.05f && peak (cut, 9728 + 240, 48000) < before * 0.001f
                   && peak (rel, 40000, 48000) < before * 0.01f,
               String (info->name) + ": all notes off releases the note (" + String (peak (rel, 9728 + 240, 9728 + 1200) / before, 2)
                   + " of its level 5 ms on), all sound off cuts it, and it dies away (cut " + String (peak (cut, 9728 + 240, 48000) / before, 4)
                   + ", end " + String (peak (rel, 40000, 48000) / before, 4) + ")");
    }

    // In a song: a hit just before the loop end plays on after the jump, exactly as without the loop.
    {
        Edit e;
        e.tempo = 120.0;   // a beat is 24000 samples
        const auto* info = [] { for (auto& i : devices::all()) if (i.id == "drumsampler") return &i; return (const devices::Info*) nullptr; }();
        auto t = e.addTrack (TrackKind::midi, "Drums");
        auto slot = std::make_shared<PluginSlot>();
        slot->description = devices::describe (*info);
        slot->instance = devices::create (slot->description);
        t->plugins.push_back (slot);
        auto* d = dynamic_cast<DrumSampler*> (slot->instance.get());
        check (d != nullptr && d->loadPad (6, openWav).isEmpty(), "a song with a Drum Sampler");
        Clip c;
        c.id = e.newId();
        c.kind = ClipKind::midi;
        c.start = 0.0;
        c.length = 4.0;
        c.notes.push_back ({ 46, 3.5, 0.25, 1.0f });   // at 84000: the hat rings for a second, past the loop end at 96000
        t->clips.push_back (c);

        const int total = 150016;
        const auto plain = renderLive (host, pool, props, e, 256, total, 1);
        e.loopEnabled = true;
        e.loopStart = 0.0;
        e.loopEnd = 4.0;
        const auto looped = renderLive (host, pool, props, e, 256, total, 1);
        const auto looped4 = renderLive (host, pool, props, e, 64, total, 4);
        check (peak (plain.l, 100000, 130000) > 0.05f && firstDiff (looped.l, plain.l, 84000, 48000) == "none" && firstDiff (looped.r, plain.r, 84000, 48000) == "none",
               "a one-shot hit just before the loop end plays on after the jump, sample for sample as without the loop (first difference " + firstDiff (looped.l, plain.l, 84000, 48000) + ")");
        check (sameSamples (looped.l, looped4.l) && sameSamples (looped.r, looped4.r), "the same in blocks of 64 on four cores");
        check (sounding (looped.l, 133000, 150016) == 0, "and nothing hangs on after it");

        e.loopEnabled = false;
        const auto stopped = renderLive (host, pool, props, e, 256, total, 1,
                                         [] (Engine& eng, int64 done) { if (done == 90112) eng.stop(); });
        check (firstDiff (stopped.l, plain.l, 84000, 48000) == "none" && firstDiff (stopped.r, plain.r, 84000, 48000) == "none", "Stop lets a one-shot hit finish (first difference " + firstDiff (stopped.l, plain.l, 84000, 48000) + ")");
        check (sounding (stopped.l, 133000, 150016) == 0, "and plays nothing more");
    }

    // A synth note held across the loop end goes into its release at the jump, and ends.
    {
        Edit e;
        e.tempo = 120.0;
        const auto* info = [] { for (auto& i : devices::all()) if (i.id == "poly") return &i; return (const devices::Info*) nullptr; }();
        auto t = e.addTrack (TrackKind::midi, "Pad");
        auto slot = std::make_shared<PluginSlot>();
        slot->description = devices::describe (*info);
        slot->instance = devices::create (slot->description);
        if (auto* dev = dynamic_cast<devices::Device*> (slot->instance.get()))
        {
            dev->set ("release", 100.0f);
            dev->set ("chorus", 0.0f);
        }
        t->plugins.push_back (slot);
        Clip c;
        c.id = e.newId();
        c.kind = ClipKind::midi;
        c.start = 0.0;
        c.length = 8.0;
        c.notes.push_back ({ 48, 3.0, 3.0, 1.0f });   // beats 3 to 6, past the loop end at 4
        t->clips.push_back (c);
        e.loopEnabled = true;
        e.loopStart = 0.0;
        e.loopEnd = 4.0;
        // In blocks of 256 the loop end (96000) falls right at the end of a block, where its notes
        // off used to be lost and the note hung; in blocks of 997 it falls inside one.
        for (const int block : { 256, 997 })
        {
            const auto out = renderLive (host, pool, props, e, block, 168000, 1);
            const float held = peak (out.l, 90000, 96000);
            check (held > 0.01f && peak (out.l, 96000 + 240, 96000 + 1200) > held * 0.05f && peak (out.l, 150000, 168000) < held * 0.001f,
                   "blocks of " + String (block) + ": a synth note held across the loop end releases at the jump ("
                       + String (peak (out.l, 96000 + 240, 96000 + 1200) / held, 2) + " of its level 5 ms on) and doesn't hang ("
                       + String (peak (out.l, 150000, 168000) / held, 4) + " a second later)");
        }
    }
}

/** The playhead drawn between audio blocks (Engine::getDisplayPlayheadBeats). */
void playheadClockTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    std::cout << "The playhead glides between audio blocks" << std::endl;
    Edit e;
    e.tempo = 120.0;   // a beat is 24000 samples at 48 kHz
    e.addTrack (TrackKind::midi, "Synth");
    Engine eng (host, pool, props);
    eng.setProcessingThreads (1);
    eng.setEdit (&e);
    const int block = 4800;   // 100 ms: long enough to see where it is inside one
    FakeDevice dev (2, 2, 0, 0, block);
    eng.audioDeviceAboutToStart (&dev);
    eng.rebuild();
    AudioBuffer<float> outs (2, block);
    auto run = [&] { eng.audioDeviceIOCallbackWithContext (nullptr, 0, outs.getArrayOfWritePointers(), 2, block, {}); };

    check (std::abs (eng.getDisplayPlayheadBeats() - eng.getPlayheadBeats()) < 1.0e-9, "stopped: it's where the playhead is");
    e.insertMarker = 0.0;
    eng.play();
    for (int i = 0; i < 4; ++i)
        run();   // 19200 samples: 0.8 beats
    const double end = eng.getPlayheadBeats(), blockBeats = block / 24000.0;
    const double justAfter = eng.getDisplayPlayheadBeats();
    check (justAfter <= end + 1.0e-9 && justAfter >= end - blockBeats - 1.0e-9,
           "straight after a block it's drawn up to a block behind, as the sound is (" + String (justAfter, 3) + " of " + String (end, 3) + ")");
    Thread::sleep (50);
    const double later = eng.getDisplayPlayheadBeats();
    check (later > justAfter + blockBeats * 0.3 && later <= end + blockBeats * 0.5 + 1.0e-9,
           "half a block later it has moved on with the clock, between blocks (" + String (justAfter, 3) + " -> " + String (later, 3) + ")");
    Thread::sleep (200);
    check (eng.getDisplayPlayheadBeats() <= end + blockBeats * 0.5 + 1.0e-9, "with no block coming it runs on half a block at most");

    // Looping: just after the jump back, it's drawn at the end of the loop, not before its start.
    eng.stop();
    e.loopEnabled = true;
    e.loopStart = 1.0;
    e.loopEnd = 1.6;   // 38400: the end of the 8th block
    eng.rebuild();
    e.insertMarker = 1.0;
    eng.play();
    run();
    run();   // 1.0 -> 1.4
    run();   // to 1.6, jumping back to 1.0
    const double wrapped = eng.getDisplayPlayheadBeats();
    check (std::abs (eng.getPlayheadBeats() - 1.0) < 1.0e-9 && wrapped >= 1.6 - blockBeats - 1.0e-9 && wrapped <= 1.6 + 1.0e-9,
           "just after a loop jump it's still drawn at the loop's end (" + String (wrapped, 3) + ")");
    eng.seekTo (3.0);
    check (std::abs (eng.getDisplayPlayheadBeats() - 3.0) < 1.0e-9, "a seek shows straight away");
    eng.stop();
    eng.audioDeviceStopped();
    eng.setEdit (nullptr);
}

void keysSamplerTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    using devices::KeysSampler;
    namespace keys = devices::keys;
    std::cout << "Keys Sampler" << std::endl;

    const auto kdir = dir.getChildFile ("keys");
    kdir.deleteRecursively();
    kdir.createDirectory();
    auto& hooks = devices::keysSamplerHooks();
    hooks = {};

    auto near = [] (float a, float b, float tol = 1.0e-4f) { return std::abs (a - b) <= tol; };
    auto sounding = [] (const std::vector<float>& v, size_t from = 0)
    {
        int n = 0;
        for (size_t i = from; i < v.size(); ++i)
            if (std::abs (v[i]) > 1.0e-6f)
                ++n;
        return n;
    };
    auto sine = [] (double hz, double rate, int n, float amp = 0.5f)
    {
        std::vector<float> v ((size_t) n);
        for (int i = 0; i < n; ++i)
            v[(size_t) i] = amp * (float) std::sin (MathConstants<double>::twoPi * hz * i / rate);
        return v;
    };
    auto rms = [] (const std::vector<float>& v, int from, int to)
    {
        double s = 0.0;
        for (int i = from; i < to; ++i)
            s += (double) v[(size_t) i] * v[(size_t) i];
        return std::sqrt (s / jmax (1, to - from));
    };
    auto biggestStep = [] (const std::vector<float>& v, int from, int to)
    {
        float most = 0.0f;
        for (int i = from + 1; i < to; ++i)
            most = jmax (most, std::abs (v[(size_t) i] - v[(size_t) i - 1]));
        return most;
    };
    auto cents = [] (double f, double expected) { return 1200.0 * std::log2 (f / expected); };
    auto on = [] (int note, float vel = 1.0f) { return MidiMessage::noteOn (1, note, vel); };
    auto off = [] (int note) { return MidiMessage::noteOff (1, note); };

    const auto a220 = writeSampleWav (kdir.getChildFile ("In/A220.wav"), sine (220.0, 44100.0, 44100 * 3), nullptr, 44100.0);
    const auto c3 = writeSampleWav (kdir.getChildFile ("In/Middle C.wav"), sine (261.6256, 48000.0, 48000 * 2));
    const auto loop500 = writeSampleWav (kdir.getChildFile ("In/Loop500.wav"), sine (500.0, 48000.0, 24000));
    const auto tone375 = writeSampleWav (kdir.getChildFile ("In/Tone375.wav"), sine (375.0, 48000.0, 48000));
    const auto tone4k = writeSampleWav (kdir.getChildFile ("In/Tone4k.wav"), sine (4000.0, 48000.0, 48000));
    const auto dcWav = writeSampleWav (kdir.getChildFile ("In/Flat.wav"), std::vector<float> (48000, 0.5f));
    std::vector<float> noise (48000);
    {
        Random rng (3);
        for (auto& x : noise)
            x = 0.4f * (rng.nextFloat() * 2.0f - 1.0f);
    }
    const auto noiseWav = writeSampleWav (kdir.getChildFile ("In/Noise.wav"), noise);

    // It's one of Lathe's instruments, and reads notes as the piano roll names them.
    {
        const auto* info = [] { for (auto& i : devices::all()) if (i.id == "keyssampler") return &i; return (const devices::Info*) nullptr; }();
        check (info != nullptr && info->kind == devices::Kind::instrument && info->name == "Keys Sampler",
               "Keys Sampler is one of Lathe's built-in instruments");
        check (keys::noteFrom ("C3") == 60 && keys::noteFrom ("a2") == 57 && keys::noteFrom ("F#3") == 66 && keys::noteFrom ("F#4") == 78 && keys::noteFrom ("Bb1") == 46
                   && keys::noteFrom ("C-2") == 0 && keys::noteFrom ("G8") == 127 && keys::noteFrom ("60") == 60 && keys::noteFrom ("H3") < 0
                   && keys::noteFrom ("C9") < 0 && keys::noteFrom ("") < 0 && keys::noteName (60) == "C3",
               "notes by name, C3 = middle C (60)");
    }

    std::cout << "Keys Sampler: the root" << std::endl;
    {
        KeysSampler k;
        check (k.loadSample (a220).isEmpty() && roundToInt (k.control ("root")) == 57 && k.rootGuess.note == 57 && std::abs (k.rootGuess.cents) < 3.0f,
               "a 220 Hz tone's root is guessed as A2 (" + keys::noteName (roundToInt (k.control ("root"))) + ")");
        check (k.rootGuessText().startsWith ("Root A2, guessed from its pitch"), "and it says so: " + k.rootGuessText());
        check (k.loadSample (c3).isEmpty() && roundToInt (k.control ("root")) == 60, "middle C's is C3");
        check (k.loadSample (noiseWav).isEmpty() && k.rootGuess.note < 0 && roundToInt (k.control ("root")) == 60
                   && k.rootGuessText().contains ("couldn't hear one clear pitch"),
               "noise has no root to guess: it starts at C3, and says why: " + k.rootGuessText());
        k.setControl ("root", 50.0f);
        check (k.loadSample (c3).isEmpty() && k.guessRootAgain() && roundToInt (k.control ("root")) == 60, "the root can be guessed again");
    }

    std::cout << "Keys Sampler: in tune" << std::endl;
    {
        KeysSampler k;
        k.loadSample (a220);   // root A2, 44.1 kHz
        k.setControl ("attack", 0.0f);
        for (const double rate : { 44100.0, 48000.0 })
        {
            double worst = 0.0;
            String where;
            for (const int note : { 33, 45, 52, 57, 60, 69, 76, 81 })
            {
                const auto out = renderKeys (k, { { 0, on (note) } }, (int) (rate * 0.7), 256, rate);
                const double expected = 220.0 * std::pow (2.0, (note - 57) / 12.0);
                const double c = std::abs (cents (frequencyOf (out.l, (int) (rate * 0.05), (int) (rate * 0.6), rate), expected));
                if (c > worst)
                {
                    worst = c;
                    where = keys::noteName (note);
                }
            }
            check (worst < 0.5, "every note is in tune from A0 to A5 at " + String (rate / 1000.0, 1) + " kHz (worst "
                                    + String (worst, 3) + " cents, " + where + ")");
        }
        k.setControl ("tune", 12.0f);
        k.setControl ("fine", 50.0f);
        auto out = renderKeys (k, { { 0, on (57) } }, 30000);
        check (std::abs (cents (frequencyOf (out.l, 2400, 28000, 48000.0), 440.0 * std::pow (2.0, 50.0 / 1200.0))) < 0.5,
               "tune +12 and fine +50 move every note an octave and a quarter tone up");
        k.setControl ("tune", 0.0f);
        k.setControl ("fine", 0.0f);

        k.setControl ("low", 48.0f);
        k.setControl ("high", 72.0f);
        check (sounding (renderKeys (k, { { 0, on (47) } }, 4800).l) == 0 && sounding (renderKeys (k, { { 0, on (48) } }, 4800).l) > 4000
                   && sounding (renderKeys (k, { { 0, on (72) } }, 4800).l) > 4000 && sounding (renderKeys (k, { { 0, on (73) } }, 4800).l) == 0,
               "it plays just the keys in its range (C2 to C4 here)");
        k.setControl ("low", 0.0f);
        k.setControl ("high", 127.0f);
    }

    std::cout << "Keys Sampler: the loop" << std::endl;
    {
        KeysSampler k;
        k.loadSample (loop500);   // half a second of 500 Hz: 96 samples a cycle
        k.setControl ("root", 71.0f);
        k.setControl ("attack", 0.0f);
        const int total = 48000 * 3;
        auto out = renderKeys (k, { { 0, on (71) } }, total);
        check (sounding (out.l, 25000) == 0, "without the loop, a held note stops at the end of the sample");
        k.setControl ("loop", 1.0f);
        k.setControl ("loopstart", 0.2f);   // 4800: 50 cycles in
        k.setControl ("loopend", 0.8f);     // 19200
        out = renderKeys (k, { { 0, on (71) } }, total);
        const float smoothest = 0.5f * (float) (MathConstants<double>::twoPi * 500.0 / 48000.0) * 1.02f;
        check (std::abs (rms (out.l, 120000, 140000) - 0.5 / std::sqrt (2.0)) < 0.01 && biggestStep (out.l, 100, total) <= smoothest,
               "with a loop on whole cycles, a held note holds for as long as it's held, seamlessly (rms "
                   + String (rms (out.l, 120000, 140000), 3) + ", biggest step " + String (biggestStep (out.l, 100, total), 4) + ")");
        // A loop that doesn't meet itself: the crossfade smooths the jump.
        k.setControl ("loopstart", 0.2013f);
        k.setControl ("loopend", 0.7987f);
        out = renderKeys (k, { { 0, on (71) } }, total);
        const float clicky = biggestStep (out.l, 100, total);
        k.setControl ("xfade", 0.3f);
        out = renderKeys (k, { { 0, on (71) } }, total);
        const float faded = biggestStep (out.l, 100, total);
        check (clicky > 0.2f && faded < 0.05f && rms (out.l, 120000, 140000) > 0.2,
               "a loop that doesn't meet itself clicks (" + String (clicky, 3) + "); with a crossfade it doesn't (" + String (faded, 3) + ")");
        out = renderKeys (k, { { 0, on (71) }, { 48000, off (71) } }, total);
        check (sounding (out.l, 48000 + 48000 * 3 / 10) == 0 && rms (out.l, 40000, 47000) > 0.2, "letting go ends the loop with the release");
    }

    std::cout << "Keys Sampler: envelopes" << std::endl;
    {
        KeysSampler k;
        k.loadSample (dcWav);   // a flat 0.5: the envelope is what comes out
        check (roundToInt (k.control ("root")) == 60, "no pitch to hear: the root is C3");
        k.setControl ("attack", 0.0f);
        k.setControl ("release", 100.0f);
        auto out = renderKeys (k, { { 0, on (60) }, { 4800, off (60) } }, 24000);
        check (near (out.l[100], 0.5f) && near (out.l[4799], 0.5f) && out.l[4800 + 4790] < 0.5f * 0.0015f && out.l[4800 + 4790] > 0.0f
                   && sounding (out.l, 4800 + 7000) == 0,
               "held at full level, then the release fades it (-60 dB at 100 ms) and the note ends");
        k.setControl ("attack", 50.0f);
        out = renderKeys (k, { { 0, on (60) } }, 6000);
        check (near (out.l[1200], 0.25f, 0.002f) && near (out.l[3000], 0.5f), "attack fades it in");
        k.setControl ("attack", 0.0f);
        k.setControl ("decay", 100.0f);
        k.setControl ("sustain", 0.5f);
        out = renderKeys (k, { { 0, on (60) } }, 20000);
        check (out.l[10] > 0.49f && near (out.l[4800], 0.25f, 0.001f) && near (out.l[19000], 0.25f), "decay falls to the sustain level and holds there");
        k.setControl ("sustain", 0.0f);
        k.setControl ("decay", 50.0f);
        out = renderKeys (k, { { 0, on (60) } }, 20000);
        check (sounding (out.l, 6000) == 0, "with no sustain, a held note ends once it has decayed (a pluck)");
        k.setControl ("sustain", 1.0f);
        out = renderKeys (k, { { 0, on (60, 0.5f) } }, 2000);
        check (near (out.l[500], 0.5f * std::pow (64.0f / 127.0f, 1.5f), 1.0e-3f), "velocity scales the level");
        k.setControl ("velocity", 0.0f);
        out = renderKeys (k, { { 0, on (60, 0.2f) } }, 2000);
        check (near (out.l[500], 0.5f), "with velocity at 0%, every note plays at the same level");
        k.setControl ("velocity", 1.0f);
        out = renderKeys (k, { { 0, MidiMessage::controllerEvent (1, 64, 127) }, { 0, on (60) }, { 2400, off (60) },
                               { 12000, MidiMessage::controllerEvent (1, 64, 0) } }, 24000);
        check (near (out.l[11000], 0.5f) && sounding (out.l, 12000 + 7000) == 0, "the sustain pedal holds notes until it comes up");
        k.setControl ("level", -6.0206f);
        out = renderKeys (k, { { 0, on (60) } }, 2000);
        check (near (out.l[1500], 0.25f, 1.0e-3f), "the output level");
        k.setControl ("level", 0.0f);

        k.loadSample (tone4k);
        k.setControl ("root", 60.0f);
        auto peak = [] (const std::vector<float>& v) { float p = 0.0f; for (int i = 6000; i < 20000; ++i) p = jmax (p, std::abs (v[(size_t) i])); return p; };
        out = renderKeys (k, { { 0, on (60) } }, 24000);
        const float open = peak (out.l);
        k.setControl ("cutoff", 250.0f);
        out = renderKeys (k, { { 0, on (60) } }, 24000);
        const float shut = peak (out.l);
        k.setControl ("fenv", 1.0f);
        k.setControl ("fattack", 0.0f);
        k.setControl ("fsustain", 1.0f);
        out = renderKeys (k, { { 0, on (60) } }, 24000);
        const float opened = peak (out.l);
        k.setControl ("cutoff", 16000.0f);
        k.setControl ("fenv", -1.0f);
        out = renderKeys (k, { { 0, on (60) } }, 24000);
        const float closed = peak (out.l);
        check (open > 0.45f && shut < 0.01f && opened > 0.4f && closed < 0.01f,
               "the filter: open passes 4 kHz, 250 Hz shuts it, its envelope opens it six octaves (or shuts it from above) ("
                   + String (open, 3) + ", " + String (shut, 4) + ", " + String (opened, 3) + ", " + String (closed, 4) + ")");
    }

    std::cout << "Keys Sampler: glide and mono" << std::endl;
    {
        KeysSampler k;
        k.loadSample (tone375);   // 128 samples a cycle
        k.setControl ("root", 66.0f);
        k.setControl ("attack", 0.0f);
        k.setControl ("loop", 1.0f);
        k.setControl ("loopstart", 0.256f);   // 12288: whole cycles
        k.setControl ("loopend", 0.768f);
        const std::vector<std::pair<int, MidiMessage>> legato { { 0, on (66) }, { 24000, on (78) }, { 48000, off (78) }, { 72000, off (66) } };
        auto out = renderKeys (k, legato, 80000);
        check (amplitudeAt (out.l, 30000, 46000, 375.0, 48000.0) > 0.4 && amplitudeAt (out.l, 30000, 46000, 750.0, 48000.0) > 0.4,
               "Poly: a second note plays with the first");
        k.setControl ("voices", 1.0f);
        out = renderKeys (k, legato, 80000);
        check (amplitudeAt (out.l, 30000, 46000, 375.0, 48000.0) < 0.01 && std::abs (cents (frequencyOf (out.l, 30000, 46000, 48000.0), 750.0)) < 1.0
                   && std::abs (cents (frequencyOf (out.l, 52000, 70000, 48000.0), 375.0)) < 1.0 && rms (out.l, 20000, 70000) > 0.34,
               "Mono: one note at a time, legato (no new attack), and back to the note still held");
        k.setControl ("glide", 100.0f);
        out = renderKeys (k, legato, 80000);
        const double mid = frequencyOf (out.l, 24000 + 2400 - 300, 24000 + 2400 + 300, 48000.0);
        check (std::abs (cents (mid, 375.0 * std::sqrt (2.0))) < 40.0 && std::abs (cents (frequencyOf (out.l, 32000, 46000, 48000.0), 750.0)) < 1.0,
               "glide slides from one note to the next: halfway there at half the time (" + String (mid, 1) + " Hz)");
        k.setControl ("voices", 0.0f);
        out = renderKeys (k, legato, 80000);
        check (amplitudeAt (out.l, 24000 + 2000, 24000 + 2800, 375.0, 48000.0) > 0.4, "glide is for Mono: Poly plays each note where it is");
        check (! k.isControlActive ("glide"), "and the panel greys Glide out in Poly");

        // The same in any size of block: chords, mono lines and the pedal, blocks of 256 and of 61.
        k.setControl ("voices", 0.0f);
        k.setControl ("fenv", 0.4f);
        k.setControl ("cutoff", 3000.0f);
        k.setControl ("resonance", 0.3f);
        k.setControl ("release", 300.0f);
        std::vector<std::pair<int, MidiMessage>> pattern;
        for (int i = 0; i < 24; ++i)
        {
            pattern.push_back ({ i * 1700, on (48 + (i * 5) % 24, 0.3f + 0.025f * (float) i) });
            pattern.push_back ({ i * 1700 + 1200 + (i % 3) * 300, off (48 + (i * 5) % 24) });
            if (i % 8 == 3) pattern.push_back ({ i * 1700 + 100, MidiMessage::controllerEvent (1, 64, 127) });
            if (i % 8 == 6) pattern.push_back ({ i * 1700 + 100, MidiMessage::controllerEvent (1, 64, 0) });
        }
        auto a = renderKeys (k, pattern, 48000, 256), b = renderKeys (k, pattern, 48000, 61);
        check (sounding (a.l) > 30000 && sameSamples (a.l, b.l) && sameSamples (a.r, b.r), "it plays the same in any size of block (Poly)");
        k.setControl ("voices", 1.0f);
        k.setControl ("glide", 60.0f);
        a = renderKeys (k, pattern, 48000, 256);
        b = renderKeys (k, pattern, 48000, 61);
        check (sounding (a.l) > 30000 && sameSamples (a.l, b.l) && sameSamples (a.r, b.r), "and in Mono, with glide");
    }

    std::cout << "Keys Sampler: the cap" << std::endl;
    {
        check (keys::kLimits.maxSeconds == 60.0 && keys::kLimits.maxBytes == 50000000, "its cap is its own: 60 seconds or 50 MB");
        KeysSampler k;
        const auto longWav = writeSampleWav (kdir.getChildFile ("In/Long take.wav"), std::vector<float> ((size_t) 48000 * 134, 0.1f));
        const auto why = k.loadSample (longWav);
        check (why == "The Keys Sampler takes samples up to 60 seconds (this one is 2:14). Trim it first, or put it on an audio track."
                   && k.file() == File(), "it refuses a sample over 60 seconds, and says why: " + why);
        longWav.deleteFile();
        const auto sixty = writeSampleWav (kdir.getChildFile ("In/Sixty.wav"), std::vector<float> ((size_t) 48000 * 60, 0.1f));
        check (k.loadSample (sixty).isEmpty(), "60 seconds exactly is fine (more than a Drum Sampler pad takes)");
        sixty.deleteFile();
        std::vector<float> big ((size_t) (192000 * 40), 0.1f);
        const auto bigWav = writeSampleWav (kdir.getChildFile ("In/Big.wav"), big, &big, 192000.0, 32);
        big = {};
        const auto why2 = k.loadSample (bigWav);
        check (why2.startsWith ("The Keys Sampler takes samples up to 50 MB (this one is 61 MB)") && k.file().getFileName() == "Sixty.wav",
               "and one over 50 MB: " + why2);
        bigWav.deleteFile();
        check (k.loadSample (kdir.getChildFile ("In/nothing.wav")).isNotEmpty() && k.loadSample (dir.getChildFile ("test.settings")).contains ("isn't an audio file"),
               "a missing file or one that isn't audio is refused");
    }

    std::cout << "Keys Sampler: in a song" << std::endl;
    {
        const auto songDir = kdir.getChildFile ("Song");
        Edit e;
        e.projectFile = songDir.getChildFile ("Song.lathe");
        e.workDir = songDir;
        e.sampleRate = 48000.0;
        e.tempo = 120.0;
        hooks.importSample = [&pool, &e] (const File& f, String& error)
        {
            e.ensureWorkDir();
            return pool.importOnce (f, e.getAudioDir(), 48000.0, error);
        };
        hooks.edited = [&e] (KeysSampler&, const String& label)
        {
            e.labelNextStep (label, false);
            e.touched();
        };
        Engine eng (host, pool, props);
        const auto* info = [] { for (auto& i : devices::all()) if (i.id == "keyssampler") return &i; return (const devices::Info*) nullptr; }();
        String err;
        auto slot = eng.makeSlot (devices::describe (*info), {}, err);
        auto t = e.addTrack (TrackKind::midi, "Keys");
        t->plugins.push_back (slot);
        auto* kp = dynamic_cast<KeysSampler*> (slot->instance.get());
        check (kp != nullptr, "the engine makes a Keys Sampler from its description");
        auto& k = *kp;
        e.commitUndoStep();
        e.clearUndo();

        check (k.loadSample (tone375).isEmpty() && k.file() == e.getAudioDir().getChildFile ("Tone375.wav") && k.file().hasIdenticalContentTo (tone375),
               "its sample is copied into the project's Audio folder, like an imported clip");
        k.edited ("Keys Sampler: Tone375.wav");
        e.commitUndoStep();
        k.loadSample (a220);
        k.edited ("Keys Sampler: A220.wav");
        e.commitUndoStep();
        check (e.getDoneSteps().size() == 2 && e.getDoneSteps()[0].label == "Keys Sampler: Tone375.wav", "loading a sample is an undo step");
        e.undo();
        check (k.file().getFileName() == "Tone375.wav" && k.sample() != nullptr && k.sample()->name == "Tone375", "undo puts the last sample back");
        e.redo();
        check (k.file().getFileName() == "A220.wav" && roundToInt (k.control ("root")) == 57, "redo the new one (and its root)");
        {
            auto* p = k.state.getParameter ("release");
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 (900.0f));
            p->endChangeGesture();
            e.commitUndoStep();
            check (e.getDoneSteps().back().label.startsWith ("Keys Sampler: Release"), "letting go of a knob is an undo step: " + e.getDoneSteps().back().label);
            e.undo();
            check (std::abs (k.control ("release") - 200.0f) < 0.5f, "undo puts the knob back");
            e.redo();
            check (std::abs (k.control ("release") - 900.0f) < 0.5f, "and redo");
            k.setCurrentProgram (2);   // Pad
            e.commitUndoStep();
            check (e.getDoneSteps().back().label == "Keys Sampler: Pad preset" && std::abs (k.control ("attack") - 650.0f) < 0.5f
                       && roundToInt (k.control ("root")) == 57, "a preset is an undo step, and leaves the root alone");
            e.undo();
            check (std::abs (k.control ("attack") - 1.0f) < 0.01f, "undo takes it off");
            const int depth = e.getUndoDepth();
            k.state.getRawParameterValue ("cutoff")->store (500.0f);   // what automation does while it plays
            e.commitUndoStep();
            check (e.getUndoDepth() == depth, "automation moving a knob isn't an undo step");
            k.state.getRawParameterValue ("cutoff")->store (20000.0f);
        }
        k.setControl ("loop", 1.0f);
        k.setControl ("loopstart", 0.3f);
        k.setControl ("loopend", 0.7f);
        k.setControl ("xfade", 0.2f);
        k.setControl ("fenv", 0.3f);
        k.setControl ("cutoff", 4000.0f);

        // Chords, live (two block sizes, one and four cores) and offline: the same samples.
        Clip c;
        c.id = e.newId();
        c.kind = ClipKind::midi;
        c.start = 0.0;
        c.length = 8.0;
        for (int i = 0; i < 8; ++i)
            for (const int n : { 45, 52, 57, 61 })
                c.notes.push_back ({ n + (i % 3) * 2, i * 1.0, 0.75, 0.5f + 0.05f * (float) i });
        t->clips.push_back (c);
        auto* cutoff = k.state.getParameter ("cutoff");
        auto& lane = e.laneFor (*t, Edit::parameterTarget (*slot, *cutoff));
        automation::addPoint (lane, { 0.0, 0.9f });
        automation::addPoint (lane, { 8.0, 0.3f });
        e.automationChanged();
        const int total = 24000 * 8;
        const auto a = renderLive (host, pool, props, e, 256, total, 1);
        const auto b = renderLive (host, pool, props, e, 64, total, 4);
        const auto m = renderMix (host, pool, props, e, 512, 0.0, 8.0);
        check (sounding (a.l) > 100000 && sameSamples (a.l, b.l) && sameSamples (a.r, b.r),
               "chords play the same, sample for sample, in blocks of 256 on one core and of 64 on four (with an automation lane on Cutoff)");
        check (sameSamples (a.l, m.l) && sameSamples (a.r, m.r), "and offline (export) the same");

        // Saving: the sample by its place in the project, like a clip's audio.
        const auto json = JSON::toString (e.toVar (false));
        const auto samples = JSON::parse (json)["tracks"][0]["plugins"][0]["samples"];
        check (samples.size() == 1 && samples[0]["file"].toString() == "Audio/A220.wav" && ! json.contains (songDir.getFullPathName())
                   && ! json.contains (kdir.getFullPathName()),
               "the project keeps the sample relative to its folder (no full paths)");
        k.setControl ("low", 40.0f);
        auto factory = [&eng] (const PluginDescription& desc, const MemoryBlock& state, bool separate)
        {
            String error;
            return eng.makeSlot (desc, state, error, separate);
        };
        {
            const auto moved = kdir.getChildFile ("Moved");
            songDir.copyDirectoryTo (moved);
            Edit back;
            back.workDir = moved;
            back.loadFrom (JSON::parse (JSON::toString (e.toVar (false))), moved, factory);
            auto* k2 = back.tracks.empty() || back.tracks[0]->plugins.empty() ? nullptr : dynamic_cast<KeysSampler*> (back.tracks[0]->plugins[0]->instance.get());
            check (k2 != nullptr && k2->file() == moved.getChildFile ("Audio/A220.wav") && k2->sample() != nullptr
                       && roundToInt (k2->control ("root")) == 57 && roundToInt (k2->control ("low")) == 40 && k2->control ("loop") >= 0.5f
                       && std::abs (k2->control ("release") - 900.0f) < 0.5f && k2->rootGuess.note == 57,
                   "saved and opened again (in a moved folder): the sample, its root and every control");
            k.reset();
            k2->reset();
            const auto first = renderLive (host, pool, props, e, 256, total, 1);
            const auto second = renderLive (host, pool, props, back, 256, total, 1);
            check (sameSamples (first.l, second.l) && sameSamples (first.r, second.r), "and it plays the same");
            moved.getChildFile ("Audio/A220.wav").deleteFile();
            Edit missing;
            missing.workDir = moved;
            missing.loadFrom (JSON::parse (JSON::toString (back.toVar (false))), moved, factory);
            auto* k3 = dynamic_cast<KeysSampler*> (missing.tracks[0]->plugins[0]->instance.get());
            check (k3->sample() == nullptr && k3->file() == moved.getChildFile ("Audio/A220.wav")
                       && JSON::toString (missing.toVar (false)).contains ("Audio/A220.wav"),
                   "a missing sample is silent but kept, so saving doesn't lose it");
        }
        {
            // Save As copies the project's audio into the new folder; the sample follows its copy.
            KeysSampler s2;
            s2.loadSample (k.file());
            const auto copy = kdir.getChildFile ("Saved As/Audio/A220.wav");
            copy.getParentDirectory().createDirectory();
            k.file().copyFileTo (copy);
            check (s2.audioFiles().size() == 1 && s2.audioFiles()[0] == k.file(), "a Keys Sampler lists the audio it plays (for Save As)");
            s2.relinkAudioFiles ({ { k.file().getFullPathName(), copy } });
            MemoryBlock st;
            s2.getStateInformation (st);
            const auto files = takeStateFiles (st);
            check (s2.file() == copy && s2.sample() != nullptr && files.size() == 1 && File (files[0].path) == copy,
                   "and plays (and saves) the copy after Save As");
        }

        // Lathe Cloud: the sample goes in the push with the clips' audio.
        {
            cloud::LocalStore store (e.projectFile);
            auto snap = cloud::Snapshot::capture (e);
            check (snap.finish (store).wasOk(), "a song with a Keys Sampler can be pushed");
            const auto list = snap.project["tracks"][0]["plugins"][0]["samples"];
            const auto hash = cloud::sha256OfFile (k.file());
            check (list[0]["hash"].toString() == hash && list[0]["file"].toString() == "Audio/A220.wav"
                       && std::any_of (snap.audio.begin(), snap.audio.end(), [&] (const cloud::Snapshot::Audio& x) { return x.file == k.file(); }),
                   "its sample is a content-hashed blob in the push, like a clip's audio");
            const auto rev = cloud::keepWorkingCopy (store, snap, "me", "with keys");
            check (rev.blobs.contains (hash), "the revision keeps the sample");
            check (cloud::requiredAppVersion (snap.project) == "0.23.0" && String (Edit::kKeysSamplerAppVersion) == "0.23.0",
                   "a song with a Keys Sampler needs Lathe 0.23 to push (older ones don't have it)");
            {
                Edit bare;
                auto bt = bare.addTrack (TrackKind::midi, "Empty Keys");
                bt->plugins.push_back (eng.makeSlot (devices::describe (*info), {}, err));
                check (cloud::requiredAppVersion (bare.toVar (false)) == "0.23.0", "even with no sample on it yet");
            }
            Edit other;
            other.workDir = songDir;
            other.loadFrom (JSON::parse (JSON::toString (e.toVar (false))), songDir, factory);
            auto* ok2 = dynamic_cast<KeysSampler*> (other.tracks[0]->plugins[0]->instance.get());
            ok2->loadSample (c3);
            const auto changes = cloud::describeChanges (snap.project, cloud::Snapshot::capture (other).project).joinIntoString (" / ");
            check (changes.contains ("Keys Sampler: sample Middle C") && ! changes.contains ("on pad"),
                   "the change summary names the sample: " + changes);
            ok2->clearSample();
            const auto cleared = cloud::describeChanges (snap.project, cloud::Snapshot::capture (other).project).joinIntoString (" / ");
            check (cleared.contains ("Keys Sampler: sample cleared"), "and says when it's taken off: " + cleared);
            k.file().moveFileTo (k.file().getSiblingFile ("gone.tmp"));
            auto broken = cloud::Snapshot::capture (e);
            check (broken.finish (store).getErrorMessage().contains ("A220.wav"), "a missing sample stops a push, like a missing clip");
            k.file().getSiblingFile ("gone.tmp").moveFileTo (k.file());
        }

        // The assistant: one tool to load, clear, set and read it; describe_track shows it too.
        {
            assistant::Tools tools (e, eng);
            String status;
            auto call = [&] (const String& json) { return tools.call ("keys_sampler", JSON::parse (json), status); };
            auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
            auto q = [] (const File& f) { return JSON::toString (f.getFullPathName()); };
            e.commitUndoStep();
            const int before = e.getUndoDepth();
            auto r = call (R"({"track":"Keys","action":"load_sample","path":)" + q (c3) + "}");
            check (! (bool) r["isError"] && k.file() == e.getAudioDir().getChildFile ("Middle C.wav") && text (r).contains ("Root C3, guessed from its pitch"),
                   "load_sample puts a file on it, copied into the project, and says the root it guessed: " + text (r));
            check (e.getUndoDepth() == before + 1 && e.getDoneSteps().back().byAssistant, "as one undo step, the assistant's");
            r = call (R"({"track":"Keys","action":"set","controls":{"root":"A2","low":"C2","high":"C5","loop":true,"loop_start":"20%","loop_end":0.9,"crossfade":"10%","release":"1.2 s","sustain":0.7,"cutoff":"2 kHz","filter_env":"-50%","filter_decay":400,"tune":-12,"fine":15,"velocity":"50%","glide":50,"voices":"mono","level":"-3 dB"}})");
            check (! (bool) r["isError"] && roundToInt (k.control ("root")) == 57 && roundToInt (k.control ("low")) == 48 && roundToInt (k.control ("high")) == 84
                       && k.control ("loop") >= 0.5f && near (k.control ("loopstart"), 0.2f, 0.001f) && near (k.control ("loopend"), 0.9f, 0.001f)
                       && near (k.control ("xfade"), 0.1f, 0.001f) && std::abs (k.control ("release") - 1200.0f) < 1.0f && near (k.control ("sustain"), 0.7f, 0.001f)
                       && std::abs (k.control ("cutoff") - 2000.0f) < 5.0f && near (k.control ("fenv"), -0.5f, 0.001f) && std::abs (k.control ("fdecay") - 400.0f) < 1.0f
                       && near (k.control ("tune"), -12.0f) && near (k.control ("fine"), 15.0f) && near (k.control ("velocity"), 0.5f, 0.001f)
                       && std::abs (k.control ("glide") - 50.0f) < 0.5f && k.control ("voices") >= 0.5f && near (k.control ("level"), -3.0f, 0.01f),
                   "set sets any control in its own units, the root by name: " + text (r));
            check (e.getUndoDepth() == before + 2, "as one undo step");
            r = call (R"({"track":"Keys","action":"set","controls":{"tune":5,"wobble":3}})");
            check ((bool) r["isError"] && near (k.control ("tune"), -12.0f), "an unknown control changes nothing");
            r = call (R"({"track":"Keys","action":"set","controls":{"root":"H9"}})");
            check ((bool) r["isError"] && text (r).contains ("isn't a note") && roundToInt (k.control ("root")) == 57, "nor a note that isn't one");
            r = call (R"({"track":"Keys","action":"set","controls":{"low":"C6"}})");
            check ((bool) r["isError"] && roundToInt (k.control ("low")) == 48, "nor a key range upside down");
            r = call (R"({"track":"Keys","action":"set","controls":{"root":"guess","cutoff":"open","glide":"off"}})");
            check (! (bool) r["isError"] && roundToInt (k.control ("root")) == 60 && k.control ("cutoff") >= 19999.0f && k.control ("glide") < 0.5f,
                   "root \"guess\" guesses it again; words for the ends: open, off");
            r = call (R"({"track":"Keys","action":"set","preset":"pluck"})");
            check (! (bool) r["isError"] && k.getCurrentProgram() == 3 && near (k.control ("sustain"), 0.0f) && roundToInt (k.control ("root")) == 60,
                   "set takes a preset (the sound, not the root)");
            r = call (R"({"track":"Keys","action":"set","preset":"Nope"})");
            check ((bool) r["isError"] && text (r).contains ("Mono Bass"), "an unknown preset is refused, naming them");

            r = call (R"({"track":"Keys","action":"get"})");
            const auto got = JSON::parse (text (r));
            check (got["sample"].toString() == "Middle C.wav" && got["root"].toString() == "C3 (60)" && got["keys"].toString() == "C2 to C5"
                       && got["controls"]["loop_start"].toString() == "20%" && got["controls"]["voices"].toString() == "Poly"   // Pluck plays chords
                       && got["limits"].toString().contains ("60 seconds"),
                   "get reads it all back: " + text (r).substring (0, 160));
            auto desc = JSON::parse (text (tools.call ("describe_track", JSON::parse (R"({"track":"Keys"})"), status)));
            const auto ks = desc["plugins"][0]["keys_sampler"];
            check (ks["sample"].toString() == "Middle C.wav" && std::abs ((double) ks["seconds"] - 2.0) < 0.001 && ks["controls"]["release"].toString() == "250 ms"
                       && ks["root"].toString() == "C3 (60)", "describe_track shows it");

            const auto longWav = writeSampleWav (kdir.getChildFile ("In/Whole song.wav"), std::vector<float> ((size_t) 48000 * 75, 0.1f));
            r = call (R"({"track":"Keys","action":"load_sample","path":)" + q (longWav) + "}");
            check ((bool) r["isError"] && text (r).contains ("up to 60 seconds (this one is 1:15)") && k.file().getFileName() == "Middle C.wav"
                       && ! e.getAudioDir().getChildFile ("Whole song.wav").exists(),
                   "the cap applies to the assistant too: " + text (r));
            longWav.deleteFile();
            r = call (R"({"track":"Keys","action":"clear"})");
            check (! (bool) r["isError"] && k.file() == File() && k.sample() == nullptr, "clear takes the sample off");
            e.undo();
            check (k.file().getFileName() == "Middle C.wav" && k.sample() != nullptr, "and undo puts it back");
            r = call (R"({"track":"Keys","action":"wiggle"})");
            check ((bool) r["isError"] && text (r).contains ("load_sample, clear, set or get"), "an unknown action says which there are");
            auto other = e.addTrack (TrackKind::midi, "Bass");
            r = call (R"({"track":"Bass","action":"get"})");
            check ((bool) r["isError"] && text (r).contains ("add_plugin \"Keys Sampler\""), "a track without one says how to add it");
            e.removeTrack (other->id);
            Array<int> ids;
            check (tools.channelsTouched ("keys_sampler", JSON::parse (R"({"track":"Keys","action":"clear"})"), ids) && ids.size() == 1,
                   "the tool changes just its track");
            check (assistant::SessionWatch::changesSong ("keys_sampler"), "and counts as changing the song");
        }
        hooks = {};
    }
}

//==============================================================================
// The Launch view, part 1 (PLAN-session-view.md): scenes and slots in the model, launching and
// follow actions in the engine, recording into a slot, saving, undo, Lathe Cloud and the
// assistant's session tool.

/** A "synth" that logs the notes it gets, by song sample, and sounds the notes it holds as a
    level (so a render shows them too). */
class NoteLog : public NoteEater
{
public:
    struct Event { int64 at; int pitch; bool on; };

    void processBlock (AudioBuffer<float>& b, MidiBuffer& midi) override
    {
        auto* head = getPlayHead();
        const auto pos = head != nullptr ? head->getPosition() : Optional<AudioPlayHead::PositionInfo>();
        const int64 start = pos.hasValue() && pos->getTimeInSamples().hasValue() ? *pos->getTimeInSamples() : -1;
        int at = 0;
        auto fill = [&] (int to)
        {
            float level = 0.0f;
            for (int p = 0; p < 128; ++p)
                if (held[(size_t) p])
                    level += (float) p * 0.001f;
            for (int ch = 0; ch < b.getNumChannels(); ++ch)
                for (int i = at; i < to; ++i)
                    b.setSample (ch, i, level);
            at = jmax (at, to);
        };
        for (const auto m : midi)
        {
            const auto msg = m.getMessage();
            fill (m.samplePosition);
            if (msg.isNoteOn())
            {
                held.set ((size_t) msg.getNoteNumber());
                events.push_back ({ start + m.samplePosition, msg.getNoteNumber(), true });
            }
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
                held.reset();
            else if (msg.isNoteOff())
            {
                held.reset ((size_t) msg.getNoteNumber());
                events.push_back ({ start + m.samplePosition, msg.getNoteNumber(), false });
            }
        }
        fill (b.getNumSamples());
        midi.clear();
    }

    /** (sample, pitch) of every note-on, or of every note-off. */
    std::vector<std::pair<int64, int>> list (bool on, int pitch = -1) const
    {
        std::vector<std::pair<int64, int>> out;
        for (auto& e : events)
            if (e.on == on && (pitch < 0 || e.pitch == pitch))
                out.push_back ({ e.at, e.pitch });
        return out;
    }

    std::vector<Event> events;
    std::bitset<128> held;
};

String eventsText (const std::vector<std::pair<int64, int>>& v, size_t most = 8)
{
    StringArray s;
    for (size_t i = 0; i < v.size() && i < most; ++i)
        s.add (String (v[i].second) + "@" + String (v[i].first));
    return s.joinIntoString (" ") + (v.size() > most ? " ..." : "");
}

void sessionTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Launch view" << std::endl;
    const auto noPlugins = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };
    const double spb = 24000.0;   // 120 BPM at 48 kHz
    const int64 bar = 96000;

    auto newEdit = [] (Edit& e)
    {
        e.sampleRate = 48000.0;
        e.tempo = 120.0;
        e.ensureScenes();
    };
    auto addLog = [] (Track& t) -> NoteLog*
    {
        auto p = std::make_unique<NoteLog>();
        auto* raw = p.get();
        auto slot = makeTestSlot (std::move (p), "Log");
        slot->description.isInstrument = true;
        t.plugins.push_back (slot);
        return raw;
    };
    auto midiClip = [] (double beats, std::vector<Note> notes, const String& name = "Clip")
    {
        Clip c;
        c.kind = ClipKind::midi;
        c.name = name;
        c.length = beats;
        c.notes = std::move (notes);
        return c;
    };
    auto audioClip = [] (const File& f, double beats)
    {
        Clip c;
        c.kind = ClipKind::audio;
        c.file = f;
        c.name = f.getFileNameWithoutExtension();
        c.length = beats;
        return c;
    };
    auto clearLogs = [] (Edit& e)
    {
        for (auto& t : e.tracks)
            for (auto& p : t->plugins)
                if (auto* l = dynamic_cast<NoteLog*> (p->instance.get()))
                {
                    l->events.clear();
                    l->held.reset();
                }
    };

    /** Like renderLive, with a follow-action seed, optional input (a function of the song
        sample) and `each` before every block (launches, rebuilds). */
    auto run = [&] (Edit& e, int block, int64 total, const std::function<void (Engine&, int64)>& each = {}, int threads = 1,
                    int64 seed = 1, const std::function<float (int64)>& input = {}) -> Played
    {
        clearLogs (e);
        Engine eng (host, pool, props);
        eng.followSeed = seed;
        eng.setProcessingThreads (threads);
        eng.setAlwaysShareWork (threads != 1);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, block);
        eng.audioDeviceAboutToStart (&dev);
        for (auto& t : e.allTracks())
            for (auto& p : t->plugins)
                eng.prepareSlot (*p);
        eng.rebuild();
        for (auto& t : e.allTracks())
            t->rtGainValid = false;
        e.insertMarker = 0.0;
        eng.play();
        Played out;
        AudioBuffer<float> outs (2, block), ins (2, block);
        for (int64 done = 0; done < total; done += block)
        {
            if (each)
                each (eng, done);
            ins.clear();
            if (input)
                for (int i = 0; i < block; ++i)
                    ins.setSample (0, i, input (done + i));
            eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, block, {});
            out.l.insert (out.l.end(), outs.getReadPointer (0), outs.getReadPointer (0) + block);
            out.r.insert (out.r.end(), outs.getReadPointer (1), outs.getReadPointer (1) + block);
        }
        out.l.resize ((size_t) total);
        out.r.resize ((size_t) total);
        // What the last block played past `total` isn't part of the run.
        for (auto& t : e.tracks)
            for (auto& p : t->plugins)
                if (auto* l = dynamic_cast<NoteLog*> (p->instance.get()))
                    l->events.erase (std::remove_if (l->events.begin(), l->events.end(), [total] (const NoteLog::Event& ev) { return ev.at >= total; }),
                                     l->events.end());
        eng.stop();
        eng.audioDeviceStopped();
        eng.finishSlotRecordings();
        eng.setEdit (nullptr);
        return out;
    };

    //==========================================================================
    // The model: scenes and slots.
    {
        Edit e;
        check (e.scenes.empty() && ! e.hasSession(), "a new song has no scenes until the session is used");
        e.ensureScenes();
        check ((int) e.scenes.size() == Edit::kDefaultScenes && e.scenes[0].uid.startsWith ("s-") && e.scenes[0].uid != e.scenes[1].uid,
               "the session starts with 8 scenes, each with its own tag");
        check (! e.hasSession() && ! e.toVar (false).hasProperty ("scenes"), "8 empty scenes aren't saved: the song saves as it always did");
        check (e.sceneName (2) == "Scene 3", "a scene with no name is called by its number");
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto vox = e.addTrack (TrackKind::audio, "Vox");
        check (e.setSlotClip (*keys, 0, midiClip (4.0, { { 60, 0.0, 1.0, 0.8f } })) && e.slotClip (*keys, 0) != nullptr,
               "a MIDI clip goes in a MIDI track's slot");
        check (e.slotClip (*keys, 0)->start == 0.0 && e.slotClip (*keys, 0)->id > 0, "a slot clip has its own id and starts at 0");
        check (! e.setSlotClip (*vox, 0, midiClip (4.0, {})) && e.slotClip (*vox, 0) == nullptr, "...but not in an audio track's");
        check (! e.setSlotClip (*e.master, 0, midiClip (4.0, {})) && ! e.setSlotClip (*keys, 8, midiClip (4.0, {})),
               "nor on the master, nor in a row that isn't there");
        check (e.hasSessionClips() && e.hasSession(), "a song with a launch clip has a session to save");

        const auto rowUid = e.scenes[0].uid;
        check (e.addScene (0, "Intro") == 0 && e.scenes.size() == 9 && e.slotClip (*keys, 1) != nullptr && e.sceneIndex (rowUid) == 1,
               "a scene added above moves the clip down with its scene");
        check (e.moveScene (1, 4) && e.slotClip (*keys, 4) != nullptr && e.slotClip (*keys, 1) == nullptr, "moving a scene takes its clips along");
        const int copyRow = e.duplicateScene (4);
        check (copyRow == 5 && e.slotClip (*keys, 5) != nullptr && e.slotClip (*keys, 5)->id != e.slotClip (*keys, 4)->id,
               "duplicating a scene copies its clips, with new ids");
        check (e.removeScene (5) && e.scenes.size() == 9 && keys->slots.size() == 1, "removing a scene removes its clips");
        while (e.addScene() >= 0) {}
        check ((int) e.scenes.size() == Edit::kMaxScenes, "a song can have up to 256 scenes");
        while (e.scenes.size() > 9)
            e.removeScene ((int) e.scenes.size() - 1);

        Clip arr = midiClip (8.0, { { 62, 1.0, 1.0, 0.5f } });
        arr.id = e.newId();
        arr.start = 16.0;
        keys->clips.push_back (arr);
        const int copied = e.copyClipToSlot (*keys, arr.id, 2);
        check (copied > 0 && e.slotClip (*keys, 2)->start == 0.0 && e.slotClip (*keys, 2)->notes.size() == 1, "an arrangement clip copies into a slot");
        const int placed = e.copySlotToArrangement (*keys, 4, 32.0);
        check (placed > 0 && std::any_of (keys->clips.begin(), keys->clips.end(), [&] (const Clip& c) { return c.id == placed && c.start == 32.0; }),
               "a slot's clip copies onto the arrangement");

        ClipLaunch l;
        check (session::describeFollow (l, 4.0, 4.0).contains ("Loops"), "a plain clip loops: " + session::describeFollow (l, 4.0, 4.0));
        l.actionA = FollowAction::next;
        l.actionB = FollowAction::again;
        l.chanceA = 75;
        l.followAfter = 8.0;
        check (session::describeFollow (l, 4.0, 4.0) == "After 2 bars, play the next clip (75%) or play this one again (25%).",
               "follow actions read as a plain sentence: " + session::describeFollow (l, 4.0, 4.0));
        check (session::parseQuantize ("1/4") == LaunchQuantize::quarter && session::parseQuantize ("2 bars") == LaunchQuantize::bars2
                   && ! session::parseQuantize ("soon").has_value() && session::quantizeBeats (LaunchQuantize::bar, 3.0) == 3.0,
               "launch quantize names and lengths");
    }

    //==========================================================================
    // Moving, copying and pasting slots (what the Launch view's grid does).
    {
        Edit e;
        e.commitUndoStep();
        const int fresh = e.getUndoDepth();
        auto t1 = e.addTrack (TrackKind::midi, "One");
        auto vox = e.addTrack (TrackKind::audio, "Vox");
        auto t2 = e.addTrack (TrackKind::midi, "Two");
        e.commitUndoStep();
        const int depth = e.getUndoDepth();
        check (depth == fresh + 1, "adding tracks is a step");
        e.ensureScenes();
        e.commitUndoStep();
        check (e.getUndoDepth() == depth, "the grid's first 8 scenes appearing isn't an undo step");
        e.undo();
        e.ensureScenes();
        e.commitUndoStep();
        check (e.canRedo(), "...and doesn't lose what could be redone");
        e.redo();
        check (e.tracks.size() == 3, "redo still works after it");
        t1 = e.tracks[0]; vox = e.tracks[1]; t2 = e.tracks[2];

        const int id = e.newSlotClip (*t1, 0);
        check (id > 0 && e.slotClip (*t1, 0)->id == id && e.slotClip (*t1, 0)->length == 4.0 && e.slotClip (*t1, 0)->name == "One"
                   && e.newSlotClip (*vox, 0) < 0, "a new clip in a slot is one bar, on a MIDI track only");
        check (t1->findAnyClip (id) == e.slotClip (*t1, 0) && t1->findClip (id) == nullptr && t1->isSlotClip (id),
               "findAnyClip finds a launch clip, findClip only the arrangement's");
        e.changed();
        e.commitUndoStep();
        const auto label = e.getDoneSteps().back().label;
        check (label.containsIgnoreCase ("launch clip") && ! label.contains ("scenes"), "the step says it's a launch clip, not that scenes were added: " + label);
        e.setSlotClip (*t1, 1, midiClip (8.0, { { 60, 0.0, 1.0, 0.8f } }, "B"));

        using Refs = std::set<Edit::SlotRef>;
        const Refs both { { t1->id, 0 }, { t1->id, 1 }, { t1->id, 5 }, { vox->id, 0 } };
        int track = -1, row = -1;
        const auto items = e.slotItems (both, track, row);
        check (items.size() == 2 && track == 0 && row == 0 && items[1].rowOffset == 1, "copying takes the filled slots, as a block");
        check (e.fitsInSlots (items, 2, 3) && ! e.fitsInSlots (items, 1, 3) && ! e.fitsInSlots (items, 0, -1) && ! e.fitsInSlots (items, 0, Edit::kMaxScenes - 1)
                   && ! e.fitsInSlots (items, 3, 0) && ! e.fitsInSlots ({}, 0, 0),
               "MIDI clips fit on MIDI tracks, inside the grid");
        check (e.placeInSlots (items, 1, 0).empty() && vox->slots.empty(), "clips that don't fit aren't placed at all");
        const auto placed = e.placeInSlots (items, 2, 7);
        check (placed == Refs { { t2->id, 7 }, { t2->id, 8 } } && e.scenes.size() == 9 && e.slotClip (*t2, 8)->name == "B" && e.slotClip (*t2, 7)->id != id,
               "pasting past the last row adds scenes, and copies get their own ids");

        // Moving by one row, onto each other: both survive, with the ids they had.
        const int idB = e.slotClip (*t1, 1)->id;
        const auto moved = e.moveSlots ({ { t1->id, 0 }, { t1->id, 1 } }, 0, 1);
        check (moved == Refs { { t1->id, 1 }, { t1->id, 2 } } && e.slotClip (*t1, 0) == nullptr && e.slotClip (*t1, 1)->id == id && e.slotClip (*t1, 2)->id == idB,
               "moving slots keeps the clips' ids, and overlapping moves work");
        check (e.moveSlots ({ { t1->id, 1 } }, 1, 0).empty() && e.slotClip (*t1, 1) != nullptr, "a move onto the wrong kind of track does nothing");
        e.setSlotClip (*t1, 3, midiClip (4.0, {}, "Taken"));
        const auto dup = e.duplicateSlots ({ { t1->id, 1 }, { t1->id, 2 } });
        check (dup == Refs { { t1->id, 4 }, { t1->id, 5 } } && e.slotClip (*t1, 3)->name == "Taken", "duplicating skips to rows that are free");

        // Between the session and the arrangement.
        t2->clips.clear();
        const auto onArr = e.placeOnArrangement (items, 2, 16.0);
        check (onArr.size() == 2 && t2->clips.size() == 2 && t2->clips[0].start == 16.0 && t2->clips[1].start == 20.0 && t2->clips[1].end() == 28.0,
               "clips dropped on the arrangement follow each other from that bar");
        check (e.placeOnArrangement (items, 1, 0.0).empty() && vox->clips.empty(), "...but not onto the wrong kind of track");
        int top = -1;
        std::set<std::pair<int, int>> picked { { t2->id, t2->clips[0].id }, { t2->id, t2->clips[1].id } };
        std::swap (t2->clips[0], t2->clips[1]);
        const auto back = e.arrangementItems (picked, top);
        check (top == 2 && back.size() == 2 && back[0].clip.start == 0.0 && back[0].rowOffset == 0 && back[1].rowOffset == 1,
               "arrangement clips go down the rows in time order");
        check (back[1].clip.start == 4.0 && items[0].clip.start == 0.0 && items[1].clip.start == items[0].clip.end(),
               "copied clips carry their place in time too, so either view can paste them");
        vox->clips.push_back (midiClip (4.0, {}, "Take"));
        vox->clips.back().kind = ClipKind::audio;
        vox->clips.back().id = e.newId();
        vox->clips.back().start = 20.0;
        picked.insert ({ vox->id, vox->clips.back().id });
        const auto mixed = e.arrangementItems (picked, top);
        const auto inSlots = e.placeInSlots (mixed, top, 6);
        check (top == 1 && mixed.size() == 3 && mixed[0].clip.start == 4.0 && mixed[1].clip.start == 0.0
                   && inSlots == Refs { { vox->id, 6 }, { t2->id, 6 }, { t2->id, 7 } }
                   && e.slotClip (*vox, 6)->kind == ClipKind::audio && e.slotClip (*vox, 6)->start == 0.0
                   && e.slotClip (*t2, 6)->notes.size() == t2->clips[1].notes.size(),
               "audio and MIDI clips copied from the arrangement paste into slots together");
        e.changed();
        e.commitUndoStep();
        e.undo();
        check (e.slotClip (*e.tracks[0], 0) != nullptr && e.slotClip (*e.tracks[0], 0)->id == id, "undo puts them all back");
    }

    //==========================================================================
    // Launching: on the quantize grid, whatever the block size.
    {
        Edit e;
        newEdit (e);
        auto t = e.addTrack (TrackKind::midi, "Keys");
        auto* log = addLog (*t);
        e.setSlotClip (*t, 0, midiClip (4.0, { { 60, 0.0, 1.0, 0.8f } }));
        bool allBar = true, allBeat = true, allNone = true, allStart = true;
        String why;
        for (int block : { 64, 256, 997 })
            for (auto q : { LaunchQuantize::bar, LaunchQuantize::quarter, LaunchQuantize::none })
            {
                e.launchQuantize = q;
                int64 launchedAt = -1;
                run (e, block, 120000, [&] (Engine& eng, int64 done)
                {
                    if (launchedAt < 0 && done >= 30000)
                    {
                        launchedAt = done;
                        eng.launchSlot (t->id, 0);
                    }
                });
                const auto ons = log->list (true);
                const int64 want = q == LaunchQuantize::bar ? bar : q == LaunchQuantize::quarter ? (int64) (2 * spb) : launchedAt;
                const bool ok = ! ons.empty() && ons[0].first == want;
                if (! ok)
                    why << " [block " << block << " " << session::quantizeName (q) << ": " << eventsText (ons) << "]";
                (q == LaunchQuantize::bar ? allBar : q == LaunchQuantize::quarter ? allBeat : allNone) &= ok;
            }
        check (allBar, "a launch lands on the next bar, in blocks of 64, 256 and 997" + why);
        check (allBeat, "...on the next beat with 1/4");
        check (allNone, "...and right away with none");

        e.launchQuantize = LaunchQuantize::bar;
        for (int block : { 64, 997 })
        {
            run (e, block, 30000, [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (t->id, 0); });
            allStart &= ! log->list (true).empty() && log->list (true)[0].first == 0;
        }
        check (allStart, "launched as the transport starts, it plays from the first sample");

        // The clip's own quantize beats the song's.
        e.slotClip (*t, 0)->launch.quantize = LaunchQuantize::half;
        run (e, 256, 120000, [&] (Engine& eng, int64 done) { if (done == 30208) eng.launchSlot (t->id, 0); });
        check (! log->list (true).empty() && log->list (true)[0].first == 48000, "a clip's own quantize (1/2) beats the song's: " + eventsText (log->list (true)));
        e.slotClip (*t, 0)->launch.quantize = LaunchQuantize::song;
    }

    //==========================================================================
    // Looping, with note-offs at the loop's end and on stop.
    {
        Edit e;
        newEdit (e);
        auto t = e.addTrack (TrackKind::midi, "Keys");
        auto* log = addLog (*t);
        // A note on the downbeat, and one that rings past the clip's end.
        e.setSlotClip (*t, 0, midiClip (4.0, { { 60, 0.0, 1.0, 0.8f }, { 64, 3.5, 1.0, 0.8f } }));
        run (e, 997, 3 * bar, [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (t->id, 0); });
        const std::vector<std::pair<int64, int>> wantOns { { 0, 60 }, { 84000, 64 }, { 96000, 60 }, { 180000, 64 }, { 192000, 60 }, { 276000, 64 } };
        check (log->list (true) == wantOns, "a clip loops seamlessly, pass after pass: " + eventsText (log->list (true)));
        const auto offs64 = log->list (false, 64);
        check (offs64.size() == 2 && offs64[0].first == 96000 && offs64[1].first == 192000,
               "a note ringing past the end ends at the loop point: " + eventsText (offs64));
        const auto offs60 = log->list (false, 60);
        check (offs60.size() == 3 && offs60[0].first == 24000 && offs60[2].first == 216000, "notes inside the clip end where they end");

        // Stop: at the next bar, its held notes end there and nothing more plays.
        e.setSlotClip (*t, 0, midiClip (4.0, { { 60, 0.0, 4.0, 0.8f } }));
        int64 stoppedAt = -1;
        bool stopQueued = false, overridingAfter = false;
        run (e, 256, 3 * bar, [&] (Engine& eng, int64 done)
        {
            if (done == 0)
                eng.launchSlot (t->id, 0);
            if (stoppedAt < 0 && done >= 100000)
            {
                stoppedAt = done;
                eng.stopTrackClips (t->id);
            }
            if (done == 120064)
                stopQueued = eng.getSessionStatus (t->id).stopQueued;
            if (done == 250112)
                overridingAfter = eng.getSessionStatus (t->id).overriding && eng.getSessionStatus (t->id).playing < 0;
        });
        const auto ons = log->list (true);
        check (ons.size() == 2 && ons.back().first == bar, "a whole-clip note plays once a pass: " + eventsText (ons));
        check (log->list (false, 60).size() == 2 && log->list (false, 60).back().first == 2 * bar && log->held.none(),
               "stopped: its note ends on the next bar, and nothing is left hanging: " + eventsText (log->list (false)));
        check (stopQueued && overridingAfter, "the status says the stop is queued, then that the track is stopped (still off its arrangement)");

        // Switching to another clip ends the first one's notes as the second starts.
        e.setSlotClip (*t, 1, midiClip (4.0, { { 67, 0.0, 4.0, 0.8f } }));
        run (e, 997, 3 * bar, [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchSlot (t->id, 0);
            if (done == 99700) eng.launchSlot (t->id, 1);
        });
        check (log->list (false, 60).size() == 2 && log->list (false, 60)[1].first == 2 * bar && log->list (true, 67).size() == 1
                   && log->list (true, 67)[0].first == 2 * bar,
               "launching another clip on the track switches at the bar, the old notes ending there");

        // Stopping the transport ends everything.
        run (e, 256, bar, [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchSlot (t->id, 0);
            if (done == 50176) eng.stop();
        });
        check (log->held.none(), "stopping the transport ends the session's notes");
    }

    //==========================================================================
    // Follow actions.
    {
        Edit e;
        newEdit (e);
        auto t = e.addTrack (TrackKind::midi, "Keys");
        auto* log = addLog (*t);
        // Rows 1, 2 and 4 (row 3 empty): pitches 60, 61, 63, each a beat long.
        for (int row : { 0, 1, 3 })
            e.setSlotClip (*t, row, midiClip (1.0, { { 60 + row, 0.0, 0.5, 0.8f } }));
        e.launchQuantize = LaunchQuantize::none;

        auto setAll = [&] (FollowAction a, int target = 1, bool loop = true)
        {
            for (int row : { 0, 1, 3 })
            {
                auto& l = e.slotClip (*t, row)->launch;
                l = ClipLaunch();
                l.actionA = a;
                l.targetA = target;
                l.loop = loop;
            }
        };
        auto pitches = [&] (int from, int beats, int64 seed = 1, int block = 997)
        {
            run (e, block, (int64) (beats * spb), [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (t->id, from); }, 1, seed);
            Array<int> p;
            for (auto& on : log->list (true))
                p.add (on.second);
            return p;
        };
        auto onBeats = [&]
        {
            bool ok = true;
            const auto ons = log->list (true);
            for (size_t i = 0; i < ons.size(); ++i)
                ok = ok && ons[i].first == (int64) i * (int64) spb;
            return ok;
        };

        setAll (FollowAction::next);
        check (pitches (0, 5) == Array<int> { 60, 61, 63, 60, 61 } && onBeats(),
               "next: plays down the column, skipping the empty slot and wrapping, each exactly on its beat");
        setAll (FollowAction::previous);
        check (pitches (0, 4) == Array<int> { 60, 63, 61, 60 }, "previous: up the column, wrapping to the bottom");
        setAll (FollowAction::first);
        check (pitches (1, 3) == Array<int> { 61, 60, 60 }, "first: the top clip");
        setAll (FollowAction::last);
        check (pitches (0, 3) == Array<int> { 60, 63, 63 }, "last: the bottom clip");
        setAll (FollowAction::again, 1, false);
        check (pitches (1, 3) == Array<int> { 61, 61, 61 } && onBeats(), "again: plays it again (even a clip that doesn't loop)");
        setAll (FollowAction::stop);
        int playingAfter = 0;
        run (e, 997, (int64) (3 * spb), [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchSlot (t->id, 0);
            if (done >= 50000) playingAfter = eng.getSessionStatus (t->id).playing;
        });
        check (log->list (true).size() == 1 && playingAfter == -1 && log->held.none(), "stop: plays once, then the track stops");
        setAll (FollowAction::clip, 4);
        check (pitches (0, 3) == Array<int> { 60, 63, 63 }, "clip 4: row 4 on the same track");
        setAll (FollowAction::clip, 3);
        check (pitches (0, 3) == Array<int> { 60 }, "clip 3 (an empty slot): the track stops");
        setAll (FollowAction::none, 1, false);
        check (pitches (0, 3) == Array<int> { 60 }, "a clip that doesn't loop and has no follow action plays once");

        // "After": exactly there, not on the clip's own boundary.
        setAll (FollowAction::none);
        {
            auto& l = e.slotClip (*t, 0)->launch;
            l.actionA = FollowAction::next;
            l.followAfter = 2.5;
        }
        run (e, 256, (int64) (5 * spb), [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (t->id, 0); });
        const std::vector<std::pair<int64, int>> wantAfter { { 0, 60 }, { 24000, 60 }, { 48000, 60 }, { 60000, 61 }, { 84000, 61 }, { 108000, 61 } };
        check (log->list (true) == wantAfter, "a follow action after 2.5 beats lands on exactly that sample: " + eventsText (log->list (true)));

        // Chance: then next (75%) or again; row 2 goes back to the top.
        setAll (FollowAction::first);
        {
            auto& l = e.slotClip (*t, 0)->launch;
            l.actionA = FollowAction::next;
            l.actionB = FollowAction::again;
            l.chanceA = 75;
        }
        const auto a = pitches (0, 800, 7, 4096);
        int moved = 0, stayed = 0;
        for (int i = 0; i + 1 < a.size(); ++i)
            if (a[i] == 60)
                (a[i + 1] == 61 ? moved : stayed) += 1;
        const double share = (double) moved / (double) jmax (1, moved + stayed);
        check (moved + stayed > 300 && share > 0.68 && share < 0.82,
               "chance 75: it moves on about 3 times in 4 (" + String (moved) + " of " + String (moved + stayed) + ")");
        check (pitches (0, 800, 7, 4096) == a, "the same seed plays the same choices (tests can count on it)");
        check (pitches (0, 800, 8, 4096) != a, "another seed, other choices");

        // "or" alone with no "then": none, re-rolled every time.
        setAll (FollowAction::none);
        {
            auto& l = e.slotClip (*t, 0)->launch;
            l.actionB = FollowAction::clip;
            l.targetB = 2;
            l.chanceA = 50;
        }
        const auto b = pitches (0, 40);
        check (b[0] == 60 && b.contains (61), "\"none\" by chance re-rolls each time: it leaves for row 2 sooner or later");
    }

    //==========================================================================
    // Scenes: a whole row, stopping tracks with nothing in it.
    {
        Edit e;
        newEdit (e);
        auto a = e.addTrack (TrackKind::midi, "A");
        auto b = e.addTrack (TrackKind::midi, "B");
        auto* la = addLog (*a);
        auto* lb = addLog (*b);
        e.setSlotClip (*a, 0, midiClip (4.0, { { 60, 0.0, 4.0, 0.8f } }));
        e.setSlotClip (*b, 0, midiClip (4.0, { { 70, 0.0, 4.0, 0.8f } }));
        e.setSlotClip (*a, 1, midiClip (4.0, { { 62, 0.0, 4.0, 0.8f } }));
        Engine::SessionStatus sb;
        run (e, 997, 3 * bar, [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchScene (0);
            if (done == 99700) eng.launchScene (1);
            if (done >= 250000) sb = eng.getSessionStatus (b->id);
        });
        check (la->list (true, 60).size() == 2 && lb->list (true, 70).size() == 2 && la->list (true, 60)[0].first == 0 && lb->list (true, 70)[0].first == 0,
               "launching a scene starts every clip in its row together");
        check (la->list (true, 62).size() == 1 && la->list (true, 62)[0].first == 2 * bar, "the next scene switches A on the bar");
        check (lb->list (false, 70).size() == 2 && lb->list (false, 70)[1].first == 2 * bar && lb->list (true, 70).size() == 2 && lb->held.none(),
               "...and stops B, whose slot in that row is empty");
        check (sb.playing == -1 && sb.overriding, "B is stopped, and stays off its arrangement");

        // Stop all.
        run (e, 997, 3 * bar, [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchScene (0);
            if (done == 99700) eng.stopAllClips();
        });
        check (la->list (true).size() == 2 && lb->list (true).size() == 2 && la->held.none() && lb->held.none(), "stop all stops every clip on the bar");
    }

    //==========================================================================
    // The arrangement goes quiet on a track playing the session, and comes back.
    {
        Edit e;
        newEdit (e);
        auto t = e.addTrack (TrackKind::midi, "Keys");
        auto* log = addLog (*t);
        Clip arr = midiClip (32.0, {});
        for (int beat = 0; beat < 32; ++beat)
            arr.notes.push_back ({ 40, (double) beat, 0.5, 0.8f });
        arr.notes.push_back ({ 41, 3.0, 2.0, 0.8f });   // held across the launch
        arr.id = e.newId();
        t->clips.push_back (arr);
        e.setSlotClip (*t, 0, midiClip (4.0, { { 60, 0.0, 4.0, 0.8f } }));
        int64 backAt = -1;
        bool lit = false, unlit = true;
        run (e, 256, 3 * bar, [&] (Engine& eng, int64 done)
        {
            if (done == 30208) eng.launchSlot (t->id, 0);
            if (done == 150016) lit = eng.isSessionActive();
            if (backAt < 0 && done >= 200000)
            {
                backAt = done;
                eng.backToArrangement();
            }
            if (done == 230144) unlit = eng.isSessionActive();
        });
        const auto ons40 = log->list (true, 40);
        bool quiet = true;
        for (auto& on : ons40)
            quiet = quiet && (on.first < bar || on.first > backAt);
        check (quiet && ons40.size() == 4 + 3, "the track's arrangement is silent while its launch clip plays: " + eventsText (ons40, 12));
        check (log->list (false, 41).size() == 1 && log->list (false, 41)[0].first == bar, "an arrangement note held across the launch ends there");
        check (log->list (false, 60).size() == 2 && log->list (false, 60)[1].first == backAt && ons40[4].first == 9 * (int64) spb,
               "Back to Arrangement: the launch clip ends right away and the arrangement plays its next note");
        check (lit && ! unlit, "isSessionActive lights Back to Arrangement, then it goes out");
    }

    //==========================================================================
    // Audio slots: the same samples as the clip on the arrangement, warped or not.
    {
        Edit e;
        newEdit (e);
        e.workDir = dir.getChildFile ("Session Audio");
        e.getAudioDir().createDirectory();
        std::vector<float> wave ((size_t) bar);
        Random r (42);
        for (auto& x : wave)
            x = r.nextFloat() * 0.5f - 0.25f;
        const auto file = writeSampleWav (e.getAudioDir().getChildFile ("noise.wav"), wave);
        auto arrTrack = e.addTrack (TrackKind::audio, "Arrangement");
        arrTrack->input.channel = -1;
        auto slotTrack = e.addTrack (TrackKind::audio, "Session");
        slotTrack->input.channel = -1;
        Clip arr = audioClip (file, 4.0);
        arr.id = e.newId();
        arrTrack->clips.push_back (arr);
        e.setSlotClip (*slotTrack, 0, audioClip (file, 4.0));

        slotTrack->mute = true;
        const auto fromArrangement = run (e, 256, bar);
        slotTrack->mute = false;
        arrTrack->mute = true;
        const auto fromSlot = run (e, 256, 2 * bar, [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (slotTrack->id, 0); });
        auto firstDiff = [] (const std::vector<float>& a, const std::vector<float>& b, size_t from, size_t count, size_t bFrom = 0)
        {
            for (size_t i = 0; i < count; ++i)
                if (a[from + i] != b[bFrom + i])
                    return String ((int64) (from + i)) + " (" + String (a[from + i]) + " vs " + String (b[bFrom + i]) + ")";
            return String ("none");
        };
        check (sameSamples (fromArrangement.l, fromSlot.l, 64, (size_t) bar - 128, 64) && sameSamples (fromArrangement.r, fromSlot.r, 64, (size_t) bar - 128, 64),
               "an audio slot plays the same samples as the clip on the arrangement (first difference: " + firstDiff (fromArrangement.l, fromSlot.l, 64, (size_t) bar - 128, 64) + ")");
        check (sameSamples (fromArrangement.l, fromSlot.l, 64, (size_t) bar - 128, (size_t) bar + 64), "...and the same again on its second pass");
        check (std::abs (fromSlot.l[(size_t) bar]) > 0.0f || std::abs (fromSlot.l[(size_t) bar + 1]) > 0.0f, "with no fade at the loop point");

        // Warped: the render the arrangement plays.
        arrTrack->mute = false;
        e.setClipTempo (arrTrack->clips[0], 100.0, true);
        arrTrack->clips[0].length = 3.0;
        auto* sc = e.slotClip (*slotTrack, 0);
        e.setClipTempo (*sc, 100.0, true);
        sc->length = 3.0;
        StretchCache& cache = pool.getStretches();
        auto job = cache.get (file, sc->stretchRatio (e.tempo), sc->pitchShift());
        String error;
        check (job != nullptr && cache.waitFor ({ job }, {}, error), "the stretched render is ready (" + error + ")");
        slotTrack->mute = true;
        const auto warpedArr = run (e, 997, bar);
        slotTrack->mute = false;
        arrTrack->mute = true;
        const auto warpedSlot = run (e, 997, bar, [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (slotTrack->id, 0); });
        const size_t len = (size_t) (3 * spb);
        float peak = 0.0f;
        for (size_t i = 0; i < len; ++i)
            peak = jmax (peak, std::abs (warpedSlot.l[i]));
        check (peak > 0.1f && sameSamples (warpedArr.l, warpedSlot.l, 64, len - 128, 64),
               "a warped audio slot plays what the warped clip plays (first difference: " + firstDiff (warpedArr.l, warpedSlot.l, 64, len - 128, 64) + ")");
        arrTrack->mute = false;

        // The arrangement's audio fades out under a launch clip.
        Clip loud = audioClip (file, 16.0);
        loud.id = e.newId();
        loud.start = 2.0;
        slotTrack->clips.push_back (loud);
        arrTrack->mute = true;
        const auto under = run (e, 256, 3 * bar, [&] (Engine& eng, int64 done) { if (done == 30208) eng.launchSlot (slotTrack->id, 0); });
        check (sameSamples (warpedSlot.l, under.l, 64, len - 128, (size_t) bar + 64), "from its launch, a track plays its launch clip and not its arrangement");
        arrTrack->mute = false;
        slotTrack->clips.clear();

        // A missing file: the slot is filled but silent.
        Clip gone = audioClip (e.getAudioDir().getChildFile ("missing.wav"), 4.0);
        e.setSlotClip (*slotTrack, 1, gone);
        arrTrack->mute = true;
        const auto silent = run (e, 256, bar, [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (slotTrack->id, 1); });
        check (std::all_of (silent.l.begin(), silent.l.end(), [] (float x) { return x == 0.0f; }), "a slot whose file is missing plays silence");
        arrTrack->mute = false;
    }

    //==========================================================================
    // Save As, missing files and templates: a file only a launch clip uses counts too.
    {
        Edit e;
        newEdit (e);
        e.workDir = dir.getChildFile ("Launch Files Old");
        e.getAudioDir().createDirectory();
        const std::vector<float> wave ((size_t) bar, 0.25f);
        const auto arrFile = writeSampleWav (e.getAudioDir().getChildFile ("arrangement.wav"), wave);
        const auto slotFile = writeSampleWav (e.getAudioDir().getChildFile ("launch only.wav"), wave);
        auto t = e.addTrack (TrackKind::audio, "Loops");
        t->input.channel = -1;
        Clip arr = audioClip (arrFile, 4.0);
        arr.id = e.newId();
        arr.start = 16.0;
        t->clips.push_back (arr);
        e.setSlotClip (*t, 2, audioClip (slotFile, 4.0));
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        e.setSlotClip (*keys, 0, midiClip (4.0, {}));
        e.commitUndoStep();
        t->clips[0].start = 20.0;                      // an undo step...
        e.slotClip (*t, 2)->name = "Renamed";
        e.changed();
        e.commitUndoStep();
        t->clips[0].start = 24.0;                      // ...one to redo...
        e.changed();
        e.commitUndoStep();
        e.undo();
        const int depth = e.getUndoDepth();
        check (e.audioFilesUsed() == std::vector<File> { arrFile, slotFile }, "the audio a song uses includes its launch clips' files (and no MIDI clips)");

        // A template has no folder of its own, so a song made from it finds the audio by its full path.
        Edit fromTemplate;
        fromTemplate.loadFrom (JSON::parse (JSON::toString (e.toVar (true))), File(), noPlugins);
        auto* tc = fromTemplate.slotClip (*fromTemplate.tracks[0], 2);
        check (tc != nullptr && tc->file == slotFile && fromTemplate.tracks[0]->clips.empty(), "a song made from a template finds its launch clips' audio");

        // What Save As does: copy each file, point the song at the copies, save in the new folder.
        const auto newDir = dir.getChildFile ("Launch Files New");
        newDir.getChildFile ("Audio").createDirectory();
        std::map<String, File> moved;
        for (auto& f : e.audioFilesUsed())
        {
            const auto to = newDir.getChildFile ("Audio").getChildFile (f.getFileName());
            f.copyFileTo (to);
            moved[f.getFullPathName()] = to;
        }
        e.relinkAudioFiles (moved);
        e.workDir = newDir;
        check (t->clips[0].file == newDir.getChildFile ("Audio/arrangement.wav") && e.slotClip (*t, 2)->file == newDir.getChildFile ("Audio/launch only.wav"),
               "after Save As, arrangement and launch clips use the copies");
        e.commitUndoStep();
        check (e.getUndoDepth() == depth && e.canRedo(), "Save As isn't an undo step, and redo is still there");
        const std::vector<File> copies { newDir.getChildFile ("Audio/arrangement.wav"), newDir.getChildFile ("Audio/launch only.wav") };
        e.undo();
        check (t->clips[0].start == 16.0 && e.slotClip (*t, 2)->name != "Renamed" && e.audioFilesUsed() == copies,
               "undo after Save As keeps arrangement and launch clips on the copies");
        e.redo();
        e.redo();
        check (t->clips[0].start == 24.0 && e.audioFilesUsed() == copies, "and so does redo");
        const auto saved = e.toVar (false);
        check (saved["tracks"][0]["slots"][0]["clip"]["file"].toString() == "Audio/launch only.wav", "and the launch clip's path is saved relative to the new folder");

        dir.getChildFile ("Launch Files Old").deleteRecursively();
        Edit back;
        back.loadFrom (JSON::parse (JSON::toString (saved)), newDir, noPlugins);
        back.sampleRate = 48000.0;
        const auto played = run (back, 256, bar, [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (back.tracks[0]->id, 2); });
        check (std::abs (played.l[(size_t) bar / 2]) > 0.01f, "so it still plays with the old project gone");
    }

    //==========================================================================
    // Snapshot rebuilds don't interrupt what plays (and moving its scene keeps it playing).
    {
        Edit e;
        newEdit (e);
        auto t = e.addTrack (TrackKind::midi, "Keys");
        addLog (*t);
        e.setSlotClip (*t, 0, midiClip (4.0, { { 60, 0.0, 1.0, 0.8f }, { 64, 1.5, 2.0, 0.8f } }));
        const auto plain = run (e, 256, 2 * bar, [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (t->id, 0); });
        const auto rebuilt = run (e, 256, 2 * bar, [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchSlot (t->id, 0);
            if (done == 40192 || done == 60160) eng.rebuild();
        });
        check (sameSamples (plain.l, rebuilt.l), "rebuilding the engine's snapshot mid-clip doesn't touch a sample of what plays");
        int playingRow = -1;
        const auto moved = run (e, 256, 2 * bar, [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchSlot (t->id, 0);
            if (done == 40192)
            {
                e.moveScene (0, 2);
                eng.rebuild();
            }
            if (done == 50176) playingRow = eng.getSessionStatus (t->id).playing;
        });
        e.moveScene (2, 0);
        check (sameSamples (plain.l, moved.l) && playingRow == 2, "moving its scene while it plays: it carries on, now in row 3");
    }

    //==========================================================================
    // Recording into an empty slot on an armed track: MIDI.
    {
        Edit e;
        newEdit (e);
        auto gen = e.addTrack (TrackKind::midi, "Arp");
        gen->plugins.push_back (makeTestSlot (std::make_unique<NoteGenerator> (100000, 110000), "Gen"));
        gen->plugins.push_back (makeTestSlot (std::make_unique<NoteEater>(), "Synth"));
        gen->plugins.back()->description.isInstrument = true;
        auto rec = e.addTrack (TrackKind::midi, "Synth track");
        rec->input.track = gen->id;
        rec->arm = true;
        auto* log = addLog (*rec);
        int recorded = 0, recordingRow = -1, playingAfter = -1;
        e.commitUndoStep();
        run (e, 997, 4 * bar, [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchSlot (rec->id, 0);
            if (done == 99700) recordingRow = eng.getSessionStatus (rec->id).recording;
            if (done == 149550) eng.launchSlot (rec->id, 0);   // again: stop at the bar and play it
            if (done == 199400)
            {
                recorded = eng.finishSlotRecordings();
                eng.rebuild();
            }
            if (done == 249250) playingAfter = eng.getSessionStatus (rec->id).playing;
        });
        const auto* c = e.slotClip (*rec, 0);
        check (recordingRow == 0 && recorded == 1 && c != nullptr, "launching an empty slot on an armed MIDI track records into it");
        if (c != nullptr)
        {
            check (std::abs (c->length - 8.0) < 1.0e-9 && c->notes.size() == 1 && c->notes[0].pitch == 64
                       && std::abs (c->notes[0].start * spb - 100000.0) < 1.0 && std::abs (c->notes[0].length * spb - 10000.0) < 1.0,
                   "it records from the launch to the bar after the second press, the note where it played (" + String (c->length) + " beats)");
        }
        const auto ons = log->list (true, 64);
        check (playingAfter == 0 && ons.size() == 2 && ons[1].first == 2 * bar + 100000,
               "and loops from that bar, without a gap: " + eventsText (ons));
        check (e.getDoneSteps().back().label.contains ("Recorded a launch clip"), "recording is an undo step: " + e.getDoneSteps().back().label);
        rec->arm = false;
    }

    //==========================================================================
    // Recording into a slot: audio.
    {
        const auto offsetWas = props.getValue ("recordOffsetMs");
        props.setValue ("recordOffsetMs", 0.0);
        Edit e;
        newEdit (e);
        e.workDir = dir.getChildFile ("Session Recording");
        auto t = e.addTrack (TrackKind::audio, "Guitar");
        t->input = { 0, false };
        t->monitor = (int) Monitor::off;
        t->arm = true;
        int recorded = 0;
        const auto out = run (e, 256, 5 * bar, [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchSlot (t->id, 0);
            if (done == 150016) eng.launchSlot (t->id, 0);
            if (done == 200192)
            {
                recorded = eng.finishSlotRecordings();
                eng.rebuild();
            }
        }, 1, 1, [] (int64 n) { return n == 50000 ? 0.5f : 0.0f; });
        const auto* c = e.slotClip (*t, 0);
        check (recorded == 1 && c != nullptr && c->kind == ClipKind::audio && c->file.existsAsFile() && c->file.isAChildOf (e.getAudioDir()),
               "an armed audio track records into an empty slot, into the song's Audio folder");
        if (c != nullptr)
            check (std::abs (c->length - 8.0) < 1.0e-9 && c->file.getFileName() == "Guitar Scene 1.wav", "two bars long, named after the track and scene");
        auto peakIn = [&] (int64 from, int64 to)
        {
            int64 at = -1;
            float best = 0.0f;
            for (int64 i = from; i < to; ++i)
                if (std::abs (out.l[(size_t) i]) > best)
                {
                    best = std::abs (out.l[(size_t) i]);
                    at = i;
                }
            return std::pair<int64, float> { at, best };
        };
        const auto first = peakIn (2 * bar, 4 * bar), second = peakIn (4 * bar, 5 * bar);
        check (first.first == 2 * bar + 50000 && std::abs (first.second - 0.5f) < 0.01f && second.first == 4 * bar + 50000,
               "it plays back looping from the bar it stopped on, on time (" + String (first.first) + ", " + String (second.first) + ")");
        check (e.getAudioDir().findChildFiles (File::findFiles, false, "*.wav").size() == 1, "the second press leaves no stray file");
        props.setValue ("recordOffsetMs", offsetWas);
    }

    //==========================================================================
    // 1 thread and 4 threads play the same samples while launch clips play.
    {
        Edit e;
        newEdit (e);
        e.workDir = dir.getChildFile ("Session Threads");
        e.getAudioDir().createDirectory();
        std::vector<float> wave ((size_t) bar / 2);
        for (size_t i = 0; i < wave.size(); ++i)
            wave[i] = 0.3f * (float) std::sin ((double) i * 0.01);
        const auto file = writeSampleWav (e.getAudioDir().getChildFile ("sine.wav"), wave);
        for (int i = 0; i < 6; ++i)
        {
            const bool midi = i % 2 == 0;
            auto t = e.addTrack (midi ? TrackKind::midi : TrackKind::audio, "T" + String (i));
            t->input.channel = -1;
            if (midi)
                addLog (*t);
            for (int row = 0; row < 3; ++row)
            {
                if ((i + row) % 3 == 2)
                    continue;
                Clip c = midi ? midiClip (2.0 + row, { { 50 + i + row, 0.25, 1.0, 0.8f } }) : audioClip (file, 2.0 + row);
                c.launch.actionA = FollowAction::next;
                c.launch.actionB = FollowAction::again;
                c.launch.chanceA = 60;
                e.setSlotClip (*t, row, c);
            }
            Clip arr = midi ? midiClip (16.0, { { 40 + i, 1.0, 3.0, 0.7f } }) : audioClip (file, 8.0);
            arr.id = e.newId();
            arr.start = 2.0;
            t->clips.push_back (arr);
        }
        auto script = [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchScene (0);
            if (done >= 150000 && done < 150000 + 997) eng.launchScene (1);
            if (done >= 300000 && done < 300000 + 997) eng.stopTrackClips (e.tracks[2]->id);
            if (done >= 400000 && done < 400000 + 997) eng.backToArrangement();
            if (done >= 450000 && done < 450000 + 997) eng.launchSlot (e.tracks[1]->id, 0);
        };
        const auto one = run (e, 997, 600000, script, 1, 5);
        const auto four = run (e, 997, 600000, script, 4, 5);
        check (sameSamples (one.l, four.l) && sameSamples (one.r, four.r), "1 and 4 threads play the session bit for bit the same");
        float peak = 0.0f;
        for (auto x : one.l)
            peak = jmax (peak, std::abs (x));
        check (peak > 0.05f, "(and it isn't silence)");
    }

    //==========================================================================
    // Saving: scenes, slots and launch settings; older songs; moved folders; templates.
    {
        const auto songDir = dir.getChildFile ("Session Song");
        songDir.getChildFile ("Audio").createDirectory();
        Edit e;
        newEdit (e);
        e.workDir = songDir;
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto vox = e.addTrack (TrackKind::audio, "Vox");
        const auto file = writeImpulseWav (songDir.getChildFile ("Audio/vox.wav"), 48000, 100);
        e.addScene (-1, "Outro");
        e.scenes[1].name = "Chorus";
        e.scenes[1].extras.set ("futureThing", 7);
        e.launchQuantize = LaunchQuantize::quarter;
        Clip c = midiClip (8.0, { { 60, 0.0, 1.0, 0.8f } }, "Riff");
        c.launch.quantize = LaunchQuantize::bars2;
        c.launch.loop = false;
        c.launch.followAfter = 8.0;
        c.launch.actionA = FollowAction::next;
        c.launch.actionB = FollowAction::clip;
        c.launch.targetB = 3;
        c.launch.chanceA = 60;
        c.launch.colour = Colour (0xffe0a040);
        e.setSlotClip (*keys, 1, c);
        e.setSlotClip (*vox, 8, audioClip (file, 2.0));
        const auto v = e.toVar (false);
        check (v["scenes"].size() == 9 && v["scenes"][1]["name"].toString() == "Chorus" && v["launchQuantize"].toString() == "1/4",
               "the scenes and launch quantize are saved");
        check (v["tracks"][0]["slots"][0]["scene"].toString() == e.scenes[1].uid && v["tracks"][0]["slots"][0]["clip"]["launch"]["then"].toString() == "next",
               "a slot is saved with its scene's tag and its launch settings");
        check (v["tracks"][1]["slots"][0]["clip"]["file"].toString() == "Audio/vox.wav", "an audio slot's file is saved relative to the song");
        check (! v.hasProperty ("needs") || ! v["needs"].toString().contains ("session"), "no new format version: older Lathes keep what they don't know");

        Edit back;
        back.workDir = songDir;
        check (back.loadFrom (JSON::parse (JSON::toString (v)), songDir, noPlugins).wasOk(), "it opens again");
        const auto* bc = back.tracks.size() == 2 ? back.slotClip (*back.tracks[0], 1) : nullptr;
        check (back.scenes.size() == 9 && back.scenes[1].uid == e.scenes[1].uid && back.sceneName (8) == "Outro"
                   && (int) back.scenes[1].extras["futureThing"] == 7 && back.launchQuantize == LaunchQuantize::quarter,
               "with its scenes, their tags and names, a newer Lathe's extras and the quantize");
        check (bc != nullptr && bc->launch == c.launch && bc->name == "Riff" && bc->notes.size() == 1 && bc->length == 8.0,
               "and the slot's clip with every launch setting");
        check (back.slotClip (*back.tracks[1], 8) != nullptr && back.slotClip (*back.tracks[1], 8)->file == file, "and the audio slot's file");
        check (! back.extras.contains ("scenes") && ! back.tracks[0]->extras.contains ("slots"), "read, not kept as extras");
        check (cloud::summariseChanges (v, back.toVar (false)) == "No changes" && JSON::toString (v) == JSON::toString (back.toVar (false)),
               "and saves again exactly as it was" + (JSON::toString (v) == JSON::toString (back.toVar (false)) ? String()
                   : "\n" + JSON::toString (v, true).substring (0, 3000) + "\n----\n" + JSON::toString (back.toVar (false), true).substring (0, 3000)));

        // Moved folder.
        const auto moved = dir.getChildFile ("Session Song Moved");
        songDir.copyDirectoryTo (moved);
        Edit there;
        there.loadFrom (JSON::parse (JSON::toString (v)), moved, noPlugins);
        check (there.slotClip (*there.tracks[1], 8) != nullptr && there.slotClip (*there.tracks[1], 8)->file == moved.getChildFile ("Audio/vox.wav"),
               "a moved song's audio slots find their files in its new folder");

        // Templates keep them.
        const auto tv = e.toVar (true);
        check (tv["tracks"][0]["slots"].size() == 1 && tv["scenes"].size() == 9, "a template keeps the launch clips and scenes");

        // A song from before the session.
        Edit plainEdit;
        plainEdit.addTrack (TrackKind::midi, "Keys");
        const auto plain = plainEdit.toVar (false);
        check (! plain.hasProperty ("scenes") && ! plain["tracks"][0].hasProperty ("slots") && ! plain.hasProperty ("launchQuantize"),
               "a song with no session saves as it always did");
        Edit fromPlain;
        check (fromPlain.loadFrom (plain, File(), noPlugins).wasOk() && fromPlain.scenes.empty() && fromPlain.launchQuantize == LaunchQuantize::bar,
               "and opens with no scenes and quantize 1 bar");

        // Slots pointing at a scene that isn't listed get a scene; duplicate ids are renumbered.
        auto odd = JSON::parse (JSON::toString (v));
        odd["scenes"].getArray()->remove (8);
        odd["tracks"][0]["slots"][0]["clip"].getDynamicObject()->setProperty ("id", (int) odd["tracks"][1]["slots"][0]["clip"]["id"]);
        Edit oddEdit;
        oddEdit.loadFrom (odd, songDir, noPlugins);
        check (oddEdit.scenes.size() == 9 && oddEdit.slotClip (*oddEdit.tracks[1], 8) != nullptr, "a slot whose scene is missing gets a scene back");
        check (oddEdit.slotClip (*oddEdit.tracks[0], 1) != nullptr && oddEdit.slotClip (*oddEdit.tracks[1], 8) != nullptr
                   && oddEdit.slotClip (*oddEdit.tracks[0], 1)->id != oddEdit.slotClip (*oddEdit.tracks[1], 8)->id,
               "two clips with the same id get different ones");

        // Duplicating a track copies its slots with new ids.
        auto copy = e.duplicateTrack (keys->id, noPlugins);
        check (copy != nullptr && e.slotClip (*copy, 1) != nullptr && e.slotClip (*copy, 1)->id != e.slotClip (*keys, 1)->id,
               "a duplicated track has its own copies of the launch clips");

        // Lathe Cloud.
        {
            check (cloud::requiredAppVersion (v) == "0.24.0" && String (Edit::kSessionAppVersion) == "0.24.0",
                   "a song with launch clips needs Lathe 0.24 to push (older ones would push it without their audio)");
            Edit scenesOnly;
            scenesOnly.ensureScenes();
            scenesOnly.scenes[0].name = "Verse";
            check (cloud::requiredAppVersion (scenesOnly.toVar (false)) == "0.24.0" && cloud::requiredAppVersion (plain).isEmpty(),
                   "named scenes alone do too; a song with no session doesn't");

            e.projectFile = songDir.getChildFile ("Song.lathe");
            cloud::LocalStore store (e.projectFile);
            auto snap = cloud::Snapshot::capture (e);
            check (snap.finish (store).wasOk(), "a song with an audio slot can be pushed");
            const auto hash = cloud::sha256OfFile (file);
            var voxVar;
            for (auto& tv2 : *snap.project["tracks"].getArray())
                if (tv2["name"].toString() == "Vox")
                    voxVar = tv2;
            check (voxVar["slots"][0]["clip"]["hash"].toString() == hash
                       && std::any_of (snap.audio.begin(), snap.audio.end(), [&] (const cloud::Snapshot::Audio& x) { return x.file == file; }),
                   "an audio slot's file is a content-hashed blob in the push");
            const auto rev = cloud::keepWorkingCopy (store, snap, "me", "with a session");
            check (rev.blobs.contains (hash), "the revision keeps it");

            Edit other;
            other.loadFrom (JSON::parse (JSON::toString (e.toVar (false))), songDir, noPlugins);
            other.setSlotClip (*other.tracks[0], 3, midiClip (4.0, {}, "Fill"));
            for (auto& ot : other.tracks)
                if (ot->name == "Vox")
                    other.clearSlot (*ot, 8);
            other.scenes[2].name = "Bridge";
            other.launchQuantize = LaunchQuantize::bar;
            other.addScene();
            const auto changes = cloud::describeChanges (snap.project, cloud::Snapshot::capture (other).project).joinIntoString (" / ");
            check (changes.contains ("\"Keys\": new launch clip in scene 4") && changes.contains ("\"Vox\": launch clip removed from scene 9 \"Outro\"")
                       && changes.contains ("Scene 3 renamed \"Bridge\"") && changes.contains ("Launch quantize -> 1 bar") && changes.contains ("+ 1 scene"),
                   "the change summary names session changes: " + changes);
        }

        // Merging: by scene tag, slot by slot.
        {
            Edit baseEdit;
            newEdit (baseEdit);
            auto bk = baseEdit.addTrack (TrackKind::midi, "Keys");
            baseEdit.setSlotClip (*bk, 0, midiClip (4.0, { { 60, 0.0, 1.0, 0.8f } }, "A"));
            const auto base = baseEdit.toVar (false);
            auto change = [&] (const std::function<void (Edit&)>& f)
            {
                Edit x;
                x.loadFrom (JSON::parse (JSON::toString (base)), File(), noPlugins);
                f (x);
                return x.toVar (false);
            };
            const auto yours = change ([] (Edit& x) { x.slotClip (*x.tracks[0], 0)->notes[0].pitch = 62; x.scenes[2].name = "Drop"; });
            const auto theirs = change ([&] (Edit& x) { x.setSlotClip (*x.tracks[0], 1, midiClip (4.0, {}, "B")); x.addScene (-1, "End"); });
            auto merged = cloud::mergeProjects (base, yours, theirs);
            Edit m;
            m.loadFrom (merged.project, File(), noPlugins);
            check (merged.conflicts.empty() && m.slotClip (*m.tracks[0], 0) != nullptr && m.slotClip (*m.tracks[0], 0)->notes[0].pitch == 62
                       && m.slotClip (*m.tracks[0], 1) != nullptr && m.scenes.size() == 9 && m.sceneName (2) == "Drop" && m.sceneName (8) == "End",
                   "your edit to one slot and their clip in another both stay, and so do your scene's name and their new scene");
            const auto theirsToo = change ([] (Edit& x) { x.slotClip (*x.tracks[0], 0)->notes[0].pitch = 48; });
            auto clash = cloud::mergeProjects (base, yours, theirsToo);
            check (clash.conflicts.size() == 1 && clash.conflicts[0].what.contains ("launch clip \"A\""),
                   "both changing the same slot is a conflict to choose (" + (clash.conflicts.empty() ? String() : clash.conflicts[0].what) + ")");
            if (! clash.conflicts.empty())
            {
                clash.conflicts[0].takeYours (clash.project);
                Edit k;
                k.loadFrom (clash.project, File(), noPlugins);
                check (k.slotClip (*k.tracks[0], 0) != nullptr && k.slotClip (*k.tracks[0], 0)->notes[0].pitch == 62, "...and keeping yours puts yours back");
            }
            const auto bothFill = change ([&] (Edit& x) { x.setSlotClip (*x.tracks[0], 1, midiClip (4.0, {}, "Mine")); });
            auto both = cloud::mergeProjects (base, bothFill, theirs);
            check (both.conflicts.size() == 1, "both filling the same empty slot differently is a conflict too");
            const auto moveYours = change ([] (Edit& x) { x.moveScene (0, 3); });
            auto movedMerge = cloud::mergeProjects (base, moveYours, theirs);
            Edit mm;
            mm.loadFrom (movedMerge.project, File(), noPlugins);
            check (movedMerge.conflicts.empty() && mm.slotClip (*mm.tracks[0], 3) != nullptr && mm.slotClip (*mm.tracks[0], 3)->name == "A",
                   "your scene order wins when they didn't reorder, and the clips go with their scenes");
        }
    }

    //==========================================================================
    // Undo.
    {
        Edit u;
        newEdit (u);
        auto t = u.addTrack (TrackKind::midi, "Bass");
        u.commitUndoStep();
        const int depth = u.getUndoDepth();
        u.setSlotClip (*t, 2, midiClip (4.0, {}));
        u.changed();
        u.commitUndoStep();
        check (u.getUndoDepth() == depth + 1 && u.getDoneSteps().back().label == "Launch clip in scene 3 on \"Bass\"",
               "a launch clip is one undo step (\"" + u.getDoneSteps().back().label + "\")");
        u.slotClip (*t, 2)->launch.actionA = FollowAction::stop;
        u.changed();
        u.commitUndoStep();
        check (u.getUndoDepth() == depth + 2, "and so is changing its launch settings");
        u.undo();
        check (u.slotClip (*t, 2) != nullptr && u.slotClip (*t, 2)->launch.actionA == FollowAction::none, "undo takes the follow action back");
        u.undo();
        check (u.slotClip (*t, 2) == nullptr, "and then the clip");
        u.redo();
        check (u.slotClip (*t, 2) != nullptr, "redo puts it back");
        u.addScene (-1, "Breakdown");
        u.commitUndoStep();
        check (u.getDoneSteps().back().label.contains ("Added a scene") && u.scenes.size() == 9, "adding a scene is an undo step: " + u.getDoneSteps().back().label);
        u.undo();
        check (u.scenes.size() == 8, "undo removes it");
        u.launchQuantize = LaunchQuantize::bars2;
        u.changed();
        u.commitUndoStep();
        check (u.getDoneSteps().back().label == "Launch quantize 2 bars", "the launch quantize is an undo step: " + u.getDoneSteps().back().label);
    }

    //==========================================================================
    // Changing what a clip does next while it's playing.
    {
        Edit e;
        newEdit (e);
        auto t = e.addTrack (TrackKind::midi, "Keys");
        auto* log = addLog (*t);
        e.setSlotClip (*t, 0, midiClip (4.0, { { 60, 0.0, 1.0, 0.8f } }));
        e.setSlotClip (*t, 1, midiClip (4.0, { { 62, 0.0, 1.0, 0.8f } }));
        auto& l = e.slotClip (*t, 0)->launch;
        /** Launches the first clip, changes its settings part of the way in, and gives the pitches it played. */
        auto playing = [&] (const ClipLaunch& before, const ClipLaunch& after, int64 changeAt, int64 total)
        {
            l = before;
            bool launched = false, changed = false;
            run (e, 256, total, [&] (Engine& eng, int64 done)
            {
                if (! launched)
                    eng.launchSlot (t->id, 0);
                launched = true;
                if (! changed && done >= changeAt)
                {
                    changed = true;
                    l = after;
                    eng.rebuild();
                }
            });
            Array<int> out;
            for (auto& ev : log->list (true))
                out.add (ev.second);
            return out;
        };
        ClipLaunch keep, next, late, choice;
        next.actionA = FollowAction::next;
        late = next;
        late.followAfter = 8.0;
        choice = next;
        choice.actionB = FollowAction::none;
        choice.chanceA = 0;
        check (playing (next, keep, bar / 2, 3 * bar) == Array<int> { 60, 60, 60 }, "\"next clip\" changed to \"keep playing\" while it plays: it keeps playing");
        check (playing (keep, next, bar / 2, 2 * bar) == Array<int> { 60, 62 }, "\"next clip\" set while it plays happens at the end of this pass");
        check (playing (keep, next, bar + bar / 2, 3 * bar) == Array<int> { 60, 60, 62 }, "...or of a later one");
        check (playing (next, late, bar / 2, 3 * bar) == Array<int> { 60, 60, 62 }, "a longer \"after\" set while it plays counts from its launch");
        check (playing (late, next, bar + bar / 2, 3 * bar) == Array<int> { 60, 60, 62 }, "a shorter one that has already gone by waits for the next");
        check (playing (choice, keep, bar / 2, 3 * bar) == Array<int> { 60, 60, 60 }, "a chance to do nothing, turned off while it plays");

        // Every setting, changed at random while clips play: it never gets stuck.
        Random dice (24);
        for (int row = 0; row < 2; ++row)
            e.slotClip (*t, row)->launch = {};
        bool launched = false;
        run (e, 256, 40 * bar, [&] (Engine& eng, int64 done)
        {
            if (! std::exchange (launched, true))
                eng.launchSlot (t->id, 0);
            if ((done / 256) % 23 != 0)
                return;
            auto* c = e.slotClip (*t, dice.nextInt (2));
            c->launch.actionA = (FollowAction) dice.nextInt (8);
            c->launch.actionB = (FollowAction) dice.nextInt (8);
            c->launch.chanceA = dice.nextInt (101);
            c->launch.targetA = 1 + dice.nextInt (3);
            c->launch.loop = dice.nextBool();
            c->launch.followAfter = dice.nextBool() ? 0.0 : 0.25 * dice.nextInt (20);
            c->length = 0.25 * (1 + dice.nextInt (16));
            eng.rebuild();
            if (eng.getSessionStatus (t->id).playing < 0)
                eng.launchSlot (t->id, dice.nextInt (2));
        });
        check (true, "launch settings and lengths changed at random while clips play: it never gets stuck");
    }

    //==========================================================================
    // The assistant's session tool.
    {
        Edit s;
        s.sampleRate = 48000.0;
        s.tempo = 120.0;
        auto lead = s.addTrack (TrackKind::midi, "Lead");
        auto vox = s.addTrack (TrackKind::audio, "Vox");
        Clip arr = midiClip (4.0, { { 48, 0.0, 1.0, 0.8f } }, "Verse riff");
        arr.id = s.newId();
        lead->clips.push_back (arr);
        Engine eng (host, pool, props);
        eng.setEdit (&s);
        FakeDevice dev (2, 2, 0, 0, 256);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();
        assistant::Tools tools (s, eng);
        String status;
        auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
        auto call = [&] (const String& json) { return tools.call ("launch_view", JSON::parse (json), status); };
        s.commitUndoStep();

        auto r = call (R"({"action":"get"})");
        check (! (bool) r["isError"] && JSON::parse (text (r))["note"].toString().contains ("no launch clips yet") && s.scenes.empty(),
               "get on a song with no session says so, and changes nothing");
        const int depth = s.getUndoDepth();
        r = call (R"({"action":"set_clip","track":"Lead","scene":1,"pattern":"C4 E4 G4 C5","length_bars":2,"name":"Arp"})");
        const auto* c = s.slotClip (*lead, 0);
        check (! (bool) r["isError"] && c != nullptr && c->notes.size() == 8 && c->length == 8.0 && c->name == "Arp" && s.scenes.size() == 8
                   && s.getUndoDepth() == depth + 1,
               "set_clip writes notes into a slot (a bar of them looped to fill 2), making the first 8 scenes, in one undo step: " + text (r));
        r = call (R"({"action":"set_clip","track":"Lead","scene":2,"from_clip":)" + String (arr.id) + "}");
        check (! (bool) r["isError"] && s.slotClip (*lead, 1) != nullptr && s.slotClip (*lead, 1)->name == "Verse riff", "from_clip copies an arrangement clip in: " + text (r));
        {
            auto other = s.addTrack (TrackKind::midi, "Second");
            auto audio = s.addTrack (TrackKind::audio, "Tape");
            r = call (R"({"action":"set_clip","track":"Second","scene":2,"from_track":"Lead","from_clip":)" + String (arr.id) + "}");
            check (! (bool) r["isError"] && s.slotClip (*other, 1) != nullptr && s.slotClip (*other, 1)->name == "Verse riff", "...and from another track, with from_track: " + text (r));
            r = call (R"({"action":"set_clip","track":"Tape","scene":2,"from_track":"Lead","from_clip":)" + String (arr.id) + "}");
            check ((bool) r["isError"] && audio->slots.empty() && text (r).contains ("different kinds"), "...but not onto the other kind of track: " + text (r));
            s.removeTrack (audio->id);
            s.removeTrack (other->id);
        }
        r = call (R"({"action":"set_clip","track":"Lead","scene":1,"to_bar":9})");
        check (! (bool) r["isError"] && std::any_of (lead->clips.begin(), lead->clips.end(), [] (const Clip& x) { return x.start == 32.0 && x.name == "Arp"; }),
               "to_bar copies a slot onto the arrangement: " + text (r));
        r = call (R"({"action":"set_launch","track":"Lead","scene":1,"then":"next","or":"again","chance":75,"after":"2 bars","quantize":"1/4","colour":"#e0a040"})");
        c = s.slotClip (*lead, 0);
        check (! (bool) r["isError"] && c->launch.actionA == FollowAction::next && c->launch.actionB == FollowAction::again && c->launch.chanceA == 75
                   && c->launch.followAfter == 8.0 && c->launch.quantize == LaunchQuantize::quarter && c->launch.colour == Colour (0xffe0a040),
               "set_launch sets the follow actions, chance, after, quantize and colour: " + text (r));
        check (text (r).contains ("(75%)"), "and says what the clip will do in plain words");
        r = call (R"({"action":"set_launch","track":"Lead","scene":"2","then":"clip 1"})");
        check (! (bool) r["isError"] && s.slotClip (*lead, 1)->launch.actionA == FollowAction::clip && s.slotClip (*lead, 1)->launch.targetA == 1,
               "\"clip 1\" jumps to row 1");
        r = call (R"({"action":"set_launch","quantize":"2 bars"})");
        check (! (bool) r["isError"] && s.launchQuantize == LaunchQuantize::bars2, "set_launch without a track sets the song's quantize");
        r = call (R"({"action":"scenes","op":"add","name":"Outro"})");
        check (! (bool) r["isError"] && s.scenes.size() == 9 && s.sceneName (8) == "Outro", "scenes add: " + text (r));
        r = call (R"({"action":"scenes","op":"rename","scene":1,"name":"Verse"})");
        check (! (bool) r["isError"] && s.sceneName (0) == "Verse", "scenes rename");
        r = call (R"({"action":"scenes","op":"move","scene":"Verse","to":3})");
        check (! (bool) r["isError"] && s.sceneName (2) == "Verse" && s.slotClip (*lead, 2) != nullptr, "scenes move, by name, with its clips");
        r = call (R"({"action":"scenes","op":"duplicate","scene":3})");
        check (! (bool) r["isError"] && s.scenes.size() == 10 && s.slotClip (*lead, 3) != nullptr, "scenes duplicate");
        r = call (R"({"action":"scenes","op":"remove","scene":4})");
        check (! (bool) r["isError"] && s.scenes.size() == 9 && text (r).contains ("1 clip"), "scenes remove says what went with it: " + text (r));

        // From slot to slot, and a slot's length and name on their own.
        r = call (R"({"action":"set_clip","track":"Lead","scene":6,"from_scene":3})");
        check (! (bool) r["isError"] && s.slotClip (*lead, 5) != nullptr && s.slotClip (*lead, 5)->id != s.slotClip (*lead, 2)->id, "from_scene copies a slot: " + text (r));
        const int movedId = s.slotClip (*lead, 5)->id;
        r = call (R"({"action":"set_clip","track":"Lead","scene":7,"from_scene":6,"move":true})");
        check (! (bool) r["isError"] && s.slotClip (*lead, 5) == nullptr && s.slotClip (*lead, 6) != nullptr && s.slotClip (*lead, 6)->id == movedId,
               "move moves it, and it's still the same clip: " + text (r));
        r = call (R"({"action":"set_clip","track":"Lead","scene":7,"length_bars":4,"name":"Long"})");
        check (! (bool) r["isError"] && s.slotClip (*lead, 6)->length == 16.0 && s.slotClip (*lead, 6)->name == "Long" && ! s.slotClip (*lead, 6)->notes.empty(),
               "length_bars and name alone change just that: " + text (r));
        r = call (R"({"action":"set_clip","track":"Vox","scene":1,"from_scene":7,"from_track":"Lead"})");
        check ((bool) r["isError"] && vox->slots.empty(), "a MIDI clip can't be copied to an audio track: " + text (r));
        r = tools.call ("get_notes", JSON::parse (R"({"track":"Lead","clip":)" + String (movedId) + "}"), status);
        check (! (bool) r["isError"] && text (r).contains ("launch clip") && text (r).contains ("set_clip") && text (r).contains ("8 notes"),
               "get_notes reads a launch clip, and says how to write it back: " + text (r));
        r = tools.call ("drum_pattern", JSON::parse (R"({"track":"Lead","clip":)" + String (movedId) + "}"), status);
        check (! (bool) r["isError"], "drum_pattern works on one: " + text (r).substring (0, 200));
        r = call (R"({"action":"set_clip","track":"Lead","scene":7,"clear":true})");
        check (! (bool) r["isError"] && s.slotClip (*lead, 6) == nullptr, "clear empties the slot");

        const auto grid = JSON::parse (text (call (R"({"action":"get"})")));
        check (grid["scenes"].size() == 9 && grid["tracks"][0]["slots"].size() == 2 && grid["launch_quantize"].toString() == "2 bars",
               "get reads the grid back");
        const auto session = JSON::parse (text (tools.call ("describe_session", var (new DynamicObject()), status)));
        check ((int) session["launch_view"]["clips"] == 2, "describe_session mentions the Launch view");
        const auto track = JSON::parse (text (tools.call ("describe_track", JSON::parse (R"({"track":"Lead"})"), status)));
        check (track["launch_clips"].size() == 2 && track["launch_clips"][0]["does"].toString().isNotEmpty(), "describe_track lists the track's launch clips");

        const int before = s.getUndoDepth();
        r = call (R"({"action":"launch","track":"Lead","scene":"Verse"})");
        AudioBuffer<float> outs (2, 256);
        for (int b = 0; b < 4; ++b)
            eng.audioDeviceIOCallbackWithContext (nullptr, 0, outs.getArrayOfWritePointers(), 2, 256, {});
        check (! (bool) r["isError"] && eng.isPlaying() && eng.getSessionStatus (lead->id).playing == 2 && s.getUndoDepth() == before,
               "launch starts the transport and the clip, and isn't an undo step: " + text (r) + " (playing " + String ((int) eng.isPlaying())
               + ", row " + String (eng.getSessionStatus (lead->id).playing) + ", undo " + String (s.getUndoDepth() - before) + ")");
        r = call (R"({"action":"launch","launch":"back_to_arrangement"})");
        for (int b = 0; b < 2; ++b)
            eng.audioDeviceIOCallbackWithContext (nullptr, 0, outs.getArrayOfWritePointers(), 2, 256, {});
        check (! (bool) r["isError"] && ! eng.isSessionActive(), "back_to_arrangement: " + text (r));
        eng.stop();

        for (auto bad : { R"({"action":"set_clip","track":"Vox","scene":1,"pattern":"C4"})", R"({"action":"set_clip","track":"Lead","scene":40,"pattern":"C4"})",
                          R"({"action":"set_clip","track":"Nobody","scene":1,"pattern":"C4"})", R"({"action":"set_launch","track":"Lead","scene":5,"then":"next"})",
                          R"({"action":"set_launch","track":"Lead","scene":1,"then":"sideways"})", R"({"action":"set_launch","track":"Lead","scene":1,"chance":140})",
                          R"({"action":"set_launch","quantize":"soon"})", R"({"action":"launch","track":"Vox","scene":1})",
                          R"({"action":"scenes","op":"explode","scene":1})", R"({"action":"dance"})", R"({"action":"set_clip","track":"Master","scene":1,"pattern":"C4"})" })
        {
            r = call (bad);
            check ((bool) r["isError"], "refused: " + text (r));
        }
        check (s.getUndoDepth() == before, "refusals change nothing");
        check (assistant::SessionWatch::changesSong ("launch_view", JSON::parse (R"({"action":"set_clip"})"))
                   && ! assistant::SessionWatch::changesSong ("launch_view", JSON::parse (R"({"action":"get"})"))
                   && ! assistant::SessionWatch::changesSong ("launch_view", JSON::parse (R"({"action":"launch"})")),
               "set_clip counts as a change to the song; get and launch don't");
        s.undo();
        check (s.slotClip (*lead, 6) != nullptr && s.slotClip (*lead, 6)->name == "Long", "undo takes the assistant's last change back");
        eng.audioDeviceStopped();
        eng.setEdit (nullptr);
    }
}


//==============================================================================
// The Launch view, part 3 (PLAN-session-view.md): recording what you launch onto the arrangement.
// What's recorded has to play back as the performance played: every note on the same sample, and
// the same audio (apart from the 64-sample fades where an audio clip starts or stops, which the
// arrangement makes inside the clip and the Launch view just after it).

void launchRecordingTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Recording the Launch view to the arrangement" << std::endl;
    const auto noPlugins = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };
    const double spb = 24000.0;   // 120 BPM at 48 kHz
    const int64 bar = 96000;

    auto addLog = [] (Track& t) -> NoteLog*
    {
        auto p = std::make_unique<NoteLog>();
        auto* raw = p.get();
        auto slot = makeTestSlot (std::move (p), "Log");
        slot->description.isInstrument = true;
        t.plugins.push_back (slot);
        return raw;
    };
    auto logOf = [] (Track& t) -> NoteLog*
    {
        for (auto& p : t.plugins)
            if (auto* l = dynamic_cast<NoteLog*> (p->instance.get()))
                return l;
        return nullptr;
    };
    auto midiClip = [] (double beats, std::vector<Note> notes, const String& name)
    {
        Clip c;
        c.kind = ClipKind::midi;
        c.name = name;
        c.length = beats;
        c.notes = std::move (notes);
        return c;
    };
    // Every track's notes as one list: "track pitch on/off @sample".
    auto allNotes = [&] (Edit& e)
    {
        StringArray out;
        for (auto& t : e.tracks)
            if (auto* l = logOf (*t))
                for (auto& ev : l->events)
                    out.add (t->name + " " + String (ev.pitch) + (ev.on ? " on @" : " off @") + String (ev.at));
        return out;
    };
    auto firstDifference = [] (const StringArray& a, const StringArray& b)
    {
        for (int i = 0; i < jmax (a.size(), b.size()); ++i)
            if (a[i] != b[i])
                return "#" + String (i) + ": " + a[i] + " vs " + b[i];
        return String ("none");
    };

    struct Run
    {
        Played out;
        StringArray notes;
        bool lit = true;          // isSessionActive just after the recording stopped
        bool wasRecordingLaunches = false;
        String status;
    };
    /** Plays the edit from the start. With `record`, Record is pressed first (so what's launched is
        written when it stops, at `total`), and `each` runs before every block (launches). */
    auto play = [&] (Edit& e, int block, int64 total, bool record, const std::function<void (Engine&, int64)>& each = {},
                     int threads = 1, const std::function<float (int64)>& input = {}) -> Run
    {
        for (auto& t : e.tracks)
            if (auto* l = logOf (*t))
                l->events.clear(), l->held.reset();
        Run run;
        Engine eng (host, pool, props);
        eng.followSeed = 7;
        eng.chanceSeed = 3;
        eng.setProcessingThreads (threads);
        eng.setAlwaysShareWork (threads != 1);
        eng.onStatus = [&run] (const String& s) { run.status = s; };
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, block);
        eng.audioDeviceAboutToStart (&dev);
        for (auto& t : e.allTracks())
            for (auto& p : t->plugins)
                eng.prepareSlot (*p);
        eng.rebuild();
        for (auto& t : e.allTracks())
            t->rtGainValid = false;
        e.insertMarker = 0.0;
        if (record)
            eng.toggleRecord();
        else
            eng.play();
        AudioBuffer<float> outs (2, block), ins (2, block);
        auto render = [&] (int64 done)
        {
            ins.clear();
            if (input)
                for (int i = 0; i < block; ++i)
                    ins.setSample (0, i, input (done + i));
            eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, block, {});
        };
        int64 done = 0;
        for (; done < total; done += block)
        {
            if (each)
                each (eng, done);
            run.wasRecordingLaunches = run.wasRecordingLaunches || eng.isRecordingLaunches();
            render (done);
            run.out.l.insert (run.out.l.end(), outs.getReadPointer (0), outs.getReadPointer (0) + block);
            run.out.r.insert (run.out.r.end(), outs.getReadPointer (1), outs.getReadPointer (1) + block);
        }
        run.out.l.resize ((size_t) total);
        run.out.r.resize ((size_t) total);
        if (record && eng.isRecording())
        {
            eng.toggleRecord();   // stops recording; the transport rolls on
            render (done);        // ...and Back to Arrangement lands
            run.lit = eng.isSessionActive();
        }
        for (auto& t : e.tracks)
            if (auto* l = logOf (*t))
                l->events.erase (std::remove_if (l->events.begin(), l->events.end(), [total] (const NoteLog::Event& ev) { return ev.at >= total; }),
                                 l->events.end());
        run.notes = allNotes (e);
        eng.stop();
        eng.audioDeviceStopped();
        eng.setEdit (nullptr);
        return run;
    };
    // Runs `fn` in the block that contains sample `at` (launches go in at a block's start).
    auto inBlock = [] (int64 done, int block, int64 at) { return done <= at && at < done + block; };

    //==========================================================================
    // MIDI: launches on the bar and right away, follow actions by chance, a one-shot, a stop in
    // the middle of a loop, Back to Arrangement, and arrangement notes held across all of it.
    auto makeMidiSong = [&] (Edit& e)
    {
        e.sampleRate = 48000.0;
        e.tempo = 120.0;
        e.workDir = dir.getChildFile ("Launch Recording MIDI");
        e.ensureScenes();
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto bass = e.addTrack (TrackKind::midi, "Bass");
        auto pad = e.addTrack (TrackKind::midi, "Pad");
        for (auto* t : { keys.get(), bass.get(), pad.get() })
            addLog (*t);
        // The arrangement: a note every bar on Keys, one held over the launch at bar 2 and one
        // over Back to Arrangement; a note every 2 beats on Bass; Pad is never launched.
        std::vector<Note> kn, bn, pn;
        for (int b = 0; b < 8; ++b)
            kn.push_back ({ 40, b * 4.0, 1.0, 0.7f });
        kn.push_back ({ 41, 2.0, 4.0, 0.7f });
        kn.push_back ({ 42, 22.0, 4.0, 0.7f });
        for (int b = 0; b < 16; ++b)
            bn.push_back ({ 30, b * 2.0, 1.0, 0.7f });
        for (int b = 0; b < 8; ++b)
            pn.push_back ({ 50 + b, b * 4.0 + 0.5, 3.0, 0.6f });
        for (auto [t, notes] : { std::pair { keys.get(), &kn }, std::pair { bass.get(), &bn }, std::pair { pad.get(), &pn } })
        {
            Clip c = midiClip (32.0, *notes, t->name);
            c.id = e.newId();
            t->clips.push_back (c);
        }
        // Keys: A loops a bar (with a note held over its loop point), B is 2 beats that play again
        // or move on by chance, C is a one-shot that launches right away.
        e.setSlotClip (*keys, 0, midiClip (4.0, { { 60, 0.0, 1.0, 0.8f }, { 64, 1.5, 3.0, 0.8f } }, "A"));
        Clip b = midiClip (2.0, { { 67, 0.0, 0.5, 0.8f }, { 69, 1.0, 0.5, 0.8f } }, "B");
        b.launch.actionA = FollowAction::again;
        b.launch.actionB = FollowAction::next;
        b.launch.chanceA = 50;
        e.setSlotClip (*keys, 1, b);
        Clip c = midiClip (3.0, { { 72, 0.0, 2.5, 0.8f }, { 74, 2.75, 1.0, 0.8f } }, "C");
        c.launch.loop = false;
        c.launch.quantize = LaunchQuantize::none;
        e.setSlotClip (*keys, 2, c);
        // Bass: a 2-bar line.
        e.setSlotClip (*bass, 0, midiClip (8.0, { { 36, 0.0, 2.0, 0.8f }, { 38, 4.0, 3.9, 0.8f } }, "Line"));
        e.commitUndoStep();
    };
    auto midiPerformance = [&] (Edit& e, int block)
    {
        auto keys = e.tracks[0]->id, bass = e.tracks[1]->id;
        return [=] (Engine& eng, int64 done)
        {
            if (done == 0)                       eng.launchSlot (bass, 0);       // right away: the transport just started
            if (inBlock (done, block, 30000))    eng.launchSlot (keys, 0);       // A at bar 2
            if (inBlock (done, block, 150000))   eng.launchSlot (keys, 1);       // B at bar 3, then by chance
            if (inBlock (done, block, 260000))   eng.stopTrackClips (bass);      // at bar 4: half way through its second pass
            if (inBlock (done, block, 300000))   eng.launchSlot (keys, 2);       // C right away (its own quantize)
            if (inBlock (done, block, 420000))   eng.launchSlot (keys, 0);       // A at bar 6
            if (inBlock (done, block, 530000))   eng.backToArrangement();        // right away
        };
    };
    const int64 total = 8 * bar;
    std::vector<Run> performances, replays;
    for (int threads : { 1, 4 })
        for (int block : { 64, 256, 997 })
        {
            Edit e;
            makeMidiSong (e);
            const int depth = e.getUndoDepth();
            auto perf = play (e, block, total, true, midiPerformance (e, block), threads);
            const auto replay = play (e, block, total, false, {}, threads);
            const String which = " (blocks of " + String (block) + ", " + String (threads) + " thread" + (threads > 1 ? "s)" : ")");
            check (perf.wasRecordingLaunches && ! perf.lit, "recording launches, and the tracks go back to the arrangement when it stops" + which);
            check (perf.notes.size() > 40 && perf.notes == replay.notes,
                   "the recorded arrangement plays every note on the same sample as the performance" + which + ": first difference "
                       + firstDifference (perf.notes, replay.notes));
            check (sameSamples (perf.out.l, replay.out.l) && sameSamples (perf.out.r, replay.out.r), "...and sounds the same, sample for sample" + which);
            check (e.getUndoDepth() == depth + 1 && e.getDoneSteps().back().label == "Recorded launches onto the arrangement on \"Keys\" and \"Bass\"",
                   "it's one undo step, labelled: " + e.getDoneSteps().back().label + which);
            if (block == 256 && threads == 1)
            {
                // What it wrote: Bass's 2-bar line once and half again as one clip, notes written out
                // (the one at the stop isn't), its arrangement cleared up to Back to Arrangement.
                auto& bassClips = e.tracks[1]->clips;
                const Clip* line = nullptr;
                for (auto& c : bassClips)
                    if (c.name == "Line")
                        line = &c;
                check (line != nullptr && line->start == 0.0 && line->length == 12.0 && line->notes.size() == 3
                           && line->notes[2].pitch == 36 && line->notes[2].start == 8.0,
                       "a loop's passes become one MIDI clip with the notes written out, cut where it stopped");
                bool cleared = true;
                for (auto& c : bassClips)
                    if (c.name != "Line")
                        cleared = cleared && c.start * spb >= 530000.0 - 256.0;
                check (cleared && bassClips.size() == 2, "the arrangement under it is cleared until Back to Arrangement (and comes back after)");
                StringArray keysClips;
                std::vector<Clip> sorted (e.tracks[0]->clips);
                std::sort (sorted.begin(), sorted.end(), [] (const Clip& a, const Clip& b) { return a.start < b.start; });
                for (auto& c : sorted)
                    keysClips.add (c.name);
                const auto seq = keysClips.joinIntoString (" ");
                check (seq.startsWith ("Keys A B") && seq.endsWith ("C A Keys"), "Keys: its arrangement, A, B (and where its follow actions went), C, A, its arrangement: " + seq);
                check (e.tracks[2]->clips.size() == 1 && e.tracks[2]->clips[0].notes.size() == 8, "a track that wasn't launched is left alone");

                // Undo puts the arrangement back as it was; redo brings the recording back.
                const auto recorded = e.toVar (false);
                e.undo();
                check (e.tracks[0]->clips.size() == 1 && e.tracks[1]->clips.size() == 1 && e.tracks[0]->clips[0].notes.size() == 10
                           && e.slotClip (*e.tracks[0], 1) != nullptr,
                       "undo takes the whole recording back, and leaves the launch clips alone");
                e.redo();
                check (JSON::toString (e.toVar (false)) == JSON::toString (recorded), "redo brings it back");

                // Saved and opened again, it still plays back the same.
                Edit back;
                check (back.loadFrom (recorded, File(), noPlugins).wasOk(), "a recorded song opens again");
                for (auto& t : back.tracks)
                {
                    t->plugins.clear();
                    addLog (*t);
                }
                const auto reopened = play (back, block, total, false);
                check (reopened.notes == perf.notes && sameSamples (perf.out.l, reopened.out.l), "...and plays back as the performance did");
            }
            performances.push_back (std::move (perf));
            replays.push_back (replay);
        }
    for (size_t i = 0; i < 3; ++i)
        check (sameSamples (performances[i].out.l, performances[i + 3].out.l) && sameSamples (replays[i].out.l, replays[i + 3].out.l)
                   && performances[i].notes == performances[i + 3].notes,
               "1 and 4 threads record and play back bit for bit the same (blocks of " + String (i == 0 ? 64 : i == 1 ? 256 : 997) + ")");

    //==========================================================================
    // A count-in: what's launched while it clicks waits, then plays and is recorded from the downbeat.
    {
        const int block = 256;
        Edit e;
        makeMidiSong (e);
        e.insertMarker = 0.0;
        const int keys = e.tracks[0]->id, bass = e.tracks[1]->id;
        Engine eng (host, pool, props);
        eng.setProcessingThreads (1);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, block);
        eng.audioDeviceAboutToStart (&dev);
        for (auto& t : e.allTracks())
            for (auto& p : t->plugins)
                eng.prepareSlot (*p);
        eng.rebuild();
        eng.countInBars = 1;
        const int barBlocks = (int) (bar / block);
        auto clipsNamed = [&e] (int track, const String& name)
        {
            std::vector<Clip> found;
            for (auto& c : e.tracks[(size_t) track]->clips)
                if (c.name == name)
                    found.push_back (c);
            return found;
        };

        eng.toggleRecord();
        runCallbacks (eng, barBlocks / 2);
        eng.launchSlot (bass, 0);
        eng.launchSlot (keys, 2);
        eng.launchSlot (keys, 0);     // a change of mind: the last one counts
        runCallbacks (eng, 1);
        check (eng.isCountingIn() && ! eng.isPlaying() && ! eng.isRecording(), "launching during the count-in doesn't start the song early");
        check (eng.getSessionStatus (bass).queued == 0 && eng.getSessionStatus (keys).queued == 0 && eng.getSessionStatus (bass).playing == -1,
               "...the clips show as waiting to launch");
        eng.play();
        runCallbacks (eng, 1);
        check (eng.isCountingIn() && ! eng.isPlaying(), "Play during the count-in leaves it counting");
        for (int i = 0; i < barBlocks && eng.isCountingIn(); ++i)
            runCallbacks (eng, 1);
        runCallbacks (eng, 1);
        check (eng.isRecording() && eng.isPlaying() && ! eng.isCountingIn(), "recording starts when the count-in ends");
        check (eng.getSessionStatus (bass).playing == 0 && eng.getSessionStatus (keys).playing == 0, "...and the clips start with it");
        runCallbacks (eng, 2 * barBlocks);
        eng.stop();
        runCallbacks (eng, 2);
        const auto line = clipsNamed (1, "Line"), a = clipsNamed (0, "A");
        check (line.size() == 1 && line[0].start == 0.0 && ! line[0].notes.empty() && line[0].notes[0].start == 0.0,
               "a clip launched during the count-in is on the arrangement, from the downbeat");
        check (a.size() == 1 && a[0].start == 0.0 && clipsNamed (0, "C").empty(), "...and so is the last one launched on the other track");
        e.undo();
        eng.rebuild();

        // A scene, with one track's clip stopped again before the downbeat.
        eng.toggleRecord();
        runCallbacks (eng, 20);
        eng.launchScene (0);
        eng.stopTrackClips (keys);
        runCallbacks (eng, 1);
        check (eng.isCountingIn() && eng.getSessionStatus (bass).queued == 0 && eng.getSessionStatus (keys).queued == -1,
               "a scene waits for the count-in too, and a track can be stopped again meanwhile");
        runCallbacks (eng, barBlocks);
        check (eng.isRecording() && eng.getSessionStatus (bass).playing == 0 && eng.getSessionStatus (keys).playing == -1, "...and plays without it");
        eng.stop();
        runCallbacks (eng, 2);
        check (clipsNamed (1, "Line").size() == 1 && clipsNamed (0, "A").empty(), "...and is recorded without it");
        e.undo();
        eng.rebuild();

        // Cancelling the count-in forgets what was waiting: it doesn't start with the next Play.
        for (int how = 0; how < 3; ++how)
        {
            const String by = how == 0 ? "Stop" : how == 1 ? "Record again" : "Space";
            eng.toggleRecord();
            runCallbacks (eng, 20);
            eng.launchSlot (bass, 0);
            if (how != 1)
                runCallbacks (eng, 1);   // (with Record again it's still on its way to the audio thread)
            if (how == 0)      eng.stop();
            else if (how == 1) eng.toggleRecord();
            else               eng.togglePlay();
            runCallbacks (eng, 2);
            check (! eng.isCountingIn() && ! eng.isRecording() && ! eng.isPlaying() && eng.getSessionStatus (bass).queued == -1,
                   by + " cancels the count-in and the clip waiting for it");
            eng.play();
            runCallbacks (eng, 4);
            check (eng.isPlaying() && ! eng.isRecording() && eng.getSessionStatus (bass).playing == -1 && ! eng.getSessionStatus (bass).overriding,
                   "...so the next Play plays the arrangement");
            eng.stop();
            runCallbacks (eng, 2);
        }
        check (clipsNamed (1, "Line").empty(), "nothing was recorded by the cancelled ones");

        // Stop All during the count-in calls off the launches before it, not the ones after.
        eng.toggleRecord();
        runCallbacks (eng, 20);
        eng.launchScene (0);
        eng.stopAllClips();
        eng.launchSlot (keys, 1);
        runCallbacks (eng, 1);
        check (eng.isCountingIn() && eng.getSessionStatus (bass).queued == -1 && eng.getSessionStatus (keys).queued == 1,
               "Stop All during the count-in calls off what was waiting");
        eng.stop();
        runCallbacks (eng, 2);

        // An empty slot on an armed track: the slot's recording waits for the downbeat too.
        e.tracks[1]->arm = true;
        eng.rebuild();
        eng.toggleRecord();
        runCallbacks (eng, 20);
        eng.launchSlot (bass, 1);
        runCallbacks (eng, 1);
        check (eng.isCountingIn() && eng.getSessionStatus (bass).queued == 1 && eng.getSessionStatus (bass).recordQueued,
               "recording into a slot waits for the count-in");
        for (int i = 0; i < barBlocks && eng.isCountingIn(); ++i)
            runCallbacks (eng, 1);
        runCallbacks (eng, 1);
        check (eng.isRecording() && eng.getSessionStatus (bass).recording == 1, "...and starts with the recording");
        eng.stop();
        runCallbacks (eng, 2);
        eng.finishSlotRecordings();
        e.tracks[1]->arm = false;
        eng.rebuild();

        // Another song opened during the count-in: it's cancelled, not carried over.
        eng.toggleRecord();
        eng.launchSlot (bass, 0);
        runCallbacks (eng, 2);
        eng.setEdit (nullptr);
        check (! eng.isCountingIn(), "closing the song cancels the count-in");
        eng.audioDeviceStopped();
    }

    //==========================================================================
    // Audio: a loop's passes (clips that join with no fade), a switch to a warped clip, a stop in the
    // middle of its loop, and the arrangement under it.
    {
        Edit e;
        e.sampleRate = 48000.0;
        e.tempo = 120.0;
        e.workDir = dir.getChildFile ("Launch Recording Audio");
        e.getAudioDir().createDirectory();
        e.ensureScenes();
        std::vector<float> wave ((size_t) bar), bedWave ((size_t) (4 * bar));
        Random r (11);
        for (auto& x : wave)
            x = r.nextFloat() * 0.5f - 0.25f;
        for (auto& x : bedWave)
            x = r.nextFloat() * 0.2f - 0.1f;
        const auto loopFile = writeSampleWav (e.getAudioDir().getChildFile ("loop.wav"), wave);
        const auto bedFile = writeSampleWav (e.getAudioDir().getChildFile ("bed.wav"), bedWave);
        auto loop = e.addTrack (TrackKind::audio, "Loop");
        auto other = e.addTrack (TrackKind::audio, "Other");
        loop->input.channel = other->input.channel = -1;
        auto audioClip = [] (const File& f, double beats)
        {
            Clip c;
            c.kind = ClipKind::audio;
            c.file = f;
            c.name = f.getFileNameWithoutExtension();
            c.length = beats;
            return c;
        };
        for (auto* t : { loop.get(), other.get() })
        {
            Clip bed = audioClip (bedFile, 16.0);
            bed.id = e.newId();
            t->clips.push_back (bed);
        }
        e.setSlotClip (*loop, 0, audioClip (loopFile, 4.0));
        Clip warped = audioClip (loopFile, 3.0);
        e.setClipTempo (warped, 100.0, true);
        warped.length = 3.0;
        e.setSlotClip (*loop, 1, warped);
        auto* sc = e.slotClip (*loop, 1);
        StretchCache& cache = pool.getStretches();
        auto job = cache.get (loopFile, sc->stretchRatio (e.tempo), sc->pitchShift());
        String error;
        check (job != nullptr && cache.waitFor ({ job }, {}, error), "the stretched render is ready (" + error + ")");
        e.commitUndoStep();

        const int block = 256;
        int64 backAt = -1;
        const auto perf = play (e, block, 8 * bar, true, [&] (Engine& eng, int64 done)
        {
            if (done == 0)                       eng.launchSlot (loop->id, 0);
            if (inBlock (done, block, 250000))   eng.launchSlot (loop->id, 1);     // the warped clip, at bar 4
            if (inBlock (done, block, 440000))   eng.stopTrackClips (loop->id);    // at bar 6, in its third pass
            if (inBlock (done, block, 600000))   { backAt = done; eng.backToArrangement(); }
        });
        const auto replay = play (e, block, 8 * bar, false);
        // Where clips start and stop over something else, the fade is in a different place.
        const std::vector<int64> edges { 0, 3 * bar, 5 * bar, backAt };
        auto sameOutsideEdges = [&] (const std::vector<float>& a, const std::vector<float>& b, String& where)
        {
            for (size_t i = 0; i < a.size(); ++i)
            {
                bool nearEdge = false;
                for (auto at : edges)
                    nearEdge = nearEdge || ((int64) i >= at - 64 && (int64) i < at + 64);
                if (! nearEdge && a[i] != b[i])
                {
                    where = String ((int64) i) + " (" + String (a[i]) + " vs " + String (b[i]) + ")";
                    return false;
                }
            }
            return true;
        };
        String where;
        float peak = 0.0f;
        for (size_t i = (size_t) (3 * bar); i < (size_t) (5 * bar); ++i)
            peak = jmax (peak, std::abs (perf.out.l[i]));
        check (peak > 0.1f && sameOutsideEdges (perf.out.l, replay.out.l, where) && sameOutsideEdges (perf.out.r, replay.out.r, where),
               "recorded audio plays back sample for sample, warped too, with no fade between a loop's passes (first difference: " + where + ")");
        int passes = 0, warpedPasses = 0;
        for (auto& c : loop->clips)
        {
            if (c.file == loopFile && ! c.warp) ++passes;
            if (c.file == loopFile && c.warp) ++warpedPasses;
        }
        check (passes == 3 && warpedPasses == 3 && other->clips.size() == 1, "a clip per pass, sharing the slot's file; the other track is left alone");
        check (e.getAudioDir().getNumberOfChildFiles (File::findFiles, "*.wav") == 2, "...and no new audio files");
    }

    //==========================================================================
    // Clips of one file that touch play straight on: a split clip plays as it did before the split.
    {
        Edit e;
        e.sampleRate = 48000.0;
        e.tempo = 120.0;
        e.workDir = dir.getChildFile ("Launch Recording Split");
        std::vector<float> wave ((size_t) (2 * bar));
        Random r (5);
        for (auto& x : wave)
            x = r.nextFloat() * 0.5f - 0.25f;
        const auto file = writeSampleWav (e.getAudioDir().getChildFile ("take.wav"), wave);
        auto t = e.addTrack (TrackKind::audio, "Take");
        t->input.channel = -1;
        Clip c;
        c.kind = ClipKind::audio;
        c.file = file;
        c.length = 8.0;
        c.id = e.newId();
        t->clips.push_back (c);
        const auto whole = play (e, 256, 2 * bar, false);
        e.splitClip (*t, c.id, 4.0);
        const auto split = play (e, 256, 2 * bar, false);
        check (t->clips.size() == 2 && sameSamples (whole.out.l, split.out.l), "a split clip plays sample for sample as it did whole (no dip where it was split)");
    }

    //==========================================================================
    // Arm picks the tracks: an armed track records what's launched on it (or its input, when nothing
    // is), and the others just play along. With nothing armed every track is recorded; nothing
    // launched writes nothing; with no launch clips, Record still asks for an armed track.
    {
        Edit e;
        makeMidiSong (e);
        auto keys = e.tracks[0], bass = e.tracks[1];
        keys->arm = true;
        const auto bassBefore = JSON::toString (e.toVar (false)["tracks"][1]["clips"]);
        e.commitUndoStep();
        auto onKeys = [] (const StringArray& notes)
        {
            StringArray out;
            for (auto& n : notes)
                if (n.startsWith ("Keys "))
                    out.add (n);
            return out;
        };
        const auto perf = play (e, 256, 4 * bar, true, [&] (Engine& eng, int64 done)
        {
            if (done == 0) eng.launchSlot (bass->id, 0);
            if (done == 25600) eng.launchSlot (keys->id, 0);   // at bar 2
        });
        const auto replay = play (e, 256, 4 * bar, false);
        check (JSON::toString (e.toVar (false)["tracks"][1]["clips"]) == bassBefore, "an unarmed track's launches just play along: its arrangement is as it was");
        std::sort (keys->clips.begin(), keys->clips.end(), [] (const Clip& a, const Clip& b) { return a.start < b.start; });
        check (keys->clips.size() == 2 && keys->clips[0].name == "A" && keys->clips[0].start == 4.0 && keys->clips[1].start == 16.0
                   && e.getDoneSteps().back().label == "Recorded launches onto the arrangement on \"Keys\"",
               "the armed track gets what was launched on it, and its arrangement is replaced over the recording, as a take's would be: "
                   + e.getDoneSteps().back().label);
        check (onKeys (perf.notes).size() > 4 && onKeys (perf.notes) == onKeys (replay.notes),
               "an armed track plays its launch clips while it records, and plays back the same: " + firstDifference (onKeys (perf.notes), onKeys (replay.notes)));
    }
    // Arming a track while recording counts from then on: what it launched before stays off the
    // arrangement (its arrangement is kept there), what it plays once armed is written.
    {
        Edit e;
        makeMidiSong (e);
        auto keys = e.tracks[0], bass = e.tracks[1];
        keys->arm = true;
        e.commitUndoStep();
        play (e, 256, 4 * bar, true, [&] (Engine& eng, int64 done)
        {
            if (done == 0) { eng.launchSlot (bass->id, 0); eng.launchSlot (keys->id, 0); }
            if (done == 2 * bar) bass->arm = true;   // at bar 3, mid-recording
        });
        std::sort (bass->clips.begin(), bass->clips.end(), [] (const Clip& a, const Clip& b) { return a.start < b.start; });
        String got;
        for (auto& c : bass->clips)
            got << c.name << "@" << c.start << "+" << c.length << " ";
        check (bass->clips.size() == 3 && bass->clips[0].name == "Bass" && bass->clips[0].start == 0.0 && bass->clips[0].length == 8.0
                   && bass->clips[1].name == "Line" && bass->clips[1].start == 8.0 && bass->clips[1].length == 8.0
                   && bass->clips[2].start == 16.0 && keys->clips.size() == 2,
               "a track armed mid-recording is recorded from when it was armed; before that its arrangement is kept: " + got.trim());
        check (e.getDoneSteps().back().label == "Recorded launches onto the arrangement on \"Keys\" and \"Bass\"",
               "...in the same step: " + e.getDoneSteps().back().label);
    }
    {
        Edit e;
        makeMidiSong (e);
        e.workDir = dir.getChildFile ("Launch Recording Armed");
        auto gtr = e.addTrack (TrackKind::audio, "Gtr");
        gtr->input.channel = 0;
        gtr->arm = true;
        Clip slot;
        slot.kind = ClipKind::audio;
        slot.file = e.getAudioDir().getChildFile ("none.wav");
        slot.length = 4.0;
        e.setSlotClip (*gtr, 0, slot);
        e.commitUndoStep();
        const auto keys = e.tracks[0]->id;
        const auto input = [] (int64 n) { return (float) (n % 100) * 0.001f; };
        play (e, 256, 2 * bar, true, [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (keys, 0); }, 1, input);
        check (gtr->clips.size() == 1 && gtr->clips[0].file != slot.file && gtr->clips[0].file.existsAsFile() && e.tracks[0]->clips.size() == 1,
               "an armed track with nothing launched on it records its input; launches on unarmed tracks aren't written");
        e.undo();
        play (e, 256, 2 * bar, true, [&] (Engine& eng, int64 done) { if (done == 0) eng.launchSlot (gtr->id, 0); }, 1, input);
        check (gtr->clips.size() == 2 && gtr->clips[0].file == slot.file && gtr->clips[1].file == slot.file
                   && e.getAudioDir().getNumberOfChildFiles (File::findFiles, "Gtr*.wav") == 1,
               "one with a clip launched on it keeps the launch (a clip per pass), not its input (the take's file goes)");
        const int depth = e.getUndoDepth();
        gtr->arm = false;
        const auto quiet = play (e, 256, bar, true);
        check (e.getUndoDepth() == depth && e.tracks[0]->clips.size() == 1 && quiet.status.startsWith ("Recording what you launch"),
               "recording with nothing armed records launches; with nothing launched, nothing changes");

        Edit plain;
        plain.sampleRate = 48000.0;
        plain.workDir = dir.getChildFile ("Launch Recording Plain");
        plain.addTrack (TrackKind::midi, "Synth");
        const auto refused = play (plain, 256, 4096, true);
        check (! refused.wasRecordingLaunches && refused.status.startsWith ("Arm a track"), "with no launch clips, Record still asks for an armed track: " + refused.status);
    }

    //==========================================================================
    // The assistant: launches work while the person records, and say they're being recorded;
    // describe_session and describe_track say so too.
    {
        Edit e;
        makeMidiSong (e);
        String toolText, described, track;
        int64 launchedAt = -1;
        {
            // Through play(), with the tools bound to its engine on the first block.
            std::unique_ptr<assistant::Tools> tools;
            String status;
            auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
            play (e, 256, 3 * bar, true, [&] (Engine& en, int64 done)
            {
                if (tools == nullptr && launchedAt < 0)
                    tools = std::make_unique<assistant::Tools> (e, en);
                if (done == 25600)
                {
                    toolText = text (tools->call ("launch_view", JSON::parse (R"({"action":"launch","track":"Keys","scene":1})"), status));
                    described = text (tools->call ("describe_session", JSON::parse ("{}"), status));
                    track = text (tools->call ("describe_track", JSON::parse (R"({"track":"Keys"})"), status));
                    launchedAt = done;
                    tools.reset();
                }
            });
        }
        check (toolText.contains ("goes onto the arrangement when the recording stops"), "launch_view launches while recording, and says it's recorded: " + toolText);
        check ((bool) JSON::parse (described)["transport"]["recording_launches"] && JSON::parse (described)["launch_view"]["recording_launches"].toString().isNotEmpty(),
               "describe_session says Lathe is recording launches");
        check (JSON::parse (track)["launch_recording"].toString().contains ("goes onto its arrangement"), "describe_track says so for the track");
        bool landed = false;
        for (auto& c : e.tracks[0]->clips)
            landed = landed || (c.name == "A" && c.start == 4.0 && c.length == 8.0);
        check (launchedAt > 0 && landed, "the assistant's launch is on the arrangement after the recording");
    }
}

//==============================================================================
// Control surfaces (docs/controllers.md): controller maps, and the APC mini mk2 and APC Key 25 mk2
// on them, with simulated MIDI in and caught MIDI out.

/** Catches what a surface sends to light its pads, and notes any message sent off the message thread. */
struct CaughtLights : control::SurfaceOutput
{
    CaughtLights (std::vector<MidiMessage>& l, std::atomic<int>& off) : log (l), offThread (off) {}
    void send (const MidiMessage& m) override
    {
        if (! MessageManager::getInstance()->isThisTheMessageThread())
            ++offThread;
        log.push_back (m);
    }
    std::vector<MidiMessage>& log;
    std::atomic<int>& offThread;
};

void controlSurfaceTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    using namespace control;
    std::cout << "Control surfaces" << std::endl;

    //==========================================================================
    // Maps: the two built in read, a map round-trips through JSON, and bad maps are refused.
    {
        const auto& maps = builtinMaps();
        check (maps.size() == 3 && maps[0].id == "apc-mini-mk2" && maps[1].id == "apc-key-25-mk2" && maps[2].id == "launchpad-pro-mk3",
               "the APC and Launchpad Pro MK3 maps ship and read");
        check (maps[2].boxColumns() == 8 && maps[2].boxRows() == 8, "the Launchpad's box is 8 x 8");
        check (maps[0].boxColumns() == 8 && maps[0].boxRows() == 8 && maps[1].boxColumns() == 8 && maps[1].boxRows() == 5,
               "the mini's box is 8 x 8, the Key 25's 8 x 5");
        bool same = true;
        for (auto& m : maps)
        {
            Map back;
            const auto text = JSON::toString (toVar (m));
            same = same && parseMap (text, back).wasOk() && JSON::toString (toVar (back)) == text && back.controls.size() == m.controls.size();
        }
        check (same, "a map written out reads back the same");
        Map fromShipped;
        check (parseMap (builtinMapText ("apc-mini-mk2"), fromShipped).wasOk() && fromShipped.inputPorts.contains ("APC mini mk2"),
               "the shipped JSON is the map");

        auto refused = [] (const String& json, const String& word)
        {
            Map m;
            m.name = "untouched";
            const auto r = parseMap (json, m);
            check (r.failed() && r.getErrorMessage().containsIgnoreCase (word) && m.name == "untouched",
                   "refused, with a reason, and nothing half-read: " + r.getErrorMessage());
        };
        const String ok = R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"midi":"note","number":1,"action":"stop_all"}]})";
        Map good;
        check (parseMap (ok, good).wasOk() && good.id == "x" && good.controls[0].action.action == Action::stopAll, "a small map reads");
        refused ("[1,2]", "object");
        refused ("not json", "JSON");
        refused (R"({"name":"X","ports":{"in":["X"]},"controls":[]})", "format");
        refused (R"({"format":2,"name":"X","ports":{"in":["X"]},"controls":[{"number":1,"action":"stop_all"}]})", "newer Lathe");
        refused (R"({"format":1,"name":"X","controls":[{"number":1,"action":"stop_all"}]})", "port");
        refused (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"number":1,"action":"explode"}]})", "explode");
        refused (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"number":1,"channel":17,"action":"play"}]})", "channel");
        refused (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"number":1,"action":"play"},{"number":1,"action":"stop"}]})", "already");
        refused (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"number":120,"columns":8,"rows":2,"row_step":8,"action":"launch_slot"}]})", "past");
        refused (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"midi":"cc","number":7,"kind":"fader","action":"stop_all"}]})", "button");
        refused (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"number":7,"action":"volume"}]})", "fader");
        refused (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"number":7,"action":{"do":"set_mode","group":"g","value":"v"}}]})", "mode group");
        refused (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"number":7,"action":{"do":"launch_slot","track":"master"}}]})", "master");
        check (parseAction ("Back To Arrangement") == Action::backToArrangement && ! parseAction ("nope").has_value()
                   && String (actionName (Action::deviceKnob)) == "device_knob" && allActions().size() == 30,
               "the action list, with permanent names");
        check (portMatches ("*APC mini mk2 Contr*", "APC mini mk2 Control") && portMatches ("APC mini mk2", "apc MINI mk2")
                   && ! portMatches ("APC mini mk2", "APC mini mk2 Notes"),
               "port names match patterns, any case");
        check (apcPaletteIndex (Colours::red) == 5 && apcPaletteIndex (Colour (0xff0000ff)) == 45 && apcPaletteIndex (Colours::black) != 0,
               "colours go to the nearest mk2 palette entry, never to off: red " + String (apcPaletteIndex (Colours::red)));
    }

    //==========================================================================
    // Detection: by port name; the control ports are claimed, the keyboard and Note ports aren't.
    {
        Edit e;
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        std::vector<MidiMessage> log;   // before the surfaces: they write to it until they're gone
        std::atomic<int> off { 0 };
        ControlSurfaces s (e, eng, nullptr);
        s.openOutput = [&] (const String&) { return std::make_unique<CaughtLights> (log, off); };
        s.refresh ({ "Keyboard", "APC mini mk2 Control", "APC mini mk2 Notes", "APC Key 25 mk2 Keys", "APC Key 25 mk2 Control" },
                   { "APC mini mk2 Control", "APC Key 25 mk2 Control" });
        check (s.numDevices() == 2 && s.getDevice (0).inputPort == "APC mini mk2 Control" && s.getDevice (1).inputPort == "APC Key 25 mk2 Control",
               "both APCs are found by their control ports (macOS names)");
        check (s.claimedInputs() == StringArray ({ "APC mini mk2 Control", "APC Key 25 mk2 Control" }),
               "only the control ports are claimed: the Key 25's keyboard and the mini's Note port stay ordinary inputs");
        s.refresh ({ "APC mini mk2", "MIDIIN2 (APC mini mk2)", "APC Key 25 mk2", "MIDIIN2 (APC Key 25 mk2)" },
                   { "APC mini mk2", "MIDIOUT2 (APC mini mk2)", "APC Key 25 mk2", "MIDIOUT2 (APC Key 25 mk2)" });
        check (s.numDevices() == 2 && s.getDevice (0).inputPort == "APC mini mk2" && s.getDevice (0).outputPort == "APC mini mk2"
                   && s.getDevice (1).inputPort == "MIDIIN2 (APC Key 25 mk2)" && s.getDevice (1).outputPort == "MIDIOUT2 (APC Key 25 mk2)",
               "on Windows: the mini's first port, the Key 25's second");
        s.refresh ({ "APC Key 25 mk2 K", "APC Key 25 mk2 C" }, {});
        check (s.numDevices() == 1 && s.getDevice (0).inputPort == "APC Key 25 mk2 C" && s.getDevice (0).outputPort.isEmpty(),
               "on Linux, and with no output port found it works without lights");
        s.refresh ({ "Keyboard" }, {});
        check (s.numDevices() == 0 && s.claimedInputs().isEmpty() && eng.getClaimedMidiInputs().isEmpty(), "unplugged: nothing claimed");
        eng.setEdit (nullptr);
    }

    //==========================================================================
    // The APC mini mk2 against a real engine: pads, the box, Shift modes, faders and lights.
    {
        Edit e;
        e.sampleRate = 48000.0;
        e.tempo = 120.0;
        e.ensureScenes();
        while ((int) e.scenes.size() < 12)
            e.addScene();
        std::vector<std::shared_ptr<Track>> t;
        for (int i = 0; i < 10; ++i)
            t.push_back (e.addTrack (TrackKind::midi, "T" + String (i + 1)));
        auto clip = [] (const String& name)
        {
            Clip c;
            c.kind = ClipKind::midi;
            c.name = name;
            c.length = 4.0;
            c.notes = { { 60, 0.0, 1.0, 0.8f } };
            return c;
        };
        e.setSlotClip (*t[0], 0, clip ("A"));
        e.setSlotClip (*t[1], 0, clip ("B"));
        e.setSlotClip (*t[3], 7, clip ("Low"));
        e.setSlotClip (*t[1], 1, clip ("B2"));
        e.setSlotClip (*t[2], 9, clip ("Deep"));
        e.setSlotClip (*t[5], 2, clip ("Six"));
        t[0]->colour = Colours::red;
        auto ret = e.addTrack (TrackKind::bus, "Verb");

        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, 256);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();
        AudioBuffer<float> ins (2, 256), outs (2, 256);
        ins.clear();
        auto block = [&] (int n = 1) { for (int i = 0; i < n; ++i) eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {}); };

        eng.addSimulatedMidiInput ("apc-in", "APC mini mk2 Control");
        int selected = -1;
        std::vector<MidiMessage> lights;
        std::atomic<int> offThread { 0 };
        ControlSurfaces s (e, eng, nullptr);
        s.getSelectedTrack = [&] { return selected; };
        s.selectTrack = [&] (int id) { selected = id; };
        s.openOutput = [&] (const String&) { return std::make_unique<CaughtLights> (lights, offThread); };
        s.refresh (eng.getMidiInputNames(), { "APC mini mk2 Control" });
        check (s.numDevices() == 1 && eng.getClaimedMidiInputs().contains ("APC mini mk2 Control"), "the mini is found and its port claimed");
        check (! lights.empty() && lights[0].isSysEx() && lights[0].getSysExDataSize() == 10 && lights[0].getSysExData()[3] == 0x60,
               "it gets Akai's introduction message first (F0 47 7F 4F 60 ...)");

        auto note = [] (int n, bool down = true) { return down ? MidiMessage::noteOn (1, n, (uint8) 127) : MidiMessage::noteOff (1, n); };
        auto cc = [] (int n, int v) { return MidiMessage::controllerEvent (1, n, v); };
        auto in = [&] (const MidiMessage& m) { s.handleMidi (0, m); };
        auto press = [&] (int n) { in (note (n)); in (note (n, false)); };
        auto shifted = [&] (int n) { in (note (0x7a)); press (n); in (note (0x7a, false)); };

        // A pad press through the whole path: the MIDI thread's callback queues, the message thread runs it.
        std::thread midiThread ([&] { eng.receiveMidi ("apc-in", note (56)); });
        midiThread.join();
        check (eng.getSessionStatus (t[0]->id).playing < 0, "the MIDI thread only queues: nothing has launched yet");
        s.processPending();
        block();
        check (eng.isPlaying() && eng.getSessionStatus (t[0]->id).playing == 0, "the top-left pad (note 56) launched T1's first clip");
        press (57);
        block (400);
        check (eng.getSessionStatus (t[1]->id).playing == 0, "the next pad along launches T2's");
        press (3);   // bottom row, 4th pad: T4, row 8
        block (400);
        check (eng.getSessionStatus (t[3]->id).playing == 7, "the bottom row is row 8: note 3 launched T4's clip in row 8");

        // Lights: what each state sends.
        auto lastFor = [&] (int number) -> const MidiMessage*
        {
            for (auto it = lights.rbegin(); it != lights.rend(); ++it)
                if (! it->isSysEx() && it->getRawData()[1] == number)
                    return &*it;
            return nullptr;
        };
        auto isLight = [&] (int number, int channel, int velocity)
        {
            auto* m = lastFor (number);
            return m != nullptr && m->isNoteOnOrOff() && m->getChannel() == channel && m->getVelocity() == velocity;
        };
        lights.clear();
        s.updateLights (true);
        check (isLight (56, 10, 5), "a playing clip pulses its colour (red T1: palette 5, channel 10 = pulse 1/4)");
        check (isLight (45, 7, lastFor (45) != nullptr ? lastFor (45)->getVelocity() : -1) && lastFor (45)->getVelocity() > 0,
               "a stopped clip shows its colour at full brightness (channel 7)");
        check (isLight (58, 1, 0), "an empty slot on an unarmed track is off");
        t[4]->arm = true;
        s.updateLights();
        check (isLight (60, 2, 5), "an empty slot on an armed track is dim red (palette 5 at 25%: channel 2)");
        t[4]->arm = false;
        const auto sentBefore = lights.size();
        s.updateLights();
        s.updateLights();
        check (lights.size() == sentBefore + 8, "only what changed is sent again (T5's 8 pads going dark)");
        press (49);   // T2's row 2, queued while playing
        block();
        s.updateLights();
        check (isLight (49, 14, lastFor (49)->getVelocity()) && eng.getSessionStatus (t[1]->id).queued == 1, "a queued clip blinks (channel 14)");
        check (isLight (0x70, 1, 1), "scene 1's button is lit: clips play in that row");
        check (isLight (0x64, 1, 1) && isLight (0x67, 1, 1) && isLight (0x68, 1, 0), "the track buttons (Clip Stop) light for tracks that play");

        // Lights never come from the audio thread.
        const auto beforeAudio = lights.size();
        std::thread audio ([&] { block (40); });
        audio.join();
        check (lights.size() == beforeAudio && offThread == 0, "no light is sent while the audio thread plays, and none off the message thread");

        // Shift + the arrows move the box; the pads then play other tracks and rows.
        shifted (0x6b);   // Right
        check (s.getDevice (0).trackOffset == 1, "Shift + the right arrow moves the box one track along");
        shifted (0x69);   // Down
        shifted (0x69);
        check (s.getDevice (0).rowOffset == 2, "Shift + the down arrow moves it a scene down, twice");
        press (56 + 1);   // the box's track 2, row 1 = T3, row 3... empty, unarmed: a stop
        press (56 - 7 * 8 + 1);   // bottom row, 2nd pad = T3, row 10 ("Deep")
        block (400);
        check (eng.getSessionStatus (t[2]->id).playing == 9, "after the move the bottom pad of column 2 launched T3's row 10");
        for (int i = 0; i < 6; ++i) shifted (0x6b);
        check (s.getDevice (0).trackOffset == 2, "the box stops at the last tracks (10 tracks, 8 wide)");
        in (note (0x7a));
        s.updateLights();
        check (isLight (0x6b, 1, 0) && isLight (0x6a, 1, 1), "with Shift held, the arrows light where the box can still go");
        in (note (0x7a, false));
        check (s.moveBox (0, 0, 0) && s.describeBox (0) == "tracks 1-8 (T1 to T8), scenes 1-8", "moveBox puts it back: " + s.describeBox (0));

        // Shift + the scene buttons pick what the track buttons do.
        shifted (0x71);   // Solo
        check (s.getDevice (0).modes.at ("buttons") == "solo" && eng.getSessionStatus (t[0]->id).playing == 0,
               "Shift + scene 2 picks Solo, and launches nothing");
        press (0x64);
        check (t[0]->solo.load(), "then track button 1 solos T1");
        s.updateLights();
        check (isLight (0x64, 1, 1), "and its light shows it");
        press (0x65);
        check (t[1]->solo.load() && ! t[0]->solo.load(), "solo is one track at a time, as clicking S is");
        shifted (0x72);   // Mute
        press (0x66);
        check (t[2]->mute.load(), "Shift + scene 3, then track button 3, mutes T3");
        shifted (0x73);   // Rec Arm
        press (0x67);
        check (t[3]->arm.load(), "Shift + scene 4, then track button 4, arms T4");
        shifted (0x74);   // Select
        press (0x68);
        check (selected == t[4]->id, "Shift + scene 5, then track button 5, selects T5");
        in (note (0x7a));
        s.updateLights();
        check (isLight (0x74, 1, 1) && isLight (0x70, 1, 0), "with Shift held, the scene buttons show the mode");
        in (note (0x7a, false));
        shifted (0x75);   // Drum: the APC itself switches mode; Lathe does nothing
        check (s.getDevice (0).modes.at ("buttons") == "select", "Shift + Drum or Note leaves Lathe alone (the APC switches itself)");
        shifted (0x70);   // back to Clip Stop
        press (0x64);
        block (400);
        check (eng.getSessionStatus (t[0]->id).playing < 0, "in Clip Stop mode track button 1 stops T1");
        shifted (0x77);   // Stop All Clips
        block();
        check (eng.getSessionStatus (t[1]->id).stopQueued, "Shift + scene 8 stops every clip");
        block (400);

        // Faders: the box's tracks, and the master; they pick up.
        e.commitUndoStep();
        const int depth = e.getUndoDepth();
        in (cc (0x30, 10));
        check (std::abs (t[0]->volumeDb.load()) < 0.001f, "fader 1 far below T1's level (0 dB) does nothing yet");
        in (cc (0x30, 60));
        check (std::abs (t[0]->volumeDb.load()) < 0.001f, "...nor while it's still below");
        in (cc (0x30, 100));
        check (std::abs (t[0]->volumeDb.load() - faderPosToDb (100.0f / 127.0f)) < 0.01f, "passing the level picks it up: T1 follows the fader");
        in (cc (0x30, 80));
        check (std::abs (t[0]->volumeDb.load() - faderPosToDb (80.0f / 127.0f)) < 0.01f, "and keeps following it");
        e.commitUndoStep();
        check (e.getUndoDepth() == depth + 1, "a fader move is one undo step, as the mouse's: " + e.getDoneSteps().back().label);
        e.undo();
        check (std::abs (t[0]->volumeDb.load()) < 0.001f, "undo puts T1 back at 0 dB");
        in (cc (0x30, 90));
        check (std::abs (t[0]->volumeDb.load()) < 0.001f, "after undo the fader has to pick it up again");
        in (cc (0x37, 96));
        check (std::abs (t[7]->volumeDb.load() - faderPosToDb (96.0f / 127.0f)) < 0.01f, "fader 8 is T8, picked up next to its level");
        in (cc (0x38, 95));
        in (cc (0x38, 40));
        check (std::abs (e.master->volumeDb.load() - faderPosToDb (40.0f / 127.0f)) < 0.01f, "the 9th fader is the master");
        shifted (0x6b);
        in (cc (0x37, 110));   // moving away from T9's level (0 dB = 95): it doesn't pass it
        check (std::abs (t[8]->volumeDb.load()) < 0.001f && std::abs (t[7]->volumeDb.load() - faderPosToDb (96.0f / 127.0f)) < 0.01f,
               "after a box move fader 8 is T9, and waits to pick it up");
        s.moveBox (0, 0, 0);

        // Shift + Pan/Send/Device switch the faders.
        shifted (0x65);   // Pan
        in (cc (0x30, 64));
        check (s.getDevice (0).modes.at ("faders") == "pan" && std::abs (t[0]->pan.load() - (64.0f / 127.0f * 2.0f - 1.0f)) < 0.001f,
               "Shift + Pan: fader 1 pans T1 (picked up at the centre)");
        shifted (0x66);   // Send
        in (cc (0x31, 0));
        in (cc (0x31, 70));
        check (t[1]->getSend (ret->id, false) != nullptr && std::abs (t[1]->getSend (ret->id, false)->levelDb.load() - faderPosToDb (70.0f / 127.0f)) < 0.01f,
               "Shift + Send: fader 2 sets T2's send to the return");
        shifted (0x64);   // Volume again

        // Lights off when switched off, and when Lathe quits.
        s.updateLights (true);
        lights.clear();
        s.setEnabled (0, false);
        bool allOff = ! lights.empty();
        for (auto& m : lights)
            allOff = allOff && ! m.isSysEx() && (m.isNoteOnOrOff() ? m.getVelocity() == 0 : m.getControllerValue() == 0);
        check (allOff, "switched off: every lit pad and button goes dark (" + String ((int) lights.size()) + " messages)");
        check (eng.getClaimedMidiInputs().isEmpty(), "...and its port is an ordinary input again");
        const auto offCount = lights.size();
        press (56);
        s.updateLights (true);
        check (lights.size() == offCount, "while off it ignores the pads and sends nothing");
        s.setEnabled (0, true);
        check (eng.getClaimedMidiInputs().contains ("APC mini mk2 Control"), "switched on again, the port is claimed again");

        eng.stop();
        eng.audioDeviceStopped();
        eng.setEdit (nullptr);
    }

    // When Lathe quits (the surfaces go), the pads go dark.
    {
        Edit e;
        e.ensureScenes();
        auto t = e.addTrack (TrackKind::midi, "T");
        Clip c;
        c.kind = ClipKind::midi;
        c.length = 4.0;
        e.setSlotClip (*t, 0, c);
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        std::vector<MidiMessage> lights;
        std::atomic<int> off { 0 };
        {
            ControlSurfaces s (e, eng, nullptr);
            s.openOutput = [&] (const String&) { return std::make_unique<CaughtLights> (lights, off); };
            s.refresh ({ "APC mini mk2" }, { "APC mini mk2" });
            s.updateLights (true);
            lights.clear();
        }
        check (lights.size() == 1 && lights[0].getNoteNumber() == 56 && lights[0].getVelocity() == 0, "quitting turns the lit pad off");
        eng.setEdit (nullptr);
    }

    //==========================================================================
    // The APC Key 25 mk2: 8 x 5 pads, Stop All, Play, and endless knobs picked with Shift.
    {
        Edit e;
        e.sampleRate = 48000.0;
        e.ensureScenes();
        std::vector<std::shared_ptr<Track>> t;
        for (int i = 0; i < 3; ++i)
            t.push_back (e.addTrack (TrackKind::midi, "K" + String (i + 1)));
        Clip c;
        c.kind = ClipKind::midi;
        c.length = 4.0;
        e.setSlotClip (*t[0], 4, c);
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, 256);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();
        std::vector<MidiMessage> lights;   // before the surfaces: they write to it until they're gone
        std::atomic<int> off { 0 };
        ControlSurfaces s (e, eng, nullptr);
        s.openOutput = [&] (const String&) { return std::make_unique<CaughtLights> (lights, off); };
        s.refresh ({ "APC Key 25 mk2 Keys", "APC Key 25 mk2 Control" }, { "APC Key 25 mk2 Control" });
        auto in = [&] (const MidiMessage& m) { s.handleMidi (0, m); };
        auto press = [&] (int n) { in (MidiMessage::noteOn (1, n, (uint8) 127)); in (MidiMessage::noteOff (1, n)); };
        auto shifted = [&] (int n) { in (MidiMessage::noteOn (1, 0x62, (uint8) 127)); press (n); in (MidiMessage::noteOff (1, 0x62)); };
        AudioBuffer<float> ins (2, 256), outs (2, 256);
        ins.clear();
        press (0);   // bottom-left: row 5
        eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {});
        check (eng.getSessionStatus (t[0]->id).playing == 4, "the Key 25's bottom-left pad (note 0) is row 5 of the first track");
        press (0x51);
        eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {});
        check (eng.getSessionStatus (t[0]->id).stopQueued, "Stop All Clips stops them");
        press (0x5b);
        check (! eng.isPlaying(), "Play stops the transport when it's playing");
        press (0x5b);
        check (eng.isPlaying(), "...and plays when it's stopped");
        eng.stop();

        const float before = t[1]->volumeDb.load();
        in (MidiMessage::controllerEvent (1, 0x31, 5));
        const float up = t[1]->volumeDb.load();
        check (up > before && std::abs (dbToFaderPos (up) - (dbToFaderPos (before) + 0.05f)) < 0.001f, "knob 2 turned up 5 steps raises K2 (no pickup: it's endless)");
        in (MidiMessage::controllerEvent (1, 0x31, 123));
        check (std::abs (t[1]->volumeDb.load() - before) < 0.01f, "turned back 5 (123 = -5), it's where it was");
        shifted (0x45);   // Pan
        in (MidiMessage::controllerEvent (1, 0x30, 10));
        check (s.getDevice (0).modes.at ("knobs") == "pan" && std::abs (t[0]->pan.load() - 0.2f) < 0.001f, "Shift + Pan: knob 1 pans K1");
        shifted (0x42);   // Left: nowhere to go
        shifted (0x41);   // Down
        check (s.getDevice (0).rowOffset == 1 && s.getDevice (0).trackOffset == 0, "Shift + the arrows move the box (down one; not left of track 1)");
        shifted (0x53);   // Solo
        press (0x40);
        check (t[0]->solo.load(), "Shift + scene 2 (Solo), then track button 1, solos K1");
        eng.audioDeviceStopped();
        eng.setEdit (nullptr);
    }

    //==========================================================================
    // The Launchpad Pro MK3, in Novation's DAW mode on its DAW port.
    {
        Edit e;
        e.sampleRate = 48000.0;
        e.ensureScenes();
        while ((int) e.scenes.size() < 10)
            e.addScene();
        std::vector<std::shared_ptr<Track>> t;
        for (int i = 0; i < 10; ++i)
            t.push_back (e.addTrack (TrackKind::midi, "L" + String (i + 1)));
        Clip c;
        c.kind = ClipKind::midi;
        c.length = 4.0;
        c.notes = { { 60, 0.0, 1.0, 0.8f } };
        e.setSlotClip (*t[0], 0, c);
        e.setSlotClip (*t[0], 7, c);
        e.setSlotClip (*t[1], 0, c);
        e.setSlotClip (*t[1], 1, c);
        t[0]->colour = Colours::red;
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, 256);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();
        AudioBuffer<float> ins (2, 256), outs (2, 256);
        ins.clear();
        auto block = [&] (int n = 1) { for (int i = 0; i < n; ++i) eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {}); };

        int selected = -1;
        std::vector<MidiMessage> lights;   // before the surfaces: they light it until they're gone
        std::atomic<int> off { 0 };
        ControlSurfaces s (e, eng, nullptr);
        s.getSelectedTrack = [&] { return selected; };
        s.selectTrack = [&] (int id) { selected = id; };
        s.openOutput = [&] (const String&) { return std::make_unique<CaughtLights> (lights, off); };

        s.refresh ({ "LPProMK3 MIDI", "MIDIIN2 (LPProMK3 MIDI)", "MIDIIN3 (LPProMK3 MIDI)" }, { "LPProMK3 MIDI", "MIDIOUT2 (LPProMK3 MIDI)", "MIDIOUT3 (LPProMK3 MIDI)" });
        check (s.numDevices() == 1 && s.getDevice (0).inputPort == "MIDIIN3 (LPProMK3 MIDI)" && s.getDevice (0).outputPort == "MIDIOUT3 (LPProMK3 MIDI)",
               "on Windows the Launchpad is found by its third port (DAW)");
        lights.clear();
        s.refresh ({ "Launchpad Pro MK3 LPProMK3 MIDI", "Launchpad Pro MK3 LPProMK3 DIN", "Launchpad Pro MK3 LPProMK3 DAW" },
                   { "Launchpad Pro MK3 LPProMK3 MIDI", "Launchpad Pro MK3 LPProMK3 DIN", "Launchpad Pro MK3 LPProMK3 DAW" });
        check (s.numDevices() == 1 && s.getDevice (0).map->id == "launchpad-pro-mk3" && s.claimedInputs() == StringArray ({ "Launchpad Pro MK3 LPProMK3 DAW" }),
               "on macOS too; only the DAW port is claimed, so Note mode on its MIDI port still plays instruments");
        auto sysex = [] (const MidiMessage& m) { return String::toHexString (m.getRawData(), m.getRawDataSize()); };
        check (lights.size() >= 2 && sysex (lights[0]) == "f0 00 20 29 02 0e 10 01 f7" && sysex (lights[1]) == "f0 00 20 29 02 0e 00 00 00 00 f7",
               "it's put in DAW mode, on the Session layout");

        auto in = [&] (const MidiMessage& m) { s.handleMidi (0, m); };
        auto pad = [&] (int n) { in (MidiMessage::noteOn (1, n, (uint8) 90)); in (MidiMessage::noteOn (1, n, (uint8) 0)); };
        auto button = [&] (int n) { in (MidiMessage::controllerEvent (1, n, 127)); in (MidiMessage::controllerEvent (1, n, 0)); };
        auto shifted = [&] (int n) { in (MidiMessage::controllerEvent (1, 90, 127)); button (n); in (MidiMessage::controllerEvent (1, 90, 0)); };

        pad (81);
        block();
        check (eng.getSessionStatus (t[0]->id).playing == 0, "the top-left pad (note 81) launches L1's first clip");
        pad (11);
        block (400);
        check (eng.getSessionStatus (t[0]->id).playing == 7, "the bottom-left pad (note 11) is row 8");
        in (MidiMessage::aftertouchChange (1, 82, 100));
        in (MidiMessage::channelPressureChange (1, 100));
        check (eng.getSessionStatus (t[1]->id).playing < 0, "aftertouch from the pads does nothing");
        button (89);
        block (400);
        check (eng.getSessionStatus (t[1]->id).playing == 0, "the top > button launches scene 1");

        auto lastFor = [&] (int status, int number, int skip = 0) -> const MidiMessage*
        {
            for (auto it = lights.rbegin(); it != lights.rend(); ++it)
                if (! it->isSysEx() && (it->getRawData()[0] & 0xf0) == status && it->getRawData()[1] == number && skip-- == 0)
                    return &*it;
            return nullptr;
        };
        s.updateLights (true);
        auto* playing = lastFor (0x90, 81);
        check (playing != nullptr && playing->getChannel() == 3 && playing->getVelocity() == 5, "a playing clip pulses its colour (channel 3, red 5)");
        auto* stopped = lastFor (0x90, 71);
        check (stopped == nullptr || stopped->getVelocity() == 0, "an empty unarmed slot is off");
        pad (72);   // L2's row 2, queued
        block();
        s.updateLights();
        auto* queued = lastFor (0x90, 72);
        auto* before = lastFor (0x90, 72, 1);
        check (queued != nullptr && queued->getChannel() == 2 && before != nullptr && before->getChannel() == 1 && before->getVelocity() == 0,
               "a queued clip flashes (channel 2), set dark first so it flashes against off");
        auto* scene = lastFor (0xb0, 89);
        check (scene != nullptr && scene->getChannel() == 1 && scene->getControllerValue() == 21, "scene 1's > button is green while its row plays");

        button (92);
        check (s.getDevice (0).trackOffset == 1, "the right arrow moves the box one track along, no Shift needed");
        shifted (92);
        check (s.getDevice (0).trackOffset == 2, "Shift + right moves it a whole page, as far as the song goes");
        shifted (91);
        check (s.getDevice (0).trackOffset == 0, "Shift + left goes back a page");
        button (70);
        check (s.getDevice (0).rowOffset == 1, "the down arrow moves it a scene down");
        s.moveBox (0, 0, 0);

        button (101);
        check (selected == t[0]->id, "the Track Select row selects tracks to start with");
        button (3);
        button (102);
        check (t[1]->solo.load() && s.getDevice (0).modes.at ("buttons") == "solo", "Solo, then track select 2, solos L2");
        s.updateLights();
        auto* soloLit = lastFor (0xb0, 3);
        check (soloLit != nullptr && soloLit->getControllerValue() == 21, "the Solo button lights while it's the mode");
        button (3);
        check (s.getDevice (0).modes.at ("buttons") == "select", "pressing Solo again goes back to selecting tracks");
        button (8);
        button (101);
        block (400);
        check (eng.getSessionStatus (t[0]->id).playing < 0, "Stop Clip, then track select 1, stops L1");
        e.commitUndoStep();
        t[2]->volumeDb = -6.0f;
        e.adjusted();
        e.commitUndoStep();
        shifted (1);
        check (std::abs (t[2]->volumeDb.load()) < 0.001f, "Shift + Record Arm is Undo");
        shifted (2);
        check (std::abs (t[2]->volumeDb.load() + 6.0f) < 0.001f, "Shift + Mute is Redo");
        shifted (8);
        block();
        check (eng.getSessionStatus (t[1]->id).stopQueued, "Shift + Stop Clip stops every clip");

        lights.clear();
        s.setEnabled (0, false);
        check (! lights.empty() && sysex (lights.back()) == "f0 00 20 29 02 0e 10 00 f7", "switched off, its lights go dark and it leaves DAW mode");
        eng.stop();
        eng.audioDeviceStopped();
        eng.setEdit (nullptr);
    }

    //==========================================================================
    // The control port is left out of a track's "All" MIDI input; the keyboard isn't.
    {
        Edit e;
        e.sampleRate = 48000.0;
        auto t = e.addTrack (TrackKind::midi, "Keys");
        auto p = std::make_unique<NoteLog>();
        auto* log = p.get();
        auto slot = makeTestSlot (std::move (p), "Log");
        slot->description.isInstrument = true;
        t->plugins.push_back (slot);
        t->monitor = (int) Monitor::in;
        Engine eng (host, pool, props);
        eng.addSimulatedMidiInput ("kbd", "Keyboard");
        eng.addSimulatedMidiInput ("apc", "APC mini mk2 Control");
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, 256);
        eng.audioDeviceAboutToStart (&dev);
        eng.prepareSlot (*slot);
        ControlSurfaces s (e, eng, nullptr);
        s.openOutput = [] (const String&) { return std::unique_ptr<SurfaceOutput>(); };
        s.refresh (eng.getMidiInputNames(), {});
        eng.rebuild();
        AudioBuffer<float> ins (2, 256), outs (2, 256);
        ins.clear();
        auto playBoth = [&]
        {
            log->events.clear();
            for (auto [id, n] : { std::pair<const char*, int> { "kbd", 64 }, { "apc", 56 } })
            {
                auto m = MidiMessage::noteOn (1, n, (uint8) 100);
                m.setTimeStamp (Time::getMillisecondCounterHiRes() * 0.001);
                eng.receiveMidi (id, m);
            }
            for (int i = 0; i < 4; ++i)
                eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {});
            std::set<int> heard;
            for (auto& ev : log->events)
                if (ev.on)
                    heard.insert (ev.pitch);
            return heard;
        };
        auto heard = playBoth();
        check (heard == std::set<int> { 64 }, "on \"All\", the keyboard plays and the APC's pads don't (" + String ((int) heard.size()) + " notes)");
        s.processPending();   // the pad also reached the surface: launching an empty slot on an unarmed track stops it
        s.setEnabled (0, false);
        heard = playBoth();
        check (heard == std::set<int> { 56, 64 }, "with the APC switched off in Settings, its port is an ordinary input again");
        s.setEnabled (0, true);
        t->midiInput = "APC mini mk2 Control";
        eng.rebuild();
        heard = playBoth();
        check (heard == std::set<int> { 56 }, "a track that picks the APC's port by name still hears it");
        eng.receiveMidi ("apc", MidiMessage::createSysExMessage (std::vector<uint8> { 0x47, 0x7f, 0x4f, 0x61, 0x00, 0x09, 0, 0, 0, 0, 0, 0, 0, 0, 100 }.data(), 15));
        s.processPending();
        int masterFader = -1;
        for (size_t i = 0; i < s.getDevice (0).map->controls.size(); ++i)
            if (s.getDevice (0).map->controls[i].message == Control::Message::cc && s.getDevice (0).map->controls[i].number == 0x38)
                masterFader = (int) i;
        check (masterFader >= 0 && s.getDevice (0).pickups.count (masterFader) && s.getDevice (0).pickups.at (masterFader).controllerValue == 100,
               "SysEx reaches the map layer (never tracks): the APC's answer to the introduction says where its faders are");
        eng.audioDeviceStopped();
        eng.setEdit (nullptr);
    }

    //==========================================================================
    // The assistant: describe_session lists the surfaces; launch_view surfaces switches and moves.
    {
        Edit e;
        e.ensureScenes();
        for (int i = 0; i < 12; ++i)
            e.addTrack (TrackKind::midi, "A" + String (i + 1));
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        ControlSurfaces s (e, eng, nullptr);
        s.openOutput = [] (const String&) { return std::unique_ptr<SurfaceOutput>(); };
        assistant::Tools tools (e, eng);
        String status;
        auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
        auto call = [&] (const String& json) { return tools.call ("launch_view", JSON::parse (json), status); };
        check (! tools.describeSession().hasProperty ("control_surfaces"), "with none set up, describe_session doesn't mention surfaces");
        tools.surfaces = &s;
        check (text (call (R"({"action":"surfaces"})")).contains ("No control surface"), "with none plugged in, it says how to get one");
        s.refresh ({ "APC mini mk2" }, { "APC mini mk2" });
        const auto d = tools.describeSession();
        check (d["control_surfaces"].size() == 1 && d["control_surfaces"][0]["surface"].toString() == "APC mini mk2"
                   && (bool) d["control_surfaces"][0]["on"] && d["control_surfaces"][0]["session_box"].toString().startsWith ("tracks 1-8"),
               "describe_session lists the mini, on, with its box: " + d["control_surfaces"][0]["session_box"].toString());
        auto r = call (R"({"action":"surfaces","op":"move_box","track":"A3","scene":2})");
        check (! (bool) r["isError"] && s.getDevice (0).trackOffset == 2 && s.getDevice (0).rowOffset == 0,
               "move_box moves it to A3 (and the 8 scenes keep it at the top): " + text (r));
        r = call (R"({"action":"surfaces","op":"off","surface":"apc-mini-mk2"})");
        check (! (bool) r["isError"] && ! s.getDevice (0).enabled, "op off switches it off: " + text (r));
        check (text (call (R"({"action":"surfaces"})")).contains ("\"on\": false"), "get reads it back as off");
        r = call (R"({"action":"surfaces","op":"on","surface":"Nope"})");
        check ((bool) r["isError"], "an unknown surface is refused: " + text (r));
        r = call (R"({"action":"surfaces","op":"move_box"})");
        check ((bool) r["isError"], "moving a switched-off surface's box is refused: " + text (r));
        call (R"({"action":"surfaces","op":"on"})");
        check (s.getDevice (0).enabled, "op on switches it on again");
        eng.setEdit (nullptr);
    }
}

//==============================================================================
// The Launch view's input row (0.27.1): a 4-track hardware sequencer split across tracks by MIDI
// channel, while clips launch; and launch_view telling the assistant each track's input.
void launchInputTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    std::cout << "Launch view inputs" << std::endl;

    // Two tracks on one sequencer port, on Ch 1 and Ch 2: each hears only its channel, armed and launched.
    {
        Edit e;
        e.sampleRate = 48000.0;
        e.tempo = 120.0;
        e.ensureScenes();
        std::vector<std::shared_ptr<Track>> t;
        std::vector<NoteLog*> logs;
        for (int i = 0; i < 2; ++i)
        {
            auto track = e.addTrack (TrackKind::midi, "Seq " + String (i + 1));
            auto p = std::make_unique<NoteLog>();
            logs.push_back (p.get());
            auto slot = makeTestSlot (std::move (p), "Log");
            slot->description.isInstrument = true;
            track->plugins.push_back (slot);
            track->midiInput = "Sequencer";
            track->midiInputChannel = i + 1;
            track->arm = true;   // monitoring Auto: heard while armed
            Clip c;   // an empty launch clip, so the track plays from the Launch view
            c.kind = ClipKind::midi;
            c.name = "Loop";
            c.length = 4.0;
            e.setSlotClip (*track, 0, c);
            t.push_back (track);
        }
        Engine eng (host, pool, props);
        eng.addSimulatedMidiInput ("seq", "Sequencer");
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, 256);
        eng.audioDeviceAboutToStart (&dev);
        for (auto& track : t)
            eng.prepareSlot (*track->plugins[0]);
        eng.rebuild();
        AudioBuffer<float> ins (2, 256), outs (2, 256);
        ins.clear();
        auto block = [&] (int n) { for (int i = 0; i < n; ++i) eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {}); };

        e.launchQuantize = LaunchQuantize::none;
        eng.launchScene (0);
        block (8);
        check (eng.getSessionStatus (t[0]->id).playing == 0 && eng.getSessionStatus (t[1]->id).playing == 0, "both tracks' launch clips play");

        auto heard = [&] (int track)
        {
            std::set<int> pitches;
            for (auto& ev : logs[(size_t) track]->events)
                if (ev.on)
                    pitches.insert (ev.pitch);
            return pitches;
        };
        auto send = [&]
        {
            for (auto* l : logs)
                l->events.clear();
            // The sequencer's four tracks, one note each: channel n plays pitch 40 + n.
            for (int ch = 1; ch <= 4; ++ch)
            {
                auto m = MidiMessage::noteOn (ch, 40 + ch, (uint8) 100);
                m.setTimeStamp (Time::getMillisecondCounterHiRes() * 0.001);
                eng.receiveMidi ("seq", m);
            }
            block (4);
        };
        send();
        check (heard (0) == std::set<int> { 41 }, "Seq 1 (Ch 1) hears only channel 1's note (" + String ((int) heard (0).size()) + " notes)");
        check (heard (1) == std::set<int> { 42 }, "Seq 2 (Ch 2) hears only channel 2's note (" + String ((int) heard (1).size()) + " notes)");

        t[1]->midiInputChannel = 0;
        eng.rebuild();
        send();
        check (heard (0) == std::set<int> { 41 } && heard (1) == std::set<int> { 41, 42, 43, 44 }, "set to All, Seq 2 hears all four channels again");

        t[0]->arm = false;
        eng.rebuild();
        send();
        check (heard (0).empty(), "unarmed on monitoring Auto, Seq 1 hears nothing while its clip plays");
        eng.setEdit (nullptr);
    }

    // launch_view (get) says each track's input, MIDI channel and monitoring.
    {
        Edit s;
        s.ensureScenes();
        auto seq = s.addTrack (TrackKind::midi, "Seq 3");
        seq->midiInput = "Sequencer";
        seq->midiInputChannel = 3;
        auto vox = s.addTrack (TrackKind::audio, "Vox");
        vox->monitor = (int) Monitor::in;
        s.addTrack (TrackKind::bus, "Verb");
        Engine eng (host, pool, props);
        eng.setEdit (&s);
        assistant::Tools tools (s, eng);
        String status;
        const auto grid = JSON::parse (tools.call ("launch_view", JSON::parse (R"({"action":"get"})"), status)["content"][0]["text"].toString());
        auto named = [&] (const String& name)
        {
            if (auto* a = grid["tracks"].getArray())
                for (auto& t : *a)
                    if (t["track"].toString() == name)
                        return t;
            return var();
        };
        const auto seqOut = named ("Seq 3"), voxOut = named ("Vox"), verbOut = named ("Verb");
        check ((int) seqOut["midi_input_channel"] == 3 && seqOut["input"].toString().contains ("channel 3 only")
                   && seqOut["monitoring"].toString() == "auto",
               "launch_view gives a MIDI track's input, channel and monitoring: " + seqOut["input"].toString());
        check (voxOut.isObject() && ! voxOut.hasProperty ("midi_input_channel") && voxOut["monitoring"].toString() == "in" && voxOut.hasProperty ("input"),
               "...an audio track's input and monitoring, and no MIDI channel");
        check (! verbOut.hasProperty ("input"), "...and no input for a return track");
        eng.setEdit (nullptr);
    }
}

//==============================================================================
// Controller maps of your own (0.28.0, docs/controllers.md): learn, grid fill, map files, controls
// kept from tracks, song mappings and the controller_map tool. Each part is its own small function
// with its Engine on the heap (a long function overflowed MSVC's stack in 0.27.0).
namespace mapping
{
using namespace control;

/** A folder for map files, emptied as it goes. */
struct MapsFolder
{
    MapsFolder() : dir (File::getSpecialLocation (File::tempDirectory).getNonexistentChildFile ("LatheMaps", "")) { dir.createDirectory(); }
    ~MapsFolder() { dir.deleteRecursively(); }
    File dir;
};

/** An Edit with 10 MIDI tracks of one clip each, 8 scenes, and the surfaces on an engine. */
struct Rig
{
    Rig (PluginHost& host, AudioPool& pool, PropertiesFile& props)
    {
        edit = std::make_unique<Edit>();
        edit->sampleRate = 48000.0;
        edit->ensureScenes();
        for (int i = 0; i < 10; ++i)
        {
            auto t = edit->addTrack (TrackKind::midi, "T" + String (i + 1));
            Clip c;
            c.kind = ClipKind::midi;
            c.length = 4.0;
            c.notes = { { 60, 0.0, 1.0, 0.8f } };
            edit->setSlotClip (*t, 0, c);
        }
        engine = std::make_unique<Engine> (host, pool, props);
        engine->setEdit (edit.get());
        maps = std::make_unique<UserMaps> (folder.dir);
        surfaces = std::make_unique<ControlSurfaces> (*edit, *engine, nullptr);
        surfaces->openOutput = [this] (const String&) { return std::make_unique<CaughtLights> (lights, offThread); };
        surfaces->setUserMaps (maps.get());
        surfaces->onLearned = [this] (const String& s) { said = s; };
    }
    ~Rig()
    {
        surfaces.reset();
        engine->setEdit (nullptr);
    }
    /** A message from the controller on `port`, as it arrives. */
    void send (const String& port, const MidiMessage& m)
    {
        const int d = surfaces->learningDevice() >= 0 ? surfaces->learningDevice() : findPort (port);
        if (d >= 0)
            surfaces->handleMidi (d, m);
    }
    int findPort (const String& port) const
    {
        for (int i = 0; i < surfaces->numDevices(); ++i)
            if (surfaces->getDevice (i).inputPort == port)
                return i;
        return -1;
    }
    const Map& map (const String& port) const   { return *surfaces->getDevice (findPort (port)).map; }

    MapsFolder folder;
    std::unique_ptr<Edit> edit;
    std::unique_ptr<Engine> engine;
    std::unique_ptr<UserMaps> maps;
    std::vector<MidiMessage> lights;
    std::atomic<int> offThread { 0 };
    std::unique_ptr<ControlSurfaces> surfaces;
    String said;
};

LearnTarget slotTarget (int track, int row)
{
    LearnTarget t;
    t.action.action = Action::launchSlot;
    t.action.track = { TrackTarget::Kind::boxTrack, track };
    t.action.row = row;
    t.label = "the slot";
    return t;
}

LearnTarget volumeTarget (int track, const Edit& e)
{
    LearnTarget t;
    t.action.action = Action::volume;
    t.action.track = { TrackTarget::Kind::boxTrack, track };
    t.label = "the volume of track " + String (track) + " in the box";
    t.fader = true;
    SongMapping s;
    s.track = e.tracks[(size_t) track - 1]->uid;
    s.target = "volume";
    t.song = s;
    return t;
}

void learnTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    Rig r (host, pool, props);
    r.surfaces->refresh ({ "nanoPAD", "Keyboard" }, { "nanoPAD" });
    check (r.surfaces->numDevices() == 0 && r.surfaces->controllerPorts().size() == 2,
           "a controller with no map is listed as a port, with no map");
    check (r.surfaces->beginLearn ("nanoPAD").wasOk() && r.surfaces->isLearning() && r.maps->maps().size() == 1
               && r.surfaces->mapIdForPort ("nanoPAD") == "nanopad",
           "Map on a controller with no map starts one of your own, which the port then uses");
    check (r.surfaces->claimedInputs().contains ("nanoPAD") && r.engine->getClaimedMidiInputs().contains ("nanoPAD"),
           "while learning, the port reaches no track");

    r.send ("nanoPAD", MidiMessage::noteOn (1, 36, (uint8) 100));
    check (r.map ("nanoPAD").controls.empty() && r.said.contains ("Click something"), "a control moved before anything was clicked asks for a click");

    r.surfaces->setLearnTarget (slotTarget (1, 1));
    r.send ("nanoPAD", MidiMessage::noteOn (1, 36, (uint8) 100));
    r.send ("nanoPAD", MidiMessage::noteOff (1, 36));
    const auto& m = r.map ("nanoPAD");
    check (m.controls.size() == 1 && m.controls[0].message == Control::Message::note && m.controls[0].number == 36
               && m.controls[0].action.action == Action::launchSlot && m.controls[0].action.track.number == 1 && m.controls[0].action.row == 1
               && m.controls[0].kind == Control::Kind::button && m.controls[0].lights.style == Lights::Style::none,
           "click a slot, press a pad: the pad launches that place in the box, with no lights until you give it some");
    check (r.folder.dir.getChildFile ("nanopad.json").existsAsFile(), "the map is saved in its file as it's learned");

    r.send ("nanoPAD", MidiMessage::noteOn (1, 37, (uint8) 100));
    check (r.map ("nanoPAD").controls.size() == 1, "one control per click: another pad does nothing until the next click");

    // A fader in Lathe maps by its place in the box, and the banner says so.
    r.surfaces->setLearnTarget (volumeTarget (3, *r.edit));
    for (int v : { 10, 20, 30, 40 })
        r.send ("nanoPAD", MidiMessage::controllerEvent (1, 7, v));
    const auto& f = r.map ("nanoPAD").controls.back();
    check (f.kind == Control::Kind::fader && f.action.action == Action::volume && f.action.track.kind == TrackTarget::Kind::boxTrack
               && f.action.track.number == 3 && r.said.contains ("place in the session box"),
           "a mixer fader maps by position (track 3 in the box), and says so: " + r.said);

    // An endless knob shows itself by sending the same small steps.
    r.surfaces->setLearnTarget (volumeTarget (4, *r.edit));
    for (int i = 0; i < 4; ++i)
        r.send ("nanoPAD", MidiMessage::controllerEvent (1, 16, 1));
    check (r.map ("nanoPAD").controls.back().kind == Control::Kind::endless, "a knob that sends 1, 1, 1... is learned as endless");

    // A pad can't set a level.
    r.surfaces->setLearnTarget (volumeTarget (5, *r.edit));
    const auto before = r.map ("nanoPAD").controls.size();
    r.send ("nanoPAD", MidiMessage::noteOn (1, 50, (uint8) 100));
    check (r.map ("nanoPAD").controls.size() == before && r.said.contains ("can't set a level"), "a pad clicked onto a fader is refused: " + r.said);

    r.surfaces->endLearn();
    check (! r.surfaces->isLearning() && ! r.engine->getClaimedMidiInputs().contains ("nanoPAD"), "Done: the port isn't held whole any more");
}

void gridTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    Rig r (host, pool, props);
    r.surfaces->refresh ({ "Pads" }, {});
    r.surfaces->beginLearn ("Pads");
    // An APC-style grid: rows numbered across, the top row highest.
    r.surfaces->setLearnTarget (slotTarget (1, 1));
    r.send ("Pads", MidiMessage::noteOn (1, 56, (uint8) 100));
    r.surfaces->setLearnTarget (slotTarget (8, 8));
    r.send ("Pads", MidiMessage::noteOn (1, 7, (uint8) 100));
    {
        const auto& m = r.map ("Pads");
        check (m.controls.size() == 1 && m.controls[0].columns == 8 && m.controls[0].rows == 8 && m.controls[0].number == 56
                   && m.controls[0].columnStep == 1 && m.controls[0].rowStep == -8 && m.controls[0].action.track.number == 1
                   && m.controls[0].action.row == 1 && m.boxColumns() == 8 && m.boxRows() == 8,
               "the first and last pad fill in a regular 8 x 8 grid: " + r.said);
    }
    r.surfaces->endLearn();

    check (learnPosition (r.map ("Pads").controls[0]) == std::make_pair (1, 1), "a grid's place is where it starts");

    // Irregular numbers stay single pads.
    Map empty;
    Control a, b;
    a.number = 10; a.action = slotTarget (1, 1).action;
    b.number = 13; b.action = slotTarget (2, 2).action;
    auto square = fillGrid (a, b, empty);
    check (square && square->columns == 2 && square->rows == 2 && square->columnStep == 1 && square->rowStep == 2,
           "two corners, 10 and 13, make a 2 x 2 grid numbered across: 10 11 / 12 13");
    b.number = 11; b.action = slotTarget (3, 1).action;
    check (! fillGrid (a, b, empty).has_value(), "pads 10 and 11 two tracks apart aren't a regular grid, so they stay as they are");
    b.number = 12;
    auto row = fillGrid (a, b, empty);
    check (row && row->columns == 3 && row->rows == 1 && row->columnStep == 1, "a row: 10, (11), 12 across three tracks");
    // Scene buttons: a column.
    Control s1, s2;
    s1.message = s2.message = Control::Message::cc;
    s1.number = 82; s1.action.action = Action::launchScene; s1.action.row = 1;
    s2.number = 86; s2.action.action = Action::launchScene; s2.action.row = 5;
    auto col = fillGrid (s1, s2, empty);
    check (col && col->rows == 5 && col->columns == 1 && col->rowStep == 1 && col->action.row == 1, "scene buttons fill a column");
    // A grid that would take another control's notes isn't made.
    Map taken;
    Control other;
    other.number = 11;
    taken.controls.push_back (other);
    check (! fillGrid (a, b, taken).has_value(), "a grid never takes another control's messages");

    // A grid from track 3, row 2 launches from there.
    Rig r2 (host, pool, props);
    Map own;
    own.name = "Offset";
    own.id = "offset";
    own.inputPorts = { "Off" };
    Control grid;
    grid.number = 0;
    grid.columns = 2;
    grid.rows = 2;
    grid.rowStep = 2;
    grid.action = slotTarget (3, 2).action;
    own.controls.push_back (grid);
    check (r2.maps->save (own).wasOk(), "a map with an offset grid saves");
    r2.surfaces->refresh ({ "Off" }, {});
    check (r2.surfaces->boxColumns (0) == 4 && r2.surfaces->boxRows (0) == 3, "its box reaches track 4 and row 3");
}

void replaceTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    Rig r (host, pool, props);
    r.surfaces->refresh ({ "Box" }, {});
    r.surfaces->beginLearn ("Box");
    r.surfaces->setLearnTarget (slotTarget (1, 1));
    r.send ("Box", MidiMessage::noteOn (1, 40, (uint8) 100));
    // Already mapped: asked first.
    String asked;
    bool answer = false;
    r.surfaces->askReplace = [&] (const String& q, std::function<void (bool)> reply) { asked = q; reply (answer); };
    LearnTarget play;
    play.action.action = Action::play;
    play.label = "Play";
    r.surfaces->setLearnTarget (play);
    r.send ("Box", MidiMessage::noteOn (1, 40, (uint8) 100));
    check (asked.contains ("already") && r.map ("Box").controls[0].action.action == Action::launchSlot,
           "a control that's already mapped asks before it's replaced, and no keeps it: " + asked);
    answer = true;
    r.surfaces->setLearnTarget (play);
    r.send ("Box", MidiMessage::noteOn (1, 40, (uint8) 100));
    check (r.map ("Box").controls.size() == 1 && r.map ("Box").controls[0].action.action == Action::play, "yes replaces it");
    r.surfaces->askReplace = nullptr;
    r.surfaces->setLearnTarget (slotTarget (2, 1));
    r.send ("Box", MidiMessage::noteOn (1, 40, (uint8) 100));
    check (r.map ("Box").controls[0].action.action == Action::play, "with nobody to ask, nothing is replaced");

    // Two controls on one message can't be in a map at all.
    Map dup = r.map ("Box");
    dup.controls.push_back (dup.controls[0]);
    check (r.surfaces->updateUserMap (dup).failed(), "a map with a duplicate control isn't saved");
    check (r.surfaces->updateUserMap (builtinMaps()[0]).failed(), "a built-in map can't be changed");
}

void levelTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    Rig r (host, pool, props);
    Map m;
    m.name = "Faders";
    m.id = "faders";
    m.inputPorts = { "Faders" };
    Control fader, knob;
    fader.message = knob.message = Control::Message::cc;
    fader.number = 1; fader.kind = Control::Kind::fader;
    fader.action.action = Action::volume; fader.action.track = { TrackTarget::Kind::boxTrack, 1 };
    knob.number = 2; knob.kind = Control::Kind::endless;
    knob.action.action = Action::pan; knob.action.track = { TrackTarget::Kind::boxTrack, 2 };
    m.controls = { fader, knob };
    check (r.maps->save (m).wasOk(), "a map of faders saves");
    r.surfaces->refresh ({ "Faders" }, {});
    check (r.surfaces->numDevices() == 1 && ! r.surfaces->getDevice (0).map->builtin, "one of your maps is used by the port it names");
    auto& t1 = *r.edit->tracks[0];
    t1.volumeDb = 0.0f;   // fader position 0.75
    r.send ("Faders", MidiMessage::controllerEvent (1, 1, 10));
    check (exactlyEqual (t1.volumeDb.load(), 0.0f), "fader pickup: far from the level, it does nothing");
    r.send ("Faders", MidiMessage::controllerEvent (1, 1, 100));
    check (t1.volumeDb.load() > 0.0f, "...until it passes the level, then it takes over");
    auto& t2 = *r.edit->tracks[1];
    t2.pan = 0.0f;
    r.send ("Faders", MidiMessage::controllerEvent (1, 2, 5));
    check (std::abs (t2.pan.load() - 0.1f) < 1.0e-4f, "an endless knob steps from where the level is (5 steps up)");
    r.send ("Faders", MidiMessage::controllerEvent (1, 2, 126));
    check (std::abs (t2.pan.load() - 0.06f) < 1.0e-4f, "...and down (126 is 2 down)");
}

void fileTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    Rig r (host, pool, props);
    r.folder.dir.getChildFile ("broken.json").replaceWithText ("{ not json");
    r.folder.dir.getChildFile ("newer.json").replaceWithText (R"({"format":99,"name":"Future","ports":{"in":["F"]},"controls":[]})");
    r.folder.dir.getChildFile ("code.json").replaceWithText (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"number":1,"action":"rm -rf"}]})");
    r.folder.dir.getChildFile ("good.json").replaceWithText (R"({"format":1,"id":"good","name":"Good","ports":{"in":["G"]},"controls":[]})");
    r.maps->reload();
    check (r.maps->maps().size() == 1 && r.maps->problems().size() == 3, "bad files are left out, the good one is read");
    String reasons;
    for (auto& p : r.maps->problems())
        reasons << p.file.getFileName() << ": " << p.why << " | ";
    check (reasons.contains ("isn't JSON") && reasons.contains ("newer Lathe") && reasons.contains ("isn't an action"),
           "each with its reason: " + reasons);

    String id;
    check (r.maps->importFile (r.folder.dir.getChildFile ("newer.json"), id).getErrorMessage().contains ("newer Lathe"),
           "importing a map from a newer Lathe is refused, with the reason");
    check (r.maps->importFile (r.folder.dir.getChildFile ("broken.json"), id).failed(), "importing a bad file is refused");

    // Export and import: the same map, under a new id when its id is taken.
    auto exported = r.folder.dir.getSiblingFile ("LatheExported.json");
    check (UserMaps::exportTo (*r.maps->find ("good"), exported).wasOk(), "export writes the map's file");
    check (r.maps->importFile (exported, id).wasOk() && id == "good-2" && r.maps->find ("good-2") != nullptr,
           "importing it again gives it a new id, so nothing is overwritten: " + id);
    check (UserMaps::exportTo (builtinMaps()[0], exported).wasOk() && r.maps->importFile (exported, id).wasOk() && id == "apc-mini-mk2-2"
               && r.maps->find (id)->controls.size() == builtinMaps()[0].controls.size(),
           "a built-in map can be exported and comes back in as yours: " + id);
    exported.deleteFile();
    check (r.maps->remove ("good-2").wasOk() && r.maps->find ("good-2") == nullptr, "a map of yours can be deleted");
}

/** A note or CC played into the engine on an input, and the notes a track heard. */
std::set<int> playInto (Engine& eng, NoteLog& log, const String& input, const std::vector<MidiMessage>& msgs)
{
    log.events.clear();
    for (auto m : msgs)
    {
        m.setTimeStamp (Time::getMillisecondCounterHiRes() * 0.001);
        eng.receiveMidi (input, m);
    }
    AudioBuffer<float> ins (2, 256), outs (2, 256);
    ins.clear();
    for (int i = 0; i < 4; ++i)
        eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {});
    std::set<int> heard;
    for (auto& ev : log.events)
        if (ev.on)
            heard.insert (ev.pitch);
    return heard;
}

void keptFromTracksTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    MapsFolder folder;
    auto e = std::make_unique<Edit>();
    e->sampleRate = 48000.0;
    auto t = e->addTrack (TrackKind::midi, "Keys");
    auto p = std::make_unique<NoteLog>();
    auto* log = p.get();
    auto slot = makeTestSlot (std::move (p), "Log");
    slot->description.isInstrument = true;
    t->plugins.push_back (slot);
    t->monitor = (int) Monitor::in;
    auto eng = std::make_unique<Engine> (host, pool, props);
    eng->addSimulatedMidiInput ("ctl", "My Controller");
    eng->setEdit (e.get());
    FakeDevice dev (2, 2, 0, 0, 256);
    eng->audioDeviceAboutToStart (&dev);
    eng->prepareSlot (*slot);
    UserMaps maps (folder.dir);
    Map m;
    m.name = "My Controller";
    m.id = "mine";
    m.inputPorts = { "My Controller" };
    Control pad;
    pad.number = 36;
    pad.action.action = Action::stopAll;
    m.controls = { pad };
    maps.save (m);
    {
        ControlSurfaces s (*e, *eng, nullptr);
        s.openOutput = [] (const String&) { return std::unique_ptr<SurfaceOutput>(); };
        s.setUserMaps (&maps);
        s.refresh (eng->getMidiInputNames(), {});
        eng->rebuild();
        auto heard = playInto (*eng, *log, "ctl", { MidiMessage::noteOn (1, 36, (uint8) 100), MidiMessage::noteOn (1, 60, (uint8) 100) });
        check (heard == std::set<int> { 60 }, "with your map on, its mapped pad (36) doesn't play, the rest of the controller (60) does");
        check (s.claimedInputs().isEmpty(), "...so the port stays part of All (only the built-in maps take a port whole)");

        // A song mapping's control is kept from tracks too.
        SongMapping sm;
        sm.controller = "mine";
        sm.cc = false;
        sm.number = 62;
        sm.kind = "button";
        sm.track = t->uid;
        sm.target = "mute";
        e->setSongMapping (sm);
        s.songMappingsChanged();   // (the timer notices too)
        heard = playInto (*eng, *log, "ctl", { MidiMessage::noteOn (1, 62, (uint8) 100), MidiMessage::noteOn (1, 64, (uint8) 100) });
        check (heard.count (62) == 0, "a song mapping's control doesn't play a note either");

        s.assignMap ("My Controller", {});
        heard = playInto (*eng, *log, "ctl", { MidiMessage::noteOn (1, 36, (uint8) 100) });
        check (heard == std::set<int> { 36 } && s.numDevices() == 0, "with no map picked, it's an ordinary MIDI input again");
    }
    eng->audioDeviceStopped();
    eng->setEdit (nullptr);
}

void songMappingTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    Rig r (host, pool, props);
    // The map: CC 21 is track 1's volume. The song: CC 21 is track 2's pan, and CC 22 a plug-in's Gain.
    Map m;
    m.name = "Knobs";
    m.id = "knobs";
    m.inputPorts = { "Knobs" };
    Control knob;
    knob.message = Control::Message::cc;
    knob.number = 21;
    knob.kind = Control::Kind::endless;
    knob.action.action = Action::volume;
    knob.action.track = { TrackTarget::Kind::boxTrack, 1 };
    m.controls = { knob };
    r.maps->save (m);
    r.surfaces->refresh ({ "Knobs" }, {});
    auto gainPlugin = std::make_unique<ParamGainPlugin>();
    auto* gain = gainPlugin->gain;
    auto slot = makeTestSlot (std::move (gainPlugin), "Gain");
    slot->uid = "p-gain";
    r.edit->tracks[2]->plugins.push_back (slot);
    gain->setValue (0.5f);

    // Learned "this song only".
    r.edit->commitUndoStep();   // where undo starts from
    const int startDepth = r.edit->getUndoDepth();
    r.surfaces->beginLearn ("Knobs");
    LearnTarget pan;
    pan.action.action = Action::pan;
    pan.action.track = { TrackTarget::Kind::boxTrack, 2 };
    pan.label = "pan";
    SongMapping exact;
    exact.track = r.edit->tracks[1]->uid;
    exact.target = "pan";
    pan.song = exact;
    pan.songOnly = true;
    r.surfaces->setLearnTarget (pan);
    r.send ("Knobs", MidiMessage::controllerEvent (1, 21, 1));
    r.edit->commitUndoStep();
    check (r.edit->songMappings.size() == 1 && r.edit->songMappings[0].target == "pan" && r.edit->songMappings[0].controller == "knobs"
               && r.map ("Knobs").controls.size() == 1 && r.map ("Knobs").controls[0].action.action == Action::volume,
           "\"this song only\" goes into the song, and the map stays as it was: " + r.said);
    for (int i = 0; i < 3; ++i)
        r.send ("Knobs", MidiMessage::controllerEvent (1, 21, 1));
    check (r.edit->songMappings[0].kind == "endless", "a song mapping learns endless knobs too");
    r.surfaces->endLearn();
    r.edit->commitUndoStep();

    auto& t1 = *r.edit->tracks[0];
    auto& t2 = *r.edit->tracks[1];
    const float vol = t1.volumeDb.load();
    t2.pan = 0.0f;
    r.send ("Knobs", MidiMessage::controllerEvent (1, 21, 10));
    check (exactlyEqual (t1.volumeDb.load(), vol) && std::abs (t2.pan.load() - 0.2f) < 1.0e-4f,
           "while the song is open, its mapping wins over the map's action for that control");

    SongMapping toGain;
    toGain.controller = "knobs";
    toGain.number = 22;
    toGain.kind = "knob";
    toGain.track = r.edit->tracks[2]->uid;
    toGain.target = "param";
    toGain.plugin = "p-gain";
    toGain.param = Edit::parameterId (*gain);
    r.edit->setSongMapping (toGain);
    r.edit->touched();
    r.edit->commitUndoStep();
    r.surfaces->updateLights();
    r.send ("Knobs", MidiMessage::controllerEvent (1, 22, 64));
    r.send ("Knobs", MidiMessage::controllerEvent (1, 22, 100));
    check (std::abs (gain->getValue() - 100.0f / 127.0f) < 1.0e-3f, "a song mapping turns one exact plug-in parameter (after picking up)");
    check (r.edit->describeTarget (toGain) == "\"T3\" Gain: Gain", "...said in words: " + r.edit->describeTarget (toGain));

    // Save and load.
    const auto saved = r.edit->toVar (false);
    Edit back;
    auto noPlugins = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };
    check (saved["songMappings"].size() == 2 && back.loadFrom (saved, File(), noPlugins).wasOk() && back.songMappings == r.edit->songMappings,
           "song mappings save with the song and load back the same");
    check (! saved.hasProperty ("needs") || (int) saved["needs"] < 4, "no new file format: older Lathes keep them as they are");
    check (cloud::requiredAppVersion (saved) == cloud::requiredAppVersion (Edit().toVar (false))
               || cloud::requiredAppVersion (saved) == Edit::kSessionAppVersion,
           "Cloud doesn't need a newer Lathe for them (an older Lathe keeps them when it saves): " + cloud::requiredAppVersion (saved));
    auto base = saved;
    Edit theirs;
    theirs.loadFrom (saved, File(), noPlugins);
    theirs.tempo = 100.0;
    auto yoursEdit = std::make_unique<Edit>();
    yoursEdit->loadFrom (saved, File(), noPlugins);
    yoursEdit->songMappings.pop_back();
    const auto merged = cloud::mergeProjects (base, yoursEdit->toVar (false), theirs.toVar (false));
    check (merged.conflicts.empty() && merged.project["songMappings"].size() == 1 && (double) merged.project["tempo"] == 100.0,
           "Cloud merges carry your song mappings with their changes");

    // Undo.
    const int depth = r.edit->getUndoDepth();
    r.edit->clearSongMapping (toGain);
    r.edit->touched();
    r.edit->commitUndoStep();
    check (r.edit->songMappings.size() == 1 && r.edit->getUndoDepth() == depth + 1
               && r.edit->getDoneSteps().back().label.contains ("song mapping"),
           "clearing one is an undo step: " + r.edit->getDoneSteps().back().label);
    r.edit->undo();
    check (r.edit->songMappings.size() == 2, "undo brings it back");
    r.edit->goToDepth (startDepth);
    check (r.edit->songMappings.empty(), "undo takes back the learned ones too");
}

void launchpadFaderTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    Rig r (host, pool, props);
    r.surfaces->refresh ({ "LPProMK3 DAW" }, { "LPProMK3 DAW" });
    check (r.surfaces->numDevices() == 1 && r.surfaces->getDevice (0).map->id == "launchpad-pro-mk3", "the Launchpad is found");
    int banks = 0;
    for (auto& msg : r.lights)
        if (msg.isSysEx() && msg.getSysExDataSize() == 5 + 1 + 2 + 32 && msg.getSysExData()[5] == 0x01)
            ++banks;
    check (banks == 4, "hello sets up its four fader banks: " + String (banks));
    r.lights.clear();
    r.send ("LPProMK3 DAW", MidiMessage::controllerEvent (1, 4, 127));   // Volume
    r.send ("LPProMK3 DAW", MidiMessage::controllerEvent (1, 4, 0));
    bool faders = false;
    for (auto& msg : r.lights)
        faders = faders || (msg.isSysEx() && msg.getSysExDataSize() == 9 && msg.getSysExData()[5] == 0x00 && msg.getSysExData()[6] == 0x01);
    check (faders && r.surfaces->getDevice (0).modes.at ("layout") == "volume", "Volume shows the fader layout");
    auto& t1 = *r.edit->tracks[0];
    r.send ("LPProMK3 DAW", MidiMessage::controllerEvent (5, 16, 20));
    check (std::abs (dbToFaderPos (t1.volumeDb.load()) - 20.0f / 127.0f) < 0.01f, "an LED fader goes straight to where it's touched (no pickup)");
    r.lights.clear();
    r.surfaces->updateLights();
    bool shown = false;
    for (auto& msg : r.lights)
        shown = shown || (msg.isController() && msg.getChannel() == 5 && msg.getControllerNumber() == 16 && msg.getControllerValue() == 20);
    check (shown, "its LEDs show the level");
    r.lights.clear();
    r.send ("LPProMK3 DAW", MidiMessage::controllerEvent (1, 4, 127));
    bool session = false;
    for (auto& msg : r.lights)
        session = session || (msg.isSysEx() && msg.getSysExDataSize() == 9 && msg.getSysExData()[6] == 0x00);
    check (session && r.surfaces->getDevice (0).modes.at ("layout") == "session", "Volume again goes back to the clips");
}

/** The Launchpad Pro MK3 behaves as it does with Live's own script, where Lathe can. */
void launchpadLiveTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    Rig r (host, pool, props);
    auto a = r.edit->addTrack (TrackKind::bus, "Verb");
    auto b = r.edit->addTrack (TrackKind::bus, "Delay");
    b->colour = Colours::orange;
    int selected = -1;
    r.surfaces->selectTrack = [&] (int id) { selected = id; };
    r.surfaces->getSelectedTrack = [&] { return selected; };
    r.surfaces->refresh ({ "LPProMK3 DAW" }, { "LPProMK3 DAW" });
    const String port = "LPProMK3 DAW";
    auto cc = [&] (int number, bool down) { r.send (port, MidiMessage::controllerEvent (1, number, down ? 127 : 0)); };
    auto pad = [&] (int note) { r.send (port, MidiMessage::noteOn (1, note, (uint8) 100)); r.send (port, MidiMessage::noteOn (1, note, (uint8) 0)); };
    auto& t = r.edit->tracks;
    auto& d = r.surfaces->getDevice (0);
    r.edit->commitUndoStep();

    // Clear + a pad deletes its clip (top-left pad: track 1, row 1); let go and pads launch again.
    cc (60, true);
    check (d.modes.at ("pad") == "delete", "holding Clear picks the pads' delete mode");
    pad (81);
    cc (60, false);
    check (r.edit->slotClip (*t[0], 0) == nullptr && d.modes.at ("pad") == "launch", "Clear + a pad deletes its clip, and letting go goes back");
    r.edit->undo();
    check (r.edit->slotClip (*t[0], 0) != nullptr, "deleting is an undo step");

    // Duplicate + a pad copies the clip into the next free slot below.
    cc (50, true);
    pad (82);
    cc (50, false);
    check (r.edit->slotClip (*t[1], 1) != nullptr, "Duplicate + a pad copies its clip below");

    // Shift + Duplicate + a pad doubles it.
    cc (90, true);
    cc (50, true);
    cc (90, false);
    pad (83);
    cc (50, false);
    const auto* doubled = r.edit->slotClip (*t[2], 0);
    check (doubled != nullptr && exactlyEqual (doubled->length, 8.0) && doubled->notes.size() == 2 && exactlyEqual (doubled->notes[1].start, 4.0),
           "Shift + Duplicate + a pad doubles the clip, notes and all");
    check (d.modes.at ("pad") == "launch", "letting go of Duplicate after Shift still goes back");

    // Quantise + a pad moves its notes to 1/16s.
    r.edit->slotClip (*t[3], 0)->notes[0].start = 0.1;
    cc (40, true);
    pad (84);
    cc (40, false);
    check (std::abs (r.edit->slotClip (*t[3], 0)->notes[0].start) < 1.0e-9, "Quantise + a pad quantizes its clip");

    // Sends: the > column picks the return, lit in the returns' colours.
    cc (6, true); cc (6, false);
    check (d.modes.at ("layout") == "send", "Sends shows the send faders");
    cc (79, true); cc (79, false);   // the second > button
    check (d.sendIndex == 1, "in Sends, the second > button picks the second return");
    r.lights.clear();
    r.surfaces->updateLights (true);
    bool pulsing = false, colours = false;
    for (auto& msg : r.lights)
    {
        pulsing = pulsing || (msg.isController() && msg.getControllerNumber() == 79 && msg.getChannel() == 3);
        colours = colours || (msg.isController() && msg.getChannel() == 6 && msg.getControllerNumber() == 32 && msg.getControllerValue() > 0);
    }
    check (pulsing, "the picked return's > button pulses");
    check (colours, "the faders take their track's colour (channel 6)");
    r.lights.clear();
    r.surfaces->updateLights (true);
    bool third = false;
    for (auto& msg : r.lights)
        third = third || (msg.isController() && msg.getControllerNumber() == 69 && msg.getControllerValue() > 0);
    check (! third, "a > button with no return is dark");
    cc (6, true); cc (6, false);
    check (d.modes.at ("layout") == "send" && d.sendIndex == 0, "Sends again still moves to the next return");
    juce::ignoreUnused (a);

    // Shift + Track Select selects, whatever the row does.
    cc (1, true); cc (1, false);   // Record Arm
    cc (90, true);
    cc (103, true); cc (103, false);
    cc (90, false);
    check (selected == t[2]->id && ! t[2]->arm.load(), "Shift + Track Select selects the track, even in Record Arm mode");

    // The new actions read and write.
    ActionSpec spec;
    String why;
    check (parseActionSpec (JSON::parse (R"({"do":"hold_mode","group":"pad","value":"delete"})"), spec, why).wasOk()
               && parseActionSpec (toVar (spec), spec, why).wasOk() && spec.action == Action::holdMode && spec.value == "delete",
           "hold_mode reads and writes");
    check (parseActionSpec (JSON::parse (R"({"do":"hold_mode"})"), spec, why).failed(), "hold_mode needs a group and a value");
    check (parseAction ("select_send") && parseAction ("delete_clip") && parseAction ("duplicate_clip") && parseAction ("double_clip")
               && parseAction ("quantize_clip"), "the clip and send actions have names");
}

void toolTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    Rig r (host, pool, props);
    r.surfaces->refresh ({ "nanoKONTROL2", "APC mini mk2" }, {});
    assistant::Tools tools (*r.edit, *r.engine);
    tools.surfaces = r.surfaces.get();
    String status;
    auto text = [] (const var& res) { return res["content"][0]["text"].toString(); };
    auto call = [&] (const String& json) { return tools.call ("controller_map", JSON::parse (json), status); };

    auto res = call (R"({"action":"list"})");
    const auto listed = JSON::parse (text (res));
    check (listed["controllers"].size() == 2 && listed["maps"].size() == 3 && listed["actions"].size() == (int) allActions().size(),
           "list: the ports, every map and every action");
    check ((bool) call (R"({"action":"learn"})")["isError"], "learning is the person's, by hand");
    check ((bool) call (R"({"action":"set_control","map":"apc-mini-mk2","control":{"number":1,"action":"play"}})")["isError"],
           "a built-in map can't be changed");
    res = call (R"({"action":"new_map","port":"nanoKONTROL2","name":"nano"})");
    check (! (bool) res["isError"] && r.surfaces->mapIdForPort ("nanoKONTROL2") == "nano", "new_map starts one for the port: " + text (res));
    res = call (R"({"action":"set_control","map":"nano","control":{"label":"Knob 1","midi":"cc","number":16,"kind":"knob","action":{"do":"pan","track":1}}})");
    check (! (bool) res["isError"] && r.map ("nanoKONTROL2").controls.size() == 1, "set_control adds a control: " + text (res));
    res = call (R"({"action":"set_control","map":"nano","control":{"midi":"cc","number":16,"kind":"knob","action":{"do":"volume","track":1}}})");
    check ((bool) res["isError"] && text (res).contains ("replace"), "one already on that message is refused until replace: " + text (res));
    res = call (R"({"action":"set_control","map":"nano","replace":true,"control":{"midi":"cc","number":16,"kind":"knob","action":{"do":"volume","track":1}}})");
    check (! (bool) res["isError"] && r.map ("nanoKONTROL2").controls.size() == 1
               && r.map ("nanoKONTROL2").controls[0].action.action == Action::volume, "replace: true replaces it");
    res = call (R"({"action":"set_control","map":"nano","control":{"midi":"note","number":40,"action":"launch_slot","lights":{"off":0,"clip":1,"playing":2,"queued":3,"recording":4}}})");
    check (! (bool) res["isError"] && r.map ("nanoKONTROL2").controls[1].lights.lightValue (LightState::recording) == 4, "lights: a value per state");
    res = call (R"({"action":"get","map":"nano"})");
    check (JSON::parse (text (res))["controls"].size() == 2 && text (res).contains ("volume of track 1"), "get reads the controls back in words");
    res = call (R"({"action":"clear_control","map":"nano","index":1})");
    check (! (bool) res["isError"] && r.map ("nanoKONTROL2").controls.size() == 1, "clear_control clears one");

    res = tools.call ("controller_map", JSON::parse (R"({"action":"song_mappings","op":"set","controller":"nano","number":17,"track":"T2","target":"volume","kind":"fader"})"), status);
    check (! (bool) res["isError"] && r.edit->songMappings.size() == 1 && r.edit->canUndo(), "song_mappings set ties a control to this song (an undo step): " + text (res));
    check ((bool) call (R"({"action":"song_mappings","op":"set","controller":"nano","number":18,"track":"T2","target":"param","param":"Cutoff"})")["isError"],
           "a parameter that isn't there is refused");
    check (tools.describeSession()["song_mappings"].size() == 1, "describe_session lists the song's mappings");
    check (JSON::parse (text (call (R"({"action":"song_mappings"})"))).size() == 1, "op get reads them");
    res = call (R"({"action":"song_mappings","op":"clear","controller":"nano","number":17})");
    check (! (bool) res["isError"] && r.edit->songMappings.empty(), "op clear removes it");
    res = call (R"({"action":"assign","port":"nanoKONTROL2","map":"none"})");
    check (! (bool) res["isError"] && r.surfaces->mapIdForPort ("nanoKONTROL2").isEmpty(), "assign none: no map");
    res = call (R"({"action":"delete_map","map":"nano"})");
    check (! (bool) res["isError"] && r.maps->find ("nano") == nullptr, "delete_map deletes it");
    check (assistant::SessionWatch::changesSong ("controller_map", JSON::parse (R"({"action":"song_mappings","op":"set"})"))
               && ! assistant::SessionWatch::changesSong ("controller_map", JSON::parse (R"({"action":"set_control"})")),
           "only song mappings count as changes to the song");
}
} // namespace mapping

void controllerMapTests (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    std::cout << "Controller maps of your own" << std::endl;
    mapping::learnTests (host, pool, props);
    mapping::gridTests (host, pool, props);
    mapping::replaceTests (host, pool, props);
    mapping::levelTests (host, pool, props);
    mapping::fileTests (host, pool, props);
    mapping::keptFromTracksTests (host, pool, props);
    mapping::songMappingTests (host, pool, props);
    mapping::launchpadFaderTests (host, pool, props);
    mapping::launchpadLiveTests (host, pool, props);
    mapping::toolTests (host, pool, props);
}

/** Range selection (0.29.0): copy, cut, delete and paste a range of bars on tracks (clips and
    automation), inside a clip's notes, the range tool, and bouncing a range onto a sampler. */
void rangeTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Range selection" << std::endl;
    auto near = [] (double a, double b, double tol = 1.0e-6) { return std::abs (a - b) <= tol; };
    const auto rdir = dir.getChildFile ("range");
    rdir.createDirectory();
    devices::drumSamplerHooks() = {};
    devices::keysSamplerHooks() = {};

    // The model: clips cut at the edges, automation with them.
    {
        Edit e;
        e.workDir = rdir.getChildFile ("model");
        e.sampleRate = 48000.0;
        e.tempo = 120.0;   // 24000 samples a beat
        auto a = e.addTrack (TrackKind::audio, "Guitar");
        auto b = e.addTrack (TrackKind::midi, "Bass");
        auto c = e.addTrack (TrackKind::audio, "Vox");
        auto ret = e.addTrack (TrackKind::bus, "Verb");
        Clip ac;
        ac.id = e.newId();
        ac.kind = ClipKind::audio;
        ac.file = rdir.getChildFile ("guitar.wav");
        ac.start = 0.0;
        ac.length = 16.0;
        a->clips.push_back (ac);
        Clip mc;
        mc.id = e.newId();
        mc.kind = ClipKind::midi;
        mc.start = 2.0;
        mc.length = 8.0;
        mc.notes = { { 40, 0.0, 1.0, 0.8f }, { 43, 3.5, 1.0, 0.7f }, { 45, 5.0, 0.5, 0.6f } };   // song beats 2, 5.5-6.5 (across 6), 7
        b->clips.push_back (mc);
        auto& vol = e.laneFor (*a, AutoTarget::volume());
        vol.points = { { 0.0, -6.0f, AutoShape::linear, 0.0f }, { 6.0, 0.0f, AutoShape::linear, 0.0f }, { 12.0, -12.0f, AutoShape::linear, 0.0f } };
        a->getSend (ret->id, true)->levelDb = -6.0f;
        auto& send = e.laneFor (*a, AutoTarget::send (ret->uid));
        send.points = { { 0.0, -10.0f, AutoShape::linear, 0.0f }, { 8.0, -20.0f, AutoShape::linear, 0.0f } };
        e.commitUndoStep();
        e.clearUndo();

        const Edit::TimeRange r { 4.0, 8.0, { a->id, b->id } };
        auto block = e.copyRange (r);
        check (block.parts.size() == 2 && near (block.length, 4.0) && block.parts[0].clips.size() == 1 && block.parts[1].clips.size() == 1
                   && block.parts[1].trackOffset == 1,
               "copy: a part per track, its clips cut to the range");
        const auto& pa = block.parts[0].clips[0];
        check (near (pa.start, 0.0) && near (pa.length, 4.0) && pa.sourceOffset == 4 * 24000 && pa.file == ac.file,
               "an audio clip's part starts at the range's start and plays the same audio (offset " + String (pa.sourceOffset) + ")");
        const auto& pm = block.parts[1].clips[0];
        check (near (pm.start, 0.0) && near (pm.length, 4.0) && pm.notes.size() == 2 && near (pm.notes[0].start, 1.5) && near (pm.notes[0].length, 1.0)
                   && near (pm.notes[1].start, 3.0) && pm.notes[1].pitch == 45,
               "a MIDI clip's part keeps the notes in the range, where they were");
        check (block.numLanes() == 2 && block.parts[0].lanes[0].points.size() == 3 && near (block.parts[0].lanes[0].points[1].beat, 2.0)
                   && near (block.parts[0].lanes[0].points[0].value, -2.0f, 1.0e-3) && near (block.parts[0].lanes[0].points[2].value, -4.0f, 1.0e-3),
               "the lanes come with it: the points in the range and the line's value at both edges");

        e.commitUndoStep();
        check (e.deleteRange (r), "delete changes the song");
        e.changed();
        e.commitUndoStep();
        check (a->clips.size() == 2 && near (a->clips[0].end(), 4.0) && near (a->clips[1].start, 8.0) && a->clips[1].sourceOffset == 8 * 24000,
               "delete splits a clip across the range at both edges and leaves a gap");
        check (b->clips.size() == 2 && near (b->clips[0].end(), 4.0) && near (b->clips[1].start, 8.0) && b->clips[1].notes.empty()
                   && b->clips[0].notes.size() == 1,
               "a MIDI clip too: the notes in the range go");
        auto* lane = Edit::findLane (*a, AutoTarget::volume());
        check (near (lane->valueAt (3.0), -3.0f, 1.0e-3) && near (lane->valueAt (9.0), -6.0f, 1.0e-3) && automation::pointsIn (*lane, 4.5, 7.5).empty(),
               "the lane's points in the range go; before and after it plays as it did");
        check (c->clips.empty() && e.getDoneSteps().size() == 1, "tracks outside the range aren't touched; it's one undo step");
        e.undo();
        check (a->clips.size() == 1 && b->clips.size() == 1 && Edit::findLane (*a, AutoTarget::volume())->points.size() == 3, "undo puts it all back");
        e.redo();

        // Paste the copy at beat 20, from the top track.
        e.commitUndoStep();
        auto pasted = e.pasteRange (block, 0, 20.0);
        e.changed();
        e.commitUndoStep();
        check (pasted.clips.size() == 2 && pasted.lanes == 2 && pasted.skippedParts == 0 && pasted.trackIds == std::set<int> { a->id, b->id },
               "paste puts every part on its track");
        const Clip* g = nullptr;
        for (auto& x : a->clips)
            if (near (x.start, 20.0))
                g = &x;
        check (g != nullptr && near (g->length, 4.0) && g->sourceOffset == 4 * 24000, "the audio part lands at the paste point, playing the same audio");
        lane = Edit::findLane (*a, AutoTarget::volume());
        check (near (lane->valueAt (22.0), 0.0f, 1.0e-3) && near (lane->valueAt (20.0), -2.0f, 1.0e-3) && near (lane->valueAt (23.9999), -4.0f, 1.0e-2)
                   && near (lane->valueAt (14.0), -12.0f, 1.0e-3) && near (lane->valueAt (30.0), -12.0f, 1.0e-3),
               "the pasted lane plays what was copied there, and the rest of the lane as before");

        // Pasting over something replaces it.
        e.commitUndoStep();
        pasted = e.pasteRange (block, 0, 0.0);
        e.changed();
        check (near (a->clips.front().start, 0.0) && near (a->clips.front().length, 4.0) && a->clips.front().sourceOffset == 4 * 24000,
               "pasting over clips replaces what's in the span");
        e.undo();

        // On tracks of another kind, parts are left out; a send the track doesn't have is left out.
        pasted = e.pasteRange (block, 1, 40.0);
        check (pasted.skippedParts == 2 && pasted.trackIds.empty(), "parts go only on tracks of their kind (audio, MIDI)");
        Edit::RangeBlock one;
        one.length = 4.0;
        one.parts.push_back (block.parts[0]);
        pasted = e.pasteRange (one, 2, 40.0);
        check (pasted.trackIds == std::set<int> { c->id } && pasted.lanes == 1 && pasted.skippedLanes.size() == 1 && pasted.skippedLanes[0].contains ("Send"),
               "a send lane for a return the track doesn't send to is left out: " + pasted.skippedLanes.joinIntoString (", "));
        e.discardUncommitted();

        // LFO regions: cut at the edges, the waveform staying where it was.
        auto& pan = e.laneFor (*c, AutoTarget::pan());
        pan.points = { { 0.0, 0.0f, AutoShape::linear, 0.0f } };
        auto lfo = automation::defaultLfo (pan.target, 2.25, 10.0);
        lfo.rate = "1/4";
        lfo.depth = 0.8f;
        automation::addLfo (pan, lfo, e.beatsPerBar(), e.tempo);
        std::vector<float> before;
        for (int i = 0; i < 20; ++i)
            before.push_back (pan.playedAt (8.0 + 0.1 * i, e.beatsPerBar(), e.tempo));
        const Edit::TimeRange lr { 4.0, 8.0, { c->id } };
        const auto lblock = e.copyRange (lr);
        check (lblock.parts[0].lanes.size() == 1 && lblock.parts[0].lanes[0].lfos.size() == 1 && near (lblock.parts[0].lanes[0].lfos[0].start, 0.0)
                   && near (lblock.parts[0].lanes[0].lfos[0].end, 4.0),
               "an LFO region over the range is copied, cut to it");
        std::vector<float> copied;
        for (int i = 0; i < 40; ++i)
            copied.push_back (pan.playedAt (4.0 + 0.1 * i, e.beatsPerBar(), e.tempo));
        e.deleteRange (lr);
        auto* pl = Edit::findLane (*c, AutoTarget::pan());
        bool same = pl->lfos.size() == 2 && near (pl->lfos[0].end, 4.0) && near (pl->lfos[1].start, 8.0);
        for (size_t i = 0; same && i < before.size(); ++i)
            same = near (pl->playedAt (8.0 + 0.1 * (double) i, e.beatsPerBar(), e.tempo), before[i], 1.0e-4);
        check (same, "delete cuts an LFO region at the range's edges, and what's left plays as it did");
        e.pasteRange (lblock, 2, 20.0);
        pl = Edit::findLane (*c, AutoTarget::pan());
        same = true;
        for (size_t i = 1; same && i < copied.size(); ++i)
            same = near (pl->playedAt (20.0 + 0.1 * (double) i, e.beatsPerBar(), e.tempo), copied[i], 1.0e-4);
        check (same, "a pasted LFO region plays what was copied, waveform and all");
        e.discardUncommitted();
    }

    // Inside a clip: the piano roll's and Drum Sequencer's range.
    {
        namespace ne = noteedit;
        ne::Notes n { { 60, 0.0, 1.0, 0.8f }, { 62, 1.5, 1.0, 0.8f }, { 64, 2.0, 4.0, 0.8f, 0.5f } };
        const auto copied = ne::copyRange (n, 1.0, 3.0);
        check (copied.size() == 2 && near (copied[0].start, 0.5) && near (copied[0].length, 1.0) && near (copied[1].start, 1.0)
                   && near (copied[1].length, 1.0) && near (copied[1].chance, 0.5f),
               "copyRange: the notes in it, cut at the edges, from the range's start");
        auto erased = n;
        check (ne::eraseRange (erased, 1.0, 3.0) && erased.size() == 2 && near (erased[1].start, 3.0) && near (erased[1].length, 3.0),
               "eraseRange: notes in it go, a note across the edge is cut there");
        auto across = ne::Notes { { 60, 0.0, 8.0, 0.8f } };
        ne::eraseRange (across, 2.0, 4.0);
        check (across.size() == 2 && near (across[0].length, 2.0) && near (across[1].start, 4.0) && near (across[1].length, 4.0),
               "a note across both edges becomes two");
        auto pastedNotes = n;
        const auto added = ne::pasteRange (pastedNotes, copied, 2.0, 4.0, 5.5);
        bool fits = added.size() == 2;
        for (int i : added)
            fits = fits && pastedNotes[(size_t) i].start >= 4.0 && pastedNotes[(size_t) i].start + pastedNotes[(size_t) i].length <= 5.5 + 1.0e-9;
        check (fits && ne::notesInRange (pastedNotes, 4.0, 6.0).size() == 2, "pasteRange replaces the span with the block, kept inside the clip");
        auto split = ne::Notes { { 60, 0.0, 4.0, 0.8f }, { 62, 2.0, 1.0, 0.8f } };
        check (ne::splitAt (split, 2.0) == 1 && split.size() == 3 && ne::notesInRange (split, 0.0, 2.0).size() == 1
                   && ne::notesInRange (split, 2.0, 4.0).size() == 2,
               "splitAt cuts the notes across the beat, leaves one starting there alone");
    }

    // The range tool and bouncing to a sampler.
    {
        Edit e;
        e.workDir = rdir.getChildFile ("tool");
        e.projectFile = e.workDir.getChildFile ("Song.lathe");
        e.sampleRate = 48000.0;
        e.tempo = 120.0;
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, 512);
        eng.audioDeviceAboutToStart (&dev);
        const auto kickWav = writeSampleWav (rdir.getChildFile ("In/Kick.wav"), std::vector<float> (4800, 0.25f));
        const auto* info = [] { for (auto& i : devices::all()) if (i.id == "drumsampler") return &i; return (const devices::Info*) nullptr; }();
        String err;
        auto slot = eng.makeSlot (devices::describe (*info), {}, err);
        auto drums = e.addTrack (TrackKind::midi, "Drums");
        insertPluginAt (*drums, -1, slot);
        auto* d = dynamic_cast<devices::DrumSampler*> (slot->instance.get());
        d->loadPad (0, kickWav);
        d->edited ("Kick");
        Clip mc;
        mc.id = e.newId();
        mc.kind = ClipKind::midi;
        mc.start = 0.0;
        mc.length = 16.0;
        for (int beat = 0; beat < 16; beat += 4)
            mc.notes.push_back ({ 36, (double) beat, 0.25, 1.0f });
        drums->clips.push_back (mc);
        auto other = e.addTrack (TrackKind::midi, "Other");
        eng.prepareSlot (*slot);
        eng.rebuild();
        e.commitUndoStep();
        e.clearUndo();

        assistant::Tools tools (e, eng);
        String status;
        auto text = [] (const var& res) { return res["content"][0]["text"].toString(); };
        auto call = [&] (const String& json) { return tools.call ("range", JSON::parse (json), status); };

        auto res = call (R"({"action":"get"})");
        check (! (bool) res["isError"] && JSON::parse (text (res))["selected_range"]["selected"].equals (false), "get: no range at first");
        check ((bool) call (R"({"action":"cut"})")["isError"], "cut with no range given or selected says so");
        res = call (R"({"action":"select","tracks":["Drums"],"from_bar":2,"to_bar":3})");
        check (! (bool) res["isError"] && near (tools.currentRange().from, 4.0) && near (tools.currentRange().to, 8.0) && ! e.canUndo(),
               "select shows a range (not an undo step): " + text (res));
        res = call (R"({"action":"get"})");
        const auto got = JSON::parse (text (res));
        check (near ((double) got["selected_range"]["from_bar"], 2.0) && got["selected_range"]["tracks"][0]["clips"][0]["in_range"].toString().startsWith ("part"),
               "get reads it back, with the clips in it");
        res = call (R"({"action":"copy"})");
        check (! (bool) res["isError"] && tools.describeClipboard()["tracks"].size() == 1 && ! e.canUndo(), "copy: the selected range onto the clipboard, no undo step");
        res = call (R"({"action":"cut","tracks":["Drums"],"from_bar":3,"to_bar":4})");
        check (! (bool) res["isError"] && drums->clips.size() == 2 && e.getDoneSteps().size() == 1 && e.getDoneSteps().back().byAssistant
                   && e.getDoneSteps().back().label.startsWith ("Cut bar 3 on"),
               "cut takes the range out, one undo step by the assistant: " + text (res));
        res = call (R"({"action":"paste","at_bar":9,"track":"Drums"})");
        check (! (bool) res["isError"] && drums->clips.size() == 3 && e.getDoneSteps().size() == 2, "paste: one undo step: " + text (res));
        check (near (e.insertMarker, 9.0 * e.beatsPerBar()) && tools.currentRange().isEmpty(),
               "after a paste the start marker sits where the pasted bar ends, and nothing is selected");
        check ((bool) call (R"({"action":"paste","track":"Nope"})")["isError"], "paste on a track that isn't there is refused");
        res = call (R"({"action":"delete","tracks":["all"],"from_bar":9,"to_bar":10})");
        check (! (bool) res["isError"] && drums->clips.size() == 2 && e.getDoneSteps().size() == 3, "delete on all tracks: " + text (res));
        check (assistant::SessionWatch::changesSong ("range", JSON::parse (R"({"action":"paste"})"))
                   && ! assistant::SessionWatch::changesSong ("range", JSON::parse (R"({"action":"copy"})")),
               "cut, delete, paste and bounce change the song; get, select and copy don't");
        e.undo();
        e.undo();
        e.undo();

        res = call (R"({"action":"bounce","tracks":["Drums"],"from_bar":1,"to_bar":17,"to_track":"new"})");
        check ((bool) res["isError"] && text (res).contains ("30 seconds"), "a range longer than a pad takes is refused: " + text (res));
        res = call (R"({"action":"bounce","tracks":["Drums"],"from_bar":1,"to_bar":3,"to_track":"Other"})");
        check ((bool) res["isError"], "a track with no sampler is refused");
        const int depth = e.getUndoDepth();
        res = call (R"({"action":"bounce","tracks":["Drums"],"from_bar":1,"to_bar":3,"to_track":"Drums","pad":"snare"})");
        check (! (bool) res["isError"] && d->sampleOn (1) != nullptr, "bounce onto a pad of a Drum Sampler: " + text (res));
        if (auto s = d->sampleOn (1))
        {
            check (s->length() == 8 * 24000 && s->audio.getNumChannels() == 2, "the sample is exactly the range (" + String (s->length()) + " samples)");
            check (std::abs (s->audio.getSample (0, 100)) > 0.05f && std::abs (s->audio.getSample (0, 6000)) < 1.0e-4f
                       && std::abs (s->audio.getSample (0, 4 * 24000 + 100)) > 0.05f,
                   "it's what the track plays there: kicks on beats 1 and 3");
            check (d->fileOn (1).getParentDirectory() == e.getAudioDir() && d->fileOn (1).getFileName().startsWith ("Drums bar"),
                   "the WAV is in the project's Audio folder: " + d->fileOn (1).getFileName());
        }
        check (e.getUndoDepth() == depth + 1 && e.getDoneSteps().back().label.contains ("Snare"), "a bounce is one undo step");
        e.undo();
        check (d->sampleOn (1) == nullptr, "undo takes the sample off the pad");

        const int tracksBefore = (int) e.tracks.size();
        res = call (R"({"action":"bounce","tracks":["Drums"],"from_bar":1,"to_bar":2,"to_track":"new","sampler":"keys"})");
        check (! (bool) res["isError"] && (int) e.tracks.size() == tracksBefore + 1 && e.tracks[1]->name == "Keys Sampler"
                   && bounce::hasKeysSampler (*e.tracks[1]),
               "to_track new makes a track with the sampler, under the range: " + text (res));
        e.undo();
        check ((int) e.tracks.size() == tracksBefore, "undo takes the new track away");

        eng.audioDeviceStopped();
        eng.setEdit (nullptr);
    }
}

/** The tempo lane (0.30.0): the song's tempo over time, and everything that follows it. */
void tempoTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Tempo changes" << std::endl;
    const auto noPlugins = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };
    const double sr = 48000.0;
    const auto tdir = dir.getChildFile ("tempo");
    tdir.createDirectory();
    auto near = [] (double a, double b, double tol = 1.0e-6) { return std::abs (a - b) <= tol; };

    auto newEdit = [&] (Edit& e, double tempo = 120.0)
    {
        e.sampleRate = sr;
        e.tempo = tempo;
        e.workDir = tdir;
        e.ensureScenes();
    };
    auto setLane = [] (Edit& e, std::vector<AutoPoint> points)
    {
        e.retime ([&] { e.tempoLane.points = std::move (points); });
    };
    // 100 to bar 3, a line up to 150 at bar 5, a step to 80 at bar 6, a bend to 200 at bar 7.
    const std::vector<AutoPoint> everything { { 0.0, 100.0f, AutoShape::step, 0.0f }, { 8.0, 100.0f, AutoShape::linear, 0.0f }, { 16.0, 150.0f, AutoShape::step, 0.0f },
                                              { 20.0, 80.0f, AutoShape::curve, 0.6f }, { 24.0, 200.0f, AutoShape::step, 0.0f } };
    auto addLog = [] (Track& t) -> NoteLog*
    {
        auto p = std::make_unique<NoteLog>();
        auto* raw = p.get();
        auto slot = makeTestSlot (std::move (p), "Log");
        slot->description.isInstrument = true;
        t.plugins.push_back (slot);
        return raw;
    };
    auto audioClip = [] (Edit& e, const File& f, double start, double length, int64 offset = 0)
    {
        Clip c;
        c.id = e.newId();
        c.kind = ClipKind::audio;
        c.file = f;
        c.name = f.getFileNameWithoutExtension();
        c.start = start;
        c.length = length;
        c.sourceOffset = offset;
        return c;
    };

    // --- the map: there and back, against adding up tiny pieces of time
    {
        AutoLane lane = Edit::emptyTempoLane();
        double worstBack = 0.0, worstSum = 0.0, worstShape = 0.0;
        bool rising = true;
        const std::vector<std::vector<AutoPoint>> lanes {
            everything,
            { { 0.0, 20.0f, AutoShape::linear, 0.0f }, { 400.0, 400.0f, AutoShape::linear, 0.0f }, { 401.0, 20.0f, AutoShape::step, 0.0f } },
            { { 5.0, 400.0f, AutoShape::curve, -0.9f }, { 5.5, 20.0f, AutoShape::curve, 0.9f }, { 64.0, 300.0f, AutoShape::linear, 0.0f }, { 64.0625, 60.0f, AutoShape::step, 0.0f } },
            { { 4.0, 120.0f, AutoShape::linear, 0.0f }, { 4000.0, 120.001f, AutoShape::linear, 0.0f }, { 4001.0, 121.0f, AutoShape::step, 0.0f } } };
        for (auto& points : lanes)
        {
            lane.points = points;
            const auto map = automation::tempoMap (lane, 120.0, sr);
            const double end = points.back().beat + 20.0;
            double sum = 0.0, lastPos = -1.0;
            const int n = 200000;
            for (int i = 0; i <= n; ++i)
            {
                const double beat = end * i / n, step = end / n;
                const double pos = map.positionAt (beat);
                rising = rising && pos > lastPos;
                lastPos = pos;
                worstBack = jmax (worstBack, std::abs (map.beatAt (pos) - beat));
                if (i % 1000 == 0)
                    worstSum = jmax (worstSum, std::abs (sum - pos) / jmax (sr, pos));
                sum += step * sr * 60.0 / map.bpmAt (beat + step * 0.5);
                worstShape = jmax (worstShape, std::abs (map.bpmAt (beat) - (double) lane.valueAt (beat)) / map.bpmAt (beat));
            }
            check (map.bpmAt (0.0) == (double) points.front().value || near (map.bpmAt (0.0), points.front().value, 1.0e-4), "before the first point its tempo applies");
        }
        check (worstBack < 1.0e-6 && rising, "beats to samples and back, over steps, lines, bends and 20 to 400 BPM (worst " + String (worstBack, 12) + " beats)");
        check (worstSum < 1.0e-4, "...and the samples are what the tempo adds up to (worst " + String (worstSum * 100.0, 5) + "%)");
        check (worstShape < 0.01, "bends cut into lines stay on the lane (worst " + String (worstShape * 100.0, 3) + "%)");

        const TempoMap plain (123.7, sr);
        bool same = true;
        const double spb = sr * 60.0 / 123.7;
        for (int i = 0; i < 100000; ++i)
            same = same && plain.samplesAt (i * 0.37) == (int64) std::llround (i * 0.37 * spb);
        check (plain.isConstant() && same, "one tempo is the same sum as always");
        lane.points = { { 7.0, 90.0f, AutoShape::linear, 0.0f } };
        check (automation::tempoMap (lane, 120.0, sr).isConstant() && automation::tempoMap (lane, 120.0, sr).startBpm() == 90.0, "a lane with one point is one tempo");
        lane.on = false;
        check (automation::tempoMap (lane, 120.0, sr).startBpm() == 120.0, "a lane that's off isn't used");
        lane.on = true;
        lane.points = everything;
        const auto map = automation::tempoMap (lane, 120.0, sr);
        check (near (map.bpmAt (12.0), 125.0) && near (map.bpmAt (20.0), 80.0) && near (map.bpmAt (19.9999), 150.0) && near (map.bpmAt (500.0), 200.0),
               "a line is halfway at its middle, a step changes on its beat, and the last point holds");
        check (map.isSteady (0.0, 8.0) && ! map.isSteady (7.0, 9.0) && map.isSteady (16.0, 20.0) && ! map.isSteady (16.0, 20.5), "it knows where the tempo is steady");
        const auto part = map.part (10.0, 22.0);
        check (near (part.positionAt (12.0), map.samplesBetween (10.0, 22.0), 0.01) && near (part.bpmAt (0.0), map.bpmAt (10.0)), "a part of it runs the same");
    }

    // --- setting tempos, and what undo calls them
    {
        Edit e;
        newEdit (e);
        e.commitUndoStep();
        e.setTempoAt (40.0, 130.0);
        check (e.tempo == 130.0 && ! e.hasTempoLane(), "with no tempo changes, the tempo box sets the song's tempo");
        setLane (e, { { 8.0, 100.0f, AutoShape::step, 0.0f }, { 32.0, 120.0f, AutoShape::linear, 0.0f }, { 48.0, 160.0f, AutoShape::step, 0.0f } });
        e.changed();
        e.commitUndoStep();
        e.setTempoAt (40.0, 128.0);
        check (e.tempoLane.points[1].value == 128.0f && e.tempoLane.points[0].value == 100.0f && e.tempoLane.points[2].value == 160.0f && e.tempo == 130.0,
               "typing a tempo changes the section it's in: on a gradual change, the point it starts from");
        e.changed();
        e.commitUndoStep();
        check (e.getDoneSteps().back().label.contains ("128") && e.getDoneSteps().back().label.contains ("bar 9"), "undo says so: " + e.getDoneSteps().back().label);
        e.setTempoAt (2.0, 90.0);
        check (e.tempoLane.points[0].value == 90.0f, "before the first change, it's the first one");
        const auto s = e.tempoSectionAt (10.0), s2 = e.tempoSectionAt (40.0), s3 = e.tempoSectionAt (48.0);
        check (s.from == 0.0 && s.to == 32.0 && s2.from == 32.0 && s2.to == 48.0 && s3.from == 48.0 && s3.to < 0.0,
               "a section runs from its point to the next (the first from the start, the last to the end)");
        e.undo();
        e.undo();
        check (e.tempoLane.points[1].value == 120.0f, "undo puts the lane back");
        Clip own;
        own.kind = ClipKind::audio;
        own.length = 60.0;
        const auto track = e.addTrack (TrackKind::audio);
        track->clips.push_back (own);
        e.commitUndoStep();
        e.setTempoAt (40.0, 90.0);
        e.changed();
        e.commitUndoStep();
        check (track->clips[0].length != 60.0 && ! e.getDoneSteps().back().label.contains ("clips"),
               "audio covering other bars isn't called a clip edit: " + e.getDoneSteps().back().label);
        e.undo();
        e.retime ([&] { e.tempoLane.on = false; });
        e.setTempoAt (40.0, 140.0);
        check (e.tempo == 140.0 && e.tempoLane.points[1].value == 120.0f, "with the lane off it's the song's single tempo again");
    }

    // --- a lane with one tempo plays and exports what the plain tempo does
    const auto noise = tdir.getChildFile ("noise.wav");
    std::vector<float> noiseL ((size_t) (sr * 30)), noiseR ((size_t) (sr * 30));
    {
        Random rnd (5);
        for (size_t i = 0; i < noiseL.size(); ++i)
            noiseL[i] = rnd.nextFloat() * 0.5f - 0.25f, noiseR[i] = rnd.nextFloat() * 0.5f - 0.25f;
        writeSampleWav (noise, noiseL, &noiseR);
    }
    auto makeSong = [&] (Edit& e)
    {
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        addLog (*keys);
        Clip m;
        m.id = e.newId();
        m.kind = ClipKind::midi;
        m.start = 1.0;
        m.length = 27.0;
        for (int i = 0; i < 100; ++i)
            m.notes.push_back ({ 40 + i % 40, i * 0.26, 0.21, 0.8f });
        keys->clips.push_back (m);
        auto vox = e.addTrack (TrackKind::audio, "Vox");
        vox->input.channel = -1;
        vox->clips.push_back (audioClip (e, noise, 3.3, 14.0, 777));
        AutoLane vol;
        vol.target = AutoTarget::volume();
        vol.points = { { 2.0, -20.0f, AutoShape::linear, 0.0f }, { 18.0, 0.0f, AutoShape::curve, 0.5f }, { 26.0, -30.0f, AutoShape::step, 0.0f } };
        vox->automation.push_back (vol);
        AutoLane pan;
        pan.target = AutoTarget::pan();
        pan.points = { { 0.0, 0.0f, AutoShape::linear, 0.0f } };
        LfoRegion a, b;
        a.start = 1.0; a.end = 13.0; a.rate = "1/8t"; a.shape = LfoShape::triangle;
        b.start = 14.0; b.end = 25.0; b.synced = false; b.hz = 3.3f; b.shape = LfoShape::sine;
        pan.lfos = { a, b };
        keys->automation.push_back (pan);
        return keys;
    };
    {
        Edit plain, lane;
        newEdit (plain, 123.7);
        newEdit (lane, 123.7);
        makeSong (plain);
        makeSong (lane);
        lane.tempoLane.points = { { 4.0, 123.7f, AutoShape::step, 0.0f }, { 12.0, 123.7f, AutoShape::linear, 0.0f }, { 20.0, 123.7f, AutoShape::linear, 0.0f } };
        for (auto* e : { &plain, &lane })
        {
            e->loopEnabled = true;
            e->loopStart = 4.0;
            e->loopEnd = 9.5;
        }
        const auto a = renderLive (host, pool, props, plain, 256, 48000 * 9), b = renderLive (host, pool, props, lane, 256, 48000 * 9);
        check (sameSamples (a.l, b.l) && sameSamples (a.r, b.r), "a lane at one tempo plays the same samples as the plain tempo (with a loop)");
        const auto x = renderMix (host, pool, props, plain, 512, 0.7, 24.0), y = renderMix (host, pool, props, lane, 512, 0.7, 24.0);
        check (x.l.size() == y.l.size() && sameSamples (x.l, y.l) && sameSamples (x.r, y.r), "...and exports them");
    }

    // --- notes, clips and clicks land on their samples at any block size, on any number of threads
    {
        std::vector<float> firstL;
        std::vector<NoteLog::Event> firstEvents;
        std::vector<int64> firstClicks;
        String wrong;
        for (auto [block, threads] : { std::pair (64, 1), std::pair (512, 1), std::pair (2048, 1), std::pair (997, 1), std::pair (512, 4) })
        {
            Edit e;
            newEdit (e);
            auto keys = makeSong (e);
            setLane (e, everything);
            const auto map = e.tempoMap (sr);
            auto* log = dynamic_cast<NoteLog*> (keys->plugins[0]->instance.get());
            const int total = (int) map.samplesAt (32.0);
            const auto out = renderLive (host, pool, props, e, block, total, threads);
            // The notes: on the sample their beat says.
            const auto ons = log->list (true);
            const auto& clip = keys->clips[0];
            size_t k = 0;
            for (auto& n : clip.notes)
                if (k < ons.size() && ons[k++].first != map.samplesAt (clip.start + n.start) && wrong.isEmpty())
                    wrong = "note " + String ((int) k) + " at " + String (ons[k - 1].first) + ", want " + String (map.samplesAt (clip.start + n.start));
            if (k != clip.notes.size() || ons.size() != clip.notes.size())
                wrong = String ((int) ons.size()) + " notes";
            // The clicks: what the metronome adds.
            Edit silent;
            newEdit (silent);
            silent.addTrack (TrackKind::audio, "A");
            setLane (silent, everything);
            const auto clicks = renderLive (host, pool, props, silent, block, total, threads, [] (Engine& eng, int64) { eng.metronomeOn = true; });
            std::vector<int64> found;
            for (int beat = 0; beat < 32; ++beat)
            {
                const int64 want = map.samplesAt (beat);
                int64 first = -1;
                for (int64 i = jmax ((int64) 0, want - 200); i < want + 200 && i < total && first < 0; ++i)
                    if (std::abs (clicks.l[(size_t) i]) > 1.0e-7f)
                        first = i;
                found.push_back (first - want);
            }
            for (auto d : found)
                if (d < 0 || d > 1)   // the click starts from zero: its first sample can be silent
                    wrong = "a click " + String (d) + " samples off";
            if (firstL.empty())
                firstL = out.l, firstEvents = log->events, firstClicks = found;
            else
            {
                if (! sameSamples (out.l, firstL))
                    wrong = "different samples at " + String (block) + " on " + String (threads);
                if (found != firstClicks)
                    wrong = "different clicks at " + String (block);
            }
        }
        check (wrong.isEmpty(), "notes, clips and clicks land on the same samples at 64, 512, 997 and 2048, and on 4 threads " + wrong);
    }

    // --- automation follows the beats under a changing tempo
    {
        Edit e;
        newEdit (e);
        auto t = e.addTrack (TrackKind::audio, "DC");
        t->input.channel = -1;
        t->plugins.push_back (makeTestSlot (std::make_unique<DcPlugin>(), "DC"));
        AutoLane vol;
        vol.target = AutoTarget::volume();
        vol.points = { { 2.0, -20.0f, AutoShape::linear, 0.0f }, { 18.0, 0.0f, AutoShape::curve, 0.5f }, { 26.0, -30.0f, AutoShape::linear, 0.0f }, { 28.0, -3.0f, AutoShape::linear, 0.0f } };
        t->automation.push_back (vol);
        setLane (e, everything);
        const auto map = e.tempoMap (sr);
        const auto out = renderLive (host, pool, props, e, 512, (int) map.samplesAt (30.0));
        const auto compiled = AutoCurve::compile (vol, map, 0.0, 4.0);
        float worstDb = 0.0f;
        for (int64 n = 2000; n < (int64) out.l.size() - 2000; n += 37)
        {
            const float want = vol.valueAt (map.beatAt ((double) n));
            const float got = Decibels::gainToDecibels (out.l[(size_t) n]) - Decibels::gainToDecibels (out.l[100]) + vol.valueAt (0.0);
            worstDb = jmax (worstDb, std::abs (got - want));
        }
        check (worstDb < 0.15f, "a volume line stays on its beats through a gradual change (worst " + String (worstDb, 3) + " dB)");

        // LFOs: the tempo-tied one goes round once a beat wherever it is; the free one 2 times a second.
        AutoLane pan;
        pan.target = AutoTarget::pan();
        pan.points = { { 0.0, 0.0f, AutoShape::linear, 0.0f } };
        LfoRegion a;
        a.start = 0.0; a.end = 30.0; a.rate = "1/4"; a.shape = LfoShape::sine; a.depth = 1.0f;
        auto h = a;
        h.synced = false;
        h.hz = 2.0f;
        double offBeat = 0.0, offClock = 0.0;
        for (double beat = 0.0; beat < 29.0; beat += 0.37)
        {
            offBeat = jmax (offBeat, std::abs (automation::lfoCyclesAt (a, beat, 4.0, map) - beat));
            offClock = jmax (offClock, std::abs (automation::lfoCyclesAt (h, beat, 4.0, map) - 2.0 * map.secondsAt (beat)));
        }
        check (offBeat < 1.0e-9 && offClock < 1.0e-6, "an LFO tied to the tempo goes by the beat, one in Hz by the clock");
        for (auto& r : { a, h })
        {
            auto lane = pan;
            lane.lfos = { r };
            const auto curve = AutoCurve::compile (lane, map, 0.0, 4.0);
            float worst = 0.0f;
            for (double beat = 0.1; beat < 29.0; beat += 0.013)
                worst = jmax (worst, std::abs (curve.valueAt (map.positionAt (beat)) - lane.playedAt (beat, 4.0, map)));
            check (worst < 0.01f, String (r.synced ? "the tempo-tied" : "the Hz") + " LFO plays what the lane shows (worst " + String (worst, 4) + ")");
        }
    }

    // --- audio at its own speed keeps its audio, whatever happens to the tempo or the clip
    {
        // The seconds of its file a clip plays, and that it plays them untouched.
        auto played = [&] (Edit& e, int trackIndex, int clipId)
        {
            auto t = e.tracks[(size_t) trackIndex];
            const auto* c = t->findClip (clipId);
            const auto map = e.tempoMap (sr);
            return std::pair (c->sourceOffset, (int64) std::llround (map.samplesBetween (c->start, c->end())));
        };
        auto heard = [&] (Edit& e, const Clip& c)
        {
            const auto map = e.tempoMap (sr);
            const auto out = renderLive (host, pool, props, e, 512, (int) map.samplesAt (c.end() + 1.0));
            const int64 at = map.samplesAt (c.start), length = map.samplesAt (c.end()) - at;
            for (int64 i = 600; i < length - 600; ++i)
                if (std::abs (out.l[(size_t) (at + i)] - noiseL[(size_t) (c.sourceOffset + i)]) > 1.0e-5f)
                    return false;
            return length > 2000;
        };
        Edit e;
        newEdit (e);
        auto t = e.addTrack (TrackKind::audio, "Vox");
        t->input.channel = -1;
        t->clips.push_back (audioClip (e, noise, 6.0, 12.0, 4800));   // six seconds at 120
        const int id = t->clips[0].id;
        const auto before = played (e, 0, id);
        e.commitUndoStep();
        setLane (e, everything);
        e.changed();
        e.commitUndoStep();
        check (played (e, 0, id) == before && ! near (t->clips[0].length, 12.0, 0.1) && t->clips[0].start == 6.0,
               "a tempo change under own-speed audio: the same six seconds, over " + String (t->clips[0].length, 3) + " beats");
        check (heard (e, t->clips[0]), "...which play as recorded");
        const double lengthThere = t->clips[0].length;
        const auto asItWas = t->clips[0];
        e.moveClip (t->clips[0], 21.0);
        check (played (e, 0, id) == before && ! near (t->clips[0].length, lengthThere, 0.1) && heard (e, t->clips[0]), "moved to a faster part: the same audio");
        e.moveClip (t->clips[0], 6.0);
        check (near (t->clips[0].length, lengthThere), "...and back again: the same length");
        t->clips[0] = asItWas;

        const auto saved = e.toVar (false);
        Edit back;
        check (back.loadFrom (JSON::parse (JSON::toString (saved)), File(), noPlugins).wasOk() && played (back, 0, id) == before
                   && back.tempoMap() == e.tempoMap(),
               "saved and reopened: the same audio, the same tempos");

        e.splitClip (*t, id, 11.0);
        check (t->clips.size() == 2, "split under the change");
        if (t->clips.size() == 2)
        {
            const auto a = played (e, 0, t->clips[0].id), b = played (e, 0, t->clips[1].id);
            check (std::abs (a.first + a.second - b.first) <= 1 && std::abs (a.second + b.second - before.second) <= 1,
                   "...the second half carries on where the first stops, to the end");
            check (heard (e, t->clips[1]), "...and plays as recorded");
        }
        Clip cut = t->clips[0];
        const int64 end = cut.sourceOffset + (int64) std::llround (e.tempoMap (sr).samplesBetween (cut.start, cut.end()));
        e.trimClipStart (cut, 9.0);
        check (std::abs (cut.sourceOffset + (int64) std::llround (e.tempoMap (sr).samplesBetween (cut.start, cut.end())) - end) <= 1, "trimmed at its start: it still ends on the same sample");
        e.changed();
        e.commitUndoStep();
        e.undo();
        e.undo();
        check (t->clips.size() == 1 && near (t->clips[0].length, 12.0) && ! e.hasTempoLane(), "one undo takes back the tempo change and the lengths together");
        e.redo();
        check (near (t->clips[0].length, lengthThere) && e.hasTempoLane(), "...and redo brings both back");
        for (int i = 0; i < 40; ++i)
        {
            setLane (e, everything);
            e.retime ([&] { e.tempoLane.points[1].value = 90.0f + (float) i; });
            e.retime ([&] { e.tempoLane.on = ! e.tempoLane.on; });
        }
        e.retime ([&] { e.tempoLane.on = false; });
        check (near (t->clips[0].length, 12.0, 1.0e-6), "120 tempo edits later it still covers the same audio");
    }

    // --- audio that follows the tempo stays on its beats
    {
        const auto bursts = tdir.getChildFile ("bursts.wav");
        std::vector<float> v ((size_t) (sr * 40.0), 0.0f);
        Random rnd (9);
        for (int k = 0; k < 80; ++k)
            for (int i = 0; i < 960; ++i)
                v[(size_t) (k * 24000 + i)] = (rnd.nextFloat() * 1.6f - 0.8f) * std::exp (-(float) i / 200.0f);
        writeSampleWav (bursts, v);
        auto worstOf = [&] (std::vector<AutoPoint> points, double offsetBeats, double start)
        {
            Edit e;
            newEdit (e);
            auto t = e.addTrack (TrackKind::audio, "Drums");
            t->input.channel = -1;
            auto c = audioClip (e, bursts, start, 28.0, (int64) (offsetBeats * 24000));
            c.sourceBpm = 120.0;
            c.warp = true;
            t->clips.push_back (c);
            setLane (e, std::move (points));
            const auto map = e.tempoMap (sr);
            String error;
            const auto want = stretch::renderFor (t->clips[0], map);
            const auto r = pool.getStretches().get (want);
            pool.getStretches().waitFor ({ r }, {}, error);
            const auto out = renderLive (host, pool, props, e, 512, (int) map.samplesAt (start + 28.0));
            double worst = 0.0;
            for (int k = 1; k < 27; ++k)
            {
                const int at = (int) map.samplesAt (start + k);
                float peak = 0.0f;
                for (int i = at - 2400; i < at + 2400; ++i)
                    peak = jmax (peak, std::abs (out.l[(size_t) i]));
                int onset = at - 2400;
                while (onset < at + 2400 && std::abs (out.l[(size_t) onset]) < 0.3f * peak)
                    ++onset;
                worst = jmax (worst, peak < 0.05f ? 1000.0 : std::abs (onset - at) * 1000.0 / sr);
            }
            return worst;
        };
        const double steady = worstOf ({ { 0.0, 150.0f, AutoShape::step, 0.0f } }, 0.0, 2.0);
        check (steady < 2.0, "stretched to one tempo: beats within 2 ms (" + String (steady, 2) + ")");
        const double line = worstOf ({ { 0.0, 100.0f, AutoShape::linear, 0.0f }, { 32.0, 150.0f, AutoShape::step, 0.0f } }, 0.0, 2.0);
        check (line < 2.0, "...through a gradual change (" + String (line, 2) + ")");
        const double step = worstOf ({ { 0.0, 100.0f, AutoShape::step, 0.0f }, { 16.0, 150.0f, AutoShape::step, 0.0f } }, 0.0, 2.0);
        check (step < 2.0, "...through a jump (" + String (step, 2) + ")");
        const double trimmed = worstOf (everything, 5.0, 1.0);
        check (trimmed < 2.0, "...and for a clip that starts part-way into its file, through steps, a line and a bend (" + String (trimmed, 2) + ")");
    }

    // --- recording: what's played on the beats comes back on the beats
    {
        const auto offsetWas = props.getValue ("recordOffsetMs");
        props.setValue ("recordOffsetMs", 0.0);
        Edit e;
        newEdit (e);
        e.workDir = tdir.getChildFile ("Recording");
        setLane (e, everything);
        const auto map = e.tempoMap (sr);
        auto gen = e.addTrack (TrackKind::midi, "Arp");
        const int64 on = map.samplesAt (13.0), off = map.samplesAt (15.5);
        gen->plugins.push_back (makeTestSlot (std::make_unique<NoteGenerator> (on, off), "Gen"));
        gen->plugins.push_back (makeTestSlot (std::make_unique<NoteEater>(), "Synth"));
        gen->plugins.back()->description.isInstrument = true;
        gen->arm = true;
        auto vox = e.addTrack (TrackKind::audio, "Vox");
        vox->input = { 0, false };
        vox->monitor = (int) Monitor::off;
        vox->arm = true;
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, 256);
        eng.audioDeviceAboutToStart (&dev);
        for (auto& p : gen->plugins)
            eng.prepareSlot (*p);
        eng.rebuild();
        const double from = 6.0;
        e.insertMarker = from;
        const int64 first = map.samplesAt (from), hit = map.samplesAt (18.0) - first;
        AudioBuffer<float> input (2, 256 * ((int) (map.samplesAt (21.0) - first) / 256));
        input.clear();
        input.setSample (0, (int) hit, 0.9f);
        eng.toggleRecord();
        for (int at = 0; at < input.getNumSamples(); at += 256 * 100)   // a little at a time, so writing the file keeps up
        {
            AudioBuffer<float> part (input.getArrayOfWritePointers(), 2, at, jmin (256 * 100, input.getNumSamples() - at));
            runCallbacks (eng, part.getNumSamples() / 256, &part);
            Thread::sleep (10);
        }
        eng.stop();
        check (gen->clips.size() == 1 && gen->clips[0].notes.size() == 1, "a note played through a gradual change is recorded");
        if (gen->clips.size() == 1 && ! gen->clips[0].notes.empty())
        {
            const auto& c = gen->clips[0];
            check (near (c.start + c.notes[0].start, 13.0, 0.001) && near (c.notes[0].length, 2.5, 0.001),
                   "...on the beat it was played on (" + String (c.start + c.notes[0].start, 4) + ", for " + String (c.notes[0].length, 4) + ")");
        }
        check (vox->clips.size() == 1 && vox->clips[0].isOwnSpeed() && near (vox->clips[0].start, from, 0.001), "an audio take starts where it was played, at its own speed");
        if (vox->clips.size() == 1)
        {
            vox->arm = false;
            gen->arm = false;
            const auto out = renderLive (host, pool, props, e, 512, (int) map.samplesAt (21.0) - 512);
            check (std::abs (peakIndex (out.l) - (int) map.samplesAt (18.0)) <= 1, "...and what was on beat 19 plays on beat 19 (" + String (peakIndex (out.l) - (int) map.samplesAt (18.0)) + " samples off)");
        }
        eng.audioDeviceStopped();
        eng.setEdit (nullptr);
        props.setValue ("recordOffsetMs", offsetWas);
    }

    // --- changing the tempo while it plays keeps the bar; the clock, and what plug-ins hear
    {
        Edit e;
        newEdit (e);
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        addLog (*keys);
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, 256);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();
        e.insertMarker = 0.0;
        eng.play();
        runCallbacks (eng, 1000);
        const double was = eng.getPlayheadBeats();
        setLane (e, everything);
        e.changed();
        eng.rebuild();
        const double now = eng.getPlayheadBeats();
        runCallbacks (eng, 1);
        const double next = eng.getPlayheadBeats();
        check (near (was, now, 0.001) && next > now && next < now + 0.03, "tempo changes made while it plays keep the playhead's bar (" + String (was, 4) + " > " + String (now, 4) + ")");
        e.setTempoAt (now, 60.0);
        eng.rebuild();
        check (near (eng.getPlayheadBeats(), next, 0.001), "...and so does typing a tempo");
        eng.stop();

        HostPlayHead head;
        head.map = e.tempoMap (sr);
        head.playing = true;
        head.position = head.map.samplesAt (12.0);
        const auto pos = head.getPosition();
        check (pos->getBpm().hasValue() && near (*pos->getBpm(), head.map.bpmAt (12.0), 0.01), "plug-ins hear the tempo at the playhead");
        const int64 ahead = head.map.samplesAt (13.0) - head.position;
        check (near (head.beatAhead ((int) ahead), 13.0, 0.0001), "...and one that runs separately, further into its block, the beat there");
        eng.audioDeviceStopped();
        eng.setEdit (nullptr);
    }

    // --- exports are as long as the lane makes them
    {
        Edit e;
        newEdit (e);
        makeSong (e);
        setLane (e, everything);
        const auto map = e.tempoMap (sr);
        const auto whole = renderMix (host, pool, props, e, 512, 0.0, 28.0), part = renderMix (host, pool, props, e, 333, 10.0, 12.0);
        check ((int64) whole.l.size() == map.samplesAt (28.0) && (int64) part.l.size() == map.samplesAt (22.0) - map.samplesAt (10.0),
               "exports last as long as the tempo changes make them (" + String ((double) whole.l.size() / sr, 3) + " s)");
        const auto live = renderLive (host, pool, props, e, 256, (int) map.samplesAt (22.0));
        check (sameSamples (live.l, whole.l, 0, (size_t) map.samplesAt (3.0)), "...and sound like the song playing");
    }

    // --- files: only a song with tempo changes needs 0.30.0
    {
        Edit e;
        newEdit (e);
        makeSong (e);
        const auto plain = e.toVar (false);
        check ((int) plain["version"] < Edit::kTempoFormat && ! plain.hasProperty ("tempoLane"), "a song without tempo changes is saved as before (format " + plain["version"].toString() + ")");
        setLane (e, everything);
        const auto saved = e.toVar (false);
        check ((int) saved["version"] == Edit::kTempoFormat && saved.hasProperty ("tempoLane") && (double) saved["tempo"] == 120.0,
               "one with them is format 4, with its single tempo kept");
        check (! e.toVar (true).hasProperty ("tempoLane"), "a template doesn't carry them");
        Edit back;
        check (back.loadFrom (JSON::parse (JSON::toString (saved)), File(), noPlugins).wasOk() && back.tempoMap() == e.tempoMap()
                   && back.tempoLane.points.size() == 5 && back.tempoLane.points[3].shape == AutoShape::curve,
               "they come back");
        check (JSON::toString (back.toVar (false)["tempoLane"]) == JSON::toString (saved["tempoLane"]), "...exactly");
        auto odd = JSON::parse (JSON::toString (saved));
        odd["tracks"][0].getDynamicObject()->setProperty ("automation", Array<var> { odd["tempoLane"].clone() });
        Edit loaded;
        check (loaded.loadFrom (odd, File(), noPlugins).wasOk() && loaded.tracks[0]->automation.size() == 1 && loaded.tracks[0]->automation[0].target.kind == AutoKind::unknown,
               "a track lane that says tempo is kept but never plays");
        auto newer = JSON::parse (JSON::toString (saved));
        newer.getDynamicObject()->setProperty ("version", Edit::kFormatVersion + 1);
        newer.getDynamicObject()->setProperty ("needs", Edit::kFormatVersion + 1);
        Edit refused;
        check (refused.loadFrom (newer, File(), noPlugins).failed(), "a format this Lathe doesn't know is refused, which is how older ones refuse this");
    }
}

/** Launch clips when the song's tempo changes. */
void tempoLaunchTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Launch clips with tempo changes" << std::endl;
    const double sr = 48000.0;
    const auto tdir = dir.getChildFile ("tempo launch");
    tdir.createDirectory();
    const std::vector<AutoPoint> everything { { 0.0, 100.0f, AutoShape::step, 0.0f }, { 8.0, 100.0f, AutoShape::linear, 0.0f }, { 16.0, 150.0f, AutoShape::step, 0.0f },
                                              { 20.0, 80.0f, AutoShape::curve, 0.6f }, { 24.0, 200.0f, AutoShape::step, 0.0f } };
    auto newEdit = [&] (Edit& e, const std::vector<AutoPoint>& points)
    {
        e.sampleRate = sr;
        e.tempo = 120.0;
        e.workDir = tdir;
        e.ensureScenes();
        e.launchQuantize = LaunchQuantize::bar;
        e.tempoLane.points = points;
    };
    auto addLog = [] (Track& t) -> NoteLog*
    {
        auto p = std::make_unique<NoteLog>();
        auto* raw = p.get();
        auto slot = makeTestSlot (std::move (p), "Log");
        slot->description.isInstrument = true;
        t.plugins.push_back (slot);
        return raw;
    };
    auto notes = [] (double beats, int first)
    {
        Clip c;
        c.kind = ClipKind::midi;
        c.length = beats;
        for (double b = 0.0; b < beats - 1.0e-9; b += 0.5)
            c.notes.push_back ({ first + (int) std::llround (b * 2.0), b, 0.3, 0.8f });
        return c;
    };
    std::vector<float> noiseL ((size_t) (sr * 12));
    Random rnd (5);
    for (auto& x : noiseL)
        x = rnd.nextFloat() * 0.5f - 0.25f;
    const auto noise = writeSampleWav (tdir.getChildFile ("noise.wav"), noiseL);
    std::vector<float> bursts ((size_t) (sr * 8.0), 0.0f);   // one every beat at 120, louder on the first of four
    for (int k = 0; k < 16; ++k)
        for (int i = 0; i < 960; ++i)
            bursts[(size_t) (k * 24000 + i)] = (rnd.nextFloat() * 1.6f - 0.8f) * std::exp (-(float) i / 200.0f);
    const auto drums = writeSampleWav (tdir.getChildFile ("bursts.wav"), bursts);
    auto audio = [] (const File& f, double beats, double bpm = 0.0)
    {
        Clip c;
        c.kind = ClipKind::audio;
        c.file = f;
        c.length = beats;
        c.sourceBpm = bpm;
        c.warp = bpm > 0.0;
        return c;
    };
    // The worst a burst is off its beat, in ms, over beats [from, to).
    auto worstBurst = [&] (const std::vector<float>& out, const TempoMap& map, int from, int to)
    {
        double worst = 0.0;
        for (int k = from; k < to; ++k)
        {
            const int at = (int) map.samplesAt (k), a = jmax (0, at - 2400);
            float peak = 0.0f;
            for (int i = a; i < at + 2400 && i < (int) out.size(); ++i)
                peak = jmax (peak, std::abs (out[(size_t) i]));
            int onset = a;
            while (onset < at + 2400 && std::abs (out[(size_t) onset]) < 0.3f * peak)
                ++onset;
            worst = jmax (worst, peak < 0.05f ? 1000.0 : std::abs (onset - at) * 1000.0 / sr);
        }
        return worst;
    };

    // --- launched during a count-in (from a bar inside the song): it plays and is recorded from the downbeat
    for (double from : { 0.0, 4.0, 12.0 })
    {
        Edit e;
        newEdit (e, everything);
        const int midi = e.addTrack (TrackKind::midi)->id, drum = e.addTrack (TrackKind::audio)->id;
        addLog (*e.findTrack (midi));
        e.setSlotClip (*e.findTrack (midi), 0, notes (4.0, 40));
        e.setSlotClip (*e.findTrack (drum), 0, audio (drums, 16.0, 120.0));
        e.insertMarker = from;
        Engine eng (host, pool, props);
        eng.setProcessingThreads (1);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, 512);
        eng.audioDeviceAboutToStart (&dev);
        for (auto& t : e.allTracks())
            for (auto& p : t->plugins)
                eng.prepareSlot (*p);
        eng.rebuild();
        eng.countInBars = 1;
        eng.toggleRecord();
        runCallbacks (eng, 90);
        eng.launchScene (0);
        runCallbacks (eng, 2);
        const String at = " (from beat " + String (from) + ")";
        check (eng.isCountingIn() && eng.getSessionStatus (midi).queued == 0 && eng.getSessionStatus (drum).queued == 0,
               "a scene launched during the count-in waits, with tempo changes" + at);
        for (int i = 0; i < 1000 && eng.isCountingIn(); ++i)
            runCallbacks (eng, 1);
        runCallbacks (eng, 2);
        check (eng.isRecording() && eng.getSessionStatus (midi).playing == 0 && eng.getSessionStatus (drum).playing == 0, "...and starts with the recording" + at);
        runCallbacks (eng, 400);
        eng.stop();
        runCallbacks (eng, 2);
        const auto& m = e.findTrack (midi)->clips;
        const auto& d = e.findTrack (drum)->clips;
        check (! m.empty() && std::abs (m[0].start - from) < 1.0e-6 && ! d.empty() && std::abs (d[0].start - from) < 1.0e-6, "...on the arrangement from the downbeat" + at);
        eng.audioDeviceStopped();
    }

    // --- exporting on another thread while the app's timer looks after the launch clips' spare voices
    // (the thread check in the Build sees it if they meet)
    {
        Edit e;
        newEdit (e, everything);
        auto drum = e.addTrack (TrackKind::audio);
        e.setSlotClip (*drum, 0, audio (drums, 16.0, 120.0));
        Clip bed = audio (noise, 8.0);
        bed.id = e.newId();
        drum->clips.push_back (bed);
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0, 512);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();
        std::atomic<bool> done { false };
        std::atomic<int> exported { 0 };
        std::thread exporter ([&]
        {
            for (int i = 0; i < 8; ++i)
            {
                Engine::ExportSettings s;
                s.stems = false;
                s.endBeat = 4.0;
                s.tailSeconds = 0.0;
                s.folder = tdir.getChildFile ("while the timer runs");
                s.baseName = "Song";
                StringArray files;
                if (eng.exportAudio (s, [] (double) { return true; }, files).wasOk() && files.size() == 1)
                    ++exported;
            }
            done = true;
        });
        double at = 0.0;
        while (! done)
        {
            e.insertMarker = at = at > 20.0 ? 0.0 : at + 1.0;   // another tempo: other spares
            eng.seekTo (at);
            eng.keepLiveSparesForTests();
            Thread::sleep (1);
        }
        exporter.join();
        check (exported == 8, "exports go through while spare voices are kept ready (" + String (exported.load()) + " of 8)");
        eng.audioDeviceStopped();
    }

    // --- everything on the beat, the same at any block size and on any number of threads
    {
        std::vector<float> first;
        String wrong;
        double worst = 0.0;
        for (auto [block, threads] : { std::pair (64, 1), std::pair (512, 1), std::pair (2048, 1), std::pair (997, 1), std::pair (512, 4) })
        {
            Edit e;
            newEdit (e, everything);
            const auto map = e.tempoMap (sr);
            auto keys = e.addTrack (TrackKind::midi, "Keys");
            auto* log = addLog (*keys);
            auto bass = e.addTrack (TrackKind::midi, "Bass");
            auto* bassLog = addLog (*bass);
            auto vox = e.addTrack (TrackKind::audio, "Vox");
            auto beat = e.addTrack (TrackKind::audio, "Drums");
            vox->input.channel = beat->input.channel = -1;
            keys->pan = -1.0f;
            bass->pan = -1.0f;
            vox->pan = -1.0f;
            beat->pan = 1.0f;
            e.setSlotClip (*keys, 0, notes (3.0, 40));   // three beats: it goes round out of step with the bars
            auto a = notes (4.0, 60), b = notes (4.0, 80);
            a.launch.actionA = b.launch.actionA = FollowAction::next;
            e.setSlotClip (*bass, 0, a);
            e.setSlotClip (*bass, 1, b);
            e.setSlotClip (*vox, 0, audio (noise, 5.0));   // two and a half seconds
            e.setSlotClip (*beat, 0, audio (drums, 8.0, 120.0));
            const int total = (int) map.samplesAt (30.0);
            const auto out = renderLive (host, pool, props, e, block, total, threads, [] (Engine& eng, int64 at) { if (at == 0) eng.launchScene (0); });
            const auto which = " at " + String (block) + " on " + String (threads);

            // (The last block runs past the end.)
            auto listed = [&] (NoteLog& l)
            {
                auto list = l.list (true);
                while (! list.empty() && list.back().first >= total) list.pop_back();
                return list;
            };
            const auto ons = listed (*log);
            for (size_t i = 0; i < ons.size(); ++i)
                if (ons[i].first != map.samplesAt ((double) i * 0.5) || ons[i].second != 40 + (int) i % 6)
                    if (wrong.isEmpty())
                        wrong = "note " + String ((int) i) + " at " + String (ons[i].first) + ", want " + String (map.samplesAt ((double) i * 0.5)) + which;
            if (ons.size() != 60)
                wrong = String ((int) ons.size()) + " notes" + which;
            const auto turns = listed (*bassLog);
            for (size_t i = 0; i < turns.size(); ++i)
                if (turns[i].first != map.samplesAt ((double) i * 0.5) || turns[i].second != ((i / 8) % 2 == 0 ? 60 : 80) + (int) i % 8)
                    wrong = "follow action: note " + String ((int) i) + which;
            if (turns.size() != 60)
                wrong = String ((int) turns.size()) + " follow notes" + which;
            worst = jmax (worst, worstBurst (out.r, map, 0, 29));
            if (first.empty())
            {
                first = out.r;
                // The own-speed audio: every pass 120000 samples (the notes are quiet: take them off).
                Edit solo;
                newEdit (solo, everything);
                auto t = solo.addTrack (TrackKind::audio, "Vox");
                t->input.channel = -1;
                solo.setSlotClip (*t, 0, audio (noise, 5.0));
                const auto alone = renderLive (host, pool, props, solo, block, total, threads, [] (Engine& eng, int64 at) { if (at == 0) eng.launchScene (0); });
                bool same = true;
                for (int i = 100; i < total; ++i)
                    same = same && std::abs (alone.l[(size_t) i] - noiseL[(size_t) (i % 120000)]) < 1.0e-5f;
                check (same, "audio at its own speed plays as recorded, going round after the same two and a half seconds");
            }
            else if (! sameSamples (out.r, first))
            {
                size_t at = 0;
                while (at < first.size() && exactlyEqual (out.r[at], first[at])) ++at;
                wrong = "different stretched audio from sample " + String ((int64) at) + which;
            }
        }
        check (wrong.isEmpty(), "notes, passes and follow actions land on their beats, the same at 64, 512, 997 and 2048 and on 4 threads " + wrong);
        check (worst < 2.0, "audio that follows the tempo is on the beat through steps, a line and a bend, from its first (" + String (worst, 2) + " ms)");
    }

    // --- launch quantize, and a launch without one
    {
        Edit e;
        newEdit (e, everything);
        const auto map = e.tempoMap (sr);
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto* log = addLog (*keys);
        auto beat = e.addTrack (TrackKind::audio, "Drums");
        beat->input.channel = -1;
        e.setSlotClip (*keys, 0, notes (4.0, 40));
        e.setSlotClip (*beat, 0, audio (drums, 8.0, 120.0));
        auto now = audio (drums, 4.0, 120.0);
        now.launch.quantize = LaunchQuantize::none;
        e.setSlotClip (*beat, 1, now);
        const int64 press = map.samplesAt (9.3) / 512 * 512, again = map.samplesAt (21.0) / 512 * 512 + 512;
        const auto out = renderLive (host, pool, props, e, 512, (int) map.samplesAt (30.0), 1, [&] (Engine& eng, int64 at)
        {
            if (at == press) eng.launchScene (0);
            if (at == again) eng.launchSlot (beat->id, 1);
        });
        const auto ons = log->list (true);
        check (! ons.empty() && ons[0].first == map.samplesAt (12.0), "a launch in the middle of a gradual change waits for the next bar");
        check (worstBurst (out.l, map, 12, 21) < 2.0, "...audio too (" + String (worstBurst (out.l, map, 12, 21), 2) + " ms)");
        float peak = 0.0f;
        int onset = -1;
        for (int i = (int) again; i < (int) again + 960; ++i)
            peak = jmax (peak, std::abs (out.l[(size_t) i]));
        for (int i = (int) again; i < (int) again + 960 && onset < 0; ++i)
            if (std::abs (out.l[(size_t) i]) > 0.3f * peak)
                onset = i - (int) again;
        check (peak > 0.2f && onset < 100, "with no quantize it starts at once (" + String (onset) + " samples in, at " + String (peak, 2) + ")");
    }

    // --- round the song's loop
    {
        Edit e;
        newEdit (e, everything);
        e.loopEnabled = true;
        e.loopStart = 7.0;
        e.loopEnd = 18.0;
        const auto map = e.tempoMap (sr);
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto* log = addLog (*keys);
        auto beat = e.addTrack (TrackKind::audio, "Drums");
        beat->input.channel = -1;
        e.setSlotClip (*keys, 0, notes (4.0, 40));
        e.setSlotClip (*beat, 0, audio (drums, 8.0, 120.0));
        const int64 turn = map.samplesAt (18.0), round = turn - map.samplesAt (7.0);
        std::vector<int64> times;
        for (int block : { 512, 333 })
        {
            const auto out = renderLive (host, pool, props, e, block, (int) (turn + 3 * round), 1, [] (Engine& eng, int64 at) { if (at == 0) eng.launchScene (0); });
            const auto ons = log->list (true);
            String wrong;
            // The log is in song time: beat i/2 of the session is that far round the loop.
            for (size_t i = 0; i < ons.size(); ++i)
            {
                double songBeat = (double) i * 0.5;
                while (songBeat >= 18.0 - 1.0e-9)
                    songBeat -= 11.0;
                if (ons[i].first != map.samplesAt (songBeat) && wrong.isEmpty())
                    wrong = "note " + String ((int) i) + " at " + String (ons[i].first) + ", want " + String (map.samplesAt (songBeat));
            }
            check ((ons.size() == 102 || ons.size() == 103) && wrong.isEmpty(), "launch clips run on through the song's loop, on the beat (" + String ((int) ons.size()) + " notes) " + wrong);
            double worst = 0.0;
            for (int pass = 0; pass < 3; ++pass)
            {
                std::vector<float> part (out.l.begin() + (long) (turn + pass * round) - (long) map.samplesAt (7.0), out.l.begin() + (long) (turn + (pass + 1) * round));
                worst = jmax (worst, worstBurst (part, map, 7, 17));
            }
            check (worst < 2.0, "...stretched audio too (" + String (worst, 2) + " ms)");
            log->events.clear();
        }
        ignoreUnused (times);
    }

    // --- a performance goes onto the arrangement, and plays back the same
    {
        const auto offsetWas = props.getValue ("recordOffsetMs");
        props.setValue ("recordOffsetMs", 0.0);
        Edit e;
        newEdit (e, everything);
        const auto map = e.tempoMap (sr);
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto* log = addLog (*keys);
        auto vox = e.addTrack (TrackKind::audio, "Vox");
        auto beat = e.addTrack (TrackKind::audio, "Drums");
        vox->input.channel = beat->input.channel = -1;
        vox->pan = -1.0f;
        beat->pan = 1.0f;
        e.setSlotClip (*keys, 0, notes (3.0, 40));
        e.setSlotClip (*keys, 1, notes (4.0, 60));
        e.setSlotClip (*vox, 0, audio (noise, 5.0));
        e.setSlotClip (*beat, 0, audio (drums, 8.0, 120.0));
        e.commitUndoStep();
        Played live;
        std::vector<std::pair<int64, int>> played, offs;
        const int total = (int) map.samplesAt (28.0) / 512 * 512;
        {
            Engine eng (host, pool, props);
            eng.setEdit (&e);
            FakeDevice dev (2, 2, 0, 0, 512);
            eng.audioDeviceAboutToStart (&dev);
            for (auto& p : keys->plugins)
                eng.prepareSlot (*p);
            eng.rebuild();
            e.insertMarker = 0.0;
            eng.toggleRecord();
            AudioBuffer<float> outs (2, 512), ins (2, 512);
            ins.clear();
            for (int64 at = 0; at < total; at += 512)
            {
                if (at == 0) eng.launchScene (0);
                if (at == map.samplesAt (10.5) / 512 * 512) eng.launchSlot (keys->id, 1);
                if (at == map.samplesAt (21.5) / 512 * 512) eng.stopTrackClips (keys->id);
                eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 512, {});
                live.l.insert (live.l.end(), outs.getReadPointer (0), outs.getReadPointer (0) + 512);
                live.r.insert (live.r.end(), outs.getReadPointer (1), outs.getReadPointer (1) + 512);
            }
            played = log->list (true);
            offs = log->list (false);
            eng.toggleRecord();
            eng.stop();
            eng.audioDeviceStopped();
            eng.setEdit (nullptr);
        }
        check (! keys->clips.empty() && ! vox->clips.empty() && ! beat->clips.empty(),
               "a performance is written (" + String ((int) keys->clips.size()) + ", " + String ((int) vox->clips.size()) + " and " + String ((int) beat->clips.size()) + " clips)");
        log->events.clear();
        String error;
        std::vector<std::shared_ptr<StretchedAudio>> waiting;
        for (auto& c : beat->clips)
            waiting.push_back (pool.getStretches().get (stretch::renderFor (c, map)));
        pool.getStretches().waitFor (waiting, {}, error);
        const auto back = renderLive (host, pool, props, e, 512, total);
        const auto again = log->list (true);
        String diff;
        for (size_t i = 0; i < jmax (again.size(), played.size()); ++i)
            if (i >= again.size() || i >= played.size() || again[i] != played[i])
            {
                diff = "note " + String ((int) i) + ": " + (i < again.size() ? String (again[i].first) : "none") + " vs " + (i < played.size() ? String (played[i].first) : "none");
                break;
            }
        check (played.size() > 40 && diff.isEmpty(), "its notes play back on the same samples (" + String ((int) played.size()) + ") " + diff);
        float worst = 0.0f;
        int worstAt = 0;
        for (int i = 200; i < total - 600; ++i)
            if (const float d = std::abs (back.l[(size_t) i] - live.l[(size_t) i]); d > worst)
                worst = d, worstAt = i;
        check (worst < 1.0e-4f, "...and its own-speed audio (worst " + String (worst, 6) + " at " + String (worstAt) + ")");
        const double off = worstBurst (back.r, map, 0, 27);
        check (off < 2.0, "...and its stretched audio on the beat (" + String (off, 2) + " ms)");
        props.setValue ("recordOffsetMs", offsetWas);
    }

    // --- recording into a slot, through a gradual change
    {
        Edit e;
        newEdit (e, everything);
        const auto map = e.tempoMap (sr);
        auto gen = e.addTrack (TrackKind::midi, "Arp");
        gen->plugins.push_back (makeTestSlot (std::make_unique<NoteGenerator> (map.samplesAt (13.0), map.samplesAt (14.5)), "Gen"));
        gen->plugins.push_back (makeTestSlot (std::make_unique<NoteEater>(), "Synth"));
        gen->plugins.back()->description.isInstrument = true;
        auto rec = e.addTrack (TrackKind::midi, "Synth track");
        rec->input.track = gen->id;
        rec->arm = true;
        auto* log = addLog (*rec);
        int recorded = 0;
        renderLive (host, pool, props, e, 512, (int) map.samplesAt (30.0) / 512 * 512, 1, [&] (Engine& eng, int64 at)
        {
            if (at == map.samplesAt (9.0) / 512 * 512) eng.launchSlot (rec->id, 0);
            if (at == map.samplesAt (17.0) / 512 * 512) eng.launchSlot (rec->id, 0);
            if (at == map.samplesAt (20.5) / 512 * 512) { recorded = eng.finishSlotRecordings(); eng.rebuild(); }
        });
        const auto* c = e.slotClip (*rec, 0);
        check (recorded == 1 && c != nullptr && std::abs (c->length - 8.0) < 1.0e-6 && c->notes.size() == 1
                   && std::abs (c->notes[0].start - 1.0) < 0.001 && std::abs (c->notes[0].length - 1.5) < 0.001,
               "a launch clip recorded through a gradual change is two bars, its note on the beat it was played on"
                   + (c != nullptr && ! c->notes.empty() ? " (" + String (c->length, 3) + ", " + String (c->notes[0].start, 4) + ")" : String()));
        const auto ons = log->list (true, 64);
        check (ons.size() == 3 && ons[1].first == map.samplesAt (21.0) && ons[2].first == map.samplesAt (29.0), "...and goes round on the beat from there");
    }

    // --- the tempo changed while clips play: they stay on the beat
    {
        Edit e;
        newEdit (e, {});
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto* log = addLog (*keys);
        auto beat = e.addTrack (TrackKind::audio, "Drums");
        beat->input.channel = -1;
        e.setSlotClip (*keys, 0, notes (4.0, 40));
        e.setSlotClip (*beat, 0, audio (drums, 8.0, 120.0));
        int changes = 0;
        std::vector<float> after;
        const auto out = renderLive (host, pool, props, e, 256, 48000 * 16, 1, [&] (Engine& eng, int64 at)
        {
            if (at == 0) eng.launchScene (0);
            auto edit = [&] (std::vector<AutoPoint> points)
            {
                e.retime ([&] { e.tempoLane.points = std::move (points); });
                eng.rebuild();
                ++changes;
            };
            if (at == 256 * 500)  edit (everything);
            if (at == 256 * 900)  edit ({ { 0.0, 90.0f, AutoShape::linear, 0.0f }, { 24.0, 140.0f, AutoShape::step, 0.0f } });
            if (at == 256 * 1300) edit ({ { 0.0, 90.0f, AutoShape::linear, 0.0f }, { 24.0, 180.0f, AutoShape::step, 0.0f } });
            if (at == 256 * 1700) edit ({});
        });
        const auto ons = log->list (true);
        // Every note once, in order.
        bool inOrder = ons.size() > 40;
        for (size_t i = 0; i < ons.size(); ++i)
            inOrder = inOrder && ons[i].second == 40 + (int) i % 8;
        check (changes == 4 && inOrder, "tempo changes made while clips play: no note is lost or played twice (" + String ((int) ons.size()) + ")");
        // At the end it's 120 again: the clips are where the bars are.
        const auto last = ons.back().first;
        check (std::abs ((double) last / 12000.0 - std::round ((double) last / 12000.0)) * 12000.0 <= 2.0, "...and they're still on the song's beats at the end");
        ignoreUnused (after);
    }

    // --- how long the audio thread takes, with eight clips stretched as they play
    {
        Edit e;
        newEdit (e, everything);
        const auto map = e.tempoMap (sr);
        for (int i = 0; i < 8; ++i)
        {
            auto t = e.addTrack (TrackKind::audio, "Loop " + String (i + 1));
            t->input.channel = -1;
            for (int row = 0; row < 3; ++row)
                e.setSlotClip (*t, row, audio (drums, 4.0 + i, 118.0 + i));
        }
        const int block = 64;
        std::vector<double> us;
        double launchWorst = 0.0;
        {
            Engine eng (host, pool, props);
            eng.setProcessingThreads (1);
            eng.setEdit (&e);
            FakeDevice dev (2, 2, 0, 0, block);
            eng.audioDeviceAboutToStart (&dev);
            eng.rebuild();
            e.insertMarker = 0.0;
            AudioBuffer<float> outs (2, block);
            const int64 total = map.samplesAt (30.0);
            us.reserve ((size_t) (total / block + 1));
            StringArray slow;
            eng.launchScene (0);
            for (int64 at = 0; at < total; at += block)
            {
                if (at % (64 * 40) == 0)
                    eng.keepLiveSparesForTests();   // (the app's timer does this)
                if (at == map.samplesAt (9.0) / block * block) eng.launchScene (1);
                if (at == map.samplesAt (17.0) / block * block) eng.launchScene (2);
                const auto from = Time::getHighResolutionTicks();
                eng.audioDeviceIOCallbackWithContext (nullptr, 0, outs.getArrayOfWritePointers(), 2, block, {});
                us.push_back (Time::highResolutionTicksToSeconds (Time::getHighResolutionTicks() - from) * 1.0e6);
                if (us.back() > 700.0)
                    slow.add (String (map.beatAt ((double) at), 2) + ": " + String (us.back(), 0));
            }
            if (! slow.isEmpty())
                std::cout << "        slow blocks (beat: us): " << slow.joinIntoString (", ") << std::endl;
            eng.stop();
            eng.audioDeviceStopped();
            eng.setEdit (nullptr);
        }
        std::sort (us.begin(), us.end());
        double sum = 0.0;
        for (double u : us) sum += u;
        const double limit = block / sr * 1.0e6;
        const double p999 = us[(size_t) ((double) us.size() * 0.999)];
        launchWorst = us.back();
        // (The thread check in the Build runs everything many times slower: no limit there.)
       #if defined (__SANITIZE_THREAD__)
        const bool timed = false;
       #elif defined (__has_feature)
        #if __has_feature (thread_sanitizer)
        const bool timed = false;
        #else
        const bool timed = true;
        #endif
       #else
        const bool timed = true;
       #endif
        check (! timed || sum / (double) us.size() < limit, "eight clips stretched at once, launched three times, at 64 samples (" + String (limit, 0) + " us a block): average " + String (sum / (double) us.size(), 0)
                                 + ", 99.9% under " + String (p999, 0) + ", worst " + String (launchWorst, 0) + " us");
    }
}

/** Tempo changes in MIDI files, Lathe Cloud and the assistant. */
void tempoFileTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Tempo changes in MIDI files, Lathe Cloud and the assistant" << std::endl;
    const std::vector<AutoPoint> everything { { 0.0, 100.0f, AutoShape::step, 0.0f }, { 8.0, 100.0f, AutoShape::linear, 0.0f }, { 16.0, 150.0f, AutoShape::step, 0.0f },
                                              { 20.0, 80.0f, AutoShape::curve, 0.6f }, { 24.0, 200.0f, AutoShape::step, 0.0f } };
    auto near = [] (double a, double b, double by) { return std::abs (a - b) <= by; };

    // --- MIDI files
    {
        Edit e;
        e.sampleRate = 48000.0;
        e.tempoLane.points = everything;
        auto t = e.addTrack (TrackKind::midi, "Keys");
        Clip c;
        c.kind = ClipKind::midi;
        c.length = 40.0;
        for (int b = 0; b < 40; ++b)
            c.notes.push_back ({ 60, (double) b, 0.5, 0.8f });
        t->clips.push_back (c);
        const auto map = e.tempoMap();
        for (double from : { 0.0, 10.0 })
        {
            const auto file = midiexport::build (e, midiexport::songItems (e), from, "Song");
            MemoryOutputStream out;
            file.writeTo (out, 1);
            MemoryInputStream in (out.getData(), out.getDataSize(), false);
            const auto back = midiimport::read (in, "x");
            Edit other;
            other.sampleRate = 48000.0;
            other.tempoLane.points = back.tempoChanges;
            const auto their = other.tempoMap();
            double worst = 0.0;
            for (double b = 0.0; from + b < 40.0; b += 1.0)
                worst = jmax (worst, std::abs (their.secondsAt (b) - map.secondsBetween (from, from + b)));
            check (back.error.isEmpty() && worst < 0.0005, "a MIDI file has every tempo change, gradual ones in small steps, from bar " + String (from / 4.0 + 1.0, 1)
                                                               + ": every beat within " + String (worst * 1000.0, 3) + " ms");
        }
        Edit plain;
        plain.tempo = 87.31;
        plain.tracks = e.tracks;
        check (e.tempoLane.shown, "a song that gets tempo changes shows their lane");
        const auto file = midiexport::build (plain, midiexport::songItems (plain), 0.0, "Song");
        MidiMessageSequence tempos;
        file.findAllTempoEvents (tempos);
        MemoryOutputStream out;
        file.writeTo (out, 1);
        MemoryInputStream in (out.getData(), out.getDataSize(), false);
        const auto back = midiimport::read (in, "x");
        check (tempos.getNumEvents() == 1 && back.tempoChanges.empty() && near (back.tempo, 87.31, 0.001), "a song at one tempo still has the one");
    }

    // --- Lathe Cloud
    {
        auto maker = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };
        const auto wav = writeSampleWav (dir.getChildFile ("cloud tempo.wav"), std::vector<float> (48000 * 4, 0.1f));
        auto clip = [&] (double start, double length)
        {
            Clip c;
            c.kind = ClipKind::audio;
            c.name = "take";
            c.file = wav;
            c.start = start;
            c.length = length;
            return c;
        };
        Edit a;
        a.sampleRate = 48000.0;
        auto t = a.addTrack (TrackKind::audio, "Vox");
        t->clips = { clip (0.0, 8.0), clip (16.0, 8.0) };   // four seconds each
        for (auto& c : t->clips)
            c.id = a.newId();
        const auto base = a.toVar (false);
        auto change = [&] (const var& from, std::function<void (Edit&)> f)
        {
            Edit e;
            e.loadFrom (from, File(), maker);
            f (e);
            return e.toVar (false);
        };
        auto secondsOf = [&] (const var& project)
        {
            Edit e;
            e.loadFrom (project, File(), maker);
            const auto map = e.tempoMap();
            std::vector<double> out;
            for (auto& c : e.tracks[0]->clips)
                out.push_back (map.secondsBetween (c.start, c.end()));
            return out;
        };
        auto allFour = [&] (const var& project, size_t count)
        {
            const auto s = secondsOf (project);
            return s.size() == count && std::all_of (s.begin(), s.end(), [&] (double x) { return near (x, 4.0, 1.0e-6); });
        };
        const auto faster = change (base, [] (Edit& e)
        {
            e.retime ([&] { e.tempoLane.points = { { 0.0, 120.0f, AutoShape::step, 0.0f }, { 16.0, 160.0f, AutoShape::step, 0.0f } }; });
        });
        const auto slower = change (base, [] (Edit& e)
        {
            e.retime ([&] { e.tempoLane.points = { { 0.0, 90.0f, AutoShape::linear, 0.0f }, { 24.0, 110.0f, AutoShape::step, 0.0f } }; });
        });
        const auto addsOne = change (base, [&] (Edit& e)
        {
            auto c = clip (24.0, 8.0);
            c.id = e.newId();
            e.tracks[0]->clips.push_back (c);
            e.moveClip (e.tracks[0]->clips[0], 32.0);
        });
        check (cloud::requiredAppVersion (faster) == "0.30.0" && cloud::requiredAppVersion (base) != "0.30.0", "a song with tempo changes needs 0.30.0 to open from the cloud");
        check (cloud::describeChanges (base, faster).joinIntoString ("; ").contains ("Tempo 120 to 160 at bar 5"),
               "the changes say so in words (" + cloud::describeChanges (base, faster).joinIntoString ("; ") + ")");
        for (bool yoursHasTempo : { true, false })
        {
            const auto m = yoursHasTempo ? cloud::mergeProjects (base, faster, addsOne) : cloud::mergeProjects (base, addsOne, faster);
            check (m.conflicts.empty() && allFour (m.project, 3) && m.project["tempoLane"]["points"].size() == 2 && (int) m.project["version"] == Edit::kTempoFormat,
                   String (yoursHasTempo ? "your" : "their") + " tempo changes and the other's new and moved audio combine: every clip plays the same four seconds");
        }
        auto both = cloud::mergeProjects (base, faster, slower);
        check (both.conflicts.size() == 1 && both.conflicts[0].what == "Tempo changes" && allFour (both.project, 2),
               "both changing the tempo is one thing to choose (" + (both.conflicts.empty() ? String ("none") : both.conflicts[0].what + ": " + both.conflicts[0].yours + " / " + both.conflicts[0].theirs)
                   + (both.conflicts.size() > 1 ? ", and " + both.conflicts[1].what : String()) + ")");
        if (! both.conflicts.empty())
        {
            both.conflicts[0].takeYours (both.project);
            check (allFour (both.project, 2) && (double) both.project["tempoLane"]["points"][1][1] == 160.0, "...and taking yours works the audio's lengths out again");
        }
        const auto plainFaster = change (base, [] (Edit& e) { e.setTempo (150.0); });
        const auto m = cloud::mergeProjects (base, plainFaster, addsOne);
        check (m.conflicts.empty() && allFour (m.project, 3) && (int) m.project["version"] < Edit::kTempoFormat, "a plain tempo change combines the same way");
        auto hidden = change (faster, [] (Edit& e) { e.tempoLane.shown = false; });
        check (cloud::describeChanges (faster, hidden).isEmpty() && cloud::mergeProjects (faster, hidden, faster).conflicts.empty(), "hiding the lane is no change");
    }

    // --- the assistant
    {
        Edit e;
        e.sampleRate = 48000.0;
        auto t = e.addTrack (TrackKind::midi, "Keys");
        e.commitUndoStep();
        Engine engine (host, pool, props);
        engine.setEdit (&e);
        engine.rebuild();
        FakeDevice dev (2, 2, 0, 0, 256);
        engine.audioDeviceAboutToStart (&dev);
        assistant::Tools tools (e, engine);
        String status;
        auto change = [&] (const String& json)
        {
            const auto r = tools.call ("edit_session", JSON::parse ("{\"changes\":[" + json + "]}"), status);
            e.sendSynchronousChangeMessage();
            return r;
        };
        auto textOf = [] (const var& r) { return r["content"][0]["text"].toString(); };
        auto failed = [] (const var& r) { return (bool) r.getProperty ("isError", false); };

        auto r = change (R"({"action":"set_tempo_changes","points":[{"bar":9,"value":128},{"bar":17,"bpm":90,"shape":"straight"},{"bar":21,"value":"140 BPM"}]})");
        check (! failed (r) && e.tempoLane.points.size() == 4 && e.tempoAt (0.0) == 120.0 && e.tempoAt (32.0) == 128.0 && e.tempoAt (31.9) == 120.0
                   && near (e.tempoAt (72.0), 115.0, 1.0e-6) && e.tempoAt (200.0) == 140.0,
               "set_tempo_changes: the song's tempo is kept up to the first one (" + textOf (r).fromFirstOccurrenceOf ("- ", false, false) + ")");
        r = change (R"({"action":"set_tempo_changes","from_bar":3,"to_bar":5,"start":120,"end":100})");
        check (! failed (r) && near (e.tempoAt (12.0), 110.0, 1.0e-6) && e.tempoAt (20.0) == 100.0 && e.tempoAt (30.0) == 100.0 && e.tempoAt (32.0) == 128.0,
               "a gradual change, holding its last tempo until the next one");
        e.undo();
        check (e.tempoAt (20.0) == 120.0 && e.tempoAt (32.0) == 128.0, "one undo step");
        e.insertMarker = 40.0;
        r = change (R"({"action":"set_tempo","bpm":130})");
        check (! failed (r) && e.tempoAt (32.0) == 130.0 && e.tempoAt (0.0) == 120.0 && textOf (r).contains ("from bar 9 to 17"),
               "set_tempo changes the part the playhead is in, and says so (" + textOf (r).fromFirstOccurrenceOf ("- ", false, false) + ")");
        auto d = JSON::parse (textOf (tools.call ("describe_session", JSON::parse ("{}"), status)));
        check ((double) d["tempo_bpm"] == 130.0 && d["tempo_changes"].size() == 4 && d["tempo_changes"][2]["shape"].toString() == "straight",
               "describe_session has the tempo at the playhead and the changes");
        r = change (R"({"action":"set_automation","track":"Keys","lane":"tempo","points":[{"bar":1,"value":90}]})");
        check (failed (r) && textOf (r).contains ("set_tempo_changes") && t->automation.empty(), "a track can't have a tempo lane: it points to the right action");
        check (failed (change (R"({"action":"set_tempo_changes","track":"Keys","points":[{"bar":1,"value":90}]})"))
                   && failed (change (R"({"action":"set_tempo_changes","points":[{"bar":1,"value":900}]})"))
                   && failed (change (R"({"action":"set_tempo_changes","points":[{"bar":1,"value":"fast"}]})"))
                   && failed (change (R"({"action":"set_tempo_changes"})")) && e.tempoLane.points.size() == 4,
               "a track, a tempo out of range, or nothing given is refused and changes nothing");
        r = tools.call ("write_notes", JSON::parse (R"({"track":"Keys","from_bar":19,"to_bar":20,"pattern":"c4+20ms c4 c4 c4"})"), status);
        check (! failed (r) && ! t->clips.empty() && ! t->clips[0].notes.empty(), "write_notes takes a pattern there");
        if (! t->clips.empty() && ! t->clips[0].notes.empty())
        {
            const double at = t->clips[0].start + t->clips[0].notes[0].start;
            check (near (e.tempoMap().secondsBetween (72.0, at), 0.020, 0.0002), "...its milliseconds at the tempo there (" + String (e.tempoMap().secondsBetween (72.0, at) * 1000.0, 2) + " ms)");
        }
        r = tools.call ("get_notes", JSON::parse (R"({"track":"Keys","from_bar":19,"to_bar":20,"format":"pattern"})"), status);
        check (textOf (r).contains ("115 to 127.5 BPM"), "get_notes says the tempo there (" + textOf (r).upToFirstOccurrenceOf ("\n", false, false) + ")");
        r = change (R"({"action":"clear_tempo_changes","from_bar":17})");
        check (! failed (r) && e.tempoAt (200.0) == 130.0 && e.tempoAt (0.0) == 120.0, "clear_tempo_changes from a bar on");
        r = change (R"({"action":"clear_tempo_changes"})");
        check (! failed (r) && ! e.tempoLane.hasContent() && e.tempo == 120.0, "...and all of them");
        check (failed (change (R"({"action":"clear_tempo_changes"})")), "...and says when there are none");
        engine.audioDeviceStopped();
        engine.setEdit (nullptr);
    }

    // --- analyze_mix's bars where the tempo changes
    {
        assistant::MixAnalysis a ({ { "Mix", true, false } }, 48000.0, 96000.0, 1.0, 96000 + 48000 + 48000, 1, { 0.0, 96000.0, 144000.0, 192000.0 });
        AudioBuffer<float> b (2, 192000);
        b.clear();
        for (int i = 96000; i < 144000; ++i)
            b.setSample (0, i, 0.5f * std::sin ((float) i * 0.05f)), b.setSample (1, i, 0.5f * std::sin ((float) i * 0.05f));
        for (int at = 0; at < 192000; at += 512)
            a.add (0, b, at, jmin (512, 192000 - at), at);
        const auto report = a.report();
        int loud = 0, loudAt = -1;
        if (auto* s = report["sections"].getArray())
            for (int i = 0; i < s->size(); ++i)
                if (const auto v = (*s)[i]["loudness_lufs"]; v.isDouble() && (double) v > -40.0)
                    ++loud, loudAt = i;
        check (report["sections"].size() == 3 && loud == 1 && loudAt == 1, "analyze_mix goes by the song's bars where they get shorter (" + JSON::toString (report["sections"], true).substring (0, 300) + ")");
    }
}

/** LatheTests --reference <folder>: renders songs with one tempo (MIDI, audio, a stretched clip,
    automation, LFOs, a tempo-synced Echo, a loop, launch clips, the metronome) as raw floats, live
    and offline. Not a test: run it on two builds and compare the files, to show that a song with
    no tempo changes still plays the same samples. */
int writeReference (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir, const File& out)
{
    out.createDirectory();
    Random rnd (77);
    AudioBuffer<float> noise (2, 48000 * 9);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < noise.getNumSamples(); ++i)
            noise.setSample (ch, i, 0.3f * (rnd.nextFloat() - 0.5f) * (float) std::exp (-(i % 12000) / 3000.0)
                                        + 0.2f * (float) std::sin (i * 0.031 * (1 + ch)));
    const auto wavFile = dir.getChildFile ("reference.wav");
    {
        std::unique_ptr<OutputStream> stream (wavFile.createOutputStream());
        WavAudioFormat wav;
        auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
        w->writeFromAudioSampleBuffer (noise, 0, noise.getNumSamples());
    }
    auto write = [&] (const String& name, const Played& p)
    {
        FileOutputStream f (out.getChildFile (name + ".f32"));
        f.setPosition (0);
        f.truncate();
        f.write (p.l.data(), p.l.size() * sizeof (float));
        f.write (p.r.data(), p.r.size() * sizeof (float));
        std::cout << name << ": " << p.l.size() << " samples" << std::endl;
    };

    struct Case { double tempo; int num, den; };
    for (auto& cs : { Case { 120.0, 4, 4 }, Case { 123.7, 3, 4 }, Case { 87.31, 7, 8 }, Case { 211.0, 5, 4 }, Case { 112.0, 6, 8 } })
    {
        Edit e;
        e.sampleRate = 48000.0;
        e.tempo = cs.tempo;
        e.timeSigNum = cs.num;
        e.timeSigDen = cs.den;
        e.ensureScenes();
        const double bpb = e.beatsPerBar();
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto drums = e.addTrack (TrackKind::midi, "Drums");
        auto vox = e.addTrack (TrackKind::audio, "Vox");
        auto loop = e.addTrack (TrackKind::audio, "Loop");
        auto bus = e.addTrack (TrackKind::bus, "Echo");
        auto add = [&] (Track& t, const String& id)
        {
            PluginDescription d;
            for (auto& x : devices::all())
                if (x.id == id)
                    d = devices::describe (x);
            Engine eng (host, pool, props);
            String error;
            auto slot = eng.makeSlot (d, {}, error, false);
            if (slot->instance == nullptr)
                std::cout << "missing " << id << ": " << error << std::endl;
            t.plugins.push_back (slot);
            return slot;
        };
        auto synth = add (*keys, "poly");
        add (*drums, "drums");
        add (*bus, "delay");
        for (auto* t : { keys.get(), vox.get() })
            t->getSend (bus->id, true)->levelDb = -9.0f;

        for (int k = 0; k < 2; ++k)
        {
            Clip m;
            m.id = e.newId();
            m.kind = ClipKind::midi;
            m.start = k * 8.0 + 0.25;
            m.length = 7.3;
            for (int i = 0; i < 24; ++i)
                m.notes.push_back ({ 48 + (i * 7) % 24, i / 3.0, 0.29, 0.5f + 0.02f * (float) i });
            m.events.push_back ({ 1.7, { 0xb0, 74, 90 }, 3 });
            keys->clips.push_back (m);
            Clip d = m;
            d.id = e.newId();
            d.notes.clear();
            for (int i = 0; i < 29; ++i)
                d.notes.push_back ({ i % 3 == 0 ? 36 : 42, i * 0.25, 0.1, 0.8f });
            drums->clips.push_back (d);
        }
        Clip a;
        a.id = e.newId();
        a.kind = ClipKind::audio;
        a.file = wavFile;
        a.start = 0.37;
        a.length = 9.1;
        a.sourceOffset = 1234;
        vox->clips.push_back (a);
        e.splitClip (*vox, a.id, 5.21);
        Clip w = a;
        w.id = e.newId();
        w.start = 1.0;
        w.length = 6.0;
        loop->clips.push_back (w);
        e.setClipTempo (loop->clips[0], 101.0, true);
        loop->clips[0].pitchSemitones = 2;

        AutoLane vol;
        vol.target = AutoTarget::volume();
        vol.points = { { 0.0, -12.0f, AutoShape::linear, 0.0f }, { 3.3, 0.0f, AutoShape::curve, 0.6f }, { 9.1, -20.0f, AutoShape::step, 0.0f }, { 11.0, -3.0f, AutoShape::linear, 0.0f } };
        vox->automation.push_back (vol);
        AutoLane pan;
        pan.target = AutoTarget::pan();
        pan.points = { { 0.0, 0.0f, AutoShape::linear, 0.0f } };
        LfoRegion r1;
        r1.start = 1.0; r1.end = 6.5; r1.rate = "1/8t"; r1.shape = LfoShape::triangle;
        LfoRegion r2;
        r2.start = 7.0; r2.end = 12.0; r2.synced = false; r2.hz = 3.3f; r2.shape = LfoShape::smoothRandom;
        pan.lfos = { r1, r2 };
        drums->automation.push_back (pan);
        if (synth->instance != nullptr)
            if (auto params = Edit::automatableParameters (*synth); ! params.empty())
            {
                AutoLane p;
                p.target = Edit::parameterTarget (*synth, *params[jmin ((size_t) 3, params.size() - 1)]);
                p.points = { { 0.0, 0.2f, AutoShape::linear, 0.0f }, { 10.0, 0.8f, AutoShape::linear, 0.0f } };
                keys->automation.push_back (p);
            }

        Clip s = keys->clips[0];
        s.length = 3.0;
        e.setSlotClip (*keys, 0, s);
        s.launch.actionA = FollowAction::next;
        s.length = 2.3;
        e.setSlotClip (*keys, 1, s);
        Clip sa = a;
        sa.length = 2.7;
        e.setSlotClip (*vox, 0, sa);
        Clip sw = loop->clips[0];
        sw.length = 4.0;
        e.setSlotClip (*loop, 0, sw);

        std::vector<std::shared_ptr<StretchedAudio>> waiting;
        for (auto& c : loop->clips)
            waiting.push_back (pool.getStretches().get (c.file, c.stretchRatio (e.tempo), c.pitchShift()));
        String error;
        pool.getStretches().waitFor (waiting, {}, error);

        // Each part starts from devices as they were made: an instrument's state would carry over.
        auto fresh = [&]
        {
            for (auto& t : e.allTracks())
                for (auto& p : t->plugins)
                    if (p->instance != nullptr)
                        p->instance->reset(), p->preparedRate = 0.0;
        };
        const auto name = String (cs.tempo) + "-" + String (cs.num) + "-" + String (cs.den);
        fresh();
        write (name + " offline", renderMix (host, pool, props, e, 256, 0.6, 14.0));
        e.loopEnabled = true;
        e.loopStart = bpb;
        e.loopEnd = bpb * 2.5;
        fresh();
        write (name + " loop", renderLive (host, pool, props, e, 256, 48000 * 9, 1, [] (Engine& eng, int64) { eng.metronomeOn = true; }));
        e.loopEnabled = false;
        fresh();
        write (name + " launch", renderLive (host, pool, props, e, 256, 48000 * 9, 1, [&] (Engine& eng, int64 at)
        {
            eng.followSeed = 5;
            if (at == 256 * 100) eng.launchScene (0);
            if (at == 256 * 700) eng.launchSlot (keys->id, 1);
            if (at == 256 * 1100) eng.stopTrackClips (vox->id);
            if (at == 256 * 1300) eng.backToArrangement();
        }));
    }
    return 0;
}

//==============================================================================
/** Takes that mustn't get lost: closing or crashing in the middle of one, a full disk, inputs that
    aren't there. */
static void testKeepingTakes (PluginHost& host, AudioPool& pool, PropertiesFile& props)
{
    std::cout << "Keeping takes" << std::endl;
    const auto dir = File::getSpecialLocation (File::tempDirectory).getChildFile ("lathe-takes-" + String (Random::getSystemRandom().nextInt64()));
    AudioBuffer<float> input (2, 256 * 400);
    for (int i = 0; i < input.getNumSamples(); ++i)
        input.setSample (0, i, 0.25f), input.setSample (1, i, 0.25f);

    struct Rig
    {
        Rig (PluginHost& h, AudioPool& p, PropertiesFile& s, Edit& e, const File& folder, int inputs = 2) : eng (h, p, s), dev (inputs, 2, 100, 200, 256)
        {
            e.sampleRate = 48000.0;
            e.workDir = folder;
            eng.onStatus = [this] (const String& m) { said.add (m); };
            eng.setEdit (&e);
            eng.audioDeviceAboutToStart (&dev);
            eng.rebuild();
        }
        ~Rig()   { eng.audioDeviceStopped(); eng.setEdit (nullptr); }
        Engine eng;
        FakeDevice dev;
        StringArray said;
    };

    // The disk fills up in the middle.
    {
        Edit e;
        Rig rig (host, pool, props, e, dir.getChildFile ("Full"));
        auto t = e.addTrack (TrackKind::audio, "Vox");
        t->arm = true;
        rig.eng.rebuild();
        rig.eng.diskRoomForTests = 256 * 100;
        String why;
        bool kept = false;
        rig.eng.onRecordingProblem = [&] (const String& w, bool k) { why = w; kept = k; };
        rig.eng.toggleRecord();
        for (int i = 0; i < 400 && rig.eng.isRecording(); ++i)
        {
            runCallbacks (rig.eng, 1, &input);
            Thread::sleep (1);   // the disk thread's turn
            rig.eng.watchTakesForTests();
        }
        check (! rig.eng.isRecording() && ! rig.eng.isPlaying() && why.isNotEmpty(), "a full disk stops the recording and says so (" + why + ")");
        check (kept && t->clips.size() == 1, "...and what was recorded up to then is a clip");
        if (t->clips.size() == 1)
        {
            const auto there = takes::samplesOnDisk (t->clips[0].file);
            const double spb = e.tempoMap (48000.0).startSamplesPerBeat();
            check (there > 0 && there <= 256 * 100 && std::abs (t->clips[0].length * spb - (double) (there - t->clips[0].sourceOffset)) < 1.0,
                   "...as long as what's in the file (" + String (there) + " samples), not as long as it ran");
        }

        // No room at all: nothing to keep, and it doesn't claim there is.
        e.getAudioDir().getChildFile ("Vox 2.wav").deleteFile();
        rig.eng.diskRoomForTests = 0;
        why = {};
        rig.eng.toggleRecord();
        for (int i = 0; i < 400 && rig.eng.isRecording(); ++i)
        {
            runCallbacks (rig.eng, 1, &input);
            Thread::sleep (1);
            rig.eng.watchTakesForTests();
        }
        check (why.isNotEmpty() && ! kept && t->clips.size() == 1 && ! e.getAudioDir().getChildFile ("Vox 2.wav").exists(),
               "a disk that was full already leaves no take, and it says nothing was recorded");
    }

    // A crash in the middle: the note, the song as it was, and the WAV bring the takes back.
    {
        const auto folder = dir.getChildFile ("Crash");
        const auto copy = dir.getChildFile ("After");
        String uid;
        File noteCopy;
        {
            Edit e;
            Rig rig (host, pool, props, e, folder);
            auto a = e.addTrack (TrackKind::audio, "Vox");
            auto m = e.addTrack (TrackKind::midi, "Keys");
            a->arm = true;
            uid = a->uid;
            auto slot = std::make_shared<PluginSlot>();   // plays a note 10000 samples into the take (beat 2 is 48000)
            slot->instance = std::make_unique<NoteGenerator> (58000, 68000);
            slot->description.name = "Gen";
            rig.eng.prepareSlot (*slot);
            m->plugins.push_back (slot);
            m->arm = true;
            rig.eng.rebuild();
            int noted = 0;
            rig.eng.onTakesNoted = [&noted] { ++noted; };
            e.insertMarker = 2.0;
            rig.eng.seekTo (2.0);
            rig.eng.toggleRecord();
            rig.eng.watchTakesForTests();
            check (! e.takesFile().existsAsFile(), "no note before the recording has begun");
            runCallbacks (rig.eng, 300, &input);
            Thread::sleep (200);
            rig.eng.watchTakesForTests();
            check (noted == 1 && e.takesFile() == folder.getChildFile ("Untitled.lathe-takes") && e.takesFile().existsAsFile(),
                   "a running recording has a note beside the song");
            // As the disk is if Lathe goes now: the file isn't closed.
            check (takes::samplesOnDisk (folder.getChildFile ("Audio/Vox 1.wav")) > 0, "...and its WAV can be read before it's closed");
            folder.copyDirectoryTo (copy);
            noteCopy = copy.getChildFile ("Untitled.lathe-takes");
            rig.eng.finishAllRecording();
            check (! rig.eng.isRecording() && a->clips.size() == 1 && ! e.takesFile().existsAsFile(), "ending the recording keeps the take, and the note goes");
        }
        Edit e;
        e.sampleRate = 48000.0;
        e.workDir = copy;
        auto a = e.addTrack (TrackKind::audio, "Renamed");
        a->uid = uid;
        e.clearUndo();
        auto note = takes::Note::fromVar (JSON::parse (noteCopy));
        check (note.audio.size() == 1 && note.midi.size() == 1, "the note has both takes");
        for (auto& n : note.audio)
            n.file = File (dir.getChildFile ("gone")).getChildFile (n.file.getFileName());   // the folder was moved
        const auto names = takes::recover (e, note);
        check (names.size() == 2 && names[0] == "Renamed" && a->clips.size() == 1, "recovering puts the take on its track, though it was renamed");
        if (a->clips.size() == 1)
        {
            const auto& c = a->clips[0];
            const double spb = e.tempoMap (48000.0).startSamplesPerBeat();
            check (std::abs (c.start - 2.0) < 1.0e-6 && c.sourceOffset > 0 && c.file.existsAsFile() && c.file.isAChildOf (copy)
                       && std::abs (c.length * spb - (double) (takes::samplesOnDisk (c.file) - c.sourceOffset)) < 1.0,
                   "...where it was being recorded, latency off, as long as the file");
        }
        auto m = e.tracks.back();
        check (m->isMidi() && m->name == "Keys" && m->clips.size() == 1 && m->clips[0].notes.size() == 1 && m->clips[0].notes[0].pitch == 64,
               "a MIDI take comes back too, on a new track when the saved song didn't have it yet");
        check (e.undo() && a->clips.empty(), "...all as one undo step");
        check (takes::recover (e, takes::Note::fromVar (JSON::parse ("{ \"format\": \"lathe-takes\", \"audio\": [{}], \"midi\": [{\"events\": \"??\"}] }"))).isEmpty()
                   && takes::Note::fromVar ({}).isEmpty(), "a damaged note brings nothing back");
    }

    // Closing with a take running: nobody is told once the engine is going.
    {
        Edit e;
        int told = 0;
        auto t = e.addTrack (TrackKind::audio, "Vox");
        t->arm = true;
        {
            Engine eng (host, pool, props);
            e.sampleRate = 48000.0;
            e.workDir = dir.getChildFile ("Closing");
            eng.setEdit (&e);
            FakeDevice dev (2, 2, 0, 0, 256);
            eng.audioDeviceAboutToStart (&dev);
            eng.rebuild();
            eng.onRecordingFinished = [&told] { ++told; };
            eng.toggleRecord();
            runCallbacks (eng, 50, &input);
        }
        check (told == 0 && t->clips.size() == 1, "an engine that closes in the middle of a take keeps it, and calls nobody");
    }

    // Tracks that are recording, and inputs that aren't there.
    {
        Edit e;
        Rig rig (host, pool, props, e, dir.getChildFile ("Inputs"), 1);
        auto a = e.addTrack (TrackKind::audio), b = e.addTrack (TrackKind::audio);
        check (a->input.channel == 0 && b->input.channel == 0, "with a one-input interface every new track gets input 1");
        b->input.channel = 1;
        b->arm = true;
        rig.eng.rebuild();
        rig.said.clear();
        rig.eng.toggleRecord();
        check (! rig.eng.isRecording() && rig.said.size() == 1 && rig.said[0].contains ("input 2") && rig.said[0].contains ("only 1"),
               "a track set to an input that isn't there says so (" + rig.said.joinIntoString (" | ") + ")");
        b->arm = false;
        rig.eng.rebuild();
        rig.said.clear();
        rig.eng.toggleRecord();
        check (rig.said.size() == 1 && rig.said[0].startsWith ("Arm a track"), "with nothing armed it still says to arm one");
        a->arm = true;
        rig.eng.rebuild();
        rig.eng.toggleRecord();
        runCallbacks (rig.eng, 20, &input);
        check (rig.eng.isRecordingOn (a->id) && ! rig.eng.isRecordingOn (b->id), "the track being recorded is known, so it isn't deleted under the take");
        rig.eng.stop();
        check (! rig.eng.isRecordingOn (a->id), "...until it stops");
    }
    {
        Edit e;
        Rig rig (host, pool, props, e, dir.getChildFile ("Four"), 4);
        for (int i = 0; i < 4; ++i)
            check (e.addTrack (TrackKind::audio)->input.channel == i, "track " + String (i + 1) + " gets input " + String (i + 1));
        e.tracks[1]->input.channel = 0;
        check (e.addTrack (TrackKind::audio)->input.channel == 1, "past the last input, a new track gets the one that's free");
    }

    // Autosaves of songs that were never saved.
    {
        Edit e;
        check (e.autosaveFile() == File(), "a song without a folder has no autosave");
        e.workDir = dir.getChildFile ("Untitled A");
        e.ensureWorkDir();
        e.autosaveFile().replaceWithText ("{}");
        check (e.autosaveFile() == Edit::untitledAutosaveIn (e.workDir) && e.autosaveFile().existsAsFile(), "a never-saved song is autosaved in its own folder");
        e.removeAutosave();
        check (! e.workDir.exists(), "dropping it leaves no empty folder");
        e.ensureWorkDir();
        e.getAudioDir().getChildFile ("Take.wav").replaceWithText ("x");
        e.autosaveFile().replaceWithText ("{}");
        e.removeAutosave();
        check (! e.autosaveFile().exists() && e.getAudioDir().getChildFile ("Take.wav").existsAsFile(), "...but never takes a recording with it");
        e.projectFile = dir.getChildFile ("Song/Song.lathe");
        check (e.autosaveFile() == Edit::autosaveFileFor (e.projectFile), "a saved song's is beside it, as before");
    }
    dir.deleteRecursively();
}

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI juce;
    if (argc >= 2 && String (argv[1]) == "--random")   // LatheTests --random [seeds] [threads]
    {
        const int seeds = argc >= 3 ? String (argv[2]).getIntValue() : 300, threads = argc >= 4 ? String (argv[3]).getIntValue() : 4;
        const int failures = lathe::bench::checkRandom (seeds, threads, std::cout);
        std::cout << seeds << " random sessions on " << threads << " threads: " << failures << " differ from one thread" << std::endl;
        return failures == 0 ? 0 : 1;
    }
    if (argc >= 3 && String (argv[1]) == "--drums-to-midi")   // LatheTests --drums-to-midi <file> [from s] [to s]: tuning Convert to MIDI
    {
        // Prints "pitch start velocity" for every drum hit found in a recording, as the converter
        // sees it (mono, the file's rate). Not a test: for scoring the converter against real drums.
        AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> r (fm.createReaderFor (File::getCurrentWorkingDirectory().getChildFile (argv[2])));
        if (r == nullptr)
            return 2;
        const auto from = argc >= 4 ? (int64) (String (argv[3]).getDoubleValue() * r->sampleRate) : (int64) 0;
        const auto to = argc >= 5 ? jmin (r->lengthInSamples, (int64) (String (argv[4]).getDoubleValue() * r->sampleRate)) : r->lengthInSamples;
        const int n = (int) jmax ((int64) 0, to - from);
        AudioBuffer<float> b ((int) r->numChannels, n);
        r->read (&b, 0, n, from, true, true);
        for (int ch = 1; ch < b.getNumChannels(); ++ch)
            b.addFrom (0, 0, b, ch, 0, n);
        b.applyGain (0, 0, n, 1.0f / (float) jmax (1, b.getNumChannels()));
        for (auto& f : lathe::audiotomidi::drums (b.getReadPointer (0), n, r->sampleRate, false))
            std::cout << f.pitch << " " << String (f.start, 4) << " " << String (f.velocity, 3) << "\n";
        return 0;
    }
    if (argc >= 3 && String (argv[1]) == "--dump")    // LatheTests --dump <folder> [threads]
        return lathe::bench::dump (File::getCurrentWorkingDirectory().getChildFile (argv[2]), argc >= 4 ? String (argv[3]).getIntValue() : 1, std::cout);
    if (argc >= 4 && String (argv[1]) == "--crash-on-load")   // the crash-loop guard test's child: loads a plug-in that crashes
    {
        PropertiesFile::Options o;
        PropertiesFile p (File (argv[3]).getSiblingFile ("child.settings"), o);
        PluginHost h (p);
        AudioPool pl;
        Engine e (h, pl, p);
        e.loadGuardFile = File (argv[3]);
        // FlakyFixture, with settings it can't take: it crashes while Lathe loads them.
        VST3PluginFormat vst3;
        OwnedArray<PluginDescription> found;
        vst3.findAllTypesForFile (found, argv[2]);
        if (found.isEmpty())
            return 3;
        if (auto xml = found[0]->createXml())
            xml->writeTo (File (argv[3]).getSiblingFile ("crasher.xml"));
        // Settings it can't take, made the way a collaborator's Lathe would save them.
        String error;
        auto maker = vst3.createInstanceFromDescription (*found[0], 48000.0, 512, error);
        if (maker == nullptr)
            return 4;
        maker->prepareToPlay (48000.0, 512);
        maker->getParameters()[0]->setValueNotifyingHost (0.78f);
        {
            AudioBuffer<float> buf (2, 512);
            buf.clear();
            MidiBuffer midi;
            maker->processBlock (buf, midi);   // VST3 hands parameter changes over while processing
        }
        MemoryBlock theirs;
        maker->getStateInformation (theirs);
        File (argv[3]).getSiblingFile ("theirs.bin").replaceWithData (theirs.getData(), theirs.getSize());
        e.makeSlot (*found[0], theirs, error, false);
        std::cerr << "loaded without crashing: " << error << std::endl;
        return 0;   // not reached: the plug-in crashes while loading
    }
    if (argc >= 2 && String (argv[1]) == "--bench")   // LatheTests --bench [out.csv] [1,full]
    {
        const File csv = File::getCurrentWorkingDirectory().getChildFile (argc >= 3 ? argv[2] : "lathe-bench.csv");
        const auto modes = StringArray::fromTokens (argc >= 4 ? argv[3] : "1,full", ",", "");
        return lathe::bench::run (csv, modes, std::cout);
    }
    auto dir = File::getSpecialLocation (File::tempDirectory).getChildFile ("lathe-tests");
    dir.deleteRecursively();
    dir.createDirectory();
    // Drum Sampler kits (the starter kits are written the first time one loads): never the real Documents folder.
    devices::DrumSampler::kitsFolderOverride() = dir.getChildFile ("Kits");
    // Stretched audio for clips with a tempo or pitch: never the real cache folder.
    stretch::setCacheDirectory (dir.getChildFile ("Stretched Audio"));

    PropertiesFile::Options opts;
    opts.applicationName = "LatheTests";
    opts.filenameSuffix = ".settings";
    opts.folderName = dir.getFullPathName();
    PropertiesFile props (dir.getChildFile ("test.settings"), opts);

    PluginHost host (props);
    AudioPool pool;
    Edit edit;
    Engine engine (host, pool, props);

    edit.workDir = dir;
    edit.sampleRate = 48000.0;
    edit.tempo = 120.0;   // 24000 samples per beat at 48 kHz
    engine.setEdit (&edit);

    FakeDevice device (2, 2, 100, 200);
    engine.audioDeviceAboutToStart (&device);

    if (argc >= 3 && String (argv[1]) == "--reference")   // LatheTests --reference <folder>: see writeReference
    {
        engine.setEdit (nullptr);
        return writeReference (host, pool, props, dir, File::getCurrentWorkingDirectory().getChildFile (argv[2]));
    }

    if (argc >= 2 && String (argv[1]) == "--tempo")   // LatheTests --tempo: just the tempo lane's tests
    {
        engine.setEdit (nullptr);
        tempoTests (host, pool, props, dir);
        tempoLaunchTests (host, pool, props, dir);
        tempoFileTests (host, pool, props, dir);
        return failures == 0 ? 0 : 1;
    }

    std::cout << "Playback" << std::endl;
    {
        auto wav = writeImpulseWav (dir.getChildFile ("impulse.wav"), 48000, 0);
        auto t = edit.addTrack (TrackKind::audio, "A");
        t->input.channel = -1;
        Clip c;
        c.id = edit.newId();
        c.kind = ClipKind::audio;
        c.file = wav;
        c.start = 0.5;     // 12000 samples
        c.length = 1.0;
        t->clips.push_back (c);

        // Impulse 1000 samples into the file (clip edges have a short fade), clip at
        // beat 0.5 -> it should come out at 12000 + 1000.
        t->clips[0].file = writeImpulseWav (dir.getChildFile ("impulse2.wav"), 48000, 1000);
        ignoreUnused (wav);
        engine.rebuild();
        edit.insertMarker = 0.0;
        engine.play();
        auto out = runCallbacks (engine, 100);
        engine.stop();
        check (peakIndex (out) == 13000, "audio clip plays at the right sample (got " + String (peakIndex (out)) + ", want 13000)");
        check (std::abs (out[13000] - 0.5f) < 0.01f, "unity gain through track and master (got " + String (out[13000]) + ")");
    }

    std::cout << "Plug-in delay compensation" << std::endl;
    {
        // Second track plays the same clip; first track gets a 300-sample latency plug-in.
        auto t2 = edit.addTrack (TrackKind::audio, "B");
        t2->input.channel = -1;
        t2->clips.push_back (edit.tracks[0]->clips[0]);
        t2->clips.back().id = edit.newId();

        auto slot = std::make_shared<PluginSlot>();
        slot->instance = std::make_unique<LatencyPlugin> (300);
        slot->description.name = "Latency";
        engine.prepareSlot (*slot);
        edit.tracks[0]->plugins.push_back (slot);
        engine.rebuild();
        check (engine.getGraphLatency() == 300, "graph latency is 300 (got " + String (engine.getGraphLatency()) + ")");

        engine.play();
        auto out = runCallbacks (engine, 100);
        engine.stop();
        const int p = peakIndex (out);
        check (p == 13300, "both tracks line up after compensation (peak at " + String (p) + ", want 13300)");
        check (std::abs (out[(size_t) jmax (0, p)] - 1.0f) < 0.01f, "the two impulses sum to 1.0 (got " + String (out[(size_t) jmax (0, p)]) + ")");
    }

    std::cout << "Mute, solo, fader" << std::endl;
    {
        edit.tracks[1]->mute = true;
        engine.play();
        auto out = runCallbacks (engine, 100);
        engine.stop();
        check (std::abs (out[13300] - 0.5f) < 0.01f, "muting one track halves the sum");
        edit.tracks[1]->mute = false;

        edit.tracks[0]->solo = true;
        engine.play();
        out = runCallbacks (engine, 100);
        engine.stop();
        check (std::abs (out[13300] - 0.5f) < 0.01f, "solo silences the other track");
        edit.tracks[0]->solo = false;

        edit.master->volumeDb = -6.0206f;
        engine.play();
        runCallbacks (engine, 2);   // let the fader ramp settle
        engine.stop();
        engine.play();
        out = runCallbacks (engine, 100);
        engine.stop();
        check (std::abs (out[13300] - 0.5f) < 0.01f, "master at -6 dB halves the level (got " + String (out[13300]) + ")");
        edit.master->volumeDb = 0.0f;
    }

    std::cout << "Sends and returns" << std::endl;
    {
        auto bus = edit.addTrack (TrackKind::bus, "A Return");
        edit.tracks[1]->getSend (bus->id, true)->levelDb = 0.0f;
        edit.tracks[1]->mute = false;
        edit.tracks[0]->mute = true;
        engine.rebuild();
        engine.play();
        auto out = runCallbacks (engine, 100);
        engine.stop();
        check (std::abs (out[13300] - 1.0f) < 0.01f, "post-fader send adds the track again via the return (got " + String (out[13300]) + ")");
        edit.tracks[0]->mute = false;
        edit.removeTrack (bus->id);
        engine.rebuild();
    }

    std::cout << "Track groups" << std::endl;
    {
        // tracks[0] (with the latency plug-in) and tracks[1] both play the impulse at 13300.
        auto g = edit.createGroup ({ edit.tracks[0]->id });
        check (g != nullptr && edit.tracks[0]->groupId == g->id, "group created");
        engine.rebuild();

        g->mute = true;
        engine.play();
        auto out = runCallbacks (engine, 100);
        engine.stop();
        check (std::abs (out[13300] - 0.5f) < 0.01f, "group mute silences its member (got " + String (out[13300]) + ")");
        check (! edit.tracks[0]->mute.load() && edit.isEffectivelyMuted (*edit.tracks[0]), "member's own mute is untouched");
        g->mute = false;

        g->solo = true;
        engine.play();
        out = runCallbacks (engine, 100);
        engine.stop();
        check (std::abs (out[13300] - 0.5f) < 0.01f, "group solo plays only its members (got " + String (out[13300]) + ")");
        g->solo = false;

        edit.toggleGroupArm (g->id);
        check (edit.tracks[0]->arm.load() && edit.isGroupArmed (g->id), "arm all arms the members");
        edit.toggleGroupArm (g->id);
        check (! edit.tracks[0]->arm.load(), "and disarms them again");

        edit.ungroup (g->id);
        check (edit.groups.empty() && edit.tracks[0]->groupId == -1, "ungroup keeps the tracks, removes the group");
        engine.rebuild();
    }

    {
        Edit e;
        auto a = e.addTrack (TrackKind::audio, "A");
        auto b = e.addTrack (TrackKind::audio, "B");
        auto c = e.addTrack (TrackKind::midi, "C");
        auto d = e.addTrack (TrackKind::audio, "D");
        auto bus = e.addTrack (TrackKind::bus);
        auto g = e.createGroup ({ a->id, d->id, bus->id }, "Drums");
        check (g != nullptr && e.groupMembers (g->id).size() == 2, "returns can't join a group");
        check (e.tracks[0] == a && e.tracks[1] == d && e.tracks[2] == b, "members are moved next to each other");

        e.setTrackGroup (c->id, g->id);
        check (e.tracks[2] == c && c->groupId == g->id, "adding a track puts it after the other members");

        g->mute = true;
        g->collapsed = true;
        auto json = JSON::toString (e.toVar (false));
        Edit loaded;
        loaded.loadFrom (JSON::parse (json), File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
        auto lg = loaded.groups.empty() ? nullptr : loaded.groups[0];
        check (lg != nullptr && lg->name == "Drums" && lg->mute.load() && lg->collapsed && loaded.groupMembers (lg->id).size() == 3,
               "groups survive save and load");

        e.removeTrack (a->id);
        e.removeTrack (d->id);
        e.removeTrack (c->id);
        check (e.groups.empty(), "a group disappears with its last track");
    }

    std::cout << "Loop" << std::endl;
    {
        edit.loopEnabled = true;
        edit.loopStart = 0.0;
        edit.loopEnd = 1.0;   // 24000 samples
        engine.rebuild();
        edit.insertMarker = 0.0;
        engine.play();
        auto out = runCallbacks (engine, 200);   // 51200 samples
        engine.stop();
        int hits = 0;
        for (size_t i = 1; i < out.size(); ++i)
            if (std::abs (out[i]) > 0.9f)
                ++hits;
        check (hits == 2, "loop of one beat plays the impulse twice in 51200 samples (got " + String (hits) + ")");
        edit.loopEnabled = false;
        engine.rebuild();
    }

    std::cout << "Auto-stop (play to a bar, play the loop N times)" << std::endl;
    {
        edit.insertMarker = 0.0;
        engine.play();
        engine.setAutoStop (0.5, 0);   // 12000 samples: not a block boundary
        check (std::abs (engine.getAutoStopBeats() - 0.5) < 1.0e-9, "the stop point reads back in beats");
        runCallbacks (engine, 100);
        check (! engine.isPlaying() && std::abs (engine.getPlayheadBeats() - 0.5) < 1.0e-9 && engine.getAutoStopBeats() < 0.0,
               "stops by itself exactly on the stop sample, mid-block (at " + String (engine.getPlayheadBeats(), 6) + " beats)");

        engine.play();
        engine.setAutoStop (0.5, 0);
        engine.stop();
        check (engine.getAutoStopBeats() < 0.0 && engine.getLoopPassesLeft() == 0, "Stop cancels a pending auto-stop");
        engine.play();
        engine.setAutoStop (0.5, 0);
        engine.seekTo (0.25);
        check (engine.getAutoStopBeats() < 0.0, "a seek cancels it too");
        engine.stop();

        edit.loopEnabled = true;
        edit.loopStart = 0.0;
        edit.loopEnd = 1.0;   // 24000 samples
        engine.rebuild();
        edit.insertMarker = 0.0;
        engine.play();
        engine.setAutoStop (-1.0, 2);
        auto out = runCallbacks (engine, 300);   // 76800 samples: room for three passes
        int hits = 0;
        for (size_t i = 1; i < out.size(); ++i)
            if (std::abs (out[i]) > 0.9f)
                ++hits;
        check (hits == 2 && ! engine.isPlaying() && std::abs (engine.getPlayheadBeats() - 1.0) < 1.0e-9 && engine.getLoopPassesLeft() == 0,
               "loop_times 2: two passes, then stops at the loop end (hits " + String (hits) + ", at " + String (engine.getPlayheadBeats(), 6) + ")");
        edit.loopEnabled = false;
        engine.rebuild();
        engine.stop();
    }

    testKeepingTakes (host, pool, props);

    std::cout << "Asking for text, and scrolling over faders" << std::endl;
    {
        Fader fader;
        Knob pan (true);
        check (! fader.isScrollWheelEnabled() && ! pan.isScrollWheelEnabled(), "scrolling over the mixer's faders and knobs doesn't move them");

        // The mixer itself, with more tracks than fit: a sideways scroll anywhere on it.
        {
            Edit e;
            for (int i = 0; i < 16; ++i)
                e.addTrack (TrackKind::audio)->volumeDb = -6.0f;
            e.addTrack (TrackKind::bus);
            e.tracks[0]->getSend (e.buses[0]->id, true)->levelDb = -12.0f;
            Engine eng (host, pool, props);
            eng.setEdit (&e);
            {
                AppContext ctx { e, eng, host, pool, props };
                MixerView mixer (ctx);
                mixer.setSize (900, 700);
                Viewport* view = nullptr;
                for (auto* c : mixer.getChildren())
                    if (auto* v = dynamic_cast<Viewport*> (c); v != nullptr && v->getWidth() > 400)
                        view = v;
                const auto now = Time::getCurrentTime();
                auto scroll = [&] (Component& c, float dx)
                {
                    const auto at = c.getLocalBounds().getCentre().toFloat();
                    MouseEvent m (Desktop::getInstance().getMainMouseSource(), at, {}, MouseInputSource::defaultPressure, 0, 0, 0, 0,
                                  &c, &c, now, at, now, 1, false);
                    c.mouseWheelMove (m, { dx, 0.0f, false, true, false });
                };
                std::vector<Slider*> sliders;
                std::function<void (Component&)> collect = [&] (Component& c)
                {
                    if (auto* s = dynamic_cast<Slider*> (&c)) sliders.push_back (s);
                    for (auto* child : c.getChildren()) collect (*child);
                };
                collect (mixer);
                int stuck = 0, moved = 0;
                for (auto* s : sliders)
                {
                    if (! s->isVisible())
                        continue;
                    const auto value = s->getValue();
                    view->setViewPosition (0, 0);
                    scroll (*s, -0.3f);
                    stuck += view->getViewPositionX() == 0 ? 1 : 0;
                    moved += s->getValue() != value ? 1 : 0;
                }
                check (view != nullptr && sliders.size() > 30 && stuck == 0 && moved == 0,
                       "scrolling sideways over any fader or knob scrolls the mixer, the master's too, and moves none of them (" + String (sliders.size())
                           + " tried, " + String (stuck) + " didn't scroll, " + String (moved) + " moved)");
                bool kept = true;
                for (auto& t : e.tracks)
                    kept = kept && std::abs (t->volumeDb.load() + 6.0f) < 1.0e-6f && std::abs (t->pan.load()) < 1.0e-6f;
                check (kept, "...so the mix is as it was");
            }
            eng.setEdit (nullptr);
        }

        // Waits for what it's waiting for, not a fixed time: a busy build machine can take a while to open a window.
        auto waitUntil = [] (std::function<bool()> done)
        {
            const auto giveUp = Time::getMillisecondCounter() + 20000;
            while (! done() && Time::getMillisecondCounter() < giveUp)
                MessageManager::getInstance()->runDispatchLoopUntil (10);
            return done();
        };
        auto ask = [&waitUntil] (const String& typed, bool mayBeEmpty, bool& enabled) -> StringArray
        {
            // Shared, so an answer that came after we gave up would still have somewhere to go.
            auto got = std::make_shared<StringArray>();
            askForText ("Name", {}, "old", [got] (const String& s) { got->add ("<" + s + ">"); }, mayBeEmpty);
            Component::SafePointer<AlertWindow> w (dynamic_cast<AlertWindow*> (Component::getCurrentlyModalComponent()));
            enabled = false;
            if (w == nullptr)
                return { "no window" };
            w->getTextEditor ("text")->setText (typed);
            // The editor posts a message when its text changes; one posted now arrives after it.
            auto handled = std::make_shared<bool> (false);
            MessageManager::callAsync ([handled] { *handled = true; });
            if (! waitUntil ([&] { return *handled; }) || w == nullptr)
                return { "the typing was never handled" };
            enabled = w->getButton ("OK")->isEnabled();
            w->exitModalState (enabled ? 1 : 0);
            // The window goes once its answer has been given.
            if (! waitUntil ([&] { return w == nullptr; }))
                return { "the window never closed" };
            return *got;
        };
        // JUCE lays a window out by the screen it's on, and crashes without one (the Linux build machines).
        if (Desktop::getInstance().getDisplays().getPrimaryDisplay() == nullptr)
        {
            std::cout << "  skip  asking for text: this machine has no screen" << std::endl;
        }
        else
        {
            bool enabled = false;
            check (ask ("New", false, enabled) == StringArray ("<New>") && enabled, "a name that's typed comes back");
            check (ask ("  ", false, enabled).isEmpty() && ! enabled, "OK is greyed out while a name is blank");
            check (ask ("", true, enabled) == StringArray ("<>") && enabled, "a push's description may be left empty");
        }
    }

    std::cout << "The transport in small windows" << std::endl;
    {
        Edit e;
        e.addTrack (TrackKind::audio);
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        {
            AppContext ctx { e, eng, host, pool, props };
            TransportBar bar (ctx);
            auto button = [&bar] (const String& text) -> Component*
            {
                for (auto* c : bar.getChildren())
                    if (auto* b = dynamic_cast<TextButton*> (c); b != nullptr && (b->getButtonText() == text || b->getButtonText().endsWith (" " + text)))
                        return b;
                return nullptr;
            };
            auto* toArrangement = button ("Back to Arrangement");
            auto* toAutomation = button ("Automation");
            std::vector<Component*> always { &bar.getPlayButton(), &bar.getStopButton(), &bar.getRecordButton(), button ("Loop"), button ("Click"),
                                             button ("Arrange"), button ("Launch"), button ("Mix") };
            check (toArrangement != nullptr && toAutomation != nullptr && std::find (always.begin(), always.end(), nullptr) == always.end(),
                   "the transport's buttons are there to check");

            // Every width a window can have (Main.cpp: 900 and up), with and without the two buttons that come and go.
            StringArray wrong;
            for (int extras = 0; extras < 4; ++extras)
            {
                toArrangement->setVisible ((extras & 1) != 0);
                toAutomation->setVisible ((extras & 2) != 0);
                for (int width = 900; width <= 1700; ++width)
                {
                    bar.setSize (width, theme::transportHeight);
                    bar.resized();
                    const auto where = " at " + String (width) + ", " + String (extras);
                    for (auto* c : always)
                        if (! c->isVisible())
                            wrong.add ("hidden" + where);
                    for (auto* c : { &bar.getPlayButton(), &bar.getStopButton(), &bar.getRecordButton() })
                        if (c->getWidth() != 34)
                            wrong.add ("squeezed" + where);
                    for (int i = 0; i < bar.getNumChildComponents(); ++i)
                    {
                        auto* c = bar.getChildComponent (i);
                        if (! c->isVisible())
                            continue;
                        if (c->getWidth() < 18 || ! bar.getLocalBounds().contains (c->getBounds()))
                            wrong.add ("cut off" + where);
                        for (int k = i + 1; k < bar.getNumChildComponents(); ++k)
                            if (auto* other = bar.getChildComponent (k); other->isVisible() && other->getBounds().intersects (c->getBounds()))
                                wrong.add ("overlap" + where);
                    }
                }
            }
            check (wrong.isEmpty(), "nothing in the transport is cut off, squeezed or covered at any window width, and Play, Stop, Record and Loop never go ("
                                        + String (wrong.size()) + " wrong" + (wrong.isEmpty() ? String() : ", first: " + wrong[0]) + ")");

            bar.setSize (1700, theme::transportHeight);
            bar.resized();
            check (button ("Back to Arrangement") == toArrangement && button ("Automation") == toAutomation && button ("Comments")->isVisible() && button ("Follow")->isVisible(),
                   "a wide window shows everything again, in full");
        }
        eng.setEdit (nullptr);
    }

    std::cout << "Recording" << std::endl;
    {
        auto rec = edit.addTrack (TrackKind::audio, "Rec");
        rec->input = { 0, false };
        rec->arm = true;
        rec->monitor = (int) Monitor::off;
        engine.rebuild();

        // Input impulse at sample 5000 of the take.
        AudioBuffer<float> input (2, 256 * 60);
        input.clear();
        input.setSample (0, 5000, 0.7f);

        edit.insertMarker = 0.0;
        engine.toggleRecord();
        runCallbacks (engine, 60, &input);
        engine.stop();

        check (rec->clips.size() == 1, "a clip was created on the armed track");
        if (! rec->clips.empty())
        {
            const auto& c = rec->clips[0];
            const int expectedOffset = 100 + 200 + 300;   // in + out + graph latency
            check (c.sourceOffset == expectedOffset, "take skips the round-trip latency (" + String (c.sourceOffset) + ", want " + String (expectedOffset) + ")");
            auto src = pool.get (c.file);
            check (src != nullptr && src->lengthInSamples == 256 * 60, "take has every recorded sample");
            if (src != nullptr)
            {
                float buf[256 * 60] {};
                float* chans[1] = { buf };
                src->reader->read (chans, 1, 0, 256 * 60);
                int p = -1;
                for (int i = 0; i < 256 * 60; ++i)
                    if (std::abs (buf[i]) > 0.5f) p = i;
                check (p == 5000, "recorded impulse at sample 5000 of the file (got " + String (p) + ")");
            }
        }
        rec->arm = false;
        edit.removeTrack (rec->id);
        engine.rebuild();
    }

    std::cout << "Recording the notes a plug-in generates" << std::endl;
    {
        std::vector<std::pair<Track*, bool>> wasMuted;
        for (auto& t : edit.tracks)
        {
            wasMuted.push_back ({ t.get(), t->mute.load() });
            t->mute = true;
        }
        auto addPlugin = [&] (Track& t, std::unique_ptr<AudioPluginInstance> p, const String& name, bool instrument)
        {
            auto slot = std::make_shared<PluginSlot>();
            slot->instance = std::move (p);
            slot->description.name = name;
            slot->description.isInstrument = instrument;
            engine.prepareSlot (*slot);
            t.plugins.push_back (slot);
        };

        // Gen plays a note from sample 10000 to 20000; the synth after it swallows the notes.
        auto gen = edit.addTrack (TrackKind::midi, "Arp");
        addPlugin (*gen, std::make_unique<NoteGenerator> (10000, 20000), "Gen", false);
        addPlugin (*gen, std::make_unique<NoteEater>(), "Synth", true);
        gen->arm = true;
        engine.rebuild();

        edit.insertMarker = 0.0;
        engine.toggleRecord();
        runCallbacks (engine, 100);
        engine.stop();
        const double spb = edit.tempoMap (48000.0).startSamplesPerBeat();
        check (gen->clips.size() == 1 && gen->clips[0].notes.size() == 1, "armed on its own track: the generated note is recorded");
        if (! gen->clips.empty() && ! gen->clips[0].notes.empty())
        {
            const auto& n = gen->clips[0].notes[0];
            check (n.pitch == 64 && std::abs ((gen->clips[0].start + n.start) * spb - 10000.0) < 1.0
                       && std::abs (n.length * spb - 10000.0) < 1.0,
                   "exactly where it played, no latency taken off (start " + String ((gen->clips[0].start + n.start) * spb) + ")");
        }
        gen->arm = false;
        gen->clips.clear();

        // From a track: another MIDI track records (and plays) what Gen generates.
        auto rec = edit.addTrack (TrackKind::midi, "Synth track");
        rec->input.track = gen->id;
        rec->arm = true;
        engine.rebuild();
        engine.toggleRecord();
        runCallbacks (engine, 100);
        engine.stop();
        check (gen->clips.empty(), "the generator's own track records nothing when it isn't armed");
        check (rec->clips.size() == 1 && rec->clips[0].notes.size() == 1 && rec->clips[0].notes[0].pitch == 64,
               "a MIDI track taking its input from it records the note");
        if (! rec->clips.empty() && ! rec->clips[0].notes.empty())
            check (std::abs ((rec->clips[0].start + rec->clips[0].notes[0].start) * spb - 10000.0) < 1.0, "on time there too");

        // Hearing notes from the piano roll: straight to that track's instrument,
        // stopped or recording, and never into a clip.
        rec->arm = false;
        {
            auto keys = edit.addTrack (TrackKind::midi, "Keys");
            auto counter = std::make_unique<NoteCounter>();
            auto* counted = counter.get();
            addPlugin (*keys, std::move (counter), "Counter", true);
            auto other = edit.addTrack (TrackKind::midi, "Other");
            auto otherCounter = std::make_unique<NoteCounter>();
            auto* otherCounted = otherCounter.get();
            addPlugin (*other, std::move (otherCounter), "Counter", true);
            engine.rebuild();

            engine.previewNote (keys->id, 60, 0.8f);
            runCallbacks (engine, 2);
            check (counted->ons == 1 && counted->lastNote == 60 && counted->lastVelocity == 102,
                   "a heard note reaches the track's instrument while stopped (" + String (counted->ons.load()) + " on, velocity "
                       + String (counted->lastVelocity.load()) + ")");
            check (otherCounted->ons == 0, "and only that track's");
            engine.previewNote (keys->id, 60, 0.0f);
            runCallbacks (engine, 2);
            check (counted->offs >= 1, "and stops when let go");

            keys->arm = true;
            edit.insertMarker = 0.0;
            engine.toggleRecord();
            runCallbacks (engine, 10);
            engine.previewNote (keys->id, 64, 0.8f);
            runCallbacks (engine, 10);
            engine.previewNote (keys->id, 64, 0.0f);
            runCallbacks (engine, 10);
            engine.stop();
            check (counted->ons == 2 && counted->lastNote == 64, "it plays while recording too");
            check (keys->clips.empty() || keys->clips[0].notes.empty(), "but is never recorded");
            keys->arm = false;
            edit.removeTrack (other->id);
            edit.removeTrack (keys->id);
        }

        // Keyboard input still records as before on a track without a generator.
        edit.removeTrack (rec->id);
        edit.removeTrack (gen->id);
        for (auto& [t, m] : wasMuted)
            t->mute = m;
        engine.rebuild();
    }

    std::cout << "Recording a real generator plug-in (LATHE_TEST_GENERATOR=<a .vst3>)" << std::endl;
    if (auto genFile = File (SystemStats::getEnvironmentVariable ("LATHE_TEST_GENERATOR", {})); genFile.exists())
    {
        VST3PluginFormat vst3;
        OwnedArray<PluginDescription> found;
        vst3.findAllTypesForFile (found, genFile.getFullPathName());
        String error;
        auto instance = found.isEmpty() ? nullptr : vst3.createInstanceFromDescription (*found[0], 48000.0, 256, error);
        check (instance != nullptr, "loads " + genFile.getFileName() + " " + error);
        if (instance != nullptr)
        {
            std::cout << "    " << found[0]->name << ": producesMidi " << (int) instance->producesMidi()
                      << ", isInstrument " << (int) found[0]->isInstrument << std::endl;
            std::vector<std::pair<Track*, bool>> wasMuted;
            for (auto& t : edit.tracks)
            {
                wasMuted.push_back ({ t.get(), t->mute.load() });
                t->mute = true;
            }
            auto gen = edit.addTrack (TrackKind::midi, "Generator");
            instance.reset();
            String slotError;
            auto slot = engine.makeSlot (*found[0], {}, slotError);   // the way the app loads it
            check (slot->instance != nullptr, "loads it the way the app does " + slotError);
            gen->plugins.push_back (slot);
            gen->arm = true;
            engine.rebuild();

            const int bars4 = (int) (edit.tempoMap (48000.0).startSamplesPerBeat() * 16 / 256);
            auto attempt = [&] (const String& how, int countIn, bool playFirst, double from)
            {
                gen->clips.clear();
                engine.countInBars = countIn;
                edit.insertMarker = from;
                engine.seekTo (from);
                if (playFirst)
                {
                    engine.play();
                    runCallbacks (engine, 50);
                }
                engine.toggleRecord();
                runCallbacks (engine, bars4 + (countIn > 0 ? bars4 / 4 : 0));
                engine.stop();
                runCallbacks (engine, 4);
                const size_t notes = gen->clips.empty() ? 0 : gen->clips[0].notes.size();
                check (notes > 0, "records the notes it generates, " + how + " (" + String ((int) notes) + " in 4 bars)");
                engine.countInBars = 0;
            };
            attempt ("from a stop", 0, false, 0.0);
            attempt ("with a count-in", 1, false, 0.0);
            attempt ("while playing", 0, true, 0.0);
            attempt ("from bar 5", 0, false, 16.0);
            attempt ("from bar 5 with a count-in", 1, false, 16.0);
            gen->arm = false;
            edit.removeTrack (gen->id);
            for (auto& [t, m] : wasMuted)
                t->mute = m;
            engine.rebuild();
        }
    }
    else
    {
        std::cout << "  (skipped)" << std::endl;
    }

    std::cout << "Recording another track (an instrument into an audio track)" << std::endl;
    {
        std::vector<std::pair<Track*, bool>> wasMuted;
        for (auto& t : edit.tracks)
        {
            wasMuted.push_back ({ t.get(), t->mute.load() });
            t->mute = true;
        }

        // The "instrument": a track playing an impulse at sample 13000 of the song.
        auto synth = edit.addTrack (TrackKind::audio, "Synth");
        synth->input.channel = -1;
        Clip c;
        c.id = edit.newId();
        c.kind = ClipKind::audio;
        c.file = writeImpulseWav (dir.getChildFile ("synth.wav"), 48000, 1000);
        c.start = 0.5;
        c.length = 1.0;
        synth->clips.push_back (c);

        auto rec = edit.addTrack (TrackKind::audio, "Resample");
        rec->input.track = synth->id;
        rec->arm = true;
        rec->monitor = (int) Monitor::automatic;
        engine.rebuild();

        edit.insertMarker = 0.0;
        engine.toggleRecord();
        const auto out = runCallbacks (engine, 60);
        engine.stop();

        // Heard once (through the recording track), not twice.
        float peak = 0.0f;
        for (auto v : out) peak = jmax (peak, std::abs (v));
        check (std::abs (peak - 0.5f) < 0.01f, "the source is heard once while the recording track monitors it (peak " + String (peak) + ")");

        check (rec->clips.size() == 1, "the receiving track got a take");
        if (! rec->clips.empty())
        {
            const auto& take = rec->clips[0];
            const int want = 200 + engine.getGraphLatency();   // like a live MIDI performance: output + graph latency
            check (take.sourceOffset == want, "take from a track skips output + graph latency (" + String (take.sourceOffset) + ", want " + String (want) + ")");
            auto src = pool.get (take.file);
            check (src != nullptr && src->numChannels == 2, "take from a track is stereo");
            if (src != nullptr)
            {
                std::vector<float> buf ((size_t) src->lengthInSamples);
                float* chans[1] = { buf.data() };
                src->reader->read (chans, 1, 0, (int) buf.size());
                int p = -1;
                for (size_t k = 0; k < buf.size(); ++k)
                    if (std::abs (buf[k]) > 0.4f) p = (int) k;
                check (p == 13000, "the source's sound is in the take where it played (got " + String (p) + ", want 13000)");
            }
        }

        // Saved and loaded; deleting the source clears the input.
        Edit copy;
        copy.loadFrom (edit.toVar (false), dir, [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
        const auto loaded = copy.findTrack (rec->id);
        check (loaded != nullptr && loaded->input.track == synth->id, "the input track is saved with the project");
        rec->arm = false;
        edit.removeTrack (synth->id);
        check (rec->input.track == -1, "deleting the source track clears the input");
        edit.removeTrack (rec->id);
        for (auto& [t, m] : wasMuted)
            t->mute = m;
        engine.rebuild();
    }

    std::cout << "Count-in" << std::endl;
    {
        auto rec = edit.addTrack (TrackKind::audio, "Rec");
        rec->input = { 0, false };
        rec->arm = true;
        rec->monitor = (int) Monitor::off;
        engine.rebuild();
        engine.metronomeOn = false;   // the count-in clicks even with the metronome off

        const int barSamples = 96000;          // 4/4 at 120 BPM, 48 kHz
        const int blocksPerBar = barSamples / 256;
        AudioBuffer<float> input (2, 256 * (blocksPerBar + 60));
        input.clear();
        input.setSample (0, 1000, 0.9f);                // played during the count-in: not recorded
        input.setSample (0, barSamples + 5000, 0.7f);   // 5000 samples after the downbeat

        edit.insertMarker = 0.0;
        engine.countInBars = 1;
        engine.toggleRecord();
        check (engine.isCountingIn() && ! engine.isRecording() && ! engine.isPlaying(), "record starts a count-in, not a recording");
        check (engine.getCountInBeatsLeft() == 4, "four beats to go (" + String (engine.getCountInBeatsLeft()) + ")");

        const auto during = runCallbacks (engine, blocksPerBar - 1, &input);
        check (engine.isCountingIn() && ! engine.isRecording() && engine.getCountInBeatsLeft() == 1, "still counting in the last beat");
        int clicks = 0;
        for (int beat = 0; beat < 3; ++beat)
        {
            float peak = 0.0f;
            for (int i = beat * 24000; i < beat * 24000 + 1000; ++i)
                peak = jmax (peak, std::abs (during[(size_t) i]));
            clicks += peak > 0.1f ? 1 : 0;
        }
        check (clicks == 3, "a click on every beat of the count-in (" + String (clicks) + " of 3 heard)");
        check (std::abs (engine.getPlayheadBeats()) < 1.0e-9, "the playhead waits at the start marker");

        // The rest: the last count-in block, then recording.
        AudioBuffer<float> rest (2, 256 * 61);
        rest.copyFrom (0, 0, input, 0, 256 * (blocksPerBar - 1), 256 * 61);
        rest.copyFrom (1, 0, input, 1, 256 * (blocksPerBar - 1), 256 * 61);
        runCallbacks (engine, 1, &rest);
        check (engine.isRecording() && engine.isPlaying() && ! engine.isCountingIn(), "recording starts on the downbeat");
        AudioBuffer<float> after (2, 256 * 60);
        after.copyFrom (0, 0, rest, 0, 256, 256 * 60);
        after.copyFrom (1, 0, rest, 1, 256, 256 * 60);
        runCallbacks (engine, 60, &after);
        engine.stop();

        check (rec->clips.size() == 1 && rec->clips[0].start == 0.0, "one take, at the start marker");
        if (! rec->clips.empty())
        {
            auto src = pool.get (rec->clips[0].file);
            check (src != nullptr && src->lengthInSamples == 256 * 60, "the take holds only what came after the count-in ("
                       + String (src != nullptr ? src->lengthInSamples : -1) + " samples)");
            if (src != nullptr)
            {
                std::vector<float> buf ((size_t) src->lengthInSamples);
                float* chans[1] = { buf.data() };
                src->reader->read (chans, 1, 0, (int) src->lengthInSamples);
                int p = -1;
                for (int i = 0; i < (int) buf.size(); ++i)
                    if (std::abs (buf[(size_t) i]) > 0.5f) p = i;
                check (p == 5000, "the impulse 5000 samples after the downbeat is at 5000 in the take (got " + String (p) + ")");
            }
        }

        // Stop during the count-in: nothing recorded, nothing playing.
        rec->clips.clear();
        engine.toggleRecord();
        runCallbacks (engine, 50);
        engine.stop();
        runCallbacks (engine, 2);
        check (! engine.isCountingIn() && ! engine.isRecording() && ! engine.isPlaying() && rec->clips.empty(),
               "Stop during the count-in cancels it, with no take");

        // Off: record starts at once.
        engine.countInBars = 0;
        engine.toggleRecord();
        check (engine.isRecording() && ! engine.isCountingIn(), "with count-in off, recording starts straight away");
        engine.stop();
        rec->clips.clear();

        rec->arm = false;
        edit.removeTrack (rec->id);
        engine.rebuild();
    }

    std::cout << "Template -> new project -> record every armed track" << std::endl;
    {
        // A template like "Dev Jam Start": Kick on input 1, Snare on input 2, two returns.
        Edit source;
        auto kick = source.addTrack (TrackKind::audio, "Kick");
        kick->input = { 0, false };
        auto snare = source.addTrack (TrackKind::audio, "Snare");
        snare->input = { 1, false };
        snare->arm = true;
        source.addTrack (TrackKind::bus, "A Reverb");
        source.addTrack (TrackKind::bus, "B Delay");
        const auto templateJson = JSON::toString (source.toVar (true));

        // Load it the way File > New from Template does.
        Edit fresh;
        fresh.loadFrom (JSON::parse (templateJson), File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
        fresh.workDir = dir.getChildFile ("template-session");
        fresh.sampleRate = 48000.0;
        check (fresh.tracks.size() == 2 && fresh.tracks[0]->input.channel == 0 && fresh.tracks[1]->input.channel == 1,
               "template keeps both tracks and their inputs");

        Engine eng (host, pool, props);
        eng.setEdit (&fresh);
        FakeDevice dev (2, 2, 0, 0);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();

        for (auto& t : fresh.tracks)
            t->arm = true;

        // Different signal on each input: a 0.25 impulse on input 1, a 0.75 one on input 2.
        AudioBuffer<float> input (2, 256 * 40);
        input.clear();
        input.setSample (0, 3000, 0.25f);
        input.setSample (1, 3000, 0.75f);

        eng.toggleRecord();
        std::vector<float> meterPeaks;
        AudioBuffer<float> outs (2, 256), ins (2, 256);
        float kickMeter = 0.0f, snareMeter = 0.0f;
        for (int b = 0; b < 40; ++b)
        {
            for (int ch = 0; ch < 2; ++ch)
                ins.copyFrom (ch, 0, input, ch, b * 256, 256);
            eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {});
            kickMeter = jmax (kickMeter, fresh.tracks[0]->meterL.exchange (0.0f));
            snareMeter = jmax (snareMeter, fresh.tracks[1]->meterL.exchange (0.0f));
        }
        eng.stop();

        check (kickMeter > 0.1f && snareMeter > 0.1f, "both armed tracks show input on their meters while recording ("
                                                       + String (kickMeter, 2) + ", " + String (snareMeter, 2) + ")");

        auto peakOf = [&] (const Track& t)
        {
            if (t.clips.size() != 1) return -1.0f;
            auto src = pool.get (t.clips[0].file);
            if (src == nullptr) return -2.0f;
            AudioBuffer<float> b (1, (int) src->lengthInSamples);
            float* chans[1] = { b.getWritePointer (0) };
            src->reader->read (chans, 1, 0, (int) src->lengthInSamples);
            return b.getMagnitude (0, 0, b.getNumSamples());
        };
        const float kickPeak = peakOf (*fresh.tracks[0]);
        const float snarePeak = peakOf (*fresh.tracks[1]);
        check (std::abs (kickPeak - 0.25f) < 0.01f, "Kick got one clip with input 1's signal (peak " + String (kickPeak, 3) + ")");
        check (std::abs (snarePeak - 0.75f) < 0.01f, "Snare got one clip with input 2's signal (peak " + String (snarePeak, 3) + ")");
        eng.setEdit (nullptr);
    }

    std::cout << "Export" << std::endl;
    {
        Engine::ExportSettings s;
        s.mix = true;
        s.stems = true;
        s.startBeat = 0.0;
        s.endBeat = 2.0;
        s.tailSeconds = 0.5;
        s.bitDepth = 24;
        s.folder = dir.getChildFile ("Exports");
        s.baseName = "Song";
        StringArray files;
        auto result = engine.exportAudio (s, [] (double) { return true; }, files);
        check (result.wasOk(), "export succeeded " + result.getErrorMessage());
        check (files.size() == 3, "mix + 2 stems written (got " + String (files.size()) + ")");

        if (files.size() > 0)
        {
            AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> r (fm.createReaderFor (File (files[0])));
            check (r != nullptr && r->lengthInSamples == 48000 * 2 / 2 + 24000, "mix length = 2 beats + 0.5 s tail");
            if (r != nullptr)
            {
                AudioBuffer<float> b (2, (int) r->lengthInSamples);
                r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
                int p = -1;
                for (int i = 0; i < b.getNumSamples(); ++i)
                    if (std::abs (b.getSample (0, i)) > 0.9f) p = i;
                check (p == 13000, "exported mix is latency-compensated: impulse at 13000 (got " + String (p) + ")");
            }
        }
    }

    std::cout << "Milestones (anonymous, opt-in)" << std::endl;
    {
        PropertiesFile::Options po;
        po.applicationName = "milestones-test";
        po.filenameSuffix = ".settings";
        po.folderName = dir.getChildFile ("milestones").getFullPathName();
        dir.getChildFile ("milestones").createDirectory();
        PropertiesFile p (dir.getChildFile ("milestones/m.settings"), po);
        Array<var> sent;
        milestones::setSenderForTests ([&] (const var& v) { sent.add (v); });

        milestones::startup (p, true);
        milestones::reach (p, "recorded");
        check (milestones::choice (p) == milestones::Choice::notAsked && sent.isEmpty(), "nothing is sent before they're asked");

        milestones::setChoice (p, true, true);
        check (sent.size() == 1 && sent[0]["milestone"] == "launched" && sent[0]["cohort"] == "new", "yes in the welcome window sends launched, as a new install");
        auto* o = sent[0].getDynamicObject();
        check (o != nullptr && o->getProperties().size() == 5 && sent[0]["kind"] == "app" && sent[0]["version"].toString().isNotEmpty()
               && StringArray { "macos", "windows", "linux" }.contains (sent[0]["system"].toString()),
               "the message is kind, milestone, cohort, system and version: nothing else");
        milestones::reach (p, "recorded");
        milestones::reach (p, "recorded");
        milestones::reach (p, "not_a_milestone");
        check (sent.size() == 2 && sent[1]["milestone"] == "recorded", "each milestone is sent once, and only the listed ones");
        milestones::reach (p, "came_back");
        check (sent.size() == 2, "came_back isn't sent by asking; startup decides");
        milestones::startup (p, false);
        check (sent.size() == 2, "not on the first day");
        p.setValue ("firstLaunchDay", (Time::getCurrentTime() - RelativeTime::days (8)).formatted ("%Y-%m-%d"));
        milestones::startup (p, false);
        check (sent.size() == 3 && sent[2]["milestone"] == "came_back", "came_back a week or more later");

        milestones::setChoice (p, false, false);
        milestones::reach (p, "exported");
        check (sent.size() == 3, "turned off: nothing more is sent");

        PropertiesFile q (dir.getChildFile ("milestones/q.settings"), po);
        sent.clear();
        milestones::startup (q, false);
        milestones::setChoice (q, true, true);
        check (sent.size() == 1 && sent[0]["cohort"] == "existing", "an install from before milestones counts as existing");
        PropertiesFile r (dir.getChildFile ("milestones/r.settings"), po);
        sent.clear();
        milestones::startup (r, true);
        milestones::setChoice (r, false, true);
        milestones::reach (r, "launched");
        check (sent.isEmpty() && milestones::choice (r) == milestones::Choice::no, "no means nothing at all");
        milestones::setChoice (r, true, false);
        check (sent.size() == 1 && sent[0]["cohort"] == "existing", "turned on later in Settings: existing, since its early steps went unseen");
        // Only a Lathe that has never run here asks. An updated one (settings from before) never does.
        PropertiesFile upd (dir.getChildFile ("milestones/updated.settings"), po);
        upd.setValue ("lastProject", "/somewhere/song.lathe");
        upd.setValue ("welcomeSongShown", true);
        milestones::startup (upd, false);
        check (! milestones::shouldAsk (upd), "after an update, the question never shows");
        PropertiesFile fresh (dir.getChildFile ("milestones/fresh.settings"), po);
        milestones::markNeverRunBefore (fresh);
        milestones::startup (fresh, true);
        check (milestones::shouldAsk (fresh), "a brand-new install is asked");
        milestones::setChoice (fresh, false, true);
        check (! milestones::shouldAsk (fresh), "and only until it answers");

        check (milestones::names().size() == 8, "eight milestones (the privacy page lists the same eight)");
        for (auto& n : milestones::names())
            check (milestones::describe (n).isNotEmpty(), "described: " + n);
        milestones::setSenderForTests ({});
    }

    std::cout << "Missing plug-ins everywhere (a collaborator doesn't have them)" << std::endl;
    {
        auto missing = [] (const String& name, bool instrument)
        {
            auto slot = std::make_shared<PluginSlot>();
            slot->description.name = name;
            slot->description.manufacturerName = "Someone Else";
            slot->description.pluginFormatName = "VST3";
            slot->description.fileOrIdentifier = "/Library/Audio/Plug-Ins/VST3/" + name + ".vst3";
            slot->description.isInstrument = instrument;
            const char bytes[] = "their settings, from their computer";
            slot->savedState.append (bytes, sizeof (bytes));
            return slot;
        };
        Edit m;
        m.tempo = 120.0;
        m.sampleRate = 48000.0;
        engine.setEdit (&m);
        auto keys = m.addTrack (TrackKind::midi, "Keys");
        keys->plugins.push_back (missing ("Serum 2", true));
        {
            Clip c;
            c.id = m.newId();
            c.kind = ClipKind::midi;
            c.start = 0.0;
            c.length = 8.0;
            c.notes = { { 60, 0.0, 2.0, 0.9f }, { 64, 2.0, 2.0, 0.9f } };
            keys->clips.push_back (c);
        }
        auto gtr = m.addTrack (TrackKind::audio, "Guitar");
        gtr->plugins.push_back (missing ("Amp Room", false));
        gtr->plugins.push_back (missing ("Tape Thing", false));
        auto ret = m.addTrack (TrackKind::bus, "Verb");
        ret->plugins.push_back (missing ("Valhalla Room", false));
        m.master->plugins.push_back (missing ("Mastering Chain", false));
        engine.rebuild();

        // Play: run the audio callback for a while.
        {
            AudioBuffer<float> out (2, 512);
            engine.play();
            for (int i = 0; i < 40; ++i)
            {
                out.clear();
                float* chans[] = { out.getWritePointer (0), out.getWritePointer (1) };
                engine.audioDeviceIOCallbackWithContext (nullptr, 0, chans, 2, 512, {});
            }
            engine.stop();
            check (true, "plays with a missing instrument, effects, return and master plug-in");
        }

        // Export mix and stems.
        {
            Engine::ExportSettings s;
            s.mix = true; s.stems = true; s.startBeat = 0.0; s.endBeat = 8.0; s.tailSeconds = 0.5;
            s.folder = dir.getChildFile ("Missing export");
            s.baseName = "Song";
            StringArray files;
            const auto r = engine.exportAudio (s, [] (double) { return true; }, files);
            check (r.wasOk() && ! files.isEmpty(), "exports the mix and stems with missing plug-ins (" + r.getErrorMessage() + ")");
        }

        // Save and open again: every missing plug-in keeps its settings, byte for byte.
        {
            const auto saved = m.toVar (false);
            Edit again;
            again.loadFrom (saved, dir, [] (const PluginDescription& d, const MemoryBlock& state, bool separate)
            {
                auto slot = std::make_shared<PluginSlot>();
                slot->description = d;
                slot->savedState = state;
                slot->separate = separate;
                return slot;
            });
            check (JSON::toString (again.toVar (false)) == JSON::toString (saved), "a song with missing plug-ins saves back exactly as it came");
        }

        // The engine's own loading: not installed is a placeholder with the settings, never a crash.
        {
            String error;
            auto slot = engine.makeSlot (keys->plugins[0]->description, keys->plugins[0]->savedState, error, false);
            check (slot != nullptr && slot->isMissing() && slot->savedState == keys->plugins[0]->savedState && error.contains ("isn't installed"),
                   "loading a plug-in that isn't installed gives a placeholder that keeps its settings");
            auto again = engine.makeSlot (keys->plugins[0]->description, keys->plugins[0]->savedState, error, true);
            check (again != nullptr && again->isMissing() && again->savedState == keys->plugins[0]->savedState, "...also when it was set to run separately");
            auto remade = engine.remakeSlot (*slot, true, error);
            check (remade->isMissing() && remade->savedState == slot->savedState, "switching Run Separately on a missing plug-in keeps its settings");
        }

        // The AI assistant, on every missing plug-in.
        {
            assistant::Tools tools (m, engine);
            String status;
            auto args = [] (std::initializer_list<std::pair<const char*, var>> kv)
            {
                auto* o = new DynamicObject();
                for (auto& p : kv) o->setProperty (p.first, p.second);
                return var (o);
            };
            auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
            const auto session = JSON::parse (text (tools.call ("describe_session", args ({}), status)));
            check (session["tracks"][0]["plugins"][0]["role"].toString().startsWith ("missing"), "describe_session says it's missing");
            for (auto* t : { "Keys", "Guitar", "Verb", "Master" })
                tools.call ("describe_track", args ({ { "track", t } }), status);
            auto r = tools.call ("get_plugin_params", args ({ { "track", "Keys" }, { "plugin", "Serum 2" } }), status);
            check ((bool) r["isError"] && text (r).contains ("isn't installed"), "get_plugin_params says it can't read a missing plug-in");
            r = tools.call ("set_plugin_params", args ({ { "track", "Guitar" }, { "plugin", "Amp Room" },
                                                         { "changes", JSON::parse (R"([{"param":"Gain","value":0.5}])") } }), status);
            check ((bool) r["isError"] && text (r).contains ("isn't installed"), "set_plugin_params refuses a missing plug-in");
            auto change = [&] (const String& json) { return tools.call ("edit_session", JSON::parse (R"({"changes":)" + json + "}"), status); };
            change (R"([{"action":"set_plugin_on","track":"Guitar","plugin":"Amp Room","on":false}])");
            change (R"([{"action":"move_plugin","track":"Guitar","plugin":"Tape Thing","position":1}])");
            change (R"([{"action":"set_plugin_on","track":"Master","plugin":"Mastering Chain","on":false}])");
            r = change (R"([{"action":"remove_plugin","track":"Verb","plugin":"Valhalla Room"}])");
            check (! (bool) r["isError"] && ret->plugins.empty(), "bypassing, moving and removing missing plug-ins work");
            tools.findProblems();
        }

        // What changed, for a push: comparing versions with missing plug-ins in both.
        {
            Edit before;
            before.loadFrom (m.toVar (false), dir, [] (const PluginDescription& d, const MemoryBlock& st, bool)
            { auto slot = std::make_shared<PluginSlot>(); slot->description = d; slot->savedState = st; return slot; });
            keys->plugins[0]->bypassed = true;
            const auto summary = cloud::summariseChanges (before.toVar (false), m.toVar (false));
            check (summary.isNotEmpty(), "summarising changes with missing plug-ins works: " + summary.replace ("\n", " | "));
        }

        // Crash-loop guard: a plug-in that crashed Lathe while loading is named next time, once.
        {
            const auto guard = dir.getChildFile ("Loading plug-in.txt");
            engine.loadGuardFile = guard;
            String error;
            engine.makeSlot (keys->plugins[0]->description, {}, error, false);
            check (! guard.exists(), "loading a missing plug-in leaves no guard behind");
            guard.replaceWithText ("VST3-Serum 2-abc\nSerum 2");      // as if Lathe crashed mid-load
            check (engine.takeCrashedLoad() == "VST3-Serum 2-abc\nSerum 2" && ! guard.exists() && engine.takeCrashedLoad().isEmpty(),
                   "the plug-in that was loading when Lathe crashed is reported once");
            engine.loadGuardFile = File();

            // The real thing: a plug-in that crashes as Lathe loads a collaborator's settings into it
            // (in a child process, standing in for Lathe).
            const auto fixtures = File (SystemStats::getEnvironmentVariable ("LATHE_TEST_VST3_DIR", {}));
            const auto crasher = fixtures.getChildFile ("FlakyFixture.vst3");
            if (crasher.exists())
            {
                const auto childGuard = dir.getChildFile ("child guard.txt");
                ChildProcess child;
                child.start (StringArray { File::getSpecialLocation (File::currentExecutableFile).getFullPathName(),
                                           "--crash-on-load", crasher.getFullPathName(), childGuard.getFullPathName() });
                child.waitForProcessToFinish (60000);
                const auto crashed = childGuard.loadFileAsString();
                check (crashed.contains ("FlakyFixture"),
                       "a plug-in that crashes while loading leaves the guard behind, naming it");

                // Next start: it's moved out of Lathe's process, so the song opens instead of crashing again.
                engine.loadGuardFile = childGuard;
                const auto id = engine.takeCrashedLoad().upToFirstOccurrenceOf ("\n", false, false);
                engine.runSeparately.insert (id);
                PluginDescription d;
                if (auto xml = parseXML (childGuard.getSiblingFile ("crasher.xml")))
                    d.loadFromXml (*xml);
                String error;
                MemoryBlock theirs;
                childGuard.getSiblingFile ("theirs.bin").loadFileAsData (theirs);
                auto slot = engine.makeSlot (d, theirs, error, false);
                check (slot != nullptr && slot->isMissing() && slot->separate && slot->savedState == theirs,
                       "next time it loads separately: it crashes there, Lathe carries on, and the settings are kept (" + error.substring (0, 100) + ")");
                auto ok = engine.makeSlot (d, {}, error, false);
                check (ok != nullptr && ! ok->isMissing() && ok->separate, "...and with settings it can take, it runs (separately)");
                engine.runSeparately.clear();
                engine.loadGuardFile = File();
            }
        }
        engine.setEdit (&edit);
        engine.rebuild();
    }

    std::cout << "Contact Lathe and Report a Problem (Help menu)" << std::endl;
    {
        const auto mail = contact::mailtoUrl ("0.18.0", "Mac OSX 14.6, Apple M2");
        check (mail.startsWith ("mailto:hello@getlathe.app?subject=Lathe%200.18.0%20feedback&body="),
               "the email goes to hello@getlathe.app, with the version in the subject: " + mail);
        const auto body = URL::removeEscapeChars (mail.fromFirstOccurrenceOf ("&body=", false, false));
        check (body.startsWith ("\r\n\r\n") && body.contains ("Lathe 0.18.0\r\nMac OSX 14.6, Apple M2"),
               "the body leaves room to write, then gives the version and system");
        check (! mail.fromFirstOccurrenceOf ("&body=", false, false).containsAnyOf (" +\r\n&?=#") && ! mail.contains (" "),
               "the body is fully encoded (spaces as %20, never +)");
        check (contact::mailtoUrl ("0.18.0", "x", "Lathe Cloud question").contains ("subject=Lathe%20Cloud%20question&"),
               "the Cloud window's email has its own subject");

        const auto issue = contact::issueUrl ("0.18.0", "Windows 11, AMD Ryzen 7");
        check (issue.startsWith ("https://github.com/taddeimania/lathe/issues/new?body="), "a problem opens a new issue on taddeimania/lathe: " + issue);
        const auto filed = URL::removeEscapeChars (issue.fromFirstOccurrenceOf ("?body=", false, false));
        check (filed.contains ("Lathe 0.18.0\nWindows 11, AMD Ryzen 7") && filed.contains ("**What happened**"),
               "the issue has the version and system filled in");

        const auto home = File::getSpecialLocation (File::userHomeDirectory).getFullPathName();
        const auto me = SystemStats::getLogonName();
        // Only what comes from this computer: the mail's subject and body, and the issue's body (the
        // address and the repository's name are fixed, and taddeimania could contain a user name).
        const auto real = contact::mailtoUrl (contact::appVersion(), contact::systemLine()).fromFirstOccurrenceOf ("?", false, false)
                        + contact::issueUrl (contact::appVersion(), contact::systemLine()).fromFirstOccurrenceOf ("?", false, false);
        check (! URL::removeEscapeChars (real).contains (home) && (me.length() < 3 || ! URL::removeEscapeChars (real).containsIgnoreCase (me)),
               "neither says who you are: no home folder or user name");
    }

    std::cout << "Crash reports (asked before sending)" << std::endl;
    {
        const auto here = crashes::captureForTests();
        // The module's file name: LatheTests on macOS and Linux, LatheTests.exe on Windows.
        check (here.startsWith ("Lathe ") && (here.contains ("LatheTests + 0x") || here.contains ("LatheTests.exe + 0x")),
               "a report names each step as <file> + <offset>");
        const auto home = File::getSpecialLocation (File::userHomeDirectory).getFullPathName();
        const auto cleaned = crashes::scrub ("loaded " + home + "/Music/My Band/song.lathe\nfrom /Users/mara/Desktop/x\nC:\\Users\\dev\\AppData\\y");
        check (! cleaned.contains (home) && ! cleaned.contains ("mara") && ! cleaned.contains ("dev\\AppData") && ! cleaned.contains ("My Band"),
               "home folders and other people's paths are taken out: " + cleaned.replace ("\n", " | "));
        check (crashes::compose ("x", StringArray::fromTokens (String::repeatedString ("a", 300), "", ""), 1.0).length() < 17 * 1024
                   && crashes::compose ("x", [] { StringArray a; for (int i = 0; i < 2000; ++i) a.add (String::repeatedString ("f", 40)); return a; }(), 1).length() <= 16 * 1024,
               "a report is at most 16 KB");

        // Windows reads the stack from inside its own crash handling: a report starts at the crash.
        int code[4] = {};
        void* const handling = code; void* const fault = code + 1; void* const caller = code + 2; void* const elsewhere = code + 3;
        using Steps = std::vector<void*>;
        check (crashes::fromFault ({ handling, fault, caller }, fault) == Steps { fault, caller }, "a report starts where it crashed, not in the crash handling");
        check (crashes::fromFault ({ handling, caller }, elsewhere) == Steps { elsewhere, handling, caller }, "a crash the stack doesn't show still comes first");
        check (crashes::fromFault ({}, fault) == Steps { fault }, "a stack that can't be read still says where it crashed");
        check (crashes::fromFault ({ handling, caller }, nullptr) == Steps { handling, caller }, "nothing is dropped when the system doesn't say where");
        check (crashes::describeAccess (0, 0x24) == "reading near address 0" && crashes::describeAccess (1, 0x7ff612345678) == "writing memory it can't",
               "a bad access is put in words, without the address");
        check (! crashes::compose ("x", {}, 5).contains ("closing"), "a report doesn't say closing while Lathe is open");
        crashes::setClosing();
        check (crashes::compose ("x", {}, 5).contains ("Open for 5 s, closing\n"), "a crash while quitting says so");
        crashes::setClosing (false);

        const auto folder = dir.getChildFile ("Crashes");
        folder.createDirectory();
        folder.getChildFile ("crash-200.txt").replaceWithText ("Lathe 0.12.9 crashed: SIGSEGV\nfrom " + home + "/x");
        folder.getChildFile ("crash-100.txt").replaceWithText ("Lathe 0.12.9 crashed: SIGABRT");
        folder.getChildFile ("notes.txt").replaceWithText ("not a report");
        auto waiting = crashes::pending (folder);
        check (waiting.size() == 2 && waiting[0].getFileName() == "crash-100.txt", "pending reports, oldest first, nothing else");

        Array<var> sent;
        crashes::setSenderForTests ([&] (const var& v) { sent.add (v); });
        crashes::send (waiting[1]);
        check (sent.size() == 1 && sent[0]["report"].toString().contains ("SIGSEGV") && ! sent[0]["report"].toString().contains (home)
                   && sent[0].getDynamicObject()->getProperties().size() == 3 && sent[0]["version"].toString().isNotEmpty(),
               "sending sends version, system and the cleaned report: nothing else");
        crashes::dismiss (waiting[0]);
        check (crashes::pending (folder).isEmpty() && sent.size() == 1, "sent and dismissed reports are deleted; dismissed ones aren't sent");
        crashes::setSenderForTests ({});

        PropertiesFile::Options po;
        PropertiesFile p (dir.getChildFile ("crash.settings"), po);
        check (crashes::choice (p) == crashes::Choice::ask, "asks by default");
        crashes::setChoice (p, crashes::Choice::never);
        check (crashes::choice (p) == crashes::Choice::never, "remembers never");
    }

    std::cout << "Export formats" << std::endl;
    {
        using F = Engine::ExportSettings::Format;
        struct Case { F format; int bits, kbps; const char* ext; bool lossy; };
        for (auto c : { Case { F::wav, 32, 0, ".wav", false }, Case { F::aiff, 24, 0, ".aiff", false },
                        Case { F::flac, 24, 0, ".flac", false }, Case { F::flac, 32, 0, ".flac", false },
                        Case { F::mp3, 24, 320, ".mp3", true }, Case { F::mp3, 24, 128, ".mp3", true },
                        Case { F::ogg, 24, 192, ".ogg", true } })
        {
            const auto what = Engine::formatName (c.format) + " " + String (c.lossy ? c.kbps : c.bits);
            Engine::ExportSettings s;
            s.mix = true;
            s.stems = false;
            s.startBeat = 0.0;
            s.endBeat = 2.0;
            s.tailSeconds = 0.5;
            s.format = c.format;
            s.bitDepth = c.bits;
            s.kbps = c.kbps;
            s.folder = dir.getChildFile ("Exports " + what);
            s.baseName = "Song";
            StringArray files;
            auto result = engine.exportAudio (s, [] (double) { return true; }, files);
            check (result.wasOk() && files.size() == 1, what + ": export succeeded " + result.getErrorMessage());
            if (files.size() != 1)
                continue;
            const File f (files[0]);
            check (f.getFileName() == String ("Song") + c.ext, what + ": named " + f.getFileName());

            AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> r (fm.createReaderFor (f));
            check (r != nullptr && r->sampleRate == 48000.0 && r->numChannels == 2, what + ": reads back as 48 kHz stereo");
            if (r == nullptr)
                continue;
            if (! c.lossy)
                check ((int) r->bitsPerSample == (c.format == F::wav ? c.bits : jmin (24, c.bits)), what + ": bit depth "
                       + String (r->bitsPerSample) + (c.format == F::flac && c.bits == 32 ? " (FLAC tops out at 24)" : ""));

            AudioBuffer<float> b (2, (int) r->lengthInSamples);
            r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
            int p = -1;
            float loudest = 0.0f;
            for (int i = 0; i < b.getNumSamples(); ++i)
                if (std::abs (b.getSample (0, i)) > loudest) { loudest = std::abs (b.getSample (0, i)); p = i; }
            if (c.lossy)
            {
                // Lossy codecs smear an impulse and MP3 decoders add a short delay, so: near, and about as loud.
                check (r->lengthInSamples >= 72000, what + ": at least as long as the render (" + String (r->lengthInSamples) + ")");
                check (p >= 12900 && p <= 13000 + 2400 && loudest > 0.5f, what + ": the impulse is there (at " + String (p) + ", " + String (loudest, 2) + ")");
            }
            else
            {
                check (r->lengthInSamples == 72000, what + ": exact length");
                check (p == 13000, what + ": impulse at 13000, sample for sample (got " + String (p) + ")");
            }

            if (c.format == F::mp3)
            {
                MemoryBlock data;
                f.loadFileAsData (data);
                const auto* bytes = static_cast<const char*> (data.getData());
                check (data.getSize() > 10 && String (bytes, 3) == "ID3", what + ": starts with an ID3 tag");
                // The Info frame (LAME's header for CBR) is filled in at the end with the number of frames.
                int at = -1;
                for (size_t i = 0; i + 16 < jmin ((size_t) 4096, data.getSize()); ++i)
                    if (std::memcmp (bytes + i, "Info", 4) == 0) { at = (int) i; break; }
                const auto frames = at < 0 ? 0 : ((uint8) bytes[at + 8] << 24 | (uint8) bytes[at + 9] << 16 | (uint8) bytes[at + 10] << 8 | (uint8) bytes[at + 11]);
                check (at > 0 && frames > 50, what + ": its Info frame counts the frames (" + String ((int) frames) + ")");
                auto has = [&] (const char* needle, size_t n)
                {
                    const auto* end = bytes + jmin ((size_t) 4096, data.getSize());
                    return std::search (bytes, end, needle, needle + n) != end;
                };
                check (has ("TIT2", 4) && (has ("S\0o\0n\0g", 7) || has ("\0S\0o\0n\0g", 8)), what + ": the title is tagged (UTF-16)");
                if (c.kbps == 128)
                    check (data.getSize() < 30000, what + ": 1.5 s at 128 kbps is about 24 kB (" + String ((int) data.getSize()) + " bytes)");
            }
        }

        // A folder you chose and export to again: the earlier files are kept.
        {
            Engine::ExportSettings s;
            s.mix = true; s.stems = false; s.startBeat = 0.0; s.endBeat = 2.0; s.tailSeconds = 0.0;
            s.folder = dir.getChildFile ("Chosen folder");
            s.folder.createDirectory();
            s.baseName = "Song";
            StringArray first, second;
            engine.exportAudio (s, [] (double) { return true; }, first);
            engine.exportAudio (s, [] (double) { return true; }, second);
            check (first.size() == 1 && second.size() == 1 && File (first[0]).existsAsFile() && File (second[0]).existsAsFile()
                       && File (second[0]).getFileName() == "Song (2).wav",
                   "exporting into the same folder again doesn't replace the earlier file (" + (second.isEmpty() ? String() : File (second[0]).getFileName()) + ")");
        }

        check (Engine::formatName (F::flac) == "flac", "formatName");
        auto parsed = F::wav;
        check (Engine::parseFormat ("AIF", parsed) && parsed == F::aiff, "parseFormat takes aif");
        check (! Engine::parseFormat ("aac", parsed), "parseFormat refuses aac");
    }

    std::cout << "Export some tracks" << std::endl;
    {
        // Mute the first track and solo the second: an export of just the first still plays it.
        auto first = edit.tracks[0], second = edit.tracks[1];
        first->mute = true;
        second->solo = true;

        Engine::ExportSettings s;
        s.mix = true;
        s.stems = true;
        s.startBeat = 0.0;
        s.endBeat = 2.0;
        s.tailSeconds = 0.5;
        s.folder = dir.getChildFile ("Exports one");
        s.baseName = "Song";
        s.trackIds = { first->id };
        StringArray files;
        auto result = engine.exportAudio (s, [] (double) { return true; }, files);
        check (result.wasOk() && files.size() == 2, "mix + the one stem (got " + files.joinIntoString (", ") + ")");
        check (files.size() == 2 && File (files[0]).getFileName() == "Song - " + first->name + ".wav", "mix is named after the track (" + (files.isEmpty() ? String() : File (files[0]).getFileName()) + ")");
        check (files.size() == 2 && File (files[1]).getFileName().startsWith ("Song - 01 "), "the stem keeps its song number");

        if (files.size() > 0)
        {
            AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> r (fm.createReaderFor (File (files[0])));
            AudioBuffer<float> b (2, (int) r->lengthInSamples);
            r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
            const float peak = b.getMagnitude (0, 0, b.getNumSamples());
            check (std::abs (peak - 0.5f) < 0.01f, "only that track is in the mix, though it's muted and another is soloed (peak " + String (peak) + ")");
        }

        // Live playback is untouched afterwards.
        check (first->mute.load() && second->solo.load(), "mute and solo are left as they were");
        first->mute = false;
        second->solo = false;

        s.folder = dir.getChildFile ("Exports both");
        s.trackIds = { first->id, second->id };
        files.clear();
        engine.exportAudio (s, [] (double) { return true; }, files);
        check (files.size() == 3 && File (files[0]).getFileName() == "Song - " + first->name + " + " + second->name + ".wav", "two tracks: both names in the mix's file name");
    }

    std::cout << "The EQ's place in the chain" << std::endl;
    {
        // A clipper and a big EQ boost on the first track (its clip is one 0.5 impulse): boosting
        // before the clipper is clipped away, boosting after it isn't, so where the EQ sits shows.
        auto first = edit.tracks[0];
        auto sat = std::make_shared<PluginSlot>();
        sat->instance = std::make_unique<ClipPlugin>();
        sat->description.name = "Clip";
        engine.prepareSlot (*sat);
        {
            first->plugins.push_back (sat);
            first->eq.bands[2].gainDb = 18.0f;
            first->eq.bands[2].freq = 2000.0f;
            first->eq.bands[2].q = 0.3f;
            auto renderWith = [&] (int eqPosition, const String& folder)
            {
                first->eqPosition = eqPosition;
                engine.rebuild();   // as the app does after every change
                Engine::ExportSettings s;
                s.mix = true;
                s.startBeat = 0.0;
                s.endBeat = 2.0;
                s.tailSeconds = 0.5;
                s.folder = dir.getChildFile (folder);
                s.baseName = "Song";
                s.trackIds = { first->id };
                StringArray files;
                engine.exportAudio (s, [] (double) { return true; }, files);
                AudioFormatManager fm;
                fm.registerBasicFormats();
                std::unique_ptr<AudioFormatReader> r (files.isEmpty() ? nullptr : fm.createReaderFor (File (files[0])));
                AudioBuffer<float> b (2, r == nullptr ? 0 : (int) r->lengthInSamples);
                if (r != nullptr)
                    r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
                return b;
            };
            const auto after = renderWith (-1, "EQ after"), before = renderWith (0, "EQ before"), again = renderWith (-1, "EQ after again");
            auto biggestDifference = [] (const AudioBuffer<float>& x, const AudioBuffer<float>& y)
            {
                float most = x.getNumSamples() == y.getNumSamples() && x.getNumSamples() > 0 ? 0.0f : 99.0f;
                for (int i = 0; i < jmin (x.getNumSamples(), y.getNumSamples()); ++i)
                    most = jmax (most, std::abs (x.getSample (0, i) - y.getSample (0, i)));
                return most;
            };
            const float differs = biggestDifference (after, before), same = biggestDifference (after, again);
            const float peakBefore = before.getMagnitude (0, 0, before.getNumSamples()), peakAfter = after.getMagnitude (0, 0, after.getNumSamples());
            check (peakBefore <= 0.301f && peakAfter > 0.4f && differs > 0.05f && same < 1.0e-4f,
                   "the EQ before the clipper sounds different from after it (largest difference " + String (differs, 3)
                   + ", the same order twice " + String (same, 6) + ", peaks " + String (peakBefore, 3) + " and " + String (peakAfter, 3) + ")");
            removePluginSlot (*first, sat);
            first->eqPosition = -1;
            first->eq.reset();
            engine.rebuild();
        }
    }

    std::cout << "Project file round trip" << std::endl;
    {
        auto text = JSON::toString (edit.toVar (false));
        Edit loaded;
        loaded.workDir = dir;
        auto result = loaded.loadFrom (JSON::parse (text), dir, [] (const PluginDescription& d, const MemoryBlock& state, bool)
        {
            auto slot = std::make_shared<PluginSlot>();
            slot->description = d;
            slot->savedState = state;
            return slot;
        });
        check (result.wasOk(), "project parses");
        check (loaded.tracks.size() == edit.tracks.size(), "same number of tracks");
        check (! loaded.tracks.empty() && loaded.tracks[0]->clips.size() == 1
               && loaded.tracks[0]->clips[0].file == edit.tracks[0]->clips[0].file, "clip file path survives (relative to project)");
        check (! loaded.tracks.empty() && loaded.tracks[0]->plugins.size() == 1, "plug-in slot kept (as missing) when not installed");
        check (JSON::toString (loaded.toVar (false)) == text, "saving the loaded project gives identical JSON");
    }

    std::cout << "Song notes (not in the cloud)" << std::endl;
    {
        Edit e;
        e.sampleRate = 48000.0;
        auto bass = e.addTrack (TrackKind::audio, "Bass");
        SongNote n;
        n.id = "1-a";
        n.track = bass->id;
        n.trackName = "Bass";
        n.beat = 240.0;
        n.text = "The bass part doesn't go well here";
        n.replies.push_back ({ "r1", "dev@example.com", {}, "On it", 5 });
        e.localNotes.push_back (n);
        SongNote song;
        song.id = "2-b";
        song.text = "Where we are";
        e.localNotes.push_back (song);

        const auto saved = e.toVar (false);
        Edit back;
        back.loadFrom (saved, File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
        check (back.localNotes.size() == 2 && back.localNotes[0].track == bass->id && back.localNotes[0].beat == 240.0
                   && back.localNotes[0].replies.size() == 1 && back.localNotes[1].isSongNote(),
               "notes and their replies survive save and load");
        check (! e.toVar (true).hasProperty ("notes"), "templates don't carry notes");

        // Notes stay on the right track: by the track's permanent tag, not its number.
        auto noPlugins = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };
        auto keys = e.addTrack (TrackKind::midi, "Keys");
        check (bass->uid.startsWith ("t-") && bass->uid.length() == 18 && bass->uid != keys->uid, "every new track gets its own tag");
        Edit again;
        again.loadFrom (e.toVar (false), File(), noPlugins);
        check (again.findTrack (bass->id)->uid == bass->uid, "the tag is saved with the song");

        auto legacy = e.toVar (false);
        for (auto& t : *legacy["tracks"].getArray())
            t.getDynamicObject()->removeProperty ("uid");
        Edit old;
        old.loadFrom (legacy, File(), noPlugins);
        check (old.findTrack (bass->id)->uid == "id-" + String (bass->id), "a track from before tags reads as id-<number>, the same everywhere");
        SongNote olderNote;
        olderNote.track = bass->id;
        check (old.trackForNote (olderNote) == old.findTrack (bass->id), "an older note (no tag) still finds its older track");
        SongNote taggedNote;
        taggedNote.track = bass->id;
        taggedNote.trackUid = bass->uid;
        check (old.trackForNote (taggedNote) == old.findTrack (bass->id),
               "a tagged note still finds its track after an older Lathe saved the song without tags");

        // A deleted track's number used again: the old note must not land on the new track.
        auto dup = e.toVar (false);
        dup["tracks"].getArray()->getReference (1).getDynamicObject()->setProperty ("uid", bass->uid);
        Edit twice;
        twice.loadFrom (dup, File(), noPlugins);
        check (twice.tracks[0]->uid != twice.tracks[1]->uid, "a repeated tag is replaced when the song loads");
        Edit reuse;
        reuse.loadFrom (legacy, File(), noPlugins);
        const int oldKeysId = keys->id;
        reuse.tracks.erase (reuse.tracks.begin() + 1);              // Keys deleted
        Edit reopened;
        reopened.loadFrom (reuse.toVar (false), File(), noPlugins);
        auto newer = reopened.addTrack (TrackKind::audio, "Synth");  // takes the freed number
        SongNote onOldKeys;
        onOldKeys.track = oldKeysId;
        check (newer->id == oldKeysId && reopened.trackForNote (onOldKeys) == nullptr,
               "a note on a deleted track doesn't move onto a new track that reuses its number");

        // Two people add a track at once: both get the same number, and merging renumbers yours.
        Edit start;
        start.addTrack (TrackKind::audio, "Drums");
        const auto base = start.toVar (false);
        Edit mine, theirsEdit;
        mine.loadFrom (base, File(), noPlugins);
        theirsEdit.loadFrom (base, File(), noPlugins);
        auto myVocal = mine.addTrack (TrackKind::audio, "Vocal");
        auto theirGuitar = theirsEdit.addTrack (TrackKind::audio, "Guitar");
        check (myVocal->id == theirGuitar->id && myVocal->uid != theirGuitar->uid, "same number, different tags");
        SongNote mineNote, theirNote;
        mineNote.track = myVocal->id;     mineNote.trackUid = myVocal->uid;
        theirNote.track = theirGuitar->id; theirNote.trackUid = theirGuitar->uid;
        check (mine.trackForNote (theirNote) == nullptr, "their note isn't shown on your track with the same number before you pull");
        const auto merged = cloud::mergeProjects (base, mine.toVar (false), theirsEdit.toVar (false));
        Edit after;
        after.loadFrom (merged.project, File(), noPlugins);
        auto v = after.trackForNote (mineNote), g = after.trackForNote (theirNote);
        check (v != nullptr && v->name == "Vocal" && v->id != myVocal->id, "after the merge your note follows your renumbered track");
        check (g != nullptr && g->name == "Guitar", "and their note is on their track");
        const auto snap = cloud::Snapshot::capture (e);
        check (! snap.project.hasProperty ("notes"), "cloud revisions never carry notes (they live on the server)");
    }

    std::cout << "Comments and the revision they were left on" << std::endl;
    {
        auto noPlugins = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };
        Edit e;
        e.sampleRate = 48000.0;
        auto bass = e.addTrack (TrackKind::audio, "Bass");
        auto gtr = e.addTrack (TrackKind::audio, "Guitar");

        // The server's answer, with a stamp: read and written back the same.
        auto server = JSON::parse (R"({"id":"n1","track":)" + String (bass->id) + R"(,"trackName":"Bass","trackUid":")" + bass->uid
                                   + R"(","beat":32,"revision":12,"trackRevision":11,"text":"This fill is late"})");
        auto n = SongNote::fromVar (server);
        check (n.revision == 12 && n.trackRevision == 11 && ! n.moved, "a comment's revision stamp is read from the server");
        auto again = SongNote::fromVar (n.toVar());
        check (again.revision == 12 && again.trackRevision == 11, "and kept (in .lathe/notes.json) as it was");
        auto old = SongNote::fromVar (JSON::parse (R"({"id":"n0","track":1,"trackUid":"t-x","beat":0,"text":"from before stamps"})"));
        check (old.revision == 0 && ! old.toVar().hasProperty ("revision"), "a comment from before stamps has none, and none is written");

        // Has the track changed since? Only a newer revision of that track says so.
        std::map<String, int> revs { { bass->uid, 12 }, { gtr->uid, 14 } };
        check (trackChangedSince (n, revs) == 0, "the track as it was when the comment was left: no marker");
        revs[bass->uid] = 13;
        check (trackChangedSince (n, revs) == 13, "a newer push of that track: changed since");
        check (describeNoteRevision (n, 13) == String::fromUTF8 ("Left on revision 12 \xc2\xb7 this track has changed since"),
               "the thread says where it was left and that the track has changed");
        check (describeNoteRevision (n, 0) == "Left on revision 12", "and just where, when it hasn't");
        check (trackChangedSince (old, revs) == 0 && describeNoteRevision (old, 0).isEmpty(), "no stamp: no marker, no line");
        SongNote untagged = n;
        untagged.trackUid = {};
        check (trackChangedSince (untagged, revs) == 0, "a comment without its track's tag can't tell");
        SongNote songComment;
        songComment.revision = 3;
        check (trackChangedSince (songComment, revs) == 0, "a song comment never gets the marker");
        check (trackChangedSince (n, {}) == 0, "an older server (no track revisions) shows no marker");

        // Dragged to the guitar (a song that isn't in the cloud): it follows the guitar's tag.
        SongNote local;
        local.id = "1-a";
        local.text = "Move me";
        placeNote (local, bass->id, bass->uid, bass->name, 16.0);
        e.localNotes.push_back (local);
        placeNote (e.localNotes[0], gtr->id, gtr->uid, gtr->name, 20.5);
        Edit back;
        back.loadFrom (e.toVar (false), File(), noPlugins);
        check (back.localNotes.size() == 1 && back.trackForNote (back.localNotes[0]) == back.findTrack (gtr->id)
                   && back.localNotes[0].beat == 20.5 && back.localNotes[0].trackName == "Guitar",
               "a moved comment is saved on its new track and moment");
        placeNote (e.localNotes[0], gtr->id, gtr->uid, gtr->name, -4.0);
        check (e.localNotes[0].beat == 0.0, "a comment can't be dragged before the start of the song");
    }

    std::cout << "Clip editing" << std::endl;
    {
        Edit e;
        e.sampleRate = 48000.0;
        auto t = e.addTrack (TrackKind::midi);
        Clip c;
        c.id = e.newId();
        c.kind = ClipKind::midi;
        c.start = 0.0;
        c.length = 8.0;
        c.notes = { { 60, 0.0, 1.0, 0.8f }, { 62, 3.5, 1.0, 0.8f }, { 64, 6.0, 1.0, 0.8f } };
        t->clips.push_back (c);
        e.clearRange (*t, 2.0, 4.0);
        check (t->clips.size() == 2, "clearing the middle of a clip splits it in two");
        check (t->clips.size() == 2 && std::abs (t->clips[0].length - 2.0) < 1e-9 && std::abs (t->clips[1].start - 4.0) < 1e-9, "split points are right");
        check (t->clips.size() == 2 && t->clips[1].notes.size() == 2 && std::abs (t->clips[1].notes[0].start) < 1e-9
               && std::abs (t->clips[1].notes[0].length - 0.5) < 1e-9, "a note crossing the cut is trimmed, later notes shift");
        e.beginClipEdit();
        t->clips.clear();
        e.undo();
        check (t->clips.size() == 2, "undo restores clips");
    }

    std::cout << "Undo: tracks, routing and plug-ins" << std::endl;
    {
        Edit e;
        auto slotNamed = [] (const String& name)
        {
            auto s = std::make_shared<PluginSlot>();
            s->description.name = name;
            return s;
        };

        check (! e.canUndo(), "a fresh project has nothing to undo");

        auto keys = e.addTrack (TrackKind::midi, "Keys");
        auto verb = e.addTrack (TrackKind::bus, "Verb");
        e.commitUndoStep();
        check (e.getUndoDepth() == 1, "adding two tracks in one go is one step (got " + String (e.getUndoDepth()) + ")");

        // Plug-ins and a send, as the mixer and the device chain do it.
        auto arp = slotNamed ("Arpeggiator"), drumSynth = slotNamed ("DrumSynth"), bigVerb = slotNamed ("BigVerb");
        keys->plugins = { arp, drumSynth };
        verb->plugins = { bigVerb };
        e.changed();
        e.commitUndoStep();
        keys->getSend (verb->id, true)->levelDb = -12.0f;
        e.changed();
        e.commitUndoStep();
        // The mix controls are steps too: a fader drag and a pan move (one step once they settle).
        keys->volumeDb = -3.0f;
        e.adjusted();
        keys->volumeDb = -6.0f;
        keys->pan = 0.4f;
        e.adjusted();
        e.commitUndoStep();
        // And the send level and the channel EQ.
        keys->sends[0]->levelDb = -20.0f;
        keys->eq.bands[2].gainDb = -3.0f;
        keys->eq.bands[2].freq = 300.0f;
        e.adjusted();

        check (e.undo() && keys->sends[0]->levelDb.load() == -12.0f && keys->eq.bands[2].gainDb.load() == 0.0f
                 && keys->eq.bands[2].freq.load() != 300.0f, "undo puts the send level and the EQ back");
        check (e.undo() && keys->volumeDb.load() == 0.0f && keys->pan.load() == 0.0f, "the next undo takes the whole fader move and the pan back");
        check (e.redo() && keys->volumeDb.load() == -6.0f && keys->pan.load() == 0.4f, "redo puts them where they were left");
        e.undo();
        check (e.undo() && keys->sends.empty(), "undo takes the new send away");
        check (keys->plugins.size() == 2, "and leaves the plug-ins where they were");
        check (e.redo() && keys->sends.size() == 1 && keys->sends[0]->levelDb.load() == -12.0f, "redo brings the same send back, level and all");
        {
            // The history: what each step did, in words, and who did it.
            e.redo();   // the fader and pan step again; the send level and EQ step stays undone
            const auto& done = e.getDoneSteps();
            check ((int) done.size() == e.getUndoDepth(), "history: one entry per step");
            check (done.back().label.contains ("\"Keys\" fader -6.0 dB") && done.back().label.contains ("pan 20R") && ! done.back().byAssistant,
                   "history: a fader and pan move is described (" + done.back().label + ")");
            check (e.getUndoneSteps().size() == 1 && e.getUndoneSteps()[0].label.contains ("send level"),
                   "history: the undone step waits to be redone (" + (e.getUndoneSteps().empty() ? String() : e.getUndoneSteps()[0].label) + ")");
            auto rows = UndoHistoryWindow::rowsFor (e);
            check (rows.size() == done.size() + 2 && rows.front().undone && rows.back().start && ! rows[1].undone
                     && rows[1].depthWhenClicked == e.getUndoDepth() - 1,
                   "history window: newest at the top, undone steps above, the opened state at the bottom");
            keys->name = "Keys 2";
            e.labelNextStep ("Renamed it for you", true);
            e.commitUndoStep();
            check (e.getDoneSteps().back().byAssistant && e.getDoneSteps().back().label == "Renamed it for you" && e.getUndoneSteps().empty(),
                   "history: the assistant's step carries its own words, and a new step drops the redo");
            keys->name = "Keys";
            e.commitUndoStep();
            check (e.getDoneSteps().back().label == "Renamed \"Keys 2\" to \"Keys\"" && ! e.getDoneSteps().back().byAssistant,
                   "history: the label is only for that one step (" + e.getDoneSteps().back().label + ")");
            const int depth = e.getUndoDepth();
            check (e.goToDepth (depth - 2) && e.getUndoDepth() == depth - 2 && keys->name == "Keys" && e.getUndoneSteps().size() == 2,
                   "history: going back two steps undoes both");
            check (e.goToDepth (depth) && e.getUndoDepth() == depth && keys->name == "Keys", "history: and forward again redoes them");
            e.goToDepth (depth - 2);
        }
        {
            // Cue (monitor) mix levels aren't part of undo.
            const auto depthBefore = e.getUndoDepth();
            e.markDirty();
            e.commitUndoStep();
            check (e.getUndoDepth() == depthBefore, "a change undo doesn't cover makes no step");
        }

        // Deleting a track brings back the very same track, plug-ins still loaded.
        e.removeTrack (verb->id);
        e.commitUndoStep();
        check (e.buses.empty() && keys->sends.empty(), "deleting a return removes the sends to it");
        check (e.undo() && e.buses.size() == 1 && e.buses[0] == verb && verb->plugins.size() == 1 && verb->plugins[0] == bigVerb,
               "undo brings the deleted return back with its plug-in instance");
        check (keys->sends.size() == 1 && keys->sends[0]->busId == verb->id, "and the send to it");

        // Bypass, reorder, routing and renames are steps too.
        drumSynth->bypassed = true;
        e.changed();
        e.commitUndoStep();
        std::swap (keys->plugins[0], keys->plugins[1]);
        keys->output.kind = OutputRoute::Kind::bus;
        keys->output.busId = verb->id;
        keys->name = "Drums";
        e.changed();
        e.commitUndoStep();
        check (e.undo() && keys->plugins[0] == arp && keys->output.kind == OutputRoute::Kind::master && keys->name == "Keys",
               "one undo puts back the order, the output and the name changed together");
        check (e.undo() && ! drumSynth->bypassed.load(), "the next undo turns the plug-in back on");

        // Something that calls changed() several times (a group bus) is still one step.
        auto a = e.addTrack (TrackKind::audio, "Kick");
        auto b = e.addTrack (TrackKind::audio, "Snare");
        e.commitUndoStep();
        auto g = e.createGroup ({ a->id, b->id }, "Drums");
        e.makeGroupBus (g->id);
        e.commitUndoStep();
        check (e.buses.size() == 2 && a->output.kind == OutputRoute::Kind::bus, "group bus made");
        check (e.undo() && e.groups.empty() && e.buses.size() == 1 && a->groupId == -1 && a->output.kind == OutputRoute::Kind::master,
               "one undo takes the group and its bus away together");

        // A change nobody announced still becomes its own step once the next edit begins.
        a->name = "Kick In";
        e.beginClipEdit();
        Clip hit;
        hit.id = e.newId();
        hit.kind = ClipKind::midi;
        b->clips.push_back (hit);
        e.changed();
        e.commitUndoStep();
        check (e.undo() && b->clips.empty() && a->name == "Kick In", "undo takes the new clip, not the rename before it");
        check (e.undo() && a->name == "Kick", "then the rename");

        // A failed edit can be rolled back without leaving a step behind.
        const int depth = e.getUndoDepth();
        b->clips.push_back ({});
        e.discardUncommitted();
        check (b->clips.empty() && e.getUndoDepth() == depth, "discardUncommitted puts things back and leaves no step");

        // Loading or starting a project starts the history over.
        e.clearUndo();
        check (! e.canUndo() && ! e.canRedo(), "clearUndo forgets every step");

        // A new edit after an undo drops the redo history.
        e.addTrack (TrackKind::audio, "One");
        e.commitUndoStep();
        e.undo();
        e.addTrack (TrackKind::audio, "Two");
        e.commitUndoStep();
        check (! e.canRedo(), "a new step after undo clears redo");
    }


    std::cout << "Built-in devices" << std::endl;
    {
        using namespace lathe::devices;
        StringArray ids;
        for (auto& info : all())
            ids.add (info.id);
        check (ids.joinIntoString (",") == "bass,poly,piano,multi,resonator,drums,drumsampler,keyssampler,reverb,delay,grains,compressor,saturator,tuner,mastering,randomnotes", "the built-in devices (" + ids.joinIntoString (",") + ")");

        // Noise for half a second, then silence; instruments get a chord (or a drum hit
        // every eighth note) for that half second instead.
        auto runDevice = [] (AudioPluginInstance& p, int seconds, std::vector<float>& left, float level = 0.3f)
        {
            constexpr int block = 256;
            p.prepareToPlay (48000.0, block);
            AudioBuffer<float> buffer (2, block);
            MidiBuffer midi;
            Random rng (7);
            left.clear();
            const bool instrument = p.acceptsMidi();
            for (int pos = 0; pos < 48000 * seconds; pos += block)
            {
                midi.clear();
                if (instrument)
                {
                    static const int drumNotes[] { 36, 42, 38, 46, 39, 41, 49, 37, 45, 51, 48, 56 };
                    const bool drums = p.getName() == "Drums";
                    if ((drums && pos % 6144 == 0 && pos < 24000) || pos == 0)
                        for (int k = 0; k < 3; ++k)
                            midi.addEvent (MidiMessage::noteOn (1, drums ? drumNotes[(pos / 6144 * 3 + k) % 12] : 45 + 7 * k, jmin (1.0f, level)), 0);
                    if (! drums && pos == 23808)
                        for (int k = 0; k < 3; ++k)
                            midi.addEvent (MidiMessage::noteOff (1, 45 + 7 * k), 10);
                }
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < block; ++i)
                        buffer.setSample (c, i, instrument ? 0.0f : (pos + i < 24000 ? level * (rng.nextFloat() * 2.0f - 1.0f) : 0.0f));
                p.processBlock (buffer, midi);
                for (int i = 0; i < block; ++i)
                    left.push_back (buffer.getSample (0, i));
            }
        };
        auto rms = [] (const std::vector<float>& v, int from, int to)
        {
            double s = 0.0;
            for (int i = from; i < to && i < (int) v.size(); ++i)
                s += (double) v[(size_t) i] * v[(size_t) i];
            return std::sqrt (s / jmax (1, to - from));
        };
        auto finite = [] (const std::vector<float>& v)
        {
            for (auto x : v)
                if (! std::isfinite (x))
                    return false;
            return true;
        };

        for (auto& info : all())
        {
            const auto desc = describe (info);
            check (desc.pluginFormatName == "Lathe" && desc.fileOrIdentifier == "lathe:" + info.id && find (desc) == &info,
                   info.name + ": described as lathe:" + info.id);
            auto resolved = host.resolve (desc);
            check (resolved.has_value() && resolved->fileOrIdentifier == desc.fileOrIdentifier, info.name + ": the host resolves it");

            String error;
            auto slot = engine.makeSlot (desc, {}, error);
            check (slot->instance != nullptr && slot->instance->getName() == info.name, info.name + ": loads through the engine " + error);
            if (slot->instance == nullptr)
                continue;
            auto& device = dynamic_cast<Device&> (*slot->instance);
            // The Drum Sampler's presets are kits: its two starter kits, and any saved. It plays with one loaded.
            const bool sampler = info.id == "drumsampler";
            check (device.getNumPrograms() >= (sampler ? 2 : 5), info.name + ": has presets (" + String (device.getNumPrograms()) + ")");
            if (sampler)
                device.setCurrentProgram (0);
            // The Keys Sampler plays a sample: a tone, as anyone would drop on it.
            if (auto* keysSampler = dynamic_cast<devices::KeysSampler*> (&device))
            {
                std::vector<float> tone (48000 * 2);
                for (size_t i = 0; i < tone.size(); ++i)
                    tone[i] = 0.5f * (float) std::sin (MathConstants<double>::twoPi * 220.0 * (double) i / 48000.0);
                check (keysSampler->loadSample (writeSampleWav (dir.getChildFile ("keys-tone.wav"), tone)).isEmpty(), info.name + ": takes a sample");
            }

            std::vector<float> out;
            runDevice (device, 2, out);
            if (info.kind == Kind::generator)   // it makes notes, not sound (tested below)
                check (finite (out) && rms (out, 0, 24000) < 1.0e-6, info.name + ": makes no sound of its own");
            else
                check (finite (out) && rms (out, 0, 24000) > 0.01, info.name + ": processes sound (rms " + String (rms (out, 0, 24000), 3) + ")");

            // Every preset plays without blowing up.
            bool allFinite = true;
            for (int i = 0; i < device.getNumPrograms(); ++i)
            {
                device.setCurrentProgram (i);
                std::vector<float> o;
                runDevice (device, 1, o, 0.8f);
                allFinite = allFinite && finite (o);
            }
            check (allFinite, info.name + ": every preset gives finite output at a hot level");

            // State round-trip through a fresh instance.
            device.setCurrentProgram (1);
            MemoryBlock saved;
            device.getStateInformation (saved);
            auto again = engine.makeSlot (desc, saved, error);
            auto& copy = dynamic_cast<Device&> (*again->instance);
            bool same = copy.getCurrentProgram() == 1;
            for (auto* p : device.getParameters())
                if (auto* rp = dynamic_cast<RangedAudioParameter*> (p))
                    same = same && std::abs (rp->getValue() - copy.state.getParameter (rp->getParameterID())->getValue()) < 1.0e-5f;
            check (same, info.name + ": settings and preset survive a save and load");

            // The panel builds, at a sensible size.
            std::unique_ptr<AudioProcessorEditor> editor (device.createEditor());
            check (editor != nullptr && editor->getWidth() >= 400 && editor->getWidth() <= 1400 && editor->getHeight() >= 150 && editor->getHeight() <= 700,
                   info.name + ": panel " + String (editor != nullptr ? editor->getWidth() : 0) + " x " + String (editor != nullptr ? editor->getHeight() : 0));
            editor.reset();
        }

        auto load = [&] (const char* id) -> std::shared_ptr<PluginSlot>
        {
            for (auto& info : all())
                if (info.id == id)
                {
                    String error;
                    return engine.makeSlot (describe (info), {}, error);
                }
            return {};
        };

        // Reverb: a tail after the sound stops; nothing of it at Mix 0.
        {
            auto slot = load ("reverb");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            d.setCurrentProgram (0);   // Hall
            std::vector<float> out;
            runDevice (d, 3, out);
            const double tail = rms (out, 30000, 60000);
            check (tail > 0.002, "reverb: the hall rings on after the noise stops (" + String (tail, 4) + ")");
            d.set ("mix", 0.0f);
            runDevice (d, 2, out);
            check (rms (out, 30000, 60000) < 1.0e-5, "reverb: Mix 0 is only the dry sound");
            d.modeChosen (5);
            check (std::abs (d.get ("decay") - rvb::typeInfo (rvb::TSpring).start.decay) < 0.01f, "reverb: picking Spring moves Decay to where a spring starts");
        }

        // Delay: the first echo lands on the beat (1/4 at 120 BPM = 500 ms, digital, clean).
        {
            auto slot = load ("delay");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            d.set ("type", 0); d.set ("sync", 1); d.set ("note", 8); d.set ("repeats", 0.0f);
            d.set ("tone", 0.0f); d.set ("grit", 0.0f); d.set ("wobble", 0.0f); d.set ("mix", 1.0f); d.set ("stereo", 0);
            d.prepareToPlay (48000.0, 256);
            AudioBuffer<float> buffer (2, 256);
            MidiBuffer midi;
            std::vector<float> out;
            for (int pos = 0; pos < 48000; pos += 256)
            {
                buffer.clear();
                if (pos == 0)
                    buffer.setSample (0, 0, 1.0f), buffer.setSample (1, 0, 1.0f);
                d.processBlock (buffer, midi);
                for (int i = 0; i < 256; ++i)
                    out.push_back (buffer.getSample (0, i));
            }
            int peak = 0;
            for (int i = 1; i < (int) out.size(); ++i)
                if (std::abs (out[(size_t) i]) > std::abs (out[(size_t) peak]))
                    peak = i;
            check (std::abs (peak - 24000) < 120, "delay: a quarter note at 120 BPM echoes at 500 ms (" + String (peak / 48.0, 1) + " ms)");
            check (d.statusLine().contains ("500"), "delay: the panel says when the echo comes (" + d.statusLine() + ")");
        }

        // Compressor: a steady tone 12 dB over a -18 dB threshold at 4:1 comes out about 9 dB down.
        {
            auto slot = load ("compressor");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            d.set ("threshold", -18.0f); d.set ("ratio", 4.0f); d.set ("attack", 1.0f); d.set ("release", 50.0f);
            d.set ("makeup", 0.0f); d.set ("auto", 0); d.set ("mix", 1.0f);
            d.prepareToPlay (48000.0, 256);
            AudioBuffer<float> buffer (2, 256);
            MidiBuffer midi;
            float lastPeak = 0.0f;
            for (int pos = 0; pos < 48000; pos += 256)
            {
                for (int i = 0; i < 256; ++i)
                {
                    const float s = 0.5f * std::sin (2.0f * MathConstants<float>::pi * 220.0f * (float) (pos + i) / 48000.0f);   // -6 dBFS peaks
                    buffer.setSample (0, i, s);
                    buffer.setSample (1, i, s);
                }
                d.processBlock (buffer, midi);
                lastPeak = buffer.getMagnitude (0, 0, 256);
            }
            const float outDb = Decibels::gainToDecibels (lastPeak);
            check (std::abs (outDb - (-15.0f)) < 1.5f, "compressor: -6 dB peaks come out near -15 dB (" + String (outDb, 1) + " dB)");
            check (std::abs (d.meterValue() + 9.0f) < 1.5f, "compressor: the meter shows about 9 dB of reduction (" + String (d.meterValue(), 1) + ")");
        }

        // Saturator: reports its latency, and Mix 0 is the dry sound delayed by exactly that.
        {
            auto slot = load ("saturator");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            d.set ("mix", 0.0f); d.set ("output", 0.0f);
            std::vector<float> out;
            runDevice (d, 1, out, 0.3f);
            check (d.getLatencySamples() > 0, "saturator: reports its oversampling latency (" + String (d.getLatencySamples()) + " samples)");
        }

        // --- The mix analysis (analyze_mix), on signals with known answers
        {
            const double sr = 48000.0, perBar = sr * 2.0;   // a bar is 2 seconds
            const int64 length = (int64) (perBar * 4);       // four bars
            using assistant::MixAnalysis;
            MixAnalysis a ({ { "Mix", true, false }, { "Bass", false, false }, { "Synth", false, false },
                             { "Hats", false, false }, { "Pad", false, false }, { "Verb", false, true } },
                           sr, perBar, 1.0, length, 2);
            // Bass and Synth both sit at 100 Hz for the whole thing, a dB apart: they mask each other.
            // Hats: 8 kHz, hard left, bars 3 and 4 only. Pad: 1 kHz, its right side flipped (wide), quiet.
            const int block = 512;
            AudioBuffer<float> mix (2, block), bass (2, block), synth (2, block), hats (2, block), pad (2, block), verb (2, block);
            verb.clear();
            for (int64 pos = 0; pos < length; pos += block)
            {
                for (int i = 0; i < block; ++i)
                {
                    const double t = (double) (pos + i) / sr;
                    const float b = 0.30f * (float) std::sin (MathConstants<double>::twoPi * 100.0 * t);
                    const float s = 0.27f * (float) std::sin (MathConstants<double>::twoPi * 100.0 * t + 0.4);
                    const float h = pos + i >= perBar * 2 ? 0.2f * (float) std::sin (MathConstants<double>::twoPi * 8000.0 * t) : 0.0f;
                    const float p = 0.05f * (float) std::sin (MathConstants<double>::twoPi * 1000.0 * t);
                    bass.setSample (0, i, b);  bass.setSample (1, i, b);
                    synth.setSample (0, i, s); synth.setSample (1, i, s);
                    hats.setSample (0, i, h);  hats.setSample (1, i, 0.0f);
                    pad.setSample (0, i, p);   pad.setSample (1, i, -p);
                    mix.setSample (0, i, b + s + h + p);
                    mix.setSample (1, i, b + s - p);
                }
                a.add (0, mix, 0, block, pos);
                a.add (1, bass, 0, block, pos);
                a.add (2, synth, 0, block, pos);
                a.add (3, hats, 0, block, pos);
                a.add (4, pad, 0, block, pos);
                a.add (5, verb, 0, block, pos);
            }
            const auto r = a.report();
            const auto* tracksOut = r["tracks"].getArray();
            const auto* masking = r["masking"].getArray();
            auto track = [&] (const String& name) { for (auto& t : *tracksOut) if (t["name"].toString() == name) return t; return var(); };
            check (tracksOut != nullptr && tracksOut->size() == 5 && masking != nullptr && masking->size() >= 1
                       && (*masking)[0]["band"].toString().startsWith ("bass") && (*masking)[0]["tracks"][0].toString() == "Bass"
                       && (*masking)[0]["tracks"][1].toString() == "Synth" && (int) (*masking)[0]["percent_of_the_time"] > 90
                       && (*masking)[0]["louder"].toString().startsWith ("Bass by"),
                   "analysis: two tracks on the same note mask each other in the bass band (" + JSON::toString (r["masking"], true).substring (0, 300) + ")");
            bool hatsMask = false;
            for (auto& m : *masking)
                if (m["tracks"][0].toString() == "Hats" || m["tracks"][1].toString() == "Hats")
                    hatsMask = true;
            check (! hatsMask, "analysis: a track alone in its band masks nothing");
            check (track ("Hats")["plays_in_bars"].toString() == "3-4" && track ("Bass")["plays_in_bars"].toString() == "1-4"
                       && track ("Hats")["most_energy_in"].toString().startsWith ("air") && (bool) track ("Verb")["silent"]
                       && track ("Hats")["stereo"]["leans"].toString().startsWith ("left") && (double) track ("Pad")["stereo"]["correlation"] < -0.9
                       && track ("Bass")["stereo"]["width"].toString() == "mono",
                   "analysis: where each track plays, its band, and its stereo (" + JSON::toString (track ("Hats"), true).substring (0, 200) + ")");
            const auto* sections = r["sections"].getArray();
            check (sections != nullptr && sections->size() == 2 && (*sections)[0]["bars"].toString() == "1-2"
                       && ! (*sections)[0]["loudest_tracks"].toString().contains ("Hats") && (*sections)[1]["loudest_tracks"].toString().isNotEmpty()
                       && (double) r["mix"]["integrated_lufs"] < 0.0 && r["mix"]["band_balance_db"]["bass (60-250 Hz)"].isDouble(),
                   "analysis: two-bar sections, the mix's loudness and band balance (" + JSON::toString (r["sections"], true).substring (0, 300) + ")");
        }

        // --- Pushing only the tracks the owner shared (a guitarist pushes the guitar)
        {
            auto project = [] (double tempo, double bassVolume, const String& guitarComment, bool withKeys)
            {
                Array<var> tracks;
                auto track = [] (int id, const String& name, double volume, const String& comment)
                {
                    DynamicObject::Ptr o = new DynamicObject();
                    o->setProperty ("id", id);
                    o->setProperty ("name", name);
                    o->setProperty ("volume", volume);
                    o->setProperty ("comment", comment);
                    o->setProperty ("clips", Array<var>());
                    return var (o.get());
                };
                tracks.add (track (1, "Drums", -3.0, {}));
                tracks.add (track (2, "Bass", bassVolume, {}));
                tracks.add (track (3, "Guitar", 0.0, guitarComment));
                if (withKeys)
                    tracks.add (track (9, "Keys", -4.25, {}));
                DynamicObject::Ptr p = new DynamicObject();
                p->setProperty ("format", "lathe-project");
                p->setProperty ("tempo", tempo);
                p->setProperty ("tracks", tracks);
                return var (p.get());
            };
            // The owner's newest revision, and the guitarist's copy: new guitar, and (just for
            // them) a faster tempo, a louder bass and a keys track.
            const auto base = project (100.0, -6.0, "DI", false);
            const auto local = project (128.0, 0.0, "Crunch, doubled", true);
            var merged;
            const auto r = cloud::mergeTracks (base, local, { 3 }, merged);
            auto* m = merged["tracks"].getArray();
            check (r.wasOk() && m != nullptr && m->size() == 3 && (double) merged["tempo"] == 100.0
                       && (double) (*m)[1]["volume"] == -6.0 && (*m)[2]["comment"].toString() == "Crunch, doubled"
                       && (int) (*m)[2]["id"] == 3,
                   "pushing a track: only it comes from your copy, the rest is the newest revision as it is");
            // Everything but the guitar is exactly the newest revision (what Lathe Cloud checks).
            auto blank = [] (const var& v)
            {
                auto copy = JSON::parse (JSON::toString (v));
                if (auto* list = copy["tracks"].getArray())
                    for (int i = 0; i < list->size(); ++i)
                        if ((int) (*list)[i]["id"] == 3)
                            list->set (i, var());
                return JSON::toString (copy);
            };
            check (blank (merged) == blank (base), "pushing a track: nothing outside it changes, byte for byte");

            var none;
            check (cloud::mergeTracks (base, local, { 9 }, none).getErrorMessage().contains ("removed"),
                   "pushing a track the owner no longer has: refused, and says so");
            check (cloud::mergeTracks (base, project (100.0, -6.0, "", false), { 3 }, none).wasOk()
                       && cloud::mergeTracks (base, [&] { auto v = JSON::parse (JSON::toString (local));
                                                          v["tracks"].getArray()->remove (2); return v; }(), { 3 }, none)
                              .getErrorMessage().contains ("isn't in your copy"),
                   "pushing a track you've deleted here: refused, and says how to get it back");

            // A real project survives the copy unchanged (numbers and all), so the rest matches.
            Edit e;
            e.tempo = 97.3;
            auto t1 = e.addTrack (TrackKind::audio, "Take");
            t1->volumeDb = -7.123456789;
            t1->pan = 0.3333333;
            const auto snap = cloud::Snapshot::capture (e);
            const auto once = JSON::toString (snap.project);
            check (JSON::toString (JSON::parse (once)) == once, "a project's JSON reads back exactly as it was written");
        }

        // --- The assistant is told what the person changed since it last looked
        {
            const String base = R"({"format":"lathe-project","version":1,"tempo":100.0,"timeSignature":[4,4],
                "loop":{"enabled":false,"start":0.0,"end":16.0},"insertMarker":0.0,
                "tracks":[{"id":1,"kind":"audio","name":"Bass","volume":-6.0,"pan":0.0,"mute":false,
                  "plugins":[{"description":"<PLUGIN name=\"Comp\"/>","state":"AAA","bypassed":false,"params":{"Ratio":"4:1"}}],
                  "clips":[]}],
                "returns":[],"master":{"id":4,"kind":"audio","name":"Master","volume":0.0,"pan":0.0,"plugins":[]}})";
            const File song ("/tmp/song.lathe");
            assistant::SessionWatch w;
            check (! w.compare (JSON::parse (base), song).any, "assistant watch: nothing to compare before it has looked");
            w.seen (JSON::parse (base), song);

            auto changed = [&] (std::function<void (var&)> f) { auto p = JSON::parse (base); f (p); return p; };
            auto bass = [] (var& p) { return (*p["tracks"].getArray())[0].getDynamicObject(); };

            auto c = w.compare (changed ([&] (var& p) { bass (p)->setProperty ("volume", -3.0); p.getDynamicObject()->setProperty ("insertMarker", 8.0); }), song);
            check (c.any && ! c.structural && c.list().contains ("fader"), "assistant watch: a fader move is reported but doesn't stop it");

            c = w.compare (changed ([&] (var& p)
            {
                (*bass (p)->getProperty ("plugins").getArray())[0].getDynamicObject()->setProperty ("state", "BBB");
            }), song);
            check (! c.any, "assistant watch: a plug-in's saved state changing by itself, same settings, isn't a change");

            c = w.compare (changed ([&] (var& p)
            {
                auto* plug = (*bass (p)->getProperty ("plugins").getArray())[0].getDynamicObject();
                plug->setProperty ("state", "CCC");
                plug->setProperty ("params", JSON::parse (R"({"Ratio":"8:1"})"));
            }), song);
            check (c.structural && c.list().contains ("Ratio"), "assistant watch: a plug-in setting the person turned stops a change, in words");

            c = w.compare (changed ([&] (var& p) { p["tracks"].getArray()->clear(); }), song);
            check (c.structural, "assistant watch: a removed track stops a change");

            c = w.compare (JSON::parse (base), File ("/tmp/other.lathe"));
            check (c.structural && c.otherProject == "other", "assistant watch: another project open now is said by name");

            check (assistant::SessionWatch::changesSong ("edit_session") && ! assistant::SessionWatch::changesSong ("describe_session")
                       && ! assistant::SessionWatch::changesSong ("analyze_mix"),
                   "assistant watch: only tools that change the song are held back");
        }

        // --- Putting set-aside changes back on top of a newer revision (three-way merge)
        {
            // r1: Drums (id 1, one clip), Guitar (id 2), a Plate return (id 3), the master (id 4).
            const String r1 = R"({"format":"lathe-project","version":1,"tempo":100.0,"timeSignature":[4,4],
                "loop":{"enabled":false,"start":0.0,"end":16.0},
                "tracks":[
                  {"id":1,"kind":"audio","name":"Drums","volume":-6.0,"pan":0.0,"mute":false,
                   "plugins":[{"description":"<PLUGIN name=\"Comp\"/>","state":"AAA","bypassed":false,"params":{"Ratio":"4:1"}}],
                   "clips":[{"id":10,"kind":"audio","name":"Drums 1","start":0.0,"length":16.0,"file":"Audio/d.wav","hash":"h10"}]},
                  {"id":2,"kind":"audio","name":"Guitar","volume":-6.0,"pan":0.0,"mute":false,"plugins":[],"clips":[]}],
                "returns":[{"id":3,"kind":"audio","name":"Plate","volume":-6.0,"pan":0.0,"plugins":[]}],
                "master":{"id":4,"kind":"audio","name":"Master","volume":0.0,"pan":0.0,"plugins":[]}})";
            const auto base = JSON::parse (r1);
            auto edit = [&] (std::function<void (var&)> change) { auto p = JSON::parse (r1); change (p); return p; };
            auto track = [] (var& p, int id) -> DynamicObject*
            {
                for (auto& t : *p["tracks"].getArray())
                    if ((int) t["id"] == id)
                        return t.getDynamicObject();
                return nullptr;
            };
            auto firstClipLength = [&] (var& p, double beats)
            {
                (*track (p, 1)->getProperty ("clips").getArray())[0].getDynamicObject()->setProperty ("length", beats);
            };
            auto newClip = [] (int id, const String& name, const String& hash)
            {
                return JSON::parse ("{\"id\":" + String (id) + ",\"kind\":\"audio\",\"name\":\"" + name
                                    + "\",\"start\":4.0,\"length\":4.0,\"file\":\"Audio/x.wav\",\"hash\":\"" + hash + "\"}");
            };
            auto newTrack = [] (int id, const String& name)
            {
                return JSON::parse ("{\"id\":" + String (id) + ",\"kind\":\"audio\",\"name\":\"" + name
                                    + "\",\"volume\":0.0,\"pan\":0.0,\"plugins\":[],\"clips\":[]}");
            };

            // You: Guitar louder, a guitar take (clip 11), a new Vocal track (id 5).
            const auto yours = edit ([&] (var& p)
            {
                track (p, 2)->setProperty ("volume", -3.0);
                track (p, 2)->getProperty ("clips").getArray()->add (newClip (11, "Guitar 1", "hg"));
                p["tracks"].getArray()->add (newTrack (5, "Vocal"));
            });
            // r2: Drums quieter, faster, a drum fill (also clip 11), a new Keys track (also id 5).
            const auto theirs = edit ([&] (var& p)
            {
                p.getDynamicObject()->setProperty ("tempo", 104.0);
                firstClipLength (p, 16.0 * 1.04);   // the same audio, as Lathe's own tempo change keeps it
                track (p, 1)->setProperty ("volume", -9.0);
                track (p, 1)->getProperty ("clips").getArray()->add (newClip (11, "Fill", "hf"));
                p["tracks"].getArray()->add (newTrack (5, "Keys"));
            });
            auto m = cloud::mergeProjects (base, yours, theirs);
            auto* tracks = m.project["tracks"].getArray();
            std::set<int> ids;
            StringArray names;
            for (auto& t : *tracks)
            {
                ids.insert ((int) t["id"]);
                names.add (t["name"].toString());
                for (auto& c : *t["clips"].getArray())
                    ids.insert ((int) c["id"]);
            }
            check (m.conflicts.empty() && m.yoursChangedAnything && (double) m.project["tempo"] == 104.0
                       && (double) track (m.project, 1)->getProperty ("volume") == -9.0
                       && (double) track (m.project, 2)->getProperty ("volume") == -3.0
                       && names.joinIntoString (",") == "Drums,Guitar,Keys,Vocal",
                   "putting changes back: theirs and yours on different tracks both stay");
            check (ids.size() == 7 && track (m.project, 2)->getProperty ("clips").getArray()->size() == 1
                       && (int) (*track (m.project, 2)->getProperty ("clips").getArray())[0]["id"] > 11
                       && track (m.project, 1)->getProperty ("clips").getArray()->size() == 2,
                   "putting changes back: your new clip and track get new ids where theirs used the same ones");

            // Both moved the Guitar fader: a conflict, theirs until you choose yours.
            const auto louder = edit ([&] (var& p) { track (p, 2)->setProperty ("volume", -1.0); });
            m = cloud::mergeProjects (base, yours, louder);
            check (m.conflicts.size() == 1 && m.conflicts[0].what == "\"Guitar\": fader"
                       && m.conflicts[0].yours.contains ("-3.0 dB") && m.conflicts[0].theirs.contains ("-1.0 dB")
                       && (double) track (m.project, 2)->getProperty ("volume") == -1.0,
                   "putting changes back: the same fader moved both ways is one conflict, in words");
            m.conflicts[0].takeYours (m.project);
            check ((double) track (m.project, 2)->getProperty ("volume") == -3.0
                       && track (m.project, 2)->getProperty ("clips").getArray()->size() == 1,
                   "putting changes back: keeping yours changes just that");

            // The same change on both sides isn't a conflict; neither are plug-in readouts that
            // only exist where the plug-in loaded.
            const auto same = edit ([&] (var& p)
            {
                track (p, 2)->setProperty ("volume", -3.0);
                (*track (p, 1)->getProperty ("plugins").getArray())[0].getDynamicObject()->removeProperty ("params");
            });
            m = cloud::mergeProjects (base, edit ([&] (var& p) { track (p, 2)->setProperty ("volume", -3.0); }), same);
            check (m.conflicts.empty(), "putting changes back: the same change on both sides, or missing plug-in readouts, isn't a conflict");

            // You removed Drums; they changed it: they keep it unless you choose.
            m = cloud::mergeProjects (base, edit ([&] (var& p) { p["tracks"].getArray()->remove (0); }), theirs);
            check (m.conflicts.size() == 1 && m.conflicts[0].yours == "removed it" && track (m.project, 1) != nullptr,
                   "putting changes back: a track you removed and they changed is asked about");
            m.conflicts[0].takeYours (m.project);
            check (track (m.project, 1) == nullptr, "putting changes back: choosing yours removes it");

            // You removed Guitar, which they didn't touch: gone, no question.
            m = cloud::mergeProjects (base, edit ([&] (var& p) { p["tracks"].getArray()->remove (1); }), theirs);
            check (m.conflicts.empty() && track (m.project, 2) == nullptr && track (m.project, 1) != nullptr,
                   "putting changes back: a track only you removed goes");

            // Both edited the drum clip.
            auto moveClip = [&] (double start) { return edit ([&] (var& p)
            {
                (*track (p, 1)->getProperty ("clips").getArray())[0].getDynamicObject()->setProperty ("start", start);
            }); };
            m = cloud::mergeProjects (base, moveClip (1.0), moveClip (2.0));
            check (m.conflicts.size() == 1 && m.conflicts[0].what.contains ("clip \"Drums 1\""),
                   "putting changes back: the same clip edited both ways is asked about");

            // You reordered; they didn't: your order, with their new track after its neighbour.
            const auto swapped = edit ([&] (var& p) { auto* a = p["tracks"].getArray(); a->swap (0, 1); });
            m = cloud::mergeProjects (base, swapped, theirs);
            StringArray order;
            for (auto& t : *m.project["tracks"].getArray())
                order.add (t["name"].toString());
            check (order.joinIntoString (",") == "Guitar,Drums,Keys", "putting changes back: your track order, their new track kept");

            check (! cloud::mergeProjects (base, base, theirs).yoursChangedAnything,
                   "putting changes back: nothing of yours to put back is said so");

            // Their tempo, your tempo: one plain conflict.
            m = cloud::mergeProjects (base, edit ([&] (var& p) { p.getDynamicObject()->setProperty ("tempo", 90.0); firstClipLength (p, 16.0 * 0.9); }), theirs);
            check (m.conflicts.size() == 1 && m.conflicts[0].what == "Tempo" && m.conflicts[0].yours.contains ("90.0"),
                   "putting changes back: tempo changed both ways is asked about");
        }

        // --- Invite links pasted after a trip through a social site
        {
            const String c ("Ab3_d-9xYz12");
            StringArray wrong;
            for (auto link : { "https://getlathe.app/join.html#" + c, "https://getlathe.app/join.html?trk=public_post#" + c,
                               "https://getlathe.app/join.html#" + c + "?trk=public_post", "https://getlathe.app/join.html#" + c + "&fbclid=IwAR0x",
                               "https://getlathe.app/join.html#" + c + "/", "https://getlathe.app/join.html%23" + c + "?utm_source=linkedin",
                               "  " + c + "\n" })
                if (cloudlinks::inviteCode (link) != c)
                    wrong.add (link + " -> " + cloudlinks::inviteCode (link));
            for (auto notLink : { String ("https://getlathe.app/download.html"), String ("https://getlathe.app/join.html#short?x=1"),
                                  String ("https://getlathe.app/?fbclid=abcdefghijk") })
                if (cloudlinks::inviteCode (notLink).isNotEmpty())
                    wrong.add (notLink + " -> " + cloudlinks::inviteCode (notLink));
            check (wrong.isEmpty(), "invite links with tracking added still give their code" + (wrong.isEmpty() ? String() : " (" + wrong.joinIntoString ("; ") + ")"));
        }

        // --- Multi Synth, Resonator, Grains and Random Notes (ThirdParty/mutable)
        struct TestHead : AudioPlayHead
        {
            bool playing = true;
            double ppq = 0.0, bpm = 120.0;
            Optional<PositionInfo> getPosition() const override
            {
                PositionInfo p;
                p.setIsPlaying (playing);
                p.setPpqPosition (ppq);
                p.setBpm (bpm);
                return p;
            }
        };
        // Plays one note (note-on at 0, note-off at `offAt` samples) and returns the left channel.
        auto playNote = [] (AudioPluginInstance& p, double rate, int note, float velocity, int total, int offAt)
        {
            constexpr int block = 256;
            p.prepareToPlay (rate, block);
            AudioBuffer<float> buffer (2, block);
            std::vector<float> out;
            for (int pos = 0; pos < total; pos += block)
            {
                MidiBuffer midi;
                if (pos == 0)
                    midi.addEvent (MidiMessage::noteOn (1, note, velocity), 0);
                if (offAt >= pos && offAt < pos + block)
                    midi.addEvent (MidiMessage::noteOff (1, note), offAt - pos);
                buffer.clear();
                p.processBlock (buffer, midi);
                for (int i = 0; i < block; ++i)
                    out.push_back (0.5f * (buffer.getSample (0, i) + buffer.getSample (1, i)));
            }
            return out;
        };
        // The pitch of a steady tone, from its zero crossings (rising), in Hz.
        auto pitchOf = [] (const std::vector<float>& v, int from, int to, double rate)
        {
            int first = -1, last = -1, crossings = 0;
            for (int i = from + 1; i < to && i < (int) v.size(); ++i)
                if (v[(size_t) i - 1] < 0.0f && v[(size_t) i] >= 0.0f)
                {
                    if (first < 0) first = i;
                    last = i;
                    ++crossings;
                }
            return crossings > 1 ? (crossings - 1) * rate / (double) (last - first) : 0.0;
        };

        // Piano: in tune across the keyboard, louder and brighter when played harder, dampers, pedal.
        {
            auto slot = load ("piano");
            auto& piano = dynamic_cast<Device&> (*slot->instance);
            piano.setCurrentProgram (0);
            // Plays timed MIDI events and returns both channels mixed to mono.
            auto render = [] (AudioPluginInstance& p, double rate, int total, std::vector<std::pair<int, MidiMessage>> events)
            {
                constexpr int block = 256;
                p.prepareToPlay (rate, block);
                AudioBuffer<float> buffer (2, block);
                std::vector<float> out;
                for (int pos = 0; pos < total; pos += block)
                {
                    MidiBuffer midi;
                    for (auto& [at, m] : events)
                        if (at >= pos && at < pos + block)
                            midi.addEvent (m, at - pos);
                    buffer.clear();
                    p.processBlock (buffer, midi);
                    for (int i = 0; i < block; ++i)
                        out.push_back (0.5f * (buffer.getSample (0, i) + buffer.getSample (1, i)));
                }
                return out;
            };
            auto levelDb = [] (const std::vector<float>& v, int from, int to)
            {
                double sum = 0.0;
                for (int i = from; i < to && i < (int) v.size(); ++i)
                    sum += (double) v[(size_t) i] * v[(size_t) i];
                return Decibels::gainToDecibels (std::sqrt (sum / jmax (1, to - from)), -200.0);
            };

            String tuning;
            bool inTune = true;
            for (double rate : { 48000.0, 44100.0 })
                for (int note : { 33, 45, 57, 69, 81, 93 })
                {
                    const double want = 440.0 * std::pow (2.0, (note - 69) / 12.0);
                    auto out = render (piano, rate, (int) (rate * 1.2), { { 0, MidiMessage::noteOn (1, note, 0.7f) } });
                    // Only the fundamental: a narrow band-pass around it, then count zero crossings.
                    // (Twice: a low string's second harmonic is stronger than its fundamental, as on a real piano.)
                    IIRFilter band, band2;
                    band.setCoefficients (IIRCoefficients::makeBandPass (rate, want, 6.0));
                    band2.setCoefficients (IIRCoefficients::makeBandPass (rate, want, 6.0));
                    for (auto& x : out)
                        x = band2.processSingleSampleRaw (band.processSingleSampleRaw (x));
                    const double got = pitchOf (out, (int) (rate * 0.4), (int) (rate * 1.1), rate);
                    const double cents = 1200.0 * std::log2 (got / want);
                    inTune = inTune && std::abs (cents) < 3.0;
                    tuning << "note " << note << " " << String (cents, 1) << "c  ";
                }
            check (inTune, "piano: every A from A0 to A5 (C3 = middle C) is within 3 cents, at 48 and 44.1 kHz (" + tuning.trim() + ")");

            auto soft = render (piano, 48000.0, 48000, { { 0, MidiMessage::noteOn (1, 60, 0.25f) } });
            auto hard = render (piano, 48000.0, 48000, { { 0, MidiMessage::noteOn (1, 60, 1.0f) } });
            auto brightness = [] (const std::vector<float>& v, int from, int to)   // high-frequency share: |difference| over |signal|
            {
                double d = 0.0, e = 0.0;
                for (int i = from + 1; i < to; ++i)
                {
                    d += std::pow (v[(size_t) i] - v[(size_t) i - 1], 2.0);
                    e += std::pow (v[(size_t) i], 2.0);
                }
                return e > 0.0 ? d / e : 0.0;
            };
            const double louder = levelDb (hard, 0, 9600) - levelDb (soft, 0, 9600);
            const double brighter = brightness (hard, 0, 4800) / jmax (1.0e-12, brightness (soft, 0, 4800));
            check (louder > 8.0 && brighter > 1.3,
                   "piano: playing harder is louder and brighter (+" + String (louder, 1) + " dB, " + String (brighter, 2) + "x the treble)");

            const int sec = 48000;
            auto released = render (piano, 48000.0, sec * 2, { { 0, MidiMessage::noteOn (1, 60, 0.8f) }, { sec / 2, MidiMessage::noteOff (1, 60) } });
            auto pedalled = render (piano, 48000.0, sec * 2, { { 0, MidiMessage::controllerEvent (1, 64, 127) }, { 1, MidiMessage::noteOn (1, 60, 0.8f) },
                                                               { sec / 2, MidiMessage::noteOff (1, 60) }, { sec + sec / 2, MidiMessage::controllerEvent (1, 64, 0) } });
            const double before = levelDb (released, sec / 2 - 4800, sec / 2);
            const double dampedDrop = before - levelDb (released, sec, sec + 4800);
            const double pedalDrop = before - levelDb (pedalled, sec, sec + 4800);
            const double liftDrop = levelDb (pedalled, sec + sec / 2 - 4800, sec + sec / 2) - levelDb (pedalled, sec * 2 - 4800, sec * 2);
            check (dampedDrop > 30.0 && pedalDrop < 15.0 && liftDrop > 25.0,
                   "piano: letting go damps the note, the sustain pedal keeps it ringing, lifting the pedal damps it (-"
                       + String (dampedDrop, 0) + " dB, -" + String (pedalDrop, 0) + " dB with the pedal, -" + String (liftDrop, 0) + " dB on lifting)");

            // A top key let go after 0.2 s rings on like one still held (no damper); a middle one doesn't.
            auto top = render (piano, 48000.0, sec, { { 0, MidiMessage::noteOn (1, 100, 0.8f) }, { sec / 5, MidiMessage::noteOff (1, 100) } });
            auto topHeld = render (piano, 48000.0, sec, { { 0, MidiMessage::noteOn (1, 100, 0.8f) } });
            const double topDiff = levelDb (topHeld, sec / 2, sec / 2 + 2400) - levelDb (top, sec / 2, sec / 2 + 2400);
            check (std::abs (topDiff) < 1.0, "piano: the top keys have no dampers: let go, they ring on as if held ("
                                                + String (topDiff, 2) + " dB apart 0.3 s later)");

            // Every key at full velocity with the pedal down: nothing blows up or clips.
            std::vector<std::pair<int, MidiMessage>> gliss { { 0, MidiMessage::controllerEvent (1, 64, 127) } };
            for (int k = 21; k <= 108; ++k)
                gliss.push_back ({ 1 + (k - 21) * 400, MidiMessage::noteOn (1, k, 1.0f) });
            const auto started = Time::getMillisecondCounterHiRes();
            auto all88 = render (piano, 48000.0, sec * 4, gliss);
            const double ms = Time::getMillisecondCounterHiRes() - started;
            float peak = 0.0f;
            bool fine = true;
            for (auto x : all88) { fine = fine && std::isfinite (x); peak = jmax (peak, std::abs (x)); }
            check (fine && peak < 1.0f, "piano: all 88 keys at full velocity with the pedal down stay under 0 dBFS (peak "
                                            + String (Decibels::gainToDecibels (peak), 1) + " dBFS)");
            std::cout << "    piano: 4 s of a full-pedal glissando (24 voices) rendered in " << String (ms, 0) << " ms" << std::endl;

            // LATHE_PIANO_DEMO=/path/demo.wav: Am7 Fmaj7 Cmaj7 G6 with the pedal and a melody on top, at 118 BPM,
            // once each as Grand, Upright and Felt (or the presets in LATHE_PIANO_DEMO_PRESETS, e.g. "1,2,4"),
            // to listen to. Not a test: nothing is checked.
            if (auto* demoPath = std::getenv ("LATHE_PIANO_DEMO"))
            {
                const double rate = 48000.0;
                const int beat = (int) (rate * 60.0 / 118.0);
                static const int chords[4][4] { { 57, 60, 64, 67 }, { 53, 57, 60, 64 }, { 48, 52, 55, 59 }, { 43, 50, 52, 55 } };
                static const int melody[16] { 76, 74, 72, 74, 72, 69, 67, 69, 67, 64, 67, 72, 71, 67, 69, 71 };
                std::vector<int> presets { 0, 3, 5 };   // Grand, Upright, Felt piano
                if (auto* list = std::getenv ("LATHE_PIANO_DEMO_PRESETS"))
                {
                    presets.clear();
                    for (auto& t : StringArray::fromTokens (String::fromUTF8 (list), ",", ""))
                        presets.push_back (jlimit (0, piano.getNumPrograms() - 1, t.getIntValue()));
                }
                AudioBuffer<float> all (2, (int) rate * 10 * (int) presets.size());
                all.clear();
                int at = 0;
                for (int preset : presets)
                {
                    piano.setCurrentProgram (preset);
                    piano.prepareToPlay (rate, 256);
                    std::vector<std::pair<int, MidiMessage>> ev;
                    for (int bar = 0; bar < 4; ++bar)
                    {
                        const int start = bar * 4 * beat;
                        ev.push_back ({ start, MidiMessage::controllerEvent (1, 64, 127) });
                        for (int k = 0; k < 4; ++k)
                        {
                            ev.push_back ({ start + 1 + k * 30, MidiMessage::noteOn (1, chords[bar][k], 0.45f + 0.05f * (float) k) });
                            ev.push_back ({ start + 4 * beat - 600, MidiMessage::noteOff (1, chords[bar][k]) });
                        }
                        ev.push_back ({ start + 4 * beat - 200, MidiMessage::controllerEvent (1, 64, 0) });
                        for (int q = 0; q < 4; ++q)
                        {
                            const int m = melody[bar * 4 + q];
                            ev.push_back ({ start + q * beat + 2, MidiMessage::noteOn (1, m, q == 0 ? 0.8f : 0.6f) });
                            ev.push_back ({ start + (q + 1) * beat - 500, MidiMessage::noteOff (1, m) });
                        }
                    }
                    const int length = 4 * 4 * beat + (int) rate;
                    AudioBuffer<float> buf (2, 256);
                    for (int pos = 0; pos < length && at + pos + 256 <= all.getNumSamples(); pos += 256)
                    {
                        MidiBuffer midi;
                        for (auto& [when, m] : ev)
                            if (when >= pos && when < pos + 256)
                                midi.addEvent (m, when - pos);
                        buf.clear();
                        piano.processBlock (buf, midi);
                        for (int c = 0; c < 2; ++c)
                            all.copyFrom (c, at + pos, buf, c, 0, 256);
                    }
                    at += length;
                }
                File demo (String::fromUTF8 (demoPath));
                demo.deleteFile();
                std::unique_ptr<OutputStream> stream (demo.createOutputStream());
                WavAudioFormat wav;
                if (auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (24)))
                    w->writeFromAudioSampleBuffer (all, 0, at);
                std::cout << "    piano demo written to " << demo.getFullPathName() << std::endl;
            }
        }

        // Tuner: finds the pitch of pure and harmonic-rich tones, low bass to high treble, and nothing in noise.
        {
            std::vector<float> work;
            auto tone = [] (double rate, double hz, int n, std::initializer_list<float> harmonics, double decaySeconds = 0.0)
            {
                std::vector<float> v ((size_t) n);
                for (int i = 0; i < n; ++i)
                {
                    double x = 0.0;
                    int k = 1;
                    for (float a : harmonics)
                        x += a * std::sin (MathConstants<double>::twoPi * hz * k++ * i / rate);
                    if (decaySeconds > 0.0)
                        x *= std::exp (-i / (decaySeconds * rate));
                    v[(size_t) i] = (float) (0.3 * x);
                }
                return v;
            };
            String misses;
            for (double rate : { 48000.0, 44100.0 })
                for (double hz : { 30.87, 41.2, 82.41, 110.0, 196.0, 440.0, 659.26, 1046.5 })
                {
                    const int n = (int) (rate * 0.085);
                    auto v = tone (rate, hz, n, { 1.0f });
                    const auto r = tuner::detect (v.data(), n, rate, work);
                    const double cents = r.hz > 0.0f ? 1200.0 * std::log2 (r.hz / hz) : 9999.0;
                    if (std::abs (cents) > 0.5)
                        misses << String (hz, 2) << " Hz at " << String (rate / 1000.0, 1) << "k: " << String (cents, 2) << "c  ";
                }
            check (misses.isEmpty(), "tuner: pure tones from a bass's low B (31 Hz) to C6 within half a cent, at 48 and 44.1 kHz " + misses);

            const int n48 = (int) (48000.0 * 0.085);
            // A guitar's low E: the second harmonic louder than the fundamental, plenty above it.
            auto guitar = tone (48000.0, 82.41, n48, { 0.5f, 1.0f, 0.8f, 0.6f, 0.5f, 0.35f, 0.3f, 0.2f });
            const auto g = tuner::detect (guitar.data(), n48, 48000.0, work);
            auto pluck = tone (48000.0, 110.0, n48, { 1.0f, 0.6f, 0.4f, 0.3f }, 0.08);
            const auto p = tuner::detect (pluck.data(), n48, 48000.0, work);
            check (std::abs (1200.0 * std::log2 (g.hz / 82.41)) < 1.0 && std::abs (1200.0 * std::log2 (p.hz / 110.0)) < 1.0,
                   "tuner: a low E whose second harmonic is louder still reads E, not the octave above ("
                       + String (g.hz, 2) + " Hz), and a dying pluck reads true (" + String (p.hz, 2) + " Hz)");

            std::vector<float> noise ((size_t) n48), silence ((size_t) n48, 0.0f);
            Random rng (3);
            for (auto& x : noise)
                x = 0.3f * (rng.nextFloat() * 2.0f - 1.0f);
            const auto rn = tuner::detect (noise.data(), n48, 48000.0, work);
            const auto rs = tuner::detect (silence.data(), n48, 48000.0, work);
            check (rn.hz == 0.0f && rs.hz == 0.0f, "tuner: noise and silence have no pitch");

            const auto a = tuner::nearest (440.0f), sharp = tuner::nearest (445.0f), at442 = tuner::nearest (440.0f, 442.0f), e = tuner::nearest (82.41f);
            check (a.midi == 69 && std::abs (a.cents) < 0.01f && sharp.midi == 69 && std::abs (sharp.cents - 19.56f) < 0.05f
                       && at442.midi == 69 && std::abs (at442.cents + 7.85f) < 0.05f && e.midi == 40 && std::abs (e.cents) < 0.1f,
                   "tuner: note and cents: 440 is A in tune, 445 is +19.6, 440 is -7.9 against A442, 82.41 Hz is the low E");

            // The device passes sound through untouched, and Mute silences it.
            auto slot = load ("tuner");
            auto& t = dynamic_cast<Device&> (*slot->instance);
            t.prepareToPlay (48000.0, 256);
            AudioBuffer<float> buf (2, 256);
            MidiBuffer midi;
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 256; ++i)
                    buf.setSample (c, i, 0.25f * std::sin ((float) i * 0.1f));
            AudioBuffer<float> in (buf);
            t.processBlock (buf, midi);
            float diff = 0.0f;
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 256; ++i)
                    diff = jmax (diff, std::abs (buf.getSample (c, i) - in.getSample (c, i)));
            t.set ("mute", 1.0f);
            buf.makeCopyOf (in);
            t.processBlock (buf, midi);
            check (diff == 0.0f && buf.getMagnitude (0, 256) == 0.0f, "tuner: passes the sound through untouched, and Mute silences it");

            // LATHE_TUNER_SHOT=/path.png: the panel with a slightly flat low E going through, to look at.
            if (auto* shotPath = std::getenv ("LATHE_TUNER_SHOT"))
            {
                t.set ("mute", 0.0f);
                auto flat = tone (48000.0, 82.0, 48000 / 4, { 0.5f, 1.0f, 0.8f, 0.6f, 0.5f });
                for (int pos = 0; pos + 256 <= (int) flat.size(); pos += 256)
                {
                    for (int c = 0; c < 2; ++c)
                        for (int i = 0; i < 256; ++i)
                            buf.setSample (c, i, flat[(size_t) (pos + i)]);
                    t.processBlock (buf, midi);
                }
                std::unique_ptr<AudioProcessorEditor> ed (t.createEditor());
                const auto image = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
                File shot (String::fromUTF8 (shotPath));
                shot.deleteFile();
                FileOutputStream out (shot);
                PNGImageFormat().writeImageToStream (image, out);
                std::cout << "    tuner panel drawn to " << shot.getFullPathName() << std::endl;
            }
        }

        // Multi Synth: every model sounds, A4 is 440 Hz at 48 and 44.1 kHz, and a note stops after its release.
        {
            auto slot = load ("multi");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            const int models = d.state.getParameter ("model")->getNumSteps();
            StringArray silent;
            bool allFinite = true;
            for (int m = 0; m < models; ++m)
            {
                d.set ("model", (float) m);
                const auto out = playNote (d, 48000.0, 60, 0.9f, 24000, 12000);
                if (rms (out, 0, 12000) < 0.003)
                    silent.add (d.state.getParameter ("model")->getCurrentValueAsText());
                allFinite = allFinite && finite (out);
            }
            check (silent.isEmpty() && allFinite, "Multi Synth: all " + String (models) + " models make sound"
                                                       + (silent.isEmpty() ? String() : " (silent: " + silent.joinIntoString (", ") + ")"));
            d.setCurrentProgram (0);
            d.set ("model", 3.0f);   // Two-op FM: with no modulation (Timbre 0), a sine
            d.set ("harmonics", 0.5f); d.set ("timbre", 0.0f); d.set ("morph", 0.5f); d.set ("envTimbre", 0.0f); d.set ("colour", 1.0f);
            for (const double rate : { 48000.0, 44100.0 })
            {
                const auto out = playNote (d, rate, 69, 1.0f, (int) rate, (int) (rate * 0.6));
                const double hz = pitchOf (out, (int) (rate * 0.1), (int) (rate * 0.5), rate);
                check (std::abs (hz - 440.0) < 1.5, "Multi Synth: A4 plays at 440 Hz at " + String (rate / 1000.0, 1) + " kHz ("
                                                       + String (hz, 2) + " Hz)");
                double after[4];
                for (int k = 0; k < 4; ++k)
                    after[k] = rms (out, (int) (rate * (0.6 + 0.1 * k)), (int) (rate * (0.7 + 0.1 * k)));
                check (after[3] < 1.0e-3, "...and it's quiet once released at " + String (rate / 1000.0, 1) + " kHz (rms per 100 ms after: "
                           + String (after[0], 4) + " " + String (after[1], 4) + " " + String (after[2], 4) + " " + String (after[3], 4) + ")");
            }
        }

        // Resonator: each model rings, keeps ringing after the key is up, and soft notes are softer.
        {
            auto slot = load ("resonator");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            StringArray dead;
            for (int m = 0; m < 6; ++m)
            {
                d.setCurrentProgram (0);
                d.set ("model", (float) m);
                d.set ("damping", 0.7f);   // the first preset is a short marimba
                const auto out = playNote (d, 44100.0, 57, 1.0f, 44100, 2000);
                // Still ringing a third of a second after the key is up, at a fair share of how it started.
                const auto start = rms (out, 0, 8000), tail = rms (out, 8000, 22000);
                if (tail < 0.002 || tail < start * 0.2 || ! finite (out))
                    dead.add (String (m) + "=" + String (rms (out, 8000, 22000), 4) + "/" + String (rms (out, 0, 8000), 4));
            }
            check (dead.isEmpty(), "Resonator: every model rings on after a short note" + (dead.isEmpty() ? String() : " (not: " + dead.joinIntoString (",") + ")"));
            d.setCurrentProgram (0);
            const auto loud = playNote (d, 48000.0, 57, 1.0f, 24000, 1000);
            const auto soft = playNote (d, 48000.0, 57, 0.15f, 24000, 1000);
            check (rms (soft, 0, 24000) < rms (loud, 0, 24000) * 0.9, "Resonator: a soft note is softer ("
                       + String (rms (soft, 0, 24000), 4) + " vs " + String (rms (loud, 0, 24000), 4) + ")");
        }

        // Grains: wet isn't the dry sound, Freeze keeps playing after the input stops, at any rate and quality.
        {
            auto slot = load ("grains");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            bool ok = true;
            for (const double rate : { 48000.0, 44100.0, 96000.0 })
                for (int q = 0; q < 4; ++q)
                {
                    d.setCurrentProgram (0);
                    d.set ("quality", (float) q);
                    d.set ("mix", 1.0f);
                    d.set ("time", 0.02f);   // grains from just behind what's coming in
                    d.set ("scatter", 0.0f);
                    d.set ("density", 0.8f);
                    d.prepareToPlay (rate, 256);
                    AudioBuffer<float> buffer (2, 256);
                    MidiBuffer midi;
                    std::vector<float> out;
                    const int total = (int) rate * 3;
                    for (int pos = 0; pos < total; pos += 256)
                    {
                        if (pos >= (int) rate * 2)
                            d.set ("freeze", 1.0f);
                        for (int c = 0; c < 2; ++c)
                            for (int i = 0; i < 256; ++i)
                                buffer.setSample (c, i, pos + i < (int) rate * 2 ? 0.3f * std::sin ((float) (pos + i) * 0.03f) : 0.0f);
                        d.processBlock (buffer, midi);
                        for (int i = 0; i < 256; ++i)
                            out.push_back (buffer.getSample (0, i));
                    }
                    d.set ("freeze", 0.0f);
                    const double wet = rms (out, (int) rate, (int) rate * 2), frozen = rms (out, (int) (rate * 2.5), total);
                    if (! finite (out) || wet < 0.01 || frozen < 0.005)
                    {
                        ok = false;
                        std::cout << "    grains at " << rate << " Hz, quality " << q << ": wet " << wet << ", frozen " << frozen << std::endl;
                    }
                }
            check (ok, "Grains: sounds, and Freeze holds the sound after the input stops (every quality, at 44.1, 48 and 96 kHz)");
            check (d.getTailLengthSeconds() >= 5.0, "Grains: says it has a long tail");
        }

        // Random Notes: notes only while playing, in the scale and range, the same each time for a Variation.
        {
            auto slot = load ("randomnotes");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            TestHead head;
            d.setPlayHead (&head);
            struct Played { int note, velocity, at; };
            auto run = [&] (int seconds, std::function<void (int pos, MidiBuffer&)> feed = {})
            {
                std::vector<Played> ons;
                int offs = 0;
                d.prepareToPlay (48000.0, 256);
                AudioBuffer<float> buffer (2, 256);
                head.ppq = 0.0;
                for (int pos = 0; pos < 48000 * seconds; pos += 256)
                {
                    MidiBuffer midi;
                    if (feed)
                        feed (pos, midi);
                    d.processBlock (buffer, midi);
                    for (const auto m : midi)
                    {
                        if (m.getMessage().isNoteOn())
                            ons.push_back ({ m.getMessage().getNoteNumber(), m.getMessage().getVelocity(), pos + m.samplePosition });
                        else if (m.getMessage().isNoteOff())
                            ++offs;
                    }
                    if (head.playing)
                        head.ppq += 256.0 * head.bpm / 60.0 / 48000.0;
                }
                return std::make_pair (ons, offs);
            };
            d.setCurrentProgram (0);
            d.set ("scale", 0.0f);   // major
            d.set ("lowest", 48.0f); // C2
            d.set ("range", 0.0f);   // two octaves
            d.set ("play", 2.0f);    // both
            head.playing = true;
            auto [ons, offs] = run (8);
            bool inKey = true, inRange = true;
            static const std::set<int> major { 0, 2, 4, 5, 7, 9, 11 };
            for (auto& p : ons)
            {
                inKey = inKey && major.count (p.note % 12) > 0;
                inRange = inRange && p.note >= 48 && p.note <= 72;
            }
            check (ons.size() > 20, "Random Notes: plays notes while the song plays (" + String ((int) ons.size()) + " in 8 s)");
            check (inKey && inRange, "Random Notes: every note is in C major, between C2 and C4");
            auto again = run (8);
            bool same = again.first.size() == ons.size();
            for (size_t i = 0; same && i < ons.size(); ++i)
                same = again.first[i].note == ons[i].note && again.first[i].at == ons[i].at;
            check (same, "Random Notes: the same Variation plays the same notes, at the same times");
            d.set ("variation", 2.0f);
            auto other = run (8);
            bool differs = other.first.size() != ons.size();
            for (size_t i = 0; ! differs && i < ons.size(); ++i)
                differs = other.first[i].note != ons[i].note;
            check (differs, "Random Notes: another Variation plays something else");
            d.set ("variation", 1.0f);

            // Stopping: the notes sounding stop, and nothing else is played.
            auto stopped = run (2, [&] (int pos, MidiBuffer&) { head.playing = pos < 48000; });
            bool afterStop = false;
            for (auto& p : stopped.first)
                afterStop = afterStop || p.at >= 48000 + 256;
            check (! afterStop && (int) stopped.first.size() <= stopped.second, "Random Notes: stopping ends every note and plays no more ("
                       + String ((int) stopped.first.size()) + " on, " + String (stopped.second) + " off)");
            head.playing = true;

            // Follow keys: hold D3 and the notes move up to start there.
            d.set ("followKeys", 1.0f);
            auto followed = run (4, [&] (int pos, MidiBuffer& m) { if (pos == 0) m.addEvent (MidiMessage::noteOn (1, 62, 1.0f), 0); });
            bool fromD = ! followed.first.empty();
            for (auto& p : followed.first)
                fromD = fromD && p.note >= 62 && major.count ((p.note - 62 + 12) % 12) > 0;
            check (fromD, "Random Notes: with Follow keys, a held D3 moves the scale to start on D3 (and the key isn't played)");
            d.set ("followKeys", 0.0f);
            d.setPlayHead (nullptr);
        }

        // Mastering: the limiter keeps peaks under the target's ceiling, and it reports its latency.
        {
            auto slot = load ("mastering");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            d.set ("amount", 0.8f);
            std::vector<float> out;
            runDevice (d, 2, out, 0.9f);
            float peak = 0.0f;
            for (auto x : out)
                peak = jmax (peak, std::abs (x));
            check (d.getLatencySamples() > 0, "mastering: reports the limiter's look-ahead (" + String (d.getLatencySamples()) + " samples)");
            check (peak <= Decibels::decibelsToGain (-0.9f), "mastering: peaks stay under the -1 dBTP ceiling (" + String (Decibels::gainToDecibels (peak), 2) + " dB)");
        }

        // Instruments: play notes, read what comes out.
        auto play = [] (Device& d, std::vector<std::tuple<int, int, int, float>> events, int samples)   // at, note, on (1) / off (0), velocity
        {
            constexpr int block = 256;
            d.prepareToPlay (48000.0, block);
            AudioBuffer<float> buffer (2, block);
            std::vector<float> out;
            for (int pos = 0; pos < samples; pos += block)
            {
                MidiBuffer midi;
                for (auto& [at, note, on, vel] : events)
                    if (at >= pos && at < pos + block)
                        midi.addEvent (on ? MidiMessage::noteOn (1, note, vel) : MidiMessage::noteOff (1, note), at - pos);
                d.processBlock (buffer, midi);
                for (int i = 0; i < block; ++i)
                    out.push_back (buffer.getSample (0, i));
            }
            return out;
        };
        auto crossingsHz = [] (const std::vector<float>& v, int from, int to)
        {
            int crossings = 0;
            for (int i = from + 1; i < to; ++i)
                if ((v[(size_t) i - 1] < 0.0f) != (v[(size_t) i] < 0.0f))
                    ++crossings;
            return crossings * 0.5 * 48000.0 / (to - from);
        };

        {
            auto slot = load ("bass");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            check (d.acceptsMidi() && slot->description.isInstrument, "bass: an instrument that takes notes");
            d.set ("wave", 2); d.set ("sub", 0.0f); d.set ("detune", 0.0f); d.set ("drive", 0.0f);
            d.set ("cutoff", 12000.0f); d.set ("envAmount", 0.0f); d.set ("glide", 0.0f); d.set ("sustain", 1.0f);
            auto out = play (d, { { 0, 45, 1, 0.8f } }, 48000);
            const double hz = crossingsHz (out, 4800, 48000);
            check (std::abs (hz - 110.0) < 2.0, "bass: A2 plays at 110 Hz (" + String (hz, 1) + " Hz)");

            d.set ("glide", 200.0f);
            out = play (d, { { 0, 45, 1, 0.8f }, { 24000, 57, 1, 0.8f } }, 72000);
            const double during = crossingsHz (out, 24000 + 2400, 24000 + 7200), after = crossingsHz (out, 60000, 72000);
            check (during > 120.0 && during < 210.0 && std::abs (after - 220.0) < 4.0,
                   "bass: glide slides up an octave (" + String (during, 0) + " Hz on the way, " + String (after, 1) + " Hz after)");

            d.set ("glide", 0.0f);
            d.set ("release", 50.0f);
            out = play (d, { { 0, 45, 1, 0.8f }, { 12000, 45, 0, 0.0f } }, 48000);
            check (rms (out, 2000, 12000) > 0.05 && rms (out, 24000, 48000) < 1.0e-4, "bass: a note stops after its release");
        }

        {
            auto slot = load ("poly");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            d.setCurrentProgram (0);
            auto out = play (d, { { 0, 60, 1, 0.8f }, { 0, 64, 1, 0.8f }, { 0, 67, 1, 0.8f }, { 0, 72, 1, 0.8f } }, 48000);
            check (finite (out) && rms (out, 24000, 48000) > 0.02, "poly: a chord rings (rms " + String (rms (out, 24000, 48000), 3) + ")");

            d.setCurrentProgram (3);   // Pluck: no sustain, 400 ms release
            std::vector<std::tuple<int, int, int, float>> many;
            for (int k = 0; k < 12; ++k)
                many.push_back ({ k * 100, 48 + k * 2, 1, 0.7f });   // more notes than voices
            for (int k = 0; k < 12; ++k)
                many.push_back ({ 24000, 48 + k * 2, 0, 0.0f });
            out = play (d, many, 4 * 48000);
            check (finite (out) && rms (out, 0, 12000) > 0.01 && rms (out, 3 * 48000, 4 * 48000) < 1.0e-4,
                   "poly: twelve notes on eight voices play, then die away");
        }

        {
            // The chorus delay line: every read stays inside the line. The old float wrap turned a
            // position a hair below 0 into exactly `size` (one past the end), which read stray
            // memory: random full-scale bursts on one channel.
            constexpr int size = 2400;
            std::vector<float> line ((size_t) size + 1);
            for (int i = 0; i < size; ++i)
                line[(size_t) i] = (float) i;
            line[(size_t) size] = 1.0e9f;   // one past the end: must never be read
            int bad = 0;
            for (int w = 0; w < size; ++w)
                for (float base : { 0.0f, 1.0f, 384.0f, 575.0f, 768.0f })
                    for (float eps : { 0.0f, 1.0e-7f, 1.0e-5f, 0.25f, 0.9999f })
                    {
                        const float d = (float) w + base + eps;   // lands just past a wrap, among others
                        const float got = synth::readDelay (line.data(), size, w, std::fmod (d, (float) size));
                        if (! std::isfinite (got) || got < 0.0f || got > (float) size)
                            ++bad;
                    }
            check (bad == 0, "poly chorus: reading the delay line never goes past its end (" + String (bad) + " bad reads)");
            line.resize ((size_t) size);
            const float half = synth::readDelay (line.data(), size, 10, 2.5f);
            check (std::abs (half - 7.5f) < 1.0e-4f && std::abs (synth::readDelay (line.data(), size, 1, 3.0f) - 2398.0f) < 1.0e-3f,
                   "poly chorus: reads between samples and wraps round the start (" + String (half, 3) + ")");
        }

        {
            auto slot = load ("drums");
            auto& d = dynamic_cast<Device&> (*slot->instance);
            const int notes[] { 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 56, 57, 59 };
            StringArray silent;
            for (int note : notes)
            {
                auto out = play (d, { { 0, note, 1, 1.0f } }, 12000);
                if (! finite (out) || rms (out, 0, 12000) < 0.005)
                    silent.add (String (note));
            }
            check (silent.isEmpty(), "drums: every General MIDI drum note it knows makes a sound" + (silent.isEmpty() ? String() : " (silent: " + silent.joinIntoString (", ") + ")"));
            check (rms (play (d, { { 0, 60, 1, 1.0f } }, 12000), 0, 12000) < 1.0e-6, "drums: other notes are silent");

            // No drum may come out far hotter than the rest (the rim once peaked at +14 dBFS).
            auto peakOf = [] (const std::vector<float>& v) { float p = 0.0f; for (auto x : v) p = jmax (p, std::abs (x)); return p; };
            StringArray hot;
            for (int kit = 0; kit < 4; ++kit)
            {
                d.set ("kit", (float) kit);
                for (int note : notes)
                    if (const float pk = peakOf (play (d, { { 0, note, 1, 1.0f } }, 12000)); pk > 1.0f)
                        hot.add ("kit " + String (kit + 1) + " note " + String (note) + " " + String (pk, 2));
            }
            d.set ("kit", 0.0f);
            check (hot.isEmpty(), "drums: every voice of every kit peaks under 0 dBFS at full velocity" + (hot.isEmpty() ? String() : " (" + hot.joinIntoString (", ") + ")"));
            const float loud = peakOf (play (d, { { 0, 37, 1, 1.0f } }, 12000));
            const float soft = peakOf (play (d, { { 0, 37, 1, 32.0f / 127.0f } }, 12000));
            check (soft < loud * 0.25f, "drums: velocity 32 is at least 12 dB under 127 (" + String (Decibels::gainToDecibels (soft / loud), 1) + " dB)");

            const auto open = play (d, { { 0, 46, 1, 1.0f } }, 24000);
            const auto choked = play (d, { { 0, 46, 1, 1.0f }, { 2400, 42, 1, 0.01f } }, 24000);
            check (rms (choked, 9600, 24000) < 0.25 * rms (open, 9600, 24000), "drums: a closed hat chokes the open hat");

            auto kickTail = [&] (int kit)
            {
                d.set ("kit", (float) kit);
                d.modeChosen (kit);
                return rms (play (d, { { 0, 36, 1, 1.0f } }, 48000), 14400, 38400);
            };
            const double k909 = kickTail (0), k808 = kickTail (1), k606 = kickTail (2);
            check (k808 > 2.0 * k909 && k909 > k606, "drums: the 808's kick booms longest, the 606's is shortest ("
                   + String (k808, 3) + ", " + String (k909, 3) + ", " + String (k606, 3) + ")");
            check (d.getProgramName (0) == "Simple 909" && d.getProgramName (1) == "Simple 808", "drums: the kits are named Simple 909, Simple 808...");
        }

        // On a return, Lathe's effects start fully wet.
        {
            auto slot = load ("reverb");
            startOnReturn (*slot->instance);
            check (dynamic_cast<Device&> (*slot->instance).get ("mix") == 1.0f, "an effect put on a return starts at Mix 100%");
        }

        // A project keeps them, settings and all.
        {
            Edit ep;
            auto tr = ep.addTrack (TrackKind::audio, "Vox");
            auto slot = load ("delay");
            dynamic_cast<Device&> (*slot->instance).set ("repeats", 0.77f);
            tr->plugins.push_back (slot);
            const auto saved = ep.toVar (false);
            Edit back;
            back.loadFrom (saved, dir, [&] (const PluginDescription& d, const MemoryBlock& s, bool)
            {
                String error;
                return engine.makeSlot (d, s, error);
            });
            std::shared_ptr<Track> t2;
            for (auto& x : back.tracks)
                if (x->name == "Vox")
                    t2 = x;
            check (t2 != nullptr && t2->plugins.size() == 1 && t2->plugins[0]->instance != nullptr
                   && std::abs (dynamic_cast<Device&> (*t2->plugins[0]->instance).get ("repeats") - 0.77f) < 0.001f,
                   "a saved project loads its built-in delay back with its settings");
        }

        // The plug-in menu lists them first, and the host lists them with everything else.
        std::vector<PluginDescription> menuItems;
        host.buildMenu (false, menuItems);
        check (menuItems.size() >= 5 && devices::isBuiltIn (menuItems.front()), "the add-plug-in menu has Lathe's own first");
        check (host.allTypes().size() == (int) all().size() + host.known.getNumTypes(), "allTypes is the built-ins plus the scanned plug-ins");
    }

    std::cout << "The welcome song" << std::endl;
    {
        // A new install opens it: every device in it must be one of Lathe's own (nothing to
        // install), and it must play loud enough to hear and never clip.
        const auto projects = dir.getChildFile ("Welcome projects");
        File song;
        check (welcome::write (projects, song).wasOk() && song.existsAsFile(), "the welcome song is written to the projects folder");
        check (song == projects.getChildFile ("Welcome to Lathe").getChildFile ("Welcome to Lathe.lathe"), "as Welcome to Lathe/Welcome to Lathe.lathe");
        song.appendText (" ");   // changed by its owner
        File again;
        welcome::write (projects, again);
        check (again == song && song.loadFileAsString().endsWithChar (' '), "writing it again opens the copy already there, untouched");

        Edit w;
        w.projectFile = song;
        w.workDir = song.getParentDirectory();
        StringArray foreign;
        const auto loaded = w.loadFrom (JSON::parse (song), w.workDir, [&] (const PluginDescription& d, const MemoryBlock& s, bool)
        {
            if (! devices::isBuiltIn (d))
                foreign.add (d.name);
            String error;
            return engine.makeSlot (d, s, error);
        });
        int devicesUp = 0, devicesAll = 0;
        auto count = [&] (const Track& tr)
        {
            for (auto& slot : tr.plugins)
            {
                ++devicesAll;
                devicesUp += slot->instance != nullptr ? 1 : 0;
            }
        };
        for (auto& tr : w.tracks)  count (*tr);
        for (auto& tr : w.buses)   count (*tr);
        count (*w.master);
        check (loaded.wasOk() && foreign.isEmpty() && devicesAll >= 5 && devicesUp == devicesAll,
               "the welcome song uses only built-in devices, and they all load (" + String (devicesUp) + " of " + String (devicesAll)
                 + (foreign.isEmpty() ? String() : "; not built in: " + foreign.joinIntoString (", ")) + ")");

        Engine eng (host, pool, props);
        eng.setEdit (&w);
        FakeDevice dev (2, 2, 0, 0);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();
        Engine::ExportSettings s;
        s.mix = true;
        s.stems = false;
        s.startBeat = 0.0;
        s.endBeat = 32.0;
        s.tailSeconds = 1.0;
        s.bitDepth = 32;
        s.folder = dir.getChildFile ("Welcome mix");
        s.baseName = "Welcome";
        StringArray files;
        eng.exportAudio (s, [] (double) { return true; }, files);
        float peak = 0.0f;
        if (files.size() == 1)
        {
            AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> r (fm.createReaderFor (File (files[0])));
            if (r != nullptr)
            {
                AudioBuffer<float> b (2, (int) r->lengthInSamples);
                r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
                peak = b.getMagnitude (0, 0, b.getNumSamples());
            }
        }
        check (peak > 0.1f && peak <= 1.0f, "the welcome song's first 8 bars are audible and don't clip (peak " + String (peak, 3) + ")");
        eng.audioDeviceStopped();
        eng.setEdit (nullptr);
    }

    std::cout << "Out-of-process plug-in scanning" << std::endl;
    if (auto fixtures = File (SystemStats::getEnvironmentVariable ("LATHE_TEST_VST3_DIR", {})); fixtures.isDirectory())
    {
        // Needs a working "GainFixture", a VST3 whose name starts with "Crash" (crashes
        // while loading or unloading, like VCV Rack) and one starting "Hang" (never returns).
        // The build makes these when LATHE_BUILD_TESTS is on (build/test-vst3).
        auto scanDir = dir.getChildFile ("scan");
        scanDir.createDirectory();
        PropertiesFile scanProps (scanDir.getChildFile ("scan.settings"), opts);
        PluginHost scanHost (scanProps);
        scanHost.scanTimeoutMs = 3000;
        scanHost.setExtraFolders ({ fixtures.getFullPathName() });
        check (PluginHost::getScannerExecutable().existsAsFile(), "LatheScanner sits next to the executable");

        bool finished = false;
        scanHost.onScanFinished = [&] { finished = true; };
        scanHost.startScan (true);

        // The message thread must stay responsive the whole time. A shared CI machine can stop
        // everything for seconds, which isn't Lathe freezing: a second thread times those pauses,
        // and they don't count. A real freeze holds up only the message thread.
        std::atomic<bool> watching { true };
        std::atomic<double> machinePaused { 0.0 };   // ms, in all
        std::thread watcher ([&]
        {
            auto last = Time::getMillisecondCounterHiRes();
            while (watching)
            {
                Thread::sleep (5);
                const auto now = Time::getMillisecondCounterHiRes();
                if (now - last > 100.0)
                    machinePaused = machinePaused + (now - last);
                last = now;
            }
        });

        double longestStall = 0.0;
        String stalledAt;
        const auto start = Time::getMillisecondCounterHiRes();
        while (! finished && Time::getMillisecondCounterHiRes() - start < 60000)
        {
            const auto before = Time::getMillisecondCounterHiRes();
            const auto pausedBefore = machinePaused.load();
            const auto during = scanHost.getScanStatus();   // the UI asks too
            MessageManager::getInstance()->runDispatchLoopUntil (10);
            auto stall = Time::getMillisecondCounterHiRes() - before;
            if (stall > 500.0)
            {
                Thread::sleep (50);   // let the watcher add up a pause that has just ended
                const auto paused = machinePaused.load() - pausedBefore;
                std::cout << "  (held up " << roundToInt (stall) << " ms, the whole machine for " << roundToInt (paused)
                          << " ms of it: " << during << ")" << std::endl;
                stall -= paused;
            }
            if (stall > longestStall)
            {
                longestStall = stall;
                stalledAt = during;
            }
        }
        watching = false;
        watcher.join();

        check (finished, "scan finished (" + String ((Time::getMillisecondCounterHiRes() - start) / 1000.0, 1) + " s)");
        // A real freeze (a plug-in scanned inside Lathe) lasts seconds: the hang fixture never
        // returns. A busy CI machine can hold one thread up for a few hundred ms, so allow 1 s.
        check (longestStall < 1000.0, "UI never froze during the scan (longest stall " + String (roundToInt (longestStall)) + " ms, "
                                          + (stalledAt.isNotEmpty() ? stalledAt : String ("after the scan")) + ")");

        bool gainFound = false;
        for (auto& d : scanHost.known.getTypes())
            gainFound = gainFound || d.name == "GainFixture";
        check (gainFound, "the working plug-in was found");

        const auto skipped = scanHost.getSkippedPlugins().joinIntoString (", ");
        bool crashSkipped = false, hangSkipped = false;
        for (auto& s2 : scanHost.getSkippedPlugins())
        {
            crashSkipped = crashSkipped || (s2.startsWith ("Crash") && s2.contains ("(crashed while being scanned)"));
            hangSkipped = hangSkipped || (s2.startsWith ("Hang") && s2.contains ("(stopped responding"));
        }
        check (crashSkipped, "the crashing plug-in was skipped: " + skipped);
        check (hangSkipped, "the hanging plug-in was skipped");

        // Skipped plug-ins stay skipped next time, and the next scan is quick.
        finished = false;
        const auto again = Time::getMillisecondCounterHiRes();
        scanHost.startScan (false);
        while (! finished && Time::getMillisecondCounterHiRes() - again < 30000)
            MessageManager::getInstance()->runDispatchLoopUntil (10);
        check (finished && Time::getMillisecondCounterHiRes() - again < 2000, "a second scan skips them straight away");

        // And the plug-in that scanned fine actually runs.
        if (gainFound)
        {
            Engine scanEngine (scanHost, pool, scanProps);
            FakeDevice dev (2, 2, 0, 0);
            scanEngine.audioDeviceAboutToStart (&dev);
            PluginDescription gainDesc;
            for (auto& d : scanHost.known.getTypes())
                if (d.name == "GainFixture")
                    gainDesc = d;
            String error;
            auto slot = scanEngine.makeSlot (gainDesc, {}, error);
            check (slot->instance != nullptr, "the scanned plug-in loads in Lathe " + error);
            if (slot->instance != nullptr)
            {
                AudioBuffer<float> buf (2, 256);
                buf.clear();
                buf.setSample (0, 10, 0.5f);
                MidiBuffer midi;
                slot->instance->processBlock (buf, midi);
                check (buf.getMagnitude (0, 0, 256) > 0.0f, "and processes audio");
            }
        }

        // --- "Run separately": a plug-in in its own process (LatheHost)
        std::cout << "Plug-ins run separately" << std::endl;
        PluginDescription flaky;
        for (auto& d : scanHost.known.getTypes())
            if (d.name == "FlakyFixture")
                flaky = d;
        check (RemotePluginInstance::hostExecutable().existsAsFile(), "LatheHost sits next to the executable");
        if (flaky.name.isNotEmpty() && RemotePluginInstance::hostExecutable().existsAsFile())
        {
            auto ones = [] { AudioBuffer<float> b (2, 256); for (int ch = 0; ch < 2; ++ch) FloatVectorOperations::fill (b.getWritePointer (ch), 1.0f, 256); return b; };
            String error;
            const auto started = Time::getMillisecondCounterHiRes();
            auto remote = RemotePluginInstance::create (flaky, 48000.0, 256, {}, error);
            check (remote != nullptr, "it starts in its own process (" + String (roundToInt (Time::getMillisecondCounterHiRes() - started)) + " ms) " + error);
            if (remote != nullptr)
            {
                remote->prepareToPlay (48000.0, 256);
                auto buf = ones();
                MidiBuffer midi;
                remote->processBlock (buf, midi);
                check (std::abs (buf.getSample (0, 100) - 0.5f) < 1.0e-6f && std::abs (buf.getSample (1, 255) - 0.5f) < 1.0e-6f,
                       "audio goes through it (its gain: 0.5, got " + String (buf.getSample (0, 100)) + ")");
                const auto params = remote->getParameters();
                StringArray names;
                for (auto* p : params) names.add (p->getName (32));
                check (params.size() >= 2 && params[0]->getName (32) == "Gain" && (params[1]->isBoolean() || params[1]->getNumSteps() == 2)
                           && params[0]->getCurrentValueAsText().isNotEmpty(),
                       "its settings are there, with names and text (" + names.joinIntoString (", ") + "; " + (params.size() > 0 ? params[0]->getCurrentValueAsText() : String()) + ")");
                params[0]->setValueNotifyingHost (0.25f);
                MemoryBlock state;
                remote->getStateInformation (state);   // (in order after the change)
                buf = ones();
                remote->processBlock (buf, midi);
                check (std::abs (buf.getSample (0, 10) - 0.25f) < 1.0e-6f && state.getSize() > 0,
                       "a setting changed from Lathe reaches it, and its state comes back (got " + String (buf.getSample (0, 10)) + ", state " + String ((int) state.getSize()) + " bytes)");

                {
                    auto second = RemotePluginInstance::create (flaky, 48000.0, 256, state, error);
                    check (second != nullptr && std::abs (second->getParameters()[0]->getValue() - 0.25f) < 1.0e-6f,
                           "a new one starts with the saved state");
                }

                // Now it crashes. Lathe (this test) carries on.
                bool told = false;
                remote->onStopped = [&] { told = true; };
                params[1]->setValueNotifyingHost (1.0f);
                MemoryBlock ignore;
                remote->getStateInformation (ignore);
                const auto crashAt = Time::getMillisecondCounterHiRes();
                float through = 0.0f;
                while (! told && Time::getMillisecondCounterHiRes() - crashAt < 10000)
                {
                    buf = ones();
                    remote->processBlock (buf, midi);
                    through = buf.getSample (0, 0);
                    MessageManager::getInstance()->runDispatchLoopUntil (5);
                }
                check (told && remote->hasStopped(), "it crashed, Lathe didn't, and Lathe was told ("
                           + String (roundToInt (Time::getMillisecondCounterHiRes() - crashAt)) + " ms)");
                buf = ones();
                remote->processBlock (buf, midi);
                check (std::abs (buf.getSample (0, 0) - 1.0f) < 1.0e-6f && std::abs (through - 1.0f) < 1.0e-6f,
                       "after that the effect lets the sound through untouched");
                MemoryBlock kept;
                remote->getStateInformation (kept);
                check (kept == state, "its last settings are kept for saving");

                check (remote->restart (error) && ! remote->hasStopped(), "Restart brings it back " + error);
                buf = ones();
                remote->processBlock (buf, midi);
                check (std::abs (buf.getSample (0, 10) - 0.25f) < 1.0e-6f && ! params[1]->getValue(),
                       "with its settings (got " + String (buf.getSample (0, 10)) + ")");
            }

            // Through the engine: a slot that runs separately, saved and loaded as such.
            Engine sepEngine (scanHost, pool, scanProps);
            FakeDevice sepDev (2, 2, 0, 0);
            sepEngine.audioDeviceAboutToStart (&sepDev);
            String why;
            auto slot = sepEngine.makeSlot (flaky, {}, why, true);
            check (slot->separate && dynamic_cast<RemotePluginInstance*> (slot->instance.get()) != nullptr, "makeSlot runs it separately " + why);
            Edit se;
            auto st = se.addTrack (TrackKind::audio, "Bass");
            st->plugins.push_back (slot);
            const auto saved = se.toVar (false);
            check ((bool) saved["tracks"][0]["plugins"][0]["separate"], "the project remembers it runs separately");
            bool askedSeparate = false;
            Edit back;
            back.loadFrom (saved, File(), [&] (const PluginDescription&, const MemoryBlock&, bool sep) { askedSeparate = sep; return std::make_shared<PluginSlot>(); });
            check (askedSeparate, "and loads it that way");
            auto inside = sepEngine.remakeSlot (*slot, false, why);
            check (! inside->separate && inside->instance != nullptr && dynamic_cast<RemotePluginInstance*> (inside->instance.get()) == nullptr,
                   "turning it off loads it inside Lathe, settings and all");
            sepEngine.audioDeviceStopped();
        }
    }
    else
    {
        std::cout << "  (skipped: set LATHE_TEST_VST3_DIR to a folder of test VST3s)" << std::endl;
    }

    std::cout << "Cue (monitor) mixes" << std::endl;
    {
        // A mono "hi-hat" input monitored live: DC at 0.5 on input 1.
        Edit e;
        e.sampleRate = 48000.0;
        auto hat = e.addTrack (TrackKind::audio, "Hats");
        hat->input = { 0, false };
        hat->monitor = (int) Monitor::in;
        hat->pan = 1.0f;   // main mix: hard right

        auto cue = e.addCue ("In-ears", 2);
        check (cue->channel.load() == 2 && e.cueLevel (*cue, *hat)->pan.load() == 1.0f, "a new cue mix starts as a copy of the main mix");
        e.cueLevel (*cue, *hat)->pan = -1.0f;   // in-ears: hard left

        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 4, 0, 0);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();

        AudioBuffer<float> ins (2, 256), outs (4, 256);
        auto run = [&] (int blocks)
        {
            for (int b = 0; b < blocks; ++b)
            {
                ins.clear();
                FloatVectorOperations::fill (ins.getWritePointer (0), 0.5f, 256);
                eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 4, 256, {});
            }
        };
        auto level = [&] (int ch) { return outs.getSample (ch, 255); };
        auto near = [] (float a, float b) { return std::abs (a - b) < 0.01f; };

        run (4);
        check (near (level (0), 0.0f) && near (level (1), 0.5f), "main mix: hats on the right (L " + String (level (0)) + ", R " + String (level (1)) + ")");
        check (near (level (2), 0.5f) && near (level (3), 0.0f), "in-ears on outputs 3/4: hats on the left (L " + String (level (2)) + ", R " + String (level (3)) + ")");

        hat->volumeDb = kSilenceDb;
        run (4);
        check (near (level (1), 0.0f) && near (level (2), 0.5f), "main fader down doesn't touch the cue mix");
        hat->volumeDb = 0.0f;

        e.cueLevel (*cue, *hat)->levelDb = -6.0206f;
        run (4);
        check (near (level (2), 0.25f) && near (level (1), 0.5f), "cue level -6 dB halves the in-ears only (got " + String (level (2)) + ")");

        e.cueLevel (*cue, *hat)->mute = true;
        run (4);
        check (near (level (2), 0.0f) && near (level (1), 0.5f), "cue mute silences the in-ears only");
        e.cueLevel (*cue, *hat)->mute = false;
        e.cueLevel (*cue, *hat)->levelDb = 0.0f;

        cue->volumeDb = -6.0206f;
        run (4);
        check (near (level (2), 0.25f), "cue master volume (got " + String (level (2)) + ")");
        cue->volumeDb = 0.0f;

        // A return is heard in the cue at its own cue level, fed by the main send.
        auto verb = e.addTrack (TrackKind::bus, "Verb");
        hat->getSend (verb->id, true)->levelDb = 0.0f;   // post-fader: carries the main pan, so centre it
        hat->pan = 0.0f;
        eng.rebuild();
        e.cueLevel (*cue, *hat)->levelDb = kSilenceDb;
        run (4);
        check (near (level (2), 0.5f) && near (level (3), 0.5f), "return comes through the cue mix (L " + String (level (2)) + ", R " + String (level (3)) + ")");
        e.cueLevel (*cue, *verb)->levelDb = kSilenceDb;
        run (4);
        check (near (level (2), 0.0f), "and follows its own cue level");
        e.cueLevel (*cue, *hat)->levelDb = 0.0f;

        // Click only in the in-ears.
        hat->monitor = (int) Monitor::off;
        e.clickInMain = false;
        eng.metronomeOn = true;
        eng.play();
        float mainPeak = 0.0f, cuePeak = 0.0f;
        for (int b = 0; b < 8; ++b)
        {
            ins.clear();
            eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 4, 256, {});
            mainPeak = jmax (mainPeak, outs.getMagnitude (0, 0, 256), outs.getMagnitude (1, 0, 256));
            cuePeak = jmax (cuePeak, outs.getMagnitude (2, 0, 256));
        }
        eng.stop();
        eng.metronomeOn = false;
        check (mainPeak == 0.0f && cuePeak > 0.1f, "click in the in-ears but not the main outputs (main " + String (mainPeak) + ", cue " + String (cuePeak) + ")");

        // Save and load.
        Edit loaded;
        loaded.loadFrom (JSON::parse (JSON::toString (e.toVar (true))), File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
        auto lc = loaded.cues.empty() ? nullptr : loaded.cues[0];
        auto lhat = loaded.tracks.empty() ? nullptr : loaded.tracks[0];
        check (lc != nullptr && lhat != nullptr && lc->name == "In-ears" && lc->channel.load() == 2
                 && loaded.cueLevel (*lc, *lhat)->pan.load() == -1.0f && ! loaded.clickInMain.load(),
               "cue mixes survive a template save and load");
        eng.setEdit (nullptr);
    }

    std::cout << "Channel EQ" << std::endl;
    {
        ChannelEq eq;
        check (eq.isFlat() && std::abs (eq.responseDb (1000.0, 48000.0)) < 0.01f, "new EQ is flat");

        eq.bands[2].freq = 1000.0f;
        eq.bands[2].gainDb = 6.0f;
        check (std::abs (eq.responseDb (1000.0, 48000.0) - 6.0f) < 0.05f, "bell +6 dB at its centre (got " + String (eq.responseDb (1000.0, 48000.0)) + ")");

        // The processor matches the drawn curve: a 1 kHz sine comes out 6 dB louder.
        EqProcessor proc;
        AudioBuffer<float> sine (2, 48000);
        for (int i = 0; i < 48000; ++i)
            for (int ch = 0; ch < 2; ++ch)
                sine.setSample (ch, i, 0.25f * (float) std::sin (MathConstants<double>::twoPi * 1000.0 * i / 48000.0));
        for (int start = 0; start < 48000; start += 256)
        {
            AudioBuffer<float> view (sine.getArrayOfWritePointers(), 2, start, jmin (256, 48000 - start));
            proc.process (eq, view, view.getNumSamples(), 48000.0);
        }
        const float gain = sine.getMagnitude (0, 24000, 24000) / 0.25f;
        check (std::abs (Decibels::gainToDecibels (gain) - 6.0f) < 0.1f, "processed sine is +6 dB (got " + String (Decibels::gainToDecibels (gain), 2) + ")");

        eq.bands[0].on = true;
        eq.bands[0].freq = 100.0f;
        check (eq.responseDb (25.0, 48000.0) < -40.0f && std::abs (eq.responseDb (100.0, 48000.0) + 3.0f) < 0.2f,
               "low cut: 24 dB/oct, -3 dB at its frequency");

        eq.enabled = false;
        check (eq.responseDb (25.0, 48000.0) == 0.0f, "switching the EQ off makes it flat");
        eq.enabled = true;

        ChannelEq copy;
        copy.fromVar (eq.toVar());
        check (copy.bands[0].on.load() && copy.bands[2].gainDb.load() == 6.0f && copy.bands[0].freq.load() == 100.0f, "EQ settings save and load");

        // In the engine: a low cut removes DC from a monitored input.
        Edit e;
        auto t = e.addTrack (TrackKind::audio, "Bass");
        t->input = { 0, false };
        t->monitor = (int) Monitor::in;
        t->eq.bands[0].on = true;
        t->eq.bands[0].freq = 100.0f;
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();
        AudioBuffer<float> ins (2, 256), outs (2, 256);
        for (int b = 0; b < 200; ++b)
        {
            ins.clear();
            FloatVectorOperations::fill (ins.getWritePointer (0), 0.5f, 256);
            eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {});
        }
        check (outs.getMagnitude (0, 0, 256) < 0.001f, "track EQ runs in the engine (DC removed, got " + String (outs.getMagnitude (0, 0, 256)) + ")");
        eng.setEdit (nullptr);
    }

    std::cout << "Lathe Patcher" << std::endl;
    {
        namespace up = lathe::updater;
        check (up::compareVersions ("v0.10.0", "0.9.2") > 0 && up::compareVersions ("0.2.0", "v0.2.0") == 0
                 && up::compareVersions ("0.2.0", "0.2.1") < 0
                 && up::compareVersions ("v0.12.10", "0.12.9") > 0, "version comparison (0.12.10 is newer than 0.12.9)");

        const auto json = JSON::parse (R"({"tag_name":"v0.3.0","body":"What's new","html_url":"https://example/release",
            "assets":[{"name":"Lathe-0.3.0-Windows.zip","browser_download_url":"https://example/w","size":10,"digest":"sha256:ABCD"},
                      {"name":"Lathe-0.3.0-macOS.zip","browser_download_url":"https://example/m","size":11},
                      {"name":"Lathe-0.3.0-Linux.tar.gz","browser_download_url":"https://example/l","size":12}]})");
        up::Release r;
        check (up::parseRelease (json, "macOS", r).wasOk() && r.assetUrl == "https://example/m" && r.version == "0.3.0" && r.notes == "What's new",
               "picks the macOS build from a release");
        check (up::parseRelease (json, "Windows", r).wasOk() && r.assetSize == 10 && r.sha256 == "abcd", "picks the Windows build, with its checksum");
        check (up::parseRelease (json, "Linux", r).wasOk() && r.assetName == "Lathe-0.3.0-Linux.tar.gz", "picks the Linux build");
        check (up::parseRelease (JSON::parse (R"({"tag_name":"v0.3.0","assets":[]})"), "Linux", r).failed(), "a release without a build for this platform is refused");

       #if JUCE_WINDOWS
        const String exeName = "Lathe.exe", scannerName = "LatheScanner.exe";
       #else
        const String exeName = "Lathe", scannerName = "LatheScanner";
       #endif

        // An installed copy, with a file of the user's that must survive.
        const auto root = dir.getChildFile ("patcher");
        const auto installDir = root.getChildFile ("Lathe");
        installDir.createDirectory();
        installDir.getChildFile (exeName).replaceWithText ("old");
        installDir.getChildFile (scannerName).replaceWithText ("old");
        installDir.getChildFile ("README.md").replaceWithText ("old");
        installDir.getChildFile ("my notes.txt").replaceWithText ("mine");
        check (up::isInstall (installDir, up::Layout::folder), "recognises a Lathe folder");

        // The release archive, packed like CI does.
        const auto build = root.getChildFile ("build").getChildFile ("Lathe-0.3.0-" + up::platformTag());
        build.createDirectory();
        for (auto name : { exeName, scannerName, String ("README.md"), String ("LICENSE") })
            build.getChildFile (name).replaceWithText ("new");
        build.getChildFile (exeName).setExecutePermission (true);
        const auto archive = root.getChildFile ("Lathe-0.3.0.tar.gz");
        {
            ChildProcess tar;
            tar.start (StringArray { "tar", "-czf", archive.getFullPathName(), "-C", build.getParentDirectory().getFullPathName(), build.getFileName() });
            tar.waitForProcessToFinish (30000);
        }

        up::Release fake;
        fake.assetSize = archive.getSize();
        fake.sha256 = SHA256 (archive).toHexString();
        check (archive.existsAsFile() && up::verify (fake, archive).wasOk(), "a good download passes size and checksum");
        auto corrupt = fake;
        corrupt.sha256 = String::repeatedString ("0", 64);
        check (up::verify (corrupt, archive).failed(), "a corrupted download is refused");

        const auto staging = up::stagingDirFor (installDir, up::Layout::folder);
        const auto unpacked = staging.getChildFile ("unpacked");
        check (up::unpack (archive, unpacked).wasOk(), "unpacks the release");

        // A download without Lathe in it changes nothing.
        const auto empty = staging.getChildFile ("empty");
        empty.getChildFile ("Lathe-0.3.0").createDirectory();
        check (up::install (empty, installDir, up::Layout::folder).failed()
                 && installDir.getChildFile (exeName).loadFileAsString() == "old", "a broken download leaves the install alone");

        check (up::install (unpacked, installDir, up::Layout::folder).wasOk(), "installs into the folder");
        check (installDir.getChildFile (exeName).loadFileAsString() == "new" && installDir.getChildFile (scannerName).loadFileAsString() == "new"
                 && installDir.getChildFile ("LICENSE").existsAsFile(), "every file in the release is replaced or added");
        check (installDir.getChildFile ("my notes.txt").loadFileAsString() == "mine", "files that aren't in the release are left alone");
       #if ! JUCE_WINDOWS
        check (access (installDir.getChildFile (exeName).getFullPathName().toRawUTF8(), X_OK) == 0, "the new Lathe keeps its execute permission");
       #endif
        check (installDir.findChildFiles (File::findFiles, false, "*.old").isEmpty(), "replaced files are cleaned up");

        // A file still "in use" from last time is cleaned up on the next run.
        installDir.getChildFile (exeName + ".old").replaceWithText ("stale");
        up::cleanUpOldFiles (installDir, up::Layout::folder);
        check (! installDir.getChildFile (exeName + ".old").exists(), "leftover .old files are removed later");
        staging.deleteRecursively();

        // macOS layout: Lathe.app replaced whole, wherever it lives.
        const auto apps = root.getChildFile ("Applications");
        const auto app = apps.getChildFile ("Lathe.app");
        app.getChildFile ("Contents/MacOS").createDirectory();
        app.getChildFile ("Contents/MacOS/Lathe").replaceWithText ("old");
        app.getChildFile ("Contents/Helpers/LathePatcher.app").createDirectory();
        const auto newApp = root.getChildFile ("mac-unpacked/Lathe-0.3.0-macOS/Lathe.app");
        newApp.getChildFile ("Contents/MacOS").createDirectory();
        newApp.getChildFile ("Contents/MacOS/Lathe").replaceWithText ("new");
        check (up::install (root.getChildFile ("mac-unpacked"), app, up::Layout::bundle).wasOk()
                 && app.getChildFile ("Contents/MacOS/Lathe").loadFileAsString() == "new"
                 && ! app.getChildFile ("Contents/Helpers").exists()
                 && ! apps.getChildFile (".Lathe.app.old").exists(),
               "replaces Lathe.app as a whole");
    }

    std::cout << "Group buses" << std::endl;
    {
        Edit e;
        e.sampleRate = 48000.0;
        auto kick = e.addTrack (TrackKind::audio, "Kick");
        auto snare = e.addTrack (TrackKind::audio, "Snare");
        auto bass = e.addTrack (TrackKind::audio, "Bass");
        for (auto& t : { kick, snare })
        {
            t->input = { 0, false };
            t->monitor = (int) Monitor::in;
        }
        auto drums = e.createGroup ({ kick->id, snare->id }, "Drums");
        auto bus = e.makeGroupBus (drums->id);
        check (bus != nullptr && bus->name == "Drums Bus" && bus->isBus() && drums->busId == bus->id
                 && kick->output.kind == OutputRoute::Kind::bus && kick->output.busId == bus->id
                 && snare->output.busId == bus->id && bass->output.kind == OutputRoute::Kind::master,
               "making a group bus routes the group's tracks (and only them) through it");
        check (e.makeGroupBus (drums->id) == bus, "asking again gives the same bus");

        // Audio: two monitored inputs at 0.25 each -> 0.5 on the bus -> bus fader -6 dB -> 0.25 out.
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();
        AudioBuffer<float> ins (2, 256), outs (2, 256);
        auto run = [&] (int blocks)
        {
            for (int b = 0; b < blocks; ++b)
            {
                ins.clear();
                FloatVectorOperations::fill (ins.getWritePointer (0), 0.25f, 256);
                eng.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {});
            }
        };
        run (4);
        check (std::abs (outs.getSample (0, 255) - 0.5f) < 0.01f, "both drums reach the master through the bus (got " + String (outs.getSample (0, 255)) + ")");
        bus->volumeDb = -6.0206f;
        run (4);
        check (std::abs (outs.getSample (0, 255) - 0.25f) < 0.01f, "the bus fader sets the whole group's level (got " + String (outs.getSample (0, 255)) + ")");
        bus->volumeDb = 0.0f;
        bus->eq.bands[0].on = true;   // a low cut on the bus removes the DC from both drums
        bus->eq.bands[0].freq = 100.0f;
        run (200);
        check (outs.getMagnitude (0, 0, 256) < 0.001f, "processing on the bus applies to the whole group");
        bus->eq.bands[0].on = false;
        eng.setEdit (nullptr);

        // Membership follows the bus.
        e.setTrackGroup (bass->id, drums->id);
        check (bass->output.kind == OutputRoute::Kind::bus && bass->output.busId == bus->id, "a track joining the group plays through its bus");
        e.setTrackGroup (bass->id, -1);
        check (bass->output.kind == OutputRoute::Kind::master, "and goes back to the master when it leaves");
        auto hats = e.addTrack (TrackKind::audio, "Hats");
        hats->output.kind = OutputRoute::Kind::hardware;
        hats->output.channel = 2;
        e.setTrackGroup (hats->id, drums->id);
        check (hats->output.kind == OutputRoute::Kind::hardware, "a track sent to hardware on purpose keeps its output");

        e.renameGroup (drums->id, "Kit");
        check (drums->name == "Kit" && bus->name == "Kit Bus", "renaming the group renames its bus");

        Edit loaded;
        loaded.loadFrom (JSON::parse (JSON::toString (e.toVar (true))), File(), [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); });
        auto lg = loaded.groups.empty() ? nullptr : loaded.groups[0];
        auto lbus = lg != nullptr ? loaded.findGroupBus (lg->id) : nullptr;
        check (lbus != nullptr && lbus->name == "Kit Bus" && loaded.tracks[0]->output.busId == lbus->id, "a group bus survives a template save and load");

        e.removeGroupBus (drums->id);
        check (e.buses.empty() && drums->busId == -1 && kick->output.kind == OutputRoute::Kind::master
                 && snare->output.kind == OutputRoute::Kind::master, "removing the bus sends the tracks straight to the master");

        auto b2 = e.makeGroupBus (drums->id);
        e.removeTrack (b2->id);
        check (drums->busId == -1 && e.findGroupBus (drums->id) == nullptr, "deleting the bus channel itself is handled too");
    }



    std::cout << "Importing audio (progress, cancel)" << std::endl;
    {
        const auto folder = dir.getChildFile ("import");
        folder.deleteRecursively();
        folder.createDirectory();
        const auto audioDir = folder.getChildFile ("Audio");
        // 3 s of a 441 Hz sine at 44.1 kHz, 16-bit: a copy at 44.1 kHz, a conversion at 48 kHz.
        const int n = 44100 * 3;
        AudioBuffer<float> sine (1, n);
        for (int i = 0; i < n; ++i)
            sine.setSample (0, i, 0.5f * (float) std::sin (MathConstants<double>::twoPi * 441.0 * i / 44100.0));
        const auto src = folder.getChildFile ("Sine.wav");
        {
            std::unique_ptr<OutputStream> stream (src.createOutputStream());
            WavAudioFormat wav;
            auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (1).withBitsPerSample (16));
            w->writeFromAudioSampleBuffer (sine, 0, n);
        }

        for (double rate : { 44100.0, 48000.0 })
        {
            std::vector<double> seen;
            String error;
            const auto out = pool.importFile (src, audioDir, rate, error, [&] (double p) { seen.push_back (p); return true; });
            bool rising = ! seen.empty();
            for (size_t i = 1; i < seen.size(); ++i)
                rising = rising && seen[i] >= seen[i - 1];
            const String what = rate < 45000.0 ? "copying" : "converting";
            check (out.existsAsFile() && error.isEmpty(), what + " imports the file " + error);
            check (rising && std::abs (seen.back() - 1.0) < 1e-9 && ! seen.empty(),
                   what + ": progress goes up to 1 (" + String ((int) seen.size()) + " reports)");

            AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> r (fm.createReaderFor (out));
            check (r != nullptr && std::abs (r->sampleRate - rate) < 0.5 && std::abs ((double) r->lengthInSamples - 3.0 * rate) < 2.0,
                   what + ": the file is at the project's rate and 3 s long");
            if (r != nullptr && rate > 45000.0)
            {
                // Block by block gives what one pass over the whole file gives.
                AudioBuffer<float> got (1, (int) r->lengthInSamples);
                r->read (&got, 0, got.getNumSamples(), 0, true, false);
                AudioBuffer<float> want (1, got.getNumSamples());
                WindowedSincInterpolator interp;
                interp.process (44100.0 / 48000.0, sine.getReadPointer (0), want.getWritePointer (0), want.getNumSamples(), n, 0);
                float worst = 0.0f;
                for (int i = 0; i < got.getNumSamples(); ++i)
                    worst = jmax (worst, std::abs (got.getSample (0, i) - want.getSample (0, i)));
                check (worst < 1.0e-3f, "converting in blocks matches converting in one go (worst " + String (worst, 6) + ")");
            }
        }

        for (double rate : { 44100.0, 48000.0 })
        {
            String error;
            int calls = 0;
            const auto before = audioDir.getNumberOfChildFiles (File::findFiles);
            const auto out = pool.importFile (src, audioDir, rate, error, [&] (double) { return ++calls < 1; });
            check (out == File() && error.containsIgnoreCase ("cancel") && audioDir.getNumberOfChildFiles (File::findFiles) == before,
                   String (rate < 45000.0 ? "copying" : "converting") + ": cancelling stops it and leaves no file behind");
        }
        folder.deleteRecursively();
    }

    std::cout << "Bounce Group to Audio Track" << std::endl;
    {
        const auto folder = dir.getChildFile ("bounce");
        folder.deleteRecursively();
        folder.createDirectory();
        auto writeDc = [&] (const String& name, float value, int samples)
        {
            const auto f = folder.getChildFile (name + ".wav");
            AudioBuffer<float> b (1, samples);
            FloatVectorOperations::fill (b.getWritePointer (0), value, samples);
            std::unique_ptr<OutputStream> stream (f.createOutputStream());
            WavAudioFormat wav;
            auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (32)
                                                       .withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint));
            w->writeFromAudioSampleBuffer (b, 0, samples);
            return f;
        };
        Edit e;
        e.sampleRate = 48000.0;
        e.setTempo (120.0);   // a beat is 24000 samples
        auto kick = e.addTrack (TrackKind::audio, "Kick");
        auto snare = e.addTrack (TrackKind::audio, "Snare");
        auto bass = e.addTrack (TrackKind::audio, "Bass");
        auto addClip = [&] (Track& t, const File& f, double start)
        {
            Clip c;
            c.id = e.newId();
            c.kind = ClipKind::audio;
            c.name = f.getFileNameWithoutExtension();
            c.file = f;
            c.start = start;
            c.length = 1.0;
            t.clips.push_back (c);
        };
        addClip (*kick, writeDc ("kick", 0.2f, 24000), 1.0);
        addClip (*snare, writeDc ("snare", 0.3f, 24000), 1.0);
        addClip (*bass, writeDc ("bass", 0.4f, 24000), 1.0);
        auto pad = e.addTrack (TrackKind::audio, "Pad");
        auto empty = e.createGroup ({ pad->id }, "Empty");
        auto drums = e.createGroup ({ kick->id, snare->id }, "Drums");

        Engine eng (host, pool, props);
        eng.setEdit (&e);
        FakeDevice dev (2, 2, 0, 0);
        eng.audioDeviceAboutToStart (&dev);
        eng.rebuild();

        AudioFormatManager fm;
        fm.registerBasicFormats();
        auto sampleAt = [&] (const File& f, int at)
        {
            std::unique_ptr<AudioFormatReader> r (fm.createReaderFor (f));
            if (r == nullptr || at >= r->lengthInSamples) return -1.0f;
            AudioBuffer<float> b (2, 1);
            r->read (&b, 0, 1, at, true, true);
            return b.getSample (0, 0);
        };

        check (bounce::plan (e, empty->id).problem.isNotEmpty(), "a group with no clips can't be bounced");

        // No bus: the members added up after their faders, and not the bass.
        kick->volumeDb = -6.0206f;
        auto p = bounce::plan (e, drums->id);
        check (p.problem.isEmpty() && p.taps.size() == 2 && std::abs (p.startBeat - 1.0) < 1e-9 && std::abs (p.endBeat - 2.0) < 1e-9,
               "the plan covers the group's tracks from its first clip to its last");
        auto r = bounce::render (eng, p, folder, 1.0);
        check (r.error.isEmpty() && r.file.existsAsFile(), "the bounce renders " + r.error);
        const float noBus = sampleAt (r.file, 1000);
        check (std::abs (noBus - 0.4f) < 0.005f, "without a bus it's the tracks added up after their faders: 0.1 + 0.3 (got " + String (noBus, 4) + ")");
        check (std::abs (r.startBeat - 1.0) < 1e-9 && std::abs (r.lengthBeats - 1.0) < 0.01,
               "it starts at the first clip and stops where the sound does, not at the tail (" + String (r.lengthBeats, 3) + " beats)");

        // Placing it: under the group, outside it, in its colour, and the group muted.
        e.beginClipEdit();
        auto t = bounce::place (e, p, r);
        e.changed();
        check (t->name == "Drums (bounced)" && t->isAudio() && t->groupId == -1 && t->colour == drums->colour && t->input.channel < 0 && ! t->input.isTrack()
                 && e.tracks.size() == 5 && e.tracks[2] == t && e.tracks[3] == bass,
               "the new track goes right under the group's last track, outside the group, in its colour");
        check (t->clips.size() == 1 && std::abs (t->clips[0].start - 1.0) < 1e-9 && drums->mute.load(),
               "it has the bounce as one clip at the same place, and the group is muted");
        e.commitUndoStep();
        e.undo();
        check (e.tracks.size() == 4 && e.findGroup (drums->id) != nullptr && ! e.findGroup (drums->id)->mute.load(), "one undo takes the track away and unmutes the group (" + String ((int) e.tracks.size()) + " tracks, muted " + String (e.findGroup (drums->id) != nullptr && e.findGroup (drums->id)->mute.load() ? 1 : 0) + ")");
        e.redo();
        drums = e.findGroup (drums->id);
        kick = e.findTrack (kick->id);
        check (e.tracks.size() == 5 && drums->mute.load(), "and redo brings them back");

        // With a bus (its fader counts), and bouncing again while the group is muted.
        auto bus = e.makeGroupBus (drums->id);
        bus->volumeDb = -6.0206f;
        eng.rebuild();
        p = bounce::plan (e, drums->id);
        check (p.taps == std::set<int> { bus->id }, "with a bus, the bounce is the bus");
        auto r2 = bounce::render (eng, p, folder, 1.0);
        const float withBus = sampleAt (r2.file, 1000);
        check (r2.error.isEmpty() && std::abs (withBus - 0.2f) < 0.005f,
               "the bus fader is in the bounce, and a muted group still bounces (got " + String (withBus, 4) + ") " + r2.error);
        check (r2.file != r.file, "a second bounce gets its own file");

        bus->mute = true;
        auto r3 = bounce::render (eng, p, folder, 1.0);
        check (r3.error.contains ("silent") && ! r3.file.existsAsFile(), "a muted bus gives no bounce, and no file is left behind");

        // No group bus, the drums playing into a "Drum Bus" return instead (as in a real
        // session), the snare also sending to a reverb, and the bass feeding the Drum Bus too.
        // The bounce is what the group puts into the master when it's soloed: the returns with
        // only the drums in them, and no bass.
        e.removeGroupBus (drums->id);
        kick = e.findTrack (kick->id);
        snare = e.findTrack (snare->id);
        bass = e.findTrack (bass->id);
        auto drumBus = e.addTrack (TrackKind::bus, "Drum Bus");
        auto verb = e.addTrack (TrackKind::bus, "Verb");
        drumBus->volumeDb = -6.0206f;                       // x0.5
        for (auto* t : { kick.get(), snare.get(), bass.get() })
        {
            t->output.kind = OutputRoute::Kind::bus;
            t->output.busId = drumBus->id;
        }
        snare->getSend (verb->id, true)->levelDb = -6.0206f;   // 0.3 x 0.5 into the reverb
        eng.rebuild();
        p = bounce::plan (e, drums->id);
        check (p.problem.isEmpty() && p.taps == std::set<int> { drumBus->id, verb->id } && p.viaReturns,
               "tracks that play into returns: the bounce takes the returns they feed");
        auto r4 = bounce::render (eng, p, folder, 1.0);
        const float viaReturn = sampleAt (r4.file, 1000);
        check (r4.error.isEmpty() && std::abs (viaReturn - 0.35f) < 0.005f,
               "it's the Drum Bus (0.1 + 0.3, halved) plus the snare's reverb (0.15), without the bass (got " + String (viaReturn, 4) + ") " + r4.error);

        // Soloing the group and bouncing sound the same: the mix with only the group playing
        // (a flat master) is the bounce.
        {
            Engine::ExportSettings solo;
            solo.mix = true;
            solo.stems = false;
            solo.startBeat = p.startBeat;
            solo.endBeat = p.endBeat;
            solo.tailSeconds = 0.0;
            solo.trackIds = { kick->id, snare->id };
            float heard = -1.0f;
            eng.renderOffline (solo, [] (double) { return true; },
                               [] (const std::vector<Engine::RenderTap>&, int64) { return Result::ok(); },
                               [&] (int, const AudioBuffer<float>& b, int start, int count, int64 at)
                               {
                                   if (heard < 0.0f && at <= 1000 && at + count > 1000)
                                       heard = b.getSample (0, start + (int) (1000 - at));
                               });
            check (std::abs (heard - viaReturn) < 0.005f, "soloing the group sounds like the bounce (" + String (heard, 4) + " vs " + String (viaReturn, 4) + ")");
        }

        // Everything going to an interface output: nothing reaches the master, and it says why.
        for (auto* t : { kick.get(), snare.get() })
        {
            t->output.kind = OutputRoute::Kind::hardware;
            t->getSend (verb->id, true)->levelDb = kSilenceDb;
        }
        p = bounce::plan (e, drums->id);
        check (p.problem.contains ("reaches the master"), "tracks that only play to the interface can't be bounced: " + p.problem);

        eng.setEdit (nullptr);
        folder.deleteRecursively();
    }

    std::cout << "Getting Started checklist" << std::endl;
    {
        namespace gs = gettingstarted;
        PropertiesFile::Options o;
        const auto file = dir.getChildFile ("getting-started.settings");
        file.deleteFile();
        PropertiesFile s (file, o);
        check (! gs::isShown (s) && gs::doneCount (s) == 0, "an existing install doesn't show it by itself");
        gs::markNewInstall (s);
        check (gs::isShown (s) && gs::next (s) != nullptr && String (gs::next (s)->id) == "played", "a new install shows it, starting at play");
        gs::hide (s);
        gs::markNewInstall (s);
        check (! gs::isShown (s), "closing it is for good (only Help brings it back)");
        gs::show (s);
        check (gs::isShown (s) && ! gs::isCollapsed (s), "Help > Getting Started brings it back, unfolded");

        gs::tick (s, "played");
        gs::tick (s, "played");
        gs::tick (s, "not-a-step");
        check (gs::doneCount (s) == 1 && gs::isDone (s, "played") && String (gs::next (s)->id) == "interface",
               "a step ticks once; anything else is ignored");
        gs::tick (s, "recorded");
        check (String (gs::next (s)->id) == "interface", "steps can be done in any order; next is the first one left");
        for (auto id : { "interface", "exported" })
            gs::tick (s, id);
        check (gs::isFinished (s) && gs::doneCount (s) == 4 && gs::requiredCount() == 4 && String (gs::next (s)->id) == "shared",
               "finished without the optional Cloud step, which is still offered");
        s.saveIfNeeded();
        {
            PropertiesFile again (file, o);
            check (gs::isDone (again, "exported") && gs::isShown (again), "kept in the settings");
        }

        GettingStartedCard card (s);
        const auto open = card.preferredSize();
        gs::setCollapsed (s, true);
        check (card.preferredSize().y < open.y, "the card folds to one line");
        gs::setCollapsed (s, false);

        // The assistant's getting_started, through the app's hook.
        Edit e;
        Engine eng (host, pool, props);
        eng.setEdit (&e);
        assistant::Tools tools (e, eng);
        String status, pointed;
        auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
        tools.project.gettingStarted = [&] (const String& action, const String& step, String& error) -> var
        {
            if (action == "hide") gs::hide (s);
            if (action == "show") gs::show (s);
            if (action == "show_me")
            {
                if (gs::find (step) == nullptr) { error = "No step called " + step; return {}; }
                pointed = step;
            }
            return gs::status (s);
        };
        auto r = tools.call ("getting_started", JSON::parse ("{}"), status);
        const auto st = JSON::parse (text (r));
        check (! (bool) r["isError"] && (int) st["done"] == 4 && st["next"].toString() == "shared" && st["steps"].size() == 5,
               "status says what's done and what's next: " + text (r));
        r = tools.call ("getting_started", JSON::parse (R"({"action":"hide"})"), status);
        check (! (bool) r["isError"] && ! gs::isShown (s) && status.contains ("Closed"), "hide closes the card");
        r = tools.call ("getting_started", JSON::parse (R"({"action":"show_me","step":"recorded"})"), status);
        check (! (bool) r["isError"] && pointed == "recorded", "show_me does what the card's Show Me does");
        r = tools.call ("getting_started", JSON::parse (R"({"action":"show_me"})"), status);
        check ((bool) r["isError"], "show_me needs a step");
        r = tools.call ("getting_started", JSON::parse (R"({"action":"dance"})"), status);
        check ((bool) r["isError"], "an unknown action is refused");
        file.deleteFile();
    }

    std::cout << "Cloud: an expired invite" << std::endl;
    {
        using cloud::Client;
        check (Client::isExpiredTemporaryPassword ("Temporary password has expired and must be reset by an administrator."),
               "Cognito's expired temporary password is recognised");
        check (! Client::isExpiredTemporaryPassword ("Incorrect username or password.")
                   && ! Client::isExpiredTemporaryPassword ("Your sign-in expired. Sign in again (Cloud > Sign In)."),
               "a wrong password or an expired session isn't");
        Client offline (cloud::Config {});
        String said;
        check (offline.renewInvite ("mara@example.com", said).failed() && said.isEmpty(),
               "asking for a new one without Lathe Cloud set up fails cleanly");
    }

    std::cout << "Cloud: change summaries" << std::endl;
    {
        Edit a;
        auto drums = a.addTrack (TrackKind::audio, "Drums");
        auto verb = a.addTrack (TrackKind::bus, "Verb");
        drums->volumeDb = -2.0f;
        const auto before = a.toVar (false);

        drums->volumeDb = -4.0f;
        drums->pan = -0.6f;
        drums->getSend (verb->id, true)->levelDb = -12.0f;
        drums->eq.bands[2].gainDb = 3.0f;
        drums->eq.bands[2].freq = 400.0f;
        a.addTrack (TrackKind::midi, "Keys");
        a.setTempo (124.0);
        const auto lines = cloud::describeChanges (before, a.toVar (false));
        const auto text = lines.joinIntoString ("\n");
        std::cout << "    " << text.replace ("\n", "\n    ") << std::endl;
        check (text.contains ("\"Drums\": fader -2.0 dB -> -4.0 dB") && text.contains ("pan C -> 30L"), "names fader and pan moves");
        check (text.contains ("send to Verb -inf dB -> -12.0 dB"), "names send changes by return");
        check (text.contains ("EQ Bell 1 400 Hz +3.0 dB (was 0.0 dB)"), "names EQ band changes");
        check (text.contains ("+ \"Keys\" (new midi track)") && text.contains ("Tempo 120.0 -> 124.0 BPM"), "new tracks and tempo");
        check (cloud::describeChanges (a.toVar (false), a.toVar (false)).isEmpty(), "no changes says nothing");

        // A kept snapshot (clips carry hashes, shared Audio/ paths) vs. the same project live.
        {
            const auto liveDir = dir.getChildFile ("cloud-diff");
            liveDir.getChildFile ("Audio").createDirectory();
            Edit live;
            live.projectFile = liveDir.getChildFile ("Song.lathe");
            live.workDir = liveDir;
            Clip take;
            take.id = live.newId();
            take.kind = ClipKind::audio;
            take.file = writeImpulseWav (liveDir.getChildFile ("Audio/Take.wav"), 4800, 5);
            live.addTrack (TrackKind::audio, "Gtr")->clips.push_back (take);
            cloud::LocalStore liveStore (live.projectFile);
            auto kept = cloud::Snapshot::capture (live);
            kept.finish (liveStore);
            check (cloud::describeChanges (cloud::Snapshot::capture (live).project, kept.project).isEmpty(),
                   "a kept snapshot of the same project shows no changes");
        }

        // Plug-in knobs, from the readable values a snapshot records.
        auto plug = [] (const String& decay)
        {
            DynamicObject::Ptr params = new DynamicObject();
            params->setProperty ("Decay", decay);
            params->setProperty ("Mix", "30 %");
            DynamicObject::Ptr p = new DynamicObject();
            p->setProperty ("description", "<PLUGIN name=\"BigVerb\"/>");
            p->setProperty ("state", "state-" + decay);
            p->setProperty ("params", var (params.get()));
            DynamicObject::Ptr t = new DynamicObject();
            t->setProperty ("id", 7);
            t->setProperty ("name", "Vox");
            t->setProperty ("plugins", Array<var> { var (p.get()) });
            DynamicObject::Ptr proj = new DynamicObject();
            proj->setProperty ("tracks", Array<var> { var (t.get()) });
            return var (proj.get());
        };
        const auto knob = cloud::summariseChanges (plug ("2.1 s"), plug ("3.4 s"));
        check (knob == "\"Vox\": BigVerb: Decay 2.1 s -> 3.4 s", "names the plug-in knob that moved (got " + knob + ")");
    }

    std::cout << "Cloud: packed (FLAC) storage of takes" << std::endl;
    {
        // A take-like signal: a few harmonics with a slow wobble and a little noise.
        auto writeTake = [&] (const File& f, int channels, int bits, double rate, int64 frames, bool noise, bool floatData,
                              const std::unordered_map<String, String>& meta)
        {
            f.deleteFile();
            std::unique_ptr<OutputStream> stream (f.createOutputStream().release());
            WavAudioFormat wav;
            auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (channels)
                                                      .withBitsPerSample (bits).withMetadataValues (meta)
                                                      .withSampleFormat (floatData ? AudioFormatWriterOptions::SampleFormat::floatingPoint
                                                                                   : AudioFormatWriterOptions::SampleFormat::integral));
            jassert (w != nullptr);
            Random rng (7);
            AudioBuffer<float> b (channels, 4096);
            for (int64 done = 0; done < frames;)
            {
                const int n = (int) jmin<int64> (4096, frames - done);
                for (int c = 0; c < channels; ++c)
                    for (int i = 0; i < n; ++i)
                    {
                        const double t = (double) (done + i) / rate;
                        const double v = noise ? rng.nextFloat() * 2.0 - 1.0
                                               : 0.4 * std::sin (2 * MathConstants<double>::pi * 110.0 * t * (1.0 + 0.002 * std::sin (t)))
                                                 + 0.15 * std::sin (2 * MathConstants<double>::pi * 330.0 * t + c)
                                                 + 0.002 * (rng.nextFloat() - 0.5);
                        b.setSample (c, i, (float) v);
                    }
                w->writeFromAudioSampleBuffer (b, 0, n);
                done += n;
            }
            w.reset();
            return f;
        };

        const std::unordered_map<String, String> none, bwav { { WavAudioFormat::bwavDescription, "A take with a broadcast-wave chunk" },
                                                              { WavAudioFormat::bwavOriginator, "Lathe tests" } };
        struct Case { const char* name; int channels, bits; double rate; int64 frames; bool noise, floatData, withMeta, expectPacked; };
        const Case cases[] = {
            { "24-bit mono 96k",            1, 24, 96000, 96000 * 4, false, false, false, true },
            { "16-bit stereo 44.1k",        2, 16, 44100, 44100 * 3, false, false, false, true },
            { "24-bit mono, odd length",    1, 24, 48000, 48001,     false, false, false, true },
            { "24-bit with extra chunks",   2, 24, 48000, 48000 * 2, false, false, true,  true },
            { "white noise (no gain)",      1, 24, 48000, 48000,     true,  false, false, false },
            { "32-bit float (not FLAC-able)", 1, 32, 48000, 48000,   false, true,  false, false },
        };
        for (auto& c : cases)
        {
            const auto wavFile = writeTake (dir.getChildFile (String ("pack-") + c.name + ".wav"), c.channels, c.bits, c.rate,
                                            c.frames, c.noise, c.floatData, c.withMeta ? bwav : none);
            const auto hash = cloud::sha256OfFile (wavFile);
            const auto packedFile = dir.getChildFile (String ("pack-") + c.name + ".lflac");
            const bool packed = cloud::packAudio (wavFile, packedFile);
            check (packed == c.expectPacked, String (c.name) + (c.expectPacked ? ": packed" : ": left as WAV"));
            if (! packed)
                continue;
            check (cloud::isPacked (packedFile) && ! cloud::isPacked (wavFile), String (c.name) + ": packed files are recognised");
            const auto back = dir.getChildFile (String ("pack-") + c.name + "-back.wav");
            const auto r = cloud::unpackAudio (packedFile, back);
            check (r.wasOk() && cloud::sha256OfFile (back) == hash,
                   String (c.name) + ": unpacking gives back the identical file (" + String (100.0 * (double) packedFile.getSize() / (double) wavFile.getSize(), 0) + "% of the size)");
        }

        // Speed: a minute of 24-bit mono at 96 kHz (the heaviest common case).
        const auto big = writeTake (dir.getChildFile ("pack-speed.wav"), 1, 24, 96000, 96000 * 60, false, false, none);
        const auto packedBig = dir.getChildFile ("pack-speed.lflac");
        auto t0 = Time::getMillisecondCounterHiRes();
        check (cloud::packAudio (big, packedBig), "a minute of 96 kHz audio packs");
        const double encodeMs = Time::getMillisecondCounterHiRes() - t0;
        t0 = Time::getMillisecondCounterHiRes();
        check (cloud::unpackAudio (packedBig, dir.getChildFile ("pack-speed-back.wav")).wasOk(), "and unpacks");
        const double decodeMs = Time::getMillisecondCounterHiRes() - t0;
        std::cout << "    1 min 96k/24 mono: pack " << String (encodeMs, 0) << " ms (" << String (60000.0 / encodeMs, 0)
                  << "x real time), unpack " << String (decodeMs, 0) << " ms (" << String (60000.0 / decodeMs, 0) << "x), "
                  << String (100.0 * (double) packedBig.getSize() / (double) big.getSize(), 0) << "% of the size" << std::endl;
        check (! cloud::packAudio (big, packedBig, [] (double p) { return p < 0.3; }) && ! packedBig.exists(),
               "packing can be cancelled, leaving nothing behind");
    }

    std::cout << "Cloud: hashing" << std::endl;
    {
        Random rng (42);
        bool allMatch = true;
        for (int size : { 0, 1, 55, 56, 63, 64, 65, 119, 128, 1000, (1 << 20) + 3, 3 * (1 << 20) })
        {
            MemoryBlock data ((size_t) size);
            for (int i = 0; i < size; ++i)
                static_cast<uint8*> (data.getData())[i] = (uint8) rng.nextInt (256);
            const auto f = dir.getChildFile ("hash-" + String (size) + ".bin");
            f.deleteFile();
            f.create();   // replaceWithData deletes the file when there's no data
            if (size > 0)
                f.replaceWithData (data.getData(), data.getSize());
            if (cloud::sha256OfFile (f) != SHA256 (data).toHexString().toLowerCase())
            {
                allMatch = false;
                std::cout << "    mismatch at " << size << " bytes" << std::endl;
            }
        }
        check (allMatch, "streaming SHA-256 matches JUCE's for every size, block edges included");
        check (cloud::sha256OfFile (dir.getChildFile ("hash-0.bin")) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
               "and the empty file has the standard SHA-256");
        check (cloud::sha256OfFile (dir.getChildFile ("hash-3145728.bin"), [] (double p) { return p < 0.5; }).isEmpty(),
               "hashing a big file can be cancelled partway");
    }

    std::cout << "Cloud: snapshots and local history" << std::endl;
    {
        const auto projDir = dir.getChildFile ("cloud-local/Song");
        projDir.getChildFile ("Audio").createDirectory();
        Edit e;
        e.projectFile = projDir.getChildFile ("Song.lathe");
        e.workDir = projDir;
        auto t = e.addTrack (TrackKind::audio, "Kick");
        Clip c;
        c.id = e.newId();
        c.kind = ClipKind::audio;
        c.file = writeImpulseWav (projDir.getChildFile ("Audio/Kick 1.wav"), 4800, 10);
        t->clips.push_back (c);
        // A take that lives outside the project folder is shared too.
        Clip outside = c;
        outside.id = e.newId();
        dir.getChildFile ("cloud-local/elsewhere").createDirectory();
        outside.file = writeImpulseWav (dir.getChildFile ("cloud-local/elsewhere/Loop.wav"), 4800, 20);
        t->clips.push_back (outside);

        cloud::LocalStore store (e.projectFile);
        auto snap = cloud::Snapshot::capture (e);
        check (snap.finish (store).wasOk() && snap.hash.length() == 64, "snapshot hashes");
        const auto& clips = *snap.project["tracks"][0]["clips"].getArray();
        check (clips[0]["file"].toString() == "Audio/Kick 1.wav" && clips[1]["file"].toString() == "Audio/Loop.wav"
                 && clips[0]["hash"].toString() == cloud::sha256OfFile (c.file), "clips carry their hash and a shared Audio/ path");
        check (! snap.project.hasProperty ("insertMarker"), "where Play starts isn't part of a revision");

        auto again = cloud::Snapshot::capture (e);
        again.finish (store);
        check (again.hash == snap.hash, "the same project always hashes the same");

        {
            // A take split into pieces: three clips, one file. The progress counts files.
            Edit split;
            split.projectFile = e.projectFile;
            split.workDir = projDir;
            auto st = split.addTrack (TrackKind::audio, "Guitar");
            for (int i = 0; i < 3; ++i)
            {
                Clip piece = c;
                piece.id = split.newId();
                piece.start = i * 4.0;
                st->clips.push_back (piece);
            }
            StringArray seen;
            auto pieces = cloud::Snapshot::capture (split);
            check (pieces.finish (store, [&] (const String& what, double) { seen.addIfNotAlreadyThere (what); return true; }).wasOk(),
                   "a split take shares");
            check (seen.contains ("Checking Kick 1.wav") && ! seen.joinIntoString ("|").contains (" of 3)"),
                   "the push counts audio files, not clips (" + seen.joinIntoString (" / ") + ")");
            const auto& pc = *pieces.project["tracks"][0]["clips"].getArray();
            check (pc.size() == 3 && pc[2]["hash"].toString() == cloud::sha256OfFile (c.file) && pc[2]["file"].toString() == "Audio/Kick 1.wav",
                   "and every clip using the file still gets its hash");
        }

        const auto local = cloud::keepWorkingCopy (store, snap, "me", "before switching");
        check (local.local && store.hasObject (local.snapshot) && store.getRevisions().size() == 1, "keeps the working copy as a local revision");
        check (cloud::keepWorkingCopy (store, again, "me", "again").id == local.id, "doesn't keep the same content twice");

        var opened;
        check (cloud::prepareRevision (nullptr, store, local, opened, {}).wasOk(), "opens a local revision offline");
        const auto& oc = *opened["tracks"][0]["clips"].getArray();
        check (oc[0]["file"].toString() == "Audio/Kick 1.wav" && File (oc[1]["file"].toString()) == outside.file,
               "finds the outside take where it really is");
    }

    if (SystemStats::getEnvironmentVariable ("LATHE_API_URL", {}).isNotEmpty())
    {
        std::cout << "Cloud: two people sharing a project (local backend)" << std::endl;
        const auto config = cloud::Config::load();
        auto user = [] (const char* env)
        {
            const auto spec = SystemStats::getEnvironmentVariable (env, {});
            return std::make_pair (spec.upToFirstOccurrenceOf (":", false, false), spec.fromFirstOccurrenceOf (":", false, false));
        };
        const auto [maraEmail, maraPass] = user ("LATHE_TEST_USER1");
        const auto [devEmail, devPass] = user ("LATHE_TEST_USER2");
        auto factory = [] (const PluginDescription&, const MemoryBlock&, bool) { return std::make_shared<PluginSlot>(); };

        cloud::Client mara (config), dev (config);
        check (mara.signIn (maraEmail, maraPass, {}).wasOk() && dev.signIn (devEmail, devPass, {}).wasOk(), "both sign in");
        check (mara.signIn (maraEmail, "wrong-password", {}).failed(), "a wrong password is refused");
        {
            String said;
            check (cloud::Client (config).renewInvite (maraEmail, said).wasOk() && said.contains ("If that address"),
                   "asking for a new temporary password gets the same answer for an account that's signed in before");
        }
        mara.signIn (maraEmail, maraPass, {});

        // Mara's project, with a recorded take.
        const auto maraDir = dir.getChildFile ("cloud-mara/Jam");
        Edit maraEdit;
        maraEdit.projectFile = maraDir.getChildFile ("Jam.lathe");
        maraEdit.workDir = maraDir;
        auto hats = maraEdit.addTrack (TrackKind::audio, "Hats");
        Clip take;
        take.id = maraEdit.newId();
        take.kind = ClipKind::audio;
        maraDir.getChildFile ("Audio").createDirectory();
        take.file = writeImpulseWav (maraDir.getChildFile ("Audio/Hats 1.wav"), 48000, 100);
        hats->clips.push_back (take);
        maraDir.createDirectory();
        maraEdit.projectFile.replaceWithText (JSON::toString (maraEdit.toVar (false)));

        cloud::LocalStore maraStore (maraEdit.projectFile);
        check (cloud::createCloudProject (mara, maraStore, "Jam").wasOk() && maraStore.isLinked(), "shares the project");
        auto s1 = cloud::Snapshot::capture (maraEdit);
        auto p1 = cloud::push (mara, maraStore, s1, {}, "First take", {});
        check (p1.result.wasOk() && p1.revision.seq == 1 && maraStore.getBase() == p1.revision.id, "pushes r1");
        cloud::ApiError err;
        // Sharing is only between friends: Mara asks, Dev accepts (asking back accepts).
        {
            DynamicObject::Ptr ask = new DynamicObject();
            ask->setProperty ("email", devEmail);
            mara.call ("POST", "/v2/friends", var (ask.get()), err);
            DynamicObject::Ptr back = new DynamicObject();
            back->setProperty ("email", maraEmail);
            const auto r = dev.call ("POST", "/v2/friends", var (back.get()), err);
            check (err.status == 0 && r["status"].toString() == "friends", "Mara and Dev become friends (" + err.message + ")");
        }
        DynamicObject::Ptr share = new DynamicObject();
        share->setProperty ("email", devEmail);
        mara.call ("POST", "/projects/" + maraStore.getProjectId() + "/members", var (share.get()), err);
        check (err.status == 0, "shares it with Dev");

        // Dev gets it.
        const auto devDir = dir.getChildFile ("cloud-dev/Jam");
        devDir.createDirectory();
        cloud::LocalStore devStore (devDir.getChildFile ("Jam.lathe"));
        devStore.link (maraStore.getProjectId(), "Jam");
        auto pulled = cloud::pull (dev, devStore, {});
        check (pulled.result.wasOk() && pulled.newRevisions.size() == 1 && pulled.head == p1.revision.id, "Dev pulls r1");
        var devProject;
        check (cloud::prepareRevision (&dev, devStore, pulled.newRevisions[0], devProject, {}).wasOk(), "r1 is ready to open");
        Edit te;
        te.projectFile = devStore.getProjectFile();
        te.workDir = devDir;
        te.loadFrom (devProject, devDir, factory);
        devStore.setBase (p1.revision.id);
        check (te.tracks.size() == 1 && te.tracks[0]->clips.size() == 1
                 && te.tracks[0]->clips[0].file == devDir.getChildFile ("Audio/Hats 1.wav")
                 && cloud::sha256OfFile (te.tracks[0]->clips[0].file) == cloud::sha256OfFile (take.file),
               "Dev has the take, byte for byte, in his Audio folder");

        // Dev turns the hats down and pushes r2.
        te.tracks[0]->volumeDb = -6.0f;
        auto ts = cloud::Snapshot::capture (te);
        auto p2 = cloud::push (dev, devStore, ts, devStore.getBase(), "Hats down", {});
        check (p2.result.wasOk() && p2.revision.seq == 2 && p2.revision.summary.contains ("fader 0.0 dB -> -6.0 dB"),
               "Dev pushes r2 with a summary: " + p2.revision.summary);

        // Mara pans them meanwhile: his push is refused, not merged over Dev's.
        maraEdit.tracks[0]->pan = -1.0f;
        auto s3 = cloud::Snapshot::capture (maraEdit);
        auto p3 = cloud::push (mara, maraStore, s3, maraStore.getBase(), "Hats left", {});
        check (p3.conflict && p3.theirHead == p2.revision.id, "Mara's push is refused: Dev pushed first");

        // Mara keeps his version, pulls Dev's, looks at it, then goes back to his own.
        const auto mine = cloud::keepWorkingCopy (maraStore, s3, maraEmail, "My work before opening r2");
        auto jp = cloud::pull (mara, maraStore, {});
        check (jp.result.wasOk() && jp.newRevisions.size() == 1, "Mara pulls r2");
        var theirs;
        cloud::prepareRevision (&mara, maraStore, jp.newRevisions[0], theirs, {});
        check (std::abs ((double) theirs["tracks"][0]["volume"] + 6.0) < 0.01 && std::abs ((double) theirs["tracks"][0]["pan"]) < 0.01,
               "r2 has Dev's fader and not Mara's pan");
        var back;
        cloud::prepareRevision (nullptr, maraStore, mine, back, {});
        check (std::abs ((double) back["tracks"][0]["pan"] + 1.0) < 0.01, "Mara's own version is still there, offline");

        // Mara decides his pan goes on top of Dev's revision: r3.
        auto p4 = cloud::push (mara, maraStore, s3, p2.revision.id, "Hats left, on top of Dev's", {});
        check (p4.result.wasOk() && p4.revision.seq == 3 && p4.revision.parent == p2.revision.id
                 && p4.revision.summary.contains ("fader -6.0 dB -> 0.0 dB") && p4.revision.summary.contains ("pan C -> 50L"),
               "pushes r3 on top, and the summary is against Dev's r2");
        int uploads = -1;
        mara.upload (maraStore.getProjectId(), { { cloud::sha256OfFile (take.file), take.file, {} } }, {}, uploads);
        check (uploads == 0, "the take was only ever uploaded once");

        // Several files at once, plus a big one in pieces; dropped connections are retried.
        {
            const auto batchDir = dir.getChildFile ("cloud-parallel");
            batchDir.createDirectory();
            std::vector<cloud::Client::UploadItem> batch;
            std::vector<std::pair<String, File>> back;
            for (int i = 0; i < 6; ++i)
            {
                MemoryBlock m ((size_t) 300000 + (size_t) i);
                for (size_t k = 0; k < m.getSize(); ++k)
                    static_cast<uint8*> (m.getData())[k] = (uint8) ((k * 31 + (size_t) i * 7) & 0xff);
                const auto f = batchDir.getChildFile ("take" + String (i) + ".wav");
                f.replaceWithData (m.getData(), m.getSize());
                batch.push_back ({ cloud::sha256OfFile (f), f, {} });
                back.push_back ({ batch.back().hash, batchDir.getChildFile ("back/take" + String (i) + ".wav") });
            }
            {
                // 110 MB: over the single-upload limit, so it goes up as two pieces.
                const auto big = batchDir.getChildFile ("long-take.wav");
                FileOutputStream out (big);
                HeapBlock<uint8> chunk (1 << 20);
                for (int mb = 0; mb < 110; ++mb)
                {
                    for (int k = 0; k < (1 << 20); ++k)
                        chunk[k] = (uint8) ((k ^ (mb * 131)) & 0xff);
                    out.write (chunk, 1 << 20);
                }
                out.flush();
                batch.push_back ({ cloud::sha256OfFile (big), big, {} });
                back.push_back ({ batch.back().hash, batchDir.getChildFile ("back/long-take.wav") });
            }

            mara.setParallelTransfers (4);
            cloud::testing::dropNextTransfers (2);
            std::vector<double> seen;
            int sent = 0;
            StringArray said;
            const auto r = mara.upload (maraStore.getProjectId(), batch, [&] (double p) { seen.push_back (p); return true; }, sent,
                                        [&] (const String& d) { said.addIfNotAlreadyThere (d); });
            check (r.wasOk() && sent == 7, "uploads 7 files, 4 at a time, through 2 dropped connections (" + r.getErrorMessage() + ")");
            check (! seen.empty() && seen.back() == 1.0 && std::is_sorted (seen.begin(), seen.end()), "progress only goes forward and ends at 100%");
            const auto saidText = said.joinIntoString (" / ");
            check (saidText.contains ("Uploading take") && saidText.contains (" of 7)") && ! saidText.contains (" of 8)")
                     && ! saidText.contains ("(8 of"),
                   "says which file is going up, counting files, not pieces (" + saidText.substring (0, 300) + ")");

            cloud::testing::dropNextTransfers (1);
            StringArray gotSaid;
            const auto d = mara.download (maraStore.getProjectId(), back, {}, [&] (const String& t) { gotSaid.addIfNotAlreadyThere (t); });
            check (gotSaid.joinIntoString ("|").contains ("Downloading take") && gotSaid.joinIntoString ("|").contains (" of 7)"),
                   "and which file is coming down (" + gotSaid.joinIntoString (" / ").substring (0, 300) + ")");
            bool same = d.wasOk();
            for (size_t i = 0; i < back.size() && same; ++i)
                same = cloud::sha256OfFile (back[i].second) == batch[i].hash;
            check (same, "downloads them 4 at a time, every file intact (" + d.getErrorMessage() + ")");

            // Stopping partway: nothing new starts, and it says so.
            std::vector<std::pair<String, File>> again;
            for (auto& [h, f] : back)
                again.push_back ({ h, f.getSiblingFile ("again-" + f.getFileName()) });
            const auto c = mara.download (maraStore.getProjectId(), again, [] (double) { return false; });
            check (c.failed() && c.getErrorMessage() == "Cancelled.", "a transfer can be stopped");
        }

        // Signed-out access is refused by the API.
        cloud::Client nobody (config);
        nobody.call ("GET", "/projects", {}, err);
        check (err.status == 401, "the API refuses anyone not signed in");

        // Signing out and in.
        {
            cloud::Client c (config);
            const auto g0 = c.getAccountGeneration();
            check (c.signIn (maraEmail, maraPass, {}).wasOk() && c.getAccountGeneration() != g0, "signing in starts a new account generation");
            const auto g1 = c.getAccountGeneration();
            c.call ("GET", "/me", {}, err);
            check (err.status == 0 && c.getAccountGeneration() == g1, "an API call (and any token refresh) keeps it");

            const auto token = c.getSession().refreshToken;
            c.signOut();
            check (! c.isSignedIn() && c.getSession().idToken.isEmpty() && c.getAccountGeneration() != g1,
                   "signing out forgets the session and moves the generation on");
            c.call ("GET", "/me", {}, err);
            check (err.status == 401, "after signing out the API refuses the calls");

            // A refresh that was already on its way when you signed out doesn't sign you back in.
            for (int i = 0; i < 5; ++i)
            {
                check (c.signIn (maraEmail, maraPass, {}).wasOk(), "signs in again");
                auto s = c.getSession();
                s.expiresAtMs = 0;                    // the next call refreshes the token
                c.setSession (s);
                std::thread t ([&c] { cloud::ApiError e; c.call ("GET", "/me", {}, e); });
                c.signOut();
                t.join();
                if (c.isSignedIn() || c.getSession().idToken.isNotEmpty())
                {
                    check (false, "a refresh finishing after sign-out is dropped");
                    break;
                }
            }
            check (! c.isSignedIn(), "a refresh finishing after sign-out is dropped (5 tries)");

            // Sign-out on the server: the old refresh token stops working. (The local stand-in for
            // Cognito, moto, doesn't have RevokeToken; real Cognito does, with revocation enabled.)
            if (const auto rv = c.revoke (token); rv.failed())
                std::cout << "  (server-side sign-out not checked: this Cognito can't revoke tokens: "
                          << rv.getErrorMessage().substring (0, 60) << ")" << std::endl;
            else
            {
                cloud::Session old;
                old.email = maraEmail;
                old.refreshToken = token;
                c.setSession (old);
                c.call ("GET", "/me", {}, err);
                check (err.status == 401 && ! c.isSignedIn(), "a revoked sign-in can't be used again");
            }
        }

        // The Cloud menu and the account state behind it (what you see in Lathe).
        {
            std::cout << "Cloud: invite and listening links" << std::endl;
            {
                // Invite links: Mara makes one for the song, Dev (already a friend) pastes it.
                DynamicObject::Ptr ask = new DynamicObject();
                ask->setProperty ("song", maraStore.getProjectId());
                ask->setProperty ("role", "viewer");
                cloud::ApiError linkErr;
                const auto invite = mara.call ("POST", "/v2/invites", var (ask.get()), linkErr);
                const auto inviteUrl = invite["url"].toString();
                check (linkErr.status == 0 && inviteUrl.contains ("/join.html#"), "Mara makes an invite link (" + inviteUrl + linkErr.message + ")");
                const auto code = cloudlinks::inviteCode ("  " + inviteUrl + "\n");
                check (code.isNotEmpty() && code == invite["code"].toString(), "the code is read back out of a pasted link");
                check (cloudlinks::inviteCode ("https://getlathe.app/").isEmpty() && cloudlinks::inviteCode ("hello").isEmpty(),
                       "and something that isn't a link isn't mistaken for one");
                const auto joined = dev.call ("POST", "/v2/invites/" + code + "/accept", {}, linkErr);
                check (linkErr.status == 0 && joined["song"]["id"].toString() == maraStore.getProjectId(),
                       "Dev accepts it and gets the song (" + linkErr.message + ")");
                check (joined["song"]["role"].toString() == "editor", "keeping the editor role Dev already had, not the link's viewer role");

                // Listening links: render, FLAC, upload, register.
                Engine eng (host, pool, props);
                eng.setEdit (&maraEdit);
                FakeDevice dev2 (2, 2, 0, 0);
                eng.audioDeviceAboutToStart (&dev2);
                eng.rebuild();
                Engine::ExportSettings s;
                s.startBeat = 0.0;
                s.endBeat = 4.0;
                s.tailSeconds = 0.5;
                s.bitDepth = 16;
                s.folder = dir.getChildFile ("listen-temp");
                s.baseName = "mix";
                String listenUrl;
                const auto shared = cloudlinks::shareMix (mara, eng, s, maraEdit.tempo, maraStore.getProjectId(), {}, listenUrl);
                check (shared.wasOk() && listenUrl.contains ("/listen.html#"), "Mara shares the mix (" + listenUrl + shared.getErrorMessage() + ")");
                check (! s.folder.exists(), "the render's temporary folder is cleaned up");
                eng.audioDeviceStopped();
                eng.setEdit (nullptr);

                // What the website's listen.html sees, with no token.
                const auto token = listenUrl.fromLastOccurrenceOf ("#", false, false);
                const auto page = cloud::httpRequest ("GET", config.apiUrl + "/listen/" + token, nullptr, {});
                const auto info = page.json();
                check (page.ok() && info["song"].toString() == "Jam" && (double) info["seconds"] > 2.0,
                       "the listening page gets the song, without signing in (" + page.body.toString().substring (0, 200) + ")");
                const auto audio = cloud::httpRequest ("GET", info["audio"].toString(), nullptr, {});
                check (audio.ok() && audio.body.getSize() > 100 && audio.body.toString().startsWith ("fLaC"),
                       "and the mix itself, as FLAC (" + String ((int) audio.body.getSize()) + " bytes)");

                const MemoryBlock note (String ("{\"name\": \"Sam\", \"text\": \"Love the hats\", \"at\": 1.2}").toRawUTF8(),
                                        strlen ("{\"name\": \"Sam\", \"text\": \"Love the hats\", \"at\": 1.2}"));
                const auto posted = cloud::httpRequest ("POST", config.apiUrl + "/listen/" + token + "/notes", &note,
                                                        "Content-Type: application/json\r\n");
                const auto notesNow = mara.call ("GET", "/v2/songs/" + maraStore.getProjectId() + "/notes", {}, linkErr);
                bool found = false;
                if (auto* a = notesNow["notes"].getArray())
                    for (auto& n : *a)
                        found = found || (n["text"].toString() == "At 0:01: Love the hats" && n["author"].toString() == "Sam (listening link)");
                check (posted.status == 201 && found, "a listener's note lands on the song (" + String (posted.status) + ")");
            }

            std::cout << "Cloud: the Cloud menu, signing out" << std::endl;
            PropertiesFile cloudProps (dir.getChildFile ("cloud-ui.settings"), opts);
            {
                cloud::Client c (config);
                c.signIn (maraEmail, maraPass, {});
                cloudProps.setValue ("cloudRefreshToken", c.getSession().refreshToken);   // as if signed in last time
                cloudProps.setValue ("cloudEmail", maraEmail);
            }
            AppContext uiCtx { edit, engine, host, pool, cloudProps };
            int menuChanges = 0;
            StringArray statuses;
            CloudController::Hooks hooks;
            hooks.setStatus = [&] (const String& s) { statuses.add (s); };
            hooks.menuChanged = [&] { ++menuChanges; };
            hooks.projectsDir = [&] { return dir; };
            CloudController cc (uiCtx, cloudProps, hooks);

            auto menuText = [&]
            {
                PopupMenu m;
                cc.addMenuItems (m);
                StringArray items;
                for (PopupMenu::MenuItemIterator it (m); it.next();)
                    items.add (it.getItem().text);
                return items.joinIntoString (" | ");
            };
            auto pumpUntil = [] (std::function<bool()> done, int ms)
            {
                const auto end = Time::getMillisecondCounter() + (uint32) ms;
                while (! done() && Time::getMillisecondCounter() < end)
                    MessageManager::getInstance()->runDispatchLoopUntil (20);
                return done();
            };

            check (cc.isSignedIn() && menuText().contains ("Signed in as " + maraEmail) && menuText().contains ("Sign Out"),
                   "a saved sign-in is restored, and the menu says who (" + menuText() + ")");
            // The first check-in (plan, friend requests) happens a second after start-up.
            check (pumpUntil ([&] { return cc.getPlanName().isNotEmpty(); }, 8000), "the plan arrives (" + cc.getPlanName() + ")");
            const int before = menuChanges;
            check (before > 0 && menuText().contains ("(" + cc.getPlanName() + ")"), "and the menu was told to show it");

            // An answer still on its way when you sign out is dropped.
            bool late = false;
            cc.request ("GET", "/me", {}, [&] (const var&, const cloud::ApiError&) { late = true; });
            cc.signOut();
            check (! cc.isSignedIn() && menuChanges > before, "Sign Out signs out and rebuilds the menu");
            check (menuText().contains ("Sign In...") && ! menuText().contains ("Signed in as") && ! menuText().contains ("Sign Out"),
                   "the menu offers Sign In again (" + menuText() + ")");
            check (cc.getPlanName().isEmpty() && cc.getEmail().isEmpty(), "the last account's plan and email are forgotten");
            check (cloudProps.getValue ("cloudRefreshToken").isEmpty(), "the saved sign-in is deleted");
            check (statuses.joinIntoString ("\n").contains ("Signed out of Lathe Cloud (" + maraEmail + ")"), "the status bar says so");
            pumpUntil ([] { return false; }, 1500);
            check (! late, "an answer meant for the signed-out account is dropped");
            check (! cc.isSignedIn() && cloudProps.getValue ("cloudRefreshToken").isEmpty(), "and nothing signs back in afterwards");
        }
    }
    else
    {
        std::cout << "  (cloud end-to-end skipped: run lathe-backend/scripts/local_stack.py and set LATHE_API_URL etc.)" << std::endl;
    }

    std::cout << "Clip tempo and pitch" << std::endl;
    {
        constexpr double sr = 48000.0;
        auto writeWav = [] (const File& f, const AudioBuffer<float>& b)
        {
            f.deleteFile();
            std::unique_ptr<OutputStream> stream (f.createOutputStream());
            WavAudioFormat wav;
            auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (48000.0)
                                                      .withNumChannels (b.getNumChannels()).withBitsPerSample (32)
                                                      .withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return f;
        };
        auto readWav = [&] (const File& f)
        {
            std::unique_ptr<AudioFormatReader> r (pool.formats.createReaderFor (f));
            AudioBuffer<float> b (r != nullptr ? (int) r->numChannels : 1, r != nullptr ? (int) r->lengthInSamples : 0);
            if (r != nullptr)
                r->read (&b, 0, b.getNumSamples(), 0, true, true);
            return b;
        };
        // A tone's frequency from its zero crossings, away from the ends.
        auto frequency = [&] (const AudioBuffer<float>& b, int from, int to)
        {
            const float* x = b.getReadPointer (0);
            int first = -1, last = -1, n = 0;
            for (int i = from + 1; i < to; ++i)
                if (x[i - 1] <= 0.0f && x[i] > 0.0f)
                {
                    if (first < 0) first = i;
                    last = i;
                    ++n;
                }
            return n > 1 ? (n - 1) * sr / (last - first) : 0.0;
        };
        // A techno-ish loop: a decaying 55 Hz kick every beat and a noise hat on the off-beats.
        auto beatLoop = [&] (double bpm, double seconds)
        {
            AudioBuffer<float> b (1, (int) (seconds * sr));
            b.clear();
            Random rnd (7);
            const double spb = sr * 60.0 / bpm;
            for (int k = 0; k * spb < b.getNumSamples(); ++k)
            {
                const int at = (int) std::llround (k * spb);
                for (int i = 0; i < 9000 && at + i < b.getNumSamples(); ++i)
                    b.addSample (0, at + i, 0.8f * std::exp (-i / 1800.0f) * std::sin (2.0f * MathConstants<float>::pi * 55.0f * i / (float) sr));
                const int hat = (int) std::llround ((k + 0.5) * spb);
                for (int i = 0; i < 1500 && hat + i < b.getNumSamples(); ++i)
                    b.addSample (0, hat + i, 0.3f * std::exp (-i / 300.0f) * (rnd.nextFloat() * 2.0f - 1.0f));
            }
            return b;
        };

        // 1. The stretcher keeps pitch when it changes tempo, and tempo when it changes pitch.
        AudioBuffer<float> tone (1, (int) sr * 2);
        for (int i = 0; i < tone.getNumSamples(); ++i)
            tone.setSample (0, i, 0.5f * std::sin (2.0 * MathConstants<double>::pi * 440.0 * i / sr));
        AudioBuffer<float> slower, higher;
        stretch::renderBuffer (tone, sr, 160.0 / 143.0, 0.0, slower);
        const double fSlow = frequency (slower, 12000, slower.getNumSamples() - 12000);
        check (slower.getNumSamples() == (int) std::llround (96000 * 160.0 / 143.0) && std::abs (fSlow - 440.0) < 1.0,
               "slowing 160 to 143 BPM makes it longer and keeps it at 440 Hz (" + String (slower.getNumSamples()) + " samples, " + String (fSlow, 2) + " Hz)");
        stretch::renderBuffer (tone, sr, 1.0, -3.0, higher);
        const double fDown = frequency (higher, 12000, higher.getNumSamples() - 12000);
        check (higher.getNumSamples() == 96000 && std::abs (fDown - 440.0 * std::pow (2.0, -3.0 / 12.0)) < 1.0,
               "-3 semitones keeps the length and moves A to F# (" + String (fDown, 2) + " Hz, want 369.99)");
        AudioBuffer<float> cents;
        stretch::renderBuffer (tone, sr, 1.0, 0.5, cents);
        const double fCents = frequency (cents, 12000, cents.getNumSamples() - 12000);
        // A pure tone is the stretcher's hardest case; a few cents off is under what an ear hears.
        const double centsOff = 1200.0 * std::log2 (fCents / (440.0 * std::pow (2.0, 0.5 / 12.0)));
        check (std::abs (centsOff) < 8.0, "+50 cents is a quarter tone up (" + String (fCents, 2) + " Hz, " + String (centsOff, 1) + " cents off)");

        // 2. Beats stay on time and tight: each kick of a 160 BPM loop slowed to 143 lands where
        // 143 BPM puts it, and its attack isn't smeared ahead of it.
        {
            const auto loop = beatLoop (160.0, 8.0);
            AudioBuffer<float> out;
            const double ratio = 160.0 / 143.0;
            stretch::renderBuffer (loop, sr, ratio, 0.0, out);
            const double spb = sr * 60.0 / 143.0;
            double worstMs = 0.0, worstPre = 0.0;
            for (int k = 2; k < 16; ++k)
            {
                const int at = (int) std::llround (k * spb);
                float peak = 0.0f;
                for (int i = at - 2400; i < at + 2400; ++i)
                    peak = jmax (peak, std::abs (out.getSample (0, i)));
                int onset = at - 2400;
                while (onset < at + 2400 && std::abs (out.getSample (0, onset)) < 0.3f * peak)
                    ++onset;
                worstMs = jmax (worstMs, std::abs (onset - at) * 1000.0 / sr);
                // Pre-echo: the level in the 20 ms before the kick (after the last hat), against the kick.
                float pre = 0.0f;
                for (int i = at - 960; i < at - 48; ++i)
                    pre = jmax (pre, std::abs (out.getSample (0, i)));
                worstPre = jmax (worstPre, (double) (pre / jmax (1.0e-6f, peak)));
            }
            check (worstMs < 3.0, "kicks land on the 143 BPM beat, within " + String (worstMs, 2) + " ms");
            check (worstPre < 0.3, "and little smears in ahead of them (" + String (Decibels::gainToDecibels (worstPre), 1) + " dB before the kick)");
        }

        // 3. Tempo detection: to a hundredth, the faster of two octaves.
        {
            const auto f160 = writeWav (dir.getChildFile ("techno160.wav"), beatLoop (160.0, 30.0));
            const auto f143 = writeWav (dir.getChildFile ("techno143.wav"), beatLoop (143.0, 30.0));
            const auto f12725 = writeWav (dir.getChildFile ("loop127.wav"), beatLoop (127.25, 30.0));
            auto detect = [&] (const File& f)
            {
                std::unique_ptr<AudioFormatReader> r (pool.formats.createReaderFor (f));
                return r != nullptr ? stretch::detectTempo (*r, 0, r->lengthInSamples) : -1.0;
            };
            const double d160 = detect (f160), d143 = detect (f143), d127 = detect (f12725);
            check (exactlyEqual (d160, 160.0), "detects 160 BPM (got " + String (d160, 3) + ")");
            check (exactlyEqual (d143, 143.0), "detects 143 BPM (got " + String (d143, 3) + ")");
            check (std::abs (d127 - 127.25) < 0.03, "detects 127.25 BPM to a hundredth (got " + String (d127, 3) + ")");
            AudioBuffer<float> quiet (1, (int) sr * 10);
            quiet.clear();
            check (detect (writeWav (dir.getChildFile ("silence.wav"), quiet)) == 0.0, "silence has no tempo");
        }

        // 4. The model: following the song's tempo keeps the clip's beats; lengths follow.
        Edit tp;
        tp.workDir = dir.getChildFile ("tempo-pitch");
        tp.workDir.createDirectory();
        tp.sampleRate = sr;
        tp.tempo = 143.0;
        const auto loopFile = writeWav (tp.workDir.getChildFile ("Loop 160.wav"), beatLoop (160.0, 12.0));
        auto t = tp.addTrack (TrackKind::audio, "Loop");
        t->input.channel = -1;
        Clip c;
        c.id = tp.newId(); c.kind = ClipKind::audio; c.name = "Loop"; c.file = loopFile;
        c.start = 4.0;
        c.length = 12.0 * 143.0 / 60.0;   // all 12 s at the song's tempo
        t->clips.push_back (c);
        check (! c.hasTempoPitch() && ! c.needsStretch (tp.tempo), "a new clip has no tempo or pitch");
        {
            const auto v = tp.toVar (false);
            const auto clipVar = v["tracks"][0]["clips"][0];
            bool none = true;
            for (auto* key : { "bpm", "warp", "pitch", "cents", "key" })
                none = none && ! clipVar.hasProperty (key);
            check (none && cloud::requiredAppVersion (v).isEmpty(), "and it's saved as before, needing no newer Lathe");
        }

        tp.commitUndoStep();
        auto* clip = &t->clips[0];
        tp.setClipTempo (*clip, 160.0, true);
        tp.changed();
        tp.commitUndoStep();
        check (std::abs (clip->length - 32.0) < 1.0e-6, "following the song's tempo, 12 s of 160 BPM is 32 beats (" + String (clip->length) + ")");
        check (std::abs (clip->stretchRatio (tp.tempo) - 160.0 / 143.0) < 1.0e-12 && clip->needsStretch (tp.tempo), "and it stretches by 160/143");
        tp.setTempo (150.0);
        check (std::abs (t->clips[0].length - 32.0) < 1.0e-6, "a new song tempo keeps its beats");
        tp.setTempo (143.0);
        clip = &t->clips[0];
        const double before = clip->length;
        tp.setClipTempo (*clip, 160.0, false);
        check (std::abs (clip->length - 12.0 * 143.0 / 60.0) < 1.0e-6 && ! clip->needsStretch (tp.tempo),
               "not following: back to its own speed and 28.6 beats (" + String (clip->length) + ")");
        tp.setClipTempo (*clip, 160.0, true);
        check (std::abs (clip->length - before) < 1.0e-6, "and following again");
        tp.changed();
        tp.commitUndoStep();

        // Trimming the start of a stretched clip moves into the file at its own tempo.
        {
            Clip trimmed = *clip;
            tp.trimClipStart (trimmed, clip->start + 1.0);
            check (trimmed.sourceOffset == 18000, "trimming one beat in skips one 160 BPM beat of the file (" + String (trimmed.sourceOffset) + ")");
        }

        // Keys: the smaller move, minor and major by their relative.
        check (Edit::semitonesBetweenKeys (9, Scale::minor, 6, Scale::minor) == -3, "A minor to F# minor is -3 (not +9)");
        check (Edit::semitonesBetweenKeys (6, Scale::minor, 9, Scale::minor) == 3, "F# minor to A minor is +3");
        check (Edit::semitonesBetweenKeys (0, Scale::major, 7, Scale::major) == -5, "C to G is -5 (not +7)");
        check (Edit::semitonesBetweenKeys (9, Scale::minor, 0, Scale::major) == 0, "A minor already fits C major");
        check (Edit::semitonesBetweenKeys (0, Scale::major, 6, Scale::major) == -6, "a tritone goes down");
        clip->keyRoot = 9;
        clip->keyScale = Scale::minor;
        check (! tp.semitonesToSongKey (*t, *clip).has_value(), "no song key: nothing to match");
        tp.setKey ({ 0.0, 6, Scale::minor });
        clip = &t->clips[0];
        const auto move = tp.semitonesToSongKey (*t, *clip);
        check (move.has_value() && *move == -3, "Match Song Key: A minor clip in an F# minor song goes down 3");
        clip->pitchSemitones = *move;
        clip->pitchCents = 12;
        tp.changed();
        tp.commitUndoStep();
        check (tp.getDoneSteps().size() >= 2 && tp.getDoneSteps().back().label.contains ("clip"), "a pitch change is an undo step (" + tp.getDoneSteps().back().label + ")");

        // Saved and loaded; and needing this Lathe in the cloud.
        {
            const auto v = tp.toVar (false);
            const auto cv = v["tracks"][0]["clips"][0];
            check (exactlyEqual ((double) cv["bpm"], 160.0) && (bool) cv["warp"] && (int) cv["pitch"] == -3 && (int) cv["cents"] == 12
                       && cv["key"].toString() == "A minor", "the clip saves bpm, warp, pitch, cents and key (" + JSON::toString (cv, true) + ")");
            check (cloud::requiredAppVersion (v) == Edit::kTempoPitchAppVersion, "Lathe Cloud is told it needs " + String (Edit::kTempoPitchAppVersion));
            Edit back;
            back.workDir = tp.workDir;
            const auto r = back.loadFrom (v, tp.workDir, {});
            const auto& bc = back.tracks[0]->clips[0];
            check (r.wasOk() && exactlyEqual (bc.sourceBpm, 160.0) && bc.warp && bc.pitchSemitones == -3 && bc.pitchCents == 12
                       && bc.keyRoot == 9 && bc.keyScale == Scale::minor && std::abs (bc.length - clip->length) < 1.0e-9,
                   "and loads them back");
            // An older Lathe's file (no such keys) loads as a clip without them.
            auto old = JSON::parse (JSON::toString (v));
            for (auto* key : { "bpm", "warp", "pitch", "cents", "key" })
                old["tracks"][0]["clips"][0].getDynamicObject()->removeProperty (key);
            Edit older;
            older.workDir = tp.workDir;
            check (older.loadFrom (old, tp.workDir, {}).wasOk() && ! older.tracks[0]->clips[0].hasTempoPitch(), "a song without them loads as before");
            // Nonsense is kept in range.
            auto odd = JSON::parse (JSON::toString (v));
            odd["tracks"][0]["clips"][0].getDynamicObject()->setProperty ("pitch", 99);
            odd["tracks"][0]["clips"][0].getDynamicObject()->setProperty ("bpm", -5);
            Edit oddEdit;
            oddEdit.workDir = tp.workDir;
            oddEdit.loadFrom (odd, tp.workDir, {});
            const auto& oc = oddEdit.tracks[0]->clips[0];
            check (oc.pitchSemitones == 24 && oc.sourceBpm == 0.0 && ! oc.warp, "out-of-range values are clamped, and no tempo means no following");
        }

        check (tp.undo() && t->clips[0].pitchSemitones == 0 && t->clips[0].warp, "undo takes the pitch back, keeping the tempo");
        check (tp.redo() && t->clips[0].pitchSemitones == -3, "redo puts it back");

        // 5. The engine plays the render: stretched and shifted, on the song's beats, sample for sample.
        engine.setEdit (&tp);
        engine.rebuild();
        StretchCache& cache = pool.getStretches();
        {
            clip = &t->clips[0];
            const double ratio = clip->stretchRatio (tp.tempo);
            auto job = cache.get (clip->file, ratio, clip->pitchShift());
            String error;
            check (job != nullptr && cache.waitFor ({ job }, {}, error) && job->isReady(), "the render finishes (" + error + ")");
            check (job != nullptr && job->file.isAChildOf (stretch::getCacheDirectory()), "into the cache folder");

            AudioBuffer<float> expect;
            stretch::renderBuffer (readWav (loopFile), sr, ratio, clip->pitchShift(), expect);
            const auto cached = job != nullptr ? readWav (job->file) : AudioBuffer<float>();
            float diff = cached.getNumSamples() == expect.getNumSamples() ? 0.0f : 1.0f;
            for (int i = 0; i < jmin (cached.getNumSamples(), expect.getNumSamples()); ++i)
                diff = jmax (diff, std::abs (cached.getSample (0, i) - expect.getSample (0, i)));
            check (diff < 1.0e-6f, "the cached render is the same audio as rendering it in memory (" + String (diff) + ")");

            // Play from the clip's start: beat 4 at 143 BPM.
            tp.insertMarker = 4.0;
            engine.play();
            const auto out = runCallbacks (engine, 400);
            engine.stop();
            const int64 clipStart = (int64) std::llround (4.0 * tp.tempoMap (sr).startSamplesPerBeat());
            const int64 startInMarker = clipStart - (int64) std::llround (tp.insertMarker * tp.tempoMap (sr).startSamplesPerBeat());
            ignoreUnused (startInMarker);
            // Compare a stretch away from the edges against the render, after the track's gain.
            double scale = 0.0;
            for (int i = 20000; i < 60000; ++i)
                if (std::abs (expect.getSample (0, i)) > 0.2f)
                {
                    scale = out[(size_t) i] / expect.getSample (0, i);
                    break;
                }
            float worst = 0.0f;
            for (int i = 2000; i < 100000; ++i)
                worst = jmax (worst, std::abs (out[(size_t) i] - (float) scale * expect.getSample (0, i)));
            check (scale > 0.1 && worst < 1.0e-4f, "playback is the stretched, shifted render from the clip's start (scale " + String (scale, 3)
                                                     + ", max difference " + String (worst) + ")");
        }

        // While it renders, the clip is silent (never the wrong speed or pitch), and export waits for it.
        {
            t->clips[0].pitchSemitones = 2;
            tp.changed();
            engine.rebuild();
            Engine::ExportSettings s;
            s.mix = true;
            s.stems = false;
            s.startBeat = 4.0;
            s.endBeat = 12.0;
            s.tailSeconds = 0.0;
            s.bitDepth = 32;
            s.folder = tp.workDir.getChildFile ("Exports");
            s.baseName = "Shifted";
            StringArray files;
            const auto r = engine.exportAudio (s, [] (double) { return true; }, files);
            check (r.wasOk() && files.size() == 1, "export with a clip still rendering works (" + r.getErrorMessage() + ")");
            if (files.size() == 1)
            {
                const auto got = readWav (File (files[0]));
                AudioBuffer<float> expect;
                stretch::renderBuffer (readWav (loopFile), sr, t->clips[0].stretchRatio (tp.tempo), t->clips[0].pitchShift(), expect);
                double scale = 0.0;
                for (int i = 20000; i < 60000 && scale == 0.0; ++i)
                    if (std::abs (expect.getSample (0, i)) > 0.2f)
                        scale = got.getSample (0, i) / expect.getSample (0, i);
                float worst = 0.0f;
                for (int i = 2000; i < 100000; ++i)
                    worst = jmax (worst, std::abs (got.getSample (0, i) - (float) scale * expect.getSample (0, i)));
                check (scale > 0.1 && worst < 1.0e-4f, "and the export has the stretched, shifted sound (max difference " + String (worst) + ")");
            }
        }

        // Joining a stretched clip bakes in what it plays.
        {
            const Clip tc = t->clips[0];
            Clip second = tc;
            second.id = tp.newId();
            second.start = tc.end();
            second.length = 8.0;
            second.sourceOffset = 48000;
            t->clips.push_back (second);
            tp.changed();
            engine.rebuild();
            std::vector<std::shared_ptr<StretchedAudio>> jobs { cache.get (tc.file, tc.stretchRatio (tp.tempo), tc.pitchShift()) };
            String error;
            cache.waitFor (jobs, {}, error);
            tp.insertMarker = 4.0;
            engine.play();
            const auto beforeJoin = runCallbacks (engine, 1200);
            engine.stop();

            tp.beginClipEdit();
            int joinedId = -1;
            const auto r = joinClips (tp, pool, *t, { tc.id, second.id }, joinedId);
            check (r.wasOk() && t->clips.size() == 1, "a stretched clip and its neighbour join (" + r.getErrorMessage() + ")");
            if (t->clips.size() == 1)
            {
                const auto& joined = t->clips[0];
                check (joined.warp && exactlyEqual (joined.sourceBpm, tp.tempo) && joined.pitchSemitones == 0 && ! joined.needsStretch (tp.tempo),
                       "the joined clip follows the song's tempo, from the song's tempo, with the shift baked in");
                check (joined.hasKey() && joined.keyRoot == 11, "and its key is A minor moved up 2: B minor");
            }
            engine.rebuild();
            engine.play();
            const auto afterJoin = runCallbacks (engine, 1200);
            engine.stop();
            float worst = 0.0f;
            for (size_t i = 0; i < jmin (beforeJoin.size(), afterJoin.size()); ++i)
                worst = jmax (worst, std::abs (beforeJoin[i] - afterJoin[i]));
            check (worst < 1.0e-4f, "and sounds the same (max difference " + String (worst) + ")");
        }

        // The assistant: clip_tempo_pitch, 1:1 with the clip menu's Tempo and Pitch.
        {
            auto dj = tp.addTrack (TrackKind::audio, "DJ");
            dj->input.channel = -1;
            Clip d;
            d.id = tp.newId(); d.kind = ClipKind::audio; d.name = "Track A"; d.file = loopFile;
            d.start = 0.0; d.length = 12.0 * 143.0 / 60.0;
            dj->clips.push_back (d);
            tp.changed();
            tp.commitUndoStep();

            assistant::Tools tools (tp, engine);
            String status;
            auto call = [&] (const String& json) { return tools.call ("clip_tempo_pitch", JSON::parse (json), status); };
            auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
            auto body = [&] (const var& r) { const auto t = text (r); return JSON::parse (t.fromFirstOccurrenceOf ("{", true, false)); };

            auto r = call (R"({"track":"DJ"})");
            auto got = body (r);
            check (! (bool) r["isError"] && got["clips"][0]["bpm"].toString() == "unknown" && ! (bool) got["clips"][0]["follow_tempo"]
                       && got["clips"][0]["key"].toString() == "unknown", "get: a new clip has no tempo or key: " + text (r).replace ("\n", " "));

            r = call (R"({"track":"DJ","action":"detect_tempo","follow_tempo":true})");
            got = body (r);
            check (! (bool) r["isError"] && exactlyEqual ((double) got["clips"][0]["bpm"], 160.0) && (bool) got["clips"][0]["follow_tempo"]
                       && std::abs ((double) got["clips"][0]["speed_percent"] - 89.4) < 0.05 && std::abs (dj->clips[0].length - 32.0) < 1.0e-6,
                   "detect_tempo hears 160 BPM and follows the song's 143 (89.4%), 32 beats long: " + text (r).replace ("\n", " "));
            check (tp.getDoneSteps().back().byAssistant && tp.getDoneSteps().back().label.contains ("Detected the tempo"), "one undo step, by the assistant");

            r = call (R"({"track":"DJ","action":"match_song_key","key":"A minor"})");
            got = body (r);
            check (! (bool) r["isError"] && (int) got["clips"][0]["semitones"] == -3 && got["clips"][0]["sounds_in"].toString() == "F# minor"
                       && got["clips"][0]["song_key_here"].toString() == "F# minor",
                   "match_song_key: A minor into the song's F# minor is -3: " + text (r).replace ("\n", " "));

            r = call (R"({"track":"DJ","action":"set","semitones":30,"cents":10})");
            check ((bool) r["isError"] && dj->clips[0].pitchSemitones == -3 && dj->clips[0].pitchCents == 0, "a pitch out of range changes nothing: " + text (r));
            r = call (R"({"track":"DJ","action":"set","cents":-15})");
            check (! (bool) r["isError"] && dj->clips[0].pitchCents == -15 && dj->clips[0].pitchSemitones == -3, "set cents keeps the semitones");
            r = call (R"({"track":"DJ","action":"set","key":"Q major"})");
            check ((bool) r["isError"] && dj->clips[0].keyRoot == 9, "a key Lathe can't read is refused");

            r = call (R"({"track":"DJ","action":"set","follow_tempo":false})");
            check (! (bool) r["isError"] && ! dj->clips[0].warp && exactlyEqual (dj->clips[0].sourceBpm, 160.0)
                       && std::abs (dj->clips[0].length - 12.0 * 143.0 / 60.0) < 1.0e-6, "follow_tempo false: its own speed again, bpm kept");
            r = call (R"({"track":"DJ","action":"set","bpm":0})");
            r = call (R"({"track":"DJ","action":"match_song_tempo"})");
            check (! (bool) r["isError"] && dj->clips[0].warp && exactlyEqual (dj->clips[0].sourceBpm, 160.0), "match_song_tempo detects the bpm it needs and follows");

            check (tp.undo() && ! dj->clips[0].warp && dj->clips[0].sourceBpm == 0.0, "undo takes back the last call only");
            tp.redo();

            const auto desc = JSON::parse (text (tools.call ("describe_track", JSON::parse (R"({"track":"DJ"})"), status)));
            check ((int) desc["clip_list"][0]["tempo_pitch"]["semitones"] == -3 && (bool) desc["clip_list"][0]["tempo_pitch"]["follow_tempo"],
                   "describe_track shows a clip's tempo and pitch");
            Array<int> ids;
            check (tools.channelsTouched ("clip_tempo_pitch", JSON::parse (R"({"track":"DJ","action":"set"})"), ids) && ids.size() == 1 && ids[0] == dj->id,
                   "it changes one channel (for Lathe Cloud's who-changed-what)");

            auto keys = tp.addTrack (TrackKind::midi, "Keys");
            r = call (R"({"track":"Keys"})");
            check ((bool) r["isError"] && text (r).contains ("isn't an audio track"), "a MIDI track is refused");
            r = call (R"({"track":"DJ","clip":999})");
            check ((bool) r["isError"], "an unknown clip is refused");
            ignoreUnused (keys);
        }

        // Renders nothing plays any more are let go; the cache folder can be trimmed.
        engine.setEdit (&edit);
        engine.rebuild();
        check (cache.numRendering() == 0, "nothing left rendering");
        stretch::pruneCache (0);
        check (stretch::getCacheDirectory().findChildFiles (File::findFiles, false, "*.wav").isEmpty(), "pruning to nothing empties the cache folder");
    }

    std::cout << "Join clips" << std::endl;
    {
        Edit j;
        auto jdir = dir.getChildFile ("join");
        jdir.createDirectory();
        j.workDir = jdir;
        j.sampleRate = 48000.0;
        j.tempo = 120.0;   // 24000 samples per beat

        // A steady 0.25 signal, so gains and gaps are easy to read back.
        const auto src = jdir.getChildFile ("steady.wav");
        {
            AudioBuffer<float> b (1, 96000);
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (0, i, 0.25f);
            std::unique_ptr<OutputStream> stream (src.createOutputStream());
            WavAudioFormat wav;
            auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (24));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }

        auto t = j.addTrack (TrackKind::audio, "Gtr");
        t->input.channel = -1;
        Clip a;
        a.id = j.newId(); a.kind = ClipKind::audio; a.name = "Gtr 1"; a.file = src;
        a.start = 0.0; a.length = 1.0;
        Clip b = a;
        b.id = j.newId(); b.name = "Gtr 2"; b.start = 2.0; b.length = 1.0; b.sourceOffset = 1000; b.gainDb = 6.0f;
        t->clips = { b, a };   // not in time order on purpose

        // What the two clips sound like through the engine...
        engine.setEdit (&j);
        engine.rebuild();
        j.insertMarker = 0.0;
        engine.play();
        const auto before = runCallbacks (engine, 320);
        engine.stop();

        j.beginClipEdit();
        int joinedId = -1;
        const auto r = joinClips (j, pool, *t, { a.id, b.id }, joinedId);
        check (r.wasOk() && t->clips.size() == 1 && t->clips[0].id == joinedId, "two audio clips join into one (" + r.getErrorMessage() + ")");
        if (t->clips.size() == 1)
        {
            const auto& c = t->clips[0];
            check (c.start == 0.0 && std::abs (c.length - 3.0) < 1.0e-9 && c.name == "Gtr 1", "the joined clip spans both and takes the first one's name");
            check (c.file.existsAsFile() && c.file.getParentDirectory() == j.getAudioDir(), "it's a new file in the project's Audio folder");

            std::unique_ptr<AudioFormatReader> rd (pool.formats.createReaderFor (c.file));
            AudioBuffer<float> got (1, (int) rd->lengthInSamples);
            rd->read (&got, 0, got.getNumSamples(), 0, true, false);
            check (got.getNumSamples() == 72000, "3 beats long (" + String (got.getNumSamples()) + " samples)");
            check (std::abs (got.getSample (0, 12000) - 0.25f) < 0.001f, "first clip's audio is there");
            check (got.getSample (0, 36000) == 0.0f, "the gap between them is silence");
            check (std::abs (got.getSample (0, 60000) - 0.25f * Decibels::decibelsToGain (6.0f)) < 0.001f, "second clip keeps its +6 dB clip gain");
        }

        // ...and the joined clip sounds the same.
        engine.rebuild();
        engine.play();
        const auto after = runCallbacks (engine, 320);
        engine.stop();
        float worst = 0.0f;
        for (size_t i = 0; i < jmin (before.size(), after.size()); ++i)
            worst = jmax (worst, std::abs (before[i] - after[i]));
        check (before.size() == after.size() && worst < 1.0e-4f, "playback is identical after joining (max difference " + String (worst) + ")");

        check (j.undo() && t->clips.size() == 2, "undo brings the two clips back");

        // MIDI: notes move into the new clip; what was hidden past a clip's end stays out.
        auto m = j.addTrack (TrackKind::midi, "Keys");
        Clip ma;
        ma.id = j.newId(); ma.kind = ClipKind::midi; ma.name = "Keys 1"; ma.start = 1.0; ma.length = 1.0;
        ma.notes = { { 60, 0.5, 0.25, 0.8f }, { 62, 0.9, 0.5, 0.8f }, { 64, 1.5, 0.25, 0.8f } };
        MidiEvent cc; cc.beat = 0.25; cc.size = 3; cc.data[0] = 0xb0; cc.data[1] = 1; cc.data[2] = 64;
        ma.events = { cc };
        Clip mb;
        mb.id = j.newId(); mb.kind = ClipKind::midi; mb.name = "Keys 2"; mb.start = 4.0; mb.length = 2.0;
        mb.notes = { { 67, 0.0, 1.0, 0.8f } };
        m->clips = { ma, mb };

        int midiId = -1;
        const auto mr = joinClips (j, pool, *m, { ma.id, mb.id }, midiId);
        check (mr.wasOk() && m->clips.size() == 1, "two MIDI clips join into one");
        if (m->clips.size() == 1)
        {
            const auto& c = m->clips[0];
            check (c.start == 1.0 && c.length == 5.0, "spans 1 to 6");
            check (c.notes.size() == 3, "the note hidden past the first clip's end is left out (" + String ((int) c.notes.size()) + " notes)");
            check (c.notes.size() == 3 && c.notes[0].start == 0.5 && std::abs (c.notes[1].length - 0.1) < 1.0e-9 && c.notes[2].start == 3.0 && c.notes[2].pitch == 67,
                   "notes keep their place, and one running past the clip end is cut there");
            check (c.events.size() == 1 && c.events[0].beat == 0.25, "controller data comes along");
        }

        Clip mc = m->clips[0];
        Clip md;
        md.id = j.newId(); md.kind = ClipKind::audio; md.file = src; md.start = 8.0; md.length = 1.0;
        int none = -1;
        check (joinClips (j, pool, *m, { mc.id }, none).failed(), "joining one clip is refused");
        t->clips.push_back (md);
        check (joinClips (j, pool, *t, { a.id, md.id, b.id }, none).wasOk(), "three audio clips with gaps join");

        // In steps, as the app does a long join: progress, Cancel leaves nothing, and the
        // parts must still be there to apply it.
        {
            auto g = j.addTrack (TrackKind::audio, "Gtr B");
            Clip x = a, y = b;
            x.id = j.newId(); y.id = j.newId();
            g->clips = { x, y };
            const auto plan = planJoin (j, *g, { x.id, y.id });
            check (plan.problem.isEmpty() && plan.isAudio() && std::abs (plan.seconds() - 1.5) < 1.0e-6, "a join plan spans the clips (" + String (plan.seconds()) + " s)");

            const auto filesBefore = j.getAudioDir().getNumberOfChildFiles (File::findFiles);
            File wav;
            int calls = 0;
            check (renderJoin (plan, pool.formats, wav, [&calls] (double) { return ++calls < 2; }).getErrorMessage() == "Cancelled."
                       && wav == File() && j.getAudioDir().getNumberOfChildFiles (File::findFiles) == filesBefore,
                   "a cancelled join leaves no file behind");

            double last = 0.0;
            bool rising = true;
            check (renderJoin (plan, pool.formats, wav, [&] (double p) { rising = rising && p >= last; last = p; return true; }).wasOk()
                       && wav.existsAsFile() && rising && last > 0.99,
                   "a join's render reports progress up to the end (" + String (last) + ")");

            g->clips.pop_back();   // a part went away in the meantime
            int id = -1;
            check (applyJoin (j, *g, plan, wav, id).failed() && ! wav.existsAsFile() && g->clips.size() == 1,
                   "a join whose clips changed isn't applied, and its file is deleted");
        }

        engine.setEdit (&edit);
    }

    std::cout << "Note notation (for the AI assistant)" << std::endl;
    {
        namespace nt = lathe::notation;
        auto parsed = [] (const String& text, double bars, double bpb = 4.0, double tempo = 120.0)
        {
            std::vector<nt::Note> out;
            auto r = nt::parse (text, { bpb, tempo, bars * bpb }, out);
            return std::make_pair (r, out);
        };
        auto count = [] (const std::vector<nt::Note>& v, int pitch)
        {
            return (int) std::count_if (v.begin(), v.end(), [pitch] (auto& n) { return n.pitch == pitch; });
        };
        auto find = [] (const std::vector<nt::Note>& v, int pitch, int nth) -> nt::Note
        {
            for (auto& n : v)
                if (n.pitch == pitch && nth-- == 0)
                    return n;
            return { -1, -1.0, 0.0, 0 };
        };
        auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-6; };

        {
            auto [r, v] = parsed ("grid 16\nkick   x... ..x. x... ....\nsnare  .... x... .... x..o\nhat    8.6. 9.6. 8.6. 9.67  # a comment", 1);
            check (r.wasOk() && count (v, 36) == 3 && count (v, 38) == 3 && count (v, 42) == 9
                       && near (find (v, 36, 1).start, 1.5) && near (find (v, 36, 0).length, 0.25)
                       && find (v, 42, 0).velocity == 113 && find (v, 42, 1).velocity == 85 && find (v, 38, 2).velocity == 45,
                   "grid lines: one step per character, x X o and 1-9 velocities (" + r.getErrorMessage() + ")");
        }
        {
            auto [r, v] = parsed ("kick x... ..x. x... ....", 4);
            check (r.wasOk() && count (v, 36) == 12 && near (v.back().start, 14.0), "a one-bar line loops to fill the range");
        }
        {
            auto [r, v] = parsed ("bass: c2:110 ~ [c2:80 c2:70-6ms] ~ | f1:105=2 _ ~ g1:90+4ms", 2);
            const auto a = find (v, 48, 0), b = find (v, 48, 1), c = find (v, 48, 2), f = find (v, 41, 0), g = find (v, 43, 0);
            check (r.wasOk() && v.size() == 5 && a.velocity == 110 && near (a.length, 1.0) && near (b.start, 2.0) && near (b.length, 0.5)
                       && near (c.start, 2.5 - 0.012) && c.velocity == 70 && near (f.start, 4.0) && near (f.length, 2.0)
                       && near (g.start, 7.008) && g.velocity == 90,
                   "token lines: steps split the bar, [ ] shares a step, :velocity, ms timing, =length (" + r.getErrorMessage() + ")");
        }
        {
            auto [r, v] = parsed ("keys: [c3,e3,g3] _ _ ~ | <[a2,c3,e3] [f2,a2,c3]> _ _ ~", 4);
            check (r.wasOk() && v.size() == 12 && near (find (v, 64, 0).length, 3.0) && near (find (v, 57, 0).start, 4.0)
                       && count (v, 53) == 1 && near (find (v, 53, 0).start, 12.0) && near (find (v, 53, 0).length, 3.0),
                   "chords, holds, and < > taking turns each time the line plays");
        }
        {
            auto [r, v] = parsed ("hat: [x x x x]*2 | x*4 X:90+10%", 2);
            check (r.wasOk() && count (v, 42) == 13 && near (v[1].start, 0.5) && v.back().velocity == 90 && near (v.back().start, 6.2),
                   "*n repeats within a step; % is a share of the note's own step (" + r.getErrorMessage() + ")");
        }
        {
            auto [r, v] = parsed ("swing 60%\nhat xxxx xxxx xxxx xxxx", 1);
            auto [r2, v2] = parsed ("swing 62% 8\nhat x.x. x.x. x.x. x.x.", 1);
            check (r.wasOk() && near (v[0].start, 0.0) && near (v[1].start, 0.3) && near (v[2].start, 0.5)
                       && r2.wasOk() && near (v2[1].start, 0.62),
                   "swing moves every second 16th (or 8th)");
        }
        {
            const String h = "humanize 10ms 10vel seed 3\nhat xxxx xxxx xxxx xxxx\nsnare: x+0ms:77";
            auto [r1, v1] = parsed (h, 1);
            auto [r2, v2] = parsed (h, 1);
            auto [r3, v3] = parsed (h.replace ("seed 3", "seed 4"), 1);
            bool same = v1.size() == v2.size(), differs = false, moved = false;
            for (size_t k = 0; same && k < v1.size(); ++k)
            {
                same = near (v1[k].start, v2[k].start) && v1[k].velocity == v2[k].velocity;
                differs = differs || ! near (v1[k].start, v3[k].start) || v1[k].velocity != v3[k].velocity;
                moved = moved || (v1[k].pitch == 42 && v1[k].start > 0.01 && ! near (std::fmod (v1[k].start, 0.25), 0.0));
            }
            const auto snare = find (v1, 38, 0);
            check (r1.wasOk() && same && differs && moved && near (snare.start, 0.0) && snare.velocity == 77,
                   "humanize: the same seed gives the same notes, and a note's own timing and velocity are left alone");
        }
        {
            auto [r, v] = parsed ("36 x... .... x... ....\nC3 x.x. x.x. x.x. x.x.", 1);
            auto [r7, v7] = parsed ("kick x... ..x. x... ..", 2, 3.5);
            check (r.wasOk() && count (v, 36) == 2 && count (v, 60) == 8 && r7.wasOk() && count (v7, 36) == 6 && near (v7[3].start, 3.5),
                   "lanes by number or note name; 7/8 has 14 steps a bar");
        }
        {
            auto err = [&] (const String& text, double bars, const String& expected)
            {
                auto [r, v] = parsed (text, bars);
                return r.failed() && v.empty() && r.getErrorMessage().contains (expected);
            };
            check (err ("kick x... x... x... x...\nhat x.x. x.x. | x.x. x.x. x.x.", 2, "Line 2 (hat), bar 1: 8 steps")
                       && err ("bass: c2 q3 ~", 1, "\"q3\" isn't a note")
                       && err ("kick x... x... x... x... | x... x... x... x... | x... x... x... x...", 2, "the line is 3 bars")
                       && err ("x ~ x ~", 1, "no drum or pitch label")
                       && err ("lead: c3:200", 1, "velocity after : must be 1-127")
                       && err ("lead: c3+8", 1, "say ms or %")
                       && err ("# only a comment", 1, "no notes"),
                   "mistakes say the line, label, bar and what was expected, and give no notes");
        }

        {
            const String h = "humanize 10ms 12vel all seed 5\nlead: c3:80+4ms c3:80+4ms c3:80+4ms c3:80+4ms c3:80+4ms c3:80+4ms c3:80+4ms c3:80+4ms\n"
                             "humanize 10ms 12vel seed 5\nbass: c1:80+4ms c1:80+4ms c1:80+4ms c1:80+4ms";
            auto [r, v] = parsed (h, 1);
            bool velocities = false, timing = false, inside = true, keptLeft = true;
            for (auto& n : v)
            {
                const double written = std::round (n.start * 2.0) / 2.0 + 0.008;   // 8ths, +4ms at 120 BPM
                if (n.pitch == 60)
                {
                    velocities = velocities || n.velocity != 80;
                    timing = timing || ! near (n.start, written);
                    inside = inside && std::abs (n.velocity - 80) <= 12 && std::abs (n.start - written) <= 0.02 + 1.0e-9;
                }
                else
                {
                    keptLeft = keptLeft && n.velocity == 80 && near (n.start, std::round (n.start) + 0.008);
                }
            }
            auto [r2, v2] = parsed ("humanize 10ms 12vel all\nhumanize off\nlead: c3:80+4ms", 1);
            check (r.wasOk() && velocities && timing && inside && keptLeft && r2.wasOk() && v2[0].velocity == 80 && near (v2[0].start, 0.008),
                   "humanize ... all also varies a note's own velocity and timing, around what it set; without all, or after off, they're kept ("
                       + r.getErrorMessage() + ")");
        }

        {
            // Chord symbols: {Am7} is A3 C4 E4 G4 (root in octave 3, C3 = middle C), an octave may follow.
            auto pitchesAt = [] (const std::vector<nt::Note>& v, double beat)
            {
                std::vector<int> p;
                for (auto& n : v)
                    if (std::abs (n.start - beat) < 1.0e-6)
                        p.push_back (n.pitch);
                std::sort (p.begin(), p.end());
                return p;
            };
            auto [r, v] = parsed ("keys: {Am7} _ {Fmaj7} _", 1);
            check (r.wasOk() && pitchesAt (v, 0.0) == std::vector<int> { 69, 72, 76, 79 } && pitchesAt (v, 2.0) == std::vector<int> { 65, 69, 72, 76 }
                       && std::all_of (v.begin(), v.end(), [] (auto& n) { return std::abs (n.length - 2.0) < 1.0e-6; }),
                   "chord symbols: {Am7} and {Fmaj7} play their notes together, held with _ (" + r.getErrorMessage() + ")");
            auto [r2, v2] = parsed ("keys: {Am7}2:80 {C/E} {G6} {Bbsus4}", 1);
            check (r2.wasOk() && pitchesAt (v2, 0.0) == std::vector<int> { 57, 60, 64, 67 }
                       && std::all_of (v2.begin(), v2.end(), [] (auto& n) { return n.start > 0.5 || n.velocity == 80; })
                       && pitchesAt (v2, 1.0) == std::vector<int> { 52, 60, 64, 67 } && pitchesAt (v2, 2.0) == std::vector<int> { 67, 71, 74, 76 }
                       && pitchesAt (v2, 3.0) == std::vector<int> { 70, 75, 77 },
                   "an octave and a velocity after the brace, a slash bass below the chord, 6 and sus chords (" + r2.getErrorMessage() + ")");
            auto [r3, v3] = parsed ("keys: <{Am7} {Dm7}> _ _ _", 2);
            check (r3.wasOk() && pitchesAt (v3, 0.0) == std::vector<int> { 69, 72, 76, 79 } && pitchesAt (v3, 4.0) == std::vector<int> { 62, 65, 69, 72 },
                   "chord symbols take turns inside < >");
            auto [r4, v4] = parsed ("lead: G6", 1);
            check (r4.wasOk() && v4.size() == 1 && v4[0].pitch == 103, "without braces, G6 is still the note G6");
            // After the brace, "-" and a digit is an octave when nothing but a break or a suffix follows the
            // digit, and an offset otherwise ("-6ms").
            auto [r5, v5] = parsed ("keys: {C}-1", 1);
            check (r5.wasOk() && pitchesAt (v5, 0.0) == std::vector<int> { 12, 16, 19 },
                   "{C}-1 is C major with its root in octave -1 (" + r5.getErrorMessage() + ")");
            auto [r6, v6] = parsed ("keys: ~ {C}-6ms", 1);
            check (r6.wasOk() && pitchesAt (v6, 2.0 - 0.012) == std::vector<int> { 60, 64, 67 },
                   "{C}-6ms is C major in octave 3, 6 ms early (" + r6.getErrorMessage() + ")");
            auto [r7, v7] = parsed ("keys: {C}-1:80", 1);
            check (r7.wasOk() && pitchesAt (v7, 0.0) == std::vector<int> { 12, 16, 19 }
                       && std::all_of (v7.begin(), v7.end(), [] (auto& n) { return n.velocity == 80; }),
                   "{C}-1:80 is octave -1 at velocity 80 (" + r7.getErrorMessage() + ")");
            // Every quality chordPitches knows, on C3 (60): the notes it plays, as steps from the root.
            {
                const std::vector<std::pair<String, std::vector<int>>> qualities {
                    { "", { 0, 4, 7 } }, { "maj", { 0, 4, 7 } }, { "m", { 0, 3, 7 } }, { "min", { 0, 3, 7 } },
                    { "dim", { 0, 3, 6 } }, { "aug", { 0, 4, 8 } }, { "+", { 0, 4, 8 } }, { "5", { 0, 7 } },
                    { "sus2", { 0, 2, 7 } }, { "sus4", { 0, 5, 7 } }, { "sus", { 0, 5, 7 } },
                    { "6", { 0, 4, 7, 9 } }, { "m6", { 0, 3, 7, 9 } },
                    { "7", { 0, 4, 7, 10 } }, { "maj7", { 0, 4, 7, 11 } }, { "M7", { 0, 4, 7, 11 } }, { "m7", { 0, 3, 7, 10 } },
                    { "mmaj7", { 0, 3, 7, 11 } }, { "m7b5", { 0, 3, 6, 10 } }, { "dim7", { 0, 3, 6, 9 } }, { "7sus4", { 0, 5, 7, 10 } },
                    { "add9", { 0, 4, 7, 14 } }, { "madd9", { 0, 3, 7, 14 } },
                    { "9", { 0, 4, 7, 10, 14 } }, { "maj9", { 0, 4, 7, 11, 14 } }, { "m9", { 0, 3, 7, 10, 14 } },
                    { "11", { 0, 4, 7, 10, 14, 17 } }, { "m11", { 0, 3, 7, 10, 14, 17 } }, { "13", { 0, 4, 7, 10, 14, 21 } },
                };
                StringArray wrong;
                for (auto& [quality, steps] : qualities)
                {
                    auto [rq, vq] = parsed ("keys: {C" + quality + "}", 1);
                    std::vector<int> want;
                    for (int st : steps)
                        want.push_back (60 + st);
                    if (! rq.wasOk() || pitchesAt (vq, 0.0) != want)
                        wrong.add ("{C" + quality + "}" + (rq.wasOk() ? String() : ": " + rq.getErrorMessage()));
                }
                check (wrong.isEmpty(), "every chord quality plays its notes on C3 (wrong: " + wrong.joinIntoString (", ") + ")");
            }
            // A root spelled across a C sits where its note name does: {Cb} from Cb3 (59), {B#} from B#3 (72).
            auto [r8, v8] = parsed ("keys: {Cb} {B#}", 1);
            check (r8.wasOk() && pitchesAt (v8, 0.0) == std::vector<int> { 59, 63, 66 } && pitchesAt (v8, 2.0) == std::vector<int> { 72, 76, 79 }
                       && nt::parsePitchName ("Cb3") == 59 && nt::parsePitchName ("B#3") == 72,
                   "{Cb} starts on Cb3 and {B#} on B#3, as the note names do (" + r8.getErrorMessage() + ")");
            auto [r9, v9] = parsed ("keys: {Cb/Eb}", 1);
            check (r9.wasOk() && pitchesAt (v9, 0.0) == std::vector<int> { 51, 59, 63, 66 },
                   "a slash bass still goes just below such a root ({Cb/Eb}: Eb2 under Cb3) (" + r9.getErrorMessage() + ")");
            auto bad = [&] (const String& text, const String& expected)
            {
                auto [rb, vb] = parsed (text, 1);
                return rb.failed() && vb.empty() && rb.getErrorMessage().contains (expected);
            };
            check (bad ("keys: {Hm7}", "start with the root") && bad ("keys: {Amaj13x}", "isn't a chord I know")
                       && bad ("keys: {Am7 ~", "isn't closed") && bad ("keys: {C/H}", "bass note") && bad ("keys: {C}9", "outside MIDI"),
                   "chord symbol mistakes say what's wrong");
        }

        // Round trips: format, parse, and the notes come back.
        auto roundTrip = [&] (std::vector<nt::Note> notes, double bars, double bpb, bool drums, String& text)
        {
            const nt::Context ctx { bpb, 117.0, bars * bpb };
            text = nt::format (notes, ctx, drums);
            std::vector<nt::Note> back;
            if (auto r = nt::parse (text, ctx, back); r.failed() || back.size() != notes.size())
            {
                text << "\n" << r.getErrorMessage() << " (" << (int) back.size() << " of " << (int) notes.size() << " notes)";
                return false;
            }
            auto key = [] (const nt::Note& n) { return std::make_tuple (n.pitch, n.start, n.length, n.velocity); };
            auto sorted = [&] (std::vector<nt::Note> v)
            {
                std::sort (v.begin(), v.end(), [&] (auto& a, auto& b)
                           { return std::abs (a.start - b.start) > 1.0e-4 ? a.start < b.start : a.pitch != b.pitch ? a.pitch < b.pitch : key (a) < key (b); });
                return v;
            };
            notes = sorted (notes);
            back = sorted (back);
            for (size_t k = 0; k < notes.size(); ++k)
                if (notes[k].pitch != back[k].pitch || std::abs (notes[k].start - back[k].start) > 1.0e-4
                    || std::abs (notes[k].length - back[k].length) > 1.0e-4 || notes[k].velocity != back[k].velocity)
                {
                    auto d = [] (const nt::Note& x) { return String (x.pitch) + "@" + String (x.start, 5) + "/" + String (x.length, 5) + ":" + String (x.velocity); };
                    text << "\nfirst difference: " << d (notes[k]) << " came back as " << d (back[k]);
                    return false;
                }
            return true;
        };
        {
            std::vector<nt::Note> beat;
            for (int bar = 0; bar < 16; ++bar)
                for (int s = 0; s < 16; ++s)
                {
                    if (s % 4 == 0)   beat.push_back ({ 36, bar * 4.0 + s * 0.25, 0.25, 100 });
                    if (s % 2 == 0)   beat.push_back ({ 42, bar * 4.0 + s * 0.25, 0.25, s % 4 == 0 ? 113 : 71 });
                }
            String text;
            const bool back = roundTrip (beat, 16, 4.0, true, text);
            check (back && text.length() < 120 && ! text.containsChar ('|'),
                   "16 bars of a steady beat read back as two one-bar grid lines (" + String (text.length()) + " characters):\n" + text);
        }
        Random rnd (7);
        bool allBack = true;
        String failed;
        for (int trial = 0; trial < 400 && allBack; ++trial)
        {
            const bool drums = trial % 2 == 0;
            const double bpb = trial % 3 == 0 ? 3.5 : trial % 5 == 0 ? 3.0 : 4.0;
            const int bars = 1 + rnd.nextInt (4);
            std::vector<nt::Note> notes;
            const int n = 1 + rnd.nextInt (40);
            for (int k = 0; k < n; ++k)
            {
                nt::Note x;
                x.pitch = drums ? (rnd.nextBool() ? 36 + rnd.nextInt (21) : 60) : 36 + rnd.nextInt (48);
                const bool onGrid = rnd.nextInt (4) != 0;
                x.start = onGrid ? std::floor (rnd.nextDouble() * bars * bpb * 4.0) / 4.0
                                 : rnd.nextDouble() * (bars * bpb - 0.001);
                x.length = rnd.nextInt (3) == 0 ? 0.25 : rnd.nextBool() ? 0.5 * (1 + rnd.nextInt (8)) : 0.01 + rnd.nextDouble() * 3.0;
                x.velocity = rnd.nextBool() ? 100 : 1 + rnd.nextInt (127);
                notes.push_back (x);
            }
            String text;
            if (! roundTrip (notes, bars, bpb, drums, text))
            {
                allBack = false;
                failed = "trial " + String (trial) + (drums ? " (drums)" : "") + ", " + String (bpb) + " beats a bar:\n" + text;
            }
        }
        check (allBack, "random parts (drums and melodic, chords, odd timing and lengths, 7/8 and 3/4) come back exactly " + failed);

        {
            // A snare humanized a little early on the bar line: bar 2's first step, a little before it.
            std::vector<nt::Note> notes { { 38, 1.0, 0.25, 100 }, { 38, 3.0, 0.25, 100 }, { 38, 4.0 - 0.012, 0.25, 100 }, { 38, 7.0, 0.25, 100 } };
            String text;
            const bool back = roundTrip (notes, 2, 4.0, true, text);
            const auto bar2 = text.fromFirstOccurrenceOf ("|", false, false).trim();
            check (back && bar2.startsWith ("x-") && ! text.contains ("+9"),
                   "a hit just before a bar line reads back on the next bar's first step with a - offset:\n" + text);
            std::vector<nt::Note> last { { 38, 8.0 - 0.012, 0.25, 100 } };
            check (roundTrip (last, 2, 4.0, true, text) && text.contains ("+"), "...but in the last bar it stays where it is:\n" + text);
        }
        {
            // Hats on every 16th with swing 60%, a kick straight; a lead on swung 8ths.
            std::vector<nt::Note> notes;
            for (int s = 0; s < 32; ++s)
                notes.push_back ({ 42, s * 0.25 + (s % 2 == 1 ? 0.05 : 0.0), 0.25, s % 4 == 0 ? 113 : 71 });
            String text;
            bool back = roundTrip (notes, 2, 4.0, true, text);
            check (back && text.contains ("swing 60%") && text.contains ("hat") && ! text.contains ("%:") && ! text.contains ("+"),
                   "a swung hat line reads back as swing and a plain grid:\n" + text);
            notes.push_back ({ 49, 0.0, 0.25, 100 });
            notes.push_back ({ 49, 2.25, 0.25, 100 });   // an off-beat crash that isn't swung (its lane comes after the hat's)
            back = roundTrip (notes, 2, 4.0, true, text);
            check (back && text.contains ("swing 60%") && text.contains ("swing off"), "a straight lane after a swung one turns swing off first:\n" + text);

            std::vector<nt::Note> lead;
            for (int k = 0; k < 8; ++k)
                lead.push_back ({ 60 + k, k * 0.5 + (k % 2 == 1 ? 0.12 : 0.0), 0.25, 100 });
            back = roundTrip (lead, 1, 4.0, false, text);
            check (back && text.contains ("swing 62% 8") && ! text.contains ("+"), "swung 8ths on a melodic part read back as swing 62% 8:\n" + text);

            std::vector<nt::Note> loose;
            for (int s = 0; s < 16; ++s)
                loose.push_back ({ 42, s * 0.25 + (s % 2 == 1 ? 0.05 + 0.001 * s : 0.0), 0.25, 100 });
            back = roundTrip (loose, 1, 4.0, true, text);
            check (back && ! text.contains ("swing"), "off-beats moved by different amounts aren't called swing:\n" + text);

            std::vector<nt::Note> seven;
            for (int s = 0; s < 14; ++s)
                seven.push_back ({ 42, s * 0.25 + (s % 2 == 1 ? 0.04 : 0.0), 0.25, 100 });
            back = roundTrip (seven, 1, 3.5, true, text);
            check (back && text.contains ("swing 58%"), "swing in 7/8:\n" + text);
        }
    }

    std::cout << "AI assistant (MCP)" << std::endl;
    {
        using namespace lathe::assistant;
        const auto k1 = makeToken(), k2 = makeToken();
        check (k1.length() == 64 && k1.containsOnly ("0123456789abcdef") && k1 != k2, "keys are 256 random bits, different every time");
        check (tokensMatch (k1, k1) && ! tokensMatch (k1, k2) && ! tokensMatch (k1, k1.dropLastCharacters (1)) && ! tokensMatch ({}, {}),
               "keys compare exactly (and an empty key never matches)");

        Edit e;
        e.tempo = 120.0;
        engine.setEdit (&e);
        auto gen = e.addTrack (TrackKind::midi, "Dice");
        {
            auto slot = std::make_shared<PluginSlot>();
            slot->description.name = "Gen";
            slot->instance = std::make_unique<NoteGenerator> (-1, -1);
            gen->plugins.push_back (slot);
            Clip c;
            c.id = e.newId();
            c.kind = ClipKind::midi;
            c.start = 4.0;   // bar 2
            c.length = 8.0;
            c.notes = { { 64, 2.0, 1.0, 1.0f }, { 60, 0.0, 0.5, 0.5f }, { 72, 9.0, 1.0, 0.8f } };   // the last is past the clip end
            gen->clips.push_back (c);
        }
        auto synth = e.addTrack (TrackKind::midi, "Synth");
        {
            auto slot = std::make_shared<PluginSlot>();
            slot->description.name = "Eater";
            slot->description.isInstrument = true;
            slot->instance = std::make_unique<NoteEater>();
            synth->plugins.push_back (slot);
        }
        synth->input.track = gen->id;
        engine.rebuild();

        Tools tools (e, engine);
        check (tools.findTrack ("synth") == synth && tools.findTrack (gen->id) == gen && tools.findTrack (String (gen->id)) == gen
               && tools.findTrack ("Master") == e.master && tools.findTrack ("nope") == nullptr,
               "finds tracks by name (any case), id and \"Master\"");

        const auto problems = tools.findProblems().joinIntoString ("\n");
        check (problems.contains ("\"Synth\" takes its input from \"Dice\", but only plays it while armed"),
               "explains that a track fed by another only plays it while armed");
        check (problems.contains ("\"Dice\"'s clips go into Gen"), "warns that a generator hides the clips it's fed");
        check (! problems.contains ("\"Dice\" has no instrument"), "a generator feeding another track isn't called silent");
        synth->monitor = (int) Monitor::in;
        gen->plugins[0]->bypassed = true;
        const auto after = tools.findProblems().joinIntoString ("\n");
        check (! after.contains ("only plays it while armed") && ! after.contains ("clips go into"),
               "...and stops once monitoring is In and the generator is bypassed");

        String status;
        auto session = tools.call ("describe_session", var (new DynamicObject()), status);
        const auto sessionText = session["content"][0]["text"].toString();
        const auto sessionJson = JSON::parse (sessionText);
        check (! (bool) session["isError"] && sessionJson["tracks"].size() == 2 && (double) sessionJson["tempo_bpm"] == 120.0
               && sessionJson["tracks"][1]["input"].toString() == "from track \"Dice\"" && sessionJson["tracks"][0]["plugins"][0]["role"].toString() == "note generator",
               "describe_session lists the tracks, their inputs and plug-in roles");

        // --- Working together: the assistant is told what the person changed, and can be paused
        {
            AppContext actx { e, engine, host, pool, props };
            StringArray said;
            actx.showStatus = [&] (const String& st) { said.add (st); };
            assistant::Service svc (actx);
            int activity = 0;
            svc.onActivity = [&] { ++activity; };
            auto txt = [] (const var& r)
            {
                StringArray parts;
                if (auto* c = r["content"].getArray())
                    for (auto& x : *c)
                        parts.add (x["text"].toString());
                return parts.joinIntoString ("\n");
            };
            auto change = [] (const String& json) { return JSON::parse (R"({"changes":)" + json + "}"); };

            svc.runTool ("describe_session", var (new DynamicObject()));
            check (activity == 1 && svc.isWorking(), "working together: a tool call counts as the assistant working");

            const auto oldName = synth->name;
            synth->name = "Lead";   // the person renames a track between the assistant's calls
            auto r = svc.runTool ("edit_session", change (R"([{"action":"set_mixer","track":"Dice","volume_db":-4}])"));
            check (! (bool) r["isError"] && txt (r).contains ("Lead") && txt (r).contains ("other tracks")
                       && std::abs (gen->volumeDb.load() + 4.0f) < 0.01f,
                   "working together: a change on another track doesn't stop it, but it's mentioned (" + txt (r).substring (0, 200) + ")");

            const bool wasBypassed = gen->plugins[0]->bypassed.load();
            gen->plugins[0]->bypassed = ! wasBypassed;   // now the person changes Dice itself
            r = svc.runTool ("edit_session", change (R"([{"action":"set_mixer","track":"Dice","volume_db":-5}])"));
            check ((bool) r["isError"] && txt (r).contains ("Nothing was changed") && std::abs (gen->volumeDb.load() + 4.0f) < 0.01f,
                   "working together: a change to the same track is held back, saying what the person changed (" + txt (r).substring (0, 160) + ")");
            r = svc.runTool ("edit_session", change (R"([{"action":"set_mixer","track":"Dice","volume_db":-4}])"));
            check (! (bool) r["isError"] && std::abs (gen->volumeDb.load() + 4.0f) < 0.01f,
                   "working together: once told, the same change goes through");

            synth->name = "Lead 2";   // a change elsewhere, but the call changes the whole song
            r = svc.runTool ("edit_session", change (R"([{"action":"set_tempo","bpm":121}])"));
            check ((bool) r["isError"] && std::abs (e.tempo - 120.0) < 0.001, "working together: a song-wide change is held back by any change");
            synth->name = "Lead 3";
            r = svc.runTool ("edit_session", change (R"([{"action":"set_input","track":"Lead 2","from_track":"Dice"}])"));
            check ((bool) r["isError"], "working together: a track it names that's no longer there holds it back");
            gen->plugins[0]->bypassed = wasBypassed;
            svc.runTool ("describe_session", var (new DynamicObject()));

            synth->volumeDb = -9.0f;   // the person rides a fader
            r = svc.runTool ("edit_session", change (R"([{"action":"set_mixer","track":"Dice","pan":0.2}])"));
            check (! (bool) r["isError"] && txt (r).contains ("Since you last looked") && txt (r).contains ("fader"),
                   "working together: a fader the person moved doesn't stop a change, but it's mentioned");

            svc.setPaused (true);
            r = svc.runTool ("describe_session", var (new DynamicObject()));
            check ((bool) r["isError"] && txt (r).contains ("Paused") && svc.isPaused(), "working together: paused, every tool answers that it's paused");
            r = svc.runTool ("edit_session", change (R"([{"action":"set_mixer","track":"Dice","pan":0.5}])"));
            check ((bool) r["isError"] && std::abs (gen->pan.load() - 0.2f) < 0.01f, "working together: and nothing changes while paused");
            svc.setPaused (false);
            r = svc.runTool ("edit_session", change (R"([{"action":"set_mixer","track":"Dice","pan":0.5}])"));
            check (! (bool) r["isError"] && std::abs (gen->pan.load() - 0.5f) < 0.01f, "working together: after Continue it carries on");

            // --- The channel EQ, through edit_session
            svc.runTool ("describe_session", var (new DynamicObject()));
            r = svc.runTool ("edit_session", change (R"([{"action":"set_eq","track":"Dice","band":"bell 1","freq_hz":300,"gain_db":-3,"q":1.4},
                                                          {"action":"set_eq","track":"Dice","band":"Low cut","freq_hz":90}])"));
            const auto& b1 = gen->eq.bands[2];
            const auto& lc = gen->eq.bands[0];
            check (! (bool) r["isError"] && std::abs (b1.freq.load() - 300.0f) < 0.01f && std::abs (b1.gainDb.load() + 3.0f) < 0.01f
                       && std::abs (b1.q.load() - 1.4f) < 0.01f && lc.on.load() && std::abs (lc.freq.load() - 90.0f) < 0.01f
                       && txt (r).contains ("Bell 1 300 Hz -3.0 dB"),
                   "set_eq: a bell cut and a low cut (switched on by setting it) (" + txt (r).substring (0, 200) + ")");
            r = svc.runTool ("edit_session", change (R"([{"action":"set_eq","track":"Dice","band":"high shelf","gain_db":2},
                                                          {"action":"set_eq","track":"Dice","band":"low cut","gain_db":-6}])"));
            check ((bool) r["isError"] && txt (r).contains ("has no gain") && std::abs (gen->eq.bands[4].gainDb.load()) < 0.01f,
                   "set_eq: a cut has no gain, and the whole list is held back (" + txt (r).substring (0, 160) + ")");
            r = svc.runTool ("edit_session", change (R"([{"action":"set_eq","track":"Dice","band":"mid","gain_db":2}])"));
            check ((bool) r["isError"] && txt (r).contains ("bell 1"), "set_eq: an unknown band says which there are");
            check (e.undo() && std::abs (gen->eq.bands[2].gainDb.load()) < 0.01f && ! gen->eq.bands[0].on.load(),
                   "set_eq: one undo takes the assistant's EQ back");
            e.redo();
            check (std::abs (gen->eq.bands[2].gainDb.load() + 3.0f) < 0.01f, "set_eq: and redo brings it back");
            check (e.getDoneSteps().back().byAssistant && e.getDoneSteps().back().label.contains ("Bell 1 300 Hz"),
                   "history: the assistant's change is marked as its own, in its words (" + e.getDoneSteps().back().label + ")");
            const auto described = JSON::parse (txt (svc.runTool ("describe_track", JSON::parse (R"({"track":"Dice"})"))));
            check (described["eq"]["bands"].toString().contains ("Bell 1 300 Hz -3.0 dB"), "describe_track shows the EQ it set");
            gen->eq.reset();
            e.commitUndoStep();
            r = svc.runTool ("edit_session", change (R"([{"action":"add_plugin","track":"master","plugin":"Mastering"},
                                                          {"action":"set_eq","track":"master","before":"Mastering"}])"));
            check (! (bool) r["isError"] && e.master->eqIndex() == 0 && txt (r).contains ("EQ before Mastering"),
                   "set_eq before: the master's EQ goes before Mastering (" + txt (r).substring (0, 240) + ")");
            r = svc.runTool ("edit_session", change (R"([{"action":"set_eq","track":"master","before":"end"}])"));
            check (! (bool) r["isError"] && e.master->eqPosition == -1, "set_eq before end: back after the plug-ins");
            e.undo();
            e.undo();
            check (e.master->plugins.empty() && e.master->eqPosition == -1, "and undo takes Mastering and the move back");

            synth->name = oldName;
            gen->pan = 0.0f;
            gen->volumeDb = 0.0f;
            synth->volumeDb = 0.0f;
        }

        auto args = var (new DynamicObject());
        args.getDynamicObject()->setProperty ("track", "dice");
        args.getDynamicObject()->setProperty ("format", "list");
        const auto notesJson = JSON::parse (tools.call ("get_notes", args, status)["content"][0]["text"].toString());
        const auto* list = notesJson["notes"].getArray();
        check (list != nullptr && list->size() == 2 && (int) (*list)[0]["pitch"] == 60 && (*list)[0]["name"].toString() == "C3"
               && (double) (*list)[0]["start_bar"] == 2.0 && (double) (*list)[1]["start_bar"] == 2.5 && (int) (*list)[0]["velocity"] == 64,
               "get_notes: time order, names (C3 = middle C), song bars, velocity 1-127, nothing past the clip end");
        args.getDynamicObject()->setProperty ("from_bar", 2.25);
        check (JSON::parse (tools.call ("get_notes", args, status)["content"][0]["text"].toString())["notes"].size() == 1, "get_notes from a bar");
        args.getDynamicObject()->setProperty ("track", "Nope");
        check ((bool) tools.call ("get_notes", args, status)["isError"], "an unknown track is an error the AI can read");

        args.getDynamicObject()->setProperty ("track", "Dice");
        const auto trackJson = JSON::parse (tools.call ("describe_track", args, status)["content"][0]["text"].toString());
        check (trackJson["clip_list"].size() == 1 && (int) trackJson["clip_list"][0]["notes"] == 2 && trackJson["feeds"].toString() == "Synth",
               "describe_track lists clips (with note counts) and who it feeds");

        auto from = var (new DynamicObject());
        from.getDynamicObject()->setProperty ("from_bar", 3);
        status = {};
        const auto played = tools.call ("play", from, status);
        check (! (bool) played["isError"] && engine.isPlaying() && std::abs (e.insertMarker - 8.0) < 1.0e-9 && status.contains ("bar 3"),
               "play from bar 3 (and says so in the status bar)");
        runCallbacks (engine, 4);
        status = {};
        tools.call ("stop", var (new DynamicObject()), status);
        check (! engine.isPlaying() && std::abs (e.insertMarker - 8.0) < 1.0e-9 && status.isNotEmpty(), "stop (the insert marker stays)");
        check (tools.call ("stop", var (new DynamicObject()), status)["content"][0]["text"].toString().contains ("wasn't playing")
               && std::abs (e.insertMarker - 8.0) < 1.0e-9, "stop while stopped does nothing (doesn't rewind)");

        auto args2 = [] (std::initializer_list<std::pair<const char*, var>> kv)
        {
            auto o = var (new DynamicObject());
            for (auto& [k, v] : kv)
                o.getDynamicObject()->setProperty (k, v);
            return o;
        };
        auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };

        // --- import_midi: a MIDI file onto new tracks, or onto one track as one clip
        {
            MidiFile mf;
            mf.setTicksPerQuarterNote (480);
            MidiMessageSequence conductor, kick, bass;
            conductor.addEvent (MidiMessage::tempoMetaEvent (625000));   // 96 BPM
            conductor.addEvent (MidiMessage::timeSignatureMetaEvent (4, 4));
            kick.addEvent (MidiMessage::textMetaEvent (3, "Kick"));
            for (int k = 0; k < 4; ++k)
            {
                kick.addEvent (MidiMessage::noteOn (10, 36, (uint8) 100), k * 480.0);
                kick.addEvent (MidiMessage::noteOff (10, 36), k * 480.0 + 120.0);
            }
            bass.addEvent (MidiMessage::textMetaEvent (3, "Bass"));
            bass.addEvent (MidiMessage::noteOn (2, 40, (uint8) 90), 0.0);
            bass.addEvent (MidiMessage::noteOff (2, 40), 960.0);
            bass.addEvent (MidiMessage::controllerEvent (2, 1, 64), 1000.0);
            bass.addEvent (MidiMessage::noteOn (2, 43, (uint8) 90), 4.0 * 480.0 + 480.0);   // bar 2, beat 2
            bass.addEvent (MidiMessage::noteOff (2, 43), 4.0 * 480.0 + 960.0);
            for (auto* sq : { &conductor, &kick, &bass })
            {
                sq->updateMatchedPairs();
                mf.addTrack (*sq);
            }
            const auto midiFile = File::getSpecialLocation (File::tempDirectory).getChildFile ("lathe-test-groove.mid");
            {
                midiFile.deleteFile();
                FileOutputStream os (midiFile);
                mf.writeTo (os, 1);
            }

            const auto contents = midiimport::read (midiFile);
            check (contents.error.isEmpty() && contents.parts.size() == 2 && contents.parts[0].name == "Kick" && contents.parts[1].name == "Bass"
                       && std::abs (contents.tempo - 96.0) < 0.01 && contents.timeSigNum == 4 && contents.parts[1].events.size() == 1
                       && std::abs (contents.parts[1].notes[1].start - 5.0) < 1.0e-9 && std::abs (contents.parts[0].notes[0].length - 0.25) < 1.0e-9,
                   "MIDI file: a part per track, named, in beats, with its tempo, time signature and controllers");

            const int tracksBefore = (int) e.tracks.size();
            e.commitUndoStep();
            auto w = tools.call ("import_midi", args2 ({ { "path", midiFile.getFullPathName() } }), status);
            check (! (bool) w["isError"] && (int) e.tracks.size() == tracksBefore + 2 && e.tracks.back()->name == "Bass"
                       && e.tracks.back()->isMidi() && e.tracks.back()->clips.size() == 1 && std::abs (e.tracks.back()->clips[0].length - 8.0) < 1.0e-9
                       && e.tracks.back()->clips[0].events.size() == 1 && text (w).contains ("96 BPM") && text (w).contains ("no instrument"),
                   "import_midi: a new MIDI track per part, clips to the end of the bar (" + text (w) + ")");
            check (e.undo() && (int) e.tracks.size() == tracksBefore, "import_midi: one undo step");

            auto onto = e.addTrack (TrackKind::midi, "Groove");
            e.commitUndoStep();
            w = tools.call ("import_midi", args2 ({ { "path", midiFile.getFullPathName() }, { "track", "Groove" }, { "bar", 3 } }), status);
            check (! (bool) w["isError"] && (int) e.tracks.size() == tracksBefore + 1 && onto->clips.size() == 1 && onto->clips[0].notes.size() == 6
                       && std::abs (onto->clips[0].start - 8.0) < 1.0e-9,
                   "import_midi onto a track: the whole file as one clip, at the bar given (" + text (w) + ")");
            check ((bool) tools.call ("import_midi", args2 ({ { "path", "relative.mid" } }), status)["isError"]
                       && (bool) tools.call ("import_midi", args2 ({ { "path", midiFile.getFullPathName() }, { "track", "Master" } }), status)["isError"],
                   "import_midi: a relative path or a track that isn't MIDI is refused");

            // A one-track file playing on two channels splits by channel.
            MidiFile flat;
            flat.setTicksPerQuarterNote (96);
            MidiMessageSequence both;
            both.addEvent (MidiMessage::noteOn (10, 38, (uint8) 100), 0.0);
            both.addEvent (MidiMessage::noteOff (10, 38), 24.0);
            both.addEvent (MidiMessage::noteOn (1, 60, (uint8) 100), 96.0);
            both.addEvent (MidiMessage::noteOff (1, 60), 192.0);
            both.updateMatchedPairs();
            flat.addTrack (both);
            MemoryOutputStream mo;
            flat.writeTo (mo, 0);
            MemoryInputStream mi (mo.getData(), mo.getDataSize(), false);
            const auto split = midiimport::read (mi, "Song");
            check (split.parts.size() == 2 && split.parts[0].name == "Song ch 1" && split.parts[1].name == "Song drums",
                   "MIDI file: one track on two channels becomes a part per channel");
            MemoryInputStream junk ("not midi", 8, false);
            check (midiimport::read (junk, "x").error.isNotEmpty(), "MIDI file: something else is refused");

            Array<int> ids;
            check (tools.channelsTouched ("write_notes", args2 ({ { "track", "Groove" } }), ids) && ids == Array<int> { onto->id },
                   "channels touched: write_notes changes its track");
            ids.clear();
            check (! tools.channelsTouched ("edit_session", JSON::parse (R"({"changes":[{"action":"set_eq","track":"Groove","band":"low cut","freq_hz":80},
                                                                                      {"action":"set_tempo","bpm":100}]})"), ids),
                   "channels touched: tempo is song-wide");
            ids.clear();
            check (tools.channelsTouched ("edit_session", JSON::parse (R"({"changes":[{"action":"set_eq","track":"Groove","band":"low cut","freq_hz":80},
                                                                                     {"action":"set_send","track":"Groove","return":"Master","level_db":-6}]})"), ids)
                       && ids.contains (onto->id) && ids.contains (e.master->id),
                   "channels touched: a send names its return too");
            check (! tools.channelsTouched ("import_midi", args2 ({ { "path", "/x.mid" } }), ids), "channels touched: new tracks are song-wide");
            e.removeTrack (onto->id);
            midiFile.deleteFile();
        }

        // --- File shortcuts from a plug-in's window: Cmd/Ctrl+S reaches Lathe, plain keys don't
        {
            int used = 0;
            KeyPress got;
            globalkeys::installCommands ([&] (const KeyPress& k) { got = k; ++used; return k.getTextCharacter() == 's'; });
            const KeyPress save ('s', ModifierKeys::commandModifier, 's');
            const bool saved = globalkeys::handleCommand (save);
            const bool plainKept = ! globalkeys::handleCommand (KeyPress ('s', ModifierKeys(), 's'));   // typing an s
            const bool otherKept = ! globalkeys::handleCommand (KeyPress ('z', ModifierKeys::commandModifier, 'z'));
            globalkeys::installCommands (nullptr);
            const bool goneAfter = ! globalkeys::handleCommand (save);
            check (saved && plainKept && otherKept && goneAfter && used == 2 && got.getTextCharacter() == 'z',
                   "file shortcuts from other windows: Cmd+S is handed on, plain keys aren't, the handler decides the rest");
        }

        // --- Import Folder as New Project: which files, in what order, with what names
        {
            auto dir = File::getSpecialLocation (File::tempDirectory).getChildFile ("lathe-test-stems");
            dir.deleteRecursively();
            dir.createDirectory();
            for (auto n : { "Night Drive_10 Keys.wav", "Night Drive_2 Bass.flac", "Night Drive_1 Kick.wav", "Night Drive_Lead.mid",
                            "._Night Drive_1 Kick.wav", ".DS_Store", "lyrics.pdf" })
                dir.getChildFile (n).replaceWithText ("x");
            dir.getChildFile ("Bounces").createDirectory();
            dir.getChildFile ("Bounces").getChildFile ("Mix.wav").replaceWithText ("x");
            const auto found = stemfolder::find (dir);
            StringArray audio;
            for (auto& f : found.audio) audio.add (f.getFileName());
            const bool files = audio.joinIntoString ("|") == "Night Drive_1 Kick.wav|Night Drive_2 Bass.flac|Night Drive_10 Keys.wav"
                               && found.midi.size() == 1 && found.other == 1;
            const auto names = stemfolder::trackNames (found.audio).joinIntoString ("|");

            auto named = [] (std::initializer_list<const char*> ns)
            {
                Array<File> fs;
                for (auto n : ns) fs.add (File ("/stems").getChildFile (n));
                return stemfolder::trackNames (fs).joinIntoString ("|");
            };
            const bool common  = named ({ "Song - Kick.wav", "Song - Keys.wav" }) == "Kick|Keys";        // not "ick", "eys"
            const bool numbers = named ({ "01 Kick.wav", "02_Snare.wav", "3 - Bass.wav", "4. Keys.wav" }) == "Kick|Snare|Bass|Keys";
            const bool kept    = named ({ "808.wav", "Kick.wav" }) == "808|Kick"                         // no separator: a name
                                 && named ({ "Vox.wav" }) == "Vox"
                                 && named ({ "Take.wav", "Take 2.wav" }) == "Take|Take 2";             // trimming would empty one
            dir.deleteRecursively();
            check (files && names == "Kick|Bass|Keys" && common && numbers && kept,
                   "import folder: stems in name order, hidden and ._ files and subfolders left out, track names trimmed: "
                   + names + (files ? String() : " (files: " + audio.joinIntoString ("|") + ")"));
        }

        // --- Convert to MIDI: a made-up melody and drum part, read back as notes
        {
            const double sr = 44100.0;
            Random rnd (7);
            // A sawtooth melody: E2 (a bass note), G2, a rest, A2 played twice (it dips between),
            // then C4 with vibrato, and a quiet D4.
            struct Part { double start, length, hz, gain, vibrato; };
            const Part parts[] = { { 0.05, 0.30, 82.41, 0.6, 0 }, { 0.36, 0.30, 98.00, 0.6, 0 }, { 0.80, 0.25, 110.0, 0.6, 0 },
                                   { 1.06, 0.25, 110.0, 0.6, 0 }, { 1.45, 0.50, 261.63, 0.6, 0.3 }, { 2.05, 0.30, 293.66, 0.06, 0 } };
            std::vector<float> mel ((size_t) (sr * 2.6), 0.0f);
            for (auto& p : parts)
            {
                double phase = 0.0;
                for (int i = 0; i < (int) (p.length * sr); ++i)
                {
                    const double t = i / sr;
                    const double hz = p.hz * std::pow (2.0, p.vibrato * std::sin (2.0 * MathConstants<double>::pi * 5.5 * t) / 12.0);
                    phase += hz / sr;
                    const double env = jmin (1.0, t / 0.01) * jmin (1.0, (p.length - t) / 0.02);
                    mel[(size_t) (p.start * sr) + (size_t) i] += (float) (p.gain * env * (2.0 * (phase - std::floor (phase)) - 1.0));
                }
            }
            for (auto& s : mel) s += (rnd.nextFloat() - 0.5f) * 0.002f;   // a little noise floor
            const auto notes = audiotomidi::melody (mel.data(), (int) mel.size(), sr);
            StringArray got;
            bool timing = notes.size() == 6;
            for (size_t i = 0; i < notes.size(); ++i)
            {
                got.add (String (notes[i].pitch) + "@" + String (notes[i].start, 3) + "+" + String (notes[i].length, 2) + " v" + String (notes[i].velocity, 2));
                if (timing)
                    timing = std::abs (notes[i].start - parts[i].start) < 0.03 && std::abs (notes[i].length - parts[i].length) < 0.06;
            }
            const bool pitches = notes.size() == 6 && notes[0].pitch == 40 && notes[1].pitch == 43 && notes[2].pitch == 45
                                 && notes[3].pitch == 45 && notes[4].pitch == 60 && notes[5].pitch == 62;
            const bool velocities = notes.size() == 6 && notes[0].velocity > 0.9f && notes[5].velocity < 0.6f && notes[5].velocity > 0.12f;
            check (pitches && timing && velocities, "convert to MIDI, melody: bass and lead pitches, a note played twice, vibrato held as one note: "
                                                     + got.joinIntoString (", "));

            // Drums: a kick (a falling sine), a snare (a 190 Hz tone and noise), a closed hi-hat
            // (bright noise), and a kick with a hat on top, over a quiet room.
            auto kickAt = [&] (std::vector<float>& b, double at, float gain)
            {
                double phase = 0.0;
                for (int i = 0; i < (int) (0.25 * sr); ++i)
                {
                    const double t = i / sr;
                    phase += (50.0 + 70.0 * std::exp (-t * 30.0)) / sr;
                    b[(size_t) (at * sr) + (size_t) i] += gain * (float) (jmin (1.0, (0.25 - t) / 0.01) * std::exp (-t * 14.0) * std::sin (2.0 * MathConstants<double>::pi * phase));
                }
            };
            auto snareAt = [&] (std::vector<float>& b, double at, float gain)
            {
                IIRFilter hp;
                hp.setCoefficients (IIRCoefficients::makeHighPass (sr, 1500.0));
                for (int i = 0; i < (int) (0.2 * sr); ++i)
                {
                    const double t = i / sr;
                    const float noise = hp.processSingleSampleRaw (rnd.nextFloat() * 2.0f - 1.0f);
                    b[(size_t) (at * sr) + (size_t) i] += gain * (float) (jmin (1.0, (0.2 - t) / 0.01) * std::exp (-t * 18.0) * (0.5 * std::sin (2.0 * MathConstants<double>::pi * 190.0 * t) + 0.8 * noise));
                }
            };
            auto hatAt = [&] (std::vector<float>& b, double at, float gain)
            {
                IIRFilter hp1, hp2;
                hp1.setCoefficients (IIRCoefficients::makeHighPass (sr, 7000.0));
                hp2.setCoefficients (IIRCoefficients::makeHighPass (sr, 7000.0));
                for (int i = 0; i < (int) (0.06 * sr); ++i)
                {
                    const double t = i / sr;
                    b[(size_t) (at * sr) + (size_t) i] += gain * (float) std::exp (-t * 60.0)
                        * hp2.processSingleSampleRaw (hp1.processSingleSampleRaw (rnd.nextFloat() * 2.0f - 1.0f));
                }
            };
            std::vector<float> kit ((size_t) (sr * 2.4), 0.0f);
            kickAt (kit, 0.10, 0.9f); hatAt (kit, 0.35, 0.5f); snareAt (kit, 0.60, 0.7f); hatAt (kit, 0.85, 0.25f);
            kickAt (kit, 1.10, 0.9f); hatAt (kit, 1.10, 0.5f); snareAt (kit, 1.60, 0.35f); kickAt (kit, 1.85, 0.45f);
            for (auto& s : kit) s += (rnd.nextFloat() - 0.5f) * 0.001f;
            const auto hits = audiotomidi::drums (kit.data(), (int) kit.size(), sr, false);
            StringArray hitText;
            for (auto& h : hits)
                hitText.add (String (h.pitch) + "@" + String (h.start, 3) + " v" + String (h.velocity, 2));
            struct Want { int pitch; double at; };
            const Want want[] = { { 36, 0.10 }, { 42, 0.35 }, { 38, 0.60 }, { 42, 0.85 }, { 36, 1.10 }, { 42, 1.10 }, { 38, 1.60 }, { 36, 1.85 } };
            bool kitOk = hits.size() == 8;
            for (size_t i = 0; kitOk && i < 8; ++i)
                kitOk = hits[i].pitch == want[i].pitch && std::abs (hits[i].start - want[i].at) < 0.008;
            const bool kitVel = kitOk && hits[0].velocity > 0.9f && hits[7].velocity < hits[0].velocity - 0.1f
                                && hits[6].velocity < hits[2].velocity - 0.1f;
            check (kitOk && kitVel, "convert to MIDI, drums: kick, snare and hi-hat told apart, a kick and hat together, softer hits softer: "
                                    + hitText.joinIntoString (", "));

            // One drum: a snare track, every hit a snare, ghost notes included.
            std::vector<float> sn ((size_t) (sr * 1.5), 0.0f);
            for (int k = 0; k < 4; ++k)
                snareAt (sn, 0.1 + k * 0.3, k == 2 ? 0.15f : 0.7f);
            const auto snares = audiotomidi::drums (sn.data(), (int) sn.size(), sr, true);
            bool allSnare = snares.size() == 4;
            for (auto& h : snares)
                allSnare = allSnare && h.pitch == 38;
            check (allSnare && snares[2].velocity < snares[1].velocity, "convert to MIDI, one drum: every hit the same drum ("
                                                                       + String ((int) snares.size()) + " hits)");

            // What a real kit adds (tuned on a real drum recording): a kick's long boom, a snare's
            // ring and the room, all rising and falling within each wave; a crash on its own (bright,
            // but ringing a little in the snare's band), and a crash on a kick. None of it is a new
            // kick or a snare.
            {
                auto crashAt = [&] (std::vector<float>& b, double at, float gain)
                {
                    IIRFilter hp1, hp2;
                    hp1.setCoefficients (IIRCoefficients::makeHighPass (sr, 4000.0));
                    hp2.setCoefficients (IIRCoefficients::makeHighPass (sr, 4000.0));
                    for (int i = 0; i < (int) (0.6 * sr) && (size_t) (at * sr) + (size_t) i < b.size(); ++i)
                    {
                        const double t = i / sr;
                        const double ring = 0.4 * std::sin (2.0 * MathConstants<double>::pi * 330.0 * t) + 0.25 * std::sin (2.0 * MathConstants<double>::pi * 517.0 * t);
                        b[(size_t) (at * sr) + (size_t) i] += gain * (float) (std::exp (-t * 4.0)
                            * (hp2.processSingleSampleRaw (hp1.processSingleSampleRaw (rnd.nextFloat() * 2.0f - 1.0f)) + ring));
                    }
                };
                auto ringAt = [&] (std::vector<float>& buf, double at, double hz, double decay, float gain, double seconds)
                {
                    for (int i = 0; i < (int) (seconds * sr); ++i)
                    {
                        const double t = i / sr;
                        buf[(size_t) (at * sr) + (size_t) i] += gain * (float) (jmin (1.0, t / 0.005) * std::exp (-t * decay) * std::sin (2.0 * MathConstants<double>::pi * hz * t));
                    }
                };
                std::vector<float> real ((size_t) (sr * 3.4), 0.0f);
                kickAt (real, 0.10, 0.9f);
                ringAt (real, 0.10, 55.0, 3.0, 0.5f, 0.9);      // a kick with a long boom
                snareAt (real, 1.10, 0.8f);
                ringAt (real, 1.10, 185.0, 4.0, 0.25f, 0.8);    // and a snare that rings
                // The room under it all: noise in the snare's band, swelling and dipping 6 dB every
                // 40 ms and flickering 12 dB every few ms.
                {
                    IIRFilter bp;
                    bp.setCoefficients (IIRCoefficients::makeBandPass (sr, 250.0, 1.0));
                    float g = 1.0f, swell = 1.0f;
                    for (int i = (int) (1.16 * sr); i < (int) (1.9 * sr); ++i)
                    {
                        if (i % (int) (0.04 * sr) == 0)
                            swell = swell > 0.75f ? 0.5f : 1.0f;
                        if (i % (int) (0.003 * sr) == 0)
                            g = rnd.nextFloat() < 0.5f ? 1.0f : 0.25f;
                        real[(size_t) i] += 0.3f * swell * g * bp.processSingleSampleRaw (rnd.nextFloat() * 2.0f - 1.0f);
                    }
                }
                crashAt (real, 2.10, 0.5f);
                kickAt (real, 2.90, 0.9f);
                crashAt (real, 2.90, 0.5f);
                for (auto& v : real) v += (rnd.nextFloat() - 0.5f) * 0.001f;
                const auto found = audiotomidi::drums (real.data(), (int) real.size(), sr, false);
                StringArray text;
                for (auto& h : found)
                    text.add (String (h.pitch) + "@" + String (h.start, 3));
                struct Want { int pitch; double at; };
                const Want want[] = { { 36, 0.10 }, { 38, 1.10 }, { 42, 2.10 }, { 36, 2.90 }, { 42, 2.90 } };
                bool ok = found.size() == 5;
                for (size_t i = 0; ok && i < 5; ++i)
                    ok = found[i].pitch == want[i].pitch && std::abs (found[i].start - want[i].at) < 0.012;
                check (ok, "convert to MIDI, a real kit: nothing from a kick's boom, a snare's ring or the room, a crash is a cymbal, alone or on a kick: "
                               + text.joinIntoString (", "));
            }

            // A clip: its own stretch of the file, in beats at the song's tempo.
            const auto wav = File::getSpecialLocation (File::tempDirectory).getChildFile ("lathe-test-melody.wav");
            {
                wav.deleteFile();
                WavAudioFormat format;
                std::unique_ptr<AudioFormatWriter> w (format.createWriterFor (new FileOutputStream (wav), sr, 1, 24, {}, 0));
                AudioBuffer<float> b (1, (int) mel.size());
                b.copyFrom (0, 0, mel.data(), (int) mel.size());
                w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            }
            AudioFormatManager formats;
            formats.registerBasicFormats();
            Clip clip;
            clip.kind = ClipKind::audio;
            clip.file = wav;
            clip.sourceOffset = (int64) (0.70 * sr);     // starts at the rest before the two A2s
            clip.length = 1.0 * 120.0 / 60.0;            // a second at 120 BPM
            const auto r = audiotomidi::convertClip (clip, audiotomidi::Kind::melody, 120.0, formats);
            const bool clipOk = r.error.isEmpty() && r.notes.size() >= 3 && r.notes[0].pitch == 45 && r.notes[1].pitch == 45
                                && std::abs (r.notes[0].start - 0.2) < 0.06 && r.notes.back().start + r.notes.back().length <= clip.length + 1.0e-9;
            AudioFormatManager none;
            const auto unreadable = audiotomidi::convertClip (clip, audiotomidi::Kind::melody, 120.0, none);

            // The assistant's tool: a new MIDI track right under the audio one, one undo step.
            auto vox = e.addTrack (TrackKind::audio, "Lead Vox");
            Clip whole = clip;
            whole.id = e.newId();
            whole.name = "Take 1";
            whole.sourceOffset = 0;
            whole.start = 8.0;
            whole.length = 2.6 * e.tempo / 60.0;
            vox->clips.push_back (whole);
            e.changed();
            const int before = (int) e.tracks.size();
            auto cr = tools.call ("convert_to_midi", args2 ({ { "track", "Lead Vox" }, { "kind", "melody" } }), status);
            int voxAt = -1;
            for (size_t k = 0; k < e.tracks.size(); ++k)
                if (e.tracks[k]->id == vox->id) voxAt = (int) k;
            auto made = voxAt >= 0 && voxAt + 1 < (int) e.tracks.size() ? e.tracks[(size_t) voxAt + 1] : nullptr;
            const bool toolOk = made != nullptr && made->name == "Lead Vox MIDI" && made->isMidi() && made->clips.size() == 1
                                && made->clips[0].start == 8.0 && made->clips[0].name == "Take 1" && made->clips[0].notes.size() == 6
                                && (int) e.tracks.size() == before + 1;
            const bool undone = e.undo() && (int) e.tracks.size() == before;
            const auto wrong = tools.call ("convert_to_midi", args2 ({ { "track", "Lead Vox" }, { "kind", "chords" } }), status);
            e.removeTrack (vox->id);
            e.changed();
            check (toolOk && undone && text (wrong).contains ("kind must be"),
                   "convert_to_midi: a MIDI track under the audio one, a clip per clip, one undo step (" + text (cr).upToFirstOccurrenceOf ("\n", false, false) + ")");
            wav.deleteFile();
            audiotomidi::Kind kind;
            check (clipOk && unreadable.error.isNotEmpty() && audiotomidi::parseKind ("one drum", kind) && kind == audiotomidi::Kind::oneDrum,
                   "convert to MIDI, a clip: from its offset, in beats, cut at its end (" + String ((int) r.notes.size()) + " notes"
                   + (r.notes.empty() ? String() : ", first " + String (r.notes[0].pitch) + " at beat " + String (r.notes[0].start, 2)) + ")");
        }

        // --- MIDI export: what the clips play, read back by the importer
        {
            auto lead = e.addTrack (TrackKind::midi, "Lead");
            lead->midiChannel = 3;
            Clip c;
            c.id = e.newId();
            c.kind = ClipKind::midi;
            c.name = "Hook";
            c.start = 4.0;
            c.length = 4.0;
            c.notes = { { 60, 0.0, 1.0, 0.8f }, { 62, 1.0, 4.0, 0.5f }, { 67, 2.0, 1.0, 1.0f }, { 67, 3.0, 1.0, 1.0f }, { 64, 5.0, 1.0, 0.8f } };
            MidiEvent cc;
            cc.beat = 0.5;
            cc.size = 3;
            cc.data[0] = 0xb0; cc.data[1] = 1; cc.data[2] = 90;
            c.events.push_back (cc);
            lead->clips.push_back (c);
            auto empty = e.addTrack (TrackKind::midi, "Empty");

            // The test song has other MIDI tracks: keep just Lead (and check Empty was left out).
            auto all = midiexport::songItems (e);
            std::vector<midiexport::Item> items;
            bool emptyListed = false;
            for (auto& it : all)
            {
                if (it.name == "Lead")
                    items.push_back (it);
                emptyListed = emptyListed || it.name == "Empty";
            }
            check (items.size() == 1 && items[0].channel == 3 && ! emptyListed && midiexport::countNotes (items) == 4,
                   "MIDI export: MIDI tracks with notes, counting only notes the clip plays");

            MemoryOutputStream mo;
            midiexport::build (e, items, 0.0, "Song").writeTo (mo, 1);
            MemoryInputStream mi (mo.getData(), mo.getDataSize(), false);
            const auto back = midiimport::read (mi, "x");
            const auto* p = back.parts.empty() ? nullptr : &back.parts[0];
            check (back.error.isEmpty() && back.parts.size() == 1 && p->name == "Lead" && p->channel == 3 && p->notes.size() == 4
                       && std::abs (back.tempo - e.tempo) < 0.01 && back.timeSigNum == e.timeSigNum && back.timeSigDen == e.timeSigDen
                       && std::abs (p->notes[0].start - 4.0) < 1.0e-9 && std::abs (p->notes[1].length - 3.0) < 1.0e-9
                       && std::abs (p->notes[0].velocity - 102.0f / 127.0f) < 0.01f
                       && std::abs (p->notes[2].length - 1.0) < 1.0e-9 && std::abs (p->notes[3].start - 7.0) < 1.0e-9
                       && p->events.size() == 1 && std::abs (p->events[0].beat - 4.5) < 1.0e-9 && (p->events[0].data[0] & 0x0f) == 2,
                   "MIDI export: notes, lengths cut at the clip's end, repeats, velocity, a controller on the track's channel, tempo and meter come back");

            const auto out = File::getSpecialLocation (File::tempDirectory).getChildFile ("lathe-test-export.mid");
            out.deleteFile();
            auto w = tools.call ("export_midi", args2 ({ { "track", "Lead" }, { "clip", c.id }, { "path", out.getFullPathName() } }), status);
            const auto oneClip = midiimport::read (out);
            check (! (bool) w["isError"] && out.existsAsFile() && oneClip.parts.size() == 1 && std::abs (oneClip.parts[0].notes[0].start) < 1.0e-9
                       && text (w).contains ("4 notes"),
                   "export_midi: one clip, from the bar it starts in (" + text (w) + ")");
            check ((bool) tools.call ("export_midi", args2 ({ { "track", "Lead" }, { "path", out.getFullPathName() } }), status)["isError"]
                       && (bool) tools.call ("export_midi", args2 ({ { "track", "Empty" }, { "path", out.getFullPathName() + "2" } }), status)["isError"]
                       && (bool) tools.call ("export_midi", args2 ({ { "clip", c.id } }), status)["isError"]
                       && (bool) tools.call ("export_midi", args2 ({ { "track", "Master" } }), status)["isError"],
                   "export_midi: never replaces a file; a track with no notes, a clip without its track, or a track that isn't MIDI is refused");
            check (midiexport::fileNameFor ("Verse / Chorus") == "Verse - Chorus" && midiexport::fileNameFor ("  ") == "MIDI",
                   "MIDI export: names made safe for files");
            out.deleteFile();
            e.removeTrack (lead->id);
            e.removeTrack (empty->id);
        }

        // --- write_notes says when a swing line moved nothing
        {
            auto sw = e.addTrack (TrackKind::midi, "Swung");
            auto w = tools.call ("write_notes", args2 ({ { "track", "Swung" }, { "from_bar", 1 }, { "to_bar", 2 },
                                                         { "pattern", "swing 60%\nhat x.x.x.x.x.x.x.x." } }), status);
            check (! (bool) w["isError"] && text (w).contains ("moved no notes") && text (w).contains ("swing 60% 8"),
                   "write_notes: swinging 16ths in an 8th-note part is pointed out, with the fix (" + text (w) + ")");
            w = tools.call ("write_notes", args2 ({ { "track", "Swung" }, { "from_bar", 1 }, { "to_bar", 2 },
                                                    { "pattern", "swing 60% 8\nhat x.x.x.x.x.x.x.x." } }), status);
            check (! (bool) w["isError"] && ! text (w).contains ("Check:"), "write_notes: a swing that moves notes says nothing");
            StringArray warnings;
            std::vector<notation::Note> out;
            notation::parse ("hat x...x...x...x...\nswing 58%", { 4.0, 120.0, 4.0 }, out, nullptr, &warnings);
            check (warnings.size() == 1 && warnings[0].contains ("no notes come after it"), "notation: a swing line at the end is pointed out");
            e.removeTrack (sw->id);
        }

        // --- write_notes: a four-on-the-floor bar, repeated
        {
            auto beat = e.addTrack (TrackKind::midi, "Beat");
            auto noteOf = [&] (var pitch, double bar, int velocity = 100)
            {
                return args2 ({ { "pitch", pitch }, { "start_bar", bar }, { "velocity", velocity } });
            };
            Array<var> bar1;
            for (int k = 0; k < 4; ++k)
                bar1.add (noteOf (36, 1.0 + k * 0.25));
            bar1.add (noteOf ("D1", 1.25));   // 38, the snare
            bar1.add (noteOf ("F#1", 1.125, 80));   // 42, a hat on the off-beat
            e.commitUndoStep();
            auto w = tools.call ("write_notes", args2 ({ { "track", "beat" }, { "from_bar", 1 }, { "to_bar", 2 },
                                                         { "notes", bar1 }, { "repeat", 4 } }), status);
            check (! (bool) w["isError"] && beat->clips.size() == 1 && beat->clips[0].notes.size() == 24
                       && std::abs (beat->clips[0].length - 16.0) < 1.0e-9 && text (w).contains ("Wrote 24 notes"),
                   "write_notes: one clip, four bars, 24 notes (" + text (w) + ")");
            if (beat->clips.size() == 1 && beat->clips[0].notes.size() == 24)
            {
                auto& n = beat->clips[0].notes;
                int kicks = 0, snares = 0, hats = 0;
                for (auto& x : n)
                    (x.pitch == 36 ? kicks : x.pitch == 38 ? snares : x.pitch == 42 ? hats : kicks) += 1;
                check (kicks == 16 && snares == 4 && hats == 4 && std::abs (n.back().start - 15.0) < 1.0e-9
                           && std::abs (n[0].length - 0.25) < 1.0e-9 && std::abs (n[0].velocity - 100.0f / 127.0f) < 1.0e-4,
                       "notes by number and name (C3 = middle C), repeated a bar apart, 16th notes by default");
            }

            Array<var> one { noteOf (39, 2.5) };
            w = tools.call ("write_notes", args2 ({ { "track", "Beat" }, { "from_bar", 2 }, { "to_bar", 3 }, { "notes", one }, { "mode", "add" } }), status);
            check (! (bool) w["isError"] && beat->clips.size() == 1 && beat->clips[0].notes.size() == 25, "mode add joins the clip that's there");

            w = tools.call ("write_notes", args2 ({ { "track", "Beat" }, { "from_bar", 2 }, { "to_bar", 3 }, { "notes", one } }), status);
            int inBar2 = 0;
            for (auto& c : beat->clips)
                for (auto& x : c.notes)
                    if (c.start + x.start >= 4.0 && c.start + x.start < 8.0) ++inBar2;
            check (! (bool) w["isError"] && beat->clips.size() == 3 && inBar2 == 1, "replace clears those bars first (" + String ((int) beat->clips.size()) + " clips)");

            check ((bool) tools.call ("write_notes", args2 ({ { "track", "Beat" }, { "from_bar", 1 }, { "to_bar", 2 },
                                                              { "notes", Array<var> { noteOf (36, 2.0) } } }), status)["isError"],
                   "a note past to_bar is an error");
            check ((bool) tools.call ("write_notes", args2 ({ { "track", "Beat" }, { "from_bar", 1 }, { "to_bar", 2 },
                                                              { "notes", Array<var> { noteOf ("H2", 1.0) } } }), status)["isError"],
                   "so is a pitch that isn't one");
            e.commitUndoStep();
            e.undo();
            check (beat->clips.size() == 1 && beat->clips[0].notes.size() == 25, "each write is one undo step");
            e.removeTrack (beat->id);
            e.commitUndoStep();
        }

        // --- the notation through the tools: write a pattern, read it back, write that back
        {
            auto pat = e.addTrack (TrackKind::midi, "Pat");
            e.commitUndoStep();
            const String pattern = "grid 16\nkick x... ..x. x... ....\nsnare .... x... .... x..o\n"
                                   "lead: c3:96 ~ [e3 g3:70-6ms] ~ | <a3=2 f3:80+12%> _ ~ c4";
            auto w = tools.call ("write_notes", args2 ({ { "track", "Pat" }, { "from_bar", 1 }, { "to_bar", 5 }, { "pattern", pattern } }), status);
            auto snapshot = [&]
            {
                StringArray out;
                for (auto& c : pat->clips)
                    for (auto& n : c.notes)
                        out.add (String (n.pitch) + "@" + String (c.start + n.start, 4) + "/" + String (n.length, 4) + ":" + String (roundToInt (n.velocity * 127.0f)));
                out.sort (false);
                return out;
            };
            const auto first = snapshot();
            check (! (bool) w["isError"] && first.size() == 24 + 10, "write_notes takes a pattern: lines loop over four bars (" + text (w) + ", "
                   + String (first.size()) + " notes)");
            check (text (w).contains ("Looped to fill bars 1 to 5: kick and snare: 1 bar, played 4 times; lead: 2 bars, played 2 times."),
                   "write_notes says which lines looped, and how many times (" + text (w) + ")");
            const auto back = text (tools.call ("get_notes", args2 ({ { "track", "Pat" } }), status));
            check (back.startsWith ("# \"Pat\", bars 1 to 5") && back.contains ("write_notes from_bar 1, to_bar 5"),
                   "get_notes answers in the notation, saying the bars to write it back over");
            w = tools.call ("write_notes", args2 ({ { "track", "Pat" }, { "from_bar", 1 }, { "to_bar", 5 }, { "pattern", back } }), status);
            check (! (bool) w["isError"] && snapshot() == first, "written back over the same bars, it's the same notes:\n" + back);
            const auto clips = pat->clips.size();
            w = tools.call ("write_notes", args2 ({ { "track", "Pat" }, { "from_bar", 1 }, { "to_bar", 2 }, { "pattern", "hat x..x x..x x..x x.." } }), status);
            check ((bool) w["isError"] && text (w).contains ("Line 1 (hat)") && text (w).contains ("Nothing was changed")
                       && pat->clips.size() == clips && snapshot() == first,
                   "a mistake says where, and nothing is written (" + text (w) + ")");
            w = tools.call ("write_notes", args2 ({ { "track", "Pat" }, { "from_bar", 1 }, { "to_bar", 2 }, { "pattern", "kick x" },
                                                     { "notes", Array<var> { args2 ({ { "pitch", 36 }, { "start_bar", 1.0 } }) } } }), status);
            check ((bool) w["isError"], "pattern or notes, not both");
            check (text (tools.call ("notation_guide", var (new DynamicObject()), status)).contains ("GRID LINES"), "notation_guide gives the reference");
            e.removeTrack (pat->id);
            e.commitUndoStep();
        }

        // --- get_plugin_params / set_plugin_params, on Lathe's own Drums and Delay
        {
            Array<var> plugins { "Drums", "Delay" };
            auto made = tools.call ("edit_session", args2 ({ { "changes", Array<var> { args2 ({ { "action", "add_track" }, { "kind", "midi" },
                                                                                              { "name", "Knobs" }, { "plugins", plugins } }) } } }), status);
            auto knobs = tools.findTrack ("Knobs");
            check (! (bool) made["isError"] && knobs != nullptr && knobs->plugins.size() == 2 && knobs->plugins[0]->instance != nullptr,
                   "a track with Drums and Delay for the settings tools (" + text (made) + ")");
            if (knobs != nullptr && knobs->plugins.size() == 2 && knobs->plugins[0]->instance != nullptr)
            {
                auto* drums = knobs->plugins[0]->instance.get();
                auto paramNamed = [] (AudioPluginInstance& inst, const String& name) -> AudioProcessorParameter*
                {
                    for (auto* p : inst.getParameters())
                        if (p->getName (64) == name)
                            return p;
                    return nullptr;
                };
                auto* kit = paramNamed (*drums, "Kit");
                auto* level = paramNamed (*drums, "Level");

                const auto listed = JSON::parse (text (tools.call ("get_plugin_params", args2 ({ { "track", "knobs" }, { "plugin", "drums" } }), status)));
                var kitInfo;
                for (auto& p : *listed["parameters"].getArray())
                    if (p["name"].toString() == "Kit")
                        kitInfo = p;
                check (listed["plugin"].toString() == "Drums" && kitInfo["value"].toString() == "Simple 909" && kitInfo["id"].toString() == "kit"
                           && kitInfo["choices"].size() == 4 && kitInfo["choices"][1].toString() == "Simple 808",
                       "get_plugin_params lists Drums' Kit with its id, value and choices");
                check (JSON::parse (text (tools.call ("get_plugin_params", args2 ({ { "track", "Knobs" }, { "plugin", 1 }, { "search", "tune" } }), status)))["parameters"].size() == 3,
                       "get_plugin_params: search narrows it, and the plug-in can be given by position");

                auto change = [&] (var param, var value) { return args2 ({ { "param", param }, { "value", value } }); };
                auto setParams = [&] (const String& plugin, Array<var> params)
                {
                    return tools.call ("set_plugin_params", args2 ({ { "track", "Knobs" }, { "plugin", plugin }, { "params", params } }), status);
                };
                status = {};
                auto s = setParams ("Drums", { change ("kit", "simple 808"), change ("Level", -10.0) });
                check (! (bool) s["isError"] && kit != nullptr && kit->getCurrentValueAsText() == "Simple 808"
                           && level != nullptr && level->getCurrentValueAsText().startsWith ("-10")
                           && text (s).contains ("Kit: Simple 909 -> Simple 808") && status.contains ("Drums on Knobs"),
                       "set_plugin_params picks a kit by name and sets a level in dB, and says what each was (" + text (s) + ")");
                s = setParams ("Drums", { change ("Kit", "Simple 606"), change ("Kit", "Simple 9000") });
                check ((bool) s["isError"] && kit->getCurrentValueAsText() == "Simple 808" && text (s).contains ("Simple 707"),
                       "a choice that doesn't exist changes nothing, not even the change before it, and lists the real ones");
                s = setParams ("Drums", { change ("Level", 40.0) });
                check (! (bool) s["isError"] && level->getCurrentValueAsText().startsWith ("+6") && text (s).contains ("outside"),
                       "a number past the range is held at its end, and the reply says so (" + text (s) + ")");
                s = setParams ("Drums", { change ("Snap", "75%") });
                auto* snap = paramNamed (*drums, "Snap");
                check (! (bool) s["isError"] && snap != nullptr && snap->getCurrentValueAsText() == "75%",
                       "a percentage as text on a 0-1 control (" + text (s) + ")");
                s = setParams ("Drums", { change ("tune", 2.0) });
                check ((bool) s["isError"] && text (s).contains ("Kick tune"), "an ambiguous name asks which one");
                s = setParams ("Delay", { change ("Time", 250.0) });
                auto* time = paramNamed (*knobs->plugins[1]->instance, "Time");
                check (! (bool) s["isError"] && time != nullptr && time->getCurrentValueAsText() == "250 ms",
                       "Delay's time in milliseconds (" + text (s) + ")");
                check ((bool) setParams ("Nope", { change ("Time", 1.0) })["isError"], "an unknown plug-in is an error");
            }
            if (knobs != nullptr)
                e.removeTrack (knobs->id);
            e.commitUndoStep();
        }

        // --- new_project / open_project / save_project, with stand-ins for the app's File menu
        {
            const auto pdir = File::getSpecialLocation (File::tempDirectory).getChildFile ("lathe-tools-projects-" + String (Random::getSystemRandom().nextInt64()));
            pdir.getChildFile ("Templates").createDirectory();
            pdir.getChildFile ("Templates").getChildFile ("8-Input Tracking.lathe").replaceWithText ("{}");
            for (auto name : { "Night Drive", "Night Bus", "Teaser 2" })
                pdir.getChildFile (name).getChildFile (String (name) + ".lathe").create();
            const auto oldFile = e.projectFile;
            const auto oldDir = e.workDir;

            StringArray calls;
            tools.project.projectsDir = pdir;
            tools.project.templatesDir = pdir.getChildFile ("Templates");
            tools.project.save = [&] (const File& as) -> String
            {
                const auto f = as == File() ? e.projectFile : as;
                f.getParentDirectory().createDirectory();
                f.replaceWithText (JSON::toString (e.toVar (false)));
                e.projectFile = f;
                e.workDir = f.getParentDirectory();
                e.dirty = false;
                calls.add ("save " + (as == File() ? String ("(here)") : as.getParentDirectory().getFileName() + "/" + as.getFileName()));
                return {};
            };
            tools.project.openProject = [&] (const File& f) -> String
            {
                calls.add ("open " + f.getFileNameWithoutExtension());
                e.projectFile = f;
                e.dirty = false;
                return {};
            };
            tools.project.newProject = [&] (const File& tmpl) -> String
            {
                calls.add ("new " + (tmpl == File() ? String ("(empty)") : tmpl.getFileNameWithoutExtension()));
                e.projectFile = File();
                e.dirty = false;
                return {};
            };

            e.projectFile = File();
            e.dirty = true;
            check ((bool) JSON::parse (text (tools.call ("describe_session", var (new DynamicObject()), status)))["unsaved_changes"],
                   "describe_session says when there are unsaved changes");
            auto r = tools.call ("save_project", args2 ({}), status);
            check ((bool) r["isError"] && text (r).contains ("give it a name") && calls.isEmpty(), "save_project on a never-saved project asks for a name");
            r = tools.call ("save_project", args2 ({ { "name", "Teaser 2" } }), status);
            check ((bool) r["isError"] && text (r).contains ("already a project") && calls.isEmpty(), "...and won't save over another project");
            r = tools.call ("save_project", args2 ({ { "name", "Odd Bounce 7/8" } }), status);
            check (! (bool) r["isError"] && calls.joinIntoString ("|") == "save Odd Bounce 78/Odd Bounce 78.lathe" && ! e.dirty,
                   "save_project with a name saves it as Name/Name.lathe in the projects folder (" + calls.joinIntoString ("|") + ")");
            calls.clear();
            e.dirty = true;
            r = tools.call ("save_project", args2 ({ { "name", "odd bounce 78" } }), status);
            check (! (bool) r["isError"] && calls.joinIntoString ("|") == "save (here)", "its own name again is an ordinary save");

            calls.clear();
            e.dirty = true;
            r = tools.call ("open_project", args2 ({ { "name", "drive" } }), status);
            check ((bool) r["isError"] && text (r).contains ("unsaved changes") && calls.isEmpty(),
                   "open_project won't replace unsaved changes unless told what to do with them");
            r = tools.call ("open_project", args2 ({ { "name", "drive" }, { "unsaved", "save" } }), status);
            check (! (bool) r["isError"] && calls.joinIntoString ("|") == "save (here)|open Night Drive",
                   "unsaved \"save\" saves first, then opens (by a unique part of the name)");
            calls.clear();
            r = tools.call ("open_project", args2 ({ { "name", "night" } }), status);
            check ((bool) r["isError"] && text (r).contains ("Night Bus") && calls.isEmpty(), "an ambiguous name lists what it could be");
            r = tools.call ("open_project", args2 ({}), status);
            check ((bool) r["isError"] && text (r).contains ("Teaser 2"), "without a name it lists the projects");
            r = tools.call ("open_project", args2 ({ { "name", "Night Drive" } }), status);
            check (! (bool) r["isError"] && text (r).contains ("already open") && calls.isEmpty(), "opening what's already open does nothing");

            e.dirty = true;
            r = tools.call ("new_project", args2 ({ { "template", "nope" } }), status);
            check ((bool) r["isError"] && text (r).contains ("8-Input Tracking") && calls.isEmpty(), "new_project names the templates there are");
            // The changes being dropped were autosaved a minute ago; dropping them drops that too,
            // or opening the song again would offer to "recover" them as if Lathe had crashed.
            const auto dropped = pdir.getChildFile ("Dropped/Dropped.lathe");
            dropped.getParentDirectory().createDirectory();
            dropped.replaceWithText ("{}");
            Edit::autosaveFileFor (dropped).replaceWithText ("{}");
            e.projectFile = dropped;
            r = tools.call ("new_project", args2 ({ { "template", "8-input" }, { "unsaved", "discard" } }), status);
            check (! (bool) r["isError"] && calls.joinIntoString ("|") == "new 8-Input Tracking" && text (r).contains ("Untitled"),
                   "new_project from a template, discarding the changes when told to");
            check (dropped.existsAsFile() && ! Edit::autosaveFileFor (dropped).existsAsFile(),
                   "discarding deletes the autosave of the changes, and keeps the saved song");
            calls.clear();
            e.dirty = true;
            r = tools.call ("new_project", args2 ({ { "unsaved", "save" } }), status);
            check ((bool) r["isError"] && text (r).contains ("never been saved") && calls.isEmpty(),
                   "\"save\" on a project that was never saved stops, rather than losing it");

            e.projectFile = oldFile;
            e.workDir = oldDir;
            e.dirty = false;
            tools.project = {};
            pdir.deleteRecursively();
        }

        // --- export_audio: a background render, then the mix's level
        {
            const auto oldDir = e.workDir;
            e.workDir = File::getSpecialLocation (File::tempDirectory).getChildFile ("lathe-tools-export-" + String (Random::getSystemRandom().nextInt64()));
            var immediate;
            auto job = tools.startLongTool ("export_audio", args2 ({ { "from_bar", 1 }, { "to_bar", 2 }, { "stems", true }, { "tail_seconds", 0 } }), immediate);
            check (job != nullptr, "export_audio starts" + (job == nullptr ? " (" + text (immediate) + ")" : String()));
            if (job != nullptr)
            {
                for (int i = 0; i < 6000 && ! job->done.wait (0); ++i)
                    MessageManager::getInstance()->runDispatchLoopUntil (20);
                const auto out = job->done.wait (0) ? JSON::parse (text (job->result)) : var();
                const auto* files = out["files"].getArray();
                check (job->done.wait (0) && ! (bool) job->result["isError"] && files != nullptr && files->size() >= 1
                           && std::abs ((double) (*files)[0]["seconds"] - 2.0) < 0.05 && ((*files)[0].hasProperty ("integrated_lufs") || (*files)[0]["level"].toString() == "silent") && File (out["folder"].toString()).isDirectory(),
                       "export_audio writes to the Exports folder, with lengths and the mix's level ("
                           + (job->done.wait (0) ? text (job->result).substring (0, 300) : String ("still running")) + ")");
                var again;
                check (tools.startLongTool ("export_audio", args2 ({ { "from_bar", 3 }, { "to_bar", 2 } }), again) == nullptr
                           && text (again).contains ("after from_bar"), "bars the wrong way round are an error");
            }
            e.workDir.deleteRecursively();
            e.workDir = oldDir;
        }

        // --- analyze_mix: the same offline render, into the analysis instead of files
        {
            var immediate;
            auto job = tools.startLongTool ("analyze_mix", args2 ({ { "from_bar", 1 }, { "to_bar", 3 }, { "section_bars", 1 } }), immediate);
            check (job != nullptr, "analyze_mix starts" + (job == nullptr ? " (" + text (immediate) + ")" : String()));
            if (job != nullptr)
            {
                for (int i = 0; i < 6000 && ! job->done.wait (0); ++i)
                    MessageManager::getInstance()->runDispatchLoopUntil (20);
                const auto out = job->done.wait (0) ? JSON::parse (text (job->result)) : var();
                const auto* trackList = out["tracks"].getArray();
                const auto* sections = out["sections"].getArray();
                check (job->done.wait (0) && ! (bool) job->result["isError"] && out["bars"].toString() == "1 to 3"
                           && out["mix"].isObject() && trackList != nullptr && trackList->size() == (int) (e.tracks.size() + e.buses.size())
                           && sections != nullptr && sections->size() == 2 && out["masking"].isArray() && out["notes"].isArray(),
                       "analyze_mix reports the mix, every track and return, each bar as a section ("
                           + (job->done.wait (0) ? text (job->result).substring (0, 400) : String ("still running")) + ")");
                var again;
                check (tools.startLongTool ("analyze_mix", args2 ({ { "from_bar", 3 }, { "to_bar", 2 } }), again) == nullptr
                           && text (again).contains ("after from_bar"), "analyze_mix: bars the wrong way round are an error");
            }
        }

        // --- Compare: Before, Now and a reference (compare_mix, and the window's model)
        {
            Compare cmp (engine, e, props);
            tools.compare = &cmp;
            auto waitJob = [] (const std::shared_ptr<Tools::Job>& j)
            {
                for (int i = 0; i < 6000 && j != nullptr && ! j->done.wait (0); ++i)
                    MessageManager::getInstance()->runDispatchLoopUntil (20);
                return j != nullptr && j->done.wait (0);
            };
            auto waitIdle = [&cmp]
            {
                for (int i = 0; i < 6000 && cmp.isBusy(); ++i)
                    MessageManager::getInstance()->runDispatchLoopUntil (20);
                return ! cmp.isBusy();
            };
            const bool oldLoop = e.loopEnabled;
            e.loopEnabled = false;
            // Something to hear: a track playing a tone for the first two bars.
            auto toneTrack = e.addTrack (TrackKind::audio, "Tone");
            {
                const auto toneFile = dir.getChildFile ("compare tone.wav");
                AudioBuffer<float> tone (1, 96000);
                for (int i = 0; i < 96000; ++i)
                    tone.setSample (0, i, 0.3f * (float) std::sin (2.0 * MathConstants<double>::pi * 440.0 * i / 48000.0));
                toneFile.deleteFile();
                std::unique_ptr<OutputStream> stream (toneFile.createOutputStream());
                WavAudioFormat wav;
                auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (24));
                w->writeFromAudioSampleBuffer (tone, 0, 96000);
                w.reset();
                Clip toneClip;
                toneClip.id = e.newId();
                toneClip.kind = ClipKind::audio;
                toneClip.file = toneFile;
                toneClip.start = 0.0;
                toneClip.length = 4.0;
                toneTrack->clips.push_back (toneClip);
                engine.rebuild();
            }

            var immediate;
            auto job = tools.startLongTool ("compare_mix", args2 ({ { "mark_before", true } }), immediate);
            const bool markedOk = job != nullptr && waitJob (job);
            check (markedOk && ! (bool) job->result["isError"] && cmp.get (Compare::before).has()
                       && cmp.get (Compare::before).measures.valid && text (job->result).contains ("Before is set"),
                   "compare_mix mark_before renders and measures Before ("
                       + (markedOk ? text (job->result).substring (0, 200) : immediate.isObject() ? text (immediate) : String ("didn't finish")) + ")");

            e.master->volumeDb = -6.0f;   // the change to hear
            engine.rebuild();
            job = tools.startLongTool ("compare_mix", args2 ({}), immediate);
            const bool ran = job != nullptr && waitJob (job);
            const auto out = ran ? JSON::parse (text (job->result)) : var();
            const auto& b = cmp.get (Compare::before).measures;
            const auto& n = cmp.get (Compare::now).measures;
            check (ran && out["before"].isObject() && out["now"].isObject()
                       && cmp.get (Compare::now).audio->getNumSamples() == cmp.get (Compare::before).audio->getNumSamples(),
                   "compare_mix renders Now over the same bars and reports both (" + (ran ? text (job->result).substring (0, 240) : String ("didn't finish")) + ")");
            check (b.lufsValid && n.lufsValid && std::abs ((n.lufs - b.lufs) + 6.0f) < 0.3f && cmp.summary().contains ("loudness -6"),
                   "Compare hears a 6 dB fader move (" + cmp.summary() + ")");
            check (std::abs (cmp.gainFor (Compare::before) - (n.lufsValid && b.lufsValid ? n.lufs - b.lufs : 0.0f)) < 0.01f && cmp.gainFor (Compare::now) == 0.0f,
                   "match loudness turns the louder one down to the quieter");
            cmp.setMatchLoudness (false);
            check (cmp.gainFor (Compare::before) == 0.0f, "and off plays them as they are");
            cmp.setMatchLoudness (true);

            // Cancelling (the version's button turns into Cancel while it renders, or Escape).
            {
                const auto nowAudio = cmp.get (Compare::now).audio;
                e.master->volumeDb = -3.0f;
                engine.rebuild();
                auto cancelJob = tools.startLongTool ("compare_mix", args2 ({}), immediate);
                const bool wasBusy = cmp.isBusy() && cmp.busySlot() == Compare::now;
                cmp.cancel();
                const bool cancelFinished = cancelJob != nullptr && waitJob (cancelJob);
                check (wasBusy && cancelFinished && (bool) cancelJob->result["isError"]
                           && text (cancelJob->result).contains ("cancelled") && ! cmp.isBusy()
                           && cmp.get (Compare::now).audio == nowAudio,
                       "cancelling Update Now keeps the Now there was, and tells the assistant ("
                           + (cancelFinished ? text (cancelJob->result) : String ("didn't finish")) + ")");
                e.master->volumeDb = -6.0f;
                engine.rebuild();
            }

            // A reference at another sample rate, remembered for the song.
            const auto oldFile = e.projectFile;
            e.projectFile = dir.getChildFile ("compare-song.lathe");
            const auto refFile = dir.getChildFile ("reference 44k.wav");
            {
                AudioBuffer<float> sine (2, 44100);
                for (int i = 0; i < 44100; ++i)
                    sine.setSample (0, i, 0.25f * std::sin (2.0 * MathConstants<double>::pi * 220.0 * i / 44100.0)),
                    sine.setSample (1, i, sine.getSample (0, i));
                refFile.deleteFile();
                std::unique_ptr<OutputStream> stream (refFile.createOutputStream());
                WavAudioFormat wav;
                auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (2).withBitsPerSample (24));
                w->writeFromAudioSampleBuffer (sine, 0, 44100);
            }
            check (cmp.loadReference (refFile).wasOk() && waitIdle() && cmp.get (Compare::reference).has()
                       && std::abs (cmp.get (Compare::reference).audio->getNumSamples() - engine.getSampleRate()) < 4.0
                       && cmp.get (Compare::reference).measures.lufsValid,
                   "the reference is read, resampled to the device rate and measured");
            cmp.projectChanged();
            check (! cmp.get (Compare::before).has() && waitIdle() && cmp.get (Compare::reference).has() && cmp.get (Compare::reference).file == refFile,
                   "opening the song again forgets Before and Now and brings its reference back");
            check (cmp.loadReference (dir.getChildFile ("nope.wav")).failed(), "a missing file is refused");

            // Playing: what you hear replaces the song's output, and switching keeps the place.
            cmp.setHeard (Compare::reference);
            cmp.play();
            const auto heard = runCallbacks (engine, 40);
            float peak = 0.0f;
            for (auto v : heard) peak = jmax (peak, std::abs (v));
            check (cmp.isPlaying() && peak > 0.05f && cmp.getPositionSeconds() > 0.2, "Compare plays the reference through the device");
            const double at = cmp.getPositionSeconds();
            cmp.setHeard (Compare::now);
            runCallbacks (engine, 4);
            check (cmp.getPositionSeconds() > at, "switching what you hear keeps going from the same place");
            cmp.stop();
            check (! cmp.isPlaying(), "and it stops");

            e.projectFile = oldFile;
            e.master->volumeDb = 0.0f;
            e.loopEnabled = oldLoop;
            e.removeTrack (toneTrack->id);
            engine.rebuild();
            tools.compare = nullptr;
        }

        status = {};
        auto r = tools.call ("play", args2 ({ { "from_bar", 1 }, { "to_bar", 2 } }), status);
        check (! (bool) r["isError"] && engine.isPlaying() && std::abs (engine.getAutoStopBeats() - 4.0) < 1.0e-6
               && text (r).contains ("stops by itself at bar 2") && status.contains ("bars 1 to 2"),
               "play to_bar: Lathe gets the stop point (and says so)");
        check ((double) JSON::parse (text (tools.call ("describe_session", var (new DynamicObject()), status)))["transport"]["stops_at_bar"] == 2.0,
               "describe_session shows where playback will stop");
        runCallbacks (engine, 400);   // 102400 samples; bar 2 is 96000 in
        check (! engine.isPlaying() && std::abs (engine.getPlayheadBeats() - 4.0) < 1.0e-6, "...and stops exactly at bar 2");
        engine.stop();

        check (text (tools.call ("play", args2 ({ { "loop_times", 2 } }), status)).contains ("loop is off"),
               "loop_times with the loop off says to set it first");
        check ((bool) tools.call ("play", args2 ({ { "from_bar", 3 }, { "to_bar", 2 } }), status)["isError"],
               "to_bar before the start is an error");

        r = tools.call ("set_loop", args2 ({ { "from_bar", 1 }, { "to_bar", 2 } }), status);
        check (! (bool) r["isError"] && e.loopEnabled && e.loopStart == 0.0 && e.loopEnd == 4.0 && e.dirty
               && text (r).contains ("bars 1 to 2 (1 bar)"), "set_loop sets the region and turns it on (the project is changed)");
        engine.rebuild();   // (the app does this when the project changes)

        check (text (tools.call ("play", args2 ({ { "to_bar", 3 } }), status)).contains ("never gets to bar 3"),
               "to_bar past the end of a loop that's on is explained");
        r = tools.call ("play", args2 ({ { "loop_times", 2 } }), status);
        check (! (bool) r["isError"] && engine.isPlaying() && engine.getLoopPassesLeft() == 2 && e.insertMarker == 0.0
               && text (r).contains ("2 times"), "play loop_times starts at the loop start");
        runCallbacks (engine, 800);   // 204800 samples: room for two 96000-sample passes
        check (! engine.isPlaying() && std::abs (engine.getPlayheadBeats() - 4.0) < 1.0e-6, "...plays it twice and stops at the loop end");
        engine.stop();

        r = tools.call ("set_loop", args2 ({ { "on", false } }), status);
        check (! (bool) r["isError"] && ! e.loopEnabled && e.loopEnd == 4.0 && text (r).contains ("Loop off"),
               "set_loop on=false turns it off and keeps the region");
        check ((bool) tools.call ("set_loop", args2 ({ { "from_bar", 2 } }), status)["isError"], "set_loop needs both bars");
        engine.rebuild();
        e.insertMarker = 8.0;

        // --- building a session: list_plugins and edit_session
        {
            Edit ex;
            Tools tx (ex, engine);
            auto addType = [&] (const String& name, bool instrument, const String& category = {})
            {
                PluginDescription d;
                d.name = name;
                d.manufacturerName = "Test";
                d.pluginFormatName = "Test";
                d.fileOrIdentifier = "test:" + name;
                d.isInstrument = instrument;
                d.category = category;
                host.known.addType (d);
            };
            addType ("Arpeggiator", true, "Instrument|Generator");   // a note generator that scans as an instrument
            addType ("DrumSynth", true);
            addType ("Wavetable", true);
            addType ("BigVerb", false);
            addType ("Broken Verb", false);
            tx.loadPlugin = [] (const PluginDescription& d, String& error)
            {
                auto slot = std::make_shared<PluginSlot>();
                slot->description = d;
                if (d.name == "Arpeggiator")              slot->instance = std::make_unique<NoteGenerator> (-1, -1);
                else if (d.name != "Broken Verb")   slot->instance = std::make_unique<NoteEater>();
                else                                error = "it crashed";
                return slot;
            };
            auto change = [&] (std::initializer_list<std::pair<const char*, var>> kv) { return args2 (kv); };
            auto batchOf = [&] (std::initializer_list<var> list)
            {
                Array<var> a;
                for (auto& v : list)
                    a.add (v);
                return args2 ({ { "changes", a } });
            };
            auto names = [] (const Track& t)
            {
                StringArray n;
                for (auto& p : t.plugins)
                    n.add (p->getName());
                return n.joinIntoString (",");
            };

            const auto listed = JSON::parse (text (tx.call ("list_plugins", var (new DynamicObject()), status)));
            String diceyKind;
            for (auto& p : *listed["plugins"].getArray())
                if (p["name"].toString() == "Arpeggiator")
                    diceyKind = p["kind"].toString();
            check (listed["plugins"].size() == 5 + (int) devices::all().size() && diceyKind == "note generator"
                   && listed["plugins"][0]["format"].toString() == "built into Lathe",
                   "list_plugins lists Lathe's own first, then these, Arpeggiator as a note generator");
            check (JSON::parse (text (tx.call ("list_plugins", args2 ({ { "kind", "instrument" } }), status)))["plugins"].size() == 2 + 8,   // + Lathe's own eight
                   "list_plugins filters by kind");
            {
                const auto gens = JSON::parse (text (tx.call ("list_plugins", args2 ({ { "kind", "note generator" } }), status)));
                bool hasRandomNotes = false;
                for (auto& g : *gens["plugins"].getArray())
                    hasRandomNotes = hasRandomNotes || g["name"].toString() == "Random Notes";
                check (hasRandomNotes, "Lathe's own Random Notes is listed as a note generator");
            }

            // --- favourites: saved in this computer's settings, marked and filtered by list_plugins
            {
                check (host.getFavouriteKeys().isEmpty() && host.favourites().isEmpty(), "no favourites to start with");
                auto favs = [&] { return JSON::parse (text (tx.call ("list_plugins", args2 ({ { "favourites", true } }), status))); };
                auto none = favs();
                check (none["plugins"].size() == 0 && none["note"].toString().contains ("No favourites yet"),
                       "list_plugins favourites: none yet, and it says how to add one");

                int changes = 0;
                host.onFavouritesChanged = [&] { ++changes; };
                status.clear();
                auto r = tx.call ("favourite_plugin", args2 ({ { "plugin", "bigverb" } }), status);
                check (! (bool) r["isError"] && JSON::parse (text (r))["favourite"] == var (true) && status == "BigVerb added to Favourites"
                       && changes == 1, "favourite_plugin stars a plug-in by name, any case, and says so (" + text (r) + ")");
                r = tx.call ("favourite_plugin", args2 ({ { "plugin", "Reverb" } }), status);
                check (! (bool) r["isError"] && text (r).contains ("Reverb is now a favourite"), "Lathe's own devices can be favourites");
                r = tx.call ("favourite_plugin", args2 ({ { "plugin", "BigVerb" } }), status);
                check (! (bool) r["isError"] && text (r).contains ("already a favourite") && changes == 2, "starring it again changes nothing");
                check ((bool) tx.call ("favourite_plugin", args2 ({ { "plugin", "Nope" } }), status)["isError"]
                           && (bool) tx.call ("favourite_plugin", var (new DynamicObject()), status)["isError"],
                       "favourite_plugin: an unknown plug-in or no name is an error");
                check (ex.getUndoDepth() == 0, "favourites aren't undo steps (they aren't the project's)");

                auto listedFavs = favs();
                StringArray favNames;
                for (auto& p : *listedFavs["plugins"].getArray())
                    if ((bool) p["favourite"])
                        favNames.add (p["name"].toString());
                check (listedFavs["plugins"].size() == 2 && favNames.joinIntoString (",") == "Reverb,BigVerb",
                       "list_plugins favourites: only those two, marked, Lathe's own first (" + JSON::toString (listedFavs, true) + ")");
                StringArray marked;
                const auto all = JSON::parse (text (tx.call ("list_plugins", var (new DynamicObject()), status)));
                for (auto& p : *all["plugins"].getArray())
                    if (p.hasProperty ("favourite"))
                        marked.add (p["name"].toString());
                check (marked.joinIntoString (",") == "Reverb,BigVerb", "the full list marks the favourites and nothing else (" + marked.joinIntoString (",") + ")");
                check (JSON::parse (text (tx.call ("list_plugins", args2 ({ { "favourites", true }, { "kind", "instrument" } }), status)))["plugins"].size() == 0,
                       "favourites combine with kind");

                // Keys: Lathe's own by device id, the rest by the identifier string.
                PluginDescription reverb;
                for (auto& info : devices::all())
                    if (info.id == "reverb")
                        reverb = devices::describe (info);
                check (PluginHost::favouriteKey (reverb) == "lathe:reverb" && host.getFavouriteKeys().contains ("lathe:reverb")
                       && host.isFavourite (reverb), "Lathe's own are saved by device id");
                auto favList = host.favourites();
                check (favList.size() == 2 && favList[0].name == "BigVerb" && favList[1].name == "Reverb", "favourites() gives the installed ones by name");

                // The add menu puts them first, in their own section.
                std::vector<PluginDescription> results;
                auto menu = host.buildMenu (false, results);
                PopupMenu::MenuItemIterator it (menu);
                StringArray top;
                String firstPicked;
                while (it.next() && top.size() < 4)
                {
                    auto& item = it.getItem();
                    top.add (item.isSectionHeader ? "[" + item.text + "]" : item.text);
                    if (firstPicked.isEmpty() && item.itemID > 0 && (size_t) item.itemID <= results.size())
                        firstPicked = results[(size_t) item.itemID - 1].name;
                }
                check (top.joinIntoString (",") == "[Favourites],BigVerb,Reverb," && firstPicked == "BigVerb",
                       "the add menu starts with the favourites (" + top.joinIntoString (",") + ")");

                // They're saved: another PluginHost on the same settings has them, and one that
                // isn't installed there is kept but not listed.
                props.saveIfNeeded();
                {
                    PropertiesFile::Options o;
                    PropertiesFile again (props.getFile(), o);
                    PluginHost other (again);
                    other.known.clear();
                    check (other.getFavouriteKeys().size() == 2 && other.isFavourite (reverb),
                           "favourites survive a restart (read back from the settings file)");
                    check (other.favourites().size() == 1 && other.favourites()[0].name == "Reverb",
                           "a favourite that isn't installed is kept but not shown");
                }
                // ... and a rescan, which rebuilds the known list: the same plug-in has the same key.
                {
                    auto types = host.known.getTypes();
                    host.known.clear();
                    for (auto& t : types)
                        host.known.addType (t);
                    check (host.favourites().size() == 2, "favourites survive the plug-in list being rebuilt");
                }

                r = tx.call ("favourite_plugin", args2 ({ { "plugin", "BigVerb" }, { "favourite", false } }), status);
                check (! (bool) r["isError"] && text (r).contains ("no longer a favourite") && status == "BigVerb removed from Favourites",
                       "favourite_plugin with favourite false takes it off");
                tx.call ("favourite_plugin", args2 ({ { "plugin", "Reverb" }, { "favourite", false } }), status);
                check (host.getFavouriteKeys().isEmpty() && favs()["note"].toString().contains ("No favourites yet"), "all gone again");
                host.onFavouritesChanged = nullptr;
            }

            // One track: the generator goes before the instrument, whatever order it's given in.
            auto r = tx.call ("edit_session", batchOf ({ change ({ { "action", "add_track" }, { "kind", "midi" }, { "name", "Drums" },
                                                                   { "plugins", Array<var> { "DrumSynth", "arpeggiator" } } }) }), status);
            auto drums = tx.findTrack ("Drums");
            check (! (bool) r["isError"] && drums != nullptr && drums->isMidi() && names (*drums) == "Arpeggiator,DrumSynth",
                   "add_track with plugins: a MIDI track with Arpeggiator before DrumSynth (" + text (r) + ")");
            check (text (r).contains ("with Arpeggiator -> DrumSynth"), "the reply shows the chain in signal order");
            check (ex.getUndoDepth() == 1 && status.contains ("Cmd/Ctrl+Z"), "it's one undo step, and Lathe's status bar says so");

            // Two tracks, one feeding the other, plus a reverb return in the same call.
            r = tx.call ("edit_session", batchOf ({
                    change ({ { "action", "add_track" }, { "kind", "midi" }, { "name", "Seq" }, { "plugins", Array<var> { "Arpeggiator" } } }),
                    change ({ { "action", "add_track" }, { "kind", "midi" }, { "name", "Kit" }, { "plugins", Array<var> { "DrumSynth" } } }),
                    change ({ { "action", "set_input" }, { "track", "Kit" }, { "from_track", "Seq" } }),
                    change ({ { "action", "add_track" }, { "kind", "return" }, { "name", "Verb" }, { "plugins", Array<var> { "BigVerb" } } }),
                    change ({ { "action", "set_send" }, { "track", "Kit" }, { "return", "Verb" }, { "level_db", -12 } }) }), status);
            auto seq = tx.findTrack ("Seq"), kit = tx.findTrack ("Kit"), verb = tx.findTrack ("Verb");
            check (! (bool) r["isError"] && kit != nullptr && seq != nullptr && kit->input.track == seq->id
                   && kit->monitor.load() == (int) Monitor::in, "set_input from_track routes Seq into Kit, monitoring In (" + text (r) + ")");
            check (verb != nullptr && verb->isBus() && names (*verb) == "BigVerb" && kit->sends.size() == 1
                   && kit->sends[0]->busId == verb->id && kit->sends[0]->levelDb.load() == -12.0f, "a return with BigVerb, Kit sending to it at -12 dB");
            check (ex.getUndoDepth() == 2, "the whole batch is one more undo step");

            check (ex.undo() && ex.tracks.size() == 1 && ex.buses.empty() && ex.tracks[0] == drums,
                   "one undo takes the whole batch away");
            check (ex.redo() && ex.tracks.size() == 3 && ex.buses.size() == 1 && kit->input.track == seq->id, "redo brings it all back");

            // Nothing lands when a change can't be made.
            const int depth = ex.getUndoDepth();
            drums->volumeDb = 0.0f;
            r = tx.call ("edit_session", batchOf ({
                    change ({ { "action", "set_mixer" }, { "track", "Drums" }, { "volume_db", -10 } }),
                    change ({ { "action", "add_track" }, { "kind", "midi" }, { "name", "Lead" }, { "plugins", Array<var> { "Wavetable" } } }),
                    change ({ { "action", "add_plugin" }, { "track", "Lead" }, { "plugin", "Broken Verb" } }) }), status);
            check ((bool) r["isError"] && text (r).contains ("Change 3") && text (r).contains ("couldn't load Broken Verb: it crashed")
                   && text (r).contains ("Nothing was changed"),
                   "a change that fails says which one (" + text (r) + ")");
            check (tx.findTrack ("Lead") == nullptr && drums->volumeDb.load() == 0.0f && ex.getUndoDepth() == depth,
                   "...and nothing before it is kept, levels included");

            check (text (tx.call ("edit_session", batchOf ({ change ({ { "action", "add_plugin" }, { "track", "Drums" }, { "plugin", "Wavetable" } }) }), status))
                       .contains ("already has an instrument (DrumSynth)"), "a second instrument on a MIDI track is refused");
            auto audio = ex.addTrack (TrackKind::audio, "Gtr");
            ex.commitUndoStep();
            check (text (tx.call ("edit_session", batchOf ({ change ({ { "action", "add_plugin" }, { "track", "Gtr" }, { "plugin", "DrumSynth" } }) }), status))
                       .contains ("goes on a MIDI track"), "an instrument on an audio track is refused, with what to do instead");
            check (text (tx.call ("edit_session", batchOf ({ change ({ { "action", "add_plugin" }, { "track", "Gtr" }, { "plugin", "Verb" } }) }), status))
                       .contains ("could be"), "an ambiguous plug-in name lists the candidates");
            check (text (tx.call ("edit_session", batchOf ({ change ({ { "action", "set_input" }, { "track", "Seq" }, { "from_track", "Kit" } }) }), status))
                       .contains ("loop"), "routing that would loop is refused");
            check (text (tx.call ("edit_session", batchOf ({ change ({ { "action", "add_track" }, { "name", "kit" } }) }), status))
                       .contains ("already a track called"), "track names stay distinct");
            check (text (tx.call ("edit_session", batchOf ({ change ({ { "action", "set_output" }, { "track", "Gtr" }, { "to", "Kit" } }) }), status))
                       .contains ("isn't a return"), "output goes to the master, a return or the interface");

            r = tx.call ("edit_session", batchOf ({
                    change ({ { "action", "set_output" }, { "track", "Gtr" }, { "to", "Verb" } }),
                    change ({ { "action", "add_plugin" }, { "track", "Gtr" }, { "plugin", "BigVerb" }, { "on", false } }),
                    change ({ { "action", "set_plugin_on" }, { "track", "Drums" }, { "plugin", 1 }, { "on", false } }),
                    change ({ { "action", "rename_track" }, { "track", "Gtr" }, { "name", "Guitar" } }),
                    change ({ { "action", "set_tempo" }, { "bpm", 96 } }) }), status);
            check (! (bool) r["isError"] && audio->name == "Guitar" && audio->output.kind == OutputRoute::Kind::bus
                   && audio->output.busId == verb->id && audio->plugins.size() == 1 && audio->plugins[0]->bypassed.load()
                   && drums->plugins[0]->bypassed.load() && ex.tempo == 96.0, "outputs, bypass, rename and tempo (" + text (r) + ")");
            check (ex.undo() && audio->name == "Gtr" && audio->plugins.empty() && ! drums->plugins[0]->bypassed.load() && ex.tempo == 120.0
                   && audio->output.kind == OutputRoute::Kind::master, "...all undone in one step");

            r = tx.call ("edit_session", batchOf ({ change ({ { "action", "remove_track" }, { "track", "Verb" } }) }), status);
            check (! (bool) r["isError"] && ex.buses.empty() && kit->sends.empty(), "remove_track takes the return and the sends to it");
            check (ex.undo() && ex.buses.size() == 1 && kit->sends.size() == 1, "undo brings them back");

            // duplicate_track: a copy just below, with its plug-ins (made again from their
            // settings), clips, sends and automation, its own id and tag, not armed.
            tx.copyPlugin = [] (const PluginDescription& d, const MemoryBlock&, bool)
            {
                auto slot = std::make_shared<PluginSlot>();
                slot->description = d;
                slot->instance = std::make_unique<NoteEater>();
                return slot;
            };
            {
                Clip clip;
                clip.id = ex.newId();
                clip.kind = ClipKind::midi;
                clip.name = "Beat";
                clip.notes.push_back ({ 36, 0.0, 0.5, 0.9f });
                kit->clips.push_back (clip);
                kit->arm = true;
                kit->volumeDb = -4.0f;
                ex.commitUndoStep();
            }
            const auto kitIndex = [&] (const std::shared_ptr<Track>& t)
            {
                for (size_t i = 0; i < ex.tracks.size(); ++i)
                    if (ex.tracks[i] == t)
                        return (int) i;
                return -1;
            };
            const auto before = ex.tracks.size();
            r = tx.call ("edit_session", batchOf ({ change ({ { "action", "duplicate_track" }, { "track", "Kit" } }) }), status);
            auto dup = tx.findTrack ("Kit Copy");
            check (! (bool) r["isError"] && dup != nullptr && ex.tracks.size() == before + 1 && kitIndex (dup) == kitIndex (kit) + 1,
                   "duplicate_track puts \"Kit Copy\" just below Kit (" + text (r) + ")");
            check (dup != nullptr && dup->id != kit->id && dup->uid != kit->uid && ! dup->arm.load() && dup->volumeDb.load() == -4.0f
                   && dup->plugins.size() == kit->plugins.size() && dup->plugins[0] != kit->plugins[0]
                   && dup->plugins[0]->uid == kit->plugins[0]->uid && dup->sends.size() == kit->sends.size()
                   && dup->clips.size() == 1 && dup->clips[0].notes.size() == 1 && dup->clips[0].id != kit->clips.back().id,
                   "...with its own id, tag, plug-ins and clip ids, the same mix, sends and notes, and not armed");
            r = tx.call ("edit_session", batchOf ({ change ({ { "action", "duplicate_track" }, { "track", "Kit" } }) }), status);
            check (tx.findTrack ("Kit Copy 2") != nullptr, "a second copy is \"Kit Copy 2\"");
            r = tx.call ("edit_session", batchOf ({ change ({ { "action", "duplicate_track" }, { "track", "Kit" }, { "name", "Kit B" } }) }), status);
            check (tx.findTrack ("Kit B") != nullptr, "...or the name given");
            check (ex.undo() && ex.undo() && ex.undo() && ex.tracks.size() == before, "each duplicate undoes in one step");
            check ((bool) tx.call ("edit_session", batchOf ({ change ({ { "action", "duplicate_track" }, { "track", "Verb" } }) }), status)["isError"],
                   "a return isn't duplicated");
        }

        // --- measuring: a thread plays the audio callbacks in real time, as a device would
        {
            Edit em;
            em.tempo = 120.0;
            engine.setEdit (&em);
            for (auto [name, cost] : { std::pair<const char*, double> { "Heavy", 600.0 }, { "Light", 150.0 } })
            {
                auto tr = em.addTrack (TrackKind::audio, name);
                auto slot = std::make_shared<PluginSlot>();
                slot->description.name = String (name) + " Load";
                slot->instance = std::make_unique<Spinner> (cost);
                tr->plugins.push_back (slot);
            }
            em.insertMarker = 2.0;
            engine.rebuild();
            Tools tm (em, engine);

            std::atomic<bool> running { true };
            std::thread audioThread ([&]
            {
                AudioBuffer<float> outs (2, 256), ins (2, 256);
                ins.clear();
                auto next = Time::getMillisecondCounterHiRes();
                while (running.load())
                {
                    engine.audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, 256, {});
                    next += 256.0 * 1000.0 / 48000.0;
                    const auto wait = next - Time::getMillisecondCounterHiRes();
                    if (wait > 0)
                        Thread::sleep ((int) wait);
                }
            });

            auto waitFor = [] (Tools::Job& job)
            {
                const auto start = Time::getMillisecondCounterHiRes();
                while (! job.done.wait (0) && Time::getMillisecondCounterHiRes() - start < 60000)
                    MessageManager::getInstance()->runDispatchLoopUntil (10);
                return job.done.wait (0);
            };

            const int threadsBefore = engine.getProcessingThreads();
            var immediate;
            auto job = tm.startLongTool ("measure_performance", args2 ({ { "from_bar", 1 }, { "to_bar", 2 }, { "seconds", 2 } }), immediate);
            check (job != nullptr, "measure_performance starts " + (job == nullptr ? text (immediate) : String()));
            if (job != nullptr && waitFor (*job))
            {
                const auto res = JSON::parse (text (job->result));
                if (res["per_track"].size() == 0)
                    std::cout << "    measure_performance said: " << text (job->result) << std::endl;
                const auto heavyPct = res["per_track"].size() > 0 ? (double) res["per_track"][0]["pct_of_deadline"] : 0.0;
                check (! (bool) job->result["isError"] && (double) res["result"]["mean_load_pct"] > 0.0
                       && (int) res["result"]["blocks_measured"] > 100, "it measures real blocks (" + text (job->result).substring (0, 400) + ")");
                // A busy machine (a CI runner sharing its cores) pauses the audio thread mid-block, and
                // those pauses count towards the track that was playing. The spin itself is never
                // shorter, so the lower bound always holds; the upper one only when every block kept up.
                const double wantPct = 600.0 / 5333.3 * 100.0;
                const bool keptUp = (int) res["result"]["blocks_over_deadline"] == 0;
                check (res["per_track"].size() == 2 && res["per_track"][0]["track"].toString() == "Heavy"
                       && heavyPct > wantPct - 6.0 && (! keptUp || heavyPct < wantPct + 6.0),
                       "per-track cost: the heavy track first, at about its real cost (" + String (heavyPct, 1) + "% of the deadline, want ~11.3%"
                       + (keptUp ? String() : String (", or more: the machine was too busy to keep up")) + ")");
                check (res["conditions"]["audio"]["buffer_samples"].toString() == "256" && res.hasProperty ("to_compare_elsewhere"),
                       "it reports the conditions and how to compare");
                check (! engine.isPlaying() && em.insertMarker == 2.0 && ! engine.isMeasuring(), "Lathe is stopped afterwards, insert marker untouched");
            }

            check (tm.call ("measure_performance", var (new DynamicObject()), status)["isError"], "a long tool can't run as a quick call");

            // Straight after "done", before the finished measurement has been tidied away (that comes
            // on the message thread a moment later): the next one must still start.
            job = tm.startLongTool ("compare_processing_cores", args2 ({ { "from_bar", 1 }, { "to_bar", 2 }, { "seconds", 2 }, { "rounds", 1 } }), immediate);
            check (job != nullptr, "compare_processing_cores starts " + (job == nullptr ? text (immediate) : String()));
            if (job != nullptr && waitFor (*job))
            {
                const auto res = JSON::parse (text (job->result));
                if (res["runs"].size() != 2)
                    std::cout << "    compare_processing_cores said: " << text (job->result) << std::endl;
                check (! (bool) job->result["isError"] && res["runs"].size() == 2
                       && (double) res["summary"]["one_core"]["mean_load_pct"] > 0.0 && (double) res["summary"]["all_cores"]["mean_load_pct"] > 0.0
                       && res["runs"].size() > 0 && res["runs"][0]["mode"].toString() == "1 core", "it measures 1 core, then all cores (" + text (job->result).substring (0, 300) + ")");
                check (engine.getProcessingThreads() == threadsBefore, "and puts the Processing cores setting back");
            }

            running = false;
            audioThread.join();
            engine.setEdit (&e);
            engine.rebuild();
        }

        // --- the HTTP server
        const auto endpoint = dir.getChildFile ("assistant.json");
        int connects = 0;
        Server::Handler h;
        h.callTool = [&] (const String& name, const var& a) { String st; return tools.call (name, a, st); };
        h.onConnect = [&] (const String&) { ++connects; };
        Server server (h, endpoint);
        const auto key = makeToken();
        check (server.start (key).wasOk() && server.getPort() >= kFirstPort, "the server starts on 127.0.0.1");
        const auto ep = readEndpoint (endpoint);
        check (ep.has_value() && ep->port == server.getPort() && ep->token == key, "and writes its port and key for LatheMCP");
       #if ! JUCE_WINDOWS
        check (endpoint.existsAsFile() && (File (endpoint).getFullPathName().isNotEmpty())
               && ([&] { struct stat st {}; return ::stat (endpoint.getFullPathName().toRawUTF8(), &st) == 0 && (st.st_mode & 0077) == 0; })(),
               "assistant.json is readable only by you");
       #endif

        auto raw = [&] (const String& request) -> HttpMessage
        {
            HttpMessage m;
            StreamingSocket s;
            if (s.connect ("127.0.0.1", server.getPort(), 2000) && writeAll (s, request))
                readHttp (s, m, false, 5000);
            return m;
        };
        auto post = [&] (const String& body, const String& extraHeaders, const String& host = {}) -> HttpMessage
        {
            String r;
            r << "POST /mcp HTTP/1.1\r\nHost: " << (host.isNotEmpty() ? host : "127.0.0.1:" + String (server.getPort())) << "\r\n"
              << extraHeaders << "Content-Type: application/json\r\nContent-Length: " << (int) body.getNumBytesAsUTF8() << "\r\n\r\n" << body;
            return raw (r);
        };
        const String init = R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-03-26","clientInfo":{"name":"Test"}}})";
        const auto bearer = "Authorization: Bearer " + key + "\r\n";

        check (post (init, {}).status == 401, "no key: refused");
        check (post (init, "Authorization: Bearer " + makeToken() + "\r\n").status == 401, "wrong key: refused");
        check (post (init, bearer, "evil.example:" + String (server.getPort())).status == 403, "another host name (DNS rebinding): refused");
        check (post (init, bearer + "Origin: https://evil.example\r\n").status == 403, "a request from a web page: refused");
        check (post (init, bearer + "Origin: http://localhost.evil.example\r\n").status == 403, "...even one named like localhost");
        check (post (init, bearer + "Origin: null\r\n").status == 403, "...or a local file or sandboxed page (Origin: null)");
        check (server.getActivity().refused == 6 && connects == 0, "refused requests never reach Lathe");

        auto ok = post (init, bearer);
        const auto initReply = JSON::parse (ok.body);
        check (ok.status == 200 && initReply["result"]["protocolVersion"].toString() == "2025-03-26" && (int) initReply["id"] == 1
               && initReply["result"]["capabilities"]["tools"].isObject() && connects == 1,
               "initialize: agrees on the client's protocol version and offers tools");
        check (post (R"({"jsonrpc":"2.0","method":"notifications/initialized"})", bearer).status == 202, "notifications get 202, no body");
        const auto listed = JSON::parse (post (R"({"jsonrpc":"2.0","id":"a","method":"tools/list"})", bearer).body);
        check (listed["result"]["tools"].size() == 32 && listed["id"].toString() == "a", "tools/list has the thirty-two tools (range is the newest)");

        String body;
        const int code = postToLathe (*ep, R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"describe_track","arguments":{"track":"Synth"}}})", body, 5000);
        const auto called = JSON::parse (body);
        const auto content = called["result"]["content"];
        const auto calledText = content.isArray() && content.size() > 0 ? content[0]["text"].toString() : String();
        check (code == 200 && ! (bool) called["result"]["isError"] && JSON::parse (calledText)["name"].toString() == "Synth",
               "tools/call runs the tool (as LatheMCP sends it): " + String (code) + " " + body.substring (0, 200));
        check (JSON::parse (post (R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"rm_rf"}})", bearer).body)["error"].isObject(),
               "an unknown tool is a protocol error");
        check (JSON::parse (post (R"({"jsonrpc":"2.0","id":9,"method":"bogus"})", bearer).body)["error"]["code"].toString() == "-32601", "unknown methods too");
        check (post ("{nope", bearer).status == 400, "bad JSON: 400");
        check (raw ("GET /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + String (server.getPort()) + "\r\n" + bearer + "\r\n").status == 405, "GET (a stream): not offered");
        const auto huge = post (String::repeatedString ("x", kMaxBody + 10), bearer).status;
        check (huge == 0 || huge == 400, "a huge request is refused, and the closed connection doesn't kill anyone (SIGPIPE) (got "
                                          + String (huge) + ")");
        {
            // A client that hangs up before the answer: Lathe must carry on.
            StreamingSocket s;
            s.connect ("127.0.0.1", server.getPort(), 2000);
            writeAll (s, "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + String (server.getPort()) + "\r\n" + bearer
                             + "Content-Length: " + String (init.length()) + "\r\n\r\n" + init);
            s.close();
            Thread::sleep (300);
            check (post (R"({"jsonrpc":"2.0","id":10,"method":"ping"})", bearer).status == 200, "a client that hangs up early doesn't stop the server");
        }

        server.stop();
        check (! endpoint.existsAsFile(), "stopping removes assistant.json");
        String none;
        check (postToLathe (*ep, init, none, 2000) == 0, "and nothing listens any more");

        engine.setEdit (&edit);
    }

    // --- The channel EQ among the plug-ins -----------------------------------------------------------
    {
        auto named = [] (const String& name, bool instrument = false)
        {
            auto s = std::make_shared<PluginSlot>();
            s->description.name = name;
            s->description.isInstrument = instrument;
            return s;
        };
        Track bus;
        bus.kind = TrackKind::bus;
        auto comp = named ("Comp"), master = named ("Mastering");
        bus.plugins = { comp, master };
        check (bus.eqIndex() == 2 && chainIndexOf (bus, master) == 1, "the EQ starts after every plug-in");
        check (moveInChain (bus, 2, 1) && bus.eqIndex() == 1 && bus.eqPosition == 1, "moving the EQ one place left puts it before the last plug-in");
        check (chainIndexOf (bus, master) == 2, "...and the plug-in after it counts the EQ in its place");
        insertPluginAt (bus, -1, named ("Meter"));
        check (bus.eqIndex() == 1, "a plug-in added at the end leaves the EQ where it was");
        insertPluginAt (bus, 0, named ("Gate"));
        check (bus.eqIndex() == 2 && bus.plugins[2] == master, "one added before it moves it along with its neighbours");
        removePluginSlot (bus, comp);
        check (bus.eqIndex() == 1 && bus.plugins[1] == master, "removing a plug-in before it keeps it just before Mastering");
        check (moveInChain (bus, 1, 3) && bus.eqPosition == -1 && bus.eqIndex() == 3, "dragged to the end it goes back to after them all");
        insertPluginAt (bus, -1, named ("Limiter"));
        check (bus.eqIndex() == 4, "and stays last when another plug-in is added at the end");
        check (! moveInChain (bus, 4, 4) && ! moveInChain (bus, 9, 0), "moving to the same place, or something that isn't there, changes nothing");
        // A plug-in moved past the EQ swaps places with it, as the arrows do.
        Track two;
        two.kind = TrackKind::audio;
        auto a = named ("A"), b = named ("B");
        two.plugins = { a, b };
        two.eqPosition = 1;   // A, EQ, B
        check (moveInChain (two, 0, 1) && two.plugins[0] == a && two.eqIndex() == 0, "moving A right past the EQ puts the EQ first: EQ, A, B");

        Track keys;
        keys.kind = TrackKind::midi;
        auto arp = named ("Arp"), synth = named ("Synth", true), delay = named ("Delay");
        keys.plugins = { arp, synth, delay };
        check (keys.eqEarliest() == 2, "on a MIDI track the EQ can go no earlier than just after the instrument");
        check (moveInChain (keys, 3, 0) && keys.eqIndex() == 2 && keys.eqPosition == 2, "dragged before the instrument it lands just after it");
        check (! moveInChain (keys, 2, 1), "and can't be moved further left");
        keys.eqPosition = 0;   // a song saved by hand that says otherwise
        check (keys.eqIndex() == 2, "an EQ position before the instrument reads as just after it");

        // Saved, read back, undone and described.
        Edit e;
        auto m = e.master;
        auto mastering = named ("Mastering");
        m->plugins = { mastering };
        e.changed();
        e.commitUndoStep();
        check (moveInChain (*m, 1, 0), "the master's EQ moves before Mastering");
        e.changed();
        e.commitUndoStep();
        check (! e.getDoneSteps().empty() && e.getDoneSteps().back().label.contains ("EQ before its plug-ins"),
               "history: \"Moved \"Master\" EQ before its plug-ins\" (" + (e.getDoneSteps().empty() ? String() : e.getDoneSteps().back().label) + ")");
        const auto saved = e.toVar (false);
        check (m->eqPosition == 0 && (int) saved["master"]["eq"]["position"] == 0, "the position is saved with the EQ");
        const auto before = saved;
        e.undo();
        check (m->eqPosition == -1, "undo puts the EQ back after Mastering");
        const auto lines = cloud::describeChanges (e.toVar (false), before);
        check (lines.joinIntoString ("\n").contains ("EQ moved before the plug-ins"), "Lathe Cloud's summary says the EQ moved (" + lines.joinIntoString (" / ") + ")");

        Edit loaded;
        const auto result = loaded.loadFrom (before, File(), [named] (const PluginDescription& d, const MemoryBlock&, bool) { return named (d.name); });
        check (result.wasOk() && loaded.master->eqPosition == 0 && loaded.master->eqIndex() == 0, "a saved song opens with the EQ where it was left");
        auto old = before;
        if (auto* mo = old["master"]["eq"].getDynamicObject())
            mo->removeProperty ("position");
        Edit older;
        older.loadFrom (old, File(), [named] (const PluginDescription& d, const MemoryBlock&, bool) { return named (d.name); });
        check (older.master->eqPosition == -1 && older.master->eqIndex() == 1, "a song from before keeps the EQ after its plug-ins");
    }

    // --- Clip names on a track's colour ------------------------------------------------------------
    {
        bool paletteDark = true;
        for (auto& c : getTrackPalette())
            paletteDark = paletteDark && theme::textOn (c) == theme::textDark;
        check (paletteDark, "every palette colour keeps dark clip names, as before");
        check (theme::textOn (Colour (0xff2b47bd)) == theme::text && theme::textOn (Colour (0xff3a2a1a)) == theme::text
                   && theme::textOn (Colours::black) == theme::text,
               "a dark track colour (deep blue, brown, black) gets light clip names");
        check (theme::textOn (Colours::white) == theme::textDark && theme::textOn (Colour (0xffe9a23b)) == theme::textDark,
               "white and the accent amber keep dark ones");
    }

    // --- First run: which device Lathe picks, and where it's running from ------------------------
    {
        check (Engine::isFirstRunCandidate ("Studio Interface 8", 8, 8), "an interface with 8 ins and outs is picked");
        check (! Engine::isFirstRunCandidate ("MacBook Pro Microphone", 1, 0)
               && ! Engine::isFirstRunCandidate ("USB Mic", 2, 2),
               "a laptop mic or a 2-input device isn't treated as an interface");
        check (! Engine::isFirstRunCandidate ("Field Recorder", 4, 0), "a device that can't play sound isn't picked");
        check (! Engine::isFirstRunCandidate ("BlackHole 16ch", 16, 16)
               && ! Engine::isFirstRunCandidate ("Aggregate Device", 10, 10)
               && ! Engine::isFirstRunCandidate ("ZoomAudioDevice", 4, 4)
               && ! Engine::isFirstRunCandidate ("ASIO4ALL v2", 6, 6)
               && ! Engine::isFirstRunCandidate ("Voicemeeter Virtual ASIO", 8, 8),
               "virtual devices that pass audio between apps aren't picked on first run");

        const auto dir = File::getSpecialLocation (File::tempDirectory).getNonexistentChildFile ("lathe-install-check", "");
        dir.createDirectory();
        const auto exe = dir.getChildFile ("Lathe.exe");
        exe.create();
        const auto alone = PluginHost::installProblem (exe);
        for (auto* n : { "LatheScanner.exe", "LatheHost.exe", "LatheMCP.exe", "LathePatcher.exe" })
            dir.getChildFile (n).create();
        const auto together = PluginHost::installProblem (exe);
        check (alone.contains ("Extract All") && alone.contains ("LatheScanner.exe") && together.isEmpty(),
               "Lathe.exe without its helpers (opened from inside the zip) says to extract the zip; with them, nothing");
        dir.deleteRecursively();

       #if ! JUCE_WINDOWS   // Mac paths; Windows would read "/private/..." as a path on its own drive
        const auto translocated = PluginHost::installProblem (
            File ("/private/var/folders/xy/T/AppTranslocation/1234/d/Lathe.app/Contents/MacOS/Lathe"));
        const auto installed = PluginHost::installProblem (File ("/Applications/Lathe.app/Contents/MacOS/Lathe"));
        check (translocated.contains ("Applications") && installed.isEmpty(),
               "a Mac app run from where it was downloaded says to move it to Applications; one in Applications is fine");
       #endif
    }

    // --- The key lane and Play Along ------------------------------------------------------------
    std::cout << "Keys: names, scales, the lane, undo and the assistant" << std::endl;
    {
        auto is = [] (const char* text, int root, Scale scale)
        {
            auto p = keys::parse (text);
            return p && p->first == root && p->second == scale;
        };
        check (is ("A minor pentatonic", 9, Scale::minorPentatonic) && is ("Am pentatonic", 9, Scale::minorPentatonic)
               && is ("Am pent", 9, Scale::minorPentatonic) && is ("Am", 9, Scale::minor) && is ("A", 9, Scale::major)
               && is ("a minor", 9, Scale::minor) && is ("Amin", 9, Scale::minor) && is ("C major", 0, Scale::major),
               "key names: \"Am pent\", \"Am\", \"A\" and the full names");
        check (is ("F# blues", 6, Scale::blues) && is ("Bb", 10, Scale::major) && is ("Bbm", 10, Scale::minor)
               && is ("Eb major pentatonic", 3, Scale::majorPentatonic) && is ("B blues", 11, Scale::blues)
               && is ("Ab blues", 8, Scale::blues) && is ("D dorian", 2, Scale::dorian) && is ("A mixolydian", 9, Scale::mixolydian)
               && is ("e harmonic minor", 4, Scale::harmonicMinor) && is ("Cb", 11, Scale::major),
               "sharps, flats, \"B blues\" (not B-flat) and the modes");
        check (! keys::parse ("H minor") && ! keys::parse ("A lydian dominant") && ! keys::parse (""),
               "names Lathe doesn't know are refused");
        for (int r = 0; r < 12; ++r)
            for (auto sc : keys::allScales())
            {
                auto p = keys::parse (keys::keyName (r, sc));
                if (! p || p->first != r || p->second != sc)
                    check (false, "every key name reads back: " + keys::keyName (r, sc));
            }
        check (keys::keyName (5, Scale::major) == "F major" && keys::keyName (10, Scale::major) == "Bb major"
               && keys::keyName (2, Scale::minor) == "D minor" && keys::keyName (6, Scale::major) == "F# major"
               && keys::noteName (10, keys::usesFlats (5, Scale::major)) == "Bb"
               && keys::noteName (10, keys::usesFlats (11, Scale::major)) == "A#"
               && keys::shortName (9, Scale::minorPentatonic) == "Am pent",
               "keys are spelled as players spell them (Bb in F major, A# in B major)");

        int inAmPent = 0;
        for (int p = 60; p < 72; ++p)
            inAmPent += keys::contains (9, Scale::minorPentatonic, p) ? 1 : 0;
        check (inAmPent == 5 && keys::contains (9, Scale::minorPentatonic, 48) && keys::contains (9, Scale::minorPentatonic, 55)
               && ! keys::contains (9, Scale::minorPentatonic, 59) && keys::isRoot (9, 33) && ! keys::isRoot (9, 36)
               && keys::intervals (Scale::blues).size() == 6,
               "A minor pentatonic is A C D E G, in every octave");

        // Where the notes are on a guitar: open strings E A D G B E; frets 0 to 15.
        const auto& guitar = fretboard::instruments()[0];
        const auto spots = fretboard::spots (guitar, 9, Scale::minorPentatonic);
        auto spotAt = [&] (int string, int fret) -> const fretboard::Spot*
        {
            for (auto& sp : spots)
                if (sp.string == string && sp.fret == fret)
                    return &sp;
            return nullptr;
        };
        const auto* lowA = spotAt (0, 5);
        const auto* lowF = spotAt (0, 1);
        const auto* bString = spotAt (4, 1);   // B string, fret 1: C
        check (spots.size() == 6 * 16 && lowA != nullptr && lowA->inKey && lowA->root && lowA->pitch == 45
               && lowF != nullptr && ! lowF->inKey && bString != nullptr && bString->inKey && ! bString->root
               && spotAt (0, 0)->inKey && spotAt (3, 2)->root,
               "guitar: A is at the 5th fret of the low E string and the 2nd of the G; F isn't in A minor pentatonic");
        const auto& uke = fretboard::instruments()[2];
        const auto& kbd = fretboard::instruments()[3];
        const auto ukeSpots = fretboard::spots (uke, 0, Scale::major);
        const auto kbdSpots = fretboard::spots (kbd, 0, Scale::major);
        int kbdIn = 0;
        for (auto& sp : kbdSpots)
            kbdIn += sp.inKey ? 1 : 0;
        check (uke.strings == std::vector<int> { 67, 60, 64, 69 } && fretboard::instruments()[1].strings.size() == 4
               && ukeSpots.size() == 4 * 13 && ukeSpots[0].pitch == 67 && ukeSpots[0].inKey
               && kbdSpots.size() == 24 && kbdIn == 14 && kbdSpots[0].root,
               "ukulele in GCEA (G first), 4-string bass, and two octaves of keyboard");

        // The lane on a song.
        Edit e;
        check (e.keyAt (0.0) == nullptr, "a new song has no key");
        e.setKey ({ 64.0, 0, Scale::major });   // bar 17 in 4/4
        e.setKey ({ 0.0, 9, Scale::minorPentatonic });
        check (e.keys.size() == 2 && e.keys[0].beat == 0.0 && e.keyAt (10.0)->root == 9 && e.keyAt (64.0)->root == 0
               && e.keyAt (500.0)->root == 0 && keys::after (e.keys, 10.0)->beat == 64.0 && keys::after (e.keys, 64.0) == nullptr,
               "key changes are kept in order and last until the next");
        e.setKey ({ 64.0, 7, Scale::major });
        check (e.keys.size() == 2 && e.keyAt (70.0)->root == 7, "setting a key where there is one replaces it");

        // Play Along: the next key fades in over the bar before it.
        const auto far = PlayAlongWindow::stateAt (e, 10.0), near = PlayAlongWindow::stateAt (e, 62.0), on = PlayAlongWindow::stateAt (e, 64.0);
        check (far.key && far.key->root == 9 && far.next && far.nextFade == 0.0f
               && std::abs (near.nextFade - 0.5f) < 1.0e-4f && on.key->root == 7 && ! on.next && on.nextFade == 0.0f,
               "Play Along fades the next key in over the last bar before it");

        // Undo, and the words for it.
        e.commitUndoStep();
        e.clearUndo();
        e.setKey ({ 32.0, 4, Scale::blues });
        e.commitUndoStep();
        const auto label = e.getDoneSteps().empty() ? String() : e.getDoneSteps().back().label;
        e.removeKey (32.0);
        e.commitUndoStep();
        const auto label2 = e.getDoneSteps().back().label;
        check (label == "Key at bar 9: E blues" && label2 == "Removed the key at bar 9", "undo history says what changed in the key lane");
        e.undo();
        check (e.keys.size() == 3 && e.keyAt (33.0)->root == 4, "undo brings a removed key change back");
        e.undo();
        check (e.keys.size() == 2 && e.keyAt (33.0)->root == 9, "...and takes an added one away");

        // Saved with the project (not in templates), and read back.
        const auto saved = e.toVar (false);
        check (saved["keys"].size() == 2 && saved["keys"][0]["key"].toString() == "A minor pentatonic"
               && (double) saved["keys"][1]["beat"] == 64.0 && ! e.toVar (true).hasProperty ("keys"),
               "the project file keeps the keys as names; templates leave them out");
        Edit loaded;
        const auto r = loaded.loadFrom (JSON::parse (JSON::toString (saved)), File(), [] (auto&, auto&, bool) { return std::shared_ptr<PluginSlot>(); });
        check (r.wasOk() && loaded.keys == e.keys, "keys load back from the file");
        Edit older;
        older.loadFrom (JSON::parse (R"({"format":"lathe-project","tracks":[],"returns":[],"keys":[{"beat":0,"key":"nonsense"},{"beat":8,"key":"D dorian"}]})"),
                        File(), [] (auto&, auto&, bool) { return std::shared_ptr<PluginSlot>(); });
        check (older.keys.size() == 1 && older.keys[0].root == 2, "a key Lathe can't read is skipped, not fatal");

        // replaceKeys: the whole lane, or a range with the key at its end carrying on.
        Edit lane;
        lane.replaceKeys ({ { 0.0, 9, Scale::minor }, { 32.0, 0, Scale::major } });
        lane.replaceKeys ({ { 16.0, 4, Scale::minor } }, 16.0, 48.0);
        check (lane.keys.size() == 3 && lane.keys[0].root == 9 && lane.keys[1].beat == 16.0 && lane.keys[1].root == 4
               && lane.keys[2].beat == 48.0 && lane.keys[2].root == 0,
               "replacing a range keeps what's outside it, and the key at its end starts there");
        lane.replaceKeys ({});
        check (lane.keys.empty(), "an empty list clears the lane");

        // The assistant: set_keys, describe_session, and refusals.
        Edit ae;
        assistant::Tools tools (ae, engine);
        String status;
        auto setKeys = [&] (const String& json)
        {
            return tools.call ("edit_session", JSON::parse (R"({"changes":[)" + json + "]}"), status);
        };
        auto res = setKeys (R"({"action":"set_keys","keys":[{"bar":1,"key":"Am pent"},{"bar":17,"key":"C major"}]})");
        check (! (bool) res["isError"] && ae.keys.size() == 2 && ae.keys[1].beat == 64.0 && ae.keys[0].scale == Scale::minorPentatonic
               && res["content"][0]["text"].toString().contains ("bar 1 A minor pentatonic, bar 17 C major"),
               "set_keys sets the lane, by bar");
        const auto desc = JSON::parse (tools.call ("describe_session", var (new DynamicObject()), status)["content"][0]["text"].toString());
        check (desc["keys"].size() == 2 && desc["keys"][1]["key"].toString() == "C major" && (double) desc["keys"][1]["bar"] == 17.0,
               "describe_session lists the key changes");
        res = setKeys (R"({"action":"set_keys","keys":[{"bar":1,"key":"G lydian flat 13"}]})");
        check ((bool) res["isError"] && res["content"][0]["text"].toString().contains ("minor pentatonic") && ae.keys.size() == 2,
               "an unknown key is refused, the lane untouched, with the scales Lathe knows");
        res = setKeys (R"({"action":"set_tempo","bpm":90},{"action":"set_keys","keys":[{"bar":0,"key":"C"}]})");
        check ((bool) res["isError"] && ae.keys.size() == 2 && ae.tempo == 120.0, "a bad set_keys undoes the whole batch");
        res = setKeys (R"({"action":"set_keys","from_bar":9,"to_bar":17,"keys":[{"bar":9,"key":"E minor"}]})");
        check (! (bool) res["isError"] && ae.keys.size() == 3 && ae.keyAt (40.0)->root == 4 && ae.keyAt (64.0)->root == 0,
               "set_keys can replace a range of bars");
        res = setKeys (R"({"action":"set_keys","keys":[]})");
        check (! (bool) res["isError"] && ae.keys.empty() && res["content"][0]["text"].toString().contains ("Cleared"),
               "an empty set_keys clears the lane");
        check (ae.getDoneSteps().size() >= 3 && ae.getDoneSteps().back().byAssistant, "each set_keys is an undo step, marked as the assistant's");
    }

    std::cout << "Keys: a track's own keys" << std::endl;
    {
        Edit e;
        auto bass = e.addTrack (TrackKind::audio, "Bass DI");
        auto gtr = e.addTrack (TrackKind::midi, "Gtr 2");
        auto bassoon = e.addTrack (TrackKind::midi, "Bassoon");
        e.replaceKeys ({ { 0.0, 2, Scale::minor }, { 64.0, 5, Scale::major } });   // D minor, then F major at bar 17
        e.commitUndoStep();
        e.clearUndo();

        check (e.keysFor (bass.get()) == e.keys && e.keysFor (nullptr) == e.keys, "a track without keys of its own follows the song's");
        e.setKey ({ 32.0, 2, Scale::dorian }, bass.get());   // bar 9
        e.commitUndoStep();
        const auto label = e.getDoneSteps().back().label;
        const auto list = e.keysFor (bass.get());
        check (list.size() == 2 && list[0].root == 2 && list[0].scale == Scale::minor && list[1].scale == Scale::dorian
               && e.keys.size() == 2 && keys::at (list, 100.0)->scale == Scale::dorian,
               "a track's keys: the song's until its first key change, then its own (the song's later changes don't apply)");
        check (label == "Key at bar 9 on \"Bass DI\": D dorian", "undo history names the track: " + label);

        const auto st = PlayAlongWindow::stateAt (e, 40.0, bass.get()), song = PlayAlongWindow::stateAt (e, 40.0);
        const auto before = PlayAlongWindow::stateAt (e, 31.8, bass.get());
        check (st.key && st.key->scale == Scale::dorian && ! st.next && song.key->scale == Scale::minor && song.next->root == 5
               && before.next && before.next->scale == Scale::dorian && before.nextFade > 0.9f,
               "Play Along following a track shows its key, and fades its change in");

        check (PlayAlongWindow::autoFollow (e, "Bass") == bass && PlayAlongWindow::autoFollow (e, "Guitar") == nullptr,
               "Bass follows \"Bass DI\" by itself; Guitar doesn't follow a track with no keys of its own");
        e.setKey ({ 0.0, 9, Scale::minorPentatonic }, gtr.get());
        e.setKey ({ 0.0, 0, Scale::major }, bassoon.get());
        check (PlayAlongWindow::autoFollow (e, "Guitar") == gtr && PlayAlongWindow::autoFollow (e, "Bass") == bass
               && PlayAlongWindow::autoFollow (e, "Ukulele") == nullptr,
               "\"Gtr 2\" fits Guitar, and \"Bassoon\" doesn't fit Bass");
        e.commitUndoStep();

        // Saved with the track (not in templates) and read back.
        const auto saved = e.toVar (false);
        check (saved["tracks"][0]["keys"].size() == 1 && saved["tracks"][0]["keys"][0]["key"].toString() == "D dorian"
               && ! e.toVar (true)["tracks"][0].hasProperty ("keys"),
               "a track's keys are saved with it; templates leave them out");
        Edit loaded;
        loaded.loadFrom (JSON::parse (JSON::toString (saved)), File(), [] (auto&, auto&, bool) { return std::shared_ptr<PluginSlot>(); });
        check (loaded.tracks.size() == 3 && loaded.tracks[0]->keys == bass->keys && loaded.tracks[1]->keys == gtr->keys,
               "a track's keys load back");

        e.replaceKeys ({}, 0.0, -1.0, bass.get());
        e.commitUndoStep();
        check (bass->keys.empty() && e.getDoneSteps().back().label == "\"Bass DI\" follows the song's key",
               "clearing a track's keys puts it back on the song's");
        e.undo();
        check (bass->keys.size() == 1, "...and undo gives them back");

        // The assistant.
        assistant::Tools tools (e, engine);
        String status;
        auto change = [&] (const String& json)
        {
            return tools.call ("edit_session", JSON::parse (R"({"changes":[)" + json + "]}"), status);
        };
        auto res = change (R"({"action":"set_keys","track":"Gtr 2","keys":[{"bar":1,"key":"E minor"},{"bar":9,"key":"E dorian"}]})");
        check (! (bool) res["isError"] && gtr->keys.size() == 2 && gtr->keys[1].scale == Scale::dorian && e.keys.size() == 2
               && res["content"][0]["text"].toString().contains ("Keys on \"Gtr 2\": bar 1 E minor, bar 9 E dorian"),
               "set_keys with a track sets that track's keys, not the song's");
        const auto desc = JSON::parse (tools.call ("describe_track", JSON::parse (R"({"track":"Gtr 2"})"), status)["content"][0]["text"].toString());
        check (desc["own_keys"].size() == 2 && desc["own_keys"][1]["key"].toString() == "E dorian", "describe_track lists a track's own keys");
        res = change (R"({"action":"set_keys","track":"Gtr 2","keys":[]})");
        check (! (bool) res["isError"] && gtr->keys.empty() && res["content"][0]["text"].toString().contains ("follows the song's key"),
               "an empty set_keys on a track puts it back on the song's key");
        auto ret = e.addTrack (TrackKind::bus, "Verb");
        res = change (R"({"action":"set_keys","track":"Verb","keys":[{"bar":1,"key":"C"}]})");
        check ((bool) res["isError"] && ret->keys.empty(), "a return can't have keys of its own");
    }

    std::cout << "\nPlay Along: the chord sheet" << std::endl;
    {
        auto names = [] (int root, Scale sc, int variantIndex = 0)
        {
            StringArray out;
            for (auto& d : chords::diatonic (root, sc))
                out.add (variantIndex < (int) d.chords.size() ? d.chords[(size_t) variantIndex].name : String ("-"));
            return out.joinIntoString (" ");
        };
        auto numerals = [] (int root, Scale sc)
        {
            StringArray out;
            for (auto& d : chords::diatonic (root, sc))
                out.add (d.numeral);
            return out.joinIntoString (" ");
        };
        auto find = [] (int root, Scale sc, const String& name) -> std::optional<chords::Chord>
        {
            for (auto& d : chords::diatonic (root, sc))
                for (auto& c : d.chords)
                    if (c.name == name)
                        return c;
            return {};
        };
        const auto deg = String::fromUTF8 ("\xc2\xb0");
        check (names (0, Scale::major) == "C Dm Em F G Am Bdim" && names (0, Scale::major, 1) == "Cmaj7 Dm7 Em7 Fmaj7 G7 Am7 Bm7b5"
               && numerals (0, Scale::major) == "I ii iii IV V vi vii" + deg,
               "C major: C Dm Em F G Am Bdim, and their 7ths: " + names (0, Scale::major) + " / " + names (0, Scale::major, 1));
        check (names (9, Scale::minor) == "Am Bdim C Dm Em F G" && numerals (9, Scale::minor) == "i ii" + deg + " bIII iv v bVI bVII",
               "A minor: i ii-dim bIII iv v bVI bVII: " + numerals (9, Scale::minor));
        check (names (2, Scale::dorian) == "Dm Em F G Am Bdim C" && numerals (2, Scale::dorian).startsWith ("i ii bIII IV v vi")
               && names (4, Scale::mixolydian) == "E F#m G#dim A Bm C#m D" && numerals (4, Scale::mixolydian).endsWith ("bVII"),
               "the modes: D dorian has a major IV (G), E mixolydian a major bVII (D)");
        check (names (9, Scale::harmonicMinor) == "Am Bdim Caug Dm E F G#dim"
               && names (9, Scale::harmonicMinor, 1) == "Am(maj7) Bm7b5 Cmaj7#5 Dm7 E7 Fmaj7 G#dim7"
               && names (2, Scale::harmonicMinor).endsWith ("C#dim") && names (5, Scale::major).contains ("Bb")
               && names (3, Scale::major) == "Eb Fm Gm Ab Bb Cm Ddim",
               "harmonic minor has a major V and a diminished 7th on vii, and notes are spelled by letter (C#dim in D harmonic minor, Bb in F)");
        check (names (9, Scale::minorPentatonic) == names (9, Scale::minor) && names (7, Scale::majorPentatonic) == names (7, Scale::major)
               && find (9, Scale::blues, "A7") && find (9, Scale::blues, "D7") && find (9, Scale::blues, "E7") && ! find (9, Scale::minor, "A7"),
               "pentatonics use their parent's chords; the blues adds I7, IV7 and V7");
        const auto g = find (7, Scale::major, "Gsus4"), e5 = find (4, Scale::minor, "E5"), fsus4 = find (0, Scale::major, "Fsus4");
        check (g && e5 && ! fsus4 && find (0, Scale::major, "Fsus2") && ! find (0, Scale::major, "Bsus4") && ! find (0, Scale::major, "B5"),
               "sus and power chords only where their notes are in the key (no Fsus4 or B5 in C major)");

        // Every voicing of every chord in every key plays only the chord's notes, all of them,
        // with the root in the bass (triads up the neck come in each inversion), and fits a hand.
        int total = 0, chordsChecked = 0;
        String bad;
        for (int root = 0; root < 12; ++root)
            for (auto sc : keys::allScales())
                for (auto& d : chords::diatonic (root, sc))
                    for (auto& c : d.chords)
                    {
                        ++chordsChecked;
                        const auto tones = chords::tones (c);
                        const auto vs = chords::voicings (c);
                        if (vs.size() < 3 && bad.isEmpty())
                            bad = c.name + ": only " + String ((int) vs.size()) + " voicings";
                        for (auto& v : vs)
                        {
                            ++total;
                            std::set<int> heard;
                            for (auto p : v.pitches())
                                heard.insert (((p % 12) + 12) % 12);
                            const bool onlyTones = std::all_of (heard.begin(), heard.end(), [&] (int p)
                                                                { return std::find (tones.begin(), tones.end(), p) != tones.end(); });
                            // A 7th may leave out its 5th (the open C7 does).
                            const bool noFifth = tones.size() == 4 && chords::intervals (c.quality)[2] == 7
                                                 && heard.count (tones[2]) == 0 && heard.size() == 3;
                            const bool allTones = noFifth || heard.size() == std::set<int> (tones.begin(), tones.end()).size();
                            const auto ps = v.pitches();
                            const bool rootBass = ! ps.empty() && ps.front() % 12 == c.root;
                            int fretted = 0, barred = 0;
                            for (int s = 0; s < 6; ++s)
                            {
                                const int f = v.frets[(size_t) s];
                                if (f < -1 || f > chords::guitarFrets) fretted = 99;
                                if (f > 0) ++fretted;
                                if (v.barreFret > 0 && f == v.barreFret && s >= v.barreFrom && s <= v.barreTo) ++barred;
                            }
                            const int fingers = fretted - barred + (v.barreFret > 0 ? 1 : 0);
                            const bool span = v.lowestFret() == 0 || v.highestFret() - v.lowestFret() <= 4;
                            if (bad.length() < 200 && (! onlyTones || ! allTones || (v.group == chords::Voicing::shape && ! rootBass)
                                                  || fingers > 4 || ! span || ps.size() < 2))
                                bad << c.name << " " << v.name << " " << v.detail << "; ";
                        }
                    }
        check (bad.isEmpty() && chordsChecked > 500 && total > chordsChecked * 4,
               "every voicing plays the chord's notes and only those, root in the bass, playable: " + bad
               + " (" + String (total) + " voicings of " + String (chordsChecked) + " chords)");

        // The open chords players know, and barres where they belong.
        auto voicingsOf = [&] (int root, Scale sc, const String& name) { auto c = find (root, sc, name); return c ? chords::voicings (*c) : std::vector<chords::Voicing>(); };
        auto has = [] (const std::vector<chords::Voicing>& vs, std::vector<int> frets) -> const chords::Voicing*
        {
            for (auto& v : vs)
                if (v.frets == frets)
                    return &v;
            return nullptr;
        };
        const auto c = voicingsOf (0, Scale::major, "C"), gm = voicingsOf (0, Scale::major, "G"), am = voicingsOf (0, Scale::major, "Am");
        const auto f = voicingsOf (0, Scale::major, "F"), bb = voicingsOf (5, Scale::major, "Bb"), g7 = voicingsOf (0, Scale::major, "G7");
        const auto* fBarre = has (f, { 1, 3, 3, 2, 1, 1 });
        const auto* bbBarre = has (bb, { -1, 1, 3, 3, 3, 1 });
        check (! c.empty() && c.front().name == "Open" && c.front().frets == std::vector<int> { -1, 3, 2, 0, 1, 0 } && c.front().barreFret == 0
               && has (gm, { 3, 2, 0, 0, 0, 3 }) && has (am, { -1, 0, 2, 2, 1, 0 }) && has (g7, { 3, 2, 0, 0, 0, 1 }),
               "open C, G, Am and G7 are there, open chords first");
        check (fBarre != nullptr && fBarre->barreFret == 1 && fBarre->barreFrom == 0 && fBarre->barreTo == 5 && fBarre->name == "E shape"
               && bbBarre != nullptr && bbBarre->barreFret == 1 && bbBarre->barreFrom == 1 && bbBarre->barreTo == 5
               && has (f, { -1, 8, 10, 10, 10, 8 }),
               "F is an E-shape barre at fret 1 (and an A shape at 8); Bb an A shape barred at fret 1");
        const auto* top = has (c, { -1, -1, -1, 5, 5, 3 });
        int triads = 0;
        for (auto& v : c)
            if (v.group == chords::Voicing::upTheNeck)
            {
                ++triads;
                int played = 0;
                for (auto fr : v.frets) played += fr >= 0 ? 1 : 0;
                if (played != 3 || v.lowestFret() < 2) triads = -100;
            }
        check (top != nullptr && top->detail.startsWith ("Root position") && triads == 6,
               "C has triads up the neck: three inversions on the top strings and three on the middle ones");
        int fourNote = 0;
        for (auto& v : g7)
            if (v.group == chords::Voicing::upTheNeck)
                fourNote += (int) v.pitches().size() == 4 ? 1 : 0;
        check (fourNote >= 6, "7ths get four-note shapes on the top strings: " + String (fourNote));
        // Ukulele (G C E A, the G tuned up): all four strings, the chord's notes and only those.
        auto voicingsOn = [&] (int root, Scale sc, const String& name, chords::Instrument inst)
        {
            auto ch = find (root, sc, name);
            return ch ? chords::voicings (*ch, inst) : std::vector<chords::Voicing>();
        };
        const auto ukeC = voicingsOn (0, Scale::major, "C", chords::Instrument::ukulele);
        const auto ukeG = voicingsOn (0, Scale::major, "G", chords::Instrument::ukulele);
        const auto ukeF = voicingsOn (0, Scale::major, "F", chords::Instrument::ukulele);
        const auto ukeAm = voicingsOn (0, Scale::major, "Am", chords::Instrument::ukulele);
        check (! ukeC.empty() && ukeC.front().frets == std::vector<int> { 0, 0, 0, 3 } && has (ukeG, { 0, 2, 3, 2 })
               && has (ukeF, { 2, 0, 1, 0 }) && has (ukeAm, { 2, 0, 0, 0 }),
               "ukulele: the open C (0003), G (0232), F (2010) and Am (2000) are there, open C first");
        String ukeBad, bassBad, keysBad;
        int ukeCount = 0, bassCount = 0, keysCount = 0;
        for (int root = 0; root < 12; ++root)
            for (auto sc : keys::allScales())
                for (auto& d : chords::diatonic (root, sc))
                    for (auto& ch : d.chords)
                    {
                        const auto tones = chords::tones (ch);
                        auto onlyTones = [&] (const std::vector<int>& ps)
                        {
                            return std::all_of (ps.begin(), ps.end(), [&] (int p)
                                                { return std::find (tones.begin(), tones.end(), ((p % 12) + 12) % 12) != tones.end(); });
                        };
                        const auto uke = chords::voicings (ch, chords::Instrument::ukulele);
                        if (uke.empty() && ukeBad.length() < 200) ukeBad << ch.name << " has none; ";
                        for (auto& v : uke)
                        {
                            ++ukeCount;
                            if ((v.frets.size() != 4 || (v.pitches().size() != 4 && tones.size() > 2) || ! onlyTones (v.pitches())
                                 || (v.lowestFret() > 0 && v.highestFret() - v.lowestFret() > 3)) && ukeBad.length() < 200)
                                ukeBad << ch.name << " " << v.name << "; ";
                        }
                        const auto bass = chords::voicings (ch, chords::Instrument::bass);
                        if (bass.empty() && bassBad.length() < 200) bassBad << ch.name << " has none; ";
                        for (auto& v : bass)
                        {
                            ++bassCount;
                            const auto ps = v.pitches();
                            if ((v.frets.size() != 4 || ps.size() < 2 || ps.front() % 12 != ch.root || ! onlyTones (ps)) && bassBad.length() < 200)
                                bassBad << ch.name << " " << v.name << "; ";
                        }
                        const auto kb = chords::voicings (ch, chords::Instrument::keyboard);
                        for (auto& v : kb)
                        {
                            ++keysCount;
                            std::set<int> heard;
                            for (auto k : v.keys) heard.insert (k % 12);
                            if ((! v.frets.empty() || v.keys.front() < fretboard::keyboardLow || v.keys.back() > fretboard::keyboardHigh
                                 || ! onlyTones (v.keys) || heard.size() != std::set<int> (tones.begin(), tones.end()).size()
                                 || ! std::is_sorted (v.keys.begin(), v.keys.end())) && keysBad.length() < 200)
                                keysBad << ch.name << " " << v.name << " " << v.detail << "; ";
                        }
                        if ((int) kb.size() < (int) tones.size() && keysBad.length() < 200)
                            keysBad << ch.name << ": " << String ((int) kb.size()) << " voicings; ";
                    }
        check (ukeBad.isEmpty() && ukeCount > 2000, "every chord has ukulele shapes on all four strings, its notes only: " + ukeBad);
        check (bassBad.isEmpty() && bassCount > 2000, "every chord has bass shapes with the root lowest, its notes only: " + bassBad);
        check (keysBad.isEmpty() && keysCount > 2000, "every chord has keyboard voicings in each inversion, within C3 to B4: " + keysBad);
        const auto kbC = voicingsOn (0, Scale::major, "C", chords::Instrument::keyboard);
        const auto kbG7 = voicingsOn (0, Scale::major, "G7", chords::Instrument::keyboard);
        check (kbC.size() == 4 && kbC[0].keys == std::vector<int> { 60, 64, 67 } && kbC[1].name == "1st inversion"
               && kbC[1].keys == std::vector<int> { 52, 55, 60 }
               && kbC[3].name == "Spread" && kbC[3].keys.front() == 48 && kbG7.size() >= 4 && kbC[0].detail == "C4 E4 G4",
               "keyboard: C in root position is C4 E4 G4, then its inversions and a spread voicing with C3 below");

        auto joined = [] (const std::vector<String>& v) { StringArray a; for (auto& x : v) a.add (x); return a.joinIntoString (" "); };
        check (keys::spell (2, Scale::harmonicMinor, 61) == "C#" && keys::spell (6, Scale::major, 65) == "E#"
               && keys::spell (5, Scale::major, 70) == "Bb" && keys::spell (9, Scale::minorPentatonic, 60) == "C"
               && keys::spell (2, Scale::minor, 61) == keys::noteName (61, true),
               "a seven-note key spells each letter once (C# in D harmonic minor), other notes as before");
        const auto a7 = find (2, Scale::harmonicMinor, "A7"), bdim7 = find (0, Scale::harmonicMinor, "Bdim7");
        check (a7 && bdim7 && joined (chords::toneNames (*a7, true)) == "A C# E G" && joined (chords::toneNames (*bdim7, true)) == "B D F Ab",
               "a chord's tones are spelled from its root: A7 is A C# E G, Bdim7 B D F Ab");
        check (chords::toneLabel (chords::Quality::minor7, 3) == "b3" && chords::toneLabel (chords::Quality::diminished7, 9) == "bb7"
               && chords::toneLabel (chords::Quality::major, 0) == "R" && chords::suffix (chords::Quality::halfDiminished7) == "m7b5",
               "chord tones are named R, 3, b3, 5, b7...");
    }

    std::cout << "\nMixer strip layout" << std::endl;
    {
        namespace sl = striplayout;
        // Tall: everything shows, and the fader gets the rest.
        const auto tall = sl::plan (900, 2);
        check (tall.io && tall.inserts && tall.eq && tall.sends && tall.sendRows == 1 && tall.height == 900
               && tall.faderHeight() >= sl::faderComfortable, "a tall mixer shows every section");

        // The order sections give way in as the mixer gets shorter.
        bool ordered = true, keepsEssentials = true, noGaps = true, notTooSoon = true;
        for (int returns : { 0, 1, 3, 4, 7 })
            for (int h = 0; h <= 1200; ++h)
            {
                const auto p = sl::plan (h, returns);
                const int dropped = ! p.inserts + ! p.eq + ! p.io + ! p.sends;
                ordered = ordered && (p.eq || ! p.inserts) && (p.io || ! p.eq) && (p.sends || ! p.io);
                // The fader, its readout and the buttons always fit; past the minimum, the mixer scrolls.
                keepsEssentials = keepsEssentials && p.faderHeight() >= sl::faderMinimum && p.height >= h
                                  && p.height == sl::essentials (p.faderHeight(), p.compact) + p.sectionsHeight();
                // A strip only gets taller than the mixer once there's nothing left to give way.
                noGaps = noGaps && (! p.scrolls (h) || (dropped == 4 && p.compact && p.faderHeight() == sl::faderMinimum));
                ordered = ordered && (! p.compact || ! p.sends);
                // A section goes only when it doesn't fit beside a comfortable fader.
                if (dropped > 0)
                {
                    const int lastGone = p.compact ? 0 : ! p.sends ? sl::sendsHeight (p.sendRows) : ! p.io ? sl::ioHeight
                                       : ! p.eq ? sl::eqHeight : sl::insertsHeight;
                    notTooSoon = notTooSoon && sl::essentials (sl::faderComfortable) + p.sectionsHeight() + lastGone > h;
                }
            }
        check (ordered, "inserts give way first, then the EQ, then the routing, then the sends, then the strip goes compact");
        check (notTooSoon, "a section goes only when it doesn't fit beside a comfortable fader");
        check (keepsEssentials, "the fader (at least its minimum), dB readout and buttons always fit");
        check (noGaps, "the mixer scrolls only once every other section has gone and the fader is at its minimum");

        // The reported case: the plug-in tray dragged to its tallest leaves the strips ~140-150 px.
        for (int h : { 140, 150, 200 })
        {
            const auto shortMixer = sl::plan (h, 1);
            check (! shortMixer.inserts && ! shortMixer.eq && ! shortMixer.io && ! shortMixer.scrolls (h)
                   && shortMixer.faderHeight() >= sl::faderMinimum,
                   "a " + String (h) + " px mixer keeps the fader, readout and buttons without scrolling: "
                       + String (shortMixer.faderHeight()) + " px fader" + (shortMixer.compact ? ", pan beside it" : ""));
        }
        const auto midMixer = sl::plan (420, 1);
        check (midMixer.sends && midMixer.faderHeight() >= sl::faderComfortable && ! midMixer.scrolls (420),
               "a mid-height mixer drops sections to keep a comfortable fader, without scrolling");
        check (sl::sendRowsFor (0) == 0 && sl::sendRowsFor (3) == 1 && sl::sendRowsFor (4) == 2, "send knobs wrap three to a row");
    }

    std::cout << "\nThe piano roll's note editing" << std::endl;
    {
        namespace ne = noteedit;
        auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-6; };
        // A bar of C, E, G eighths and a held low C under them.
        auto phrase = []
        {
            return ne::Notes { { 60, 0.0, 0.5, 0.9f }, { 64, 0.5, 0.5, 0.5f }, { 67, 1.0, 0.5, 0.7f }, { 48, 0.0, 2.0, 0.6f } };
        };

        // Copy, paste and duplicate.
        {
            auto n = phrase();
            const auto clip = ne::copy (n, { 1, 2 });
            check (clip.size() == 2 && near (clip[0].start, 0.0) && near (clip[1].start, 0.5) && clip[0].pitch == 64,
                   "copy keeps the notes' spacing from the first one");
            const auto added = ne::paste (n, clip, 3.0, 4.0);
            check (n.size() == 6 && added == ne::Selection { 4, 5 } && near (n[4].start, 3.0) && near (n[5].start, 3.5),
                   "paste puts the notes at the marker and selects them");
            const auto cut = ne::paste (n, clip, 3.75, 4.0);
            check (cut.size() == 1 && n.size() == 7, "paste leaves out notes past the clip's end");

            auto d = phrase();
            const auto dup = ne::duplicate (d, { 0, 1 }, 0.25, 8.0);
            check (d.size() == 6 && dup == ne::Selection { 4, 5 } && near (d[4].start, 1.0) && near (d[5].start, 1.5) && d[5].pitch == 64,
                   "duplicate copies the selection to just after itself");
            auto d2 = phrase();
            ne::duplicate (d2, { 0, 1, 2 }, 1.0, 8.0);
            check (near (d2.back().start, 3.0), "duplicate rounds the selection's span up to whole grid steps");
            auto d3 = phrase();
            check (ne::duplicate (d3, { 3 }, 0.25, 2.0).empty() && d3.size() == 4, "a copy past the clip's end is left out");
        }

        // Nudging, lengthening, the left edge, transposing.
        {
            auto n = phrase();
            ne::nudge (n, { 1, 2 }, 0.25);
            check (near (n[1].start, 0.75) && near (n[2].start, 1.25) && near (n[0].start, 0.0), "nudge moves only the selection");
            ne::nudge (n, { 1, 2 }, -2.0);
            check (near (n[1].start, 0.0) && near (n[2].start, 0.5), "nudging back stops at the clip's start, keeping the spacing");
            ne::lengthen (n, { 0 }, -1.0, 0.125);
            check (near (n[0].length, 0.125), "shortening stops at the shortest length");
            auto edge = n[3];
            ne::moveStart (edge, 1.0, 0.125);
            check (near (edge.start, 1.0) && near (edge.start + edge.length, 2.0), "dragging the left edge keeps the end");
            ne::moveStart (edge, 5.0, 0.125);
            check (near (edge.length, 0.125), "the left edge can't pass the end");
            ne::transpose (n, { 0, 3 }, 70);
            check (n[0].pitch == 127 && n[3].pitch == 118, "transposing keeps pitches in range");
        }

        // Velocity: relative drags and ramps.
        {
            auto n = phrase();
            const auto before = n;
            ne::offsetVelocity (n, before, { 0, 1, 2 }, -0.2f);
            check (std::abs (n[0].velocity - 0.7f) < 1.0e-4f && std::abs (n[1].velocity - 0.3f) < 1.0e-4f && n[0].velocity > n[2].velocity,
                   "a velocity drag moves the notes together, keeping louder ones louder");
            ne::offsetVelocity (n, before, { 0, 1 }, 0.5f);
            check (exactlyEqual (n[0].velocity, 1.0f) && std::abs (n[1].velocity - 1.0f) < 1.0e-4f, "velocity tops out at full");

            auto r = phrase();
            const int changed = ne::velocityLine (r, { 0, 1, 2, 3 }, 0.0, 0.2f, 1.0, 1.0f);
            check (changed == 4 && std::abs (r[0].velocity - 0.2f) < 1.0e-4f && std::abs (r[1].velocity - 0.6f) < 1.0e-4f
                       && std::abs (r[2].velocity - 1.0f) < 1.0e-4f,
                   "a line across the velocity lane ramps the notes under it");
            auto r2 = phrase();
            check (ne::velocityLine (r2, { 0, 1, 2 }, 0.4, 0.1f, 0.6, 0.1f) == 1 && exactlyEqual (r2[0].velocity, 0.9f),
                   "a ramp changes only the notes it crosses");
        }

        // Legato, split, glue, reverse, invert.
        {
            ne::Notes n { { 60, 0.0, 0.25, 0.8f }, { 64, 0.0, 0.25, 0.8f }, { 62, 1.0, 0.25, 0.8f }, { 65, 2.5, 0.25, 0.8f } };
            ne::legato (n, { 0, 1, 2, 3 });
            check (near (n[0].length, 1.0) && near (n[1].length, 1.0) && near (n[2].length, 1.5) && near (n[3].length, 0.25),
                   "legato runs each note (a chord's together) on to the next, leaving the last");

            ne::Notes s { { 60, 0.1, 0.9, 0.7f } };
            const auto pieces = ne::splitAtGrid (s, { 0 }, 0.25);
            check (s.size() == 4 && pieces.size() == 4 && near (s[0].length, 0.15) && near (s[1].start, 0.25) && near (s[3].start, 0.75)
                       && near (s[3].start + s[3].length, 1.0),
                   "split cuts a note at each grid line inside it");
            const auto glued = ne::glue (s, pieces);
            check (s.size() == 1 && glued == ne::Selection { 0 } && near (s[0].start, 0.1) && near (s[0].length, 0.9),
                   "glue joins a pitch's notes back into one");

            auto g = phrase();
            g.push_back ({ 64, 3.0, 0.5, 0.4f });
            const auto kept = ne::glue (g, { 0, 1, 4 });
            check (g.size() == 4 && kept == ne::Selection { 0, 1 } && g[1].pitch == 64 && near (g[1].start, 0.5) && near (g[1].length, 3.0)
                       && std::abs (g[1].velocity - 0.5f) < 1.0e-4f,
                   "glue joins only notes of the same pitch, keeping the first one's velocity");

            auto rv = phrase();
            ne::reverse (rv, { 0, 1, 2 });
            check (near (rv[0].start, 1.0) && near (rv[1].start, 0.5) && near (rv[2].start, 0.0) && near (rv[3].start, 0.0),
                   "reverse plays the selection backwards in the same span");
            auto iv = phrase();
            ne::invert (iv, { 0, 1, 2 });
            check (iv[0].pitch == 67 && iv[1].pitch == 63 && iv[2].pitch == 60 && iv[3].pitch == 48,
                   "invert swaps the lowest and highest pitches");
        }

        // Quantize: strength, swing, ends, everything when nothing is selected.
        {
            ne::Notes n { { 60, 0.3, 0.4, 0.8f }, { 62, 1.1, 0.3, 0.8f } };
            auto full = n;
            ne::quantize (full, {}, { 0.25, 1.0f, 0.0f, true });
            check (near (full[0].start, 0.25) && near (full[0].length, 0.5) && near (full[1].start, 1.0) && near (full[1].length, 0.5),
                   "quantize moves every note's start and end to the grid when none are selected");
            auto half = n;
            ne::quantize (half, { 0 }, { 0.25, 0.5f, 0.0f, true });
            check (near (half[0].start, 0.275) && near (half[1].start, 1.1), "half strength goes half way, and only the selection");
            auto starts = n;
            ne::quantize (starts, {}, { 0.25, 1.0f, 0.0f, false });
            check (near (starts[0].start, 0.25) && near (starts[0].length, 0.4), "quantizing starts only keeps the lengths");

            const ne::QuantizeOptions swung { 0.5, 1.0f, 1.0f, true };
            check (near (ne::quantizeTarget (0.6, swung), 0.5 + 0.5 / 3.0) && near (ne::quantizeTarget (0.95, swung), 1.0)
                       && near (ne::quantizeTarget (1.7, swung), 1.5 + 0.5 / 3.0),
                   "full swing puts the off-beat eighths on the triplet");
            check (near (ne::quantizeTarget (0.6, { 0.5, 1.0f, 0.5f, true }), 0.5 + 0.5 / 6.0), "half swing goes half as late");
        }

        auto n = phrase();
        n.push_back ({ 60, 3.0, 0.5, 0.5f });
        check (ne::notesOfPitch (n, 60) == ne::Selection { 0, 4 }, "clicking a key selects every note of its pitch");
        auto r = phrase();
        ne::remove (r, { 0, 2 });
        check (r.size() == 2 && r[0].pitch == 64 && r[1].pitch == 48, "delete removes the selected notes");
    }

    automationTests (host, pool, props, dir);
    drumSamplerTests (host, pool, props, dir);
    keysSamplerTests (host, pool, props, dir);
    allNotesOffTests (host, pool, props, dir);
    playheadClockTests (host, pool, props);
    midiInputChannelTests (host, pool, props);
    midiInputCloseTests (host, pool, props);
    drumSequencerTests (host, pool, props, dir);
    sessionTests (host, pool, props, dir);
    launchRecordingTests (host, pool, props, dir);
    controlSurfaceTests (host, pool, props);
    launchInputTests (host, pool, props);
    controllerMapTests (host, pool, props);
    rangeTests (host, pool, props, dir);
    tempoTests (host, pool, props, dir);
    tempoLaunchTests (host, pool, props, dir);
    tempoFileTests (host, pool, props, dir);

    engine.setEdit (nullptr);
    std::cout << (failures == 0 ? "\nAll tests passed." : "\n" + String (failures) + " test(s) FAILED.") << std::endl;
    return failures == 0 ? 0 : 1;
}
