#include "Looper.h"

namespace lathe::loops
{
namespace
{
    constexpr double kHoldSeconds = 0.55, kDoubleSeconds = 0.3;   // as the prototype
    constexpr double kLateBeats = 0.5;          // a tap this late still counts as on time
    constexpr double kSoundRunUp = 0.008;       // kept before the sound that started a recording
    constexpr float kNothing = 0.0005f;         // a recording that never gets this loud (-66 dB) isn't kept
    constexpr float kSunk = 0.0005f;            // a layer that has sunk this far under the others is silent
    constexpr int kGainRamp = 256;              // samples from silent to full, for undo and mute
    constexpr int kLaunchFade = 64;
    constexpr double kQueueSeconds = 4.0, kInputSeconds = 4.0;
}

int seamFade (double sampleRate, double loopLength) noexcept
{
    return jmax (1, (int) jmin (0.005 * sampleRate, loopLength / 8.0));
}

//==============================================================================
ChunkStore::~ChunkStore()
{
    while (auto* c = take())
        delete c;
}

void ChunkStore::fill (int wanted)
{
    for (int missing = jmin (wanted, kMost) - fifo.getNumReady(); missing > 0; --missing)
    {
        auto* made = new Chunk();
        const auto scope = fifo.write (1);
        if (scope.blockSize1 > 0)
            ready[(size_t) scope.startIndex1] = made;
        else if (scope.blockSize2 > 0)
            ready[(size_t) scope.startIndex2] = made;
        else
            delete made;
    }
}

Chunk* ChunkStore::take() noexcept
{
    const auto scope = fifo.read (1);
    return scope.blockSize1 > 0 ? ready[(size_t) scope.startIndex1] : scope.blockSize2 > 0 ? ready[(size_t) scope.startIndex2] : nullptr;
}

//==============================================================================
void Tape::clear()
{
    for (auto*& c : chunks)
    {
        delete c;
        c = nullptr;
    }
}

bool Tape::ensure (int64 from, int64 to, ChunkStore& store) noexcept
{
    bool all = true;
    for (auto c = jmax ((int64) 0, from) / Chunk::kSize; c * Chunk::kSize < to; ++c)
    {
        if (c >= (int64) chunks.size())
            return false;
        if (chunks[(size_t) c] == nullptr)
            chunks[(size_t) c] = store.take();
        all = all && chunks[(size_t) c] != nullptr;
    }
    return all;
}

float FadeWalk::keepAt (int64 at) noexcept
{
    const auto since = at - window.start;
    if (since < from || since >= to)
    {
        const auto round = (int64) std::floor ((double) since / length);
        from = (int64) std::ceil ((double) round * length);
        to = jmax (from + 1, (int64) std::ceil ((double) (round + 1) * length));
        now = round < 0 ? 0.0f : loopfade::amountIn (fades, round);
        before = round < 1 ? now : loopfade::amountIn (fades, round - 1);
    }
    float amount = now;
    if (since - from < window.fade)   // turned since the last time round: no step
        amount = before + (now - before) * (float) (since - from) / (float) window.fade;
    if (since >= window.length)       // and none where the layer ends
        amount *= window.gainAt (at);
    return 1.0f - amount;
}

void Tape::write (int64 at, const float* l, const float* r, int n, const float* keep) noexcept
{
    while (n > 0 && at >= 0 && at / Chunk::kSize < (int64) chunks.size())
    {
        const int in = (int) (at % Chunk::kSize), m = jmin (n, Chunk::kSize - in);
        if (auto* c = chunks[(size_t) (at / Chunk::kSize)])
        {
            if (keep != nullptr)
            {
                FloatVectorOperations::multiply (c->data[0] + in, keep, m);
                FloatVectorOperations::multiply (c->data[1] + in, keep, m);
            }
            FloatVectorOperations::add (c->data[0] + in, l, m);
            FloatVectorOperations::add (c->data[1] + in, r, m);
        }
        at += m; l += m; r += m; n -= m;
        if (keep != nullptr)
            keep += m;
    }
}

void Tape::read (int64 at, float* l, float* r, int n, float gain) const noexcept
{
    if (at < 0)
    {
        const int skip = (int) jmin ((int64) n, -at);
        at += skip; l += skip; r += skip; n -= skip;
    }
    while (n > 0 && at / Chunk::kSize < (int64) chunks.size())
    {
        const int in = (int) (at % Chunk::kSize), m = jmin (n, Chunk::kSize - in);
        if (const auto* c = chunks[(size_t) (at / Chunk::kSize)])
        {
            FloatVectorOperations::addWithMultiply (l, c->data[0] + in, gain, m);
            FloatVectorOperations::addWithMultiply (r, c->data[1] + in, gain, m);
        }
        at += m; l += m; r += m; n -= m;
    }
}

//==============================================================================
Take::Take (TimeSliceThread& t, double sampleRate)
    : thread (t), rate (sampleRate), fifo ((int) (sampleRate * kQueueSeconds) + 1)
{
    for (auto& q : queue)
        q.assign ((size_t) fifo.getTotalSize(), 0.0f);
    tape.chunks.assign ((size_t) ((int64) (sampleRate * (2.0 * kMaxSeconds + 10.0)) / Chunk::kSize + 2), nullptr);
    fades.reserve (2048);
    thread.addTimeSliceClient (this);
}

void Take::addFade (float amount) noexcept
{
    if (! fades.empty() && (exactlyEqual (fades.back().amount, amount) || fades.size() == fades.capacity()))
        ++fades.back().rounds;
    else
        fades.push_back ({ 1, amount });
}

Take::~Take()
{
    thread.removeTimeSliceClient (this);
}

void Take::push (const float* l, const float* r, int n) noexcept
{
    started.store (true, std::memory_order_release);
    if (overflow || fifo.getFreeSpace() < n)
    {
        overflow = true;   // the disk can't keep up: the file ends here, with what's in it in one piece
        return;
    }
    const auto scope = fifo.write (n);
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* in = ch == 0 ? l : r;
        if (scope.blockSize1 > 0) FloatVectorOperations::copy (queue[ch].data() + scope.startIndex1, in, scope.blockSize1);
        if (scope.blockSize2 > 0) FloatVectorOperations::copy (queue[ch].data() + scope.startIndex2, in + scope.blockSize1, scope.blockSize2);
    }
}

void Take::setTarget (const File& f, const String& n)
{
    const ScopedLock sl (fileLock);
    folder = f;
    name = n;
}

File Take::getFile() const
{
    const ScopedLock sl (fileLock);
    return file;
}

void Take::openFile()
{
    File into;
    String called;
    {
        const ScopedLock sl (fileLock);
        into = folder;
        called = name;
    }
    into.createDirectory();
    const auto f = into.getNonexistentChildFile (called, ".wav", false);
    std::unique_ptr<OutputStream> stream (f.createOutputStream());
    if (stream != nullptr)
    {
        // 32-bit float: what an input track's plug-ins make can go over full scale, and memory keeps it.
        WavAudioFormat wav;
        writer = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (channels).withBitsPerSample (32)
                                                  .withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint));
    }
    {
        const ScopedLock sl (fileLock);
        file = f;
    }
    if (writer == nullptr)
        failed.store (true, std::memory_order_release);
}

int Take::useTimeSlice()
{
    if (closed.load (std::memory_order_relaxed))
        return 500;
    const bool last = ended.load (std::memory_order_acquire);
    if (! started.load (std::memory_order_acquire) && ! last)
        return 15;
    if (writer == nullptr && ! failed && started)
        openFile();

    auto put = [this] (const float* const* data, int n)
    {
        if (writer == nullptr || failed)
            return;
        if ((room >= 0 && written + n > room) || ! writer->writeFromFloatArrays (data, channels, n))
        {
            failed.store (true, std::memory_order_release);
            return;
        }
        written.fetch_add (n, std::memory_order_acq_rel);
    };
    if (padded < silence)
    {
        std::vector<float> none (8192, 0.0f);
        const float* data[2] = { none.data(), none.data() };
        for (; padded < silence && ! failed; padded += 8192)
            put (data, (int) jmin ((int64) 8192, silence - padded));
    }
    for (int ready = fifo.getNumReady(); ready > 0; ready = fifo.getNumReady())
    {
        const auto scope = fifo.read (jmin (ready, 1 << 15));
        const float* a[2] = { queue[0].data() + scope.startIndex1, queue[1].data() + scope.startIndex1 };
        const float* b[2] = { queue[0].data() + scope.startIndex2, queue[1].data() + scope.startIndex2 };
        if (scope.blockSize1 > 0) put (a, scope.blockSize1);
        if (scope.blockSize2 > 0) put (b, scope.blockSize2);
    }
    // The header is brought up to date every second, so a crash leaves a good file up to then.
    if (writer != nullptr && ! failed && written - flushedAt >= (int64) rate)
    {
        flushedAt = written;
        if (! writer->flush())
            failed = true;
    }
    if (last && overflow)
        failed.store (true, std::memory_order_release);
    if (last)   // (read before the queue: everything was in it)
    {
        writer.reset();
        closed.store (true, std::memory_order_release);
        return 500;
    }
    return 15;
}

void Take::discard()
{
    thread.removeTimeSliceClient (this);
    writer.reset();
    closed = true;
    const ScopedLock sl (fileLock);
    if (file != File())
        file.deleteFile();
}

//==============================================================================
Window foldWindow (double loopLength, int fade) noexcept
{
    const auto whole = Cycle { loopLength }.whole();
    return { jmin ((int64) 8192, whole), 0, whole - fade, fade };
}

File foldFileFor (const File& source, const Window& w, double loopLength, const std::vector<LoopFade>& fades)
{
    String sinking;
    if (loopfade::any (fades))
        for (auto& f : fades)
            sinking << "|" << f.rounds << "x" << String (f.amount, 4);
    const auto key = source.getFullPathName() + "|" + String (source.getSize()) + "|" + String (source.getLastModificationTime().toMilliseconds())
                     + "|" + String (w.offset) + "|" + String (w.start) + "|" + String (w.length) + "|" + String (w.fade) + "|" + String (loopLength, 6) + sinking;
    return stretch::getCacheDirectory().getChildFile ("loop-" + String::toHexString (key.hashCode64()) + ".wav");
}

Result renderFold (const File& source, const Window& w, double loopLength, const File& dest, const std::function<bool()>& stop,
                   const std::vector<LoopFade>& fades)
{
    const auto reader = MappedReader::open (source);
    if (reader == nullptr)
        return Result::fail ("Couldn't read " + source.getFileName() + ".");
    const Cycle cycle { loopLength };
    const int whole = (int) cycle.whole();
    AudioBuffer<float> sum (2, whole), piece (2, 1 << 16);
    sum.clear();
    // With Fade up, each round sinks under the next; the ones too far down to be heard aren't even read.
    const bool sinks = loopfade::any (fades);
    FadeWalk walk (fades, w, loopLength);
    std::vector<float> keep (sinks ? (size_t) piece.getNumSamples() : 0);
    int64 begin = w.first();
    if (sinks)
    {
        auto round = (int64) std::floor ((double) w.length / loopLength);
        for (double left = 1.0; round > 0 && left > 1.0e-5; --round)
            left *= 1.0 - (double) loopfade::amountIn (fades, round);
        if (round > 0)
            begin = w.start + (int64) std::floor ((double) round * loopLength);
    }
    for (int64 at = begin; at < w.last();)
    {
        if (stop && stop())
            return Result::fail ("Cancelled.");
        int64 pass = 0, within = 0;
        cycle.find (at, pass, within);
        const int n = (int) jmin ((int64) piece.getNumSamples(), (int64) whole - jmin ((int64) whole - 1, within), w.last() - at);
        const auto from = w.offset + at - w.start;
        piece.clear();
        if (from >= 0 && from < reader->lengthInSamples)
            reader->read (&piece, 0, (int) jmin ((int64) n, reader->lengthInSamples - from), from, true, true);
        const bool fades = at < w.start || at + n > w.start + w.length;
        for (int ch = 0; ch < 2; ++ch)
        {
            auto* p = piece.getWritePointer (jmin (ch, piece.getNumChannels() - 1));
            if (fades)
                for (int i = 0; i < n; ++i)
                    p[i] *= w.gainAt (at + i);
            if (sinks)
            {
                if (ch == 0)
                    for (int i = 0; i < n; ++i)
                        keep[(size_t) i] = walk.keepAt (at + i);
                FloatVectorOperations::multiply (sum.getWritePointer (ch, (int) jmin ((int64) whole - 1, within)), keep.data(), n);
            }
            sum.addFrom (ch, (int) jmin ((int64) whole - 1, within), p, n);
        }
        // (a pass a sample longer than the whole length keeps to it)
        at += jmax (1, jmin (n, (int) jmax ((int64) 1, cycle.lengthOf (pass) - within)));
    }

    // One pass, with the end of it before and the start of it after: what a crossfade and a
    // time-stretch need to go round.
    dest.getParentDirectory().createDirectory();
    const TemporaryFile temp (dest);
    {
        std::unique_ptr<OutputStream> stream (temp.getFile().createOutputStream());
        if (stream == nullptr)
            return Result::fail ("Couldn't write " + temp.getFile().getFullPathName() + ".");
        WavAudioFormat wav;
        auto writer = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (reader->sampleRate).withNumChannels (2).withBitsPerSample (32)
                                                       .withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint));
        const int margin = (int) foldWindow (loopLength, 1).offset;
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (sum, whole - margin, margin)
            || ! writer->writeFromAudioSampleBuffer (sum, 0, whole) || ! writer->writeFromAudioSampleBuffer (sum, 0, margin))
            return Result::fail ("The disk is full.");
    }
    return temp.overwriteTargetFileWithTemporary() ? Result::ok() : Result::fail ("Couldn't write " + dest.getFullPathName() + ".");
}

//==============================================================================
int64 LoopPlay::leadIn() const noexcept
{
    int64 lead = 0;
    for (auto& l : layers)
        if (! l.ring)
            lead = jmax (lead, -l.window.first());
    return half || reverse ? 0 : lead;
}

bool LoopPlay::isReady() const noexcept
{
    for (auto& l : layers)
        if (l.waiting || (l.stretched != nullptr && l.stretched->isRendering()))
            return false;
    return true;
}

int workSize (int n) noexcept   { return 2 * n + 32; }

namespace
{
    /** A stretch of one layer at its own speed, all within a pass. work: 2 channels. */
    void addStraight (const LayerPlay& layer, int64 passLength, int64 within, int n, float* l, float* r, float* const* work,
                      float gain, bool onlyLead) noexcept
    {
        if (layer.ring)
        {
            if (! onlyLead && layer.tape != nullptr)
                layer.tape->read (within, l, r, n, gain);
            return;
        }
        const auto* file = layer.tape == nullptr ? layer.file() : nullptr;
        if (layer.tape == nullptr && (file == nullptr || layer.waiting))
            return;
        const auto& w = layer.window;
        const Cycle cycle { layer.length };
        const auto first = w.first(), last = w.last();
        const auto from = (int64) std::floor ((double) (first - within - n) / layer.length);
        for (int64 pass = from; ; ++pass)
        {
            const int64 at = pass == -1 ? within - passLength : cycle.startOf (pass) + within;
            if (at >= last || (onlyLead && pass >= 0))
                break;
            const int64 a = jmax (at, first), b = jmin (at + n, last);
            if (b <= a)
                continue;
            const int dst = (int) (a - at), m = (int) (b - a);
            const int64 src = w.offset + a - w.start;
            const bool fades = a < w.start || b > w.start + w.length;
            if (layer.tape != nullptr && ! fades)
            {
                layer.tape->read (src, l + dst, r + dst, m, gain);
                continue;
            }
            float* tmp[2] = { work[0], work[1] };
            if (layer.tape != nullptr)
            {
                FloatVectorOperations::clear (tmp[0], m);
                FloatVectorOperations::clear (tmp[1], m);
                layer.tape->read (src, tmp[0], tmp[1], m);
            }
            else
            {
                const int skip = (int) jlimit ((int64) 0, (int64) m, -src), got = (int) jlimit ((int64) 0, (int64) m, file->lengthInSamples - src);
                FloatVectorOperations::clear (tmp[0], m);
                FloatVectorOperations::clear (tmp[1], m);
                if (got <= skip)
                    continue;
                float* into[2] = { tmp[0] + skip, tmp[1] + skip };
                const int channels = jmin (2, file->numChannels);
                file->reader->read (into, channels, src + skip, got - skip);
                if (channels == 1)
                    FloatVectorOperations::copy (into[1], into[0], got - skip);
            }
            if (fades)
                for (int i = 0; i < m; ++i)
                {
                    const float g = w.gainAt (a + i);
                    tmp[0][i] *= g;
                    tmp[1][i] *= g;
                }
            FloatVectorOperations::addWithMultiply (l + dst, tmp[0], gain, m);
            FloatVectorOperations::addWithMultiply (r + dst, tmp[1], gain, m);
        }
    }
}

void addLayer (const LayerPlay& layer, bool half, bool reverse, double loopLength, int64 passLength, int64 within, int n,
               float* l, float* r, float* const* work, float from, float to, bool onlyLead) noexcept
{
    if (n <= 0 || (from <= 0.0f && to <= 0.0f))
        return;
    const bool straight = half == layer.half && reverse == layer.reverse;
    if (straight && exactlyEqual (from, to))
    {
        addStraight (layer, passLength, within, n, l, r, work, from, onlyLead);
        return;
    }
    if (! straight && onlyLead)
        return;

    float* span[2] = { work[2], work[3] };
    float* made[2] = { work[2], work[3] };
    if (straight)
    {
        FloatVectorOperations::clear (span[0], n);
        FloatVectorOperations::clear (span[1], n);
        addStraight (layer, passLength, within, n, span[0], span[1], work, 1.0f, onlyLead);
    }
    else
    {
        // The loop goes round at another speed, or the other way, from how this was recorded.
        auto place = [&] (int64 q) -> double
        {
            double u = half ? (double) q * 0.5 : (double) q;
            if (reverse)
                u = loopLength - (half ? 0.5 : 1.0) - u;
            const double x = layer.half ? u * 2.0 : u;
            return layer.reverse ? layer.length - 1.0 - x : x;
        };
        const double x0 = place (within), step = place (within + 1) - x0, x1 = x0 + step * (n - 1);
        const auto low = (int64) std::floor (jmin (x0, x1)) - 4;
        const int count = (int) ((int64) std::ceil (jmax (x0, x1)) + 5 - low);
        if (count > workSize (n))
            return;
        FloatVectorOperations::clear (span[0], count);
        FloatVectorOperations::clear (span[1], count);
        const int64 whole = Cycle { layer.length }.whole();
        for (int done = 0; done < count;)
        {
            const int64 x = low + done, in = ((x % whole) + whole) % whole;
            const int m = (int) jmin ((int64) (count - done), whole - in);
            addStraight (layer, whole, in, m, span[0] + done, span[1] + done, work, 1.0f, false);
            done += m;
        }
        made[0] = work[0];
        made[1] = work[1];
        const double size = std::abs (step);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
            {
                const double x = x0 + step * i - (double) low;
                const int k = (int) std::floor (x);
                const auto t = (float) (x - k);
                const float* s = span[ch] + k;
                if (size > 1.5)        // twice the speed: what's too high to keep is taken out first
                    made[ch][i] = 0.5f * s[0] + 0.28125f * (s[-1] + s[1]) - 0.03125f * (s[-3] + s[3]);
                else if (t < 1.0e-4f)
                    made[ch][i] = s[0];
                else
                {
                    const float a = 0.5f * (s[1] - s[-1]), b = s[-1] - 2.5f * s[0] + 2.0f * s[1] - 0.5f * s[2], c = 0.5f * (s[2] - s[-1]) + 1.5f * (s[0] - s[1]);
                    made[ch][i] = ((c * t + b) * t + a) * t + s[0];
                }
            }
    }
    const float ramp = (to - from) / (float) n;
    for (int i = 0; i < n; ++i)
    {
        const float g = from + ramp * (float) (i + 1);
        l[i] += made[0][i] * g;
        r[i] += made[1][i] * g;
    }
}

void renderLoop (const LoopPlay& loop, int64 elapsed, int n, float* l, float* r, float* const* work) noexcept
{
    const auto cycle = loop.cycle();
    for (int done = 0; done < n;)
    {
        int64 pass = 0, within = 0;
        cycle.find (elapsed + done, pass, within);
        const auto passLength = cycle.lengthOf (pass);
        const int m = (int) jmin ((int64) (n - done), passLength - within);
        float left = 1.0f;   // of the layers before this one
        for (auto i = loop.layers.size(); i-- > 0;)
        {
            const auto& layer = loop.layers[i];
            if (layer.undone)
                continue;
            if (const float gain = layer.gain * left; ! layer.muted && left > kSunk)
                addLayer (layer, loop.half, loop.reverse, loop.length, passLength, within, m, l + done, r + done, work, gain, gain);
            left *= layer.leaves;
        }
        done += m;
    }
}

String stateName (State s)
{
    switch (s)
    {
        case State::empty:      return "Empty";
        case State::listening:  return "Listening";
        case State::armed:      return "Waiting to record";
        case State::recording:  return "Recording";
        case State::closing:    return "Closing";
        case State::starting:   return "Starting";
        case State::playing:    return "Playing";
        case State::adding:     return "Adding a layer";
        case State::stopped:    return "Stopped";
    }
    return {};
}

//==============================================================================
Ring::Ring (double sampleRate, bool l) : rate (sampleRate), listens (l)
{
    nextUid = Time::currentTimeMillis() * 1024;   // never one a song already has, and later ones are higher
    if (listens)
    {
        const int size = nextPowerOfTwo ((int) (sampleRate * kInputSeconds));
        for (auto& i : input)
            i.assign ((size_t) size, 0.0f);
        inputMask = size - 1;
    }
}

Ring::~Ring() = default;

void Ring::addSpare (Take* t)
{
    const auto scope = spares.write (1);
    if (scope.blockSize1 > 0)      spareTakes[(size_t) scope.startIndex1] = t;
    else if (scope.blockSize2 > 0) spareTakes[(size_t) scope.startIndex2] = t;
}

void Ring::send (Event e) noexcept
{
    const auto scope = events.write (1);
    if (scope.blockSize1 > 0)      eventQueue[(size_t) scope.startIndex1] = e;
    else if (scope.blockSize2 > 0) eventQueue[(size_t) scope.startIndex2] = e;
}

Ring::Live* Ring::newLive() noexcept
{
    for (auto& l : lives)
        if (l.take == nullptr)
        {
            const auto scope = spares.read (1);
            auto* t = scope.blockSize1 > 0 ? spareTakes[(size_t) scope.startIndex1] : scope.blockSize2 > 0 ? spareTakes[(size_t) scope.startIndex2] : nullptr;
            if (t == nullptr)
                break;
            l = {};
            l.take = t;
            t->inUse = true;
            t->channels = mono ? 1 : 2;
            l.play.uid = ++nextUid;
            l.play.tape = &t->tape;
            l.play.rtGain = 1.0f;
            return &l;
        }
    noRoom = true;
    return nullptr;
}

Ring::Live* Ring::find (int64 uid) noexcept
{
    for (auto& l : lives)
        if (l.take != nullptr && l.play.uid == uid && uid != 0)
            return &l;
    return nullptr;
}

void Ring::drop (Live& l) noexcept
{
    l.dropped = true;
    if (&l == dub)
        dub = nullptr;
    if (&l == rec.take)
        rec.take = nullptr;
}

void Ring::endLive() noexcept
{
    if (live.row >= 0)
        tail = live;
    live.row = -1;
}

bool Ring::isUndone (const LayerPlay& l) const noexcept
{
    for (int i = numChanges; --i >= 0;)
        if (changes[(size_t) i].uid == l.uid)
            return changes[(size_t) i].undone;
    return l.undone;
}

float Ring::leavesAt (const Live& l, int64 at) const noexcept
{
    if (l.take == nullptr || l.first || l.dropped || l.play.length <= 0.0 || l.take->fades.empty() || isUndone (l.play))
        return 1.0f;
    auto added = at - l.begun;
    if (l.endAt >= 0 && (added < 0 || at > l.endAt))   // (before it: the loop has been started again since)
        added = l.endAt - l.begun;
    return loopfade::leftAfter (l.take->fades, (double) jmax ((int64) 0, added) / l.play.length);
}

void Ring::setUndone (int64 uid, int64 scene, bool undone) noexcept
{
    if (numChanges >= (int) changes.size())
        return;
    changes[(size_t) numChanges++] = { uid, ++seq, undone };
    Event e;
    e.type = undone ? Event::undid : Event::redid;
    e.seq = seq;
    e.uid = uid;
    e.scene = scene;
    send (e);
}

bool Ring::hasLoop (const Player& p, int r) const noexcept
{
    return r >= 0 && (live.row == r || (! isCleared (r) && p.loopIn (r) != nullptr));
}

double Ring::passLength (const Player& p) const noexcept
{
    const auto* def = isCleared (row) ? nullptr : p.loopIn (row);
    return def != nullptr ? def->cycle().length : live.length;
}

void Ring::chooseRow (const Player& p, int asked) noexcept
{
    if (rec.on || dub != nullptr || listening)
        return;
    if (asked >= 0)
        row = asked;
    else if (p.playing() >= 0)
        row = p.playing();
    else if (row < 0 || p.sceneOf (row) == 0)
    {
        row = 0;
        for (int r = 0; p.sceneOf (r) != 0; ++r)
            if (p.loopIn (r) != nullptr)
            {
                row = r;
                break;
            }
    }
}

State Ring::getState (const Player& p, int64 clock) const noexcept
{
    if (listening)
        return State::listening;
    if (rec.on)
        return clock < rec.start ? State::armed : rec.end >= 0 && rec.tapped ? State::closing : State::recording;
    if (row < 0)
        return State::empty;
    if (dub != nullptr)
        return State::adding;
    if (p.queued() == row)
        return State::starting;
    if (p.playing() == row)
        return State::playing;
    return hasLoop (p, row) || (! isCleared (row) && p.isFilled (row)) ? State::stopped : State::empty;
}

bool Ring::pressNeedsSong (const Setup& s, const Player& p, int asked) const noexcept
{
    if (listening)
        return false;
    const int r = asked >= 0 ? asked : row;
    bool any = r >= 0 && (hasLoop (p, r) || (! isCleared (r) && p.isFilled (r)));
    for (int i = 0; r < 0 && ! any && p.sceneOf (i) != 0; ++i)
        any = p.loopIn (i) != nullptr;
    return any || ! s.onSound;
}

/** How much of what came just before a first note goes with it: it takes the place of the loop's last moment. */
int64 Ring::runUp (const Turn& t) const noexcept   { return (int64) jmin (kSoundRunUp * rate, t.perBeat / 8.0); }

double Ring::beatAt (const Turn& t, int64 clock) const noexcept   { return (double) (t.pos + clock - t.clock) / t.perBeat; }
int64 Ring::clockAtBeat (const Turn& t, double beat) const noexcept
{
    return t.clock + (int64) std::llround (beat * t.perBeat) - t.pos;
}

int64 Ring::gridStart (const Turn& t, int64 heardAt) const noexcept
{
    if (t.startBeats <= 0.0)
        return heardAt;
    const double b = beatAt (t, heardAt), f = std::floor (b / t.startBeats + 1.0e-9) * t.startBeats;
    return clockAtBeat (t, b - f <= kLateBeats + 1.0e-9 ? f : f + t.startBeats);
}

//==============================================================================
void Ring::beginRecording (const Turn& t, const Setup& s, Player& p, int r, int64 start, int64 arrival, int64 pickup, bool onTop) noexcept
{
    if (! s.free && ! t.steady)
    {
        tempoChanges = true;
        return;
    }
    auto* l = newLive();
    if (l == nullptr)
        return;
    row = r;
    rec = {};
    rec.on = true;
    rec.take = l;
    rec.start = start;
    rec.arrival = arrival;
    rec.free = s.free;
    rec.once = s.once;
    rec.thenAdd = s.thenAdd && ! s.once;
    rec.bars = s.bars;
    rec.beats = jlimit (1, 32, s.beats);
    rec.perBeat = t.perBeat;
    rec.bpm = t.bpm;
    l->first = true;
    l->row = r;
    l->scene = p.sceneOf (r);
    l->pickup = pickup;
    l->onTop = onTop;
    l->from = arrival - pickup - seamFade (rate, 1.0e9);
    l->next = l->from;
    lastFirst = l->play.uid;
    pressLayer = endedLayer = 0;
    // What's from before the input was being kept is silence.
    const auto oldest = jmax (inputFrom, inputTo - (inputMask + 1) + 1);
    if (const auto known = inputFrom < 0 ? t.raw : oldest; known > l->next)
    {
        l->take->silence = known - l->next;
        l->next = known;
    }
    auto& o = l->take->origin;
    o = {};
    o.free = s.free;
    o.once = s.once;
    o.uid = l->play.uid;
    o.scene = l->scene;
    o.row = r;
    o.bars = s.bars;
    o.beatsInBar = rec.beats;
    o.offset = seamFade (rate, 1.0e9);
    o.start = -pickup;
    o.perBeat = t.perBeat;
    o.bpm = t.bpm;
    if (p.playing() >= 0 || p.queued() >= 0)
        p.stop();
    if (! s.free && s.bars > 0)
        closeAt (t, p, start + (int64) std::llround (s.bars * rec.beats * t.perBeat));
}

void Ring::closeAt (const Turn&, Player& p, int64 end) noexcept
{
    auto* l = rec.take;
    if (l == nullptr)
        return;
    rec.end = end;
    rec.length = rec.free ? (double) (end - rec.start) : std::round ((double) (end - rec.start) / rec.perBeat) * rec.perBeat;
    const int fade = seamFade (rate, rec.length);
    l->play.length = rec.length;
    l->play.window = { seamFade (rate, 1.0e9), -l->pickup, (int64) std::llround (rec.length) - fade + (l->onTop ? l->pickup : 0), fade };
    l->until = rec.arrival + (int64) std::llround (rec.length) + 2;
    live.row = row;
    live.length = rec.length;
    live.once = rec.once;
    // A loop shorter than the time its sound takes to arrive comes in on the first pass that has it all.
    live.silentBefore = 0;   // (begin works it out)
    l->free = rec.free;
    l->once = rec.once;
    l->bars = rec.bars;
    l->beats = rec.beats;
    l->perBeat = rec.perBeat;
    l->bpm = rec.bpm;
    p.play (row, end, rec.start);
}

void Ring::closeOnBar (const Turn& t, Player& p, int64 heardAt) noexcept
{
    const double e = (double) (heardAt - rec.start) / rec.perBeat, bar = rec.beats;
    const double f = std::floor (e / bar + 1.0e-9) * bar;
    const double length = f >= bar && e - f <= kLateBeats + 1.0e-9 ? f : f + bar;
    const auto end = rec.start + (int64) std::llround (length * rec.perBeat);
    rec.tapped = true;
    if (rec.end < 0 || end < rec.end)
        closeAt (t, p, end);
}

void Ring::cancelRecording (Player& p) noexcept
{
    auto* l = rec.on ? rec.take : find (lastFirst);
    rec.on = false;
    rec.take = nullptr;
    if (l == nullptr || l->sent)
    {
        clear (p);   // already on its way into the song (one Undo brings it back)
        return;
    }
    if (p.playing() == row || p.queued() == row)
        p.stop();
    for (auto& o : lives)
        if (o.take != nullptr && o.row == row)
            drop (o);
    endLive();
}

void Ring::startLayer (const Turn& t, Player& p, int64 at) noexcept
{
    const auto length = passLength (p);
    if (dub != nullptr || ! hasLoop (p, row) || length <= 0.0)
        return;
    auto* l = newLive();
    if (l == nullptr)
        return;
    const auto* def = isCleared (row) ? nullptr : p.loopIn (row);
    const int fade = seamFade (rate, length);
    const auto epoch = p.playing() == row ? p.launchedAt() : rec.start;
    l->row = row;
    l->scene = p.sceneOf (row);
    l->begun = at - epoch;
    l->streamAt = l->begun - fade;
    l->from = l->next = t.rawAt (at) + t.offset - fade;
    l->play.ring = true;
    l->play.length = length;
    l->play.half = def != nullptr && def->half;
    l->play.reverse = def != nullptr && def->reverse;
    l->play.window.fade = fade;
    const auto oldest = jmax (inputFrom, inputTo - (inputMask + 1) + 1);
    if (oldest > l->next)
    {
        l->take->silence = oldest - l->next;
        l->next = oldest;
    }
    auto& o = l->take->origin;
    o = {};
    o.first = false;
    o.free = def != nullptr ? def->free : rec.free;
    o.half = l->play.half;
    o.reverse = l->play.reverse;
    o.uid = l->play.uid;
    o.scene = l->scene;
    o.row = row;
    o.offset = fade;
    o.perBeat = t.perBeat;
    o.bpm = t.bpm;
    o.length = length;
    o.fade = fadeNow;
    l->take->fades.clear();
    int64 pass = 0;
    Cycle { length }.find (l->begun, pass, o.start);
    o.pass = (int) jlimit ((int64) 0, (int64) 1 << 30, pass);
    dub = l;
}

void Ring::endLayer (const Turn& t, int64 at) noexcept
{
    auto* l = dub;
    dub = nullptr;
    if (l == nullptr)
        return;
    const int fade = l->play.window.fade;
    // (What's in memory already can't be faded any more: it ends after that.)
    const auto until = jmax (t.rawAt (at) + t.offset, l->next, l->from + fade + 1) + fade;
    l->until = until;
    l->endAt = l->streamAt + (until - l->from) - fade;
}

void Ring::dropLayer (Live* l) noexcept
{
    if (l != nullptr && ! l->first && ! l->sent)
        drop (*l);
}

void Ring::playIt (const Turn& t, const Setup& s, Player& p, int64 heardAt) noexcept
{
    const auto* def = p.loopIn (row);
    const bool free = def != nullptr ? def->free : s.free;
    if (t.started || free || ! t.steady || t.startBeats <= 0.0)
    {
        p.play (row, t.clock, t.clock);
        return;
    }
    const auto at = gridStart (t, heardAt);
    p.play (row, at, at);
}

void Ring::clear (Player& p) noexcept
{
    if (p.playing() == row || p.queued() == row)
        p.stop();
    bool inSong = ! isCleared (row) && p.loopIn (row) != nullptr;
    for (auto& l : lives)
        if (l.take != nullptr && l.row == row && ! l.dropped)
        {
            if (l.sent)
                inSong = true;
            drop (l);
        }
    rec.on = false;
    endLive();
    resume = false;
    if (! inSong)
        return;
    clearedRow = row;
    clearedSeq = ++seq;
    Event e;
    e.type = Event::cleared;
    e.seq = seq;
    e.scene = p.sceneOf (row);
    send (e);
}

bool Ring::flip (const Player& p, bool undo, bool either) noexcept
{
    // The layers in order: the song's, then the ones on their way into it.
    const LayerPlay* lastOn = nullptr;
    const LayerPlay* off = nullptr;
    int count = 0;
    auto look = [&] (const LayerPlay& l)
    {
        ++count;
        if (isUndone (l))
        {
            if (off == nullptr)
                off = &l;
        }
        else
        {
            lastOn = count > 1 ? &l : nullptr;
            off = nullptr;
        }
    };
    const auto* def = isCleared (row) ? nullptr : p.loopIn (row);
    if (def != nullptr)
        for (auto& l : def->layers)
            look (l);
    for (int firsts = 1; firsts >= 0; --firsts)
    {
        int64 after = 0;   // in the order they were made
        while (true)
        {
            const Live* next = nullptr;
            for (auto& l : lives)
                if (l.take != nullptr && ! l.dropped && l.row == row && (l.first ? 1 : 0) == firsts && l.play.uid > after
                    && (next == nullptr || l.play.uid < next->play.uid))
                    next = &l;
            if (next == nullptr)
                break;
            after = next->play.uid;
            bool known = false;
            if (def != nullptr)
                for (auto& l : def->layers)
                    known = known || l.uid == next->play.uid;
            if (! known)
                look (next->play);
        }
    }
    if (either)
        undo = off == nullptr || ! undoneWas;
    const auto* which = undo ? lastOn : off;
    if (which == nullptr)
        return false;
    setUndone (which->uid, p.sceneOf (row), undo);
    return true;
}

//==============================================================================
void Ring::press (const Turn& t, const Setup& s, Player& p, int asked, int64 raw) noexcept
{
    chooseRow (p, asked);
    const auto pressClock = t.started ? t.clock : t.clockAt (raw);
    const auto heardAt = t.started ? t.clock : pressClock - t.heardLate;
    const auto now = getState (p, pressClock);
    const bool plain = ! hasLoop (p, row) && ! isCleared (row) && p.isFilled (row);   // an ordinary clip in the slot
    const auto* def = isCleared (row) ? nullptr : p.loopIn (row);
    const bool isFree = def != nullptr ? def->free : live.row == row ? rec.free : s.free;
    const bool isOnce = live.row == row ? live.once : def != nullptr && def->once;

    down = true;
    holdDone = false;
    downAt = raw;
    startedSong = t.started && t.byTap;
    const bool quick = lastPress >= 0 && raw - lastPress < (int64) (kDoubleSeconds * rate) && raw >= lastPress
                       && ! (rec.on && rec.free) && ! isOnce && now != State::stopped && now != State::empty;
    lastPress = raw;
    if (quick)
    {
        lastPress = -1;
        holdDone = true;   // (the second press of a double-tap isn't also a hold)
        if (rec.on || firstWas == State::recording || firstWas == State::closing || firstWas == State::armed)
            cancelRecording (p);
        else if (listening)
            listening = false;
        else
        {
            dropLayer (find (pressLayer));
            if (dub != nullptr)
                endLayer (t, heardAt);
            p.stop();
        }
        return;
    }

    was = firstWas = now;
    pressLayer = endedLayer = 0;
    undoneWas = false;
    if (def != nullptr)
        for (auto& l : def->layers)
            undoneWas = isUndone (l);   // the last one decides
    for (auto& l : lives)
        if (l.take != nullptr && ! l.dropped && ! l.first && l.row == row && (def == nullptr || l.play.uid > (def->layers.empty() ? 0 : def->layers.back().uid)))
            undoneWas = isUndone (l.play);

    switch (now)
    {
        case State::empty:
            if (s.onSound)
            {
                listening = true;
                listenFrom = raw;
                listenThreshold = jmax (1.0e-5f, s.threshold);
                onset = -1;
            }
            else if (s.free)
                beginRecording (t, s, p, row, t.clockAt (raw), raw + t.freeOffset, 0);   // (even if the song starts a moment later)
            else if (t.byTap)
                // The song starts with the tap, so what was played with it is beat one.
                beginRecording (t, s, p, row, t.clock, raw + t.freeOffset, runUp (t));
            else if (t.started)
                beginRecording (t, s, p, row, t.clock, t.rawAt (t.clock) + t.offset, 0);
            else
            {
                const auto start = gridStart (t, heardAt);
                beginRecording (t, s, p, row, start, t.rawAt (start) + t.offset, 0);
            }
            break;
        case State::listening:
            listening = false;
            onset = -1;
            break;
        case State::armed:
            cancelRecording (p);
            break;
        case State::recording:
            if (rec.free)
                closeAt (t, p, jmax (pressClock, rec.start + (int64) std::ceil (kMinFreeSeconds * rate)));
            else
                closeOnBar (t, p, heardAt);
            break;
        case State::closing:
            break;
        case State::starting:
            p.stop();
            break;
        case State::playing:
            if (isOnce)
                p.play (row, t.clock, t.clock);
            else if (plain)
                p.stop();
            else
            {
                startLayer (t, p, isFree ? jmax (heardAt, p.launchedAt()) : heardAt);
                pressLayer = dub != nullptr ? dub->play.uid : 0;
            }
            break;
        case State::adding:
            endedLayer = dub != nullptr ? dub->play.uid : 0;
            endLayer (t, heardAt);
            break;
        case State::stopped:
            playIt (t, s, p, heardAt);
            break;
    }
}

void Ring::hold (const Turn&, Player& p) noexcept
{
    lastPress = -1;
    switch (was)
    {
        case State::recording:
        case State::armed:
        case State::closing:
            if (! rec.free)
                cancelRecording (p);
            break;
        case State::playing:
            dropLayer (find (pressLayer));
            flip (p, true, true);
            break;
        case State::adding:
            if (auto* l = find (endedLayer); l != nullptr && ! l->sent)
                drop (*l);
            else if (endedLayer != 0)   // (it may be in the song already)
                setUndone (endedLayer, p.sceneOf (row), true);
            break;
        case State::stopped:
            clear (p);
            if (startedSong)
                p.stopSong();
            break;
        case State::empty:
        case State::listening:
        case State::starting:
            break;
    }
}

void Ring::release (const Turn& t, Player& p, int64 raw) noexcept
{
    const bool held = down && raw - downAt >= (int64) (kHoldSeconds * rate);
    down = false;
    if (held && was == State::empty && rec.on && rec.free && rec.end < 0)   // held to record: let go to close
        closeAt (t, p, jmax (t.clockAt (raw), rec.start + (int64) std::ceil (kMinFreeSeconds * rate)));
}

void Ring::act (const Turn& t, const Setup& s, Player& p, int asked, Action a) noexcept
{
    chooseRow (p, asked);
    lastPress = -1;
    const auto state = getState (p, t.clock);
    undoneWas = true;
    switch (a)
    {
        case Action::play:
            if (state == State::stopped)
                playIt (t, s, p, t.clock - t.heardLate);
            break;
        case Action::stop:
            listening = false;
            if (rec.on)
                cancelRecording (p);
            else
            {
                endLayer (t, t.clock - t.heardLate);
                if (p.playing() == row || p.queued() == row)
                    p.stop();
            }
            resume = false;
            break;
        case Action::undo:
            if (dub != nullptr)
                drop (*dub);
            else if (! rec.on)
                flip (p, true, false);
            break;
        case Action::redo:
            if (! rec.on)
                flip (p, false, false);
            break;
        case Action::clear:
            listening = false;
            if (rec.on)
                cancelRecording (p);
            else
                clear (p);
            break;
        case Action::cancel:
            listening = false;
            if (rec.on)
                cancelRecording (p);
            else if (dub != nullptr)
                drop (*dub);
            break;
        case Action::layer:
            if (dub != nullptr)
                endLayer (t, t.clock - t.heardLate);
            else if (state == State::playing && hasLoop (p, row))
                startLayer (t, p, t.clock - t.heardLate);
            break;
        case Action::none:
            break;
    }
}

void Ring::songStopped (const Turn& t, Player& p) noexcept
{
    resume = p.playing() == row && row >= 0;
    listening = false;
    onset = -1;
    if (rec.on)
    {
        // The whole bars that were played are kept: nobody should lose a take to the Stop button.
        const auto played = (double) (t.clock - t.heardLate - rec.start), bar = rec.beats * rec.perBeat;
        const auto length = rec.free ? played : std::floor (played / bar + 1.0e-6) * bar;
        if (rec.take != nullptr && length >= jmax (rec.free ? kMinFreeSeconds * rate : bar * 0.999, 1.0))
        {
            if (rec.end < 0 || (double) (rec.end - rec.start) > length + 1.0)
                closeAt (t, p, rec.start + (int64) std::llround (length));
            rec.on = false;
            rec.take = nullptr;
            p.stop();
        }
        else
        {
            if (rec.take != nullptr)
                drop (*rec.take);
            rec.on = false;
            endLive();
        }
    }
    if (dub != nullptr)
        endLayer (t, t.clock - t.heardLate);
}

//==============================================================================
void Ring::heard (const Turn& t, const Setup& s, Player& p) noexcept
{
    if (! listening || onset < 0)
        return;
    if (! t.rolling)
    {
        onSoundStopped = true;   // the song starts with the next block
        return;
    }
    const auto at = onset;
    const auto before = runUp (t);
    listening = false;
    onset = -1;
    if (s.free)
        beginRecording (t, s, p, row, t.clockAt (at - before) - t.freeOffset, at - before, 0);
    else if (onSoundStopped || t.started)
        beginRecording (t, s, p, row, t.clock, at, before);   // the first note is beat one
    else
    {
        const auto played = t.clockAt (at) - t.offset;
        int64 start = played, pickup = before;
        if (t.startBeats > 0.0)
        {
            const double b = beatAt (t, played), f = std::floor (b / t.startBeats + 1.0e-9) * t.startBeats;
            const bool early = b - f > t.startBeats - kLateBeats;
            start = clockAtBeat (t, early ? f + t.startBeats : f);
            pickup = early ? start - played + before : 0;
        }
        beginRecording (t, s, p, row, start, t.rawAt (start) + t.offset, pickup, t.startBeats > 0.0);
    }
}

void Ring::finishTakes (const Turn& t, Player& p) noexcept
{
    for (auto& l : lives)
    {
        if (l.take == nullptr)
            continue;
        if (l.dropped)
        {
            // Gone once it's faded out (or nobody hears it).
            if (l.goneAt < 0)
                l.goneAt = t.raw + 4 * kGainRamp + t.len;
            if (t.raw >= l.goneAt)
            {
                if (! l.sent)
                {
                    l.take->dropped = true;
                    l.take->end();
                }
                l.take->inUse = false;
                l = {};
            }
            continue;
        }
        if (l.sent || l.until < 0 || l.next < l.until || (l.first && rec.on && rec.take == &l))
            continue;
        if (l.peak < kNothing && (l.first || leavesAt (l, l.endAt) > 0.99f))   // (silence that lets the others sink is worth keeping)
        {
            if (l.first)
            {
                if (p.playing() == l.row || p.queued() == l.row)
                    p.stop();
                endLive();
                for (auto& o : lives)
                    if (o.take != nullptr && o.row == l.row)
                        drop (o);
            }
            drop (l);
            Event e;
            e.type = Event::nothingHeard;
            e.seq = ++seq;
            send (e);
            continue;
        }
        l.take->end();
        l.sent = true;
        l.seq = ++seq;
        Event e;
        e.type = l.first ? Event::recorded : Event::layerAdded;
        e.seq = l.seq;
        e.uid = l.play.uid;
        e.scene = l.scene;
        e.take = l.take;
        e.window = l.play.window;
        e.bpm = t.bpm;
        e.half = l.play.half;
        e.reverse = l.play.reverse;
        e.length = l.play.length;
        if (l.first)
        {
            e.beats = l.free ? 0.0 : std::round (l.play.length / l.perBeat);
            e.bpm = l.bpm;
            e.free = l.free;
            e.once = l.once;
            e.bars = l.bars;
            e.beatsInBar = l.beats;
        }
        else
        {
            int64 pass = 0, within = 0;
            Cycle { l.play.length }.find (l.begun, pass, within);
            e.window = { l.play.window.fade, within, l.endAt - l.begun, l.play.window.fade };
            e.pass = (int) jlimit ((int64) 0, (int64) 1 << 30, pass);
        }
        send (e);
    }
}

void Ring::begin (const Turn& t, const Setup& s, ChunkStore& store, Player& p) noexcept
{
    if (row < 0 || (p.playing() >= 0 && p.playing() != row))   // one launched some other way
        chooseRow (p, -1);
    heard (t, s, p);
    if (t.rolling && onSoundStopped)
        onSoundStopped = false;
    if (t.started)
    {
        if (resume && ! t.byTap && ! rec.on && p.playing() < 0 && p.queued() < 0 && hasLoop (p, row))
            p.play (row, t.clock, t.clock);
        resume = false;
    }
    if (down && ! holdDone && t.raw + t.len - downAt >= (int64) (kHoldSeconds * rate))
    {
        holdDone = true;
        hold (t, p);
    }

    // The loop was turned round, or to half speed, while a layer was going on: that's its end.
    if (dub != nullptr && row >= 0 && ! isCleared (row))
        if (const auto* def = p.loopIn (row); def != nullptr && (def->half != dub->play.half || def->reverse != dub->play.reverse
                                                                || std::abs (def->cycle().length - dub->play.length) > 1.5))
            endLayer (t, t.clock - t.heardLate);

    if (rec.on && rec.take != nullptr)
    {
        if (! rec.silenced && t.clock + t.len > rec.start)
        {
            rec.silenced = true;
            p.silenceArrangement();
        }
        // As long as a loop gets: it closes itself.
        const double most = kMaxSeconds * rate, bar = rec.beats * rec.perBeat;
        if (rec.end < 0 && (double) (t.clock - rec.start) > most - (rec.free ? 0.0 : bar))
            closeAt (t, p, rec.start + (int64) std::llround (rec.free ? most : std::floor (most / bar) * bar));
        if (rec.end >= 0)
        {
            const auto late = t.clockAt (rec.arrival) - rec.start;
            const auto passes = (int64) std::ceil ((double) late / rec.length - 1.0e-9);
            live.silentBefore = passes > 1 ? Cycle { rec.length }.startOf (passes) : 0;
            if (t.clock + t.len > rec.end)
            {
                rec.on = false;
                if (rec.thenAdd)
                    startLayer (t, p, rec.end);
            }
        }
    }
    if (! rec.on)
        rec.take = nullptr;
    // What Fade is, once each time round.
    fadeNow = s.fade;
    if (dub != nullptr && p.playing() == row)
        for (const auto added = t.clock + t.len - p.launchedAt() - dub->begun; added > 0 && (double) dub->rounds * dub->play.length < (double) added;)
        {
            ++dub->rounds;
            dub->take->addFade (fadeNow);
        }
    finishTakes (t, p);

    // Memory for what arrives in this chunk.
    for (auto& l : lives)
    {
        if (l.take == nullptr || l.sent || l.dropped)
            continue;
        const auto to = l.until >= 0 ? jmin (l.until, t.raw + t.len) : t.raw + t.len;
        if (to <= l.next)
            continue;
        bool all = true;
        if (! l.play.ring)
            all = l.take->tape.ensure (l.next - l.from, to - l.from, store);
        else
        {
            const Cycle cycle { l.play.length };
            for (auto at = l.streamAt + l.next - l.from, end = l.streamAt + to - l.from; at < end && all;)
            {
                int64 pass = 0, within = 0;
                cycle.find (at, pass, within);
                const auto n = jmin (end - at, cycle.lengthOf (pass) - within);
                all = l.take->tape.ensure (within, within + n, store);
                if (end - at > 2 * cycle.whole() + 2)
                    at = end - cycle.whole() - 1;   // (round more than once: every piece is there)
                else
                    at += n;
            }
        }
        if (! all)
            outOfMemory = true;
    }

    // --- for the screen
    const auto state = getState (p, t.clock);
    shownState.store ((int) state, std::memory_order_relaxed);
    shownRow.store (row, std::memory_order_relaxed);
    recordingNow.store (rec.on || dub != nullptr, std::memory_order_relaxed);
    const auto* def = row >= 0 && ! isCleared (row) ? p.loopIn (row) : nullptr;
    int layers = 0, undone = 0;
    if (def != nullptr)
        for (auto& l : def->layers)
            ++(isUndone (l) ? undone : layers);
    bool any = numChanges > 0 || clearedRow >= 0;
    for (auto& l : lives)
        if (l.take != nullptr)
        {
            any = true;
            if (! l.dropped && l.row == row && (! l.first || ! rec.on))
                ++(isUndone (l.play) ? undone : layers);
        }
    busy.store (any, std::memory_order_relaxed);
    shownLayers.store (layers, std::memory_order_relaxed);
    shownUndone.store (undone, std::memory_order_relaxed);
    const bool recording = state == State::recording || state == State::closing || state == State::armed;
    const double length = recording ? rec.length : row >= 0 ? passLength (p) : 0.0;
    double at = 0.0;
    if (recording)
        at = (double) (t.clock - rec.start);
    else if (p.playing() == row && row >= 0 && length > 0.0)
    {
        int64 pass = 0, within = 0;
        Cycle { length }.find (jmax ((int64) 0, t.clock - p.launchedAt()), pass, within);
        at = (double) within;
    }
    shownBeats.store (at / t.perBeat, std::memory_order_relaxed);
    shownLength.store (length / t.perBeat, std::memory_order_relaxed);
}

//==============================================================================
void Ring::pull (Live& l, int64 upTo) noexcept
{
    if (l.take == nullptr || l.sent || l.dropped)
        return;
    const auto to = l.until >= 0 ? jmin (l.until, upTo) : upTo;
    const Cycle cycle { jmax (1.0, l.play.length) };
    const bool sinks = l.play.ring && loopfade::any (l.take->fades);
    FadeWalk walk (l.take->fades, { 0, l.begun, l.endAt >= 0 ? l.endAt - l.begun : std::numeric_limits<int64>::max() / 4, l.play.window.fade }, cycle.length);
    while (l.next < to)
    {
        const auto in = (size_t) (l.next & inputMask);
        int n = (int) jmin (to - l.next, inputMask + 1 - (int64) in, (int64) 512);
        const float* a = input[0].data() + in;
        const float* b = input[1].data() + in;
        const auto range = FloatVectorOperations::findMinAndMax (a, n), other = FloatVectorOperations::findMinAndMax (b, n);
        l.peak = jmax (l.peak, jmax (-range.getStart(), range.getEnd()), jmax (-other.getStart(), other.getEnd()));
        l.take->push (a, b, n);
        if (! l.play.ring)
            l.take->tape.write (l.next - l.from, a, b, n);
        else
        {
            float fl[512], fr[512];
            const int fade = l.play.window.fade;
            const auto since = l.next - l.from;
            if (since < fade || (l.until >= 0 && l.next + n > l.until - fade))
            {
                for (int i = 0; i < n; ++i)
                {
                    float g = jmin (1.0f, (float) (since + i) / (float) fade);
                    if (l.until >= 0)
                        g = jmin (g, (float) (l.until - l.next - i) / (float) fade);
                    fl[i] = a[i] * g;
                    fr[i] = b[i] * g;
                }
                a = fl;
                b = fr;
            }
            float keep[512];
            if (sinks)
                for (int i = 0; i < n; ++i)
                    keep[i] = walk.keepAt (l.streamAt + since + i);
            for (int done = 0; done < n;)
            {
                int64 pass = 0, within = 0;
                cycle.find (l.streamAt + since + done, pass, within);
                const int m = (int) jmin ((int64) (n - done), cycle.lengthOf (pass) - within);
                l.take->tape.write (within, a + done, b + done, m, sinks ? keep + done : nullptr);
                done += m;
            }
        }
        l.next += n;
    }
}

void Ring::listen (const float* l, const float* r, int n, int64 raw) noexcept
{
    if (! listens || n <= 0)
        return;
    if (inputFrom < 0 || raw != inputTo)
        inputFrom = raw;
    for (int done = 0; done < n;)
    {
        const auto in = (size_t) ((raw + done) & inputMask);
        const int m = (int) jmin ((int64) (n - done), inputMask + 1 - (int64) in);
        for (int ch = 0; ch < 2; ++ch)
            if (const float* src = ch == 0 ? l : r; src != nullptr)
                FloatVectorOperations::copy (input[ch].data() + in, src + done, m);
            else
                FloatVectorOperations::clear (input[ch].data() + in, m);
        done += m;
    }
    inputTo = raw + n;

    float peak = 0.0f;
    for (const float* src : { l, r })
        if (src != nullptr)
        {
            const auto range = FloatVectorOperations::findMinAndMax (src, n);
            peak = jmax (peak, -range.getStart(), range.getEnd());
        }
    if (peak > shownLevel.load (std::memory_order_relaxed))
        shownLevel.store (peak, std::memory_order_relaxed);
    if (listening && onset < 0 && peak >= listenThreshold)
        for (int i = (int) jlimit ((int64) 0, (int64) n, listenFrom - raw); i < n; ++i)
            if ((l != nullptr && std::abs (l[i]) >= listenThreshold) || (r != nullptr && std::abs (r[i]) >= listenThreshold))
            {
                onset = raw + i;
                break;
            }
    for (auto& live : lives)
        pull (live, inputTo);
}

int64 Ring::leadIn (const LoopPlay* def, int r) const noexcept
{
    int64 lead = def != nullptr && ! isCleared (r) ? def->leadIn() : 0;
    if (def == nullptr || (! def->half && ! def->reverse))
        for (auto& l : lives)
            if (l.take != nullptr && ! l.dropped && l.row == r && l.first && l.play.length > 0.0)
                lead = jmax (lead, -l.play.window.first());
    return lead;
}

void Ring::render (const LoopPlay* def, int r, int64 elapsed, int n, float* l, float* right, float* const* work, bool onlyLead, bool fading) noexcept
{
    if (isCleared (r) && ! fading)
        def = nullptr;
    const double base = def != nullptr ? def->length : live.row == r ? live.length : fading && tail.row == r ? tail.length : 0.0;
    if (base <= 0.0)
        return;
    const bool half = def != nullptr && def->half, reverse = def != nullptr && def->reverse;
    const Cycle cycle { half ? base * 2.0 : base };

    for (int done = 0; done < n;)
    {
        int64 pass = 0, within = 0;
        cycle.find (elapsed + done, pass, within);
        const auto passLength = cycle.lengthOf (pass);
        int m = (int) jmin ((int64) (n - done), passLength - within);
        bool lead = onlyLead;
        if (const auto wait = live.row == r ? live.silentBefore : 0; elapsed + done < wait)
        {
            // Its sound is still on its way. Just before it comes in, the run-up.
            lead = true;
            m = (int) jmin ((int64) m, wait - elapsed - done);
            if (wait - elapsed - done - m >= cycle.whole())
            {
                done += m;
                continue;
            }
        }
        auto play = [&] (const LayerPlay& layer, bool wanted, float left)
        {
            const float target = wanted && left > kSunk ? layer.gain * left : 0.0f;
            int at = 0;
            while (at < m && ! exactlyEqual (layer.rtGain, target))
            {
                const int k = jmin (m - at, 64);
                const float from = layer.rtGain, most = (float) k / (float) kGainRamp;
                const float to = target > from ? jmin (target, from + most) : jmax (target, from - most);
                addLayer (layer, half, reverse, base, passLength, within + at, k, l + done + at, right + done + at, work, from, to, lead);
                layer.rtGain = to;
                at += k;
            }
            if (at < m && target > 0.0f)
                addLayer (layer, half, reverse, base, passLength, within + at, m - at, l + done + at, right + done + at, work, target, target, lead);
        };
        // The newest first: each says how much is left of the ones before it.
        const auto heardTo = elapsed + done + m;
        auto inSong = [&] (const Live& l)   // (its file is still being got ready: the song's copy counts)
        {
            return def != nullptr && std::any_of (def->layers.begin(), def->layers.end(), [&] (const LayerPlay& d) { return d.uid == l.play.uid; });
        };
        std::array<float, std::tuple_size_v<decltype (lives)>> leaves;
        float left = 1.0f;
        for (size_t i = 0; i < lives.size(); ++i)
        {
            leaves[i] = lives[i].take != nullptr && lives[i].row == r ? leavesAt (lives[i], heardTo) : 1.0f;
            if (leaves[i] < 1.0f && ! inSong (lives[i]))
                left *= leaves[i];
        }
        for (size_t i = 0; i < lives.size(); ++i)
        {
            auto& layer = lives[i];
            if (layer.take == nullptr || layer.row != r || layer.play.length <= 0.0)
                continue;
            float over = 1.0f;
            for (size_t o = 0; o < lives.size(); ++o)
                if (leaves[o] < 1.0f && lives[o].play.uid > layer.play.uid)
                    over *= leaves[o];
            play (layer.play, (fading && layer.play.rtGain > 0.0f) || (! layer.dropped && ! layer.play.muted && ! isUndone (layer.play)), over);
        }
        if (def != nullptr)
            for (auto i = def->layers.size(); i-- > 0;)
            {
                const auto& layer = def->layers[i];
                if (! layer.waiting)
                    play (layer, ! layer.muted && ! isUndone (layer) && (layer.tape != nullptr || layer.file() != nullptr), left);
                if (! isUndone (layer))
                    left *= layer.leaves;
            }
        done += m;
    }
}

//==============================================================================
void Ring::handOver (int64 appliedSeq, const std::function<LoopPlay* (int64)>& findLoop, const std::function<int (int)>& rowNow)
{
    if (clearedRow >= 0 && clearedSeq <= appliedSeq)
        clearedRow = -1;
    else if (clearedRow >= 0)
        clearedRow = rowNow (clearedRow);

    for (auto& l : lives)
    {
        if (l.take == nullptr)
            continue;
        const int was_ = l.row;
        l.row = rowNow (l.row);
        if (! l.sent || l.seq > appliedSeq)
        {
            if (l.row < 0 && was_ >= 0)
            {
                drop (l);   // its scene was deleted
                if (l.first)
                    rec.on = false;
            }
            continue;
        }
        auto* loop = findLoop (l.scene);
        LayerPlay* in = nullptr;
        if (loop != nullptr)
            for (auto& layer : loop->layers)
                if (layer.uid == l.play.uid)
                    in = &layer;
        if (in == nullptr)
        {
            if (! l.dropped)
                drop (l);   // it was taken out of the song again
            if (l.first && live.row >= 0)
                endLive();
            continue;
        }
        if (l.first && live.row >= 0)
            live.row = -1;   // the song has it
        if (l.dropped)
            continue;
        if (in->waiting)
        {
            l.play.undone = in->undone;   // it plays from memory until its file is ready
            l.play.muted = in->muted;
            l.play.gain = in->gain;
            continue;
        }
        in->rtGain = l.play.rtGain;
        l.take->inUse = false;
        l = {};
    }
    if (live.row >= 0)
        live.row = rowNow (live.row);
    if (row >= 0)
        row = rowNow (row);
    if (row < 0)
    {
        rec.on = false;
        if (dub != nullptr)
            drop (*dub);
    }

    int kept = 0;
    for (int i = 0; i < numChanges; ++i)
        if (changes[(size_t) i].seq > appliedSeq)
            changes[(size_t) kept++] = changes[(size_t) i];
    numChanges = kept;
}
} // namespace lathe::loops
