#pragma once

#include "ControlMap.h"
#include "../Model/Edit.h"

namespace lathe::control
{
//==============================================================================
// Learning a map (docs/controllers.md): click Map, click something in Lathe, move a control.
// The pure parts, so tests reach them: what a message is, grid fill, endless knobs.
//==============================================================================

/** What a click in learn mode picked. */
struct LearnTarget
{
    /** What a control on the map would do: by position ("track 3 in the box"), so the map works in
        every song. none: only a song mapping can have it (a plug-in parameter that isn't a device knob). */
    ActionSpec action;
    /** For people: "the volume of track 3 in the session box (now "Bass")". */
    String label;
    /** The exact setting, for "this song only" (track, target, return, plug-in, parameter);
        no value: only the map can have it (a slot, Play...). */
    std::optional<SongMapping> song;
    /** Learn it into the song instead of the map. */
    bool songOnly = false;
    /** A fader in Lathe: the control learned is a fader rather than a knob (the label says so). */
    bool fader = false;
};

/** A message a control sends, as learn hears it: a note on or a CC. Note offs (and note ons at
    velocity 0) aren't heard, so a pad learns on its press. */
struct Heard
{
    Control::Message message = Control::Message::cc;
    int channel = 1, number = 0, value = 0;
};
std::optional<Heard> hear (const MidiMessage&);

/** Values from one CC that look like an endless knob's (two's complement steps: 1, 2... up,
    127, 126... down, the same small step again and again) rather than a fader's. */
bool looksEndless (const std::vector<int>& values);

/** Where a control's action points in the session box: (track, row), 1-based. A grid's is where
    it starts. -1 where the action doesn't use one. */
std::pair<int, int> learnPosition (const Control&);

/** Grid fill: `added` (a single control just learned) and `previous` (the control learned before
    it, a single or a grid) do the same thing at different places in the session box. If their
    numbers form a regular grid, the grid that covers both, with the pads between filled in;
    otherwise nothing, and they stay as they are. `without`: the map without those two (the grid
    mustn't take another control's messages). */
std::optional<Control> fillGrid (const Control& previous, const Control& added, const Map& without);
} // namespace lathe::control
