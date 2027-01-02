# Automation

Automation moves a control over the song: a fade-out at the end, a vocal ride, a guitar that comes up for the solo, a pan sweep, a part muted for one verse, more reverb on the last chorus. You draw it as a line of points under the track, and from then on the control follows the line as the song plays.

Every track, return and group bus, and the master, can have lanes for its **volume**, **pan** and **mute** (the master has no mute lane). Audio and MIDI tracks also have a lane for each **send**. And any of them can have a lane for a knob on one of its **plug-ins**: Lathe's own devices and VST3s, including plug-ins that run separately (since 0.17.1).

![Two volume lanes: a fade-in and a dip on the Drums, and on the Bass a slow rise with an LFO riding on it.](https://getlathe.app/img/daw/daw-automation.jpg)

## Show a track's lanes

- Click **A** in the track's header. A track without lanes opens on an empty **Volume** lane.
- For a return, a group bus or the master: right-click its fader, pan or a send knob in the mixer and choose **Show Automation**. Their lanes appear at the bottom of the arrangement.
- Click the name at the top of a lane to choose what it drives. Lanes that already have points are marked with a dot. Plug-ins are below the mix controls: pick the plug-in, then the knob.
- On a Lathe device's panel, right-click a knob and choose **Show Automation**. **Add Another Lane** opens a second row under the track; **Hide This Lane** hides it. Its points stay, and so does what they do.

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

To move or copy a stretch of a ride along with its clips, [select a range](arranging.md#selecting-a-range) of bars on the track: cut, copy, paste and delete take its lanes' points and LFO regions with them.

A new lane starts with a point at the beginning that holds the control's current value, so adding points later in the song doesn't change what plays before them. Before a lane's first point and after its last, the lane holds that point's value. Volume and send lanes run on the fader's scale: a straight line between two points sounds like pushing the fader up or down steadily.

## LFO regions

Instead of drawing a pattern point by point, let part of a lane move by itself. Pick some bars on any lane (drag across empty space: the bars you drag over are highlighted, on the grid), right-click and choose **Add LFO**. Without a picked range, it goes on the bar under the pointer. That stretch becomes an LFO region: a coloured block with its waveform drawn over the lane (since 0.26.0).

**It rides on the line.** The value you've drawn under the region is the LFO's centre, so the two work together: draw a slow filter rise across eight bars, put a 1/8 triangle over it, and the filter wobbles on its way up. The LFO never takes the control past its own range.

Click the strip along the top of a region to open its settings:

| | |
|---|---|
| **Shape** | Sine, Triangle, Saw Up, Saw Down, Square (with a **Width**: how much of each cycle it spends up), Random Steps (a new value each cycle, like sample and hold) and Smooth Random (glides from one random value to the next). Each shape has its own colour. |
| **Rate** | Tied to the tempo, from 1/32 to 8 bars, each also dotted or triplet; or **Free**, in Hz (0.01 to 40). Bars follow the song's time signature. |
| **Depth** | How far it moves, as a part of the control's whole range, from one extreme to the other. |
| **Phase** | Where in its cycle it starts. |
| **Moves** | Around the line (both ways), above it only, or below it only. |
| **Re-roll** | New random values for the random shapes. |
| **Flatten to Points** | Turns the region into ordinary points that play it closely (steps, on mute or a switch) and removes the region, so you can edit it by hand. |
| **Remove** | Takes the region away; the line under it plays as drawn. |

- Drag the strip along its top to move a region, and its left or right edge to make it shorter or longer. Regions land on the grid (Cmd/Ctrl: anywhere) and stop at their neighbours; an LFO added over another one replaces that part of it. The waveform starts at the region's start, so it moves with it.
- The points under a region are still the line: drag them as usual.
- The lane's right-click menu also has **Edit LFO**, **Re-roll LFO**, **Flatten LFO to Points** and **Remove LFO** for the region under the pointer. **Clear Lane** clears its regions too.
- Every change is one step in Edit > Undo; a slider drag is one step.
- **Mute and switches step.** On a mute lane, or a plug-in's switch or menu, the LFO snaps to the control's values, so a square on mute is a stutter (that's what Add LFO gives you on a mute lane). Each step takes the same 3 ms as a drawn one, so nothing clicks; on a fader or a knob, the jumps in a square, a saw or random steps take 3 ms too, and the LFO fades in and out over 3 ms at the region's edges.
- **It plays the same every time.** An LFO is worked out from where the song is, not from how long it has been playing: a loop starts it again from the same place in its cycle, jumping the playhead lands on the right value, and exports, stems and bounces play exactly what you hear, on any number of processing cores. Random shapes take their values from the region's seed, so they repeat too, until you re-roll.

## Plug-in knobs

A plug-in lane runs from the knob's lowest setting at the bottom to its highest at the top, on the knob's own scale, and the readout shows its own units ("2.5 kHz", "-6.0 dB", "Saw"). A switch or a menu (a wave shape, a filter type) always steps from one choice to the next.

- The lane stays on its plug-in when you move the plug-in along the chain, and when you switch it to run separately or back.
- **Removing a plug-in removes its lanes.** Undo brings the plug-in back with them.
- A lane whose plug-in isn't installed on this computer is kept and listed as "(not here)". It plays again on a computer that has the plug-in.
- Lathe sets the knob every 64 samples (about 1.3 ms), always at the same places in the song, so the sound doesn't depend on your buffer size, on exporting or on how many cores are used. A step lands on that grid; the plug-in smooths its own controls as it does when you turn them.
- Turn a lane off and the knob stays where the lane left it (there's no separate setting under it, as there is for a fader).

## The tempo lane

The song's tempo can change over time, in steps or gradually (since 0.30.0). There's one Tempo lane for the whole song; tracks don't have their own. It sits under the bar numbers and stays there while the tracks scroll. **View > Tempo Lane** shows or hides it. A song that has tempo changes shows it already.

![The Tempo lane: 96 BPM for four bars, then 104.](https://getlathe.app/img/daw/daw-tempo-lane.jpg)

- **Click where the tempo should change.** The song plays at the new tempo from there on, and as before up to there. Points land on the grid and on whole BPM; hold Cmd/Ctrl for anywhere, and tenths.
- **For a gradual change,** right-click between two points and choose **Straight** or **Curve** instead of **Step**. Alt-drag between them bends it.
- **To type a tempo,** right-click a point and choose **Type the BPM...**
- The rest works as on any lane: drag points, double-click to delete one, select with a box, Delete, one undo step each. The lane zooms to the tempos the song uses. A drag changes the song when you let go.
- **On** in its header turns the changes off to hear the song at its single tempo. Their points stay.
- There are no LFOs on it, and [selecting a range](arranging.md#selecting-a-range) of bars leaves it alone, since the tempo belongs to the song.

**The tempo box** in the transport shows the tempo at the playhead. Changing it, by typing, dragging, tapping, from a controller or through the assistant, changes the part of the song you're in: at bar 40, typing 130 sets the change that started that part to 130. On a gradual change, it sets the tempo the change starts from. A song without tempo changes has one tempo, as before.

What follows the changes:

| | |
|---|---|
| MIDI, key changes, the loop, comments, automation points | Stay on their bars. |
| Audio that [follows the song's tempo](tempo-and-pitch.md) | Is stretched along the changes, so its beats stay on the song's. |
| Other audio, like most recordings | Is never stretched. It plays as recorded, and covers more bars where the song is faster. Moving it to a faster or slower part changes its length on the timeline, not its sound. |
| The metronome, the count-in, recording | Click along the changes; the count-in is at the tempo where recording starts. Notes land on the beats you played them on. |
| LFOs | Follow when their rate is tied to the tempo. A rate in Hz stays the same. |
| Plug-ins | Are told the tempo at the playhead for every audio block. A plug-in that works out its own timing hears of a jump up to one block late. A delay tied to the tempo glides with a gradual change, which can bend its pitch. |
| The [Launch view](launch.md#when-the-tempo-changes) | Follows too. |
| Exports, stems, Compare | Play the same changes. |

A song with tempo changes needs Lathe 0.30.0. Older versions refuse to open it (it's format 4), and Lathe Cloud turns away their pushes to it. Without tempo changes, a song still opens in the versions it did. If you and a bandmate both change the tempo, Lathe asks which to keep.

## While it plays

- **The control follows the lane.** The fader moves as the song plays; when it's stopped, the fader shows the lane's value at the playhead. A small dot beside the fader (and beside pan and send knobs in the mixer, and knobs on Lathe's device panels) shows that the lane is in charge. A VST3's own window moves its knobs too, but can't show the dot.
- **Moving the control takes over.** Grab an automated fader, knob or mute button (on a device panel, or in a VST3's own window) and the lane is **overridden**: the control plays as you set it, the lane goes grey, and the dot becomes a hollow ring. Click the ring, the ↺ on the lane's header, or **↺ Automation** in the transport (it's there whenever something is overridden) to put the lanes back in charge. Drawing on a lane re-enables it too.
- **On / off:** each lane's header has an **On** button. Off, the lane is kept but the control's own setting plays.
- Overrides aren't saved and aren't undo steps. Opening the song again puts every lane back in charge.
- Steps and jumps take 3 ms, so nothing clicks.

## Exporting and the AI assistant

Exports, stems, Bounce Group, Compare and the assistant's `analyze_mix` and `compare_mix` play the song as you hear it: lanes play, and an overridden or switched-off lane plays the control's own setting. The export window says when that's the case, with a **Re-enable** button. Automation lands on the exact sample it was drawn on, with plug-in delay compensation and on every number of processing cores.

The assistant sees each track's lanes (`describe_track`) and writes them with `edit_session`: a ramp, such as a fade-out over the last four bars, or a list of points. Writing a lane re-enables it. It works with LFO regions the same way you do (`set_lfo`: add, edit, move, remove, flatten and re-roll), and `describe_track` lists each lane's regions with their settings. See [The AI assistant](ai-assistant.md).

## Sharing a song with automation

Songs with automation need Lathe 0.17 or newer. Everyone in the band should update (Lathe > Check for Updates):

- An older Lathe can open the song, but it doesn't play the lanes, and saving would drop them. Lathe Cloud turns away pushes from older Lathes to a song with automation, so they can't remove the lanes for everyone. The message tells them to update. Their changes wait on their computer and push normally once they have.
- A copy someone made before they updated doesn't count as deleting the lanes when it's merged.
- In a push's summary, automation shows per track: "volume automation added (bars 65-69, 3 points)", "pan automation changed in bars 12-14", "Poly Synth › Cutoff automation added".
- Songs with plug-in lanes need Lathe 0.17.1 to push (0.17.0 keeps the lanes, but its saves lose the tags they find their plug-ins by). Which lanes you have open is yours alone, and never a change or a conflict.
- If you and a bandmate change the same lane, Lathe asks which to keep, as for any other conflict. Different lanes on the same track merge.
- Songs with LFO regions need Lathe 0.26.0. Older Lathes would play the lanes without them and drop them when they save, so they refuse to open the song (it's format 3) and Lathe Cloud turns away their pushes to it. A song without LFO regions still opens in Lathe 0.17 and newer. A change to a region is a change to its lane: "volume LFO added in bars 9-12".
