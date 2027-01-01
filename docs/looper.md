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

1. Right-click a ring and choose **Learn a Pedal or Pad > This Ring**, then your controller.
2. Press the pedal or the pad.

It works just like the ring: tap, hold and double-tap. The same menu gives a button the ring's Undo, Redo, Stop, Half Speed or Reverse. See [Making your own map](controllers.md#making-your-own-map).

Set the pedal to **momentary**, in its own settings: it has to tell Lathe when you let go. A pedal that latches on and off can't be held.

## The loops in your song

Loops are saved with the song, and are clips in the [Launch view](launch.md) too. To put them on the arrangement, [record what you launch](launch.md#recording-what-you-launch) or copy a clip across.

In a song with [tempo changes](automation.md#the-tempo-lane) you can only record Free loops.

Sharing a song with loops on [Lathe Cloud](lathe-cloud.md) needs Lathe 0.32 or newer for everyone working on it.
