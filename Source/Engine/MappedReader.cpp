// Before any header: Ubuntu's compiler turns this on by itself, and it swaps siglongjmp for a
// version ThreadSanitizer can't see, so the thread check thinks we never left the signal handler.
#if defined (__linux__)
 #undef _FORTIFY_SOURCE
#endif

#include "MappedReader.h"

#if JUCE_WINDOWS
 #include <windows.h>
#else
 #include <csetjmp>
 #include <csignal>
#endif

namespace lathe
{
namespace
{
#if JUCE_WINDOWS
void prepare() {}

/** False if the mapped memory couldn't be read. (Nothing here may need destroying: __try.) */
bool readOrFail (AudioFormatReader* r, int* const* dest, int channels, int offset, int64 start, int num)
{
    __try
    {
        r->readSamples (dest, channels, offset, start, num);
        return true;
    }
    __except (GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}
#else
// Where this thread goes back to if the read it's in fails; null when it isn't in one.
thread_local sigjmp_buf* backTo = nullptr;
struct sigaction before {};

void onBusError (int sig, siginfo_t* info, void* context)
{
    if (auto* to = backTo)
    {
        backTo = nullptr;
        siglongjmp (*to, 1);
    }
    // Not one of ours: a real crash, for whoever handled them before (Lathe's crash report).
    if ((before.sa_flags & SA_SIGINFO) != 0 && before.sa_sigaction != nullptr)
        before.sa_sigaction (sig, info, context);
    else if (before.sa_handler != SIG_DFL && before.sa_handler != SIG_IGN)
        before.sa_handler (sig);
    else
    {
        std::signal (sig, SIG_DFL);
        std::raise (sig);
    }
}

/** Called for every file that's opened, so it's still there if something else (the crash reports,
    a plug-in) has put a handler of its own in since. */
void prepare()
{
    static std::mutex m;
    const std::lock_guard<std::mutex> lock (m);
    struct sigaction now {};
    if (sigaction (SIGBUS, nullptr, &now) != 0 || ((now.sa_flags & SA_SIGINFO) != 0 && now.sa_sigaction == onBusError))
        return;
    before = now;
    struct sigaction ours {};
    ours.sa_sigaction = onBusError;
    ours.sa_flags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK;   // (NODEFER: it leaves by jumping out)
    sigemptyset (&ours.sa_mask);
    sigaction (SIGBUS, &ours, nullptr);
}

/** False if the mapped memory couldn't be read. JUCE's reader only copies samples, so jumping out
    of it leaves nothing behind. */
bool readOrFail (AudioFormatReader* r, int* const* dest, int channels, int offset, int64 start, int num)
{
    sigjmp_buf here;
    if (sigsetjmp (here, 0) != 0)
        return false;
    backTo = &here;
    std::atomic_signal_fence (std::memory_order_seq_cst);
    r->readSamples (dest, channels, offset, start, num);
    std::atomic_signal_fence (std::memory_order_seq_cst);
    backTo = nullptr;
    return true;
}
#endif
} // namespace

std::unique_ptr<MappedReader> MappedReader::open (const File& file)
{
    WavAudioFormat wav;
    std::unique_ptr<MemoryMappedAudioFormatReader> r (wav.createMemoryMappedReader (file));
    if (r == nullptr || ! r->mapEntireFile() || r->getMappedSection().isEmpty())
        return {};
    prepare();
    return std::unique_ptr<MappedReader> (new MappedReader (std::move (r)));
}

MappedReader::MappedReader (std::unique_ptr<MemoryMappedAudioFormatReader> r)
    : AudioFormatReader (nullptr, r->getFormatName()), mapped (std::move (r))
{
    sampleRate = mapped->sampleRate;
    bitsPerSample = mapped->bitsPerSample;
    lengthInSamples = mapped->lengthInSamples;
    numChannels = mapped->numChannels;
    usesFloatingPointData = mapped->usesFloatingPointData;
    metadataValues = mapped->metadataValues;
}

bool MappedReader::readSamples (int* const* dest, int numDestChannels, int startOffsetInDest, int64 startInFile, int numSamples)
{
    if (! isLost() && readOrFail (mapped.get(), dest, numDestChannels, startOffsetInDest, startInFile, numSamples))
        return true;
    lost.store (true, std::memory_order_relaxed);
    for (int ch = 0; ch < numDestChannels; ++ch)
        if (dest[ch] != nullptr)
            zeromem (dest[ch] + startOffsetInDest, sizeof (int) * (size_t) numSamples);
    return true;   // silence, not a failure
}
} // namespace lathe
