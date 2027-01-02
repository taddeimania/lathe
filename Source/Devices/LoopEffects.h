#pragma once

#include "Device.h"

namespace lathe::devices
{
/** Loop Effects: the four knobs on each of the looper's rings (docs/looper-engine.md). Filter, Echo and
    Space are this device's sound. Fade isn't a sound of its own: the looper reads it from here
    (Engine, Ring), so it has the automation, MIDI mapping and presets every device's knobs have. */
namespace loopfx
{
    constexpr const char* kId = "loopeffects";
    constexpr const char* kName = "Loop Effects";
    constexpr const char* kFilter = "filter";   // -1 (dark) .. 0 (off) .. 1 (thin)
    constexpr const char* kEcho = "echo";       // 0..1
    constexpr const char* kSpace = "space";     // 0..1
    constexpr const char* kFade = "fade";       // 0..kMostFade: what older layers lose each time round
    constexpr float kMostFade = 0.5f;
}

std::unique_ptr<Device> makeLoopEffects();
} // namespace lathe::devices
