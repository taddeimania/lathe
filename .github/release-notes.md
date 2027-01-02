Lathe is a small, dependable DAW. It opens, finds your audio interface, loads
a template, and records. It hosts VST3 plug-ins, has a mixer with return
tracks and sends, routes audio and MIDI to and from your interface, and exports
a mix and stems. It doesn't try to do everything else.

## New in 0.34.0

Turn your loops into a song.

- **Keep as Scene:** like what's playing? Keep it, carry on, change things, and keep another: verse, chorus, bridge. Your
  scenes sit along the top of the Looper, one click away.
- **Print:** press **R** in the Looper and every ring is recorded as you hear it, effects included, onto a track of its own
  in the arrangement. So is what you play on top.
- **Split a loop's layers** onto rings of their own, to mix them apart. It happens while they play, without a break.
- **Fold rings together** to free some up: several loops become one, as they sounded together.
- **Put any audio clip on a ring** and jam on top of it. Drag it from the song, or drop in a file. Drag a ring out to
  the arrangement, too.
- **The AI assistant** can do all of this except print. Recording stays yours.

## New in 0.33.0

The Looper gets four knobs on every ring, and your controller becomes part of it.

- **Filter, Echo and Space** on each ring: darker or thinner, echoes in time with the song, and a big room.
- **Fade:** while you add a layer, what you played before gets quieter each time round and sinks away under what you
  play now. Leave a layer adding and the loop slowly changes by itself. Undo the layer and the older ones come back.
- **They're real knobs:** automate them, put a controller's knobs on them, or open **Loop Effects** for presets, the
  echo's timing and the length of the space. It works on any track, too.
- **APC and Launchpad:** with the Looper on screen, the pads are your rings, lit in their colours, and the faders are
  their volumes. Works by itself on the APC mini mk2, APC Key 25 mk2 and Launchpad Pro MK3.
- **The AI assistant** can turn the knobs too.
- Songs that use the knobs need Lathe 0.33 on Lathe Cloud.

## New in 0.32.0

Meet the Looper: play something, and it goes round. Play over it, and it builds up.

- **Five rings, one button each.** Tap to record, tap to close the loop, tap again to add a layer. Hold to undo,
  double-tap to stop. Use the mouse, the number keys, or a pedal or pad. Find it under **Looper**, next to Launch.
- **Every loop has its own length.** Let it close on a bar when you tap, pick 1 to 32 bars, or change how many beats are
  in a bar: 5 beats turning against 4. A strip along the bottom shows when they all meet again.
- **You don't have to be exact.** A tap a little late still gets the whole bar, and a loop closes without a gap.
- **Free loops** are off the grid: a sound effect, or a few notes, ending exactly where you tap. They can play once per
  tap instead of going round.
- **Start when I play:** tap a ring, and it waits until it hears you.
- **Layers** you can mute, turn down or take away one by one. Half speed and reverse, too.
- **Pedals and pads:** right-click a ring and choose **Learn a Pedal or Pad**.
- **Loops are saved in the song** as clips in the Launch view, so you can record them onto the arrangement. Songs with
  loops need Lathe 0.32 on Lathe Cloud.
- **The AI assistant** can set the looper up and work on your loops with the new `looper` tool. Only you can record.

## New in 0.31.3

- **The piano roll and Drum Sequencer follow the clip you click.** With one open, clicking another MIDI clip shows that
  clip's notes, so you don't edit the wrong one by mistake.
- **Fixed: shortcuts did nothing after the first-run message or a crash report closed,** until you clicked the window.
- **Fixed: Track > Delete Selected Track** opened a menu in the corner of the screen. It deletes the track now, and Undo
  brings it back.
- **Unplugging the song's disk while recording keeps the take.** Plug the disk back in and Lathe puts what was recorded
  on its track. It used to say nothing could be recorded.

## New in 0.31.2

- **Fixed: unplugging the disk a song is on could crash Lathe** while the song was playing, and lose what you hadn't
  saved. Lathe carries on now, with that audio silent until the disk is back.
- **Your changes are safe while the disk is gone.** A bar says so, the song keeps its name (it used to turn into
  "Untitled"), and Lathe autosaves it on your computer instead. Plug the disk back in and the song plays again within a
  couple of seconds, ready to save. Or use **Save As** to keep it somewhere else.
- **If Lathe closes before the disk is back,** it offers you those changes the next time you start it.

## New in 0.31.1

- **Fixed: importing audio cut the clips already there.** If the track has clips where the file would go, the file now
  goes on a new track just below, and your clips stay whole. The status line says so. This goes for File > Import Audio
  and for files dropped onto the arrangement.

## New in 0.31.0

Lathe tells you when a song is missing something, and helps you put it right.

- **A bar says what's missing when a song opens:** audio files that were moved or deleted, and plug-ins that aren't
  installed. **Show...** lists each one with the tracks that use it (File > Missing Files and Plug-ins, any time).
- **Find moved audio.** **Search a Folder** looks for every missing file at once, and **Locate** picks one by hand, then
  looks for the others beside it. What it finds is copied into the song's folder. If different files have the same name,
  Lathe asks rather than guesses.
- **Installed the plug-in since? Scan for Plug-ins** loads it into the song, with the settings it had.
- **Export asks first** if something it plays is missing, instead of leaving it silent without a word.
- **A missing clip is easy to read** on any track colour, and the Launch view marks missing clips too.
- **The AI assistant** can see what's missing and find it, with the new `missing_files` tool.

## New in 0.30.3

- **Fixed: small windows lost Play, Stop and Record.** In a narrow window Record was cut in half, and launching a clip
  could push all three out of the transport. They always fit now, with Loop, the position and the view buttons.
- **What gives way instead,** as the window gets narrower: the audio interface's name, the time in minutes, Follow and
  the CPU meter, then Comments. Widen the window and they come back. Follow (F), Comments (Cmd/Ctrl+Shift+N) and the
  audio settings (Cmd/Ctrl+,) still work from the keyboard.

## New in 0.30.2

- **Fixed: scrolling in the mixer changed the mix.** Scrolling with the pointer over a fader, pan or send knob moved it.
  Now it scrolls the mixer, wherever the pointer is, and only dragging changes a level.
- **Fixed: Push did nothing if you left the description empty.** The description is optional now, and the push goes up
  without one. In windows that need a name, OK is greyed out until you type one.

## New in 0.30.1

Lathe holds on to what you record, whatever happens.

- **Fixed: closing Lathe while it was recording crashed it and lost the take.** The take now goes into the song first,
  then Lathe asks whether to save. The same goes for opening another song.
- **A song you never saved survives a crash.** Lathe keeps a copy every minute and after each recording, and offers to
  recover it the next time it starts.
- **A crash in the middle of a take doesn't lose it.** Open the song again and choose Recover: audio and MIDI takes come
  back where you were recording them.
- **A full disk stops the recording and says so,** and what was recorded up to then is in the song. It used to look as
  if it was still recording.
- **New audio tracks only get inputs your interface has.** If an armed track can't record, Lathe says why.
- **A track can't be deleted while it's recording.** That used to lose the take, and Undo didn't bring it back.

## New in 0.30.0

- **The tempo can change over the song.** The new Tempo lane sits under the bar numbers (View > Tempo Lane). Click
  where the tempo should change: the song plays at the new tempo from there on. Right-click between two points and
  choose Straight or Curve for a gradual change. There's one lane for the whole song.
- **Everything follows it:** MIDI, the metronome, recording, automation, tempo-tied LFOs, plug-ins, exports and the
  Launch view. Audio that follows the song's tempo is stretched along the changes. Other audio is never stretched:
  it plays as recorded and covers more or fewer bars.
- **The tempo box shows the tempo at the playhead,** and changing it changes the part of the song you're in.
- **MIDI files have the changes too.** Export MIDI File writes them, and Import Folder as New Project takes them from
  the folder's MIDI file.
- **The assistant** can write tempo changes and take them away (`set_tempo_changes`, `clear_tempo_changes`).
- **Changing the tempo while the song plays** keeps the playhead on its bar. It used to jump to another.
- **Fixed: the metronome could skip a click** when a beat landed right at the edge of an audio block.
- **Songs with tempo changes need 0.30.0.** Older versions refuse to open them. Other songs open in the versions
  they did.

## New in 0.29.2

- **Fixed: undo did nothing with a device's window in front.** Cmd/Ctrl+Z and Cmd/Ctrl+Shift+Z now undo and redo from
  the Drum Sampler, the Keys Sampler and Lathe's other devices. Other makers' plug-ins still get the keys themselves.
- **Fixed: on the Mac, a plug-in set to Run Separately could leave a crash report when it closed.** Its helper was
  told to quit twice.

## New in 0.29.1

- **Fixed: undo after Save As went back to the old project's audio.** Undo and redo now keep clips and sampler
  samples on the new project's copies.
- **Fixed: Delete in the Drum Sequencer could remove the whole clip.** With no steps selected, it now does nothing.
- **Fixed: clicking the arrangement's ruler kept the selected range**, so a paste went there instead of to the start
  marker. The click now lets go of the range.

## New in 0.29.0

- **Select a range of bars.** Drag across empty lane space, or across a clip below its title bar, to select bars
  on one or more tracks, snapped to the grid. Shift-drag stretches it; Esc lets go. A clip still moves by its
  title bar and trims by its edges.
- **Cut, copy, paste and delete ranges.** Cmd/Ctrl+X, C, V and Delete act on everything in the range: clips
  are cut at its edges, and automation and LFO regions go with it. A paste replaces what was there, then the
  start marker moves to its end so the next paste lines up. Cmd/Ctrl+D duplicates the range right after itself,
  and Cmd/Ctrl+E splits clips at its edges. Each is one undo step.
- **Ranges inside a clip.** In the piano roll and the Drum Sequencer, drag along the ruler to select some beats,
  then cut, copy, paste, duplicate, split or delete every note in them.
- **Bounce a range to a sampler.** Right-click a range > **Bounce to Drum Sampler Pad** or **Bounce to Keys
  Sampler**. Lathe renders it, one track or the mix of the ones you selected, to a WAV in the song's Audio folder,
  exactly the range's length, and puts it on a pad (the first empty one, or the one you pick) or into the Keys
  Sampler, on a track that has one or on a new track.
- **The assistant** can select, cut, copy, paste, delete and bounce ranges too (`range`).
- **Dragging on empty space** now selects a range instead of drawing a box around clips. Click, Cmd/Ctrl-click,
  Shift-click and Cmd/Ctrl+A still select clips.
- **Fixed: Save As left out launch clips' audio.** A file used only in the Launch view wasn't copied into the new
  project's Audio folder. The new project went on using the old one's copy, and lost it if that was moved or
  deleted. To put such a project right, open it and use Save As again.
- **Fixed: launch clips' audio and sampler samples were missing in songs made from your own templates.** They now
  play from the song the template was made from, and saving the new song copies them in. Save the template again
  to fix one made before this version.
- **Fixed:** the "audio file(s) not found" message when a song opens now counts launch clips too.
- **Fixed: launching a clip during the count-in stopped the recording from starting.** It now waits, blinking, then
  starts on the downbeat and is recorded from there. Play during a count-in no longer breaks it either, and Space
  cancels it, like Stop.

## New in 0.28.0

- **Make your own controller map.** Any MIDI controller can play Lathe now. In **Settings > Control surfaces**,
  press **Map** beside it, click something in Lathe (a slot, a scene button, a mixer fader, Play...), then move
  a control. Repeat, and press Done.
- **Every controller in Settings.** Each one plugged in is listed, with a menu: a built-in map, one of yours,
  or none.
- **Grids in two presses.** Map the first pad and the last, and Lathe fills in the pads between them.
- **The map's list.** See every control and what it does, change it from a menu, set its lights (a value for
  off, has a clip, playing, queued and recording), or delete it. Lathe asks before replacing a mapped control.
- **Song mappings.** Map a control to one exact thing in one song, such as a synth's cutoff on the Bass track.
  It's saved in the song, wins over the map while the song is open, travels with Lathe Cloud and can be undone.
- **Map files.** Your maps live in Documents/Lathe/Controllers, with Import and Export to share them. Broken
  files, and files from a newer Lathe, are refused with a reason.
- **Your keys still play.** With a map of your own, only its mapped controls are kept from tracks; the rest
  still plays notes.
- **The Launchpad Pro MK3 feels like it does in Live.** Volume, Pan, Sends and Device turn the pads into 8
  faders in the tracks' colours, and in Sends the > buttons pick the return. Hold Clear, Duplicate or Quantise and
  press a pad to delete, copy or quantise its clip (Shift + Duplicate doubles it). Shift + Track Select selects.
- **The assistant** can list, read and change maps and the song's mappings (`controller_map`). Learning stays
  yours.

## New in 0.27.1

- **Inputs in the Launch view.** The new **I/O** button shows a row under each column with the track's input,
  its MIDI channel and its monitoring, the same controls as on the arrangement and the mixer.
- **Split a multi-channel sequencer across tracks.** Set several MIDI tracks to the same port and give each its own
  channel (Ch 1, Ch 2, ...): each hears only its part. See "Inputs" in the Launch view guide.
- **The assistant** sees each track's input, MIDI channel and monitoring when it looks at the Launch view.

## New in 0.27.0

- **Play the Launch view with an APC or a Launchpad.** Plug in an Akai APC mini mk2 or APC Key 25 mk2, or a
  Novation Launchpad Pro MK3, and its pads light up in your clips' colours. Press a pad to launch its clip and a scene button to launch the row. Nothing to set
  up.
- **The pads show what's happening.** A playing clip pulses, a clip about to start blinks, a recording slot is
  red, and an armed track's empty slots glow dim red, ready to record into.
- **The session box.** The pads show 8 tracks by 8 scenes (8 by 5 on the Key 25), outlined in the Launch view
  in the surface's own colour. Hold Shift and press the arrows to move it.
- **Shift modes.** Shift and a scene button turn the track buttons into Clip Stop, Solo, Mute, Rec Arm or
  Select. Shift and Volume, Pan, Send or Device turn the faders (or the Key 25's knobs) into levels, pans,
  sends, or the selected track's device knobs. The mini's ninth fader is the master.
- **Faders pick up.** After you move the box or change mode, a fader waits until it passes the track's level
  before it takes over, so nothing jumps. A move is one undo step and overrides an automation lane, the same
  as moving the control with the mouse.
- **The Launchpad Pro MK3** works in its DAW mode: Lathe has the Session layout, the arrows move the box, the
  Track Select row selects, arms, mutes, solos or stops tracks (pick with the buttons below it), and Shift
  gives Undo, Redo, Click and Tap. Its Note, Chord and Custom modes still play your instruments.
- **Pads don't play notes.** While a surface is on, its control port is left out of every track's "All" MIDI
  input. The APC Key 25 mk2's keyboard and the Launchpad's Note mode still play your instruments.
- **Settings > Control surfaces** switches each surface on or off. Off, its pads go dark. They also go dark
  when Lathe quits.
- **The assistant** sees which surfaces are plugged in and where their boxes are, and can switch them and
  move their boxes.
- Built on controller maps: small files that say what each control does. A later version will let you make
  your own for any controller. See the guide's new Control surfaces page.

## New in 0.26.1

- **LFO labels read cleanly.** An LFO region's label no longer starts with a stray "â ¿", and its strip is
  drawn over the waveform instead of under it.

## New in 0.26.0

- **LFO regions on automation lanes.** Pick some bars on any lane, right-click and choose **Add LFO**: that
  stretch moves by itself, as a sine, triangle, saw up or down, square (with a pulse width), random steps or
  smooth random. Set its rate to the tempo, from 1/32 to 8 bars with dotted and triplet, or free in Hz; its
  depth, its phase, and whether it moves around the line, above it or below it.
- **It rides on what you've drawn.** The line under a region is its centre: draw a slow filter rise, put a 1/8
  triangle over it, and the filter wobbles on its way up. It works on volume, pan, mute, sends and any
  plug-in's knob.
- **A square on mute is a stutter.** Mute and a plug-in's switches and menus snap to their steps, without
  clicks.
- **Move it, resize it, edit it.** Each region is a coloured block showing its waveform: drag it or its edges,
  click its top strip for its settings, **Re-roll** the random shapes, or **Flatten to Points** to edit it by
  hand. Every change is one undo step.
- **It plays the same every time.** Loops restart it in phase, jumping the playhead lands on the right value,
  and exports match what you hear exactly, on any number of cores.
- **The assistant** can add, change, move, remove, flatten and re-roll LFOs, and sees them on every lane.
- Songs with LFO regions need Lathe 0.26.0: older versions refuse to open them, and Lathe Cloud turns away
  their pushes, so nobody drops the LFOs by accident. Everyone in the band should update.

## New in 0.25.1

- **Sounds aren't cut off when the loop jumps back.** A drum hit just before the loop end plays on to its end,
  and synth notes ring out through their release, as when you let go of a key. Stop does the same. This is the
  case for every Lathe instrument: the Drum and Keys Samplers, the synths and the Piano.
- **Fixed notes hanging on at a loop jump.** When the loop end fell exactly at the end of one of the audio
  interface's blocks, a note held across it could keep sounding.
- **Picking a preset always takes.** In a busy song, choosing a preset from a built-in instrument's menu
  could snap straight back to the old one.
- **The playhead glides.** In the arrangement it used to move in uneven jumps, and could look like it was
  flashing or struggling while a song with several instruments and plug-ins played. It now moves smoothly on
  every refresh of the screen, in step with what you hear.
- **An open and a closed hat on the same step both sound.** In the Drum Sampler, hits on the same step no longer
  choke each other, so the open hat isn't lost depending on which note the part lists first. The next closed hat
  cuts it, as on a drum machine.

## New in 0.25.0

- **Record what you launch.** Press record and play the song live in the Launch view: every clip you launch,
  stop or let move on by itself goes onto the arrangement, where you played it. Press record again and the
  tracks play their arrangement, so you hear it back straight away. One undo takes it all back.
- **Arm the tracks you want.** Only armed tracks are recorded; the rest play along as a guide. Arm another
  while you record and it's recorded from then on. Arm nothing to record them all.
- **It plays back exactly as it played.** Looped MIDI becomes one clip with the notes written out; audio gets
  a clip per time round, all sharing the file. An armed track you launch nothing on records its input in the
  same pass, so you can sing over your launches.
- **No more dip where clips meet.** Clips of the same file that touch now play straight on: a split clip, or a
  loop laid end to end, has no tiny fade where they join.
- **The assistant** sees when Lathe is recording what's launched, and its launches are recorded too. Only you
  press record.

## New in 0.24.1

- **Fixed a freeze in the Launch view.** Changing a playing clip's **Then** back to **Keep playing** could
  lock Lathe up, sound and all.
- **Changes to a playing clip count straight away.** Set what plays next, or how long it waits, while the
  clip plays, and it happens the next time round. Before, it waited until you launched the clip again.
- **Copy and paste between the arrangement and the Launch view.** Copy audio or MIDI clips in one, paste them
  in the other.
- **Rename with Cmd/Ctrl+R.** Click a clip, a track's name, a group or a scene, then press it.
- **A track's right-click menu opens at its name** in the Launch view, not down by the piano roll.

## New in 0.24.0

- **The Launch view.** A grid of clips you start with a click, in time with the song: a column per track, a
  row per scene. Launch one clip, or a whole row. Try parts against each other, or play a song live.
- **Next to the arrangement, not instead of it.** A track you launch a clip on plays that until you click
  **Back to Arrangement**; the others carry on with the song. Drag clips between the two.
- **Record loops.** Arm a track and click a slot's red circle: recording starts on the bar, and when you
  stop, the take loops straight away.
- **What plays next.** Each clip can move on by itself: after so many bars, play the next one, or this one
  again, with a chance for each. A sentence says what it will do. The guide has recipes: a fill every fourth
  bar, a shuffle between variations.
- **Tab now swaps the arrangement and the Launch view.** The mixer is **Shift+Tab**.
- **The assistant can use it too:** `launch_view` writes and moves clips, sets what they do, and launches
  them. Only you can record.
- Songs with launch clips need Lathe 0.24.0 to push to Lathe Cloud (older Lathes don't have them).

## New in 0.23.0

- **Keys Sampler.** A new instrument that plays one sample across the keyboard: a piano note, a choir "ah",
  a bass you recorded. Drop a sample on it (or its card, or its track) and play: each note plays the sample
  repitched from its root note.
- **It hears the root.** When a sample loads, Lathe listens for its pitch (as the Tuner does) and sets the
  root note, then says what it heard. Change it with a knob, or right-click a key on its keyboard.
- **Notes that hold.** Turn on the loop and a held note plays round it until you let go, with a crossfade
  so the jump doesn't click. Start and end points, a key range, an amp envelope, a filter with its own
  envelope, tune and fine, velocity, and Poly or Mono with glide. It follows the sustain pedal.
- Every knob can be automated, and loading a sample, picking a preset or letting go of a knob is an undo
  step. Seven presets to start from: Init, Keys, Pad, Pluck, Swell, Mono Lead and Mono Bass.
- The sample is copied into the song's `Audio` folder, so Save As and Lathe Cloud keep it. It takes samples
  up to 60 seconds or 50 MB; a longer recording belongs on an audio track.
- **The assistant can use it too:** `keys_sampler` loads a sample, sets any control (the root by name,
  C3 = middle C), picks a preset and reads it back, and `describe_track` shows it.
- Songs with a Keys Sampler need Lathe 0.23.0 to push to Lathe Cloud (older Lathes don't have it).

## New in 0.22.0

- **Favourite plug-ins.** Click the star on a plug-in in the Plug-in Browser (or right-click it > **Add to
  Favourites**) and it's a favourite. **Favourites**, next to Effects and Instruments, lists only those. Lathe's
  own devices can be favourites too.
- **One click away.** **+ Add plug-in** in the device panel, and **+** on a mixer strip, list your favourites
  first.
- Favourites belong to your computer, not the song, and stay after a plug-in scan. One you uninstall is
  remembered, and comes back if you install it again.
- **The assistant can use them too:** `list_plugins` marks your favourites and can list only those, and
  `favourite_plugin` adds or removes one.

## New in 0.21.1

- **Fixed a crash when quitting.** If a MIDI keyboard or controller sent something at the moment Lathe was
  closing, Lathe could crash on its way out.
- **Clearer crash reports.** On Windows, a report now always says where Lathe stopped. On every system it
  says whether Lathe was closing. Still nothing from your songs, and still only sent if you say so.

## New in 0.21.0

- **Tempo and pitch for audio clips, separately.** Slow a track down without it sounding lower, or move it
  to another key without it speeding up: right-click an audio clip > **Tempo and Pitch...**. Tell Lathe the
  tempo the audio was played at (or click **Detect** and it listens for it), tick **Follow song tempo**, and
  the clip stretches to the song's tempo and keeps following it, its pitch untouched. Shift the pitch by
  semitones, with cents for fine tuning, and the tempo stays put.
- **Mashups.** Say what key a clip is in and click **Match Song Key**: it moves to the song's key by the
  smaller step (A minor into an F# minor song is -3, not +9), and a minor key fits its relative major. Two
  techno tracks at 160 BPM in A and 143 BPM in F# now play together, in time and in key, in a few clicks.
- Drums stay tight: the stretching is Signalsmith Stretch, rendered in the background at full quality (a
  clip says **Stretching...** for a moment after a change). Exports, Compare and Join get exactly what you
  hear, and Convert to MIDI reads the clip in its new key.
- **The assistant can do it too:** `clip_tempo_pitch` reads, sets and detects a clip's tempo, pitch and
  key, and matches the song's tempo or key.
- Songs with these settings need Lathe 0.21.0 to push to Lathe Cloud (older Lathes would play the clips
  as recorded).

## New in 0.20.0

- **Getting Started.** New to Lathe? A short checklist now sits in the corner of the window: play the
  welcome song, hook up your audio interface, record a take, export a mix, and (if you like) share a song
  with a bandmate on Lathe Cloud. Each step ticks itself off when you do it. **Show Me** points right at
  the button you need, or opens Export or Share for you. Fold it to one line or close it; **Help > Getting
  Started** brings it back. It only shows up by itself the first time Lathe runs, and what you've ticked
  stays on your computer.
- **The assistant can walk you through it:** `getting_started` says which steps are done and what's next,
  and can do any step's Show Me.

## New in 0.19.1

- The Drum Sequencer release, built properly: 0.19.0's builds didn't finish, so this is the first
  release with everything below.

## New in 0.19.0

- **The Drum Sequencer.** Open a MIDI clip and pick **Drum Sequencer** from the menu in the piano roll's
  toolbar: a row per drum and a step per sixteenth, like a drum machine. Click a step to add a hit, drag to
  paint a run of them (or wipe them out), and set how hard each one plays in the velocity lane underneath.
  Steps can be 1/4 to 1/32 or triplets. It edits the same notes as the piano roll, so you can switch back and
  forth and lose nothing: a hit played a little off the beat, or held longer, stays exactly as it was. Mute
  or solo a drum while you work on it. Lathe remembers which editor each track uses, and saves it with the song.
- **Chance, dice and polyrhythms.** Give any hit a chance of playing (switch the lane at the bottom to
  **Chance**), and it plays only some of the times it comes round, so a loop keeps moving. The dice on each
  row roll a new part that suits the drum (busy hats, kicks on the downbeat, snares on the backbeat), sparse
  to busy, one undo step a roll. And each row can have its own length: a 3-step rim against a 16-step kick,
  its first pass repeating through the clip while you edit it.
- **Made for the Drum Sampler.** On a Drum Sampler's track the sequencer opens on its own, with a row for each
  of the 16 pads named after its sample (empty pads dimmed). Click a row's name to hear it, **Pad** to open
  that pad on the Drum Sampler, and drop a sample on a row to put it on that pad. From the Drum Sampler,
  **Drum Sequencer** comes straight back to the pad's row. Without a Drum Sampler, the rows are Lathe's drum
  notes (kick, snare, hats, toms, cymbals), plus any other note the clip uses.
- **The assistant can work the grid too:** a new `drum_pattern` tool reads and writes a clip's part lane by
  lane (`"kick": "x... x... x... x..."`), by pad, drum or sample name, as one undo step. It sets chances and
  lane lengths, rolls the dice, mutes lanes while you listen and chooses which editor a track opens in;
  `describe_track` says which, and `get_notes` and `write_notes` carry a note's chance.

## New in 0.18.4

- **A new invite password when the first one expired.** The temporary password in a Lathe Cloud invite
  only lasts a few days. If yours has run out, the sign-in window now says so and shows **Send Me a New
  One**, which emails a fresh temporary password to that address. Type it in, sign in, and choose your own
  password as usual. It only works for an account that hasn't signed in yet, and only a few times a day.

## New in 0.18.3

- **Pick a MIDI input channel.** A MIDI track used to hear all 16 channels of its MIDI input. Beside its
  input, in the track header and the mixer strip, you can now choose **All channels** (still the default)
  or **Channel 1** to **Channel 16**, so the track only hears notes, controllers, pitch bend and aftertouch
  on that channel. Play two tracks from one keyboard split into zones, or pick one part out of a sequencer.
  Clock and other system messages still get through. It's saved with the song (older songs open as All
  channels), and Undo takes it back.
- **The assistant can set it too:** `set_input` takes `midi_input_channel`, and `describe_track` reads it back.

## New in 0.18.2

- **Fixed:** on Windows, a Lathe Cloud change summary named a Drum Sampler pad's new sample with a stray
  slash ("/Snare on pad 1"). It now reads "Snare on pad 1", as on the Mac.

## New in 0.18.1

- **Contact Lathe.** A new Help menu: **Lathe Guide**, **Contact Lathe…** (an email to hello@getlathe.app
  with your Lathe version and system already filled in) and **Report a Problem…** (a new GitHub issue,
  filled in the same way). The Lathe Cloud sign-in window gives the address too. Questions, help getting
  a band set up, or just telling me what's annoying: I read every one.
- **Fixed:** a possible freeze in the Drum Sampler when letting go of a pad's knob while its settings were
  being restored (undo, or opening a song).

## New in 0.18.0

- **Drum Sampler: your own drums.** A new instrument with 16 pads, one sample each. Drop a WAV, AIFF, FLAC
  or MP3 onto a pad (or several onto the device or its track, to fill the empty pads), click a pad to hear
  it, right-click for Replace, Clear, Show in Finder, Copy and Paste. The pads play Lathe's drum notes
  (kick on C1, snare on D1, the hats on F#1, G#1 and A#1...), so drum parts written for Drums play the same.
- **Each pad has its own controls:** tune and fine tune, start and end, reverse, attack and decay, one-shot
  or gate, a low-pass filter (softer notes can play darker), level, pan and a choke group, so the closed
  hat cuts off the open hat. Every knob can be automated, and loading samples, kits and moving knobs undo.
- **Kits.** Save every pad as a kit and load it in any song. Two starter kits come with Lathe, Simple 909
  and Simple 808, made from Lathe's own Drums.
- **Samples travel with the song.** A pad's sample is copied into the song's Audio folder like an imported
  clip, so Save As and Lathe Cloud keep it, and a bandmate who pulls the song gets your kick and snare.
  A pad takes samples up to 30 seconds or 25 MB; a longer recording belongs on an audio track. Songs with
  samples on a Drum Sampler need 0.18 to push, so update everyone in the band.
- **The assistant can build a kit:** put samples on pads, set any pad's controls, and load or save kits
  (`drum_sampler`), and `describe_track` reads every pad back.

## New in 0.17.2

- **Comments know which revision they're about.** A comment on a track remembers the revision your copy
  was on ("Left on revision 12"). When someone pushes a change to that track afterwards (its clips,
  plug-ins, EQ or automation), the conversation says "this track has changed since", the bubble gets a
  small ring, and the Comments window says so too. So "this fill is late" doesn't quietly point at a
  new take. Comments from before 0.17.2 keep working, without the marker.
- **Drag a bubble to move a comment**, along its lane or onto another track. It snaps to the grid like a
  clip (hold Alt to place it freely). You can move your own comments, and the song's owner can move any.
  Moving one stamps it with your revision. Songs that aren't in the cloud can move theirs too.

## New in 0.17.1

- **Automate your plug-ins.** A lane can now drive any knob on a track's plug-ins, Lathe's own devices
  and VST3s alike, including ones that run separately: open a filter over the build, add reverb mix on the
  last chorus, switch a synth's wave for the bridge. Click a lane's name, then **Plug-ins**, the plug-in and
  the knob. Points show in the knob's own units ("2.5 kHz", "Saw"). Playback, exports and every number of
  processing cores play it the same, on a 64-sample grid that doesn't depend on your buffer size.
- **Knobs follow, and you can take over.** An automated knob turns with its lane on Lathe's device panels
  (with a dot beside it) and in a VST3's own window. Turn it and you override the lane, as with faders,
  until you re-enable it (click the dot, the lane's ↺, or **↺ Automation**). Right-click a device knob
  for **Show Automation**.
- **Removing a plug-in removes its lanes**, and undo brings both back. Lanes stay on their plug-in when
  you reorder the chain.
- **Lathe Cloud and the assistant know them.** Change summaries and merge choices name the plug-in and
  knob ("Poly Synth › Cutoff automation added"). The assistant reads and writes plug-in lanes. Songs with
  plug-in lanes need 0.17.1 to push, so update everyone in the band.

## New in 0.17.0

- **Automation.** Fade the song out, ride a vocal, bring the guitar up for the solo, sweep a pan, mute a part
  for one verse or open up the reverb on the last chorus. Click **A** in a track's header to show its lanes
  for volume, pan, mute and each send, then click to add points, drag to move them, Alt-drag to bend a line
  into a curve, or right-click for steps. Returns and the master have lanes too: right-click a fader in the
  mixer, then **Show Automation**. Every edit is one undo step.
- **Faders follow along.** While a lane plays, its fader or knob moves with it. Grab it and you take over
  (the lane goes grey) until you click **↺ Automation**. Exports play what you hear, and the export window
  says when a lane is overridden.
- **The AI assistant writes automation too.** Ask for "a fade-out over the last four bars" or "the guitar
  3 dB louder in the solo": it writes the lane, and sees each track's lanes when it reads the session.
- **Lathe Cloud keeps lanes safe.** Change summaries show automation by bar, and lanes merge one at a time.
  Songs with automation need Lathe 0.17: older versions can open them, but can't push them (they'd drop
  the lanes), so update everyone in the band.

## New in 0.16.0

- **A much better piano roll.** Draw a note and its length in one drag (double-click and drag, or turn on
  **Draw** with B), and new notes take the last length you used. Copy, cut, paste and duplicate notes
  (Cmd/Ctrl+C, X, V, D), Alt-drag to copy, nudge with ← → and change lengths with Shift+← →, resize from
  either end, and right-click for Legato, Split at Grid, Glue, Reverse and Invert. Every edit is one undo step.
- **Velocity that keeps the dynamics.** Dragging several notes' velocity moves them together, louder ones
  staying louder, and a drag across the velocity lane draws a ramp.
- **See where you are.** A ruler with the song's bars (click it to move the start marker, drag the clip's end
  to resize it), note names on notes and keys, a readout of the note under the mouse, and rows outside the
  song's key shaded. Z zooms to fit, Alt+scroll makes rows taller, and pinch zooms.
- **More grid and quantize.** A bar to 1/64, Adaptive (follows the zoom) and Off; quantize strength, swing,
  and starts only. Click a key to select every note of that pitch.

## New in 0.15.1

- **Play Along's chords on every instrument.** The chord sheet now shows ways to play each chord on the
  instrument you've picked: ukulele shapes on all four strings, bass shapes with the root lowest, and keyboard
  voicings in each inversion (and spread), drawn as keys. The one you pick is outlined on that instrument.

## New in 0.15.0

- **A chord sheet in Play Along.** Turn on **Chords** to see the chords of the key at the playhead, step by
  step (I, ii, iii, IV, V, vi, vii° in major; i, ii°, bIII, iv, v, bVI, bVII in minor; the modes, harmonic
  minor, pentatonics and blues too), with their 7ths, sus and power chords. Pick one and a voicing: open
  chords, barre shapes up the neck, or triads on the top strings, drawn as chord diagrams and outlined on the
  guitar. It follows key changes, keeping your place in the key, and shows what each chord becomes in the
  next key as it nears.
- **Play Along is easier to read.** One instrument at a time, a clearer panel for the key now and the next
  change (with how many bars or beats away it is), and notes spelled as the key is written (C# in D
  harmonic minor). The window scrolls when it's short.

## New in 0.14.3

- **The mixer fits a short space.** With the plug-in tray dragged tall (or a small window), the mixer's strips
  keep their faders, levels and record, solo and mute buttons. The inserts, EQ, routing and sends step aside
  in turn, then the pan knob moves beside the fader; only past that does the mixer scroll.

## New in 0.14.2

- **Clearer tool descriptions for AI apps.** The AI assistant's tools now say outright that they can remove tracks,
  that only you can start a recording, and when to compare mixes rather than measure one. Scored with
  [TDQS](https://tdqs.dev/), the tool set rates A.

## New in 0.14.1

- **A track can have a key of its own.** For a part in a different key or mode from the band, like a solo in
  dorian: right-click the track's header and choose **Own Key**. Its keys show on a strip at the bottom of the
  track. In **Play Along**, each instrument can follow the song's key or a track's own, and picks a track named
  after it by itself ("Bass" for the bass). The AI assistant can set a track's keys too.

## New in 0.14.0

- **Play Along.** A new **Key** lane under the bar numbers holds the song's key, bar by bar: click it to set the
  key or add a key change. **View > Play Along** then shows where those notes are on a guitar, bass, ukulele or
  keyboard, and follows the song as it plays. In the bar before a key change, the next key's notes fade in so it
  doesn't catch you out.
- **The AI assistant can set the keys.** Ask it to work out the keys of a song, and it reads the notes and fills in
  the key lane for you (one undo step).

## New in 0.13.14

- **Fixed a crash at start-up on Macs using one device for input and another for output** (say, the built-in
  microphone and headphones), when either one changed as Lathe opened it, like after waking from sleep. The fix
  was made in 0.10.2 but never made it into a download, up to and including 0.13.13: the release builds left out Lathe's changes to JUCE,
  the library Lathe is built on. They're in now, and a build without them stops instead of shipping. The same
  slip kept the keyboard shortcuts out of the Mac menu bar; they're back too.

## New in 0.13.13

- **Opening a song shows its plug-ins loading.** A song with big instruments used to freeze Lathe for as long
  as they took, with nothing on screen. Now a progress bar names each plug-in as it loads, and **Cancel** keeps
  the song you had open.
- **Join Clips shows progress on long audio.** Joining more than two minutes of audio renders in the background
  with a progress bar and **Cancel**, instead of freezing Lathe until it's done.

## New in 0.13.12

- **Convert to MIDI hears real drums.** On a real recorded kit (close mics and overheads, bounced to one track)
  it used to add a snare or a kick for every ripple in the drums' ring and the room: two and a half times as many
  notes as were played, and nine snares for every real one. Now it finds 98% of the kicks and 96% of the snares
  with almost nothing extra, and nine in ten cymbal hits, including the ones played on a kick. Crashes come out
  as cymbals, not snares.

## New in 0.13.11

- **No more false "Recover unsaved changes?"** Choosing **Don't save** when closing or quitting left the
  minute-by-minute autosave behind, so opening the song next time offered to recover changes you'd chosen to
  throw away, as if Lathe had crashed. Don't save now drops the autosave too. The offer only appears after
  Lathe really did close unexpectedly.

## New in 0.13.10

- **Bounce Group to Audio Track records what you hear.** It used to take only the group's bus or the tracks
  playing straight to the master, so a drum group playing into a drum bus return gave nothing but a line in the
  status bar. Now it records everything the group puts into the master: its tracks plus the returns they play
  into or send to (drum bus, reverb), with only the group in them. Soloing the new track sounds like soloing
  the group. When it can't bounce, it says why in a message.

## New in 0.13.9

- **A progress bar for Save As.** Save As copies every audio file into the new project's folder, and with a lot
  of long stems that used to freeze Lathe. Now it copies in the background, with a progress bar that names the
  file it's on and a **Cancel** button that leaves everything as it was.
- **A progress bar for Lathe Cloud.** While you push or pull, the cloud label in the status bar fills like a
  progress bar and names the stem it's on ("Uploading Kick.wav (3 of 12)"). Click it to stop; nothing changes
  in the cloud or in your project.

## New in 0.13.8

- **A progress bar when importing audio.** Importing used to freeze Lathe until every file was copied and
  converted. Now the copying happens in the background, with a progress bar that names the file it's on
  ("Bass.wav (2 of 5)") and a **Cancel** button. Importing a folder of stems works the same way.

## New in 0.13.7

- **Bounce a group to one audio track.** Right-click a track group's header > **Bounce Group to Audio Track**:
  five drum tracks become one stereo drum track, with the group bus's plug-ins and fader in it. It goes under
  the group, and the group is muted but kept, so you can go back. One undo takes it back.

## New in 0.13.6

- **Convert audio to MIDI.** Right-click an audio clip > **Convert to MIDI**: a sung or played melody becomes
  its notes, and a drum recording becomes kick, snare and hi-hat notes for a drum plug-in such as EZdrummer.
  They go on a new MIDI track under it, timed as played, with softer notes softer. One note at a time: chords
  don't convert yet. The AI assistant can do it too.

## New in 0.13.5

- **Save works with a plug-in's window in front.** With EZdrummer, an amp sim or any other plug-in's window
  in front, Cmd/Ctrl+S went to the plug-in, which kept it, and nothing saved. Lathe now takes Save, Save As,
  Open, New and Export Audio first, from any of its windows; everything else (a plug-in's own undo or copy)
  still goes to the plug-in.
- **Import a folder of stems as a new project.** **File > Import Folder as New Project...** puts every audio
  and MIDI file in a folder on its own track, named after the file (without the song name they all start
  with, or the number in front), in the files' order. The project runs at the stems' sample rate, and takes
  the tempo from a MIDI file if there is one.
- **The Lathe guide** at getlathe.app/docs walks through everything Lathe does, with pictures drawn from
  the app.

## New in 0.13.4

- **Export MIDI files.** Choose **File > Export MIDI File...** for every MIDI track, right-click a clip for
  just that clip (or the selected ones), or drag MIDI clips out of Lathe's window to drop them in the
  Finder, Explorer or another program as a .mid file. The tempo, time signature, track names and
  channels go with them. The AI assistant can export one too.

## New in 0.13.3

- **Import MIDI files.** Drag a .mid file onto the arrangement, or choose **File > Import MIDI File...**.
  Dropped on a MIDI track, the whole file lands there as one clip (a drum groove from a library, say);
  anywhere else, each part of the file gets its own new MIDI track. The AI assistant can import one too.
- **The assistant keeps going while you work elsewhere.** If you change one track while the assistant is
  changing another (a knob on the drums while it writes the bass), its change now goes ahead instead of
  being held back. It's still told what you did, and anything on the same tracks still stops it.
- **A swing that does nothing is pointed out.** When the assistant writes a part with a swing line that
  moves no notes (16th swing on a part in 8ths), Lathe tells it, with the fix.

## New in 0.13.2

- **A built-in tuner.** Add **Tuner** to the track you're tuning, arm it and play: it shows the note, a
  needle and how many cents off you are, from a bass's low B up. **Mute** silences the track while you
  tune, and A4 can be set anywhere from 415 to 466 Hz (440 unless your band tunes elsewhere).
- **Move several clips at once.** With more than one clip selected, drag any of them and they all move
  together, across tracks too when each lands on a track of its kind.

## New in 0.13.1

- **A built-in piano.** Add **Piano** from the plug-in menu: a modelled piano, with no samples to download.
  Choose a grand, an upright, a felt piano or an electric piano. It answers to how hard you play and to the
  sustain and soft pedals, letting go of a key damps it (except the top keys, as on a real piano), and
  Hammer, Decay, Dampers, Body and Width shape it. Eight presets to start from.
- **Box-select scrolls with you.** Drag a box to select clips and keep going past the edge of the
  arrangement: it scrolls, so one drag can take in a whole track.
- **Follow Playhead.** Turn off **Follow** (next to Loop, or press F, or View > Follow Playhead) and you
  can scroll anywhere while the song plays, instead of being pulled back to the playhead. Lathe remembers
  your choice.

## New in 0.12.21

- **Clip names are readable on dark track colours.** A clip on a dark track now shows its name in light
  text instead of near-black. Lathe's own track colours look the same as before.

## New in 0.12.20

- **Chord names spelled across a C now land in the right octave.** `{Cb}` starts on Cb3 and `{B#}`
  on B#3, the same as when you write those notes. In 0.12.19 they came out an octave off.

## New in 0.12.19

- **Chord names for AI assistants writing music.** In the note notation, a chord can now be written by
  name: `{Am7} _ {Fmaj7} _`, `{C/E}`, or `{Bbmaj7}2` for a lower octave, instead of spelling out every
  note. Velocity, timing and length work on the whole chord, as they do for any group.

## New in 0.12.18

- **Move the channel EQ anywhere in the chain.** Drag the EQ card by its name to a new place among
  your plug-ins, or use its < and > buttons. Plug-in cards can be dragged too. On the master, put
  the EQ before Mastering to shape the tone of the whole mix before the limiter. On a MIDI track the
  EQ stays after the instrument. Moving it is one undo step and is saved with the song; songs from
  before keep the EQ after their plug-ins. The AI assistant can move it as well.
- **A smoother first launch.**
  - The first time Lathe opens, it no longer picks a device that can't play sound, such as one
    that routes audio between apps for screen recording or calls. So the welcome song plays when you
    press Space.
  - The "Press Space to play it" hint comes back until you've played the welcome song, instead of
    disappearing behind the first-launch question.
  - If Lathe on Windows is opened from inside the zip, or Lathe on a Mac is opened straight from
    Downloads, it now says so and how to fix it: extract the zip first, or move Lathe to
    Applications. Otherwise updates and some features don't work.

## New in 0.12.16

- **The AI assistant knows where the master's EQ sits.** The channel EQ on the master comes after
  Mastering, so a boost there can push the mix past the limiter. For tone changes on the whole mix,
  the assistant now adds an EQ plug-in before the limiter instead.
- **Windows crash reports can be traced.** Each Windows release now keeps its debug symbols on the
  side (not in the download), so a crash report you send from Windows can be turned into the exact
  place in the code that failed.

## New in 0.12.15

- **The AI assistant tools read and write parts more like a musician would.**
  - After writing a pattern, the reply says which lines looped to fill the bars and how many times
    ("bass: 4 bars, played 4 times"), so a short line left running under the wrong section is easy
    to spot.
  - Reading a swung part back gives a `swing 60%` line and a plain grid, instead of an offset on
    every other hit.
  - A hit played just before a bar line reads back as early on the next bar, not as the very end
    of the bar before.
  - `humanize 5ms 6vel all` loosens notes that set their own velocity or timing too, so a part with
    written dynamics can still be played a little loose.

## New in 0.12.14

- **Lathe for Windows is now signed.** Lathe and its helpers carry a verified publisher signature, so
  Windows shows who made them instead of "Unknown publisher". Windows may still warn about a new download
  for a while until enough people have installed it; choose "More info" and "Run anyway" if it does.

## New in 0.12.13

- **A shorthand for AI assistants writing music.** The AI assistant tools now write and read parts in a
  short text notation: drum-machine grids (`kick x... ..x. x... ....`) and lines of notes
  (`bass: c2 ~ [c2 c2:70-6ms] ~ | f1=2 _ ~ g1`), with velocity, timing in milliseconds and length on any
  note when you want them, plus swing and humanize. A part takes a fraction of the tokens a list of notes
  did, the assistant no longer writes a script to make one, and a mistake is reported with its line and
  bar before anything changes. get_notes answers in the same notation, ready to edit and write back.
  [How it works](https://github.com/taddeimania/lathe/blob/main/docs/notation.md).

## New in 0.12.12

- Fixed: on macOS, Lathe could crash right after you quit it, while it was signed in to Lathe Cloud. Your
  work was already saved; it just showed a crash report on the way out.

## New in 0.12.11

- **Notes are now Comments.** "Notes" kept getting mixed up with musical notes, so the remarks you pin to
  a moment in a track, and the song-wide ones, are called comments everywhere: the top bar, the menus,
  and the listening page. Nothing else about them changed, and existing ones are all still there.
- **Menus show their keyboard shortcuts** on macOS, and their ticks stay right: View > Show Bottom Panel
  and the comment filter no longer stay ticked after you change them some other way.
- **Audio / MIDI Settings scrolls** when your screen is shorter than the window, so nothing is squashed
  or out of reach, and **Add Folder...** picks an extra plug-in folder for you instead of typing its path.
- **One Export.** File > Export Audio does it all: choose "Only the tracks ticked below" in the dialog to
  export some tracks. Right-click a track still has Export This Track.
- **The loop strip is harder to hit by accident.** A click at the top of the ruler places the start marker
  like anywhere else; only a drag changes the loop. The strip is shaded so you can see where it is.
- **Any track colour.** Colour > Other... opens a full colour picker.
- The welcome song moved to File > New from Template.

## New in 0.12.10

- **Crash reports, only if you say so.** If Lathe crashes, the next time it opens it shows you a short
  report (Lathe's version, your system, and where in Lathe it stopped; nothing from your songs) and
  asks whether to send it. Settings > Privacy can make that always or never.
  [What's in a report](https://getlathe.app/privacy.html#crashes).

- **A plug-in that crashes Lathe while a song opens won't do it twice.** Some plug-ins can't take
  settings saved by another version or on someone else's computer. Lathe now remembers which one
  was loading when it crashed and runs it separately from then on, so the song opens.
- Fixed: a missing plug-in on the master didn't load after a plug-in scan found it.

Crash reports need the updated Lathe Cloud server (lathe-backend: `terraform apply`).

## New in 0.12.9

- **Notes stay on the right track.** Each track now has a permanent tag that notes point at, so a
  note can't end up on the wrong track when two of you add tracks at the same time, or when a track
  is deleted and a new one takes its place.
- **A note on a track you don't have says why.** Notes are live but tracks are pushed and pulled, so
  a note can be on a track that isn't in your copy. The Notes window now says "not pulled yet",
  "not pushed yet" or "deleted" instead of "track not here".

- **Export to a folder of your choice, and Lathe remembers it.** In File > Export, Choose... a folder
  (your Desktop, a shared drive) and the files go straight into it, next time too. Use the song's
  Exports folder switches back. Exporting again never replaces a file: it's saved as "Song (2)".

Needs the updated Lathe Cloud server (lathe-backend: `terraform apply`).

## New in 0.12.8

- **One question on a new install.** The first time Lathe opens after you install it, it asks whether
  it may share a few anonymous milestones, like the first time you record something, so we can see
  where new people get stuck. Nothing is sent unless you say yes, and updating Lathe never asks.
  Change it any time in Settings, under Privacy. Exactly what's sent: [getlathe.app/privacy](https://getlathe.app/privacy.html#app).

## New in 0.12.7

- **Export to FLAC, MP3, AIFF or Ogg Vorbis**, not just WAV. Pick the format and its bit depth or
  bit rate in File > Export. MP3s are tagged with the song's name and play back gaplessly. Your AI
  assistant can export in any of them too.
- **Compare: Mark Before and Update Now can be cancelled.** While one is measuring, its button reads
  Cancel (or press Escape), and that side stays as it was.

## New in 0.12.6

- **Your AI assistant can EQ.** It can set any band of a track's channel EQ, so when it hears two
  parts fighting it can make the cut itself instead of telling you where to. One undo takes it back.
- **Compare** (View menu, Cmd/Ctrl+K). Mark Before, change the mix, press Update Now, and switch
  between them while they play to hear what you did, with a reference track of your choice next to
  them, all at matched loudness. Lathe measures each (loudness, peaks, width, the balance across
  seven bands) and says what changed. Your AI assistant can mark Before and compare too.
- **Undo History** (Edit menu, Cmd/Ctrl+Alt+Z). Every step since you opened the song, newest first,
  with who made it, you or the assistant, and what it did. Click a step to go back to just before it,
  or take back the assistant's latest run of changes in one click.
- **Fader, pan, send and EQ moves can be undone**, yours and the assistant's. A drag is one step.
- **Run a plug-in separately.** Right-click a plug-in that keeps crashing and tick Run Separately: it
  runs in its own helper program, so if it crashes Lathe keeps playing and only that plug-in goes
  quiet. Right-click > Restart brings it back with its settings.
- **Fixed: Lathe wouldn't start on some Windows PCs** ("MSVCP140_ATOMIC_WAIT.dll was not found").
  The C++ runtime is now built into Lathe, so it no longer needs the Visual C++ Redistributable.
- **Pushing counts audio files, not clips.** A take split into twenty pieces is one file to check.

## New in 0.12.5

- **Work alongside your AI assistant.** Keep working in Lathe while it does. If you change the song
  between its steps (a track, a plug-in, a clip, the tempo), its next change is held back and it's
  told what you changed, so it looks again instead of working from an out-of-date picture. Faders,
  pans and mutes don't stop it; it's just told.
- **Pause it.** While the assistant works, a bar under the transport says what it did last. Press
  Pause and it stops at its next step and waits; press Continue when you want it to carry on.

## New in 0.12.4

- **Someone pushed first? Get theirs, then put yours on top.** Lathe sets your changes aside (safe in
  History), opens the newest revision so you can listen, and puts your changes back on top. If you
  both changed the same thing, it asks which to keep. Nobody's revision is pushed over any more.

## New in 0.12.3

- **Space plays and stops from anywhere**, plug-in windows and the mixer included.
- **Share a song so a bandmate pushes only their own track.** They can change anything on their
  computer; only that track goes up.

## New in 0.12.2

- **Your AI assistant can listen to the mix.** A new tool, analyze_mix, renders the song (or some
  bars) without playing it and tells the assistant what you'd check by ear: loudness by section,
  clipping and true peak, the balance across the frequency range, stereo width (and whether the low
  end is mono), which tracks you can't hear, and which ones fight over the same frequencies. So it can
  mix, then check what its change did.
- The AI assistant page on getlathe.app now has the whole session: the assistant listens to its
  mix, masters it and exports it.
- The export status line names the export folder instead of its whole path.

## New in 0.12.1

- **A page for the AI assistant**, getlathe.app/ai.html, where an assistant builds a song in Lathe
  step by step. Every picture of Lathe on it is drawn by Lathe after the assistant's real tool calls
  (`Lathe --screenshots`).
- The status bar now says "AI assistant:" for everything the assistant does (some said "Assistant:").
- **Fixed: 0.12.0 didn't build for Windows.** 0.12.1 has Windows downloads again, with the four new devices.

## New in 0.12.0

Four new built-in devices, with presets to start from:

- **Multi Synth.** Eight voices, 24 models in one instrument: analog, FM, wavetables, formants,
  chords, speech, swarms, plucked strings, bells and drums. Three tone controls work on every model,
  and an envelope can move them.
- **Resonator.** A struck and plucked body: bells, bars, single and sympathetic strings, FM tones
  and chord strings. Play harder and it's louder and brighter.
- **Grains**, an effect. Cuts what you play into grains and plays them back shorter, longer,
  shifted, scattered or frozen, from clean to worn tape.
- **Random Notes**, a note generator. Put it before an instrument and it writes a melody in time with
  the song, in the scale and range you choose. Turn up Déjà vu to make it repeat itself, and pick a
  Variation for a different melody. The same Variation always plays the same notes.

Your AI assistant can use all four, and set every one of their controls.

## New in 0.11.1

- **Your AI assistant can change plug-in settings.** Two new tools read and set any setting a plug-in
  publishes, on Lathe's own devices and on VST3s: pick a Drums kit, change a synth's wave, set a
  delay time. Numbers are in the setting's own units, and menus are picked by name.
- **Your AI assistant can start, open, save and export projects.** It can make a new project (or
  one from your templates), open one by name, save it with a name it chooses or you give it, and
  export the mix or stems. After an export it hears the level in numbers: peak and loudness. It
  won't replace a project with unsaved changes unless it's told whether to save them first.
- **A new Lathe icon**, the same mark as on getlathe.app.

## New in 0.11.0

- **Invite anyone with a link.** Cloud > Invite Someone by Link makes a link to a page on
  getlathe.app. Whoever opens it types their email: if they're new, Lathe Cloud makes them an
  account and emails a password. You become friends, and if the link is for the open song, it's
  shared with them (to edit, or view only). When they sign in, Lathe offers to open it. Links
  work for 14 days, for up to 10 people.
- **Cloud > Join with an Invite Link**, for someone already in Lathe: paste the link.
- **Share a listening link.** Cloud > Share a Listening Link renders the song's mix, uploads it,
  and gives you a link anyone can play in a browser, without Lathe or an account. Listeners can
  leave a note at a moment in the song; it shows up in Notes for everyone on it. Share the
  latest mix again after changes and the link stays the same; Stop Sharing ends it.
- **A new install opens a song.** "Welcome to Lathe" is four tracks made with Lathe's own Drums,
  Bass Synth and Poly Synth through its Reverb and Delay, so there's something to play straight
  away. It's in your projects folder, and File > Open the Welcome Song brings it back.

## New in 0.10.3

- **Signing out of Lathe Cloud works properly.** On the Mac the Cloud menu didn't update after
  you signed in or out, so it kept showing the old account. It now changes straight away, along
  with your plan and friend requests. Signing out also ends the sign-in on the server, forgets
  that account's plan, friend requests and song roles, and closes its Projects and Friends windows.
- Signing in fetches your plan, friend requests and your role on the open song right away,
  instead of up to two minutes later.
- An answer from Lathe Cloud that arrives after you've signed out (or in as someone else) is
  ignored, so the old account's projects or friends can't reappear.
- An open Friends window updates when a friend request arrives.

## New in 0.10.2

- **Fixed (Mac): a crash when changing audio devices.** With the input and output on
  different devices (say the built-in microphone and headphones), switching one of them
  could crash Lathe. The fix is in the audio device code Lathe is built on.

## New in 0.10.1

- **Fixed: Poly Synth could burst to full volume at random.** Its chorus sometimes read
  one step past the end of its buffer, which came out as a loud spike on one channel
  (and through any reverb or delay it was sent to).
- **Fixed: the Drums rim shot was far too loud** (about 18 dB over the other drums, on
  every kit). It now sits with the rest of the kit.
- Drums respond properly to velocity: soft notes are now really soft (velocity 64 is
  about -9 dB, 32 about -18 dB).
- Fixed: asking the AI assistant for a second CPU measurement straight after the first
  could be refused with "already measuring".

## New in 0.10.0

- **Lathe comes with its own instruments.** Bass Synth (mono, with a sub and glide),
  Poly Synth (eight voices for pads, keys, brass and plucks) and Drums, with four
  synthesized kits: Simple 909, Simple 808, Simple 606 and Simple 707, on the usual drum
  notes.
- **And its own effects.** Reverb (small room, room, chamber, hall, plate, spring), Delay
  (digital, tape, analog, lo-fi, synced to the song), Compressor, Saturator (tape, tube,
  clip) and Mastering (five styles, four loudness targets, and Learn to set the levels
  for your mix).
- Every one has presets and the same simple panel. Nothing to install: they're built in,
  so a bandmate who opens your project has them too.
- Put Reverb or Delay on a return and it starts 100% wet.
- **Hear notes in the piano roll.** Click or drag the keyboard on the left to play a
  pitch through the track's instrument, and notes sound as you add, grab, drag and
  transpose them. No need to press play. Hear notes in the toolbar turns it off.
- **The plug-in browser** (Cmd/Ctrl+B) lists Lathe's own devices, then everything
  installed on your computer. It no longer downloads plug-ins.
- The AI assistant knows the built-in devices: "add a return with Reverb and send the
  drums to it" just works.
- **The AI assistant can write notes.** "Put a four-on-the-floor beat on a new 909 track"
  writes the clip, as one undo step.

## New in 0.9.1

- The AI assistant's CPU measurements report the computer, its cores, the interface and
  the buffer size. The power, Low Power Mode and temperature readings are gone for now.

## New in 0.9.0

- **Undo covers the whole session now**, not just clips and notes: adding, deleting and
  moving tracks and returns, groups, plug-ins (added, removed, reordered, bypassed),
  inputs, outputs, sends, names, tempo and time signature. A deleted track comes back
  with its plug-ins still loaded and set up. Faders, pans and send levels aren't part of
  undo yet: they stay where you left them.
- **Your AI assistant can build the session.** "Add a MIDI track with an arpeggiator into
  a synth, and a reverb return the drums send to" makes the tracks, loads the plug-ins in
  the right order, and sets the routing and sends. Everything from one
  request is a single undo step.
- **It can measure what your session costs.** It plays some bars and reports the CPU
  load (average, worst moments, missed deadlines), each track's own cost with its
  plug-ins, and the conditions (computer, cores, interface, buffer size).
  It can also compare 1 core with all cores on your own song.
- A new send to a return was silent until something else changed the session. Fixed.

## New in 0.8.0

- **Lathe uses all your cores.** Tracks and their plug-ins now play on several cores at
  once instead of one after another, so big sessions fit where one core used to run out.
  On an M1 Pro (6 performance cores), twelve heavy synths went from 42% of the audio
  deadline to 9%, and a 32-bar export from 16.3 s to 5.5 s. Nothing sounds different:
  the output is identical to the sample.
- **Options > Audio / MIDI Settings > Processing cores**: Auto (one per performance core) or
  a number. 1 plays one track at a time, as before, in case a plug-in misbehaves.
- **`Lathe --benchmark`** times the audio engine on one core and on all of them, with
  made-up sessions full of heavy plug-ins, and saves the results as a CSV. See
  docs/performance.md.

## New in 0.7.4

- **Your AI assistant can play exactly what you ask for.** "Play bars 9 to 13" stops
  right at bar 13, to the sample: Lathe stops by itself rather than waiting for the
  AI to say so.
- **It can set the loop and play it a number of times**: "loop bars 17 to 25 and play
  it three times" sets the loop brackets, plays three passes and stops at the loop end.
- `describe_session` shows where playback will stop, and how many loop passes are left.

## New in 0.7.3

- **The Mac version is signed and notarized by Apple.** Download it, unzip,
  and double-click to open.
- Downloads now come from [getlathe.app](https://getlathe.app) as well as here.
- The user guide is in the download, in the `docs` folder.

## New in 0.7.2

- **`Lathe --screenshots <folder>`** draws a made-up demo song's windows (arrangement,
  an open note, mixer, History) to image files and quits, for the website. It
  doesn't touch your settings, audio device or plug-ins.
- Fixed: notes and History said "1 days ago". They say "yesterday" now.

## New in 0.7.1

- **Lathe picks your audio interface on first run**, whichever brand it is: the
  device with the most inputs (ASIO on Windows, Core Audio on the Mac), with all
  its channels on. Before, it only looked for one maker's interfaces.
- The eight-input tracking template is now called **8-Input Tracking**.

## New in 0.7.0

- **AI assistant connection (MCP).** Let an AI app on your computer, like Claude
  Desktop or Claude Code, look at your project and play or stop it: ask "why
  can't I hear MIDI 2?" or "what does the bass play in bar 5?". It sees tracks,
  routing, monitoring, plug-ins (and which ones generate notes), clips and notes,
  and points out likely reasons a track is silent. It can't change the project
  yet. Turn it on in **Options > AI Assistant...**, which also shows the setup to
  copy into Claude Desktop or Claude Code. It's off until you turn it on, only
  listens on this computer, and needs a secret key that Lathe makes fresh each
  time.

## New in 0.6.1

- **Record the notes a plug-in generates** (an arpeggiator, or a generator like
  a note generator). Arm its MIDI track and record: Lathe records the notes the generator
  hands to the instrument, exactly in time (then bypass the generator so it
  doesn't play along with the clip). Or pick its track under **From a track** in
  another MIDI track's input box, and record there.

## New in 0.6.0

Everyone sharing songs should update: songs pushed from 0.6.0 can't be pulled by
older versions of Lathe.

- **Takes go up compressed**, losslessly (FLAC): about half the size, so pushes
  and pulls take about half as long. What you pull back is identical, byte for
  byte, to what was recorded, and every download is checked.
- **Plans.** Free accounts can join songs shared with them (and push, as
  editors). Starter: your own songs in the cloud, up to 5 GB each, 50 GB in all.
  Pro: 25 GB songs, 250 GB in all. Your plan shows in the Cloud menu.
- **The cloud keeps each song's newest 5 revisions** (20 on Pro). In History,
  **Keep** a revision (a mix you sent, say) and it stays however many come after.
  Revisions the cloud let go stay in History on your computer.

## New in 0.5.7

- **Fixed: New Project could crash on the Mac** when your audio input and output
  are different devices (for example the interface's inputs and the Mac's
  speakers). Switching the sample rate (new projects use 48 kHz, and opening a
  project uses its own rate) now closes the audio device and opens it again at
  the new rate, instead of changing it while it runs.

## New in 0.5.6

- **New projects record at 48 kHz.** Before, a new project used whatever rate
  the interface was last at, often 96 kHz, whose files are twice the size. Change
  it in Options > Audio/MIDI Settings > **New projects record at**. Projects you
  already have keep their own rate.

## New in 0.5.5

- **Record a track into an audio track.** An audio track's input can now be
  another track (**From a track**, at the top of the input box). Put an
  instrument and its effects on a MIDI track, pick it as an audio track's input,
  arm the audio track and play: you record the instrument's sound, live, as
  audio. The instrument plays your keyboard without being armed itself, and you
  hear it once, through the audio track.
- Fixed: after **New Project** from a big, scrolled-down project, the new
  project's track names didn't show until you clicked somewhere.
- Lathe now connects only to Lathe Cloud: **Cloud > Cloud Settings** is gone.
- Clearer messages when something isn't available on Lathe Cloud yet.

## New in 0.5.4

- **Notes work offline.** No internet (or the cloud is down)? Add notes, reply,
  resolve, edit and delete as usual. They show at once, faded until they're
  sent, and go to the cloud by themselves when it's reachable again (Lathe tries
  every 15 seconds), even if you quit and reopen in between.
- **You can see when notes aren't syncing.** The Notes button says **Notes
  offline** (hover it for why), the Notes window says how many changes are
  waiting, and the status bar tells you when it stops and starts again.

## New in 0.5.3

- **Fixed: File > Open Recent opened the wrong project** on the Mac (often the
  same one, whichever you picked). The menu now opens exactly the file it shows.
  New from Template and Delete Template had the same problem and are fixed too.
- **A tidier top bar.** Count-in moved into the metronome's menu: click the
  arrow next to **Click** (or right-click the record button) to choose Off, 1, 2
  or 4 bars. When count-in is on, the record button shows the number of bars.

## New in 0.5.2

- **Notes on tracks.** Right-click a track at a moment in the song: **Add Note
  Here** ("The bass part doesn't sit right here, can you rework it?"). It shows
  as a speech bubble on the track.
- **Song notes** for the whole song: the plan so far, what's left, anything
  useful.
- **Conversations.** Click a note to reply. Anyone can mark it **Resolved** (or
  reopen it); authors can edit and delete their own, and the song's owner can
  delete any.
- **Notes** in the top bar lists them all and lights up when someone left
  something new. Show every note on the tracks, hide resolved ones, or hide
  them all.
- Shared songs' notes appear for everyone within a minute, no Push needed.

## New in 0.5.1

- **Count-in.** Turn on **Count-in** next to the record button and pick 1, 2 or
  4 bars. Pressing record from a stop clicks that many bars first (even with the
  metronome off), then records from the downbeat, exactly in time. The counter
  shows the beats left; Stop cancels it.
- Fixed the compiler warnings in Lathe's own code on macOS.

## New in 0.5.0

- **Friends.** Cloud > Friends: send a request to someone's email. Once they
  accept, you can share with each other. You can only share with friends.
- **Projects hold songs.** A project is a group of songs (an album, a band).
  Cloud > Projects shows your projects, their songs, and songs shared with you.
  Songs you shared before 0.5 each become a project of their own, still shared
  with the same people.
- **Share a project or one song**, with each friend able to **edit** (push) or
  only **view** (pull). Viewers can still change their own copy; they just
  can't push.
- **The owner manages it:** stop sharing (with one person or everyone), change
  someone's access, rename (shares stay), move a song to another project (people
  who only had it through the old project lose it), or delete from the cloud.
  Anyone can leave.
- **Notices.** When you're given access, lose it, or become a viewer, Lathe
  tells you. Your copy on your computer is never touched.
- **Delete templates**, built-in ones too: File > New from Template > Delete
  Template. Restore Built-in Templates brings those back.
- Cloud > Put This Song in the Cloud replaces Share This Project.

## New in 0.4.5

- **Export specific tracks.** Right-click a track and choose **Export This
  Track...** (or **Export N Selected Tracks...**, or **Export This Group...** on a
  group header). There's also **File > Export Selected Tracks...**. The Export
  window now has a **Tracks** section: all tracks as you hear them, or only the
  ones you tick. Ticked tracks play even if they're muted or something else is
  soloed, and reverb returns keep what those tracks send them. The mix is named
  after what you picked, like "Song - Bass.wav", and each ticked track or return
  can get its own file too.

## New in 0.4.4

- **Copy and paste clips.** Select a clip, press Cmd/Ctrl+C, click an empty
  spot on a track (that puts the start marker there), and press Cmd/Ctrl+V.
  The start marker moves past what you pasted, so pressing paste again lays
  copies end to end. Cmd/Ctrl+X cuts.
- **Select several clips.** Cmd/Ctrl- or Shift-click clips, drag a box around
  them on empty lane space, or press Cmd/Ctrl+A. Copy, paste, duplicate, split
  and delete work on all of them. Clips copied from several tracks paste in the
  same layout, starting from the selected track.
- **Join clips.** Cmd/Ctrl+J (or right-click > Join) turns the selected clips on
  a track into one clip. Gaps become silence. For audio, Lathe writes a new file
  that sounds exactly like the pieces did, clip gain included. Undo brings the
  pieces back.
- **You can see when you're recording.** The record button turns solid red and
  pulses, the counters turn red, and a red line runs under the transport. A red
  "Recording" clip grows on every armed track as you play.

## New in 0.4.3

- **Lathe tells you when there's an update.** A little after it opens (and then
  twice a day), Lathe asks GitHub for the latest release. If there's a newer
  one, a quiet orange **Update available** appears at the bottom right. No
  pop-ups. Click it to update with Lathe Patcher. Right-click it to see what's
  new, skip that version, or stop the checks. **Options > Check for Updates
  Automatically** turns the checks off or back on.

## New in 0.4.2

- **Group buses.** Click **FX** on a group's header (or right-click it → Add
  Plug-ins to the Whole Group) and the group gets its own bus: a channel every
  track in the group plays through. Put a compressor, a reverb, the channel EQ
  and a fader on it to process, say, all your drums at once. Tracks that join the
  group later go through it too.
- **Faster cloud transfers.** Up to 4 files (or pieces of a big file) upload and
  download at once, and a dropped connection is retried instead of failing the
  whole push. Change it under Cloud > Transfers at Once.
- **An app icon** for Lathe and Lathe Patcher.

## New in 0.4.1

- **Fixed: Lathe crashed a few seconds after opening a project whose sharing
  hadn't finished** (for example after quitting during a big upload), every time.
  If that happened to you, update and open it again: the status bar says "not
  uploaded yet", and Cloud > Push (finish sharing) uploads the rest without
  re-sending files that already went up.
- Cloud work now shows what it's doing and how far along it is in the status bar
  (checking audio files, uploading, downloading), and quitting in the middle asks
  first and stops cleanly.
- A dropped connection or timeout is now reported as an error instead of looking
  like a successful push.

## New in 0.4.0

- **Share projects through the cloud** (the new Cloud menu). Works like git, not
  like a shared document: everyone works offline, then pushes and pulls revisions.
  - **Share This Project** puts it online as r1; **Invite Someone** by email.
  - **Open Shared Project** downloads a project someone shared with you, audio included.
  - **Push** uploads a new revision with an automatic summary of what changed
    (faders, pans, sends, EQ bands, plug-in knobs, clips, tracks). Audio is only
    ever uploaded once.
  - **Pull** downloads collaborators' revisions without touching what you have open.
  - **History** lists every revision. Open any of them; what you had open is kept
    first as "Local", so nothing is ever lost.
  - If someone pushed before you, Lathe asks: pull theirs first, or push yours on
    top (theirs stays in History).
- The status bar shows which revision you're on, and tells you when a
  collaborator pushes a new one.

## New in 0.3.0

- **Lathe Patcher** (Options > Check for Updates): checks GitHub for a newer
  Lathe and installs it in place, so later updates don't need a manual
  download. This release has to be downloaded by hand one last time.

## New in 0.2.0

- **Monitor mixes** for in-ears and headphone feeds: a second mix of the same
  channels on its own output pair, with its own level, pan and mute per
  channel, its own click level, and an option to keep the click out of the
  main outputs. They're saved in projects and templates.
- **Channel EQ** on every track, return and the master: a 24 dB/oct low cut,
  a low shelf, two bells, a high shelf and a high cut, with a curve on each
  mixer strip.
- **Track groups** (Cmd/Ctrl+G): arm, solo and mute a group together, and
  fold it up in the arrangement.
- Double-click a track name to rename it. The scroll wheel scrolls the track
  list.
- Fixed: after File > New from Template, meters stayed empty and only one
  armed track recorded.

## Also in Lathe

- **Arrangement**: audio and MIDI tracks, clips with waveforms, a snap grid,
  a loop region, split, duplicate and trim, and drag-and-drop audio import.
- **Recording** on any number of armed tracks. Takes are lined up
  automatically using the latency your driver reports, plus plug-in latency.
- **Mixer**: per-track input and output routing (master, return tracks or any
  interface output), monitor Auto/In/Off, inserts, sends, pan, faders and
  meters.
- **VST3 hosting** with automatic plug-in delay compensation. Plug-ins are
  scanned in a separate helper process, so one that crashes or hangs is
  skipped instead of taking Lathe down.
- **Plug-in browser** (Cmd/Ctrl+B): installs and updates the taddeimania
  plug-ins straight from their GitHub releases.
- **MIDI**: record from any controller, edit in the piano roll, play VST3
  instruments or send to hardware.
- **Export** a mix and/or post-fader stems as 16-bit, 24-bit or 32-bit float
  WAV.
- **Templates**, plain-JSON project files with relative audio paths, atomic
  saves, and autosave with recovery.

## Install

**macOS**: unzip and move `Lathe.app` to Applications, then double-click it.
Allow microphone access when asked, or nothing will record.

**Windows**: unzip anywhere and keep `Lathe.exe` and `LatheScanner.exe`
together in the same folder. Install your audio interface's driver from its
maker first and choose its ASIO driver in **Options > Audio / MIDI Settings**. SmartScreen may warn the first time: **More info > Run anyway**.

**Linux**: unpack and run `./Lathe`, keeping `LatheScanner` next to it.
