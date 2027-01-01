#pragma once

// The looper's tests (docs/looper.md), with EngineTests.cpp's helpers. LatheTests --looper runs just these.

#include "Engine/Looper.h"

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
        go (150);
        tap (ring);
        good = good && until ([&] { return rig.clip (ring)->layers.size() > before; });
        rig.engine.loopAction (rig.loops[(size_t) ring]->id, loops::Action::undo);
        good = good && until ([&] { return rig.clip (ring)->layers.back().undone; });
        rig.engine.loopAction (rig.loops[(size_t) ring]->id, loops::Action::redo);
        good = good && until ([&] { return ! rig.clip (ring)->layers.back().undone; });
    }
    rig.engine.changeTempo (0.0, 126.0);
    good = good && until ([&] { return ! rig.engine.isTempoWaiting() && rig.edit.tempo == 126.0; });
    tap (0);
    go (20);
    rig.engine.stop();
    good = good && until ([&] { return ! rig.engine.getLoopStatus (rig.loops[0]->id).busy; });
    stop = true;
    audio.join();
    check (good && rig.clip (0) != nullptr && rig.clip (1) != nullptr, "two rings recorded, layered, undone and retimed while the audio runs on its own thread");
}

/** The whole looper. `only`: one part of it (they can run side by side). */
void looperTests (PluginHost& host, AudioPool& pool, PropertiesFile& props, const File& dir, const String& only = {})
{
    auto want = [&] (const char* part) { return only.isEmpty() || only == part; };
    if (want ("close"))   looperSpike (host, pool, props, dir);
    if (want ("button"))  looperButtonTests (host, pool, props, dir);
    if (want ("timing"))  looperTimingTests (host, pool, props, dir);
    if (want ("threads")) looperThreadTests (host, pool, props, dir);
    if (want ("long"))    looperLongTests (host, pool, props, dir);
    if (want ("song"))    looperSongTests (host, pool, props, dir);
}
} // namespace
