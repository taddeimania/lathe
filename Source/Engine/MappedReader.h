#pragma once

#include "../Common.h"

namespace lathe
{
/** Reads a memory-mapped WAV, and survives its file going away. Pulling out a disk (or cutting the
    file short) makes the system refuse the mapped memory, which would end Lathe in the middle of a
    read. Here that read gives silence instead, and so does every one after it. Reading is as
    allocation-free as the mapping itself, so it's fine on the audio thread. */
class MappedReader : public AudioFormatReader
{
public:
    /** Null if the file isn't a WAV that can be mapped. Any thread. */
    static std::unique_ptr<MappedReader> open (const File&);

    bool readSamples (int* const* dest, int numDestChannels, int startOffsetInDest, int64 startInFile, int numSamples) override;

    /** The file went away while it was being read: open it again to hear it. */
    bool isLost() const noexcept   { return lost.load (std::memory_order_relaxed); }

private:
    explicit MappedReader (std::unique_ptr<MemoryMappedAudioFormatReader>);

    std::unique_ptr<MemoryMappedAudioFormatReader> mapped;
    std::atomic<bool> lost { false };
};
} // namespace lathe
