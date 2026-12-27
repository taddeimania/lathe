#include "Stretch.h"

// ThirdParty/signalsmith is a SYSTEM include folder, so its own warnings stay quiet on clang
// and gcc; MSVC is told the same here.
#if JUCE_MSVC
 #pragma warning (push, 0)
#endif
#include <signalsmith-stretch.h>
#if JUCE_MSVC
 #pragma warning (pop)
#endif

namespace lathe
{
namespace stretch
{
namespace
{
    // Bump when the render changes, so old cache files aren't used.
    constexpr int kRenderVersion = 1;
    constexpr int kAlongVersion = 1;   // ...and for renders along a change of tempo
    // A fixed seed: the same settings always render the same audio (the stretcher randomises
    // phases a little), so a join or a conversion matches what the engine plays.
    constexpr long kSeed = 0x1a7e;

    CriticalSection dirLock;
    File customDir;

    File defaultCacheDirectory()
    {
       #if JUCE_MAC
        return File::getSpecialLocation (File::userHomeDirectory).getChildFile ("Library/Caches/Lathe/Stretched Audio");
       #elif JUCE_WINDOWS
        return File::getSpecialLocation (File::windowsLocalAppData).getChildFile ("Lathe/Stretched Audio");
       #else
        const auto xdg = SystemStats::getEnvironmentVariable ("XDG_CACHE_HOME", {});
        const auto base = xdg.isNotEmpty() && File::isAbsolutePath (xdg) ? File (xdg) : File::getSpecialLocation (File::userHomeDirectory).getChildFile (".cache");
        return base.getChildFile ("Lathe/Stretched Audio");
       #endif
    }

    /** How long a render along a tempo is: a little past the clip's end, so rounding never cuts it. */
    int64 alongLength (const ClipRender& r, double sampleRate)
    {
        return (int64) std::llround (r.song.atRate (sampleRate).positionAt (r.beats)) + 64;
    }

    using Stretcher = signalsmith::stretch::SignalsmithStretch<float>;

    /** Reads `count` samples of the input (zeros past its end) into chans, from `pos`. */
    struct Input
    {
        AudioFormatReader* reader = nullptr;
        const AudioBuffer<float>* buffer = nullptr;
        int64 length = 0;
        int channels = 1;

        void read (AudioBuffer<float>& into, int64 pos, int count) const
        {
            into.clear (0, count);
            if (pos < 0)   // before the file starts: silence, then its start
            {
                const auto before = (int) jmin ((int64) count, -pos);
                if (before < count)
                {
                    AudioBuffer<float> rest (into.getArrayOfWritePointers(), into.getNumChannels(), before, count - before);
                    read (rest, 0, count - before);
                }
                return;
            }
            const auto n = (int) jlimit ((int64) 0, (int64) count, length - pos);
            if (n <= 0)
                return;
            if (reader != nullptr)
                reader->read (&into, 0, n, pos, true, channels > 1);
            else
                for (int ch = 0; ch < channels; ++ch)
                    into.copyFrom (ch, 0, *buffer, jmin (ch, buffer->getNumChannels() - 1), (int) pos, n);
        }
    };

    /** The streaming version of SignalsmithStretch::exact(): primes the stretcher with the
        start of the input so the output lines up with it from the first sample, runs the rest
        through a chunk at a time, then flushes out the tail. `write` gets each piece of output. */
    bool run (const Input& in, double sampleRate, double ratio, double semitones,
              const std::function<bool (const AudioBuffer<float>&, int)>& write,
              const std::function<bool (double)>& progress)
    {
        const int channels = in.channels;
        const int64 outLength = (int64) std::llround ((double) in.length * ratio);
        if (outLength <= 0)
            return true;

        Stretcher st (kSeed);
        st.presetDefault (channels, (float) sampleRate);
        st.setTransposeSemitones ((float) semitones);

        const double rate = 1.0 / ratio;   // input samples per output sample
        const int seekLength = st.outputSeekLength ((float) rate);
        // Short input: pretend it's long enough (the rest is silence), and trim the output.
        const int64 inLength = jmax (in.length, (int64) seekLength + 1);
        const int64 paddedOut = jmax (outLength, (int64) std::llround ((double) inLength * ratio));

        constexpr int chunk = 1 << 15;
        AudioBuffer<float> input (channels, jmax (chunk, seekLength));
        AudioBuffer<float> output (channels, (int) std::ceil (chunk * ratio) + 16);
        int64 written = 0;

        auto emit = [&] (int count) -> bool
        {
            const auto n = (int) jmin ((int64) count, outLength - written);
            if (n > 0 && ! write (output, n))
                return false;
            written += jmax (0, n);
            return true;
        };

        in.read (input, 0, seekLength);
        st.outputSeek (input.getArrayOfWritePointers(), seekLength);

        const int64 processIn = inLength - seekLength;
        const int64 processOut = paddedOut - (int64) std::llround (seekLength / rate);
        int64 inDone = 0, outDone = 0;
        while (inDone < processIn)
        {
            const auto n = (int) jmin ((int64) chunk, processIn - inDone);
            const int64 outTarget = processOut * (inDone + n) / jmax ((int64) 1, processIn);
            const auto m = (int) jmax ((int64) 0, outTarget - outDone);
            if (output.getNumSamples() < m)
                output.setSize (channels, m, false, false, true);
            in.read (input, seekLength + inDone, n);
            st.process (input.getArrayOfWritePointers(), n, output.getArrayOfWritePointers(), m);
            if (! emit (m))
                return false;
            inDone += n;
            outDone += m;
            if (progress && ! progress (0.98 * (double) inDone / (double) processIn))
                return false;
        }

        const auto tail = (int) jmax ((int64) 0, paddedOut - outDone);
        if (output.getNumSamples() < tail)
            output.setSize (channels, tail, false, false, true);
        st.flush (output.getArrayOfWritePointers(), tail, (float) rate);
        return emit (tail) && (! progress || progress (1.0));
    }

    /** Along a change of tempo: only the part the clip plays. The input goes in in small pieces,
        and each asks for output up to where the song has got to by then, less the stretcher's own
        delay, so its beats stay on the song's (within a millisecond, a jump included). It starts
        with what comes before the clip in the file, so it's settled by the clip's first sample. */
    bool runAlong (const Input& in, double sampleRate, const ClipRender& r,
                   const std::function<bool (const AudioBuffer<float>&, int, int)>& write,   // from, count
                   const std::function<bool (double)>& progress)
    {
        const auto song = r.song.atRate (sampleRate), file = r.file.atRate (sampleRate);
        const int64 outLength = alongLength (r, sampleRate);

        Stretcher st (kSeed);
        st.presetDefault (in.channels, (float) sampleRate);
        st.setTransposeSemitones ((float) r.semitones);

        // When (in output samples) the song gets to a place in the file, counted from the clip's start.
        auto outputAt = [&] (double source) { return song.positionAt (file.beatAt (source)); };
        const double ratio = file.bpmAt (0.0) / song.bpmAt (0.0);
        const int64 lead = st.inputLatency() + (int64) std::ceil ((st.outputLatency() + st.blockSamples()) / ratio);

        constexpr int piece = 480;
        AudioBuffer<float> input (in.channels, piece);
        AudioBuffer<float> output (in.channels, (int) (piece * Clip::kMaxStretch) + 16);
        int64 fed = -lead;
        auto producedBy = [&] (int64 upTo) { return (int64) std::llround (outputAt ((double) (upTo - st.inputLatency())) - st.outputLatency()); };
        int64 produced = producedBy (fed);
        int sinceProgress = 0;
        while (produced < outLength)
        {
            in.read (input, r.from + fed, piece);
            fed += piece;
            const auto m = (int) jmax ((int64) 0, producedBy (fed) - produced);
            if (output.getNumSamples() < m)
                output.setSize (in.channels, m, false, false, true);
            st.process (input.getArrayOfWritePointers(), piece, output.getArrayOfWritePointers(), m);
            const auto skip = (int) jlimit ((int64) 0, (int64) m, -produced);
            const auto keep = (int) jmin ((int64) (m - skip), outLength - jmax ((int64) 0, produced));
            if (keep > 0 && ! write (output, skip, keep))
                return false;
            produced += m;
            if (++sinceProgress >= 64)
            {
                sinceProgress = 0;
                if (progress && ! progress (0.98 * jlimit (0.0, 1.0, (double) produced / (double) outLength)))
                    return false;
            }
        }
        return ! progress || progress (1.0);
    }

    String keyFor (const File& source, double ratio, double semitones)
    {
        return source.getFullPathName() + "|" + String (source.getSize()) + "|" + String (source.getLastModificationTime().toMilliseconds())
             + "|" + String (ratio, 9) + "|" + String (semitones, 4) + "|" + String (kRenderVersion);
    }
} // namespace

File getCacheDirectory()
{
    const ScopedLock sl (dirLock);
    return customDir != File() ? customDir : defaultCacheDirectory();
}

void setCacheDirectory (const File& dir)
{
    const ScopedLock sl (dirLock);
    customDir = dir;
}

void pruneCache (int64 maxBytes)
{
    auto files = getCacheDirectory().findChildFiles (File::findFiles, false, "*.wav");
    int64 total = 0;
    for (auto& f : files)
        total += f.getSize();
    if (total <= maxBytes)
        return;
    std::sort (files.begin(), files.end(), [] (const File& a, const File& b) { return a.getLastAccessTime() < b.getLastAccessTime(); });
    for (auto& f : files)
    {
        if (total <= maxBytes)
            break;
        const auto size = f.getSize();
        if (f.deleteFile())   // one that's playing can't go on Windows: it stays
            total -= size;
    }
}

File cacheFileFor (const File& source, double ratio, double semitones)
{
    const auto hash = String::toHexString (keyFor (source, ratio, semitones).hashCode64()).paddedLeft ('0', 16);
    return getCacheDirectory().getChildFile (File::createLegalFileName (source.getFileNameWithoutExtension()).substring (0, 40) + " " + hash + ".wav");
}

ClipRender renderFor (const Clip& c, const TempoMap& song)
{
    ClipRender r;
    r.source = c.file;
    r.semitones = c.pitchShift();
    if (c.isWarped() && ! song.isSteady (c.start, c.end()))
    {
        r.follows = true;
        r.song = song.part (c.start, c.end());
        r.file = c.fileMap (r.song);
        r.beats = c.length;
        r.from = c.sourceOffset;
        // The limits can hold it to one stretch all along, but where it's at the limit doesn't matter:
        // it's rendered along the tempo either way.
        return r;
    }
    r.ratio = c.stretchRatio (song.bpmAt (c.start));
    r.offset = r.needed() ? (int64) std::llround ((double) c.sourceOffset * r.ratio) : c.sourceOffset;
    return r;
}

File cacheFileFor (const ClipRender& r)
{
    if (! r.follows)
        return cacheFileFor (r.source, r.ratio, r.semitones);
    // Everything the audio depends on: the part of the file, and the tempo under it.
    String key = keyFor (r.source, 1.0, r.semitones);
    key << "|along " << kAlongVersion << "|" << r.from << "|" << String (r.beats, 9);
    for (auto* map : { &r.song, &r.file })
        for (auto& l : map->lines())
            key << "|" << String (l.beat, 9) << " " << String (l.from, 6) << " " << String (l.to, 6);
    const auto hash = String::toHexString (key.hashCode64()).paddedLeft ('0', 16);
    return getCacheDirectory().getChildFile (File::createLegalFileName (r.source.getFileNameWithoutExtension()).substring (0, 40) + " " + hash + ".wav");
}

Result renderFile (AudioFormatReader& reader, double ratio, double semitones, const File& dest,
                   const std::function<bool (double)>& progress)
{
    ClipRender r;
    r.ratio = jlimit (Clip::kMinStretch, Clip::kMaxStretch, ratio);
    r.semitones = semitones;
    return renderFile (reader, r, dest, progress);
}

Result renderFile (AudioFormatReader& reader, const ClipRender& r, const File& dest, const std::function<bool (double)>& progress)
{
    Input in;
    in.reader = &reader;
    in.length = reader.lengthInSamples;
    in.channels = (int) jlimit (1u, 2u, reader.numChannels);

    dest.getParentDirectory().createDirectory();
    const auto temp = dest.getSiblingFile (dest.getFileNameWithoutExtension() + " " + String::toHexString (Random::getSystemRandom().nextInt()) + ".part");
    std::unique_ptr<AudioFormatWriter> writer;
    {
        std::unique_ptr<OutputStream> stream (temp.createOutputStream());
        WavAudioFormat wav;
        if (stream != nullptr)
            writer = wav.createWriterFor (stream, AudioFormatWriterOptions()
                                                      .withSampleRate (reader.sampleRate)
                                                      .withNumChannels (in.channels)
                                                      .withBitsPerSample (32)
                                                      .withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint));
    }
    if (writer == nullptr)
    {
        temp.deleteFile();
        return Result::fail ("Couldn't write to " + dest.getParentDirectory().getFullPathName() + ".");
    }

    bool full = false;
    auto save = [&] (const AudioBuffer<float>& b, int from, int n)
    {
        if (writer->writeFromAudioSampleBuffer (b, from, n))
            return true;
        full = true;
        return false;
    };
    const bool ok = r.follows ? runAlong (in, reader.sampleRate, r, save, progress)
                              : run (in, reader.sampleRate, r.ratio, r.semitones, [&] (const AudioBuffer<float>& b, int n) { return save (b, 0, n); }, progress);
    writer.reset();
    if (! ok)
    {
        temp.deleteFile();
        return Result::fail (full ? "Couldn't write the stretched audio (is the disk full?)" : "Cancelled.");
    }
    if (dest.existsAsFile())   // another render of the same got there first: theirs is the same
    {
        temp.deleteFile();
        return Result::ok();
    }
    if (! temp.moveFileTo (dest))
    {
        temp.deleteFile();
        return dest.existsAsFile() ? Result::ok() : Result::fail ("Couldn't save the stretched audio.");
    }
    return Result::ok();
}

void renderBuffer (const AudioBuffer<float>& source, double sampleRate, double ratio, double semitones, AudioBuffer<float>& out)
{
    ratio = jlimit (Clip::kMinStretch, Clip::kMaxStretch, ratio);
    Input in;
    in.buffer = &source;
    in.length = source.getNumSamples();
    in.channels = jlimit (1, 2, source.getNumChannels());
    out.setSize (in.channels, (int) std::llround (in.length * ratio));
    out.clear();
    int at = 0;
    run (in, sampleRate, ratio, semitones,
         [&] (const AudioBuffer<float>& b, int n)
         {
             for (int ch = 0; ch < in.channels; ++ch)
                 out.copyFrom (ch, at, b, ch, 0, n);
             at += n;
             return true;
         },
         {});
}

void renderAlong (const AudioBuffer<float>& source, double sampleRate, const ClipRender& r, AudioBuffer<float>& out)
{
    Input in;
    in.buffer = &source;
    in.length = source.getNumSamples();
    in.channels = jlimit (1, 2, source.getNumChannels());
    out.setSize (in.channels, (int) alongLength (r, sampleRate));
    out.clear();
    int at = 0;
    runAlong (in, sampleRate, r,
              [&] (const AudioBuffer<float>& b, int from, int n)
              {
                  for (int ch = 0; ch < in.channels; ++ch)
                      out.copyFrom (ch, at, b, ch, from, n);
                  at += n;
                  return true;
              },
              {});
}

File ensureRendered (const ClipRender& r, AudioFormatManager& formats, String& error, const std::function<bool (double)>& progress)
{
    const auto dest = cacheFileFor (r);
    if (dest.existsAsFile())
    {
        dest.setLastAccessTime (Time::getCurrentTime());
        return dest;
    }
    std::unique_ptr<AudioFormatReader> reader (formats.createReaderFor (r.source));
    if (reader == nullptr)
    {
        error = "Couldn't read " + r.source.getFileName() + ".";
        return {};
    }
    const auto done = renderFile (*reader, r, dest, progress);
    if (done.failed())
    {
        error = done.getErrorMessage();
        return {};
    }
    return dest;
}

//==============================================================================
double detectTempo (AudioFormatReader& reader, int64 start, int64 length)
{
    const double sr = reader.sampleRate;
    start = jlimit ((int64) 0, reader.lengthInSamples, start);
    length = jmin (length, reader.lengthInSamples - start, (int64) (sr * 600.0));   // ten minutes is plenty
    if (sr <= 0.0 || length < (int64) (sr * 4.0))
        return 0.0;

    // 1. How sharply the sound gets louder, every `hop` samples: the rise in level of the lows
    //    (kicks), the highs (hats, claps) and the whole, half-wave rectified.
    const int hop = jmax (64, roundToInt (sr / 187.5));   // about 5.3 ms
    const double fps = sr / hop;
    const auto frames = (int) (length / hop);
    std::vector<float> env ((size_t) frames, 0.0f);

    const float lowCoef = (float) std::exp (-2.0 * MathConstants<double>::pi * 150.0 / sr);
    const float highCoef = (float) std::exp (-2.0 * MathConstants<double>::pi * 2500.0 / sr);
    float lp = 0.0f, hpState = 0.0f;
    float prevLow = 0.0f, prevHigh = 0.0f, prevAll = 0.0f;

    const int channels = (int) jlimit (1u, 2u, reader.numChannels);
    constexpr int block = 1 << 16;
    AudioBuffer<float> buf (channels, block);
    int frame = 0;
    double eLow = 0.0, eHigh = 0.0, eAll = 0.0;
    int inFrame = 0;
    for (int64 pos = 0; pos < length && frame < frames; pos += block)
    {
        const auto n = (int) jmin ((int64) block, length - pos);
        reader.read (&buf, 0, n, start + pos, true, channels > 1);
        const float* l = buf.getReadPointer (0);
        const float* r = buf.getReadPointer (channels - 1);
        for (int i = 0; i < n && frame < frames; ++i)
        {
            const float x = 0.5f * (l[i] + r[i]);
            lp = x + lowCoef * (lp - x);
            hpState = x + highCoef * (hpState - x);
            const float hi = x - hpState;
            eLow += (double) lp * lp;
            eHigh += (double) hi * hi;
            eAll += (double) x * x;
            if (++inFrame == hop)
            {
                auto level = [] (double e) { return (float) std::log10 (1.0e-9 + e); };
                const float a = level (eLow), b = level (eHigh), c = level (eAll);
                env[(size_t) frame] = frame == 0 ? 0.0f : jmax (0.0f, a - prevLow) + jmax (0.0f, b - prevHigh) + 0.5f * jmax (0.0f, c - prevAll);
                prevLow = a; prevHigh = b; prevAll = c;
                eLow = eHigh = eAll = 0.0;
                inFrame = 0;
                ++frame;
            }
        }
    }

    // Take away the local average (about half a second), so only the peaks count.
    {
        const int w = jmax (1, roundToInt (fps * 0.25));
        std::vector<double> sum ((size_t) frames + 1, 0.0);
        for (int i = 0; i < frames; ++i)
            sum[(size_t) i + 1] = sum[(size_t) i] + env[(size_t) i];
        std::vector<float> out ((size_t) frames);
        for (int i = 0; i < frames; ++i)
        {
            const int a = jmax (0, i - w), b = jmin (frames, i + w + 1);
            out[(size_t) i] = jmax (0.0f, env[(size_t) i] - (float) ((sum[(size_t) b] - sum[(size_t) a]) / (b - a)));
        }
        env = std::move (out);
    }
    double energy = 0.0;
    for (auto v : env)
        energy += v;
    if (energy < 1.0e-6)
        return 0.0;

    // 2. How well a tempo fits: fold the envelope onto one beat (phase bins) and see how much of
    //    it piles up in one place. A tempo that's slightly off smears the pile over the song.
    constexpr int bins = 96;
    auto fit = [&] (double bpm)
    {
        const double period = fps * 60.0 / bpm;   // frames per beat
        std::array<double, bins> hist {};
        const double step = bins / period;
        double ph = 0.0;
        for (int i = 0; i < frames; ++i)
        {
            hist[(size_t) jlimit (0, bins - 1, (int) ph)] += env[(size_t) i];
            ph += step;
            if (ph >= bins)
                ph -= bins;
        }
        double best = 0.0;
        for (int b = 0; b < bins; ++b)   // three neighbouring bins: about a 3% wide window
            best = jmax (best, hist[(size_t) ((b + bins - 1) % bins)] + hist[(size_t) b] + hist[(size_t) ((b + 1) % bins)]);
        return best / energy;
    };

    double best = 0.0, bestFit = -1.0;
    for (double bpm = 60.0; bpm <= 200.0; bpm += 0.25)
        if (const double f = fit (bpm); f > bestFit)
        {
            bestFit = f;
            best = bpm;
        }

    // Octaves: twice as fast fits about as well (every beat, not every other) when the beat is
    // really the faster one; prefer it then, and the slower one only when it clearly fits better.
    auto refine = [&] (double around, double span, double step)
    {
        double b = around, f = fit (around);
        for (double x = around - span; x <= around + span; x += step)
            if (const double g = fit (x); g > f)
            {
                f = g;
                b = x;
            }
        return std::make_pair (b, f);
    };
    for (int i = 0; i < 2; ++i)
    {
        if (best * 2.0 <= 200.0)
            if (const auto [b, f] = refine (best * 2.0, 0.5, 0.05); f >= bestFit * 0.85)
            {
                best = b;
                bestFit = f;
            }
    }

    // 3. Home in to a hundredth of a beat per minute.
    auto [b1, f1] = refine (best, 0.3, 0.02);
    auto [b2, f2] = refine (b1, 0.03, 0.002);
    best = b2;
    bestFit = f2;

    // Most dance music is at a whole tempo: take it if it fits as well.
    const double whole = std::round (best);
    if (std::abs (whole - best) < 0.1 && fit (whole) >= bestFit * 0.97)
        return whole;
    return std::round (best * 100.0) / 100.0;
}
double detectClipTempo (const Edit& edit, const Clip& clip, AudioFormatManager& formats)
{
    if (clip.kind != ClipKind::audio)
        return 0.0;
    std::unique_ptr<AudioFormatReader> reader (formats.createReaderFor (clip.file));
    if (reader == nullptr)
        return 0.0;
    int64 from = jlimit ((int64) 0, reader->lengthInSamples, clip.sourceOffset);
    int64 length = jmin (reader->lengthInSamples - from, (int64) std::llround (edit.isSlotClip (clip) ? clip.length * edit.slotSamplesPerBeat (clip, reader->sampleRate)
                                                                                                                         : edit.clipMap (clip, reader->sampleRate).samplesBetween (clip.start, clip.end())));
    if (length < (int64) (reader->sampleRate * 8.0))
    {
        from = 0;
        length = reader->lengthInSamples;
    }
    return detectTempo (*reader, from, length);
}

String renderState (const Edit& edit, const Clip& clip, StretchCache& cache)
{
    const bool slot = edit.isSlotClip (clip);
    const auto song = edit.tempoMap();
    if (slot && ! song.isConstant() && clip.isWarped())
        return {};   // stretched as it plays (LiveStretch.h)
    const auto r = renderFor (clip, slot && ! song.isConstant() ? TempoMap (edit.tempo, edit.sampleRate) : song);
    if (! r.needed())
        return {};
    auto s = cache.get (r);
    if (s == nullptr)
        return clip.file.existsAsFile() ? String() : String ("failed: the file is missing");
    switch (s->state.load (std::memory_order_acquire))
    {
        case StretchedAudio::ready:  return "ready";
        case StretchedAudio::failed: return "failed: " + s->error;
        default:                     return "rendering " + String (roundToInt (s->progress.load() * 100.0f)) + "%";
    }
}
} // namespace stretch

//==============================================================================
StretchCache::StretchCache()
    : threads (ThreadPoolOptions().withThreadName ("Lathe stretch")
                                  .withNumberOfThreads (jlimit (1, 4, SystemStats::getNumCpus() / 2)))
{
}

StretchCache::~StretchCache()
{
    alive->store (false);
    threads.removeAllJobs (true, 10000);
}

std::shared_ptr<StretchedAudio> StretchCache::get (const File& source, double ratio, double semitones)
{
    stretch::ClipRender r;
    r.source = source;
    r.ratio = jlimit (Clip::kMinStretch, Clip::kMaxStretch, ratio);
    r.semitones = semitones;
    return get (r);
}

std::shared_ptr<StretchedAudio> StretchCache::get (const stretch::ClipRender& r)
{
    if (! r.needed() || ! r.source.existsAsFile())
        return {};

    const auto file = stretch::cacheFileFor (r);
    const auto key = file.getFullPathName();
    {
        const ScopedLock sl (lock);
        if (auto it = entries.find (key); it != entries.end())
            return it->second;
    }

    auto s = std::make_shared<StretchedAudio>();
    s->render = r;
    s->source = r.source;
    s->file = file;

    auto map = [] (const File& f) -> std::shared_ptr<AudioFileSource>
    {
        WavAudioFormat wav;
        std::unique_ptr<MemoryMappedAudioFormatReader> reader (wav.createMemoryMappedReader (f));
        if (reader == nullptr || ! reader->mapEntireFile() || reader->getMappedSection().isEmpty())
            return {};
        auto src = std::make_shared<AudioFileSource>();
        src->file = f;
        src->lengthInSamples = reader->lengthInSamples;
        src->numChannels = (int) reader->numChannels;
        src->sampleRate = reader->sampleRate;
        src->reader = std::move (reader);
        return src;
    };

    bool startIt = false;
    {
        const ScopedLock sl (lock);
        if (auto it = entries.find (key); it != entries.end())
            return it->second;
        if (file.existsAsFile())
            if (auto mapped = map (file))
            {
                file.setLastAccessTime (Time::getCurrentTime());
                s->audio = mapped;
                s->progress = 1.0f;
                s->state.store (StretchedAudio::ready, std::memory_order_release);
            }
        startIt = ! s->isReady();
        entries[key] = s;
    }
    if (startIt)
        start (s);
    return s;
}

void StretchCache::start (const std::shared_ptr<StretchedAudio>& s)
{
    std::weak_ptr<StretchedAudio> weak = s;
    auto alivePtr = alive;
    auto* self = this;
    threads.addJob ([weak, alivePtr, self]
    {
        auto job = weak.lock();
        if (job == nullptr || ! alivePtr->load())
            return;
        const auto source = job->source, file = job->file;
        const auto render = job->render;
        job.reset();   // don't keep it alive: once nothing wants it, the render stops

        AudioFormatManager formats;
        formats.registerBasicFormats();
        String error;
        std::unique_ptr<AudioFormatReader> reader (formats.createReaderFor (source));
        Result r = reader != nullptr ? Result::ok() : Result::fail ("Couldn't read " + source.getFileName() + ".");
        if (r.wasOk())
            r = stretch::renderFile (*reader, render, file, [&weak, &alivePtr, self] (double p)
            {
                if (! alivePtr->load())
                    return false;
                if (auto j = weak.lock())
                {
                    j->progress.store ((float) p);
                    self->sendChangeMessage();   // the arrangement's "Stretching 40%" (coalesced)
                    return true;
                }
                return false;
            });
        reader.reset();

        job = weak.lock();
        if (job == nullptr || ! alivePtr->load())
            return;
        if (r.wasOk())
        {
            WavAudioFormat wav;
            std::unique_ptr<MemoryMappedAudioFormatReader> mapped (wav.createMemoryMappedReader (file));
            if (mapped != nullptr && mapped->mapEntireFile() && ! mapped->getMappedSection().isEmpty())
            {
                auto src = std::make_shared<AudioFileSource>();
                src->file = file;
                src->lengthInSamples = mapped->lengthInSamples;
                src->numChannels = (int) mapped->numChannels;
                src->sampleRate = mapped->sampleRate;
                src->reader = std::move (mapped);
                job->audio = src;
                job->progress.store (1.0f);
                job->state.store (StretchedAudio::ready, std::memory_order_release);
            }
            else
                r = Result::fail ("Couldn't open the stretched audio.");
        }
        if (r.failed())
        {
            job->error = r.getErrorMessage();
            job->state.store (StretchedAudio::failed, std::memory_order_release);
        }
        self->sendChangeMessage();
    });
}

void StretchCache::purgeUnused()
{
    std::vector<std::shared_ptr<StretchedAudio>> dropped;   // released outside the lock
    const ScopedLock sl (lock);
    for (auto it = entries.begin(); it != entries.end();)
    {
        if (it->second.use_count() == 1)
        {
            dropped.push_back (std::move (it->second));
            it = entries.erase (it);
        }
        else
            ++it;
    }
}

bool StretchCache::waitFor (const std::vector<std::shared_ptr<StretchedAudio>>& list, const std::function<bool (double)>& progress, String& error)
{
    for (;;)
    {
        double done = 0.0;
        int busy = 0;
        for (auto& s : list)
        {
            if (s == nullptr)
            {
                done += 1.0;
                continue;
            }
            const auto state = s->state.load (std::memory_order_acquire);
            if (state == StretchedAudio::failed)
            {
                error = s->error.isNotEmpty() ? s->error : "Couldn't stretch " + s->source.getFileName() + ".";
                return false;
            }
            if (state == StretchedAudio::rendering)
                ++busy;
            done += state == StretchedAudio::ready ? 1.0 : (double) s->progress.load();
        }
        if (busy == 0)
            return true;
        if (progress && ! progress (done / (double) jmax ((size_t) 1, list.size())))
        {
            error = "Cancelled.";
            return false;
        }
        Thread::sleep (15);
    }
}

int StretchCache::numRendering() const
{
    const ScopedLock sl (lock);
    int n = 0;
    for (auto& [k, s] : entries)
        if (s->isRendering())
            ++n;
    return n;
}
} // namespace lathe
