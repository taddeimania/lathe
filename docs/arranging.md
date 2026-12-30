# Arranging

Build a song from tracks and clips: add tracks, move and copy clips, split and join them, loop a section, and group tracks that belong together.

![The arrangement of the Night Drive demo: drums, bass, guitar, keys, lead and vocal, each in its own lane.](https://getlathe.app/img/arrange.jpg)

## Tracks

There are three kinds of track:

- **Audio** tracks record and play audio: a voice, a guitar, a loop you imported.
- **MIDI** tracks hold notes, which play an instrument in the track's device panel (or a hardware synth).
- **Returns** hold shared effects, like a reverb several tracks send to. They live in the mixer. See [Mixing](mixing.md#sends-and-returns).

Add one with **+ Audio** or **+ MIDI** under the tracks, by right-clicking empty space in the arrangement, or with the keys:

| | |
|---|---|
| Cmd/Ctrl+T | Add an audio track |
| Cmd/Ctrl+Shift+T | Add a MIDI track |
| Cmd/Ctrl+Alt+T | Add a return |

Right-click a track's name for **Rename...**, **Duplicate Track**, **Colour**, **Group**, **Move up** and **Move down**, **Export This Track...** (see [Exporting](exporting.md#one-track-or-a-few)) and **Delete track**. Double-click a name to rename it in place: Return keeps the new name, Escape cancels.

**Duplicate Track** puts a copy of an audio or MIDI track just below it, called "*name* Copy": its plug-ins with their settings, clips, sends, EQ, automation and routing. The copy isn't armed, so the two don't record the same input. One undo step takes it away again.

Click a track's name to select it. Cmd/Ctrl-click or Shift-click selects several.

## Clips

A clip is a stretch of audio or notes on a track. Recording makes one, so does importing a file ([audio](#importing-audio) or [MIDI](midi.md#midi-files)), and so does writing notes.

![Track headers and clips, close up.](https://getlathe.app/img/docs/docs-tracks.jpg)

### Selecting

- **Click** a clip to select it.
- **Cmd/Ctrl-click** or **Shift-click** adds a clip to the selection, or takes it out.
- **Cmd/Ctrl+A** selects every clip.
- Dragging on empty lane space, or on a clip below its title bar, selects a [range of bars](#selecting-a-range) instead of clips.

### Selecting a range

A range is a stretch of bars on one or more tracks: everything in it, whole clips or parts of them, their automation and [LFO regions](automation.md#lfo-regions), can be cut, copied, pasted, deleted or [bounced to a sampler](#bounce-a-range-to-a-sampler) at once.

![A range of two bars across the Drums and Bass tracks.](https://getlathe.app/img/daw/daw-range.jpg)

- **Drag across empty lane space**, or across a clip below its title bar, to select a range. It snaps to the grid (hold **Alt** to place it freely). Drag up or down to take in more tracks; drag to an edge and the arrangement scrolls.
- **Shift-drag** (or Shift-click) stretches the range to where you are.
- A clip still moves by its **title bar**, and trims by its edges, as before. **Click** a clip's body without dragging to select the clip.
- **Esc**, or a click anywhere, lets go of the range.

With a range selected, the usual keys act on it:

| | |
|---|---|
| Cmd/Ctrl+C | Copy the range |
| Cmd/Ctrl+X | Cut it: what's in it goes, clips across its edges are cut there, and the space stays empty |
| Cmd/Ctrl+V | Paste a copied range at the range's start (or, with no range, at the start marker), going down from the top selected track. It replaces what was there for its length, then the start marker moves to its end, so pasting again puts the next copy right after. |
| Cmd/Ctrl+D | Duplicate the range right after itself, and select the copy |
| Cmd/Ctrl+E | Split the clips at the range's edges |
| Delete | Empty the range |

Right-click inside the range for the same, plus the bounces below. Each is one undo step.

Automation goes with the range: a cut leaves the lane holding its value at the edges, and a paste writes the copied ride in and then goes back to what the lane was doing. Tracks paste onto tracks of the same kind (audio onto audio, MIDI onto MIDI); a send or plug-in lane pastes only where that send or plug-in is, and Lathe says which lanes it left out.

### A range inside a clip

The [piano roll](midi.md#selecting) and the [Drum Sequencer](midi.md#the-drum-sequencer) have ranges too: drag along the **ruler** to select some beats (Shift-drag stretches it, a click without a drag still moves the start marker). Cut, copy, paste, duplicate, split (Cmd/Ctrl+E) and Delete then act on every note in that stretch, cutting notes across its edges in two. A pasted stretch replaces the notes where it lands, and stays inside the clip.

### Bounce a range to a sampler

Right-click inside a range and pick **Bounce to Drum Sampler Pad** or **Bounce to Keys Sampler** (also in Edit > **Bounce Range to Sampler...**). Lathe plays the range offline, with every effect, and writes it to a WAV in the song's Audio folder: one track on its own, or the mix of the tracks you selected. Then it puts it on:

- a [Drum Sampler](devices.md#drum-sampler) pad: its first empty pad or the pad you pick, on any track with a Drum Sampler, or on a new Drum Sampler track;
- or a [Keys Sampler](devices.md#keys-sampler), on any track with one or a new Keys Sampler track, to play it across the keys.

The sample is the range exactly, silence and all, so a one-bar range is a one-bar loop. A pad takes up to 30 seconds, the Keys Sampler up to 60; a longer range is refused before anything plays. Undo takes the sample (and any new track) away in one step.

### Moving and trimming

- **Drag** a clip to move it. It snaps to the grid; hold **Alt** while you drag to place it freely.
- Drag it up or down onto another track of the same kind (audio onto audio, MIDI onto MIDI).
- With several clips selected, drag any of them and they all move together, up or down too if each lands on a track of its own kind.
- **Drag a clip's left or right edge** to trim it: the hidden part is kept, so you can drag it back out.
- A clip you drop over another replaces what was underneath in that time. Undo (Cmd/Ctrl+Z) brings it back.

### Copy, paste and duplicate

Clips copied here also paste into the [Launch view](launch.md)'s slots, and the other way round.

Paste goes to the **start marker** on the selected track: click an empty spot in a lane to put the marker there, then paste.

| | |
|---|---|
| Cmd/Ctrl+C | Copy the selected clips |
| Cmd/Ctrl+X | Cut them |
| Cmd/Ctrl+V | Paste at the start marker. Clips copied from several tracks keep their layout, going down from the selected track. |
| Cmd/Ctrl+D | Duplicate the selected clips, right after themselves |
| Cmd/Ctrl+R | Rename the clip, or the track or group if you clicked its name last |
| Delete | Delete the selected clips |

### Split and join

- **Cmd/Ctrl+E** splits the selected clips at the start marker (or right-click a clip > **Split at start marker**).
- **Cmd/Ctrl+J** joins the selected clips on each track into one clip. Audio clips are rendered to a new file (with any [tempo and pitch](tempo-and-pitch.md) changes baked in); MIDI clips simply become one clip with all their notes. Joining more than two minutes of audio shows a progress bar with **Cancel**, which leaves the clips as they were.

### More on a clip's menu

Right-click a clip for **Rename...**, **Copy**, **Paste at Start Marker**, **Duplicate**, **Join**, **Split**, **Add Comment Here...** and **Delete**. An audio clip also has **Clip gain** (+6 to -12 dB), **Tempo and Pitch...**, **Follow Song Tempo** and **Match Song Key** (see [Tempo and pitch](tempo-and-pitch.md)), **Convert to MIDI** (see [MIDI](midi.md#converting-audio-to-midi)) and **Show file**. A MIDI clip has **Edit notes...** and **Export as MIDI File...**.

## Importing audio

Drag audio files (WAV, AIFF, FLAC, MP3 or Ogg) onto the arrangement, or choose **File > Import Audio...** (Cmd/Ctrl+I). Dropped on an audio track, a file lands where you dropped it. From the menu, it goes on the selected track at the start marker. If there are already clips in its way, it goes on a new track just below instead, so importing never cuts anything. Drop several files at once and each of the others gets its own new track.

Lathe copies each file into the project's Audio folder, converting it to WAV at the project's sample rate if it needs to. While it does, a progress bar shows which file it's on ("Bass.wav (2 of 5)"). **Cancel** stops the import and adds nothing. Long files that need converting (an MP3, or a different sample rate) take a few seconds each.

### A folder of stems as a new project

Got the stems of a song (from a bandmate, a session, another DAW)? Choose **File > Import Folder as New Project...** and pick the folder they're in. Lathe starts a new project with each file on its own track, from the start of the song:

- Audio files (WAV, AIFF, FLAC, MP3, Ogg) go on audio tracks; MIDI files go on MIDI tracks (add an instrument to hear them). A MIDI file with several parts gets a track for each part.
- Each track is named after its file, without what all the files' names start with or a number in front: "Night Drive_01 Kick.wav" and "Night Drive_02 Bass.wav" become **Kick** and **Bass**. Rename a track by double-clicking its name.
- The tracks are in the files' name order, so numbered stems stay in order.
- The project runs at the stems' sample rate, so they go in unchanged. If there's a MIDI file that says a tempo, the song takes it, with all its [tempo changes](automation.md#the-tempo-lane); otherwise set the tempo yourself before you edit to the grid.
- Only the files directly in the folder are imported, not ones in folders inside it. Hidden files and macOS's "._" copies are left out.
- The files are copied into the project, with the same progress bar and **Cancel**; the folder is left as it was. Save As suggests the folder's name.

## The loop, the start marker and the playhead

- The **start marker** is where Play starts and Paste goes. Click empty lane space to move it there.
- The **loop**: drag in the top strip of the ruler to set it, then press **L** (or **Loop**) to turn it on. Lathe plays it over and over, and Compare and the AI assistant's listening use it too. When it jumps back, notes still playing end the way they would if you let go of the key: a drum hit plays on to its end, a synth note rings out through its release.
- **Stop** twice goes back to the start of the song.
- **Follow** (**F**) scrolls the arrangement to keep the playhead in view while the song plays.

## The key lane

The **Key** strip under the bar numbers says what key the song is in, bar by bar. Click it to set the key or add a key change, and drag the start of a key change to move it. A track can have a key of its own (right-click its header: **Own Key from Bar N**). **View > Play Along** shows those notes on guitar, bass, ukulele and keyboard as the song plays. See [Play Along](play-along.md).

## Zoom and scroll

- **Cmd/Ctrl+scroll** zooms in and out.
- **Shift+scroll** scrolls sideways.
- The scroll wheel scrolls the track list wherever the pointer is over the arrangement.

## Track groups

A group keeps tracks that belong together (the drum mics, the backing vocals) under one header, so you can arm, solo, mute, fold away and process them together.

![A group called Synths holding the Keys and Lead tracks, with its FX button lit: the group has its own bus.](https://getlathe.app/img/docs/docs-group.jpg)

Select the tracks (Cmd/Ctrl-click or Shift-click their names), then press **Cmd/Ctrl+G**, or right-click a name > **Group**. The group's header row has:

- **Arm**, which arms every track in the group, or disarms them all if they're all armed.
- **S** and **M**, which solo or mute the whole group on top of each track's own buttons. The members' own states are kept, so un-muting the group brings back exactly what was there before.
- **The triangle**, which folds the group to its header to save space on a big session.
- **FX**, which gives the group its own bus: a channel every track in the group plays through. See [Group buses](mixing.md#group-buses).

Click a group's header to select all its tracks. Double-click its name to rename it. Right-click it for **Colour**, **Arm all**, **Collapse**, **Export This Group...**, **Bounce Group to Audio Track** (see below) and **Ungroup** (Cmd/Ctrl+Shift+G), which keeps the tracks. To move a track into a group, or out of one, right-click its name > **Group**.

Groups and group buses are saved in projects and templates.

### Bounce a group to one audio track

To turn five drum tracks into one stereo drum track, right-click the group's header > **Bounce Group to Audio Track**. Lathe renders the group faster than real time, with a progress bar and **Cancel**.

You get what the group puts into the master: what you'd hear with the group soloed, before the master's own plug-ins and fader. That's:

- the group's tracks that play straight to the master, after their faders and pans;
- every return or bus they play into or send to (a [group bus](mixing.md#group-buses), a drum bus return, the reverb), after its plug-ins and fader, with only the group in it. Another track feeding the same return isn't in the bounce.

Soloing the new track sounds the same as soloing the group did.

The result goes on a new audio track right under the group, named like "Drums (bounced)", in the group's colour, playing to the master. It starts where the group's first clip starts and runs until the sound stops, so a reverb's tail is kept. Lathe then mutes the group, so you hear the drums once (a muted group's sends stop too, so the reverb isn't doubled). The tracks, their clips and their plug-ins are all kept: unmute the group (and mute the new track) to go back to them, or bounce again after a change.

One **Cmd/Ctrl+Z** takes the new track away and unmutes the group.

If there's nothing to bounce (no clips, or everything plays to interface outputs instead of the master), Lathe says why in a message.

## Comments

Leave a comment at a moment in the song: right-click the lane (or a clip) > **Add Comment Here...**. It shows as a speech bubble with the number of messages in the thread. Click it to open the conversation; drag it to move the comment along the lane or onto another track (it snaps to the grid; Alt places it freely). See [Lathe Cloud](lathe-cloud.md#comments-and-conversations) for conversations with the people you share the song with.

## Undo

Almost everything is one step you can take back with **Cmd/Ctrl+Z** (redo is Cmd/Ctrl+Shift+Z): clips and notes, tracks, returns, groups, plug-ins, routing, sends, names, tempo and tempo changes, and fader, pan, send level and EQ moves. **Undo History** shows every step: see [Compare and Undo History](compare-and-undo.md#undo-history).
