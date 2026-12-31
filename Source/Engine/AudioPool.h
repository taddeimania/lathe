#pragma once

#include "../Common.h"
#include "MappedReader.h"

namespace lathe
{
class StretchCache;

/** Copies a file a megabyte at a time. `progress` gets 0..1 and returns false to stop. On any
    failure (or a stop, "Cancelled.") the copy is deleted. Any thread. */
Result copyFileWithProgress (const File& from, const File& to, const std::function<bool (double)>& progress = {});

/** One audio file, memory-mapped for allocation-free reads on the audio thread. */
struct AudioFileSource
{
    File file;
    std::unique_ptr<MappedReader> reader;
    int64 lengthInSamples = 0;
    int numChannels = 0;
    double sampleRate = 0.0;
};

/** Owns every audio file the project plays, plus their waveform thumbnails.
    Message thread only, except that the engine reads through the readers. */
class AudioPool
{
public:
    AudioPool();
    ~AudioPool();

    AudioFormatManager formats;

    /** Audio clips' tempo and pitch: their files rendered stretched and shifted (Stretch.h). */
    StretchCache& getStretches() noexcept   { return *stretches; }

    /** Returns the mapped source for a WAV file, opening it on first use. */
    std::shared_ptr<AudioFileSource> get (const File&);

    /** Waveform overview for drawing. Loads in the background; listeners get a change message. */
    AudioThumbnail& getThumbnail (const File&);

    /** The file has turned up, or changed: it and its waveform are read again. */
    void refresh (const File&);

    /** Copies an audio file into the project's Audio folder as a WAV at the project
        sample rate (converting format and rate if needed). Returns the new file.
        `progress` gets 0..1 as it goes and returns false to stop (nothing is left behind, and
        `error` says it was cancelled). Any thread: it doesn't touch the pool's sources. */
    File importFile (const File& source, const File& audioDir, double sampleRate, String& error,
                     const std::function<bool (double)>& progress = {});

    /** As importFile, for a file that's often brought in again (a Drum Sampler kit's samples):
        a copy already in audioDir (the same name and the same bytes) is used again. A file already
        inside audioDir is returned as it is. Message thread or any. */
    File importOnce (const File& source, const File& audioDir, double sampleRate, String& error);

    /** Drops sources no longer referenced by anything but the pool. */
    void purgeUnused();

private:
    std::unique_ptr<StretchCache> stretches;
    AudioThumbnailCache thumbnailCache { 200 };
    std::map<String, std::shared_ptr<AudioFileSource>> sources;
    std::map<String, std::unique_ptr<AudioThumbnail>> thumbnails;
};
} // namespace lathe
