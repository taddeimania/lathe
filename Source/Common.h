#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include <atomic>
#include <bitset>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace lathe
{
using namespace juce;

/** Faders and sends at or below this level are treated as fully off. */
constexpr float kSilenceDb = -70.0f;

inline float dbToGain (float db) noexcept   { return db <= kSilenceDb ? 0.0f : Decibels::decibelsToGain (db); }

/** The fader's scale: 0 (off) .. 1 (+6 dB), with 0 dB at 0.75 and -24 dB at 0.25. Faders, send
    knobs and volume automation (whose curves run on this scale) all use it. */
inline float dbToFaderPos (float db) noexcept
{
    if (db <= kSilenceDb) return 0.0f;
    if (db >= 0.0f)       return 0.75f + 0.25f * jmin (db, 6.0f) / 6.0f;
    if (db >= -24.0f)     return 0.25f + 0.5f * (db + 24.0f) / 24.0f;
    return 0.25f * (db - kSilenceDb) / (-24.0f - kSilenceDb);
}

inline float faderPosToDb (float p) noexcept
{
    p = jlimit (0.0f, 1.0f, p);
    if (p <= 0.0f)  return kSilenceDb;
    if (p >= 0.75f) return (p - 0.75f) / 0.25f * 6.0f;
    if (p >= 0.25f) return (p - 0.25f) / 0.5f * 24.0f - 24.0f;
    return kSilenceDb + p / 0.25f * (-24.0f - kSilenceDb);
}

/** Where Lathe keeps its own files: templates, unsaved sessions, plug-in list. */
inline File getUserDir()
{
    return File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("Lathe");
}
inline File getTemplatesDir()   { return getUserDir().getChildFile ("Templates"); }
inline File getProjectsDir()    { return getUserDir().getChildFile ("Projects"); }
inline File getUnsavedDir()     { return getUserDir().getChildFile ("Unsaved"); }

inline const char* kProjectExtension = ".lathe";
} // namespace lathe
