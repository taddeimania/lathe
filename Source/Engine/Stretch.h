#pragma once

#include "AudioPool.h"
#include "../Model/Edit.h"

namespace lathe
{
class StretchCache;

//==============================================================================
// Tempo and pitch for audio clips (docs/tempo-and-pitch.md): time-stretching that keeps the
// pitch, and pitch-shifting that keeps the tempo, with Signalsmith Stretch (MIT, vendored in
// ThirdParty/signalsmith). A clip that needs it doesn't stretch on the audio thread: its whole
// file is rendered once, in the background, into a cache of 32-bit float WAVs, and the engine
// plays that like any other file. Export and offline render wait for it, so they sound the same.
//==============================================================================

namespace stretch
{
    /** Where rendered audio is kept (made when first needed): the system's cache folder, under
        Lathe/Stretched Audio, unless set. Any thread. */
    File getCacheDirectory();
    /** Tests use a folder of their own. */
    void setCacheDirectory (const File&);
    /** Deletes the oldest renders until the folder is under maxBytes. Any thread. */
    void pruneCache (int64 maxBytes);

    /** What a clip plays instead of its file: the whole file at one stretch and pitch, or, where
        the song's tempo changes under a clip that follows it, just the part the clip plays,
        stretched along the change. */
    struct ClipRender
    {
        File source;
        double ratio = 1.0, semitones = 0.0;
        int64 offset = 0;           // where the clip starts in the render

        bool follows = false;       // along a change of tempo:
        TempoMap song, file;        // the song's tempo under the clip, and how the file goes by (Clip::fileMap); beat 0 is its start
        double beats = 0.0;         // the clip's length
        int64 from = 0;             // where the clip starts in the file

        /** Or does the clip just play its file? */
        bool needed() const noexcept   { return follows || std::abs (ratio - 1.0) > 1.0e-9 || std::abs (semitones) > 1.0e-9; }
    };
    /** For a clip at its place in a song (its tempo at the engine's rate, or any). */
    ClipRender renderFor (const Clip&, const TempoMap& song);
    File cacheFileFor (const ClipRender&);

    /** The cache file for a source file at a stretch (output length / input length) and a pitch
        move in semitones (cents as fractions). The name changes with the source's size and date,
        so a re-recorded file is rendered again. */
    File cacheFileFor (const File& source, double ratio, double semitones);

    /** Stretches and shifts everything the reader holds into a 32-bit float WAV at dest (written
        under another name, then moved, so the cache never holds half a file). The output is
        round(length * ratio) samples long and lines up with the input from its first sample.
        Mono stays mono; more than two channels keep the first two. progress gets 0..1 and
        returns false to stop. Any thread. */
    Result renderFile (AudioFormatReader&, double ratio, double semitones, const File& dest,
                       const std::function<bool (double)>& progress = {});
    Result renderFile (AudioFormatReader&, const ClipRender&, const File& dest, const std::function<bool (double)>& progress = {});
    /** A render that follows a change of tempo, in memory (tests). */
    void renderAlong (const AudioBuffer<float>& in, double sampleRate, const ClipRender&, AudioBuffer<float>& out);

    /** The same, in memory (tests, and short pieces). out gets in's channels and
        round(length * ratio) samples. */
    void renderBuffer (const AudioBuffer<float>& in, double sampleRate, double ratio, double semitones, AudioBuffer<float>& out);

    /** The rendered file for a clip, rendering it now if it isn't in the
        cache (blocking: for a background thread, as joining clips does). Empty on failure, with
        `error` set. Any thread. */
    File ensureRendered (const ClipRender&, AudioFormatManager&, String& error,
                         const std::function<bool (double)>& progress = {});

    /** Guesses the tempo (BPM) of a stretch of audio from where its beats fall: 60 to 200, to a
        hundredth, snapped to a whole number when that fits as well. Prefers the faster of two
        tempos an octave apart when both fit (160, not 80). 0 when it can't tell (silence, too
        short). Any thread. */
    double detectTempo (AudioFormatReader&, int64 start, int64 length);
    /** The same for an audio clip: the part of its file it plays (the whole file if that's
        under 8 seconds). 0 when it can't tell or the file can't be read. */
    double detectClipTempo (const Edit&, const Clip&, AudioFormatManager&);
    /** "rendering 40%", "ready", "failed: ..." or "" (no change to render) for a clip in the song
        as it is: how far the render the engine plays has got. Message thread. */
    String renderState (const Edit&, const Clip&, StretchCache&);
} // namespace stretch

//==============================================================================
/** One source file (or the part a clip plays) rendered. Made by StretchCache; the engine reads
    `audio` once isReady() says so (an acquire of what the render thread released). */
struct StretchedAudio
{
    enum State { rendering = 0, ready = 1, failed = 2 };

    stretch::ClipRender render;
    File source, file;
    std::atomic<int> state { rendering };
    std::atomic<float> progress { 0.0f };
    std::shared_ptr<AudioFileSource> audio;   // set before state becomes ready, never after
    String error;                             // set before state becomes failed

    bool isReady() const noexcept    { return state.load (std::memory_order_acquire) == ready; }
    bool isRendering() const noexcept { return state.load (std::memory_order_acquire) == rendering; }
};

/** The renders the open song uses, and the threads that make them. Lives in the AudioPool. */
class StretchCache : public ChangeBroadcaster
{
public:
    StretchCache();
    ~StretchCache() override;

    /** The render for a source at a stretch and pitch: ready at once if it's in the cache folder,
        else started in the background. Null when there's nothing to do (ratio 1, pitch 0) or the
        file isn't there. Listeners get a change message (on the message thread) as renders finish.
        Message thread or any. */
    std::shared_ptr<StretchedAudio> get (const stretch::ClipRender&);
    std::shared_ptr<StretchedAudio> get (const File& source, double ratio, double semitones);

    /** Forgets renders nothing else holds (a render still running for one stops). */
    void purgeUnused();

    /** Blocks until none of these is rendering. progress gets 0..1 (how far they've got) and
        returns false to stop waiting; returns false if it stopped or one failed (with its error). */
    bool waitFor (const std::vector<std::shared_ptr<StretchedAudio>>&, const std::function<bool (double)>& progress, String& error);

    /** How many renders are running (for the arrangement's "Stretching..."). */
    int numRendering() const;

private:
    void start (const std::shared_ptr<StretchedAudio>&);

    mutable CriticalSection lock;
    std::map<String, std::shared_ptr<StretchedAudio>> entries;
    ThreadPool threads;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);

    JUCE_DECLARE_NON_COPYABLE (StretchCache)
};
} // namespace lathe
