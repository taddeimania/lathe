#include "LiveStretch.h"

// (as in Stretch.cpp)
#if JUCE_MSVC
 #pragma warning (push, 0)
#endif
#include <signalsmith-stretch.h>
#if JUCE_MSVC
 #pragma warning (pop)
#endif

namespace lathe
{
int64 SessionTime::tickAt (int64 n) const noexcept
{
    int64 p = pos + (n - clock), off = offset;
    if (loopEnd > loopStart && pos < loopEnd && p >= loopEnd)
    {
        const int64 times = (p - loopEnd) / (loopEnd - loopStart) + 1;
        p -= times * (loopEnd - loopStart);
        off += times * (loopEndTick - loopStartTick);
    }
    return ticks (map->beatAt ((double) p)) + off;
}

int64 SessionTime::clockAt (int64 tick) const noexcept
{
    int64 song = tick - offset, more = 0;
    if (loopEnd > loopStart && loopEndTick > loopStartTick && pos < loopEnd && song >= loopEndTick)
    {
        const int64 times = (song - loopEndTick) / (loopEndTick - loopStartTick) + 1;
        song -= times * (loopEndTick - loopStartTick);
        more = times * (loopEnd - loopStart);
    }
    return clock + (map->samplesAt (beats (song)) - pos) + more;
}

//==============================================================================
void LiveSource::read (AudioBuffer<float>& into, int64 from, int count) const noexcept
{
    into.clear (0, count);
    if (file == nullptr)
        return;
    int done = 0;
    while (done < count)
    {
        const int64 at = from + done;
        // Which pass it's in, and how far. Before the first one, what comes before it in the file
        // (the stretcher needs to have heard something); a clip that plays once runs on past its end.
        int64 local = at;
        int n = count - done;
        if (loop && at >= 0)
        {
            const auto k = (int64) std::floor (((double) at + 0.5) / pass);
            const auto start = (int64) std::llround ((double) k * pass), end = (int64) std::llround ((double) (k + 1) * pass);
            local = jmax ((int64) 0, at - start);
            n = (int) jlimit ((int64) 1, (int64) n, end - at);
        }
        else if (at < 0)
            n = (int) jmin ((int64) n, -at);
        const int64 src = offset + local;
        if (src < 0)
            n = (int) jmin ((int64) n, -src);
        else if (src < file->lengthInSamples)
        {
            float* to[2] = { into.getWritePointer (0) + done, into.getWritePointer (1) + done };
            const int channels = jmin (2, file->numChannels);
            file->reader->read (to, channels, src, n);
            if (channels == 1)
                FloatVectorOperations::copy (to[1], to[0], n);
        }
        done += n;
    }
}

//==============================================================================
struct LiveVoice::Stretcher : signalsmith::stretch::SignalsmithStretch<float>
{
    Stretcher (double sampleRate) : signalsmith::stretch::SignalsmithStretch<float> (0x1a7e)   // (as in Stretch.cpp)
    {
        presetDefault (2, (float) sampleRate, true);   // its work spread out: no block does it all
    }
};

namespace
{
    constexpr int kMostIn = 4096;   // the most it's given for one piece
}

LiveVoice::LiveVoice (double sampleRate)
    : st (std::make_unique<Stretcher> (sampleRate))
{
    in.setSize (2, jmax (kMostIn, st->seekLength()));
    out.setSize (2, kPiece);
    // Once through everything, so all it will ever need is there.
    in.clear();
    st->reset();
    st->seek (in.getArrayOfReadPointers(), st->seekLength(), 1.0);
    for (int i = 0; i < 2 * st->blockSamples() / kPiece; ++i)
        st->process (in.getArrayOfReadPointers(), kPiece, out.getArrayOfWritePointers(), kPiece);
}

LiveVoice::~LiveVoice() = default;

void LiveVoice::begin (const LiveSource& source, int64 from, double sourceAt, double rate) noexcept
{
    first = from;
    sourceAtFirst = sourceAt;
    leadRate = rate;
    // Every window that reaches the first sample is a whole one if it starts a block early.
    const int lead = st->blockSamples() + st->intervalSamples();
    next = first - (int64) ((lead + kPiece - 1) / kPiece) * kPiece;
    semis = source.semitones;
    st->reset();
    st->setTransposeSemitones ((float) semis);
    fed = (int64) std::llround (sourceAtFirst - (double) (first - next - st->outputLatency()) * leadRate) + st->inputLatency();
    const int before = st->seekLength();
    source.read (in, fed - before, before);
    st->seek (in.getArrayOfReadPointers(), before, rate);
}

void LiveVoice::run (const LiveSource& source, const Path& path) noexcept
{
    if (! exactlyEqual (semis, source.semitones))
        st->setTransposeSemitones ((float) (semis = source.semitones));
    // What comes out at `n` was in the middle of its window an input latency before the last sample
    // given, and it comes out an output latency later: so give it the source up to where the song
    // will be by then.
    const int64 n = next + kPiece + st->outputLatency();
    const double target = n < first || path.time == nullptr ? sourceAtFirst + (double) (n - first) * leadRate : path.at (n);
    const int64 upTo = (int64) std::llround (target) + st->inputLatency();
    if (upTo - fed > kMostIn)
        fed = upTo - kMostIn;   // the song jumped
    const int count = (int) jmax ((int64) 0, upTo - fed);
    if (count > 0)
        source.read (in, fed, count);
    st->process (in.getArrayOfReadPointers(), count, out.getArrayOfWritePointers(), kPiece);
    fed += count;
    next += kPiece;
}

void LiveVoice::read (const LiveSource& source, const Path& path, int64 n, float* left, float* right, int count) noexcept
{
    int done = 0;
    while (done < count)
    {
        while (next <= n + done)
            run (source, path);
        const auto at = (int) (n + done - (next - kPiece));
        if (at < 0)   // already gone by (it can't happen: time only goes forward)
        {
            const int skip = jmin (count - done, -at);
            FloatVectorOperations::clear (left + done, skip);
            FloatVectorOperations::clear (right + done, skip);
            done += skip;
            continue;
        }
        const int m = jmin (count - done, kPiece - at);
        FloatVectorOperations::copy (left + done, out.getReadPointer (0) + at, m);
        FloatVectorOperations::copy (right + done, out.getReadPointer (1) + at, m);
        done += m;
    }
}

LiveVoice* LiveVoices::take (int64 key, double tempo) noexcept
{
    for (auto& v : voices)
        if (v->state.load (std::memory_order_acquire) == LiveVoice::ready && v->key == key && std::abs (v->tempo / tempo - 1.0) < 0.01
            && v->claim (LiveVoice::ready, LiveVoice::playing))
        {
            v->started = true;
            v->retired = false;
            return v.get();
        }
    for (int from : { (int) LiveVoice::free, (int) LiveVoice::ready })
        for (auto& v : voices)
            if (v->claim (from, LiveVoice::playing))
            {
                v->started = false;
                v->retired = false;
                return v.get();
            }
    return nullptr;
}
} // namespace lathe
