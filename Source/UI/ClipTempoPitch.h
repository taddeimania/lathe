#pragma once

#include "Widgets.h"

namespace lathe
{
//==============================================================================
// Tempo and Pitch for an audio clip (docs/tempo-and-pitch.md): the clip's own tempo (typed in
// or detected), whether it follows the song's tempo, its pitch in semitones and cents, and its
// key, with Match Song Key. The assistant's clip_tempo_pitch does the same.
//==============================================================================

/** Opens the Tempo and Pitch panel for a clip, pointing at screenArea. */
void showClipTempoPitch (AppContext&, int trackId, int clipId, Rectangle<int> screenArea);

/** The clip menu's Follow Song Tempo: on (detecting the clip's tempo first if it isn't known)
    or off. One undo step. Returns false, with a message in ctx.showStatus, if the tempo can't
    be found. */
bool toggleFollowSongTempo (AppContext&, int trackId, int clipId);

/** The clip menu's Match Song Key: moves the pitch so the clip's key lands on the song's key
    where it starts. One undo step. False (and a message) if either key isn't known. */
bool matchSongKey (AppContext&, int trackId, int clipId);

/** What the clip's title bar shows about its tempo and pitch: "160 > 143 BPM  -3 st", or
    empty for a clip without them. */
String tempoPitchBadge (const Edit&, const Clip&);
} // namespace lathe
