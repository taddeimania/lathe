# Control surfaces

A control surface is a box of pads, buttons, faders and knobs that plays Lathe's [Launch view](launch.md) with your hands. Lathe works with three out of the box:

- **Akai APC mini mk2:** 8 x 8 pads, 9 faders
- **Akai APC Key 25 mk2:** 8 x 5 pads, 8 knobs and a 25-key keyboard
- **Novation Launchpad Pro MK3:** 8 x 8 pads, with buttons all round

Plug one in and it lights up. There's nothing to set up.

## Turning one on or off

**Settings > Control surfaces** lists the surfaces that are plugged in, each with an on/off switch. While a surface is off, its pads are dark and its MIDI port is an ordinary MIDI input again. Lathe remembers the choice on this computer.

While a surface is on, its control port is left out of every track's **All** MIDI input, so pressing a pad doesn't also play a note. Keyboards are separate ports and stay ordinary MIDI inputs: the APC Key 25 mk2's keys, and the Launchpad Pro MK3's Note, Chord and Custom modes, play the armed or selected track as any keyboard does. If you do want a track to hear the pads as notes, pick the APC's port by name in the track's input menu.

## The session box

The pads show part of the grid: 8 tracks by 8 scenes on the APC mini mk2, and 8 by 5 on the APC Key 25 mk2. That part is the **session box**. The Launch view draws it as a coloured outline with the surface's name. With both surfaces plugged in, each has its own box and colour.

On an APC, hold **Shift** and press the arrow buttons to move the box one track or one scene at a time. On the Launchpad Pro MK3 the arrows move it on their own, and Shift and an arrow moves it a whole page. It stays inside the song.

## What the pads show

| Pad | Means |
|---|---|
| The clip's colour | A clip |
| The clip's colour, pulsing | It's playing |
| The clip's colour, blinking | It starts at the next launch point |
| Red, pulsing | Recording into this slot |
| Dim red | An empty slot on an armed track: press it to record |
| Off | An empty slot |

The colours are matched to the nearest of the APC's own 128 colours, so they're close to Lathe's but not exact.

The scene buttons light up while a clip in that row plays, and blink while one is about to start. The track buttons light up to show what they act on: a playing track in Clip Stop mode, or a soloed, muted, armed or selected track in the other modes. Hold Shift and the buttons show the Shift choices instead: which mode is on, and which arrows can still move the box.

## APC mini mk2

- **Pads:** launch the clip in that slot. An empty slot stops its track, or records into it if the track is armed. Launching works as clicking does in the Launch view, on the next launch point.
- **Scene buttons** (the column on the right): launch that row.
- **Track buttons** (the row along the bottom): stop that track's clip. Pick what they do instead with Shift and a scene button:
  - **Shift + Clip Stop:** stop the track's clip (the starting choice)
  - **Shift + Solo:** solo the track
  - **Shift + Mute:** mute the track
  - **Shift + Rec Arm:** arm the track
  - **Shift + Select:** select the track
  - **Shift + Stop All Clips:** stop every clip
  - **Shift + Drum** and **Shift + Note** switch the APC's own pad modes, which play notes. Lathe leaves those alone.
- **Shift + the four arrow track buttons:** move the session box.
- **Faders 1 to 8:** the volume of the 8 tracks in the box. **Fader 9** is the master. Shift and the other four track buttons change what faders 1 to 8 do:
  - **Shift + Volume:** each track's volume (the starting choice)
  - **Shift + Pan:** each track's pan
  - **Shift + Send:** each track's send to the first return. Press Shift + Send again for the next return.
  - **Shift + Device:** knobs 1 to 8 of the selected track's first device. Press Shift + Device again for the next device on that track.

## APC Key 25 mk2

- **Pads** and **scene buttons:** as on the APC mini mk2, with 5 rows.
- **Track buttons** (the row under the pads): the same choices, picked with **Shift + a scene button** (Clip Stop, Solo, Mute, Rec Arm, Select).
- **Shift + the four arrow track buttons:** move the session box.
- **Stop All Clips**, **Play** and **Record:** what they say. Play stops when Lathe is playing.
- **Knobs 1 to 8:** the volume of the 8 tracks in the box. **Shift + Volume, Pan, Send or Device** (the other four track buttons) picks what they do, as the APC mini mk2's faders do.
- **The keyboard** is an ordinary MIDI keyboard.

## Launchpad Pro MK3

Lathe uses the Launchpad's DAW mode, the mode Novation made for music software: Lathe has the Session layout, and the Launchpad's own Note, Chord, Custom and Sequencer modes still work as they always do. Press **Session** to come back to the clips.

- **Pads:** launch the clip in that slot, as on the APCs. An empty slot stops its track, or records into it on an armed track.
- **The > buttons** (the column on the right): launch that row.
- **The arrows** (up and down at the top left, left and right along the top): move the session box. **Shift** + an arrow moves it 8 at a time.
- **Track Select** (the row just under the pads): select that track. Press a mode button in the row below to change what they do, and press it again to go back to selecting:
  - **Record Arm:** arm the track
  - **Mute:** mute the track
  - **Solo:** solo the track
  - **Stop Clip:** stop the track's clip
- **Play** and **Record:** what they say. Play stops when Lathe is playing.
- **Shift +** the printed second functions: **Undo** (Record Arm), **Redo** (Mute), **Click** (Solo: the metronome), **Tap** (Sends: tap the tempo). **Shift + Stop Clip** stops every clip.
- Volume, Pan, Device, Clear, Duplicate, Quantise and Fixed Length do nothing in Lathe yet.

The pads show the same states as on the APCs: the clip's colour, pulsing while it plays and flashing while it waits to start; red pulsing while it records; dark red on an armed track's empty slots. The > buttons and the mode buttons light green. When you switch a Launchpad off in Settings, or quit Lathe, its lights go dark and it leaves DAW mode.

## Faders pick up

When a fader's track changes (you move the box, pick another fader mode, open another song, or move that track's fader with the mouse), the fader does nothing until you move it past the track's current level. Then it takes over. So levels never jump when you touch a fader. The APC Key 25 mk2's knobs turn without end and always move the level from where it is, so they never need to pick up.

## Undo and automation

A fader or knob on a surface counts the same as dragging the control in Lathe. A move becomes one undo step once you let it rest. If the control has an automation lane playing, moving it overrides the lane from there, and the dot beside the control turns into a ring. Mute, solo and arm aren't undo steps, the same as when you click them.

## The assistant

The [AI assistant](ai-assistant.md) sees which surfaces are plugged in, whether each is on, and where its session box is (`describe_session`, and `launch_view` with action `surfaces`). It can switch a surface on or off and move its box, the same as you can.

## Controller maps

Each surface works through a **controller map**: a small JSON file that says what each pad, button, fader and knob does, and what to send back to light it. The two APC maps ship inside Lathe. A later version of Lathe will let you make your own map for any controller, by moving a control and clicking what it should do.

A map has:

- `format`: the map format number (1). A map from a newer Lathe is refused with a reason.
- `name` and `id`: the controller's name, and a tag for it.
- `ports`: the MIDI port names it matches (`in`, and `out` for the lights). `*` matches anything, and case doesn't matter.
- `modes`: named groups of choices and where each starts, such as `"buttons": "clip_stop"`.
- `hello` and `goodbye`: bytes to send when the surface starts and stops, in hex.
- `controls`: each one's MIDI message (`midi` note or cc, `channel`, `number`), its `kind` (button, fader, knob, or endless for a knob that turns without end), its `action`, an optional `shift` action, optional actions `by_mode`, and optional `lights`. A grid of pads is one control with `columns`, `rows`, `column_step` and `row_step`.

An action is a name, or an object with `do` and its target. Targets go by position, so one map works in every song: `"track": 3` is the third track in the session box, and `"selected"` and `"master"` also work. A pad in a grid acts on its own column and row.

| Action | Does |
|---|---|
| `play`, `stop`, `record`, `loop`, `metronome`, `tap_tempo`, `undo`, `redo` | The transport |
| `launch_slot`, `launch_scene`, `stop_track`, `stop_all`, `back_to_arrangement` | The Launch view |
| `move_box` | Moves the session box (`columns`, `rows`) |
| `volume`, `pan`, `send` | A track's level (faders and knobs) |
| `mute`, `solo`, `arm`, `select` | A track's buttons |
| `device_knob` | Knob 1 to 8 (`knob`) of the selected track's chosen device |
| `shift` | Shift, while held |
| `set_mode` | Picks a mode (`group`, `value`) |

This is part of the APC mini mk2's map. It shows the grid of pads, one track button with its choices, and the master fader:

```json
{
  "format": 1,
  "id": "apc-mini-mk2",
  "name": "APC mini mk2",
  "ports": { "in": ["APC mini mk2", "*APC mini mk2 Contr*"], "out": ["APC mini mk2", "*APC mini mk2 Contr*"] },
  "modes": { "buttons": "clip_stop", "faders": "volume" },
  "hello": ["F0 47 7F 4F 60 00 04 00 01 00 00 F7"],
  "controls": [
    { "label": "Pads", "midi": "note", "channel": 1, "number": 56, "kind": "button",
      "columns": 8, "rows": 8, "column_step": 1, "row_step": -8,
      "action": "launch_slot", "lights": { "style": "apc_mk2_rgb" } },
    { "label": "Track 1", "midi": "note", "channel": 1, "number": 100, "kind": "button",
      "action": { "do": "stop_track", "track": 1 },
      "shift": { "do": "set_mode", "group": "faders", "value": "volume" },
      "mode_group": "buttons",
      "by_mode": { "solo": { "do": "solo", "track": 1 }, "mute": { "do": "mute", "track": 1 } },
      "lights": { "off": 0, "on": 1, "blink": 2 } },
    { "label": "Master fader", "midi": "cc", "channel": 1, "number": 56, "kind": "fader",
      "action": { "do": "volume", "track": "master" } }
  ]
}
```

## If a surface isn't found

Lathe finds surfaces by their MIDI port names, which differ a little between macOS, Windows and Linux. If yours is plugged in but doesn't appear in Settings > Control surfaces, please report it with **Help > Report a Problem...**, with the MIDI input names Settings shows, so the next version knows them.
