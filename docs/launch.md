# The Launch view

A grid of clips you start with a click, in time with the song. Build a song by trying parts against each other, or play one live, before anything has a place on the arrangement.

![The Launch view: a column of clips per track, scenes on the right, and the selected clip's launch settings beside its notes.](https://getlathe.app/img/docs/docs-launch.jpg)

Press **Tab**, or click **Launch** in the transport, to switch between the arrangement and the grid. **Shift+Tab** (or **Mix**) shows the mixer.

## The grid

Each audio or MIDI track is a column, and each row is a **scene**. A square in the grid is a **slot**, and holds one clip. A new song starts with 8 empty scenes; **+ Scene** adds more.

- **Play a clip:** click its triangle. It waits for the next bar, then plays round and round. A track plays one clip at a time, so another clip in the same column takes over from it.
- **Play a scene:** click the triangle beside its name, on the right. The whole row starts together, and tracks with an empty slot in that row stop.
- **Stop a track:** click the square under its column, or an empty slot's square. **Stop All Clips** stops everything.

If the song is stopped, launching a clip starts it. While a clip plays, a ring round its triangle shows how far through it is. While it waits its turn, it blinks.

**Clips launch on**, at the top left, is how long a launch waits: the next bar unless you change it. **None** starts clips the moment you click.

## The grid and the arrangement

The clips here are separate from the ones on the arrangement. When you launch a clip, its track plays that instead of its arrangement, which turns grey. It stays that way, even after you stop the clip, until you click **Back to Arrangement** in the transport. The other tracks keep playing the arrangement, so you can try a new bass line against the song you have.

Exporting renders the arrangement. To put what you like there, copy clips across:

- Drag a clip up to the **Arrange** button, wait for the arrangement to open, and drop it on a bar. The other way works too, with the **Launch** button.
- Copy a clip in one view (Cmd/Ctrl+C), press Tab, click where it should go in the other, and paste (Cmd/Ctrl+V). Clips copied from one track of the arrangement go down the column; clips copied from one column follow each other on the arrangement.
- Or right-click a clip: **Copy to Arrangement at Start Marker** in the grid, **Copy to Launch View** on the arrangement.

Dragging or copying leaves the original where it was. Or record a performance straight onto it: see [Recording what you launch](#recording-what-you-launch). To loop an audio clip and play over it, right-click it and choose **Put on a Ring** (see [The Looper](looper.md#put-a-clip-on-a-ring)).

## Making clips

- **Notes:** double-click an empty slot on a MIDI track. A one-bar clip appears and opens in the [piano roll or the Drum Sequencer](midi.md). Double-click any MIDI clip to edit it, even while it plays.
- **Audio files:** drop them on an audio track's slot; several go down the column. Drop them on the empty space after the last track for a new track. MIDI files work the same way on MIDI tracks.
- **Audio clips' tempo and pitch:** double-click one, or right-click it. See [Tempo and pitch](tempo-and-pitch.md).

Drag a clip to move it, or Alt-drag to copy it. Shift-click and Cmd/Ctrl-click select several. Copy, cut, paste, duplicate, delete and undo work as they do on the arrangement. The arrow keys move around the grid, and Enter launches the selected slot.

To rename a clip, a track or a scene, click it and press Cmd/Ctrl+R.

Right-click a scene to insert, duplicate, move or delete one. Double-click its name to call it "Chorus".

## Inputs

The **I/O** button at the top right of the Launch view shows or hides a row of inputs under the columns, above the stop buttons. Lathe remembers whether it's shown.

- **Input:** where the track's sound or notes come from, the same list as on the arrangement and the mixer. On an audio track, an input of your interface or another track. On a MIDI track, a MIDI device, **All** of them, another MIDI track, or **None**.
- **Channel** (MIDI tracks): the button beside the input. **All** hears every channel; **Ch 1** to **Ch 16** hears only that one. It's dimmed while the input is another track or None, as the channel picks from a device's notes.
- **Monitor:** **Auto** plays the input through the track while it's armed, **In** always does, and **Off** never does.

### Split a multi-channel sequencer across tracks

A hardware sequencer with several tracks usually sends each one on its own MIDI channel, all down one cable. To give each its own Lathe track:

1. Add a MIDI track per sequencer track, each with the instrument you want it to play.
2. In the input row, set each one's input to the sequencer's MIDI port (or All).
3. Give each a channel: **Ch 1** on the first track, **Ch 2** on the next, and so on.
4. Arm them, or set their monitoring to **In**. Each track now plays only its part.

Record into a slot on each one and each part becomes its own loop to launch.

## Recording into a slot

1. Arm the track. Its empty slots show a red circle.
2. Click a circle. Recording starts on the next bar.
3. Click it again to stop. The take ends on a bar and starts looping straight away.

Recording this way is for loops you build up part by part. For a take along the whole song, record on the [arrangement](recording.md).

## Recording what you launch

Play the song live in the grid and keep it: everything you launch goes onto the arrangement, where it was played.

1. Choose what to record. **Arm the tracks you want**, and the others just play along as a guide. Or arm nothing to record every track you launch on. You can arm more tracks while you record: each is recorded from the moment you arm it.
2. Press **R** (or the record button). The song starts and the top of the grid says **Recording what you launch onto the arrangement**. With a [count-in](recording.md#count-in), clips you launch while it clicks wait, then start on the downbeat with the recording.
3. Launch clips and scenes, stop them, let them move on by themselves. Click **Back to Arrangement** to let tracks play the song again for a while.
4. Press **R** again, or Stop. What you played is on the arrangement, and every track plays its arrangement again, so press Play to hear it back.

What you get:

- **Each clip goes on its track where it started, and ends where it stopped.** A MIDI clip that went round four times is one clip with its notes written out four times. An audio clip gets a clip per time round, all playing the same file, joined with no gap or fade.
- **Clips that moved on by themselves** are recorded like the ones you launched.
- **Where a track was kept off its arrangement,** its arrangement is cleared, because that's what you heard: a track you stopped stays silent until **Back to Arrangement**. Tracks you didn't touch keep their arrangement as it was.
- **It plays back exactly as you played it.** A note that was already sounding when you pressed record isn't written, since it started before the recording.
- **One undo** takes the whole recording back.

**An armed track you launch nothing on** records its input, as always, so you can sing or play over your launches in the same pass. An armed track you do launch clips on keeps those instead, and its arrangement is replaced over the whole recording, as a take's would be. With nothing armed, record doesn't arm the selected track while the Launch view is open or launch clips are playing: it records every track you launch on. **Recording into a slot** works as before while you record; once the new loop plays, that goes onto the arrangement too.

## What a clip does when it's launched

Click a clip and its launch settings appear at the bottom left, with a sentence that says what will happen.

![The launch settings: Launch on, Length, Then, Or, After and Chance, and a sentence that reads them out.](https://getlathe.app/img/docs/docs-launch-settings.jpg)

- **Launch on:** when it comes in. The song's setting, or one of its own.
- **Loop:** on, it goes round. Off, it plays once.
- **Length:** how long the loop is.
- **Then:** what plays after it on the same track, such as the next clip down. **Keep playing** means nothing changes.
- **After:** how long it plays before that. Usually the clip's own length.
- **Or** and **Chance:** a second choice, and how often the first one wins. With Then on **Next clip**, Or on **Play again** and Chance at 25%, it moves on one time in four and repeats the other three.

With several clips selected, a change goes to all of them.

"Next" and "previous" skip empty slots, and go round: after the bottom clip in the column comes the top one. To jump somewhere else in particular, choose **Clip in row** and give the row.

### A fill every fourth bar

1. Put a one-bar beat in a slot, and a one-bar fill in the slot under it.
2. On the beat: **Then** Next clip, **After** 3 bars.
3. On the fill: **Then** Previous clip, **After** the clip's length.

Launch the beat. It plays three bars, the fill plays one, and round it goes.

### Shuffle between variations

1. Put four versions of a part in one track's slots, with nothing else in the column.
2. Select all four. Set **Then** to Next clip, **Or** to Play again, and **Chance** to 50%.

Launch any of them. Each time round, it either repeats or moves on, so the part never settles into the same order.

### Play an intro once, then loop

Put the loop in the slot under the intro. On the intro, set **Then** to Next clip. Leave the loop alone. Launch the intro.

## When the tempo changes

Launch clips follow the song's [Tempo lane](automation.md#the-tempo-lane): they start on the bar, go round on the beat and take their next step on time, through steps and gradual changes.

- **MIDI clips** stay on the beat.
- **Audio that follows the song's tempo** is stretched as it plays, since it can start anywhere in the song. That takes a little processor time and about 1 MB of memory per playing clip. In a song at one tempo, Lathe plays a finished render instead, as always.
- **Audio at its own speed** plays as recorded and goes round after the same number of seconds, so it may drift against the bars. Its length in bars counts at the song's single tempo.

Recording what you launch puts it on the arrangement where it played.

## Playing it with a controller

An Akai APC mini mk2 or APC Key 25 mk2, or a Novation Launchpad Pro MK3, plays the grid with pads that light up in the clips' colours. Plug one in and it works. The Launch view outlines the part of the grid its pads show. See [Control surfaces](controllers.md).

## Sharing and the assistant

Launch clips are saved with the song and go through [Lathe Cloud](lathe-cloud.md); a song that has them needs Lathe 0.24 or newer to push. The [AI assistant](ai-assistant.md) can fill the grid, set launch settings and launch clips. Only you can record, but while you do, what the assistant launches is recorded too.
