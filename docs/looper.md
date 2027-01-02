# The Looper

Play something, and it goes round. Play over it, and it builds up. Every loop has a length of its own, so a 5-beat part can turn against a 4-beat one.

![The Looper: what you play on the left, five rings with their layers, and a strip along the bottom that shows when the loops meet.](https://getlathe.app/img/docs/docs-looper.jpg)

Click **Looper** in the transport, or use **View > Looper**. The first time in a song, pick what you'll play (an input of your interface, or one of the song's tracks) and click **Set Up 5 Rings**. You get an Input track, if you picked an interface input, and five loop tracks.

Wear headphones with a microphone, or the loops are recorded again through it.

## One button

Each ring is one button. Tap it with the mouse, with its number key (**1** to **8**), or with a [pedal or pad](#pedals-and-pads).

| When it's | Tap | Hold | Double-tap |
|---|---|---|---|
| Empty | Record, from the next bar | | |
| Recording | Close the loop on a bar | Cancel | Cancel |
| Playing | Add a layer | Undo the last layer, or bring it back | Stop |
| Adding a layer | Stop adding | Take back what you just added | Stop |
| Stopped | Play | Clear | |

If the song is stopped, the first tap starts it. You don't have to be exact: a tap a little late still gets the whole bar, and the end of the loop runs into its start without a gap. The status line at the bottom says what the next tap does.

Clearing a loop is an undo step, so Cmd/Ctrl+Z brings it back.

## How long a loop is

The two menus under a ring are for its next recording:

- **Auto:** tap to start and tap to close. The loop ends on a bar.
- **1 bar** and up: it closes by itself.
- **of 4 beats:** how many beats are in a bar on this ring. 1 bar of 5 beats against 2 bars of 4 meets again after 40 beats.
- **Free:** off the grid. It starts when you tap and ends exactly where you tap again. Or hold the button while you play, and let go to close it.
- **Free, once per tap:** the same, but each tap plays it once. Good for sound effects.

The strip along the bottom shows each loop coming round, and when they all start together again. Free loops aren't counted.

## Layers

The numbered squares under a ring are its layers. Click one to mute it. Right-click it to set its level or remove it.

**Undo** and **Redo** take the last layer away and bring it back. A layer you undid is kept until you record another.

- **½** plays the loop at half speed, an octave down.
- **Rev** plays it backwards.
- **Stop** and **Play** do what they say, and the slider is the ring's volume.

Right-click a ring for the same choices, its own input, and its name.

Two more in that menu:

- **Split Layers to Rings** gives each layer a ring of its own, with its own level, knobs and buttons. They play on without a break. There's room for 8 rings in all.
- **Fold Into This Ring** does the opposite: it records rings that are playing into this one, and frees the others. See below.

## The four knobs

- **Filter:** darker to the left, thinner to the right, off in the middle.
- **Echo:** echoes in time with the song.
- **Space:** puts the loop in a big room.
- **Fade:** while you add a layer, what's already in the loop gets quieter each time round, so what you played earlier sinks away under what you play now. Turned all the way up, it halves each time.

Fade only works while you're adding. A loop that's just playing stays as loud as it is. Undo the layer, and the older ones come back up.

To let a loop change slowly by itself, turn Fade up a little, add a layer, and leave it adding while you play.

Turn Echo or Space down and what's ringing dies away by itself. Double-click a knob to turn it off. As with other devices, Undo doesn't cover turning a knob.

Right-click a knob to [automate](automation.md) it, to learn a controller's knob for it, or to open **Loop Effects**: the device on the ring's track that the knobs belong to. It has presets, the echo's note and repeats, and how long the space rings. A ring gets the device the first time you turn a knob.

## What you play

The column on the left is what the rings record. Its plug-ins are recorded into the loops, so put your guitar amp or your reverb there. Plug-ins on a ring's own track work on its loop as it plays.

**Hear** turns what you play on and off in your headphones. The loops record it either way.

## Starting and stopping

Along the top:

- **Loops start on:** where a loop or a recording begins after you tap. **1 bar** to start with.
- **Recording starts:** **When I tap**, or **When I play**: tap a ring, and it waits until it hears you. Drag the mark on the **Level** meter to set how loud that is.
- **After recording:** **Play**, or **Add a layer** to go straight on.
- **+ Ring** adds another, up to 8.

Change the tempo while loops play and they follow, from the next bar. The tempo box shows the new number in amber until then. Free loops stay as they are.

## Pedals and pads

1. Right-click a ring and choose **Learn a Pedal, Pad or Knob > This Ring**, then your controller.
2. Press the pedal or the pad.

It works just like the ring: tap, hold and double-tap. The same menu gives a button the ring's Undo, Redo, Stop, Half Speed or Reverse, and a knob or fader its Volume, Filter, Echo, Space or Fade. See [Making your own map](controllers.md#making-your-own-map). In your own map, a button can also keep what's playing as a scene.

Set the pedal to **momentary**, in its own settings: it has to tell Lathe when you let go. A pedal that latches on and off can't be held.

On an APC mini mk2, APC Key 25 mk2 or Launchpad Pro MK3 there's nothing to learn: while the Looper is on screen, the pads are the rings. See [The Looper layout](controllers.md#the-looper-layout).

## From loops to a song

### Keep scenes

Click **Keep as Scene** when you like what's playing. It's kept as a scene, and you carry on: change the loops, record others, and keep the next one. Verse, chorus, bridge.

Your scenes are along the top. Click one to go to it on the next start point. Right-click it to rename it, remove it, or replace it with what's playing now.

A scene keeps which loops play and their layers. The rings' levels and knobs are the same in every scene. Scenes are the rows of the [Launch view](launch.md), so you can put them in order there.

To make an arrangement from them, go to the Launch view, press **R**, and [play the scenes in the order you want](launch.md#recording-what-you-launch).

### Print what you hear

While the Looper is on screen, **R** (or **Print**) records the rings themselves, as you hear them: levels, mutes, knobs and effects included. Press it again to stop. The loops play on.

Each ring that made a sound gets a track in the arrangement, named after it: "Ring 1 (printed)". What you play on the Input gets one too, if you **Hear** it (unless that track is armed, or already has clips of its own from there on). They line up with the song, so you can cut them up and mix them like any recording. Once the song has stopped, it plays the printed tracks and not the loops.

- Print over the same bars again and the new take replaces the old one. Undo brings it back.
- It takes about 1 GB an hour for each ring. If the disk has less than an hour left, Lathe says how long there's room for.
- An armed track records its own input at the same time.

### Fold rings together

Out of rings? While they play, right-click the one to keep and choose **Fold Into This Ring**, then a ring or **All That Are Playing**. Lathe records them together, once round until they all meet again, and puts that on the ring. The others are empty then.

The ring shows how long it still takes. Leave those rings as they are until it's done. Effects and levels are in the recording, so the ring's own go back to normal. Undo takes them apart again.

Loops that only meet after more than 5 minutes can't be folded, and neither can Free loops.

### Put a clip on a ring

Drag an audio clip from the arrangement or the Launch view up to the **Looper** button, wait for it to open, and drop it on a ring. Or right-click the clip and choose **Put on a Ring**. It loops over whole beats. Audio files from your computer can be dropped on a ring too.

For a MIDI clip, have the ring record the track it's on: right-click the ring, **Record From**.

The other way works as well: drag a ring by its name to **Arrange** or **Launch**, or right-click it and choose **Copy to Arrangement at Start Marker**.

## The loops in your song

Loops are saved with the song, and are clips in the [Launch view](launch.md) too.

In a song with [tempo changes](automation.md#the-tempo-lane) you can only record Free loops.

Sharing a song with loops on [Lathe Cloud](lathe-cloud.md) needs Lathe 0.32 or newer for everyone working on it, or 0.33 once you use the four knobs.
