# How the looper works

Notes for working on Lathe's looper. To play it, see [The Looper](looper.md); the assistant's `looper` tool is in [The AI assistant](ai-assistant.md).

## A loop is a launch clip with layers

An audio track with its **looper** on is a **ring**. It takes its sound from another track or an interface input, as any track does. A loop is a launch clip whose sound is a list of **layers**, each its own recording with a level and a mute. Saving, undo, autosave, missing files and Lathe Cloud treat it as a clip. A song with loops needs Lathe 0.32 to be pushed, and 0.33 with Loop Effects or layers added with Fade up.

- Every loop has its own length. There is no master loop.
- A loop that goes by the bars has a length in beats and is fitted to the song's tempo. A **Free** loop has a length in samples and never changes.
- A layer that has been undone stays in the song, silent, until another layer is recorded. That's what bringing it back uses.

## One button

| State | Tap | Hold | Double-tap |
|---|---|---|---|
| Empty | Record from the next start point | - | - |
| Recording | Close the loop on a bar | Cancel | Cancel |
| Recording, Free | Close it right there | Let go to close it | (closes it) |
| Playing | Add a layer | Undo the last layer, or bring it back | Stop |
| Adding a layer | Stop adding | Undo what was being added | Stop |
| Stopped | Play | Clear | - |

A press acts at once. What it started is dropped if it turns out to be a hold or a double-tap. A hold is 0.55 seconds and a double-tap 0.3.

## Time

- Every press is timed when it happens, not when the audio thread hears about it. Taps are judged against what you were hearing at that moment, with the interface's and the plug-ins' delay taken off.
- A ring keeps its last few seconds of input, in memory only, so a tap up to half a beat late still gets the whole bar.
- Pass number k of a loop starts at the nearest sample to k times its length, so loops stay on the grid for hours.
- The last 5 milliseconds of a loop fade into the sound from just before its start (less for a very short loop). That sound has already arrived when the loop closes, so nothing has to be waited for.

## The knobs

Filter, Echo, Space and Fade belong to a built-in device, **Loop Effects** (`Devices/LoopEffects`), on the ring's track, so they have automation, presets and mapping as any device's do. A ring gets it the first time a knob is turned (`Engine::needLoopEffects`). Everyone who turns one (the view, controllers, the assistant) goes through `Engine::setLoopKnob`. Each of its parts costs nothing while it's off and has rung out.

Fade isn't a sound the device makes: the ring reads it on the audio thread, once each time round, while a layer is being added.

- Nothing is changed in a recording. A layer keeps how Fade was set each time round (`LoopLayer::fades`), and a layer plays as loud as the ones after it have left it (`loopfade::leftAfter`, `leftOfLayer`). Undoing a layer brings the older ones back.
- A layer that goes round on top of itself sinks its own earlier rounds the same way: in memory as it's recorded, and in the file's folded copy afterwards, by the same sums (`FadeWalk`).
- A silent layer is normally thrown away. One that made the others sink is kept.

## Recording

The audio thread records into memory and hands the same sound to the disk thread. The loop plays from memory until its file is closed and the song has it, then moves over to the file. The audio thread never allocates, locks or touches a file: the message thread keeps recordings and memory ready for it.

- **Stop** in the middle of a recording keeps the whole bars that were played.
- If the disk fills up or goes away, what was written is kept and Lathe says so.
- While a loop is being recorded there's a note of it beside the song, as for other recordings, so it comes back after a crash.

## Tempo

Changing the tempo while loops play prepares them in the background and then changes it just after a bar. In a song with [tempo changes](automation.md#the-tempo-lane) only Free loops can be recorded. Loops by the bars that are already there play at the song's first tempo.

## Into a song

The song's side of these is in `Model/LoopSong.cpp`, the engine's in `LooperEngine.cpp`. Each is one undo step.

- **Keep as Scene** (`Engine::keepScene`) copies the playing clips to the next empty row. The jam goes on in its own row. If a loop is closing, it's kept as soon as that loop is in the song.
- **Printing** is ordinary recording with other sources. With `printWhenRecording` set (the Looper is on screen), `addPrints` makes a take for each ring and the Input. The mixer hands a track's sound to its take just after the fader, and takes off the plug-in delay. `placePrints` puts the files on the "(printed)" tracks. A ring that stays silent leaves nothing.
- **Splitting** (`splitLoop`) copies the ring for each layer. Every layer gets the level it had under the newer ones.
- **Folding** (`startFold`, `serviceFold`) adds up the rings after their faders, for as long as it takes them all to meet again plus a few milliseconds for the seam. Anything that changes one of them meanwhile calls it off. The result is turned so it starts where they start together. The ring's plug-ins, EQ, fader and pan are then off, since they're in the recording.
- **A clip on a ring** (`putOnRing`, `Edit::loopFrom`) becomes a loop of whole beats. MIDI is refused.

Splitting and folding change what plays without a break. `LoopJoin` tells the next snapshot which loop a track is in the middle of and since when, and `atLoopJoin` turns the ring's settings off in that same moment.

## Tests

`LatheTests --looper` runs the looper's tests by themselves, and `LatheTests --looper cost` measures eight loops of eight layers.

`LatheTests --looper view` checks the Looper view's layout, the set-up, the rings' buttons, and pads and pedals on them. `LatheTests --looper effects` checks Loop Effects, Fade and the controllers' Looper layout. `LatheTests --looper into` checks scenes, printing, splitting, folding and clips on rings, by comparing what's heard before and after.

## The view

`UI/LoopView` only sends presses and releases (`Engine::loopPress`, `loopRelease`) and draws what `Engine::getLoopStatus` says; the audio thread decides what they mean. Number keys, pads and pedals go through the same two calls. Sizes are worked out in `UI/LoopLayout.h`, which has no JUCE components in it so it can be tested. Up to 8 rings are shown.
