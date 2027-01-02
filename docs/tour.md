# A tour of the window

Lathe has one window. The transport is along the top, the song in the middle, and the selected track's plug-ins at the bottom. **Tab** swaps the arrangement for the [Launch view](launch.md), and **Shift+Tab** shows the mixer.

![Lathe's window with the Night Drive demo song: the transport, six tracks with their clips, and the Vocal track's plug-ins and EQ at the bottom.](https://getlathe.app/img/docs/docs-window.jpg)

## The transport

![The transport bar, from tempo on the left to the audio interface on the right.](https://getlathe.app/img/docs/docs-transport.jpg)

From left to right:

- **Tempo** and **time signature.** Drag a number up or down to change it (hold Shift for fine steps), or double-click it and type. The tempo can change over the song, on the [Tempo lane](automation.md#the-tempo-lane): the box shows the tempo at the playhead, and changing it changes that part of the song.
- **Click** turns the metronome on and off (**C**). The arrow next to it sets the count-in: see [Recording](recording.md#count-in).
- **Play**, **Stop** and **Record** (**Space** and **R**). Play starts from the start marker. Stop twice goes back to the start.
- **Loop** (**L**) plays the loop region over and over. Drag in the top strip of the ruler to set it.
- **Follow** (**F**) keeps the playhead in view while the song plays. Turn it off to scroll anywhere while it plays.
- The **position**, in bar, beat and sixteenth, and the time in minutes and seconds.
- **Comments** opens the song's comments (see [Lathe Cloud](lathe-cloud.md#comments-and-conversations)).
- **Arrange**, **Launch**, **Looper** and **Mix** choose what fills the middle of the window: the arrangement, the grid of clips to launch, [the Looper](looper.md), or the mixer. **Tab** swaps the first two; **Shift+Tab** shows the mixer.
- **Back to Arrangement** appears while tracks play clips from the Launch view. Click it to hear the arrangement again.
- **CPU** is how much of each audio block's time Lathe needs: see [Performance](performance.md#the-cpu-meter).
- The **audio interface**, its sample rate and buffer size. Click it to change them.

In a narrow window some of these shorten or go, so Play, Stop, Record, Loop, the position and the view buttons always fit: first the interface's name and the time in minutes, then Follow, the CPU and Comments. Widen the window to see them all again.

## Tracks and clips

![Track headers: each has a name, record arm, solo and mute, an input and a volume fader.](https://getlathe.app/img/docs/docs-tracks.jpg)

Each track has a header on the left and a lane of clips on the right. In the header:

- The **name**. Double-click it to rename the track.
- The round **arm** button, then **S** (solo) and **M** (mute).
- The **input**: an input of your interface, a MIDI input, or another track. See [Recording](recording.md).
- A **volume** fader, and a level meter at the right edge.
- Under the name, what kind of track it is: **AUDIO** or **MIDI**.

Clips are the coloured blocks in the lanes: audio clips show their waveform, MIDI clips their notes. Click empty lane space to put the **start marker** there (where Play starts and Paste goes). **+ Audio** and **+ MIDI** under the tracks add a track. [Arranging](arranging.md) has the rest.

**A** in a track's header shows its [automation](automation.md): lines you draw for its volume, pan, sends or a plug-in's knob to follow.

The **Tempo** lane under the bar numbers is for [tempo changes](automation.md#the-tempo-lane), and **View > Tempo Lane** shows or hides it.

The **Key** strip under the bar numbers shows the song's key, bar by bar. Click it to set the key; **View > Play Along** then shows those notes on your instrument. See [Play Along](play-along.md).

Speech bubbles on a lane are comments about that moment in the song. Click one to open the conversation.

## The Launch view

![The Launch view: a column of clips per track, with scenes on the right.](https://getlathe.app/img/docs/docs-launch.jpg)

**Tab** (or **Launch** in the transport) shows a grid of clips to start with a click, in time with the song. See [The Launch view](launch.md). You can play it from a pad controller too: see [Control surfaces](controllers.md).

## The Looper

![The Looper: what you play on the left, five rings with their layers, and a strip along the bottom that shows when the loops meet.](https://getlathe.app/img/docs/docs-looper.jpg)

**Looper** in the transport shows a ring for each loop. Tap one to record, tap again to close the loop, and play over it to add layers. See [The Looper](looper.md).

## The device panel

![The device panel for one track: Add plug-in and Browse on the left, then each plug-in and the channel EQ in the order the sound goes through them.](https://getlathe.app/img/docs/docs-devices.jpg)

Below the song, the selected track's plug-ins and its channel EQ, in signal order: the sound goes through them left to right. **+ Add plug-in** picks from a list, and **Browse...** opens the plug-in browser. Click a track to show its devices. Drag the divider above the panel to make it taller or shorter. [Instruments and effects](devices.md) and [the channel EQ](mixing.md#the-channel-eq) have the details.

## The mixer

![The mixer: a strip for each track, the returns, and the master.](https://getlathe.app/img/mixer.jpg)

**Shift+Tab** (or **Mix** in the transport) shows the mixer: a strip per track, then the returns, group buses and the master. Each strip has its EQ curve, sends, pan, fader and meter, and where its sound goes. See [Mixing](mixing.md).

## The piano roll

![The piano roll, open on a MIDI clip of the lead line.](https://getlathe.app/img/daw/daw-pianoroll.jpg)

Double-click a MIDI clip (or right-click it and choose **Edit notes...**) to open its notes in the piano roll. See [MIDI and the piano roll](midi.md).

For drums, the menu at the top right of the notes switches to the [Drum Sequencer](midi.md#the-drum-sequencer): a row for each drum, and steps to click on.

![The Drum Sequencer: a row for each drum, its hits on a grid of steps, and their velocities along the bottom.](https://getlathe.app/img/docs/docs-drum-sequencer.jpg)

## The status bar

The line at the very bottom says what Lathe just did, and what to do next when something needs you ("Imported 2 MIDI clips on 2 new tracks: add instruments to hear them."). At the right it shows Lathe Cloud (signed in or not, and the song's revision; click it for History) and, when there's one, **Update available**.
