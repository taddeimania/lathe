# Control surfaces

A control surface is a box of pads, buttons, faders and knobs that plays Lathe's [Launch view](launch.md) with your hands. Lathe works with three out of the box:

- **Akai APC mini mk2:** 8 x 8 pads, 9 faders
- **Akai APC Key 25 mk2:** 8 x 5 pads, 8 knobs and a 25-key keyboard
- **Novation Launchpad Pro MK3:** 8 x 8 pads, with buttons all round

Plug one in and it lights up. There's nothing to set up.

Any other MIDI controller can play Lathe too, with a map of your own: see [Making your own map](#making-your-own-map).

## Picking a map

**Settings > Control surfaces** lists every MIDI controller that's plugged in, built in or not. Each one has a menu: a built-in map, one of your own, or **No map**, which makes it an ordinary MIDI input again (its pads go dark). Lathe remembers the choice on this computer. Beside the menu, **Map** starts learning (see below) and **Edit...** opens the map's list of controls.

While a built-in map is on, its control port is left out of every track's **All** MIDI input, so pressing a pad doesn't also play a note. Keyboards are separate ports and stay ordinary MIDI inputs: the APC Key 25 mk2's keys, and the Launchpad Pro MK3's Note, Chord and Custom modes, play the armed or selected track as any keyboard does. If you do want a track to hear the pads as notes, pick the APC's port by name in the track's input menu.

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

  **Shift + Track Select** always selects the track, whatever the row is set to.
- **Play** and **Record:** what they say. Play stops when Lathe is playing.
- **Shift +** the printed second functions: **Undo** (Record Arm), **Redo** (Mute), **Click** (Solo: the metronome), **Tap** (Sends: tap the tempo). **Shift + Stop Clip** stops every clip.
- **Volume, Pan, Sends** and **Device** turn the pads into 8 faders, one column per track in the box: the volume, pan, send or the knobs 1 to 8 of the selected track's device. Slide a finger up a column, or tap a pad to jump there. The pads light up to the level, in the track's colour. In **Sends**, the > buttons pick the return, each lit in its return's colour, and the one in use pulses; pressing Sends again also moves to the next return. Press **Device** again for the next device. Press the same button again to go back to the clips.
- **Clear** + a pad deletes that slot's clip.
- **Duplicate** + a pad copies the clip into the next free slot below it. **Shift + Duplicate** + a pad doubles the clip: twice as long, with its notes played twice (MIDI clips).
- **Quantise** + a pad moves the clip's notes to the nearest 1/16 (MIDI clips), keeping their lengths.
- Each of these is one undo step. Hold the button down while you press the pads; let go and the pads launch clips again.
- Fixed Length, Shift + Quantise (Record Quantise) and Shift + Record (Capture MIDI) do nothing in Lathe, so they stay dark.

The pads show the same states as on the APCs: the clip's colour, pulsing while it plays and flashing while it waits to start; red pulsing while it records; dark red on an armed track's empty slots. The > buttons and the mode buttons light green. When you switch a Launchpad off in Settings, or quit Lathe, its lights go dark and it leaves DAW mode.

### Matches Live's Launchpad Pro MK3 script

Lathe's Launchpad map is made to feel like Ableton Live's own Launchpad Pro MK3 setup, so moving between the two is easy. This compares what the buttons do, nothing more.

| On the Launchpad | In Live | In Lathe |
|---|---|---|
| Pads, > buttons | Launch clips and scenes | The same |
| Arrows, Shift + arrows | Move the session box, a page with Shift | The same |
| Track Select row | Selects, or arms, mutes, solos or stops, picked by the buttons below | The same |
| Shift + Track Select | Selects | Selects, whatever the row is set to |
| Volume, Pan, Sends, Device | 8 faders made of pads, in the tracks' colours | The same |
| Sends + the > buttons | Pick the return, lit in its colour | The same |
| Device faders | The selected track's device, knobs 1 to 8 | The same; Device again moves to the next device |
| Shift + Record Arm, Mute, Solo, Sends | Undo, Redo, Click, Tap | The same |
| Clear + a pad | Deletes the clip | The same |
| Duplicate + a pad | Duplicates the clip | The same: into the next free slot below |
| Shift + Duplicate + a pad | Doubles the clip's loop | The same, for MIDI clips |
| Quantise + a pad | Quantises the clip | The same, to 1/16s, for MIDI clips |
| Shift + Quantise | Record Quantise | Nothing (dark) |
| Fixed Length | The length of new recordings | Nothing (dark) |
| Shift + Record | Capture MIDI | Nothing (dark) |
| Session overview | Zoomed-out box moving | Not in Lathe |
| Note mode | Arms the selected track by itself | Note mode plays the armed track, or the selected one when none is armed |
| Drum mode delete, Print to Clip | Sequencer and drum extras | Not in Lathe |

## The Looper layout

While [the Looper](looper.md) is on screen and has rings, each column of pads is a ring, lit in its colour. Go to another view and the pads are the clips again. (The mixer doesn't change them.)

| Row | On the APC mini mk2 and Launchpad | On the APC Key 25 mk2 |
|---|---|---|
| The ring: tap, hold or double-tap | 1 to 3 | 1 |
| Undo a layer | 4 | 2 |
| Bring it back | 5 | |
| Half speed | 6 | 3 |
| Reverse | 7 | 4 |
| Stop | 8 | 5 |

The faders, or the APC Key 25's knobs, are the rings' volumes. Their other modes are the rings' knobs: **Pan** is Filter, **Send** is Echo and **Device** is Space. For Fade, [learn a knob](looper.md#pedals-and-pads). The scene buttons still launch rows.

To switch the layout by hand, whatever's on screen: **Shift + Stop All Clips** on the APC Key 25 mk2, **Shift + Volume** on the Launchpad. The APC mini mk2 has no button free for it, but you can give one `looper_layout` in a map of your own.

## Faders pick up

When a fader's track changes (you move the box, pick another fader mode, open another song, or move that track's fader with the mouse), the fader does nothing until you move it past the track's current level. Then it takes over. So levels never jump when you touch a fader. The APC Key 25 mk2's knobs turn without end and always move the level from where it is, so they never need to pick up. Nor do the Launchpad Pro MK3's faders: they show where the level is, and touching one sets it there.

## Undo and automation

A fader or knob on a surface counts the same as dragging the control in Lathe. A move becomes one undo step once you let it rest. If the control has an automation lane playing, moving it overrides the lane from there, and the dot beside the control turns into a ring. Mute, solo and arm aren't undo steps, the same as when you click them.

## The assistant

The [AI assistant](ai-assistant.md) sees which surfaces are plugged in, whether each is on, and where its session box is (`describe_session`, and `launch_view` with action `surfaces`). It can switch a surface on or off and move its box, the same as you can.

With `controller_map` it can also list the maps and which controller uses each, read a map's controls, set, change or clear a control, start, delete or pick a map, turn the Looper layout on or off, and read, set and clear the song's own mappings. Learning (moving a control) stays yours to do, since it needs your hands.

## Controller maps

Each surface works through a **controller map**: a small JSON file that says what each pad, button, fader and knob does, and what to send back to light it. The APC and Launchpad maps ship inside Lathe; maps of your own are files in `Documents/Lathe/Controllers`.

A map has:

- `format`: the map format number (1). A map from a newer Lathe is refused with a reason.
- `name` and `id`: the controller's name, and a tag for it.
- `ports`: the MIDI port names it matches (`in`, and `out` for the lights). `*` matches anything, and case doesn't matter.
- `modes`: named groups of choices and where each starts, such as `"buttons": "clip_stop"`.
- `hello` and `goodbye`: bytes to send when the surface starts and stops, in hex.
- `mode_messages`: bytes to send when a mode changes, by group and value, such as `"layout": { "volume": ["F0 ... F7"] }` (the Launchpad uses them to show its faders).
- `controls`: each one's MIDI message (`midi` note or cc, `channel`, `number`), its `kind` (button, fader, knob, or endless for a knob that turns without end), its `action`, an optional `shift` action, optional actions `by_mode`, an optional `looper` action for [the Looper layout](#the-looper-layout) (in a grid it can be a list, one for each row; `looper_by_mode` gives a mode its own), and optional `lights`. A grid of pads is one control with `columns`, `rows`, `column_step` and `row_step`.

An action is a name, or an object with `do` and its target. Targets go by position, so one map works in every song: `"track": 3` is the third track in the session box, and `"selected"` and `"master"` also work. A pad in a grid acts on its own column and row; a grid's `track` and `row`, if given, say where it starts (`"track": 5` makes an 8-pad row play tracks 5 to 12 of the box).

| Action | Does |
|---|---|
| `play`, `stop`, `record`, `loop`, `metronome`, `tap_tempo`, `undo`, `redo` | The transport |
| `launch_slot`, `launch_scene`, `stop_track`, `stop_all`, `back_to_arrangement` | The Launch view |
| `loop_ring`, `loop_undo`, `loop_redo`, `loop_stop`, `loop_half_speed`, `loop_reverse` | [The Looper](looper.md): a ring (tap, hold and double-tap), and its buttons. `ring` is 1 to 8 |
| `loop_volume`, `loop_filter`, `loop_echo`, `loop_space`, `loop_fade` | A ring's volume and its four knobs (faders and knobs) |
| `looper_layout` | The Looper layout on or off |
| `loop_keep_scene` | Keeps what's playing as a new scene |
| `delete_clip`, `duplicate_clip`, `double_clip`, `quantize_clip` | A slot's clip: delete it, copy it into the next free slot below, double it (MIDI), quantize it to 1/16s (MIDI) |
| `select_send` | Picks the return Send mode works on (`send`; in a grid, each pad the next return) |
| `move_box` | Moves the session box (`columns`, `rows`) |
| `volume`, `pan`, `send` | A track's level (faders and knobs) |
| `mute`, `solo`, `arm`, `select` | A track's buttons |
| `device_knob` | Knob 1 to 8 (`knob`) of the selected track's chosen device |
| `shift` | Shift, while held |
| `set_mode` | Picks a mode (`group`, `value`) |
| `hold_mode` | Picks a mode while the button is held, and goes back when it's let go (`group`, `value`): Clear and Duplicate on the Launchpad |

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

Lights are either a controller's own colours (`"style": "apc_mk2_rgb"` or `"launchpad_rgb"`), a value per state (`off`, `clip`, `playing`, `queued`, `recording`, and for buttons `on` and `blink`), or `"style": "level"`, which shows a fader's level. `channel` sends the lights on another channel, and with `level`, `colour_channel` also sends the track's colour (the Launchpad's faders use channel 6). Without `lights`, a control stays dark.

## Making your own map

Any MIDI controller can have a map: a keyboard's knobs, a fader box, a pad controller Lathe doesn't know.

1. Plug it in and open **Settings > Control surfaces**. Press **Map** beside it.
2. Settings closes and Lathe tints over: you're mapping. Click what a control should do: a slot or a scene button in the Launch view, a track's stop, mute, solo or arm button, a ring in [the Looper](looper.md), a mixer fader, pan or send, Play, Stop, Record, Loop or the metronome. The thing you click is outlined, and it doesn't do what it normally would.
3. Move a control on the controller. The bar along the bottom says what it now does ("Note 36 now launches the clip at track 1, row 1 of the session box").
4. Click the next thing, move the next control, and so on. Press **Done** (or Escape) when you've finished. The map's list of controls opens.

To map a plug-in's knob, open the plug-in's window while mapping, turn the knob there, then move a control.

A map goes by position, so it works in every song: a mixer fader maps as "the volume of track 3 in the session box", not as the track called Bass, and the bar says so. Lathe draws your controller's session box in the Launch view as it does for the APCs. Pressing Map on a built-in map makes a copy of your own first ("APC mini mk2 (mine)") and leaves the built-in one as it is.

If you move a control that's already mapped, Lathe asks before replacing it.

### Rows of pads in one go

To map a grid of pads, click a slot and press its pad, then click another slot and press the pad for it. When the two pads' numbers and the two slots line up (the pads go up by the same step along a row and down a column), Lathe fills in every pad between them, as one grid control. The same works for a row of scene buttons, or a row of mute or arm buttons.

### The map's list

**Edit...** in Settings (or Done after mapping) opens the list: every control, its MIDI message, what kind it is (button, fader, knob, or endless for a knob that turns without end), what it does and its lights.

- Click a control's action to pick another from the menu.
- Pick its kind, if Lathe guessed wrong.
- **Lights:** pick a value to send back for each state: off, has a clip, playing, queued, recording. Your controller's manual says which value is which colour. The starting choice is no lights.
- **x** deletes a control: it plays notes again.
- Rename the map at the top. **Export...** saves it as a file to share, and **Delete Map** moves it to the bin.

A built-in map's list is read-only; **Make a Copy** gives you one to change.

### Your map and your tracks

While a map of your own is on, only the controls it maps are kept from tracks. Everything else on the controller still reaches tracks' **All** input, so a keyboard with a few mapped knobs still plays notes. (A built-in map keeps the whole control port, as above.)

### Map files

Your maps are files in **Documents/Lathe/Controllers**, one `.json` file each, in the format above. **Show Maps Folder** in Settings opens it. **Import Map...** adds a file someone shared. A file that isn't a map, is broken, or comes from a newer Lathe is refused, and Settings says which and why. Maps are only ever read as data: they can say what a control does and what bytes to send to the controller, and nothing else.

Here is a small map made by learning, for a keyboard with 8 knobs and a row of pads:

```json
{
  "format": 1,
  "id": "my-keyboard",
  "name": "My Keyboard",
  "ports": { "in": ["My Keyboard*"], "out": ["My Keyboard*"] },
  "controls": [
    { "label": "Pads", "midi": "note", "channel": 10, "number": 36, "kind": "button",
      "columns": 8, "rows": 1, "column_step": 1, "row_step": 0,
      "action": "launch_slot",
      "lights": { "off": 0, "clip": 1, "playing": 5, "queued": 3, "recording": 9 } },
    { "label": "Knob 1", "midi": "cc", "channel": 1, "number": 70, "kind": "knob",
      "action": { "do": "volume", "track": 1 } },
    { "label": "Knob 2", "midi": "cc", "channel": 1, "number": 71, "kind": "knob",
      "action": { "do": "volume", "track": 2 } },
    { "label": "Knob 8", "midi": "cc", "channel": 1, "number": 77, "kind": "endless",
      "action": { "do": "device_knob", "knob": 1 } },
    { "label": "Play", "midi": "cc", "channel": 1, "number": 115, "kind": "button", "action": "play" }
  ]
}
```

## Song mappings

Sometimes a control should move one exact thing in one song: the cutoff of the synth on the Bass track, the send to that song's reverb. That's a **song mapping**. While mapping, click a mixer control or turn a plug-in's knob, and Lathe asks: **The map** (by position, every song) or **This song only** (exactly that setting). A plug-in's knob is usually a song mapping, since the map can't know your plug-ins.

Song mappings are saved in the song. While the song is open, a song mapping wins over the map for that control. They travel with the song through Lathe Cloud, and each one added or removed is an undo step. The map's list shows the open song's mappings for that controller, with **Remove** beside each.

A song mapping can set a track's (or the master's) volume, pan, a send, mute, solo or arm, or any plug-in parameter Lathe can automate. It can also be one of the Looper's rings, its buttons or its knobs. Faders and knobs pick up as above; a button flips mute, solo, arm or an on/off parameter. Songs with song mappings open in older versions of Lathe, which keep the mappings without using them.

## If a surface isn't found

Lathe finds surfaces by their MIDI port names, which differ a little between macOS, Windows and Linux. If yours is plugged in but doesn't appear in Settings > Control surfaces, please report it with **Help > Report a Problem...**, with the MIDI input names Settings shows, so the next version knows them.
