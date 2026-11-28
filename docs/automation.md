# Automation

Automation moves a control over the song: a fade-out at the end, a vocal ride, a guitar that comes up for the solo, a pan sweep, a part muted for one verse, more reverb on the last chorus. You draw it as a line of points under the track, and from then on the control follows the line as the song plays.

Every track, return and group bus, and the master, can have lanes for its **volume**, **pan** and **mute** (the master has no mute lane). Audio and MIDI tracks also have a lane for each **send**.

## Show a track's lanes

- Click **A** in the track's header. A track without lanes opens on an empty **Volume** lane.
- For a return, a group bus or the master: right-click its fader, pan or a send knob in the mixer and choose **Show Automation**. Their lanes appear at the bottom of the arrangement.
- Click the name at the top of a lane to choose what it drives. Lanes that already have points are marked with a dot. **Add Another Lane** opens a second row under the track; **Hide This Lane** hides it. Its points stay, and so does what they do.

The **A** button turns the track's colour when the track has automation, even while its lanes are hidden.

## Draw and edit

| | |
|---|---|
| Click empty space | Adds a point there. Points land on the grid; hold Cmd/Ctrl to put one anywhere. |
| Drag a point | Moves it, with a readout of where it is ("bar 17.3  -6.0 dB"). Shift keeps it to one direction. Selected points move together and never pass the points beside them. |
| Double-click a point | Deletes it. |
| Drag on empty space | Selects the points in the box. Shift-click adds a point to the selection. |
| Delete or Backspace | Deletes the selected points. Cmd/Ctrl+A selects all of them; Escape selects none. |
| Alt-drag between two points | Bends that stretch into a curve: up starts fast, down starts slow. |
| Right-click | **Straight**, **Curve** or **Step** for the stretch under the pointer (Step holds the value, then jumps). Also: delete points, turn the lane off or on, re-enable it, clear it, hide it. |

Every gesture is one step in Edit > Undo and in the Undo History.

A new lane starts with a point at the beginning that holds the control's current value, so adding points later in the song doesn't change what plays before them. Before a lane's first point and after its last, the lane holds that point's value. Volume and send lanes run on the fader's scale: a straight line between two points sounds like pushing the fader up or down steadily.

## While it plays

- **The control follows the lane.** The fader moves as the song plays; when it's stopped, the fader shows the lane's value at the playhead. A small dot beside the fader (and beside pan and send knobs in the mixer) shows that the lane is in charge.
- **Moving the control takes over.** Grab an automated fader, knob or mute button and the lane is **overridden**: the control plays as you set it, the lane goes grey, and the dot becomes a hollow ring. Click the ring, the ↺ on the lane's header, or **↺ Automation** in the transport (it's there whenever something is overridden) to put the lanes back in charge. Drawing on a lane re-enables it too.
- **On / off:** each lane's header has an **On** button. Off, the lane is kept but the control's own setting plays.
- Overrides aren't saved and aren't undo steps. Opening the song again puts every lane back in charge.
- Steps and jumps take 3 ms, so nothing clicks.

## Exporting and the AI assistant

Exports, stems, Bounce Group, Compare and the assistant's `analyze_mix` and `compare_mix` play the song as you hear it: lanes play, and an overridden or switched-off lane plays the control's own setting. The export window says when that's the case, with a **Re-enable** button. Automation lands on the exact sample it was drawn on, with plug-in delay compensation and on every number of processing cores.

The assistant sees each track's lanes (`describe_track`) and writes them with `edit_session`: a ramp, such as a fade-out over the last four bars, or a list of points. Writing a lane re-enables it. See [The AI assistant](ai-assistant.md).

## Sharing a song with automation

Songs with automation need Lathe 0.17 or newer. Everyone in the band should update (Lathe > Check for Updates):

- An older Lathe can open the song, but it doesn't play the lanes, and saving would drop them. Lathe Cloud turns away pushes from older Lathes to a song with automation, so they can't remove the lanes for everyone. The message tells them to update. Their changes wait on their computer and push normally once they have.
- A copy someone made before they updated doesn't count as deleting the lanes when it's merged.
- In a push's summary, automation shows per track: "volume automation added (bars 65-69, 3 points)", "pan automation changed in bars 12-14". Which lanes you have open is yours alone, and never a change or a conflict.
- If you and a bandmate change the same lane, Lathe asks which to keep, as for any other conflict. Different lanes on the same track merge.
