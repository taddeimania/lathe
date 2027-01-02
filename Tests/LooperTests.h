#pragma once

// The looper's tests (docs/looper-engine.md), with EngineTests.cpp's helpers. LatheTests --looper runs just these.

#include "Engine/Looper.h"
#include "Devices/LoopEffects.h"

namespace
{
/** Somebody playing into a looper track, by way of an Input track, and what comes out of the speakers.
    Times are samples since the interface started ("wall"): what's played at wall w reaches Lathe inLat later,
    and what Lathe renders at wall w is heard outLat later. */
struct LooperRig
{
    LooperRig (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir, int blockSize = 256, int inputPluginLatency = 0,
               int inLatency = 100, int outLatency = 200, int rings = 1)
        : engine (host, pool, props), device (2, 2, inLatency, outLatency, blockSize), block (blockSize), inLat (inLatency), outLat (outLatency), graph (inputPluginLatency)
    {
        static int number = 0;
        edit.workDir = dir.getChildFile ("looper " + String (++number));
        edit.workDir.createDirectory();
        edit.sampleRate = 48000.0;
        edit.tempo = 120.0;
        source = edit.addTrack (TrackKind::audio, "Input");
        source->input.channel = 0;
        source->input.stereo = true;
        source->mute = true;   // just the loops in the speakers
        if (inputPluginLatency > 0)
            source->plugins.push_back (makeTestSlot (std::make_unique<LatencyPlugin> (inputPluginLatency), "Latency"));
        for (int i = 0; i < rings; ++i)
        {
            auto t = edit.addTrack (TrackKind::audio, "Ring " + String (i + 1));
            t->input.track = source->id;
            edit.setLooper (*t, true);
            loops.push_back (t);
        }
        engine.setEdit (&edit);
        engine.audioDeviceAboutToStart (&device);
        engine.rebuild();
        engine.serviceLoops();
    }
    ~LooperRig()
    {
        engine.audioDeviceStopped();
        engine.setEdit (nullptr);
    }

    /** Plays on until wall `to`. `service`: the message thread does its part now and then. */
    void run (int64 to, bool service = true)
    {
        AudioBuffer<float> in (2, block), outs (2, block);
        while (wall < to)
        {
            for (int i = 0; i < block; ++i)
            {
                const float v = play ? play (wall + i - inLat) : 0.0f;
                in.setSample (0, i, v);
                in.setSample (1, i, v);
            }
            engine.audioDeviceIOCallbackWithContext (in.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, block, {});
            if (keep)
                out.insert (out.end(), outs.getReadPointer (0), outs.getReadPointer (0) + block);
            wall += block;
            if ((sinceService += block) >= 4800)
            {
                sinceService = 0;
                engine.waitForLoopFiles();
                if (service)
                    engine.serviceLoops();
            }
        }
    }
    /** The button goes down (and up again) at this wall time, which comes up in the next block. */
    void press (int64 at, int ring = 0, int row = -1)
    {
        run (at);
        engine.loopPress (loops[(size_t) ring]->id, row, (int) (wall - at));
    }
    void release (int64 at, int ring = 0)
    {
        run (at);
        engine.loopRelease (loops[(size_t) ring]->id, (int) (wall - at));
    }
    void tap (int64 at, int ring = 0, int row = -1, int held = 2400)
    {
        press (at, ring, row);
        release (at + held, ring);
    }
    void hold (int64 at, int ring = 0)          { tap (at, ring, -1, 30000); }
    void doubleTap (int64 at, int ring = 0)     { tap (at, ring, -1, 2400); tap (at + 7200, ring, -1, 2400); }
    /** Runs on until everything recorded is in the song. */
    void settle (int ring = 0)
    {
        run (wall + 1);
        for (int i = 0; i < 4000; ++i)
        {
            engine.serviceLoops();
            run (wall + 1, false);
            if (! engine.getLoopStatus (loops[(size_t) ring]->id).busy)
                return;
            Thread::sleep (1);
        }
        check (false, "the looper's recordings get into the song");
    }
    loops::State state (int ring = 0)   { return engine.getLoopStatus (loops[(size_t) ring]->id).state; }
    Clip* clip (int ring = 0, int row = 0)  { return edit.slotClip (*loops[(size_t) ring], row); }

    Edit edit;
    Engine engine;
    FakeDevice device;
    std::shared_ptr<Track> source;
    std::vector<std::shared_ptr<Track>> loops;
    std::function<float (int64)> play;
    const int block, inLat, outLat, graph;
    int64 wall = 0;
    int sinceService = 0;
    bool keep = true;
    std::vector<float> out;
};

float loopNoise (int64 at)
{
    auto x = (uint64) at * 0x9E3779B97F4A7C15ull + 0x1234567ull;
    x ^= x >> 31;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 29;
    return (float) ((double) (x & 0xffffffu) / 16777216.0 - 0.5);
}

void looperSpike (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Looper: closing a loop" << std::endl;
    auto tone = [] (int64 w) { return 0.5f * std::sin ((float) (((w % 100) + 100) % 100) * MathConstants<float>::twoPi / 100.0f); };

    for (int latency : { 0, 1000 })
        for (int block : { 32, 64, 128, 256, 512, 1024, 2048 })
        {
            LooperRig rig (host, pool, props, dir, block, latency);
            rig.loops[0]->loopSetup.beatsInBar = 1;
            rig.engine.rebuild();
            rig.play = tone;
            rig.press (10000);
            const auto start = rig.wall;               // the song starts with the next block
            rig.release (12000);
            rig.tap (start + latency + 200 + 24000 + 700);   // a little late, by ear
            rig.run (start + 24000 * 8);
            rig.settle();
            rig.run (start + 24000 * 11);
            // (from the first repeat on, as soon as the late tap could be known)
            const auto from = jmax (start + 24000 + latency, start + 2 * latency + 200 + 24000 + 700 + block) + 64;
            int64 where = 0;
            const float worst = worstError (rig.out, from, (int64) rig.out.size(), [&] (int64 x) { return tone (10000 + x - latency - start); }, &where);
            const auto* c = rig.clip();
            check (worst < 1.0e-3f && c != nullptr && c->layers.size() == 1 && std::abs (c->length - 1.0) < 1.0e-9,
                   "no seam at " + String (block) + " samples, " + String (latency) + " of plug-in delay (worst " + String (worst, 5) + " at " + String (where - start) + ")");
        }

    std::cout << "Looper: Free loops" << std::endl;
    for (int length : { 960, 4800, 350400 })
        for (int latency : { 0, 3000 })
            for (int block : { 32, 2048 })
            {
                LooperRig rig (host, pool, props, dir, block, latency);
                rig.loops[0]->loopSetup.free = true;
                rig.engine.rebuild();
                rig.play = loopNoise;
                rig.press (10000);
                const int64 down = 10000;   // (the song starts with the next block, a moment after)
                rig.release (10000 + jmin (500, length / 2));
                rig.press (down + length);
                rig.release (down + length + 300);
                rig.run (down + length * 3 + latency * 3 + 20000);
                rig.settle();
                rig.run (rig.wall + length * 2 + 9600);
                const auto* c = rig.clip();
                const int fade = loops::seamFade (48000.0, length);
                float worst = 0.0f;
                int64 heard = -1;
                for (int64 x = down; x < (int64) rig.out.size(); ++x)
                {
                    const int64 at = (((x - latency - down) % length) + length) % length;
                    const bool silent = rig.out[(size_t) x] == 0.0f;
                    if (heard < 0 && ! silent && std::abs (rig.out[(size_t) x] - loopNoise (down + at)) < 1.0e-6f && at < length - fade)
                        heard = x;
                    if (heard >= 0 && x > heard + 64 && at < length - fade)
                        worst = jmax (worst, std::abs (rig.out[(size_t) x] - loopNoise (down + at)));
                }
                check (c != nullptr && c->loop.samples == length && worst < 1.0e-5f && heard >= 0 && heard - down < length + 2 * latency + 300 + jmax (length, block) + block,
                       "Free, " + String (length) + " samples, " + String (latency) + " of delay, blocks of " + String (block) + " (worst " + String (worst, 6)
                           + ", first heard " + String (heard - down) + ", " + (c != nullptr ? String (c->loop.samples) : String ("none")) + ")");
            }
}

/** LatheTests --looper cost: eight loops of eight layers against the processor, and a tempo change. */
void looperCost (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    const int block = 128;
    LooperRig rig (host, pool, props, dir, block, 0, 100, 200, 8);
    rig.keep = false;
    const int64 length = 4 * 96000;   // four bars
    for (int r = 0; r < 8; ++r)
    {
        Clip c;
        c.kind = ClipKind::audio;
        c.name = "Loop";
        c.loop.length = 16.0;
        for (int l = 0; l < 8; ++l)
        {
            AudioBuffer<float> b (2, (int) length + 960);
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const float v = 0.1f * loopNoise (i + r * 1000003 + l * 7000001);
                b.setSample (0, i, v);
                b.setSample (1, i, -v);
            }
            const auto f = rig.edit.getAudioDir().getChildFile ("cost " + String (r) + " " + String (l) + ".wav");
            f.getParentDirectory().createDirectory();
            std::unique_ptr<OutputStream> stream (f.createOutputStream());
            WavAudioFormat wav;
            auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32)
                                                      .withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            LoopLayer layer;
            layer.uid = r * 100 + l + 1;
            layer.file = f;
            layer.offset = 240;
            layer.length = length - 240;
            layer.fade = 240;
            layer.bpm = 120.0;
            c.layers.push_back (layer);
        }
        rig.edit.updateLoopClip (c);
        rig.edit.setSlotClip (*rig.loops[(size_t) r], 0, c);
    }
    rig.engine.setProcessingThreads (1);
    rig.engine.rebuild();
    for (auto& t : rig.loops)
        rig.engine.launchSlot (t->id, 0);
    rig.keep = true;
    rig.run (96000);
    rig.keep = false;
    auto measure = [&] (const String& what)
    {
        rig.engine.beginMeasurement (0);
        rig.run (rig.wall + 480000, false);
        auto m = rig.engine.endMeasurement();
        std::sort (m.blockUs.begin(), m.blockUs.end());
        const double budget = 1.0e6 * block / 48000.0;
        double sum = 0.0;
        for (auto v : m.blockUs) sum += v;
        std::cout << "  " << what << ": average " << String (100.0 * sum / (double) m.blockUs.size() / budget, 2) << "% of one core, 99.9% of blocks under "
                  << String (100.0 * m.blockUs[(size_t) ((double) m.blockUs.size() * 0.999)] / budget, 2) << "%" << std::endl;
    };
    std::cout << "Looper: 8 loops of 8 layers, blocks of 128" << std::endl;
    measure ("playing");
    for (auto& t : rig.loops)
        rig.edit.setLoopSpeed (*rig.edit.slotClip (*t, 0), true, true);
    rig.engine.rebuild();
    measure ("half speed, backwards");
    for (auto& t : rig.loops)
        for (auto* id : { devices::loopfx::kFilter, devices::loopfx::kEcho, devices::loopfx::kSpace })
            rig.engine.setLoopKnob (t, id, 0.7f);
    rig.engine.rebuild();
    measure ("...with Filter, Echo and Space up on all 8");
    for (auto& t : rig.loops)
        for (auto* id : { devices::loopfx::kFilter, devices::loopfx::kEcho, devices::loopfx::kSpace })
            rig.engine.setLoopKnob (t, id, String (id) == devices::loopfx::kFilter ? 0.5f : 0.0f);
    rig.keep = false;
    rig.run (rig.wall + 48000 * 25, false);
    measure ("...and off again, rung out");
    for (auto& t : rig.loops)
        rig.edit.setLoopSpeed (*rig.edit.slotClip (*t, 0), false, false);
    const auto before = Time::getMillisecondCounterHiRes();
    rig.engine.rebuild();
    std::cout << "  a new snapshot of the song: " << String (Time::getMillisecondCounterHiRes() - before, 2) << " ms (message thread)" << std::endl;

    // The tempo, while they play: how long the stretching takes, in real time.
    const auto t0 = Time::getMillisecondCounterHiRes();
    std::cout << "  playing " << (int) rig.engine.isPlaying() << " state " << loops::stateName (rig.state (3)) << " level " << *std::max_element (rig.out.begin(), rig.out.end()) << std::endl;
    const bool now = rig.engine.changeTempo (0.0, 126.0);
    std::cout << "  waiting: " << pool.getStretches().numRendering() << std::endl;
    double longest = 0.0;
    while (rig.engine.isTempoWaiting() && Time::getMillisecondCounterHiRes() - t0 < 60000.0)
    {
        const auto a = Time::getMillisecondCounterHiRes();
        rig.run (rig.wall + 480);
        longest = jmax (longest, Time::getMillisecondCounterHiRes() - a);
        Thread::sleep (1);
    }
    std::cout << "  a tempo change with 64 layers of 4 bars: " << String ((Time::getMillisecondCounterHiRes() - t0) / 1000.0, 2) << " s until it happened"
              << (now ? " (at once)" : "") << ", tempo " << rig.edit.tempo << std::endl;
    std::cout << "  memory: a ring " << String ((sizeof (float) * 2 * (262144 + 3 * 192000)) / 1048576.0, 1) << " MB when idle, a recording "
              << String (48000.0 * 8 / 1048576.0 * 60.0, 1) << " MB a minute until it's in its file" << std::endl;
}


using State = loops::State;
String looperWords (State st)   { return loops::stateName (st); }

/** The tap, hold and double-tap of every state (the plan's table). */
void looperButtonTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Looper: one button" << std::endl;
    auto make = [&] (bool free = false)
    {
        auto rig = std::make_unique<LooperRig> (host, pool, props, dir);
        rig->loops[0]->loopSetup.beatsInBar = 1;
        rig->loops[0]->loopSetup.free = free;
        rig->edit.loopsStartOn = LaunchQuantize::quarter;
        rig->engine.rebuild();
        rig->play = loopNoise;
        return rig;
    };
    auto after = [] (LooperRig& rig, int64 samples) { rig.run (rig.wall + samples); return rig.state(); };
    /** With a loop of one beat, playing and in the song. */
    auto playing = [&]
    {
        auto rig = make();
        rig->tap (10000);
        rig->tap (10240 + 200 + 24000 + 500);
        rig->run (rig->wall + 30000);
        rig->settle();
        rig->run (rig->wall + 20000);
        return rig;
    };
    auto layers = [] (LooperRig& rig, bool undone)
    {
        int n = 0;
        if (auto* c = rig.clip())
            for (auto& l : c->layers)
                n += l.undone == undone ? 1 : 0;
        return n;
    };
    {
        auto rig = make();
        check (rig->state() == State::empty && ! rig->engine.isPlaying(), "a new ring is empty");
        rig->tap (10000);
        check (rig->state() == State::recording && rig->engine.isPlaying(), "a tap records, and starts the song");
        rig->hold (rig->wall + 9600);
        check (after (*rig, 9600) == State::empty && rig->clip() == nullptr, "holding while it records cancels it (" + looperWords (rig->state()) + ")");
        rig->settle();
        check (rig->clip() == nullptr && rig->edit.getAudioDir().findChildFiles (File::findFiles, false, "*.wav").isEmpty(), "...and leaves no file");
        rig->tap (rig->wall + 9600);
        rig->run (rig->wall + 24000);
        rig->doubleTap (rig->wall + 4800);
        after (*rig, 9600);
        check (rig->state() == State::empty, "a double-tap while it records cancels it");
        rig->settle();
        check (rig->clip() == nullptr, "...with nothing in the song");
    }
    {
        auto rig = playing();
        check (rig->state() == State::playing && layers (*rig, false) == 1, "a tap closes the loop, and it plays");
        rig->tap (rig->wall);
        check (after (*rig, 4800) == State::adding, "a tap while it plays adds a layer");
        rig->run (rig->wall + 24000);
        rig->tap (rig->wall);
        check (after (*rig, 4800) == State::playing, "another stops adding");
        rig->settle();
        check (layers (*rig, false) == 2, "the layer is in the song");

        rig->hold (rig->wall + 20000);
        after (*rig, 9600);
        rig->settle();
        check (layers (*rig, false) == 1 && layers (*rig, true) == 1 && rig->state() == State::playing, "holding undoes the layer");
        rig->hold (rig->wall + 20000);
        after (*rig, 9600);
        rig->settle();
        check (layers (*rig, false) == 2 && layers (*rig, true) == 0, "holding again brings it back: the press didn't throw it away ("
                                                                          + String (layers (*rig, false)) + "/" + String (layers (*rig, true)) + ")");
        rig->hold (rig->wall + 20000);
        after (*rig, 9600);
        rig->hold (rig->wall + 20000);   // before the first is in the song, too
        after (*rig, 9600);
        rig->settle();
        check (layers (*rig, false) == 2, "undo and redo close together come out right");

        // While adding.
        rig->tap (rig->wall + 20000);
        rig->run (rig->wall + 20000);
        check (rig->state() == State::adding, "adding again");
        rig->hold (rig->wall);
        after (*rig, 9600);
        rig->settle();
        check (layers (*rig, false) == 2 && rig->state() == State::playing, "holding while adding undoes what was being added (" + String (layers (*rig, false)) + ")");
        rig->tap (rig->wall + 20000);
        rig->run (rig->wall + 20000);
        rig->doubleTap (rig->wall);
        after (*rig, 9600);
        rig->settle();
        check (rig->state() == State::stopped && layers (*rig, false) == 3, "a double-tap while adding stops, and keeps the layer ("
                                                                              + looperWords (rig->state()) + ", " + String (layers (*rig, false)) + ")");
        rig->tap (rig->wall + 20000);
        check (after (*rig, 30000) == State::playing, "a tap when it's stopped plays it");
        rig->doubleTap (rig->wall + 20000);
        after (*rig, 9600);
        rig->settle();
        check (rig->state() == State::stopped && layers (*rig, false) == 3, "a double-tap while it plays stops it, and adds nothing");

        rig->hold (rig->wall + 20000);
        after (*rig, 9600);
        rig->settle();
        check (rig->state() == State::empty && rig->clip() == nullptr && rig->engine.isPlaying(), "holding when it's stopped clears it");
        rig->edit.undo();
        rig->engine.rebuild();
        rig->run (rig->wall + 4800);
        check (rig->clip() != nullptr && layers (*rig, false) == 3, "one Undo brings it back");
    }
    {
        // A layer replaces what was undone, and only then.
        auto rig = playing();
        rig->tap (rig->wall);
        rig->tap (rig->wall + 24000);
        rig->settle();
        rig->hold (rig->wall + 20000);
        after (*rig, 9600);
        rig->settle();
        rig->tap (rig->wall + 20000);
        rig->tap (rig->wall + 24000);
        rig->settle();
        check (layers (*rig, false) == 2 && layers (*rig, true) == 0, "a new layer takes the undone one's place");
        // Undo in Lathe while a layer is being recorded.
        rig->tap (rig->wall + 20000);
        rig->run (rig->wall + 10000);
        rig->edit.undo();
        rig->engine.rebuild();
        rig->run (rig->wall + 24000);
        rig->tap (rig->wall);
        rig->settle();
        check (rig->clip() != nullptr && layers (*rig, false) >= 2 && rig->state() == State::playing, "Undo while a layer is recorded: the layer is still kept");
    }
    {
        // Free: hold to record, and a quick second tap closes it.
        auto rig = make (true);
        rig->press (10000);
        rig->release (10000 + 48000);
        rig->run (rig->wall + 9600);
        rig->settle();
        check (rig->clip() != nullptr && rig->clip()->loop.samples == 48000 && rig->state() == State::playing, "Free: hold to record, let go to close");
        auto quick = make (true);
        quick->tap (10000, 0, -1, 500);
        quick->tap (14800, 0, -1, 500);
        quick->run (quick->wall + 9600);
        quick->settle();
        check (quick->clip() != nullptr && quick->clip()->loop.samples == 4800 && quick->state() == State::playing, "Free: a quick second tap closes it, and isn't a double-tap");

        auto once = make (true);
        once->loops[0]->loopSetup.once = true;
        once->engine.rebuild();
        once->tap (10000, 0, -1, 500);
        once->tap (14800, 0, -1, 500);
        once->run (once->wall + 20000);
        once->settle();
        const auto from = once->wall;
        once->tap (from + 2400, 0, -1, 500);
        once->run (from + 30000);
        float late = 0.0f, heard = 0.0f;
        for (int64 x = from; x < (int64) once->out.size(); ++x)
            (x > from + 2400 + 4800 + 2048 ? late : heard) = jmax (x > from + 2400 + 4800 + 2048 ? late : heard, std::abs (once->out[(size_t) x]));
        check (heard > 0.3f && late == 0.0f, "Once: a tap plays it once (" + String (heard, 2) + ", then " + String (late, 4) + ")");
    }
    {
        // The song's Stop keeps the whole bars that were played.
        auto rig = make();
        rig->tap (10000);
        rig->run (10240 + 200 + 24000 * 3 + 9000);
        rig->engine.stop();
        rig->run (rig->wall + 24000);
        rig->settle();
        check (rig->clip() != nullptr && std::abs (rig->clip()->loop.length - 3.0) < 1.0e-9 && ! rig->engine.isPlaying(), "Stop in the middle of a recording keeps its whole bars");
    }
}

/** Taps, sounds and delays against the grid. */
void looperTimingTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Looper: timing" << std::endl;
    // The song plays; a 2-bar loop of 4 beats is tapped at bar 2 and again at bar 4, more or less.
    auto take = [&] (int64 in, int64 out, int latency = 0)
    {
        LooperRig rig (host, pool, props, dir, 256, latency);
        rig.play = loopNoise;
        rig.engine.play();
        const auto hear = (int64) latency + rig.outLat;
        rig.tap (96000 + hear + in);
        rig.tap (96000 * 3 + hear + out);
        rig.run (96000 * 4);
        rig.settle();
        rig.run (96000 * 6);
        auto* c = rig.clip();
        // One whole pass, from bar 6 (the loop's second bar) on.
        std::vector<float> got (rig.out.begin() + 96000 * 4 + latency, rig.out.begin() + 96000 * 6 + latency < rig.out.end() ? rig.out.begin() + 96000 * 6 + latency : rig.out.end());
        return std::make_pair (c != nullptr ? c->loop.length : 0.0, got);
    };
    const auto perfect = take (0, 0);
    check (perfect.first == 8.0, "two bars are two bars");
    {
        float worst = 0.0f;
        for (int64 i = 96000; i < 96000 + 90000; ++i)   // (bar 6 is the loop's second bar: what was played in bar 3)
            worst = jmax (worst, std::abs (perfect.second[(size_t) (i - 96000)] - loopNoise (96000 * 2 + 200 + (i - 96000))));
        float other = 0.0f;
        for (int64 i = 0; i < 90000; ++i)
            other = jmax (other, std::abs (perfect.second[(size_t) i] - loopNoise (96000 + 200 + i)));
        check (jmin (worst, other) < 1.0e-5f, "what was played on the beat comes back on the beat (" + String (jmin (worst, other), 6) + ")");
    }
    for (const auto& [in, out] : std::vector<std::pair<int64, int64>> { { 9000, 0 }, { 0, 9000 }, { -9000, 0 }, { 0, -9000 }, { 11000, 11000 }, { -20000, -20000 } })
    {
        const auto got = take (in, out);
        check (got.first == perfect.first && sameSamples (got.second, perfect.second), "tapped " + String (in) + " and " + String (out) + " samples off: the same loop ("
                                                                                            + String (got.first) + " beats)");
    }
    {
        // A click played on the beat you hear, through a plug-in's delay.
        LooperRig rig (host, pool, props, dir, 256, 1000);
        const int64 hear = 1000 + 200;
        rig.play = [hear] (int64 w) { return w == 96000 + 24000 + hear ? 0.5f : 0.0f; };
        rig.engine.play();
        rig.tap (96000 + hear);
        rig.tap (96000 * 2 + hear);
        rig.run (96000 * 5);
        rig.settle();
        std::vector<int64> at;
        for (int64 x = 96000 * 2; x < (int64) rig.out.size(); ++x)
            if (std::abs (rig.out[(size_t) x]) > 0.3f)
                at.push_back (x - 1000);
        check (at.size() == 3 && at[0] == 96000 * 2 + 24000 && at[1] == 96000 * 3 + 24000 && at[2] == 96000 * 4 + 24000,
               "a click played through a delayed input comes back on its beat (" + String ((int) at.size()) + (at.empty() ? String() : ", " + String (at[0] - 96000 * 2)) + ")");
    }

    std::cout << "Looper: starting on sound" << std::endl;
    auto burst = [] (int64 w, int64 at) { const auto i = w - at; return i < 0 || i >= 12000 ? 0.0f : 0.5f * jmin (1.0f, (float) (i + 1) / 200.0f) * std::sin ((float) i * 0.05f + 1.2f); };
    auto hum = [] (int64 w) { return 0.004f * std::sin ((float) (w % 960) * MathConstants<float>::twoPi / 960.0f); };
    {
        LooperRig rig (host, pool, props, dir);
        rig.loops[0]->loopSetup.onSound = true;
        rig.loops[0]->loopSetup.bars = 1;
        rig.engine.rebuild();
        const int64 played = 200123;
        rig.play = [&] (int64 w) { return hum (w) + burst (w, played); };
        rig.tap (10000);
        rig.run (150000);
        check (rig.state() == State::listening && ! rig.engine.isPlaying(), "it listens, and hum under the mark doesn't start it");
        rig.run (played + 96000 * 2);
        rig.settle();
        rig.run (played + 96000 * 3 + 20000);
        auto* c = rig.clip();
        check (c != nullptr && c->loop.length == 4.0, "the sound starts the song and the recording, which closes itself");
        // Every sample of the burst from its first is somewhere in the output, at a distance that's the same each pass.
        int64 first = -1;
        for (int64 x = played + 96000; x < played + 96000 * 2 && first < 0; ++x)
            if (std::abs (rig.out[(size_t) x]) > 0.03f)
                first = x;
        float worst = 1.0f;
        for (int64 shift = first - 400; shift <= first + 400 && first > 0; ++shift)
        {
            float w = 0.0f;
            for (int64 i = -100; i < 10000 && w < worst; ++i)
                w = jmax (w, std::abs (rig.out[(size_t) (shift + i)] - burst (played + i, played) - hum (played + i)));
            worst = jmin (worst, w);
        }
        check (worst < 2.0e-3f, "the whole attack is there, from before it was noticed (" + String (worst, 5) + ")");
    }
    for (bool early : { false, true })
    {
        LooperRig rig (host, pool, props, dir);
        rig.loops[0]->loopSetup.onSound = true;
        rig.loops[0]->loopSetup.bars = 1;
        rig.engine.rebuild();
        // By ear: a beat and a bit into bar 3, or a third of a beat before it.
        const int64 played = 96000 * 2 + 200 + (early ? -8000 : 30000);
        rig.play = [&] (int64 w) { return burst (w, played); };
        rig.engine.play();
        rig.tap (50000);
        rig.run (96000 * 4);
        rig.settle();
        rig.run (96000 * 6);
        float worst = 0.0f;
        for (int64 i = 0; i < 7000; ++i)   // (before the seam)
            worst = jmax (worst, std::abs (rig.out[(size_t) (96000 * 4 + (early ? 88000 : 30000) + i)] - burst (played + i, played)));
        check (rig.clip() != nullptr && rig.clip()->loop.length == 4.0 && worst < 1.0e-5f,
               early ? "a pickup before the bar leads into every repeat (" + String (worst, 6) + ")"
                     : "with the song playing, it lands where it was played in its bar (" + String (worst, 6) + ")");
    }
}

/** A steady tone 1,000 times round; then an hour of loops of 5 beats, 4 beats and no beats at all. */
void looperLongTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Looper: the long run" << std::endl;
    {
        LooperRig rig (host, pool, props, dir, 1024);
        rig.loops[0]->loopSetup.beatsInBar = 1;
        rig.loops[0]->loopSetup.bars = 1;
        rig.engine.rebuild();
        rig.play = [] (int64 w) { return 0.5f * std::sin ((float) (((w % 97) + 97) % 97) * MathConstants<float>::twoPi / 97.0f); };
        rig.tap (10000);
        rig.run (rig.wall + 100000);
        rig.settle();
        rig.out.clear();
        float last = 0.0f, worst = 0.0f;
        bool any = false;
        for (int i = 0; i < 1000; ++i)
        {
            rig.run (rig.wall + 24000);
            for (float v : rig.out)
            {
                if (any)
                    worst = jmax (worst, std::abs (v - last));
                any = true;
                last = v;
            }
            rig.out.clear();
        }
        const float own = 0.5f * MathConstants<float>::twoPi / 97.0f;
        check (worst < own * 1.15f, "a tone that doesn't fit its loop, 1,000 times round: no jump bigger than its own (" + String (worst / own, 3) + " times)");
    }
    {
        LooperRig rig (host, pool, props, dir, 2048, 0, 100, 200, 3);
        rig.edit.tempo = 133.0;
        const double perBeat = 48000.0 * 60.0 / 133.0;
        const float levels[3] = { 0.1f, 0.2f, 0.4f };
        const double lengths[3] = { 5.0 * perBeat, 4.0 * perBeat, 7.3 * 48000.0 };
        for (int i = 0; i < 3; ++i)
        {
            const auto f = rig.edit.getAudioDir().getChildFile ("click " + String (i) + ".wav");
            f.getParentDirectory().createDirectory();
            const int n = (int) lengths[i] + 480;
            writeImpulseWav (f, n, 240 + 1000);
            Clip c;
            c.kind = ClipKind::audio;
            c.name = "Loop";
            LoopLayer l;
            l.uid = i + 1;
            l.file = f;
            l.offset = 240;
            l.length = (int64) lengths[i] - 240;
            l.fade = 240;
            l.gainDb = Decibels::gainToDecibels (levels[i] * 2.0f);
            l.bpm = i < 2 ? 133.0 : 0.0;
            if (i < 2) c.loop.length = i == 0 ? 5.0 : 4.0;
            else       c.loop.samples = 350400;
            c.layers.push_back (l);
            rig.edit.updateLoopClip (c);
            rig.edit.setSlotClip (*rig.loops[(size_t) i], 0, c);
        }
        rig.engine.rebuild();
        for (auto& t : rig.loops)
            rig.engine.launchSlot (t->id, 0);
        const auto start = rig.wall;
        const int64 hour = 48000ll * 3600;
        int64 wrong = 0, clicks = 0, next[3] = { 0, 0, 0 };
        while (rig.wall < start + hour)
        {
            const auto from = rig.wall;
            rig.out.clear();
            rig.run (from + 480000);
            std::vector<float> want (rig.out.size(), 0.0f);
            for (int i = 0; i < 3; ++i)
                for (;; ++next[i])
                {
                    const auto at = start + (int64) std::llround ((double) next[i] * (i == 2 ? 350400.0 : lengths[i])) + 1000 - from;
                    if (at >= (int64) want.size())
                        break;
                    want[(size_t) at] += levels[i];
                    ++clicks;
                }
            for (size_t k = 0; k < want.size(); ++k)
                wrong += std::abs (want[k] - rig.out[k]) > 0.01f ? 1 : 0;
        }
        check (wrong == 0 && clicks > 4000, "an hour of 5 beats against 4 at 133 BPM, and 7.3 seconds of no beats: " + String (clicks) + " loops began on their exact sample, "
                                                + String (wrong) + " didn't");
    }
}

/** The song: saving, undo, tempo, speed, the disk, crashes and the assistant. */
void looperSongTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Looper: in the song" << std::endl;
    auto record = [] (LooperRig& rig)   // a loop of one 4-beat bar and a layer half a bar long
    {
        rig.play = loopNoise;
        rig.tap (10000);
        rig.tap (10240 + 200 + 96000);
        rig.run (10240 + 96000 * 2);
        rig.tap (10240 + 200 + 96000 * 2 + 20000);
        rig.tap (10240 + 200 + 96000 * 2 + 68000);
        rig.run (rig.wall + 9600);
        rig.settle();
    };
    {
        LooperRig rig (host, pool, props, dir);
        record (rig);
        auto* c = rig.clip();
        check (c != nullptr && c->layers.size() == 2 && c->layers[1].length > 40000 && c->layers[1].length < 56000 && c->layers[0].bpm == 120.0, "a loop and a layer are in the song");
        const auto saved = rig.edit.toVar (false);
        check (cloud::requiredAppVersion (saved) == Edit::kLooperAppVersion, "pushing it requires the version that has the looper");
        Edit other;
        other.workDir = rig.edit.workDir;
        const auto r = other.loadFrom (JSON::parse (JSON::toString (saved)), rig.edit.workDir, {});
        std::shared_ptr<Track> t;
        for (auto& x : other.tracks)
            if (x->looper)
                t = x;
        auto* back = t != nullptr ? other.slotClip (*t, 0) : nullptr;
        check (r.wasOk() && back != nullptr && back->layers == c->layers && back->loop == c->loop && t->loopSetup == rig.loops[0]->loopSetup, "saving and opening keeps the layers, the loop and its settings");
        Edit plain;
        plain.addTrack (TrackKind::audio, "A");
        check (cloud::requiredAppVersion (plain.toVar (false)).isEmpty() && ! JSON::toString (plain.toVar (false)).contains ("\"loops\"") && ! JSON::toString (plain.toVar (false)).contains ("\"looper")
                   && ! JSON::toString (plain.toVar (false)).contains ("\"layers"), "a song without loops is saved as it was");

        rig.engine.stop();
        rig.run (rig.wall + 9600);
        rig.edit.undo();
        check (rig.clip() != nullptr && rig.clip()->layers.size() == 1, "Undo takes the layer off");
        rig.edit.undo();
        check (rig.clip() == nullptr, "...and then the loop");
        rig.edit.redo();
        rig.edit.redo();
        check (rig.clip() != nullptr && rig.clip()->layers.size() == 2, "Redo brings both back");

        // Exactly a file short: the looper's are found missing as any other.
        const auto f = rig.clip()->layers[1].file;
        const auto aside = f.getSiblingFile ("elsewhere.bin");
        f.moveFileTo (aside);
        const auto gone = missing::find (rig.edit);
        check (! gone.empty(), "a layer's missing file is noticed");
        aside.moveFileTo (f);
    }
    {
        // Played by itself in the arrangement, and exported.
        LooperRig rig (host, pool, props, dir);
        record (rig);
        rig.engine.stop();
        rig.run (rig.wall + 9600);
        rig.edit.copySlotToArrangement (*rig.loops[0], 0, 4.0);
        const auto mix = renderMix (host, pool, props, rig.edit, 512, 4.0, 4.0);
        float peak = 0.0f, worst = 0.0f;
        int64 where = -1;
        for (int64 i = 64; i < 15000; ++i)   // (every clip fades in over its first 64)
        {
            if (where < 0 && std::abs (mix.l[(size_t) i] - loopNoise (10000 + i)) > 1.0e-4f) where = i;
            peak = jmax (peak, std::abs (mix.l[(size_t) i]));
            worst = jmax (worst, std::abs (mix.l[(size_t) i] - loopNoise (10000 + i)));
        }
        check (peak > 0.3f && worst < 1.0e-4f, "on the arrangement, an export plays the loop (" + String (worst, 6) + " at " + String (where) + ", " + String (mix.l[5000], 4) + " " + String (loopNoise (15000), 4) + ")");
        float both = 0.0f;
        for (int64 i = 30000; i < 60000; ++i)
            both = jmax (both, std::abs (mix.l[(size_t) i]));
        check (both > 0.6f, "...with its layer (" + String (both, 2) + ")");
    }
    {
        // Half speed, backwards, and the tempo, while it plays.
        LooperRig rig (host, pool, props, dir);
        record (rig);
        rig.edit.setLoopSpeed (*rig.clip(), true, true);
        rig.engine.rebuild();
        rig.out.clear();
        rig.run (rig.wall + 96000 * 3);
        float peak = 0.0f;
        for (auto v : rig.out) peak = jmax (peak, std::abs (v));
        check (peak > 0.3f && rig.state() == State::playing && std::abs (rig.clip()->length - 8.0) < 1.0e-9, "half speed and backwards, it plays on, twice as long");
        rig.edit.setLoopSpeed (*rig.clip(), false, false);
        rig.engine.rebuild();
        rig.run (rig.wall + 4800);
        check (! rig.engine.changeTempo (0.0, 140.0) && rig.edit.tempo == 120.0 && rig.engine.isTempoWaiting(), "a new tempo waits while loops play");
        for (int i = 0; i < 20000 && rig.engine.isTempoWaiting(); ++i)
        {
            rig.run (rig.wall + 2048);
            rig.engine.serviceLoops();
            Thread::sleep (1);
        }
        rig.out.clear();
        rig.run (rig.wall + 96000);
        peak = 0.0f;
        for (auto v : rig.out) peak = jmax (peak, std::abs (v));
        check (std::abs (rig.edit.tempo - 140.0) < 1.0e-9 && rig.state() == State::playing && peak > 0.1f, "...and comes once they fit it, with the loop playing on");
        check (std::abs (rig.clip()->loop.length - 4.0) < 1.0e-9 && std::abs (rig.clip()->length - 4.0) < 1.0e-6, "the loop is still a bar");
    }
    {
        // A tempo lane: Free only (Joel, 2027-01-01).
        LooperRig rig (host, pool, props, dir);
        rig.edit.tempoLane.points.push_back ({ 0.0, 120.0f });
        rig.edit.tempoLane.points.push_back ({ 8.0, 150.0f });
        rig.edit.changed();
        rig.engine.rebuild();
        rig.play = loopNoise;
        rig.tap (10000);
        rig.run (rig.wall + 9600);
        check (rig.edit.hasTempoLane() && rig.state() == State::empty, "in a song with tempo changes, a loop by the bars isn't recorded");
        rig.loops[0]->loopSetup.free = true;
        rig.engine.rebuild();
        rig.tap (rig.wall + 20000, 0, -1, 500);
        const auto down = rig.wall;
        rig.tap (down + 20000, 0, -1, 500);
        rig.run (rig.wall + 20000);
        rig.settle();
        check (rig.clip() != nullptr && rig.clip()->loop.isFree() && rig.state() == State::playing, "...and a Free one is");
    }

    std::cout << "Looper: trouble" << std::endl;
    {
        LooperRig rig (host, pool, props, dir);
        rig.engine.diskRoomForTests = 30000;
        rig.engine.rebuild();
        // (the spares were made with room: use them up)
        for (int i = 0; i < 3; ++i)
        {
            rig.play = loopNoise;
            rig.tap (rig.wall + 20000);
            rig.run (rig.wall + 4800);
            rig.hold (rig.wall + 9600);
            rig.run (rig.wall + 20000);
            rig.settle();
        }
        String told;
        rig.engine.onRecordingProblem = [&] (const String& why, bool) { told = why; };
        rig.tap (rig.wall + 20000);
        rig.run (rig.wall + 96000 + 30000);
        rig.tap (rig.wall);
        rig.run (rig.wall + 96000 * 2);
        rig.settle();
        check (told.isNotEmpty() && rig.clip() != nullptr && rig.clip()->layers[0].length <= 30000, "a full disk: what was written is kept, and it says so");
        rig.engine.onRecordingProblem = nullptr;
    }
    {
        // Lathe stops dead in the middle of a loop, and then of a layer.
        for (bool layer : { false, true })
        {
            LooperRig rig (host, pool, props, dir);
            rig.edit.projectFile = rig.edit.workDir.getChildFile ("Crash.lathe");
            rig.play = loopNoise;
            rig.tap (10000);
            if (layer)
            {
                rig.tap (10240 + 200 + 96000);
                rig.run (10240 + 96000 * 2);
                rig.settle();
                rig.engine.watchTakesForTests();
                check (! rig.edit.takesFile().existsAsFile(), "no note once the loop is in the song");
                rig.tap (rig.wall + 20000);
            }
            const auto before = JSON::toString (rig.edit.toVar (false));
            rig.run (rig.wall + 96000 * 2 + 48000);
            for (int i = 0; i < 4000 && ! rig.edit.takesFile().existsAsFile(); ++i)
            {
                rig.engine.watchTakesForTests();
                Thread::sleep (1);
            }
            check (rig.edit.takesFile().existsAsFile(), layer ? "a layer being added is noted beside the song" : "a loop being recorded is noted beside the song");
            Edit e;
            e.workDir = rig.edit.workDir;
            e.sampleRate = 48000.0;
            e.loadFrom (JSON::parse (before), rig.edit.workDir, {});
            e.projectFile = rig.edit.projectFile;
            const auto names = takes::recover (e, takes::Note::fromVar (JSON::parse (e.takesFile())));
            std::shared_ptr<Track> t;
            for (auto& x : e.tracks)
                if (x->looper)
                    t = x;
            auto* c = t != nullptr ? e.slotClip (*t, 0) : nullptr;
            check (names.size() == 1 && c != nullptr && c->layers.size() == (layer ? 2u : 1u) && c->layers.back().length > 48000
                       && std::fmod (c->loop.length, 4.0) < 1.0e-9 && c->loop.length >= 4.0,
                   layer ? "after a crash, the layer comes back onto its loop" : "after a crash, the loop comes back, in whole bars");
        }
    }
    {
        // The interface changes, and another song opens.
        LooperRig rig (host, pool, props, dir);
        record (rig);
        rig.tap (rig.wall + 20000);
        rig.run (rig.wall + 30000);
        rig.engine.audioDeviceStopped();
        rig.engine.audioDeviceAboutToStart (&rig.device);
        rig.engine.rebuild();
        rig.run (rig.wall + 48000);
        rig.engine.serviceLoops();
        check (rig.clip() != nullptr && rig.clip()->layers.size() >= 2, "an interface restarting in the middle of a layer loses nothing that was in the song");
        rig.engine.play();
        rig.run (rig.wall + 48000);
        rig.tap (rig.wall + 20000);
        rig.run (rig.wall + 20000);
        rig.engine.setEdit (nullptr);
        rig.run (rig.wall + 9600, false);
        rig.engine.setEdit (&rig.edit);
        rig.run (rig.wall + 9600);
        check (rig.clip() != nullptr, "closing the song in the middle of a recording is safe");
    }

    std::cout << "Looper: the assistant" << std::endl;
    {
        LooperRig rig (host, pool, props, dir);
        record (rig);
        assistant::Tools tools (rig.edit, rig.engine);
        String said;
        auto call = [&] (const String& json) { return tools.call ("looper", JSON::parse (json), said); };
        auto text = [] (const var& v) { return v["content"][0]["text"].toString(); };
        auto failed = [] (const var& v) { return (bool) v.getProperty ("isError", false); };
        const auto got = JSON::parse (text (call ("{}")));
        check (got["rings"].size() == 1 && got["rings"][0]["loops"][0]["layers"].size() == 2 && (double) got["rings"][0]["loops"][0]["beats"] == 4.0, "looper get shows the ring, its loop and layers");
        check (failed (call ("{\"action\":\"record\",\"track\":\"Ring 1\"}")), "only the person records");
        check (! failed (call ("{\"action\":\"undo\",\"track\":\"Ring 1\"}")) && rig.clip()->layers[1].undone, "undo takes the newest layer off");
        check (! failed (call ("{\"action\":\"redo\",\"track\":\"Ring 1\"}")) && ! rig.clip()->layers[1].undone, "redo brings it back");
        check (! failed (call ("{\"action\":\"set_layer\",\"track\":\"Ring 1\",\"layer\":2,\"gain_db\":-6,\"muted\":true}")) && rig.clip()->layers[1].gainDb == -6.0f
                   && rig.clip()->layers[1].muted, "set_layer");
        check (! failed (call ("{\"action\":\"set_loop\",\"track\":\"Ring 1\",\"half_speed\":true}")) && rig.clip()->loop.half, "set_loop");
        rig.edit.undo();
        check (! rig.clip()->loop.half && rig.clip()->layers[1].muted, "each is one undo step");
        check (! failed (call ("{\"action\":\"set\",\"track\":\"Ring 1\",\"bars\":2,\"beats_in_bar\":5,\"start_on_sound\":true}"))
                   && rig.loops[0]->loopSetup.bars == 2 && rig.loops[0]->loopSetup.beatsInBar == 5 && rig.loops[0]->loopSetup.onSound, "set");
        check (failed (call ("{\"action\":\"set\",\"track\":\"Ring 1\",\"bars\":5}")) && rig.loops[0]->loopSetup.bars == 2, "...refuses a number of bars there isn't");
        check (! failed (call ("{\"action\":\"set\",\"loops_start_on\":\"2 bars\"}")) && rig.edit.loopsStartOn == LaunchQuantize::bars2, "the song's settings");
        call ("{\"action\":\"stop\",\"track\":\"Ring 1\"}");
        rig.run (rig.wall + 9600);
        check (rig.state() == State::stopped, "stop");
        check (! failed (call ("{\"action\":\"clear\",\"track\":\"Ring 1\"}")) && rig.clip() == nullptr, "clear");
    }
}

/** What the Loop view stands on: setting up, when loops meet, waveforms, sizes, and pedals and pads. */
void looperViewTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Looper: the view" << std::endl;
    {
        Edit e;
        auto drums = e.addTrack (TrackKind::audio, "Drums");
        e.commitUndoStep();
        auto in = e.setUpLooper (5, -1, 2, true);
        e.changed();
        e.commitUndoStep();
        const auto rings = e.rings();
        check (rings.size() == 5 && in != nullptr && in->name == "Input" && in->input.channel == 2 && in->input.stereo && e.loopSource() == in
                   && rings[0]->name == "Loop 1" && rings[4]->name == "Loop 5", "setting up makes an Input and five rings");
        bool listen = true;
        for (auto& r : rings)
            listen = listen && r->input.track == in->id && r->looper && ! r->arm.load() && r->monitor.load() == (int) Monitor::off;
        std::set<uint32> colours { in->colour.getARGB() };
        for (auto& r : rings)
            colours.insert (r->colour.getARGB());
        check (colours.size() == 6, "...each with a colour of its own");
        check (listen && ! drums->looper, "every ring records the Input, and isn't armed or monitored");
        e.undo();
        check (e.rings().empty() && e.tracks.size() == 1, "setting up is one undo step");
        e.redo();

        auto synth = e.addTrack (TrackKind::midi, "Synth");
        check (e.setUpLooper (5, synth->id, 0, false) == synth && e.rings().size() == 5 && e.loopSource() == synth, "an existing track can be the Input, and rings there are kept");
        e.rings()[4]->loopSetup.onSound = true;
        e.rings()[4]->loopSetup.sensitivityDb = -20.0f;
        auto six = e.addRing();
        check (six != nullptr && six->name == "Loop 6" && six->input.track == synth->id && six->loopSetup.onSound && six->loopSetup.sensitivityDb == -20.0f && e.rings().back() == six,
               "a ring added goes last and listens as the others do");
        e.addRing();
        e.addRing();
        check (e.rings().size() == 8 && e.addRing() == nullptr, "eight rings at most");
    }
    {
        using loopview::togetherIn;
        auto is = [] (std::optional<double> v, double want) { return v.has_value() && std::abs (*v - want) < 0.05; };
        check (is (togetherIn ({ { 16, 0 }, { 8, 0 }, { 12, 0 }, { 5, 0 }, { 4, 0 } }), 240.0), "16, 8, 12, 5 and 4 beats meet every 240");
        check (is (togetherIn ({ { 4, 3 }, { 5, 3 } }), 17.0), "...counted from now");
        check (is (togetherIn ({ { 4, 1 }, { 8, 5 } }), 3.0), "a loop that came in later");
        check (is (togetherIn ({ { 6, 0 }, { 4, 2 } }), 6.0) && ! togetherIn ({ { 4, 0 }, { 4, 2 } }).has_value() && ! togetherIn ({ { 6, 1 }, { 4, 2 } }).has_value(),
               "some meet though they started apart, and some never do");
        check (! togetherIn ({ { 4, 0 } }).has_value() && ! togetherIn ({}).has_value(), "one loop has nothing to meet");
        check (! togetherIn ({ { 4, 0 }, { 4, 0.5 + 1.0 / 32.0 } }).has_value(), "one started off the beat never does");
        // By trying every beat: the same answer.
        Random r (5);
        bool same = true;
        for (int n = 0; n < 300; ++n)
        {
            std::vector<loopview::Going> g;
            const int count = 2 + r.nextInt (3);
            for (int i = 0; i < count; ++i)
            {
                const int period = 1 + r.nextInt (12);
                g.push_back ({ (double) period, (double) r.nextInt (period) });
            }
            std::optional<double> slow;
            for (int b = 1; b <= 30000 && ! slow; ++b)
                if (std::all_of (g.begin(), g.end(), [b] (auto& l) { return ((int) l.beats + b) % (int) l.period == 0; }))
                    slow = b;
            const auto fast = togetherIn (g);
            same = same && slow.has_value() == fast.has_value() && (! slow || std::abs (*slow - *fast) < 0.01);
        }
        check (same, "the same as trying every beat, for 300 sets of loops");
    }
    {
        // A loop of 4 beats at 120: 96000 samples, in 8 parts.
        Clip c;
        c.loop.length = 4.0;
        LoopLayer l;
        l.bpm = 120.0;
        l.length = 96000;
        auto ramp = [] (int64, int64 to) { return (float) to / 96000.0f; };
        auto bins = [&] (const LoopLayer& x, const std::function<float (int64, int64)>& peak)
        {
            std::vector<float> b (8, 0.0f);
            loopview::addLayer (b, c, x, 48000.0, peak);
            return b;
        };
        auto b = bins (l, ramp);
        check (std::abs (b[0] - 0.125f) < 0.01f && std::abs (b[7] - 1.0f) < 0.01f, "a layer's waveform goes round its loop");
        auto back = l;
        back.reverse = true;
        b = bins (back, ramp);
        check (std::abs (b[7] - 0.125f) < 0.01f && std::abs (b[0] - 1.0f) < 0.01f, "one recorded backwards is the other way round");
        auto late = l;
        late.start = 48000;
        late.length = 24000;
        b = bins (late, [] (int64, int64) { return 1.0f; });
        check (b[3] == 0.0f && b[4] == 1.0f && b[5] == 1.0f && b[6] == 0.0f, "a short layer is where it was played");
        late.start = -12000;
        b = bins (late, [] (int64, int64) { return 1.0f; });
        check (b[7] == 1.0f && b[0] == 1.0f && b[1] == 0.0f, "a pickup is at the loop's end");
        auto slow = l;
        slow.half = true;
        slow.length = 192000;
        b = bins (slow, [] (int64 from, int64) { return from < 96000 ? 1.0f : 0.5f; });
        check (b[3] == 1.0f && b[4] == 0.5f, "one recorded at half speed takes the whole of it");
    }
    {
        bool fits = true, sensible = true;
        for (int w = 660; w <= 2600; w += 20)
            for (int h = 200; h <= 1300; h += 20)
                for (int n = 1; n <= 8; ++n)
                {
                    const auto p = looplayout::plan (w, h, n);
                    const int space = w - 2 * looplayout::margin - looplayout::inputWidth - looplayout::gap;
                    const int below = h - looplayout::toolbar - 2 * looplayout::margin - (p.scrollsSideways ? looplayout::scrollBar : 0)
                                    - (p.strip ? looplayout::stripHeight (n) + looplayout::gap : 0);
                    fits = fits && (p.scrollsSideways || p.contentWidth <= space) && (p.scrollsDown || p.cardHeight <= below);
                    sensible = sensible && p.ring >= looplayout::ringMinimum && p.ring <= p.cardWidth && p.cardHeight == p.rows() + p.ring;
                }
        check (fits && sensible, "the Loop view fits every window size, or scrolls");
        const auto usual = looplayout::plan (1280, 620, 5);
        check (usual.strip && usual.layers && usual.volume && ! usual.scrollsSideways && ! usual.scrollsDown, "five rings fit an ordinary window with everything showing");
    }
    std::cout << "Looper: pedals and pads" << std::endl;
    {
        using namespace control;
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 2);
        rig.play = loopNoise;
        const auto maps = dir.getChildFile ("ring maps");
        maps.createDirectory();
        UserMaps mine (maps);
        ControlSurfaces s (rig.edit, rig.engine, nullptr);
        s.openOutput = [] (const String&) { return std::unique_ptr<SurfaceOutput>(); };
        s.setUserMaps (&mine);
        s.refresh ({ "Pedals" }, {});
        String id;
        check (s.newUserMap ("Pedals", {}, "Pedals", id).wasOk(), "a map for the pedals");
        Map m;
        check (parseMap (JSON::toString (JSON::parse (R"({"format":1,"id":")" + id + R"(","name":"Pedals","ports":{"in":["Pedals"]},"controls":[
            {"label":"Ring 1","midi":"cc","channel":1,"number":64,"kind":"button","action":{"do":"loop_ring","ring":1}},
            {"label":"Pads","midi":"note","channel":1,"number":36,"kind":"button","columns":2,"rows":1,"column_step":1,"action":"loop_ring"},
            {"label":"Undo","midi":"note","channel":1,"number":40,"kind":"button","action":{"do":"loop_undo","ring":1}},
            {"label":"Half","midi":"note","channel":1,"number":41,"kind":"button","action":{"do":"loop_half_speed","ring":1}},
            {"label":"Stop","midi":"note","channel":1,"number":42,"kind":"button","action":{"do":"loop_stop","ring":1}}]})")), m).wasOk(), "a map with the looper's actions reads");
        Map again;
        check (parseMap (JSON::toString (toVar (m)), again).wasOk() && again.controls.size() == m.controls.size() && again.controls[0].action == m.controls[0].action
                   && JSON::toString (toVar (again)) == JSON::toString (toVar (m)), "...and writes back the same");
        check (s.updateUserMap (m).wasOk() && s.numDevices() == 1, "the pedals use it");
        auto cc = [&] (int v) { s.handleMidi (0, MidiMessage::controllerEvent (1, 64, v)); };
        auto pad = [&] (int n, int v) { s.handleMidi (0, v > 0 ? MidiMessage::noteOn (1, n, (uint8) v) : MidiMessage::noteOff (1, n)); };
        // By the clock: the engine times these from when they came, so they're given real time apart.
        auto wait = [&] (int ms)
        {
            const auto until = Time::getMillisecondCounterHiRes() + ms;
            while (Time::getMillisecondCounterHiRes() < until)
            {
                rig.run (rig.wall + 256);
                Thread::sleep (4);
            }
        };
        rig.run (rig.wall + 256);
        cc (127);
        rig.run (rig.wall + 512);
        check (rig.state (0) == State::recording || rig.state (0) == State::armed, "pressing a pedal records");
        cc (0);
        rig.run (rig.wall + 96000 - 2048);
        wait (400);   // not a double-tap
        cc (127);
        cc (0);
        rig.run (rig.wall + 192000);
        rig.settle();
        check (rig.clip (0) != nullptr && rig.state (0) == State::playing, "a tap closes the loop");
        if (rig.clip (0) == nullptr)
            return;
        check (rig.state (1) == State::empty, "the other ring isn't touched");

        // Hold: the let-go reaches the engine, or this tap would count as a hold.
        wait (400);
        pad (36, 100);
        rig.run (rig.wall + 512);
        check (rig.state (0) == State::adding, "a pad on the same ring adds a layer");
        pad (36, 0);
        rig.run (rig.wall + 30000);
        check (rig.state (0) == State::adding, "...and keeps adding once it's let go");
        wait (400);
        pad (36, 90);
        pad (36, 0);
        rig.run (rig.wall + 9600);
        rig.settle();
        check (rig.clip (0)->layers.size() == 2, "tapped again, the layer is kept");
        pad (40, 100);
        pad (40, 0);
        rig.run (rig.wall + 9600);
        rig.settle();
        check (rig.clip (0)->layers.size() == 2 && rig.clip (0)->layers[1].undone, "the undo pad takes it off, once");
        pad (41, 100);
        pad (41, 0);
        check (rig.clip (0)->loop.half, "half speed");
        rig.edit.undo();
        check (! rig.clip (0)->loop.half, "...is an undo step");
        rig.engine.rebuild();

        wait (400);
        pad (36, 100);
        rig.run (rig.wall + 40000);   // held
        pad (36, 0);
        rig.run (rig.wall + 9600);
        rig.settle();
        check (! rig.clip (0)->layers[1].undone, "holding a pad undoes, and holding it again brings the layer back");

        pad (42, 100);
        pad (42, 0);
        rig.run (rig.wall + 9600);
        check (rig.state (0) == State::stopped, "the stop pad");

        // A pedal that sends its whole travel is one press.
        wait (400);
        for (int v : { 20, 50, 70, 90, 127, 100, 70, 30, 0 })
            cc (v);
        rig.run (rig.wall + 96000);
        check (rig.state (0) == State::playing, "a pedal that sends its travel is one tap");

        // This song only, and a ring that's gone.
        SongMapping song;
        song.controller = id;
        song.port = "Pedals";
        song.cc = false;
        song.channel = 1;
        song.number = 50;
        song.kind = "button";
        song.track = rig.loops[1]->uid;
        song.target = "loop_ring";
        String why;
        SongMapping read;
        check (SongMapping::fromVar (song.toVar(), read, why) && read.target == "loop_ring" && rig.edit.describeTarget (read).contains ("Ring 2"), "a song mapping to a ring saves");
        auto knob = song;
        knob.kind = "knob";
        knob.cc = true;
        check (! SongMapping::fromVar (knob.toVar(), read, why), "...and needs a button");
        rig.edit.setSongMapping (song);
        s.songMappingsChanged();
        wait (400);
        pad (50, 100);
        rig.run (rig.wall + 512);
        const auto second = rig.state (1);
        check (second == State::recording || second == State::armed, "a pad mapped in this song records on its ring");
        rig.edit.setLooper (*rig.loops[1], false);
        rig.edit.changed();
        rig.engine.rebuild();
        pad (50, 0);
        pad (50, 100);
        pad (50, 0);
        pad (37, 100);
        pad (37, 0);
        rig.run (rig.wall + 512);
        check (rig.edit.rings().size() == 1, "a pad for a ring that's gone does nothing");
        s.setUserMaps (nullptr);
    }
    {
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 1);
        assistant::Tools tools (rig.edit, rig.engine);
        String said;
        auto call = [&] (const String& json) { return tools.call ("looper", JSON::parse (json), said); };
        auto failed = [] (const var& v) { return (bool) v.getProperty ("isError", false); };
        check (! failed (call ("{\"action\":\"setup\",\"rings\":4}")) && rig.edit.rings().size() == 4 && rig.edit.loopSource() == rig.source, "the assistant sets up rings beside those there");
        check (failed (call ("{\"action\":\"setup\",\"rings\":9}")) && failed (call ("{\"action\":\"setup\",\"track\":\"Ring 1\"}")), "...but not nine, or a ring listening to a ring");
        rig.edit.undo();
        check (rig.edit.rings().size() == 1, "...in one undo step");
    }
}

/** The knobs under a ring: Loop Effects' sound, Fade, MIDI and the controllers' Looper layout. */
void looperEffectsTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Looper: Loop Effects" << std::endl;
    namespace fx = devices::loopfx;
    /** How loud a tone with this many samples a cycle is in `n` samples. */
    auto level = [] (const float* x, int n, int period)
    {
        double re = 0.0, im = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double a = MathConstants<double>::twoPi * (i % period) / period;
            re += x[i] * std::cos (a);
            im += x[i] * std::sin (a);
        }
        return 2.0 * std::sqrt (re * re + im * im) / n;
    };
    {
        auto device = devices::makeLoopEffects();
        device->prepareToPlay (48000.0, 256);
        MidiBuffer midi;
        /** Plays `in` for `on` samples and then silence, `total` in all. */
        auto run = [&] (int on, int total, const std::function<float (int)>& in)
        {
            std::vector<float> out;
            AudioBuffer<float> b (2, 256);
            for (int at = 0; at < total; at += 256)
            {
                for (int i = 0; i < 256; ++i)
                {
                    const float v = at + i < on ? in (at + i) : 0.0f;
                    b.setSample (0, i, v);
                    b.setSample (1, i, v);
                }
                device->processBlock (b, midi);
                for (int i = 0; i < 256; ++i)   // (echoes go from side to side: whichever is louder)
                    out.push_back (std::abs (b.getSample (1, i)) > std::abs (b.getSample (0, i)) ? b.getSample (1, i) : b.getSample (0, i));
            }
            return out;
        };
        auto reset = [&] (float filter, float echo, float space)
        {
            device->set (fx::kFilter, filter);
            device->set (fx::kEcho, echo);
            device->set (fx::kSpace, space);
            device->reset();
        };
        reset (0.0f, 0.0f, 0.0f);
        auto same = run (48000, 48128, [] (int i) { return loopNoise (i); });
        bool exact = true;
        for (int i = 0; i < 48000; ++i)
            exact = exact && same[(size_t) i] == loopNoise (i);
        check (exact, "with its knobs off it's exactly the sound that went in");

        auto tone = [] (int period) { return [period] (int i) { return 0.5f * std::sin (MathConstants<float>::twoPi * (float) (i % period) / (float) period); }; };
        reset (-0.6f, 0.0f, 0.0f);
        const auto darkLow = level (run (48128, 48128, tone (600)).data() + 24000, 24000, 600);
        device->reset();
        const auto darkHigh = level (run (48128, 48128, tone (10)).data() + 24000, 24000, 10);
        reset (0.6f, 0.0f, 0.0f);
        const auto thinLow = level (run (48128, 48128, tone (600)).data() + 24000, 24000, 600);
        device->reset();
        const auto thinHigh = level (run (48128, 48128, tone (10)).data() + 24000, 24000, 10);
        check (darkLow > 0.45 && darkHigh < 0.02 && thinLow < 0.02 && thinHigh > 0.45, "Filter: left takes the top off, right takes the bottom off ("
                   + String (darkLow, 3) + " " + String (darkHigh, 4) + " " + String (thinLow, 4) + " " + String (thinHigh, 3) + ")");

        // No clicks or runaway as it's swept from end to end.
        reset (-1.0f, 0.0f, 0.0f);
        float most = 0.0f;
        {
            AudioBuffer<float> b (2, 256);
            for (int k = 0; k < 400; ++k)
            {
                device->set (fx::kFilter, k % 40 < 20 ? 1.0f : -1.0f);
                for (int i = 0; i < 256; ++i)
                    for (int ch = 0; ch < 2; ++ch)
                        b.setSample (ch, i, 0.5f * std::sin (MathConstants<float>::twoPi * (float) ((k * 256 + i) % 200) / 200.0f));
                device->processBlock (b, midi);
                most = jmax (most, b.getMagnitude (0, 256));
            }
        }
        check (std::isfinite (most) && most < 1.2f, "...and can be thrown from end to end (" + String (most, 2) + ")");

        // Echo: a click comes back 3/4 of a beat later (18000 samples at 120), and dies away.
        reset (0.0f, 0.6f, 0.0f);
        auto echoes = run (48, 48000 * 12, [] (int) { return 0.8f; });
        auto peakIn = [&] (const std::vector<float>& x, int from, int to) { float p = 0.0f; for (int i = from; i < to; ++i) p = jmax (p, std::abs (x[(size_t) i])); return p; };
        check (peakIn (echoes, 17400, 18700) > 0.1f && peakIn (echoes, 4000, 17000) < 0.01f && peakIn (echoes, 35000, 37400) > 0.03f, "Echo comes back in time with the song ("
                   + String (peakIn (echoes, 17400, 18700), 3) + ", before it " + String (peakIn (echoes, 4000, 17000), 4) + ", after it " + String (peakIn (echoes, 35000, 37400), 4) + " " + String (peakIn (echoes, 30000, 42000), 4) + ")");
        check (peakIn (echoes, 48000 * 11, 48000 * 12 - 300) < 0.001f, "...and dies away");
        reset (0.0f, 0.0f, 0.7f);
        auto room = run (4800, 48000 * 14, [] (int i) { return loopNoise (i); });
        check (peakIn (room, 24000, 48000) > 0.01f && peakIn (room, 48000 * 13, 48000 * 14 - 300) < 0.0005f, "Space rings on, and dies away");
        // Turned off and rung out, it's the exact sound again: nothing is left running.
        for (const bool echo : { true, false })
        {
            reset (0.0f, echo ? 0.7f : 0.0f, echo ? 0.0f : 0.7f);
            run (48000, 48000, [] (int i) { return 0.5f * loopNoise (i); });
            device->set (echo ? fx::kEcho : fx::kSpace, 0.0f);
            run (48000 * 20, 48000 * 20, [] (int i) { return 0.5f * loopNoise (i); });
            auto after = run (48128, 48128, [] (int i) { return 0.5f * loopNoise (i); });
            int differs = 0;
            for (int i = 0; i < 48128; ++i)
                differs += after[(size_t) i] != 0.5f * loopNoise (i) ? 1 : 0;
            check (differs == 0, String (echo ? "Echo" : "Space") + " turned off stops completely once it's rung out (" + String (differs) + " samples differ)");
        }

        reset (0.0f, 1.0f, 1.0f);
        device->set ("repeats", 1.0f);
        auto loud = run (48000 * 20, 48000 * 20, [] (int i) { return 0.8f * loopNoise (i); });
        check (peakIn (loud, 0, (int) loud.size()) < 8.0f, "everything up doesn't run away (" + String (peakIn (loud, 0, (int) loud.size()), 2) + ")");
    }

    std::cout << "Looper: Fade" << std::endl;
    auto toneA = [] (int64 w) { return 0.25f * std::sin ((float) (((w % 100) + 100) % 100) * MathConstants<float>::twoPi / 100.0f); };
    auto toneB = [] (int64 w) { return 0.25f * std::sin ((float) (((w % 80) + 80) % 80) * MathConstants<float>::twoPi / 80.0f); };
    /** A loop of one beat with tone A, playing and in the song. */
    auto playing = [&]
    {
        auto rig = std::make_unique<LooperRig> (host, pool, props, dir);
        rig->loops[0]->loopSetup.beatsInBar = 1;
        rig->edit.loopsStartOn = LaunchQuantize::quarter;
        rig->engine.rebuild();
        rig->play = toneA;
        rig->tap (10000);
        rig->tap (10240 + 200 + 24000 + 500);
        rig->run (rig->wall + 30000);
        rig->settle();
        rig->run (rig->wall + 24000);
        return rig;
    };
    /** How loud a tone is over the last beat heard. */
    auto now = [&] (LooperRig& rig, int period) { return level (rig.out.data() + rig.out.size() - 24000, 24000, period); };
    auto fade = [] (LooperRig& rig, float amount) { rig.engine.setLoopKnob (rig.loops[0], fx::kFade, amount / fx::kMostFade); if (rig.edit.needsRebuild) { rig.edit.needsRebuild = false; rig.engine.rebuild(); } };
    auto near = [] (double a, double b, double by) { return std::abs (a - b) <= by; };
    {
        auto rig = playing();
        const auto full = now (*rig, 100);
        check (full > 0.2, "the loop plays (" + String (full, 3) + ")");
        check (Engine::loopEffectsOf (*rig->loops[0]) == nullptr && cloud::requiredAppVersion (rig->edit.toVar (false)) == Edit::kLooperAppVersion, "a ring has no Loop Effects until a knob is turned");
        fade (*rig, 0.25f);
        check (Engine::loopEffectsOf (*rig->loops[0]) != nullptr && near (Engine::loopKnob (*rig->loops[0], fx::kFade), 0.5, 1.0e-4), "...then it has them");
        check (cloud::requiredAppVersion (rig->edit.toVar (false)) == Edit::kLoopEffectsAppVersion, "...and the song needs 0.33.0 from the cloud");
        rig->run (rig->wall + 24000 * 8);
        check (near (now (*rig, 100), full, 0.003), "Fade does nothing while a loop just plays (" + String (now (*rig, 100), 4) + ")");

        // Four times round with nothing played: what's there sinks by a quarter each time.
        rig->play = [] (int64) { return 0.0f; };
        rig->run (rig->wall + 24000);
        rig->tap (rig->wall);
        const auto from = rig->wall;
        rig->run (from + 48000);
        const auto after2 = now (*rig, 100);
        rig->tap (from + 24000 * 4);
        rig->run (rig->wall + 30000);
        const auto live = now (*rig, 100);
        check (after2 < full * 0.75 && after2 > full * 0.5 && live < full * 0.36 && live > full * 0.28, "while a layer's added, the older ones sink ("
                   + String (after2 / full, 3) + " after two rounds, " + String (live / full, 3) + " after four)");
        rig->settle();
        rig->run (rig->wall + 48000);
        const auto kept = now (*rig, 100);
        check (rig->clip()->layers.size() == 2, "a silent layer is kept when it has made the others sink");
        if (rig->clip()->layers.size() < 2)
            return;
        check (near (kept, live, 0.002) && near (kept / full, leftOfLayer (*rig->clip(), 0, 48000.0), 0.01), "...and they stay there once it's in the song (" + String (kept / full, 4) + ", said "
                   + String (leftOfLayer (*rig->clip(), 0, 48000.0), 4) + ")");
        rig->run (rig->wall + 24000 * 6);
        check (near (now (*rig, 100), kept, 0.002), "...and go no lower by themselves");

        // No jump anywhere: the tone's own slope is the most one sample can differ from the next.
        float jump = 0.0f;
        for (size_t i = (size_t) from; i + 1 < rig->out.size(); ++i)
            jump = jmax (jump, std::abs (rig->out[i + 1] - rig->out[i]));
        check (jump < 0.25f * MathConstants<float>::twoPi / 100.0f * 1.2f, "...without a click (" + String (jump, 4) + ")");

        // Saved, opened and exported.
        const auto saved = JSON::toString (rig->edit.toVar (false));
        Edit other;
        other.workDir = rig->edit.workDir;
        other.loadFrom (JSON::parse (saved), rig->edit.workDir, [&] (const PluginDescription& d, const MemoryBlock& state, bool)
        {
            String error;
            return rig->engine.makeSlot (d, state, error);
        });
        std::shared_ptr<Track> t;
        for (auto& x : other.tracks)
            if (x->looper)
                t = x;
        check (t != nullptr && other.slotClip (*t, 0) != nullptr && other.slotClip (*t, 0)->layers == rig->clip()->layers, "saving and opening keeps how far they sank");
        check (t != nullptr && near (Engine::loopKnob (*t, fx::kFade), 0.5, 0.001), "...and the knobs");
        rig->engine.pressRingButton (rig->loops[0]->id, Engine::RingButton::undo);
        rig->run (rig->wall + 9600);
        rig->settle();
        rig->run (rig->wall + 48000);
        check (near (now (*rig, 100), full, 0.003), "undoing the layer brings the older ones all the way back (" + String (now (*rig, 100) / full, 3) + ")");
        rig->engine.pressRingButton (rig->loops[0]->id, Engine::RingButton::redo);
        rig->run (rig->wall + 9600);
        rig->settle();
        rig->run (rig->wall + 48000);
        check (near (now (*rig, 100), kept, 0.003), "...and bringing it back sinks them again");
        rig->engine.stop();
        rig->run (rig->wall + 9600);
        rig->edit.copySlotToArrangement (*rig->loops[0], 0, 4.0);
        const auto mix = renderMix (host, pool, props, rig->edit, 512, 4.0, 2.0);
        check (near (level (mix.l.data() + 6000, 12000, 100), kept, 0.003), "on the arrangement, an export has them as loud (" + String (level (mix.l.data() + 6000, 12000, 100), 4) + " and " + String (kept, 4) + ")");
    }
    {
        // A layer going round on top of itself: its own earlier rounds sink too.
        auto rig = playing();
        fade (*rig, 0.5f);
        rig->play = toneB;
        rig->tap (rig->wall);
        const auto from = rig->wall;
        rig->run (from + 24000 * 3);
        rig->play = [] (int64) { return 0.0f; };
        rig->tap (from + 24000 * 3);
        rig->run (rig->wall + 30000);
        const auto live = now (*rig, 80);
        rig->settle();
        rig->run (rig->wall + 48000);
        const auto kept = now (*rig, 80);
        check (live > 0.25 * 1.55 && live < 0.25 * 1.85 && near (live, kept, 0.004), "a layer's own earlier rounds sink under the later ones, the same live and from its file ("
                   + String (live / 0.25, 3) + ", " + String (kept / 0.25, 3) + ")");
        check (rig->clip()->layers.size() == 2 && loopfade::any (rig->clip()->layers[1].fades), "...with how it faded kept in the song");
    }
    {
        // Turned while the layer goes on: each time round has its own.
        auto rig = playing();
        const auto full = now (*rig, 100);
        rig->play = [] (int64) { return 0.0f; };
        fade (*rig, 0.5f);
        rig->run (rig->wall + 24000);
        rig->tap (rig->wall);
        const auto from = rig->wall;
        rig->run (from + 24000 + 4800);
        fade (*rig, 0.0f);
        rig->tap (from + 24000 * 5);
        rig->run (rig->wall + 9600);
        rig->settle();
        rig->run (rig->wall + 48000);
        const auto kept = now (*rig, 100) / full;
        check (kept > 0.2 && kept < 0.55 && rig->clip()->layers.size() == 2 && rig->clip()->layers[1].fades.size() == 2, "turned off on the way, they stop sinking (" + String (kept, 3) + ")");
        // Off from the start: as before Fade.
        rig->tap (rig->wall);
        rig->tap (rig->wall + 48000);
        rig->settle();
        check (rig->clip()->layers.size() == 2, "a silent layer with Fade off is still thrown away");
        // Bypassed effects don't fade.
        fade (*rig, 0.5f);
        Engine::loopEffectsOf (*rig->loops[0])->bypassed = true;
        rig->run (rig->wall + 24000);
        rig->play = toneB;
        rig->tap (rig->wall);
        rig->tap (rig->wall + 48000);
        rig->settle();
        check (rig->clip()->layers.size() == 3 && ! loopfade::any (rig->clip()->layers[2].fades), "bypassed, its Fade does nothing");
    }

    std::cout << "Looper: knobs and the Looper layout" << std::endl;
    {
        using namespace control;
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 3);
        rig.play = loopNoise;
        std::vector<MidiMessage> log;
        std::atomic<int> off { 0 };
        ControlSurfaces s (rig.edit, rig.engine, nullptr);
        s.openOutput = [&] (const String&) { return std::make_unique<CaughtLights> (log, off); };
        s.refresh ({ "APC mini mk2 Control" }, { "APC mini mk2 Control" });
        check (s.numDevices() == 1 && ! s.usesLooperLayout (s.getDevice (0)), "an APC starts with the clips on its pads");
        auto pad = [&] (int col, int row, bool down)
        {
            const int n = 56 + col - row * 8;
            s.handleMidi (0, down ? MidiMessage::noteOn (1, n, (uint8) 127) : MidiMessage::noteOff (1, n));
        };
        auto fader = [&] (int i, int v) { s.handleMidi (0, MidiMessage::controllerEvent (1, 48 + i, v)); };
        s.looperShown (true);
        check (s.usesLooperLayout (s.getDevice (0)), "with the Looper on screen, they're the rings");
        rig.run (256);
        pad (1, 2, true);
        rig.run (rig.wall + 512);
        check (rig.state (1) == State::recording || rig.state (1) == State::armed, "a pad in the second column records on ring 2, in any of its three rows");
        s.looperShown (false);   // the view changes while it's held
        check (s.getDevice (0).heldRings.size() == 1, "...and is still held when the view changes");
        pad (1, 2, false);
        check (s.getDevice (0).heldRings.empty(), "...and let go of");
        s.looperShown (true);
        rig.run (rig.wall + 96000);
        const auto until = Time::getMillisecondCounterHiRes() + 400;   // not a double-tap
        while (Time::getMillisecondCounterHiRes() < until) { rig.run (rig.wall + 256); Thread::sleep (4); }
        pad (1, 0, true);
        pad (1, 0, false);
        rig.run (rig.wall + 192000);
        rig.settle (1);
        check (rig.clip (1) != nullptr && rig.state (1) == State::playing, "tapped again, it loops");
        if (rig.clip (1) == nullptr)
            return;
        log.clear();
        s.updateLights (true);
        bool ringLit = false, othersPlain = true;
        const int hue = apcPaletteIndex (rig.loops[1]->colour);
        for (auto& m : log)
        {
            if (m.isNoteOn() && (m.getNoteNumber() == 57 || m.getNoteNumber() == 49 || m.getNoteNumber() == 41))
                ringLit = m.getVelocity() == hue;
            if (m.isNoteOn() && m.getNoteNumber() == 60)   // ring 5, which isn't there
                othersPlain = false;
        }
        check (ringLit && othersPlain, "its pads are lit in the ring's colour, and there's nothing where there's no ring");
        pad (1, 5, true);
        pad (1, 5, false);
        check (rig.clip (1)->loop.half, "the sixth row is half speed");
        fader (1, 0);
        fader (1, 127);
        fader (1, 64);
        check (near (theme::dbToFaderPos (rig.loops[1]->volumeDb.load()), 64.0 / 127.0, 0.01) && rig.loops[0]->volumeDb.load() == 0.0f, "the faders are the rings' volumes");
        s.handleMidi (0, MidiMessage::noteOn (1, 122, (uint8) 127));   // Shift + Pan
        s.handleMidi (0, MidiMessage::noteOn (1, 101, (uint8) 127));
        s.handleMidi (0, MidiMessage::noteOff (1, 101));
        s.handleMidi (0, MidiMessage::noteOff (1, 122));
        fader (2, 0);
        fader (2, 127);
        fader (2, 32);
        check (Engine::loopEffectsOf (*rig.loops[2]) != nullptr && near (Engine::loopKnob (*rig.loops[2], fx::kFilter), 32.0 / 127.0, 0.01), "with the faders on Pan, they're Filter");
        rig.edit.undo();
        check (Engine::loopEffectsOf (*rig.loops[2]) == nullptr, "...and undo takes the device off again");

        // This song only.
        SongMapping m, read;
        m.controller = "apc-mini-mk2";
        m.cc = true;
        m.channel = 1;
        m.number = 55;
        m.kind = "fader";
        m.track = rig.loops[0]->uid;
        m.target = "loop_fade";
        String why;
        check (SongMapping::fromVar (m.toVar(), read, why) && rig.edit.describeTarget (read).contains ("Fade"), "a song mapping to Fade saves (" + rig.edit.describeTarget (read) + ")");
        rig.edit.setSongMapping (m);
        s.songMappingsChanged();
        fader (7, 0);
        fader (7, 127);
        check (near (Engine::loopKnob (*rig.loops[0], fx::kFade), 1.0, 0.01), "...and turns it");
        check (cloud::requiredAppVersion (rig.edit.toVar (false)) == Edit::kLoopEffectsAppVersion, "the song needs 0.33.0");
        m.kind = "button";
        check (! SongMapping::fromVar (m.toVar(), read, why), "...but not with a button");

        for (auto& t : rig.loops)
            rig.edit.setLooper (*t, false);
        check (! s.usesLooperLayout (s.getDevice (0)), "in a song without rings the pads stay the clips");

        // Every shipped map has one, and it writes back.
        bool all = true;
        for (auto& map : builtinMaps())
        {
            Map back;
            all = all && parseMap (JSON::toString (toVar (map)), back).wasOk() && JSON::toString (toVar (back)) == JSON::toString (toVar (map));
            int rings = 0;
            for (auto& c : back.controls)
                for (auto& a : c.looper)
                    rings += a.action == Action::loopRing ? 1 : 0;
            all = all && rings > 0;
        }
        check (all, "the built-in maps all have a Looper layout");
        Map bad;
        check (parseMap (String (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"number":1,"action":"play","looper":["loop_ring","loop_undo"]}]})"), bad).failed()
                   && parseMap (String (R"({"format":1,"name":"X","ports":{"in":["X"]},"controls":[{"number":1,"action":"play","looper":"loop_echo"}]})"), bad).failed(),
               "a Looper layout with too many rows, or a level on a button, is refused");
        // The Key 25's Shift + Stop All, and the Launchpad's Shift + Volume.
        ControlSurfaces k (rig.edit, rig.engine, nullptr);
        k.openOutput = [] (const String&) { return std::unique_ptr<SurfaceOutput>(); };
        k.refresh ({ "APC Key 25 mk2 Control" }, {});
        k.handleMidi (0, MidiMessage::noteOn (1, 98, (uint8) 127));
        k.handleMidi (0, MidiMessage::noteOn (1, 81, (uint8) 127));
        check (k.getDevice (0).looperLayout, "Shift and Stop All turns the APC Key 25's on by hand");
    }
    {
        LooperRig rig (host, pool, props, dir);
        assistant::Tools tools (rig.edit, rig.engine);
        String said;
        auto call = [&] (const String& json) { return tools.call ("looper", JSON::parse (json), said); };
        auto text = [] (const var& v) { return v["content"][0]["text"].toString(); };
        auto failed = [] (const var& v) { return (bool) v.getProperty ("isError", false); };
        rig.edit.commitUndoStep();
        const auto r = call (R"({"action":"set","track":"Ring 1","filter":-40,"space":30,"fade":20})");
        check (! failed (r) && near (Engine::loopKnob (*rig.loops[0], fx::kFilter), 0.3, 0.001) && near (Engine::loopKnob (*rig.loops[0], fx::kSpace), 0.3, 0.001)
                   && near (Engine::loopKnob (*rig.loops[0], fx::kFade), 0.4, 0.001), "the assistant turns the knobs: " + text (r));
        const auto got = JSON::parse (text (call ("{}")))["rings"][0]["knobs"];
        check ((int) got["filter"] == -40 && (int) got["space"] == 30 && (int) got["fade"] == 20 && (int) got["echo"] == 0, "...and reads them (" + JSON::toString (got, true) + ")");
        check (failed (call (R"({"action":"set","track":"Ring 1","fade":80})")) && near (Engine::loopKnob (*rig.loops[0], fx::kFade), 0.4, 0.001), "...refuses more than there is");
        const auto again = text (call (R"({"action":"set","track":"Ring 1","filter":25})"));
        check (near (Engine::loopKnob (*rig.loops[0], fx::kFilter), 0.625, 0.001) && again.contains ("Before: filter -40") && ! again.contains ("one undo step"),
               "...and says what it was, as a knob isn't undone: " + again);
        rig.edit.undo();
        check (Engine::loopEffectsOf (*rig.loops[0]) == nullptr, "undo takes the device off again: a turn didn't make a step of its own");
    }
}

/** The audio on its own thread, as it is for real, with the button, the song and the disk all busy meanwhile. */
void looperThreadTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Looper: threads" << std::endl;
    LooperRig rig (host, pool, props, dir, 128, 0, 100, 200, 2);
    for (auto& t : rig.loops)
        t->loopSetup.beatsInBar = 1;
    rig.edit.loopsStartOn = LaunchQuantize::quarter;
    rig.engine.setProcessingThreads (4);
    rig.engine.setAlwaysShareWork (true);
    rig.engine.rebuild();
    std::atomic<bool> stop { false };
    std::atomic<int64> blocks { 0 };
    std::thread audio ([&]
    {
        AudioBuffer<float> in (2, rig.block), outs (2, rig.block);
        int64 at = 0;
        while (! stop)
        {
            for (int i = 0; i < rig.block; ++i, ++at)
                for (int ch = 0; ch < 2; ++ch)
                    in.setSample (ch, i, loopNoise (at));
            rig.engine.audioDeviceIOCallbackWithContext (in.getArrayOfReadPointers(), 2, outs.getArrayOfWritePointers(), 2, rig.block, {});
            ++blocks;
            Thread::sleep (1);
        }
    });
    // Waits for the song to have gone on so many blocks, doing what the message thread does.
    auto go = [&] (int n)
    {
        for (const auto until = blocks + n; blocks < until;)
        {
            rig.engine.serviceLoops();
            rig.engine.watchTakesForTests();
            for (auto& t : rig.loops)
                rig.engine.getLoopStatus (t->id);
            Thread::sleep (2);
        }
    };
    auto tap = [&] (int ring) { rig.engine.loopPress (rig.loops[(size_t) ring]->id); go (5); rig.engine.loopRelease (rig.loops[(size_t) ring]->id); };
    auto until = [&] (const std::function<bool()>& ok)
    {
        for (int i = 0; i < 3000 && ! ok(); ++i)
            go (2);
        return ok();
    };
    bool good = true;
    for (int ring : { 0, 1 })
    {
        tap (ring);
        good = good && until ([&] { return rig.state (ring) == State::recording; });
        go (230);
        tap (ring);
        good = good && until ([&] { return rig.state (ring) == State::playing && rig.clip (ring) != nullptr; });
    }
    for (int i = 0; i < 4; ++i)
    {
        const int ring = i & 1;
        const auto before = rig.clip (ring)->layers.size();
        tap (ring);
        good = good && until ([&] { return rig.state (ring) == State::adding; });
        rig.edit.setLoopSpeed (*rig.clip (1 - ring), i % 3 == 1, i % 3 == 2);
        rig.engine.rebuild();
        for (int k = 0; k < 10; ++k)   // the knobs, all the while
        {
            rig.engine.setLoopKnob (rig.loops[(size_t) ring], devices::loopfx::kFade, (float) (k % 4) * 0.25f);
            rig.engine.setLoopKnob (rig.loops[(size_t) (1 - ring)], devices::loopfx::kSpace, (float) (k % 3) * 0.3f);
            if (rig.edit.needsRebuild)
            {
                rig.edit.needsRebuild = false;
                rig.engine.rebuild();
            }
            go (15);
        }
        tap (ring);
        good = good && until ([&] { return rig.clip (ring)->layers.size() > before; });
        rig.engine.loopAction (rig.loops[(size_t) ring]->id, loops::Action::undo);
        good = good && until ([&] { return rig.clip (ring)->layers.back().undone; });
        rig.engine.loopAction (rig.loops[(size_t) ring]->id, loops::Action::redo);
        good = good && until ([&] { return ! rig.clip (ring)->layers.back().undone; });
    }
    rig.engine.changeTempo (0.0, 126.0);
    good = good && until ([&] { return ! rig.engine.isTempoWaiting() && rig.edit.tempo == 126.0; });
    // Loops into a song, while it all runs.
    for (auto& t : rig.loops)   // (both at their own speed again, so they meet soon)
        rig.edit.setLoopSpeed (*rig.clip (t == rig.loops[0] ? 0 : 1), false, false);
    rig.engine.printWhenRecording = true;
    rig.engine.rebuild();
    go (40);
    good = good && until ([&] { return rig.state (0) == State::playing && rig.state (1) == State::playing && ! rig.engine.getLoopStatus (rig.loops[0]->id).busy; });
    rig.engine.toggleRecord();
    good = good && rig.engine.isPrinting();
    int kept = -1;
    rig.engine.keepScene ("Kept", &kept);
    good = good && kept > 0;
    const auto split = rig.engine.splitLoop (rig.loops[0]->id, 0);
    good = good && split.isEmpty() && rig.edit.rings().size() > 2;
    go (40);
    rig.engine.toggleRecord();
    good = good && ! rig.engine.isRecording() && until ([&] { return rig.state (0) == State::playing; });
    const auto fold = rig.engine.startFold (rig.loops[0]->id, { rig.loops[1]->id });
    good = good && fold.isEmpty() && until ([&] { return ! rig.engine.getFoldStatus().going; }) && rig.clip (1) == nullptr;
    check (good, "a print, a kept scene, a split and a fold while it runs on four threads" + (split + fold).substring (0, 100));
    rig.engine.rebuild();
    tap (0);
    go (20);
    rig.engine.stop();
    good = good && until ([&] { return ! rig.engine.getLoopStatus (rig.loops[0]->id).busy; });
    stop = true;
    audio.join();
    check (good && rig.clip (0) != nullptr, "two rings recorded, layered, undone and retimed while the audio runs on its own thread");
}

/** Loops into a song: keeping scenes, printing, splitting, folding, and clips onto rings. */
void looperIntoSongTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir)
{
    std::cout << "Looper: loops into songs" << std::endl;
    namespace fx = devices::loopfx;
    /** A loop of noise, as if it had been recorded: each layer its own. */
    auto addLoop = [] (LooperRig& rig, int ring, int row, int beats, int layers = 1, float level = 0.2f)
    {
        const int64 length = 24000 * beats;
        Clip c;
        c.kind = ClipKind::audio;
        c.name = "Loop";
        c.loop.length = beats;
        for (int l = 0; l < layers; ++l)
        {
            AudioBuffer<float> b (2, (int) length + 960);
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                b.setSample (0, i, level * loopNoise (i + ring * 1000003 + row * 3000017 + l * 7000001));
                b.setSample (1, i, -0.5f * b.getSample (0, i));
            }
            const auto f = rig.edit.getAudioDir().getNonexistentChildFile ("into " + String (ring) + " " + String (l), ".wav");
            f.getParentDirectory().createDirectory();
            std::unique_ptr<OutputStream> stream (f.createOutputStream());
            WavAudioFormat wav;
            auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32)
                                                      .withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint));
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            LoopLayer layer;
            layer.uid = newLoopUid();
            layer.file = f;
            layer.offset = 240;
            layer.length = length - 240;
            layer.fade = 240;
            layer.bpm = 120.0;
            c.layers.push_back (layer);
        }
        rig.edit.updateLoopClip (c);
        rig.edit.setSlotClip (*rig.loops[(size_t) ring], row, c);
    };
    auto start = [] (LooperRig& rig, int row = 0)
    {
        rig.engine.rebuild();
        for (auto& t : rig.loops)
            if (rig.edit.slotClip (*t, row) != nullptr)
                rig.engine.launchSlot (t->id, row);
        const auto at = rig.wall;
        rig.run (rig.wall + 1);
        return at;
    };
    auto worstNow = [] (LooperRig& rig, int64 from, int64 to, int64 back, int64* where = nullptr)
    {
        return worstError (rig.out, from, to, [&] (int64 x) { return rig.out[(size_t) (x - back)]; }, where);
    };
    auto counted = [] (LooperRig& rig, const String& name)
    {
        std::shared_ptr<Track> found;
        for (auto& t : rig.edit.tracks)
            if (t->name == name)
                found = t;
        return found;
    };

    // --- Keep as Scene
    {
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 3);
        addLoop (rig, 0, 0, 4, 2);
        addLoop (rig, 1, 0, 4);
        addLoop (rig, 2, 0, 4);
        rig.edit.slotClip (*rig.loops[0], 0)->layers[1].undone = true;
        start (rig);
        rig.run (rig.wall + 24000);
        rig.engine.stopTrackClips (rig.loops[2]->id);
        rig.run (rig.wall + 96000);
        const auto playing = rig.engine.playingClips();
        check (playing.size() == 2, "what's playing: two of the three rings");
        rig.edit.commitUndoStep();
        const int row = rig.edit.keepAsScene (playing, "Verse");
        rig.edit.commitUndoStep();
        check (row == 1 && rig.edit.sceneName (1) == "Verse" && rig.clip (0, 1) != nullptr && rig.clip (1, 1) != nullptr && rig.clip (2, 1) == nullptr
                   && rig.clip (0, 1)->layers.size() == 1 && rig.clip (0, 1)->id != rig.clip (0, 0)->id,
               "Keep as Scene copies what plays into the next empty row, without the layers that were undone");
        check (rig.edit.keepAsScene (playing, {}) == 2 && rig.edit.keepAsScene ({}, {}) == -1, "the next one goes in the row after; nothing playing keeps nothing");
        rig.clip (0, 0)->layers[0].gainDb = -6.0f;
        check (exactlyEqual (rig.clip (0, 1)->layers[0].gainDb, 0.0f), "changing the loops afterwards leaves the scene alone");
        rig.engine.rebuild();
        rig.engine.launchScene (1);
        rig.run (rig.wall + 120000);
        check (rig.engine.getSessionStatus (rig.loops[0]->id).playing == 1 && rig.engine.getLoopStatus (rig.loops[1]->id).row == 1
                   && rig.engine.getLoopStatus (rig.loops[2]->id).state == State::stopped,
               "launching it brings those loops back, and the ring that wasn't in it stays stopped");
        rig.edit.undo();
        rig.edit.undo();
        check (rig.edit.sceneName (1) != "Verse", "undo takes the scene away");
        for (int i = 0; i < Edit::kMaxScenes; ++i)
            rig.edit.addScene();
        for (int i = 0; i < (int) rig.edit.scenes.size(); ++i)
            rig.edit.setSlotClip (*rig.loops[0], i, *rig.clip (0, 0));
        check (rig.edit.keepAsScene ({ { rig.loops[0]->id, 0 } }, {}) == -1, "no room for another scene: nothing is kept");
    }

    // --- Printing: what comes out of the speakers, and then what the prints play back
    for (int latency : { 0, 700 })
    {
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 4);
        addLoop (rig, 0, 0, 4, 2);
        addLoop (rig, 1, 0, 6);
        addLoop (rig, 2, 1, 4);   // (not playing)
        rig.loops[0]->volumeDb = -5.0f;
        rig.loops[1]->pan = -0.6f;
        rig.engine.setLoopKnob (rig.loops[0], fx::kEcho, 0.5f);
        if (latency > 0)
            rig.loops[1]->plugins.push_back (makeTestSlot (std::make_unique<LatencyPlugin> (latency), "Latency"));
        rig.engine.printWhenRecording = true;
        rig.engine.rebuild();
        for (int r : { 0, 1 })
            rig.engine.launchSlot (rig.loops[(size_t) r]->id, 0);
        const auto began = rig.wall;
        rig.run (began + 48000);
        const int tracksBefore = (int) rig.edit.tracks.size();
        rig.engine.toggleRecord();
        check (rig.engine.isRecording() && rig.engine.isPrinting() && ! rig.engine.isRecordingOn (rig.loops[0]->id), "Record prints the looper while its view is up");
        const auto from = rig.wall;
        rig.run (from + 192000);
        rig.loops[0]->volumeDb = 0.0f;   // a level moved while it prints
        rig.run (from + 288000);
        const auto to = rig.wall;
        rig.engine.toggleRecord();
        check (rig.engine.isPlaying() && rig.state (0) == State::playing, "stopping the print leaves the loops playing");
        auto a = counted (rig, "Ring 1 (printed)"), b = counted (rig, "Ring 2 (printed)");
        check (a != nullptr && b != nullptr && counted (rig, "Ring 3 (printed)") == nullptr && counted (rig, "Input (printed)") == nullptr
                   && (int) rig.edit.tracks.size() == tracksBefore + 2 && a->clips.size() == 1 && b->clips.size() == 1 && a->plugins.empty()
                   && exactlyEqual (a->volumeDb.load(), 0.0f) && ! a->looper,
               "each ring that was heard gets a track with one clip, and no effects of its own");
        if (a == nullptr || b == nullptr || a->clips.empty())
            continue;
        check (std::abs (a->clips[0].start - 2.0) < 0.02 && a->clips[0].length > 11.5, "the clip starts where Record was pressed (" + String (a->clips[0].start, 4) + ")");
        rig.engine.stop();
        rig.run (rig.wall + 480000);   // (the echoes die away)
        rig.edit.insertMarker = 0.0;
        rig.engine.rebuild();
        rig.engine.play();
        const auto again = rig.wall;
        rig.run (again + 48000 + 288000);
        int64 where = 0;
        const float worst = worstError (rig.out, from + 2000, to - 1000, [&] (int64 x) { return rig.out[(size_t) (x - began + again)]; }, &where);
        check (worst < 2.0e-4f, "the song then plays exactly what was heard, and the loops don't play with it (" + String (worst, 6) + " at " + String (where - from) + ", "
                                    + String (latency) + " of plug-in delay)");
        rig.engine.stop();
        rig.run (rig.wall + 4800);

        // Over the same bars again: it replaces the first, which isn't heard meanwhile.
        const auto firstFile = a->clips[0].file;
        rig.engine.launchSlot (rig.loops[1]->id, 0);
        rig.engine.toggleRecord();
        rig.run (rig.wall + 480000);
        rig.engine.stop();
        rig.run (rig.wall + 4800);
        check (counted (rig, "Ring 1 (printed)") == a && a->clips.empty() && b->clips.size() == 1 && b->clips[0].file != firstFile && (int) rig.edit.tracks.size() == tracksBefore + 2,
               "printing the same bars again replaces what was there, on the same tracks");
        rig.edit.undo();
        check (a->clips.size() == 1 && a->clips[0].file == firstFile, "undo brings the first print back");
        rig.edit.undo();
        check (counted (rig, "Ring 1 (printed)") == nullptr && (int) rig.edit.tracks.size() == tracksBefore, "and again takes the tracks away");
    }
    {
        // What you play to the loops is printed as well, in time with them.
        LooperRig rig (host, pool, props, dir, 256, 300, 100, 200, 1);
        rig.source->mute = false;
        rig.play = loopNoise;
        rig.engine.printWhenRecording = true;
        rig.engine.rebuild();
        rig.run (4800);
        rig.engine.toggleRecord();
        const auto began = rig.wall;
        rig.run (began + 96000);
        rig.engine.stop();
        auto t = counted (rig, "Input (printed)");
        bool right = t != nullptr && t->clips.size() == 1;
        float worst = 1.0f;
        if (right)
        {
            auto src = pool.get (t->clips[0].file);
            AudioBuffer<float> got (2, 40000);
            const auto at = (int64) std::llround (t->clips[0].start * 24000.0);
            src->reader->read (got.getArrayOfWritePointers(), 2, t->clips[0].sourceOffset + 20000 - at, 40000);
            worst = 0.0f;
            // Played at a moment of the wall, to what was heard then: outLat (and the graph's delay) behind the song.
            for (int i = 0; i < 40000; ++i)
                worst = jmax (worst, std::abs (got.getSample (0, i) - loopNoise (began + 20000 + i + rig.outLat + rig.graph)));
        }
        check (right && worst < 1.0e-4f, "what's played live is printed where it belongs to the loops (" + String (worst, 5) + ")");
        rig.edit.undo();
        rig.source->arm = true;
        rig.engine.toggleRecord();
        rig.run (rig.wall + 48000);
        rig.engine.stop();
        check (counted (rig, "Input (printed)") == nullptr && rig.source->clips.size() == 1, "an armed Input records itself instead");
        rig.engine.printWhenRecording = false;
        rig.source->arm = false;
        rig.engine.toggleRecord();
        check (! rig.engine.isPrinting(), "away from the Looper, Record records as always");
        rig.engine.stop();
        check (std::abs (Engine::printMinutes ((int64) 48000 * 6 * 60 * 10, 48000.0, 2) - 5.0) < 1.0e-9, "how long the disk has room for");
    }

    // --- Split
    for (int latency : { 0, 500 })
    {
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 3);
        addLoop (rig, 0, 0, 4, 3);
        auto& layers = rig.clip (0)->layers;
        layers[0].gainDb = -3.0f;
        layers[2].fades = { { 1, 0.4f } };
        rig.loops[0]->volumeDb = -4.0f;
        rig.loops[0]->pan = 0.3f;
        if (latency > 0)
            rig.source->plugins.push_back (makeTestSlot (std::make_unique<LatencyPlugin> (latency), "Latency"));
        start (rig);
        rig.run (rig.wall + 96000 * 3 + 31000);
        check (rig.engine.splitLoop (rig.loops[1]->id, 0).isNotEmpty(), "an empty ring can't be split");
        const auto at = rig.wall;
        const auto why = rig.engine.splitLoop (rig.loops[0]->id, 0);
        rig.run (at + 96000 * 2);
        const auto rings = rig.edit.rings();
        check (why.isEmpty() && rings.size() == 5 && rings[0] == rig.loops[0] && rings[1] == rig.loops[1] && rings[3]->name == "Ring 1 layer 2" && rings[4]->name == "Ring 1 layer 3"
                   && rig.clip (0)->layers.size() == 1 && rig.edit.slotClip (*rings[4], 0)->layers.size() == 1,
               "each layer gets a ring of its own, after the others (" + why + ")");
        int64 where = 0;
        const float worst = worstNow (rig, at - 4000, at + 96000 * 2 - 256, 96000, &where);
        check (worst < 3.0e-4f, "nobody hears it happen (" + String (worst, 6) + " at " + String (where - at) + ")");
        check (rig.engine.getLoopStatus (rings[4]->id).state == State::playing, "and they're playing, each with its own button");
        rig.edit.undo();
        rig.engine.rebuild();
        rig.run (rig.wall + 96000 * 2);
        check (rig.edit.rings().size() == 3 && rig.clip (0)->layers.size() == 3 && worstNow (rig, rig.wall - 90000, rig.wall, 96000 * 2) < 3.0e-4f, "undo puts them back, still in time");
        addLoop (rig, 1, 0, 1, 8, 0.05f);
        check (rig.engine.splitLoop (rig.loops[1]->id, 0).contains ("room for 5"), "more layers than there's room for: it says so");
    }

    // --- Fold
    for (int which = 0; which < 3; ++which)
    {
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 4);
        addLoop (rig, 0, 0, 4, 2);
        addLoop (rig, 1, 0, which == 1 ? 4 : 6);
        addLoop (rig, 2, 0, 4);
        rig.edit.setLoopSpeed (*rig.clip (2), which != 1, false);
        rig.loops[0]->volumeDb = -4.0f;
        rig.loops[1]->pan = 0.5f;
        rig.loops[0]->loopSetup.beatsInBar = 4;
        if (which == 2)
        {
            rig.engine.setLoopKnob (rig.loops[0], fx::kFilter, 0.3f);
            rig.engine.setLoopKnob (rig.loops[1], fx::kEcho, 0.4f);
            rig.loops[2]->eq.bands[2].gainDb = 6.0f;
        }
        check (rig.engine.startFold (rig.loops[0]->id, { rig.loops[1]->id }).contains ("Play the loops"), "folding needs them to be playing");
        const auto began = start (rig);
        const int64 period = which == 1 ? 96000 : 24 * 24000;
        rig.run (began + period + 37000);
        check (rig.engine.startFold (rig.loops[0]->id, { rig.loops[3]->id }).contains ("isn't playing") && rig.engine.startFold (rig.loops[0]->id, {}).contains ("two or more"),
               "...and two or more of them");
        const auto why = rig.engine.startFold (rig.loops[0]->id, { rig.loops[1]->id, rig.loops[2]->id });
        check (why.isEmpty() && rig.engine.getFoldStatus().going && rig.engine.startFold (rig.loops[0]->id, { rig.loops[1]->id }).isNotEmpty(), "it starts (" + why + ")");
        const auto from = rig.wall;
        while (rig.engine.getFoldStatus().going && rig.wall < from + period * 2)
            rig.run (rig.wall + 4800);
        const auto at = rig.wall;
        rig.run (at + period * 2);
        const auto* c = rig.clip (0);
        check (c != nullptr && c->layers.size() == 1 && std::abs (c->length - (double) period / 24000.0) < 1.0e-9 && rig.clip (1) == nullptr && rig.clip (2) == nullptr
                   && exactlyEqual (rig.loops[0]->volumeDb.load(), 0.0f) && rig.loops[0]->plugins.empty(),
               "the rings are one loop, as long as it takes them to meet, and the others are free");
        if (which < 2)
        {
            int64 where = 0;
            const float worst = worstNow (rig, from + 1000, rig.wall - 256, period, &where);
            check (worst < 3.0e-4f, "it sounds as they did together, right through (" + String (worst, 6) + " at " + String (where - at) + ")");
        }
        else
        {
            // (Echo's tape wavers, so no two rounds are the same: as loud, every 10 ms, as the round before.)
            auto level = [&] (int64 x) { double sum = 0.0; for (int i = 0; i < 480; ++i) sum += square (rig.out[(size_t) (x + i)]); return std::sqrt (sum / 480.0); };
            double most = 0.0, usual = 0.0;
            for (int64 x = at - 9600; x < at + period - 9600; x += 480)
            {
                const double d = std::abs (level (x) / level (x - period) - 1.0);
                most = jmax (most, d);
                usual += d;
            }
            usual /= (double) (period / 480);
            check (most < 0.25 && usual < 0.04, "with effects it's as loud as they were, right through (" + String (most, 3) + " at most, " + String (usual, 4) + " as a rule)");
        }
        check (rig.state (0) == State::playing && std::abs (std::fmod ((double) (rig.wall - began) / 24000.0, (double) period / 24000.0) - rig.engine.getLoopStatus (rig.loops[0]->id).beats) < 0.05,
               "it starts where they all started together");
        rig.edit.undo();
        rig.engine.rebuild();
        check (rig.clip (0)->layers.size() == 2 && rig.clip (1) != nullptr && rig.clip (2) != nullptr && std::abs (rig.loops[0]->volumeDb.load() + 4.0f) < 1.0e-6f
                   && rig.loops[0]->plugins.size() == (which == 2 ? 1u : 0u) && rig.loops[0]->eq.enabled,
               "undo takes them apart again, effects and level too");
    }
    {
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 3);
        addLoop (rig, 0, 0, 7);
        addLoop (rig, 1, 0, 4);
        addLoop (rig, 2, 0, 4);
        start (rig);
        rig.run (rig.wall + 48000);
        check (rig.engine.startFold (rig.loops[0]->id, { rig.loops[1]->id }).isEmpty(), "seven beats and four fold into 28");
        rig.run (rig.wall + 48000);
        rig.clip (1)->layers[0].gainDb = -2.0f;
        rig.engine.rebuild();
        rig.run (rig.wall + 9600);
        check (! rig.engine.getFoldStatus().going && rig.clip (1) != nullptr && rig.clip (0)->layers.size() == 1 && std::abs (rig.clip (0)->length - 7.0) < 1.0e-9,
               "a loop that changes meanwhile: nothing is folded");
        rig.engine.startFold (rig.loops[0]->id, { rig.loops[1]->id });
        rig.engine.stop();
        rig.run (rig.wall + 9600);
        check (! rig.engine.getFoldStatus().going && rig.clip (1) != nullptr, "nor when the song stops");
        rig.clip (1)->loop.length = 401.0;
        rig.edit.updateLoopClip (*rig.clip (1));
        start (rig);
        rig.run (rig.wall + 9600);
        check (rig.engine.startFold (rig.loops[0]->id, { rig.loops[1]->id }).contains ("minutes"), "ones that hardly ever meet: it says so");
        rig.clip (2)->loop.samples = 50000;
        rig.edit.updateLoopClip (*rig.clip (2));
        rig.engine.rebuild();
        rig.run (rig.wall + 9600);
        check (rig.engine.startFold (rig.loops[0]->id, { rig.loops[2]->id }).contains ("Free"), "a Free loop doesn't fold");
    }

    // --- The same for the assistant and a controller
    {
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 4);
        addLoop (rig, 0, 0, 4, 2);
        addLoop (rig, 1, 0, 4);
        start (rig);
        rig.run (rig.wall + 48000);
        assistant::Tools tools (rig.edit, rig.engine);
        String said;
        auto call = [&] (const String& json) { return tools.call ("looper", JSON::parse (json), said); };
        auto text = [] (const var& r) { return r["content"][0]["text"].toString(); };
        auto failed = [] (const var& r) { return (bool) r.getProperty ("isError", false); };
        auto r = call (R"({"action":"keep_scene","name":"Verse"})");
        check (! failed (r) && rig.edit.sceneName (1) == "Verse" && rig.clip (1, 1) != nullptr, "the assistant keeps a scene");
        r = call (R"({"action":"keep_scene","scene":1})");
        check (failed (r), "but not over the one that's playing");
        rig.engine.stopTrackClips (rig.loops[1]->id);
        rig.run (rig.wall + 120000);
        r = call (R"({"action":"keep_scene","scene":2})");
        check (! failed (r) && rig.clip (0, 1) != nullptr && rig.clip (1, 1) == nullptr && rig.edit.sceneName (1) == "Verse", "over another one it replaces it, and the name stays");
        rig.edit.undo();
        check (rig.clip (1, 1) != nullptr, "...as one undo step");
        rig.engine.rebuild();
        rig.engine.launchSlot (rig.loops[1]->id, 0);
        rig.run (rig.wall + 120000);
        const auto got = JSON::parse (text (call (R"({"action":"get"})")));
        check (got["scenes"].size() == 2 && (bool) got["scenes"][0]["playing"] && got["scenes"][1]["name"] == "Verse", "get lists the scenes");
        r = call (R"({"action":"split_layers","track":"Ring 1"})");
        check (! failed (r) && rig.edit.rings().size() == 5 && text (r).contains ("Ring 1 layer 2"), "it splits a loop's layers");
        rig.edit.undo();
        rig.engine.rebuild();
        rig.run (rig.wall + 9600);
        r = call (R"({"action":"fold","track":"Ring 1","with":["Ring 2"]})");
        check (! failed (r) && text (call (R"({"action":"get"})")).contains ("seconds to go"), "it folds rings, and get says how far that is (" + text (r).substring (0, 80) + ")");
        for (int i = 0; i < 60 && rig.engine.getFoldStatus().going; ++i)
            rig.run (rig.wall + 4800);
        check (rig.clip (1) == nullptr && rig.clip (0)->layers.size() == 1, "...and they're one");
        auto drums = rig.edit.addTrack (TrackKind::audio, "Drums");
        Clip c;
        c.kind = ClipKind::audio;
        c.name = "Beat";
        c.file = rig.clip (0)->layers[0].file;
        c.start = 0.0;
        c.length = 2.0;
        c.id = rig.edit.newId();
        drums->clips.push_back (c);
        r = call ("{\"action\":\"load_clip\",\"track\":\"Ring 3\",\"from_track\":\"Drums\",\"clip\":" + String (c.id) + "}");
        check (! failed (r) && rig.clip (2) != nullptr && drums->clips.size() == 1, "it puts a clip on a ring (" + text (r).substring (0, 60) + ")");
        check (failed (call (R"({"action":"load_clip","track":"Ring 3","from_track":"Drums","clip":99999})")) && failed (call (R"({"action":"print"})")), "a clip that isn't there, and printing, which is the person's: it says so");
        r = call (R"({"action":"to_arrangement","track":"Ring 3","bar":5})");
        check (! failed (r) && rig.loops[2]->clips.size() == 1 && std::abs (rig.loops[2]->clips[0].start - 16.0) < 1.0e-9 && std::abs (rig.loops[2]->clips[0].length - 2.0) < 1.0e-9,
               "and a loop on the arrangement");
        rig.engine.stop();
        rig.run (rig.wall + 4800);
        check (failed (call (R"({"action":"fold","track":"Ring 1"})")) && failed (call (R"({"action":"keep_scene"})")), "with nothing playing there's nothing to fold or keep");
    }
    {
        using namespace lathe::control;
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 2);
        addLoop (rig, 0, 0, 4);
        start (rig);
        rig.run (rig.wall + 24000);
        UserMaps mine (File::createTempFile ("into-maps"));
        ControlSurfaces s (rig.edit, rig.engine, nullptr);
        s.openOutput = [] (const String&) { return std::unique_ptr<SurfaceOutput>(); };
        s.setUserMaps (&mine);
        s.refresh ({ "Pedals" }, {});
        String id;
        Map m;
        const bool made = s.newUserMap ("Pedals", {}, "Pedals", id).wasOk()
            && parseMap (R"({"format":1,"id":")" + id + R"(","name":"Pedals","ports":{"in":["Pedals"]},"controls":[
                {"label":"Keep","midi":"cc","channel":1,"number":64,"kind":"button","action":"loop_keep_scene"}]})", m).wasOk() && s.updateUserMap (m).wasOk();
        s.handleMidi (0, MidiMessage::controllerEvent (1, 64, 127));
        check (made && rig.clip (0, 1) != nullptr, "a pedal keeps a scene");
    }
    {
        // Keeping while a loop is closing waits for it.
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 2);
        rig.source->mute = false;
        rig.play = loopNoise;
        addLoop (rig, 1, 0, 4);
        start (rig);
        rig.run (rig.wall + 48000);
        rig.tap (rig.wall + 256);
        for (int i = 0; i < 200 && rig.state (0) != State::recording; ++i)
            rig.run (rig.wall + 1200);
        rig.run (rig.wall + 60000);
        rig.tap (rig.wall + 256);
        check (rig.state (0) == State::closing, "(a loop that's closing)");
        int row = 0;
        rig.engine.keepScene ("Chorus", &row);
        check (row == -1 && rig.edit.sceneName (1) != "Chorus", "keeping a scene waits for it");
        for (int i = 0; i < 100 && rig.edit.sceneName (1) != "Chorus"; ++i)
            rig.run (rig.wall + 4800);
        check (rig.edit.sceneName (1) == "Chorus" && rig.clip (0, 1) != nullptr && rig.clip (1, 1) != nullptr, "...and then it's in it");
    }

    // --- Clips onto a ring
    {
        LooperRig rig (host, pool, props, dir, 256, 0, 100, 200, 3);
        addLoop (rig, 0, 0, 8);
        const auto file = rig.clip (0)->layers[0].file;
        auto t = rig.edit.addTrack (TrackKind::audio, "Drums");
        Clip c;
        c.kind = ClipKind::audio;
        c.name = "Beat";
        c.file = file;
        c.start = 5.0;
        c.length = 3.98;
        c.sourceOffset = 24000;
        c.gainDb = -6.0f;
        check (rig.engine.putOnRing (rig.loops[1], c, true).isEmpty(), "a clip goes on a ring");
        auto* loop = rig.clip (1);
        check (loop != nullptr && loop->isLoop() && std::abs (loop->loop.length - 4.0) < 1.0e-9 && loop->loop.bars == 1, "cut a little short, it still loops over whole beats");
        rig.edit.clearSlot (*rig.loops[0], 0);
        const auto began = start (rig);
        rig.run (began + 96000 * 3);
        const float half = Decibels::decibelsToGain (-6.0f);
        const float worst = worstError (rig.out, began + 96000 + 400, began + 96000 + 90000, [&] (int64 x) { return half * 0.2f * loopNoise (x - began - 96000 + 24000); });
        check (worst < 1.0e-4f, "and it plays the clip's audio (" + String (worst, 6) + ")");
        check (rig.engine.putOnRing (rig.loops[2], *loop, false).isEmpty() && rig.clip (2)->layers[0].uid != loop->layers[0].uid, "a loop goes on another ring as its own");
        rig.run (rig.wall + 120000);
        check (rig.state (2) == State::playing, "with the song playing it comes in by itself");
        Clip m;
        m.kind = ClipKind::midi;
        check (rig.engine.putOnRing (rig.loops[2], m, true).contains ("MIDI") && rig.engine.putOnRing (t, c, true).isNotEmpty(), "MIDI doesn't, and only rings take one");
        String why;
        c.warp = true;
        c.sourceBpm = 100.0;
        const auto warped = rig.edit.loopFrom (c, true, 192960, 48000.0, why);
        check (warped.has_value() && std::abs (warped->layers[0].bpm - 100.0) < 1.0e-9 && std::abs (warped->loop.length - 4.0) < 1.0e-9, "one that follows the tempo goes on following it");
        c.warp = false;
        for (int i = 0; i < 4 && rig.clip (1) != nullptr; ++i)
            rig.edit.undo();
        check (rig.clip (1) == nullptr, "undo empties the ring again");
    }
}

/** The whole looper. `only`: one part of it. */
void looperTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir, const String& only = {})
{
    auto want = [&] (const char* part) { return only.isEmpty() || only == part; };
    if (want ("close"))   looperSpike (host, pool, props, dir);
    if (want ("button"))  looperButtonTests (host, pool, props, dir);
    if (want ("timing"))  looperTimingTests (host, pool, props, dir);
    if (want ("threads")) looperThreadTests (host, pool, props, dir);
    if (want ("long"))    looperLongTests (host, pool, props, dir);
    if (want ("view"))    looperViewTests (host, pool, props, dir);
    if (want ("song"))    looperSongTests (host, pool, props, dir);
    if (want ("effects")) looperEffectsTests (host, pool, props, dir);
    if (want ("into"))    looperIntoSongTests (host, pool, props, dir);
}
} // namespace
