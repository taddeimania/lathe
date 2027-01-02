#pragma once

#include <algorithm>

/** Where things go in the Loop view, for its size and how many rings there are.

    The Input column stays at the left and the rings fill the rest, as wide as they fit; too many for
    the window, and they scroll sideways. What's under each ring gives way when the view gets short (a
    tall device panel, a small window): first the strip that shows when the loops meet, then the row of
    layers, then the volume, then the knobs, then the ring gets smaller. Shorter than that, and the view scrolls.

    Plain numbers, no JUCE, so the tests can check it without a window. */
namespace lathe::looplayout
{
constexpr int toolbar = 32, gap = 6, margin = 8, scrollBar = 10;
constexpr int inputWidth = 176;
constexpr int cardMin = 196, cardMax = 300;
constexpr int header = 24, menusRow = 28, layersRow = 20, buttonsRow = 28, knobsRow = 46, volumeRow = 24;
constexpr int ringComfortable = 140, ringMinimum = 104, ringMost = 260;
constexpr int stripHeader = 18, stripRow = 16;

constexpr int stripHeight (int rings)   { return stripHeader + rings * stripRow + 8; }

struct Plan
{
    int cardWidth = cardMin, cardHeight = 0;
    int contentWidth = 0;                 // all the rings; wider than the space for them: they scroll
    bool scrollsSideways = false, scrollsDown = false;
    bool strip = true, layers = true, knobs = true, volume = true;
    int ring = ringComfortable;           // its diameter, ticks included

    /** What's in a card besides the ring. */
    int rows() const   { return header + menusRow + (layers ? layersRow : 0) + buttonsRow + (knobs ? knobsRow : 0) + (volume ? volumeRow : 0) + 10; }
};

inline Plan plan (int width, int height, int rings)
{
    Plan p;
    rings = std::max (1, rings);
    const int space = std::max (0, width - 2 * margin - inputWidth - gap);
    p.cardWidth = std::clamp ((space - (rings - 1) * gap) / rings, cardMin, cardMax);
    p.contentWidth = rings * p.cardWidth + (rings - 1) * gap;
    p.scrollsSideways = p.contentWidth > space;

    const int below = height - toolbar - 2 * margin - (p.scrollsSideways ? scrollBar : 0);
    auto room = [&] { return below - (p.strip ? stripHeight (rings) + gap : 0) - p.rows(); };
    if (room() < ringComfortable) p.strip = false;
    if (room() < ringComfortable) p.layers = false;
    if (room() < ringComfortable) p.volume = false;
    if (room() < ringComfortable) p.knobs = false;
    p.ring = std::clamp (std::min (room(), p.cardWidth - 12), ringMinimum, ringMost);
    p.cardHeight = p.rows() + p.ring;
    p.scrollsDown = p.cardHeight > below;
    return p;
}
} // namespace lathe::looplayout
