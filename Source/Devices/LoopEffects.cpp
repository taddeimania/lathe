#include "LoopEffects.h"
#include "Reverb/Engine.h"
#include "Delay/Engine.h"

namespace lathe::devices
{
namespace
{
struct Division { const char* name; double beats; };
const std::vector<Division>& divisions()
{
    static const std::vector<Division> d { { "1/16", 0.25 }, { "1/8T", 1.0 / 3 }, { "1/8", 0.5 }, { "1/4T", 2.0 / 3 }, { "1/8D", 0.75 },
                                           { "1/4", 1.0 }, { "1/4D", 1.5 }, { "1/2", 2.0 }, { "1 bar", 4.0 } };
    return d;
}

/** One side of the filter: 24 dB an octave, made of two state-variable stages, so it can be swept fast. */
struct Sweep
{
    struct Stage
    {
        float a = 0.0f, b = 0.0f;   // what it holds
        void step (float x, float g, float k, float h, float& low, float& high) noexcept
        {
            high = (x - (g + k) * a - b) * h;
            const float v = g * high, band = v + a;
            a = band + v;
            const float w = g * band;
            low = w + b;
            b = low + w;
        }
    };
    Stage stages[2];
    void reset() noexcept   { stages[0] = stages[1] = {}; }
    float process (float x, float g, bool thin) noexcept
    {
        // The two stages of a fourth-order Butterworth, the second a little more resonant than that.
        static constexpr float damping[2] = { 1.848f, 0.65f };
        for (int i = 0; i < 2; ++i)
        {
            float low = 0.0f, high = 0.0f;
            stages[i].step (x, g, damping[i], 1.0f / (1.0f + g * (g + damping[i])), low, high);
            x = thin ? high : low;
        }
        return x;
    }
};

class LoopEffects final : public Device
{
public:
    LoopEffects() : Device (loopfx::kId, loopfx::kName, Kind::effect, layout())
    {
        setCurrentProgram (0);
    }

    static AudioProcessorValueTreeState::ParameterLayout layout()
    {
        StringArray notes;
        for (auto& d : divisions())
            notes.add (d.name);
        AudioProcessorValueTreeState::ParameterLayout l;
        l.add (number (loopfx::kFilter, "Filter", { -1.0f, 1.0f }, 0.0f, [] (float v)
        {
            return std::abs (v) < kOff ? String ("Off") : (v < 0 ? "Darker " : "Thinner ") + String (roundToInt (std::abs (v) * 100.0f));
        }));
        l.add (percent (loopfx::kEcho, "Echo", 0.0f));
        l.add (percent (loopfx::kSpace, "Space", 0.0f));
        l.add (number (loopfx::kFade, "Fade", { 0.0f, loopfx::kMostFade }, 0.0f, [] (float v)
        {
            return v < 0.005f ? String ("Off") : "-" + String (roundToInt (v * 100.0f)) + "% each time";
        }));
        l.add (choice ("note", "Echo note", notes, 4));   // 1/8D
        l.add (percent ("repeats", "Repeats", 0.5f));
        l.add (number ("size", "Space length", { 0.5f, 12.0f, 0.0f, 0.5f }, 4.0f, [] (float v) { return secondsText (v); }));
        return l;
    }

    String blurb() const override   { return "The Looper's four knobs: a filter, echo, space, and how older layers fade."; }

    std::vector<Section> sections() const override
    {
        return {
            { "Loop", { { loopfx::kFilter, "Filter", "Darker to the left, thinner to the right, off in the middle." },
                        { loopfx::kEcho, "Echo", "Echoes in time with the song. Turn it down and the last ones ring out." },
                        { loopfx::kSpace, "Space", "Puts it in a big room. Turn it down and the tail rings out." },
                        { loopfx::kFade, "Fade", "On a looper's ring: while you add a layer, what's already there gets this much quieter each time round." } } },
            { "Echo", { { "note", "Note", "The time between echoes." },
                        { "repeats", "Repeats", "How many echoes." } } },
            { "Space", { { "size", "Length", "How long the space rings." } } } };
    }

    std::vector<Preset> presets() const override
    {
        auto make = [] (const char* name, float filter, float echo, float space, float fade, int note, float repeats, float size)
        {
            return Preset { name, { { loopfx::kFilter, filter }, { loopfx::kEcho, echo }, { loopfx::kSpace, space }, { loopfx::kFade, fade },
                                    { "note", (float) note }, { "repeats", repeats }, { "size", size } } };
        };
        return { make ("Off", 0.0f, 0.0f, 0.0f, 0.0f, 4, 0.5f, 4.0f),
                 make ("Dub echoes", -0.15f, 0.55f, 0.15f, 0.0f, 4, 0.72f, 3.0f),
                 make ("Under water", -0.6f, 0.15f, 0.4f, 0.0f, 5, 0.5f, 5.0f),
                 make ("Far away", 0.4f, 0.1f, 0.65f, 0.0f, 5, 0.4f, 7.0f),
                 make ("Tape loop", -0.2f, 0.0f, 0.3f, 0.2f, 4, 0.5f, 5.0f),
                 make ("Slow drift", -0.1f, 0.35f, 0.6f, 0.35f, 7, 0.65f, 10.0f) };
    }

    void prepareToPlay (double sampleRate, int block) override
    {
        rate = (float) sampleRate;
        echoes.prepare (sampleRate, kPiece);
        room.prepare (sampleRate, kPiece);
        ignoreUnused (block);
        reset();
    }

    void reset() override
    {
        echoes.reset();
        room.reset();
        for (auto& s : sweeps)
            s.reset();
        filter = jlimit (-1.0f, 1.0f, get (loopfx::kFilter));
        echo = get (loopfx::kEcho);
        space = get (loopfx::kSpace);
        echoQuiet = roomQuiet = std::numeric_limits<int>::max() / 2;
    }

    double getTailLengthSeconds() const override
    {
        return jmax (get (loopfx::kEcho) > 0.0f ? 8.0 : 0.0, get (loopfx::kSpace) > 0.0f ? (double) get ("size") * 1.5 : 0.0);
    }

    void processBlock (AudioBuffer<float>& buffer, MidiBuffer& midi) override
    {
        ScopedNoDenormals noDenormals;
        midi.clear();
        const int n = buffer.getNumSamples(), channels = jmin (2, buffer.getNumChannels());
        if (n == 0 || channels == 0)
            return;
        if (channels == 2 && getTotalNumInputChannels() < 2)
            buffer.copyFrom (1, 0, buffer, 0, 0, n);
        const double beat = 60000.0 / tempo();
        for (int from = 0; from < n; from += kPiece)
            piece (buffer, from, jmin (kPiece, n - from), channels, beat);
    }

private:
    static constexpr int kPiece = 64;
    static constexpr float kOff = 0.02f;      // around the middle, the filter is out
    static constexpr float kSilent = 1.0e-5f;

    double tempo()
    {
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
                if (auto bpm = pos->getBpm())
                    return jlimit (20.0, 400.0, *bpm);
        return 120.0;
    }

    static float peakOf (const float* x, int n) noexcept
    {
        const auto r = FloatVectorOperations::findMinAndMax (x, n);
        return jmax (-r.getStart(), r.getEnd());
    }

    void piece (AudioBuffer<float>& buffer, int from, int n, int channels, double beatMs) noexcept
    {
        float* out[2] = { buffer.getWritePointer (0, from), buffer.getWritePointer (channels - 1, from) };
        const float ease = 1.0f - std::exp (-(float) n / (0.02f * rate));   // knobs settle in 20 ms
        auto towards = [ease] (float& now, float target)
        {
            const float was = now;
            now += (target - now) * ease;
            if (std::abs (target - now) < 1.0e-4f)
                now = target;
            return was;
        };

        // The filter: off in the middle is the sound untouched.
        const float turned = jlimit (-1.0f, 1.0f, get (loopfx::kFilter));
        const float was = towards (filter, std::abs (turned) < kOff ? 0.0f : turned);
        if (was != 0.0f || filter != 0.0f)
        {
            const float d0 = jmin (1.0f, std::abs (was) / 0.06f), d1 = jmin (1.0f, std::abs (filter) / 0.06f);
            for (int ch = 0; ch < channels; ++ch)
                for (int i = 0; i < n; ++i)
                {
                    const float t = (float) (i + 1) / (float) n, x = was + (filter - was) * t;
                    if ((i & 7) == 0 || i == n - 1)
                        cut = tuning (x);
                    const float dry = out[ch][i];
                    out[ch][i] = dry + (sweeps[ch].process (dry, cut, x > 0.0f) - dry) * (d0 + (d1 - d0) * t);
                }
        }
        else
            for (auto& s : sweeps)
                s.reset();

        // Echo and Space are sends: turning one down stops feeding it, and what's in it rings out.
        float wet[2][kPiece], send[2][kPiece];
        const float echoWas = towards (echo, get (loopfx::kEcho)), spaceWas = towards (space, get (loopfx::kSpace));
        auto feed = [&] (float a, float b, bool withEchoes)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < n; ++i)
                    send[ch][i] = (out[ch][i] + (withEchoes ? wet[ch][i] : 0.0f)) * (a + (b - a) * (float) (i + 1) / (float) n);
            return jmax (peakOf (send[0], n), peakOf (send[1], n));
        };

        const auto note = divisions()[(size_t) jlimit (0, (int) divisions().size() - 1, geti ("note"))].beats;
        const float gap = jmin (2500.0f, (float) (note * beatMs));
        bool echoing = false;
        // (Half the knob is echoes as loud as the loop's own level needs; the last part is for throws.)
        if (feed (echoWas * 0.9f, echo * 0.9f, false) > kSilent)
            echoQuiet = 0;
        if (echoQuiet < (int) (rate * (0.25f + 1.5f * gap * 0.001f)))
        {
            dly::EngineSettings s;
            s.type = dly::TTape;
            const auto& st = dly::typeInfo (s.type).start;
            s.timeMs = gap;
            s.repeats = get ("repeats") * 0.9f;   // they always die away
            s.a = st.a;
            s.b = 0.0f;       // no hiss: layers would pile it up, and it would never go quiet
            s.c = st.c;
            s.mode = st.mode;
            s.filter = 0.3f;
            s.grit = 0.15f;
            s.speed = st.speed;
            s.depth = 0.12f;
            s.stereo = 0;     // a loop keeps its place from side to side
            s.mix = 1.0f;
            echoes.process (send[0], send[1], wet[0], wet[1], n, s);
            echoQuiet = jmax (peakOf (wet[0], n), peakOf (wet[1], n)) > kSilent ? 0 : echoQuiet + n;
            echoing = true;
        }

        if (feed (spaceWas * 0.8f, space * 0.8f, echoing) > kSilent)
            roomQuiet = 0;
        float tail[2][kPiece];
        const bool ringing = roomQuiet < (int) (rate * 0.5f);
        if (ringing)
        {
            rvb::EngineSettings s;
            s.type = rvb::TConcertHall;
            const auto& st = rvb::typeInfo (s.type).start;
            s.decay = get ("size");
            s.size = 0.65f;
            s.predelayMs = 18.0f;
            s.diffusion = st.diffusion;
            s.early = st.early * 0.6f;
            s.a = st.a;
            s.b = st.b;
            s.c = st.c;
            s.mode = st.mode;
            s.tone = 0.42f;
            s.lowCutHz = 120.0f;   // five loops in one room don't turn to mud
            s.mix = 1.0f;
            room.process (send[0], send[1], tail[0], tail[1], n, s);
            roomQuiet = jmax (peakOf (tail[0], n), peakOf (tail[1], n)) > kSilent ? 0 : roomQuiet + n;
        }

        auto add = [&] (const float* l, const float* r)
        {
            if (channels == 2)
            {
                FloatVectorOperations::add (out[0], l, n);
                FloatVectorOperations::add (out[1], r, n);
            }
            else
            {
                FloatVectorOperations::addWithMultiply (out[0], l, 0.5f, n);
                FloatVectorOperations::addWithMultiply (out[0], r, 0.5f, n);
            }
        };
        if (echoing)  add (wet[0], wet[1]);
        if (ringing)  add (tail[0], tail[1]);
    }

    /** Where the knob is, as the filter's tuning: 20 kHz down to 110 Hz, or 20 Hz up to 5 kHz. */
    float tuning (float x) const noexcept
    {
        const float hz = x < 0.0f ? 20000.0f * std::pow (110.0f / 20000.0f, -x) : 20.0f * std::pow (250.0f, x);
        return std::tan (MathConstants<float>::pi * jmin (hz, rate * 0.45f) / rate);
    }

    float rate = 48000.0f, cut = 0.0f;
    float filter = 0.0f, echo = 0.0f, space = 0.0f;   // where the knobs have got to
    Sweep sweeps[2];
    dly::Engine echoes;
    rvb::Engine room;
    int echoQuiet = 0, roomQuiet = 0;                 // samples since each was last heard
};
} // namespace

std::unique_ptr<Device> makeLoopEffects()   { return std::make_unique<LoopEffects>(); }
} // namespace lathe::devices
