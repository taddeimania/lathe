# The AI assistant

Lathe can let an AI app on your computer, like Claude Desktop or Claude Code, look at the open project, play any stretch of it, build the session, and measure how hard your computer is working. It talks to Lathe through MCP (the Model Context Protocol). Ask it things like:

- "why can't I hear MIDI 2?" or "what notes does the bass play in bar 5?"
- "play bars 9 to 13" or "loop the chorus and play it three times"
- "add a MIDI track with an arpeggiator into a synth, and a reverb return the drums send to"
- "what's using the most CPU in this song?" or "compare 1 core with all cores on bars 1 to 9"
- "is anything clipping, and what's fighting the bass?" or "mix this so the vocal sits on top, then check it"

Everything it changes in one go is a single undo step: Cmd/Ctrl+Z takes it all back. Edit > Undo History (Cmd/Ctrl+Alt+Z) lists every step with who made it, you or the assistant, in its own words, and when; click a step to go back to just before it, or use "Undo the assistant's last changes" to take back its latest run.

![Partway through a session the assistant built: drums, bass, keys and a sparkly lead written, a reverb return, and the Keys track's synth open below.](https://getlathe.app/img/ai/ai-2.jpg)

## Turn it on

Options > **AI Assistant...** > *Let AI apps on this computer connect to Lathe*. It's off until you do, and Lathe remembers your choice. The same window shows the setup to copy:

- **Claude Desktop:** Settings > Developer > Edit Config, add the `"lathe"` entry the window shows to `claude_desktop_config.json`, then restart Claude Desktop. It runs `LatheMCP`, a small helper inside Lathe (`Lathe.app/Contents/MacOS/LatheMCP` on the Mac).
- **Claude Code:** run the `claude mcp add lathe -- .../LatheMCP` command the window shows.
- **Other MCP apps:** add `LatheMCP` as a local (stdio) server.

## What it can do

| Tool | |
|---|---|
| `describe_session` | The tempo at the playhead and any tempo changes, key changes, transport, every track (input, output, monitoring, plug-ins in order and which ones generate notes, clips), returns and master, plus likely reasons a track can't be heard. |
| `describe_track` | One track in full: sends, EQ, who it feeds, every clip with its position, its [automation](automation.md) lanes with their points and LFO regions (and whether each plays, is overridden or is off), and a Drum Sampler's pads (note, sample, length and controls). |
| `get_notes` | A MIDI track's notes for one clip or a range of bars, in Lathe's [note notation](notation.md) (or as a JSON list). |
| `write_notes` | Writes notes into a MIDI track's bars, as a [notation](notation.md) pattern or a JSON list, replacing what was there or adding to it, with an optional repeat. One undo step. |
| `export_midi` | Saves MIDI clips as a .mid file, as File > Export MIDI File does: every MIDI track, one track, or one clip. Into the song's Exports folder unless you ask for a place; it never replaces a file. |
| `import_midi` | Puts a MIDI file (.mid) from your computer into the song, as dragging it onto the arrangement does: onto one MIDI track as one clip, or onto new MIDI tracks, one per part of the file. It says the file's tempo and time signature, but doesn't change the song's. One undo step. |
| `convert_to_midi` | Finds the notes in an audio track's clips, as the clip menu's Convert to MIDI does: a melody (one note at a time) or drums (kick, snare, hi-hat, or every hit one drum). They go on a new MIDI track under it. One undo step. |
| `clip_tempo_pitch` | An audio clip's own [tempo and pitch](tempo-and-pitch.md), as the clip menu's Tempo and Pitch panel: reads them, sets the tempo the audio was played at, whether it follows the song's tempo (stretched, keeping its pitch), a pitch shift in semitones and cents (keeping its tempo) and its key; detects the tempo; matches the song's tempo or key (by the smaller move: A minor into F# minor is -3). One undo step. `describe_track` shows a clip's settings too. |
| `notation_guide` | The full reference for the note notation, for the assistant to read before writing a detailed part. |
| `play` | Starts playback, optionally from a bar. With `to_bar`, Lathe stops by itself exactly at that bar. With `loop_times`, it plays the loop that many times and stops at the loop end. Either way the playhead then goes back to the insert marker, as Stop does. |
| `stop` | Stops, like the Stop button. Stop while recording keeps the take. |
| `set_loop` | Sets the loop region (in bars) and turns it on, or turns it off. The loop is saved with the project, as when you drag the loop brackets. |
| `list_plugins` | The plug-ins installed on this computer, each marked instrument, note generator or effect, with your [favourites](devices.md#favourites) marked. It can list just the favourites. |
| `favourite_plugin` | Adds a plug-in (or one of Lathe's own devices) to your [favourites](devices.md#favourites), or takes it off, as the star in the Plug-in Browser does. Favourites belong to this computer, not the song, so it isn't an undo step. |
| `edit_session` | Builds or changes the session in one go: add, remove, rename and move tracks and returns, and duplicate an audio or MIDI track; add, remove, move and bypass plug-ins; inputs (another track, an interface input, a MIDI device, and which of its channels a MIDI track hears), outputs, sends, volume, pan, the channel EQ and where it sits among the plug-ins, mute, solo, monitoring, arm, MIDI channel, tempo (`set_tempo`: in a song with tempo changes, the part the playhead is in), [tempo changes](automation.md#the-tempo-lane) (`set_tempo_changes`: a new tempo from a bar on, or a gradual change from one bar to another; `clear_tempo_changes`), time signature, the [key lane](play-along.md) (the whole lane or a range of bars, or a track's own keys) and [automation](automation.md) (`set_automation`: a ramp such as a fade-out, or points for a ride, on the whole lane or a range of bars, for volume, pan, mute, a send or a plug-in's knob in its own units; `clear_automation`; `set_lfo`: add, edit, move, remove, flatten or re-roll an [LFO region](automation.md#lfo-regions)). All of it lands as one undo step, or, if one change can't be made, none of it does and the assistant is told why. |
| `get_plugin_params` | Every setting a plug-in on a track publishes (Lathe's own devices and VST3s): name, id, current value, and its choices or its range. |
| `set_plugin_params` | Turns a plug-in's knobs, flips its switches and picks from its menus ("Kit" to "Simple 808", Delay "Time" to 250 ms). Numbers are in the setting's own units. All the changes for one plug-in land, or none do. Like turning a knob by hand, it isn't an undo step (except on a Drum Sampler, whose knobs undo); the reply gives the old values. |
| `drum_sampler` | Works a [Drum Sampler](devices.md#drum-sampler): puts a sample on a pad by its path (copied into the song, refused over 30 seconds or 25 MB, as in Lathe), clears a pad, sets any of a pad's controls in their own units (tune, decay, choke group...), copies a pad onto another, and loads, saves and lists kits. Pads go by number, drum name (`kick`, `ohat`) or note. Each change is one undo step. |
| `keys_sampler` | Works a [Keys Sampler](devices.md#keys-sampler): loads a sample by its path (copied into the song, refused over 60 seconds or 50 MB, as in Lathe) and says what root note it guessed, clears it, sets any control in its own units (the root and key range by note name, C3 = middle C; the loop, envelopes, filter, glide, Poly or Mono) or a preset, and reads it all back. Each change is one undo step. |
| `range` | [Range selection](arranging.md#selecting-a-range): selects bars on some tracks (and shows them selected in Lathe), reads what's in a range and on the range clipboard, and copies, cuts, pastes and deletes ranges, clips, automation and LFO regions together, as your Cmd/Ctrl+C, X, V and Delete do; you can paste what it copied, and the other way round. It also [bounces a range](arranging.md#bounce-a-range-to-a-sampler) onto a Drum Sampler pad or into a Keys Sampler, on a track that has one or a new one, refused over the sampler's limit. Cut, paste, delete and bounce are one undo step each. |
| `drum_pattern` | Reads and writes a MIDI clip's drum part as steps, as the [Drum Sequencer](midi.md#the-drum-sequencer) shows it: one lane per drum (a Drum Sampler's pads, named after their samples, or Lathe's drum notes), one character per step (`x` a hit, `X` an accent, `o` a ghost, `1`-`9` a velocity, `.` a rest). Writing replaces only the lanes it names, in the whole clip, as one undo step; notes off the grid elsewhere are left alone. It sets each hit's chance of playing, gives a lane its own length for polyrhythms, rolls new parts like the dice, mutes or solos lanes while you listen, and sets which editor a track's clips open in. `get_notes` and `write_notes` read and write a note's chance too. |
| `launch_view` | The [Launch view](launch.md)'s grid of clip slots (a column per track, a row per scene): reads it, with what each track plays now; writes notes into a MIDI slot in the [notation](notation.md), copies an arrangement clip into a slot or a slot onto the arrangement, copies or moves a clip from slot to slot, changes its name or length, empties one; sets a slot's launch quantize, loop and follow actions ("then next, or again, 75%", after a time) and colour, or the song's launch quantize; adds, removes, renames, moves and duplicates scenes; launches a slot or a scene, stops a track or all of them, and goes back to the arrangement. Lists the [control surfaces](controllers.md) plugged in (APC mini mk2, APC Key 25 mk2, Launchpad Pro MK3), switches one on or off and moves its session box (action `surfaces`). Each change is one undo step; launching isn't. Only you record into a slot. |
| `controller_map` | [Controller maps](controllers.md#making-your-own-map): lists the maps (built in and yours) and which controller uses each; reads a map's controls; sets, changes or clears a control (it asks before replacing a mapped one, unless told to replace it); starts, deletes or picks a map for a controller; reads, sets and clears the song's own mappings (action `song_mappings`, each change an undo step). Learning by moving a control stays yours. |
| `getting_started` | The [Getting Started checklist](getting-started.md#the-getting-started-checklist): which steps are done and which is next, so it can walk someone new through Lathe. It shows or closes the card, and does what a step's **Show Me** does (points at the play, record or audio interface button, or opens Export or Share). The steps themselves are yours to do. |
| `new_project` | Starts a new project, empty or from one of your templates by name, like File > New. |
| `open_project` | Opens a project from your projects folder by name (or any project by path), like File > Open. Without a name it lists them, newest first. |
| `save_project` | Saves the project. With a name it saves it as a new project in your projects folder (its own folder, audio copied in), like Save As; it never saves over another project. |
| `export_audio` | Renders the mix (and stems, if asked) to WAV, AIFF, FLAC, MP3 or Ogg Vorbis in the project's Exports folder, like File > Export, and reports each file's length and the mix's peak and loudness (LUFS). |
| `analyze_mix` | Listens to the mix without playing it: renders the loop (or the song, or the bars given) offline and measures the mix and every track. The mix: peak, true peak, loudness (LUFS), crest factor, balance across seven frequency bands, stereo width and correlation, also below 250 Hz. Each section: its loudness and loudest tracks. Each track and return: its loudness (LUFS) and level while it plays, its share of the tracks' loudness (K-weighted, as ears and meters hear it, not raw energy, which the bass always wins), the bars it plays in, where most of its energy is, and its width. Masking: pairs of tracks loud in the same band at the same time, within 6 dB of each other, and for how much of the time. And notes on anything measurably off: clipping, a true peak above -1 dBTP, a wide or out-of-phase low end. Nothing is written. |
| `compare_mix` | Works with View > Compare. With `mark_before`, renders the mix as it is as Before (the assistant does this before it changes a mix). Without it, renders Now over the same bars and replies with each version's loudness, true peak, crest, width and seven-band balance, plus a few sentences on what changed and how both stand against the reference you chose. You then switch between them by ear. |
| `measure_performance` | Plays some bars for real and times every audio block, as the CPU meter does: average, worst 1 in 100, peak, blocks that missed their deadline, and each track's own cost with its plug-ins. It also notes the conditions: computer, CPU and cores, interface and buffer size. |
| `compare_processing_cores` | The same bars on 1 core and on all cores, in turn (1, all, 1, all), side by side with the speed-up. Your Processing cores setting is put back afterwards. |

New project and open project replace what's open, so if there are unsaved changes they stop and ask: the assistant has to say whether to save them first or throw them away. Ask it to check with you before it throws anything away.


## The Launch view

The assistant can fill the [Launch view](launch.md)'s grid, set what each clip does next, and launch clips and scenes. A launch clip plays on its track instead of the arrangement until **Back to Arrangement** (`launch_view` launch `back_to_arrangement`); `describe_session` and `describe_track` say when a track is playing one, and list its slots. `get_notes`, `drum_pattern`, `clip_tempo_pitch` and `export_midi` take a launch clip's id too.

## Building a session

Plug-ins go where they work: a note generator (an arpeggiator, a step sequencer, a chord generator) before the instrument it drives, an instrument before the effects. A MIDI track plays one instrument. "An arpeggiator into a synth" can be one track with both plug-ins, or two tracks, the synth's track taking the arpeggiator's notes as its input, which lets you record the arpeggiator's part or drive several instruments from it. A track that takes another track as its input gets monitoring set to In, so it plays without being armed. Fader, pan and send levels are part of the undo step, as when you move them yourself; mute, solo, monitoring and arm change live and stay where they are on undo.

## Fades and rides

Ask for "a fade-out over the last four bars" or "bring the guitar up 3 dB for the solo" and the assistant writes an [automation](automation.md) lane with `edit_session`: on the master's volume for the fade, on the guitar's for the solo, only between the bars it names. The fader then follows the lane as the song plays. If you'd moved that fader yourself (which overrides its lane), writing the lane puts it back in charge, and the assistant is told. When it renders the mix (`analyze_mix`, `compare_mix`, `export_audio`), it hears what you hear and is told about any lane that's overridden or switched off. It's one undo step, like any other change it makes. It can automate plug-in knobs the same way ("open the filter on the synth over the 8 bars before the drop"), with values in the knob's own units; if it turns an automated knob with `set_plugin_params`, that overrides the lane, as it would for you.

## Setting the keys for Play Along

Ask "work out the keys of this song" and the assistant reads the notes (`get_notes`, or `convert_to_midi` for audio tracks), decides where the key changes, and fills in the key lane with `edit_session`. A part in a different key or mode from the band (a solo in dorian, say) can get keys of its own: `set_keys` with a `track`. It picks the scale a player would improvise with: minor pentatonic or blues over a blues-rock riff, the full major or minor scale when the tune uses all seven notes. Then open **View > Play Along** to see the notes on your instrument. It's one undo step, like any other change it makes.

## Working at the same time

You can keep working in Lathe while the assistant does. Lathe remembers the song as the assistant last saw it, and before each change it makes, checks whether you changed anything in between:
- If you changed the tracks it's about to change (their plug-ins and settings, clips or notes, routing), or the song as a whole (tempo, time signature, adding, removing or moving tracks), its change is held back and nothing happens. It's told what you changed, in the words History uses ("\"Bass\": fader -8.0 dB -> -6.0 dB"), so it can look again and decide whether its plan still fits, or ask you. A change that adds tracks or sets the tempo is held back by any change of yours.
- If your changes were on other tracks (you turned a knob on the drums while it wrote the bass), its change goes ahead. It's told what you changed, so it looks again before it touches those tracks.
- Faders, pans, mutes, solos, sends, record arm, monitoring and the loop don't stop it (you move those while listening). It's told about them, and its change is made on top of yours.
- While it works, a bar under the transport says what it did last, with **Pause**. Paused, every tool answers that it's paused and nothing changes: it tells you where it got to and waits. Press **Continue**, then tell it to carry on. The bar goes away a little after its last step.

## Measuring

While it measures, Lathe plays the bars (the loop if it's on, otherwise the first four), so you hear them. The figures are the time each block took as a share of the time it lasts, the same thing Lathe's CPU meter shows. To compare with another app, use the same buffer size, sample rate, plug-ins and bars, and read that app's meter while it plays.

## Privacy and safety

Lathe only listens on this computer (127.0.0.1), never the network. Every request needs a secret key, which Lathe makes fresh each time the connection starts and writes to `assistant.json` in its settings folder, readable only by you. Requests from web pages (or anything claiming another host name) are refused. When you turn it off, or quit Lathe, the key is deleted. **New key** in the same window disconnects anything that had the old one. You see what the assistant does in the status bar ("AI assistant: playing bars 9 to 13").
