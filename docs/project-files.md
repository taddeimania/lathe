# Project files

A Lathe project is a folder you can copy, move or back up whole: the project file, its audio and its exports, with nothing kept anywhere else.

```
Song/
  Song.lathe          the project (JSON, readable and diff-friendly)
  Song.lathe.bak      the previous save
  Audio/              recordings and imported audio (WAV at the project rate)
  Exports/
```

`.lathe` files are plain JSON. They hold tempo, time signature, loop, tracks (input, output, sends, fader, pan, mute, solo, arm, monitor, EQ), monitor mixes, key changes (`"keys"`: each a beat and a name such as `"A minor pentatonic"`; a track with keys of its own has a `"keys"` list too), [automation](automation.md) lanes (`"automation"` on a track, return or the master: what each lane drives, whether it's on, and its points as `[beat, value]`, with `"step"` or `"curve"` and a bend when it isn't a straight line; a lane with [LFO regions](automation.md#lfo-regions) has `"lfo"`, each with `"start"` and `"end"` in beats, `"shape"`, `"rate"` (such as `"1/8d"` or `"2bar"`) or `"hz"`, `"depth"`, `"phase"`, `"width"`, `"direction"` and `"seed"`), plug-ins (VST3 description plus base64 state; a [Drum Sampler](devices.md#drum-sampler)'s samples are listed beside its state as `"samples"`, each a pad and a file in `Audio/`, and a [Keys Sampler](devices.md#keys-sampler)'s one sample the same way, as pad 1), and clips (an audio clip with a [tempo or pitch](tempo-and-pitch.md) change also has `"bpm"`, `"warp"`, `"pitch"`, `"cents"` and `"key"`). A song that uses the Launch view also has `"scenes"` (its rows in order, each with a permanent `"uid"` tag and an optional `"name"`) and `"launchQuantize"` (when it isn't 1 bar), and a track with launch clips has `"slots"`: each a `"scene"` (the scene's tag, so a clip stays with its scene when rows move) and a `"clip"`, saved like an arrangement clip with a `"launch"` object for any launch setting that isn't the default (`"quantize"`, `"loop"`, `"after"` in beats, `"then"` and `"or"` follow actions, `"chance"` for "then" in %, `"thenClip"`/`"orClip"` rows, `"colour"`). A song that has never used the session saves as before, and the format version stays the same: an older Lathe keeps these as things it doesn't know. Audio paths are relative to the project folder, so you can move or copy the folder between your Mac and the Windows machine. Plug-ins are matched by identity, not by file path. A plug-in that isn't installed on the current machine keeps its saved settings and comes back when it's installed. Templates use the same format without clips (but with the Launch view's clips and scenes: a set ready to play). A template has no `Audio/` folder: its launch clips and samplers point at the audio in the song it was made from, and saving a new song made from it copies that audio in.

A song with automation is format version 2 (`"version": 2`, `"needs": 2`); one with LFO regions is format 3 (`"needs": 3`, Lathe 0.26.0), so Lathe 0.17-0.25 refuse it rather than play it without them and drop them when they save. One with [tempo changes](automation.md#the-tempo-lane) is format 4 (`"needs": 4`, Lathe 0.30.0): `"tempoLane"` holds them, and `"tempo"` is the song's single tempo, for when they're off. Lathe 0.17 and newer refuse a file that needs a newer format, and say so, instead of opening it without what they don't know. Anything in a file that this Lathe doesn't know (a newer Lathe's lanes or settings) is kept and written back as it was. Lathe 0.16 and older don't check, and drop automation if they save the song: update everyone who works on it.

Opening a project with plug-ins (other than Lathe's own) shows a progress bar naming each one as it loads ("Loading Kontakt 7 (3 of 12)..."). Big instruments can take a few seconds each. **Cancel** stops after the one that's loading and leaves the song you had open as it was.

**File > Save As** makes a new project folder and copies every audio file the project uses (launch clips' audio and Drum Sampler and Keys Sampler samples included) into its `Audio/` folder, so the new project stands on its own. A progress bar shows the file it's copying ("Copying Kick.wav (3 of 20)"); **Cancel** stops it, deletes what was copied, and leaves the project where it was.

Saves are atomic: the file is written beside the old one, then swapped in. While a project has unsaved changes, Lathe also writes `Song.lathe-autosave` every minute, and right after each recording. A song you've never saved is autosaved in its own folder in `Documents/Lathe/Unsaved`. Closing or quitting with unsaved changes asks whether to save them first. **Save** saves; **Don't save** drops them, autosave and all. So Lathe only offers to recover changes the next time you open the project if it quit unexpectedly. For a song that was never saved, it asks when it starts: **Recover**, **Discard** (its recordings stay in the folder) or **Ask Me Later**. While you record there's also a `Song.lathe-takes` beside the song: a note of the takes that are running, which goes when you stop. If it's still there when you open the song, Lathe offers to [put those takes back](recording.md#if-something-goes-wrong).

## If the song's disk is unplugged

If the disk or folder a song is on goes away while it's open, a bar under the transport says so, and Lathe carries on: the song keeps its name, and its audio is silent until it's back. You can go on working, but not record. Your changes are autosaved every minute in Documents/Lathe/Unsaved on this computer.

- **Plug the disk back in** and the song plays again within a couple of seconds. Save it to keep your changes.
- **Save As...** keeps the song somewhere else. Audio that was on the disk can't be copied while it's gone, so it stays [missing](#missing-files-and-plug-ins) until the disk is back. Use **Save As** again then to copy it in.

If Lathe closes in the meantime, it offers you the changes the next time you start it, or when you open the song.

If you were recording audio onto the arrangement, the recording stops and Lathe says so. What was recorded up to then is still on the disk: when it's back, Lathe puts the take on its track.

## Missing files and plug-ins

If a song uses audio files that were moved or deleted, or plug-ins that aren't on this computer, a bar under the transport says so when it opens. The song still opens, and nothing is lost: missing audio is silent, and missing plug-ins keep their settings. **Hide** puts the bar away until you open a song again.

**Show...**, or **File > Missing Files and Plug-ins** at any time, lists each one, the tracks that use it, and where a file was:

- **Search a Folder...** looks for every missing audio file by name, in a folder and everything in it. If several have the same name, it takes the one whose folders match the song's best. If it can't tell which is right, or a file is shorter than what the song plays, it leaves that one for you to locate.
- **Locate...** picks one file yourself, whatever it's called now. Lathe then looks for the other missing files beside it.
- **Scan for Plug-ins** looks for plug-ins you've installed since, and loads them into the song with their settings.

Files from outside the song's folder are copied into its Audio folder, so they won't go missing again. If Lathe says to, save the song to keep what you found. It isn't an undo step, and undoing earlier changes keeps the files.

A file that comes back by itself, such as on a disk you've plugged in again, plays again within a couple of seconds.

**Export** asks before it writes a mix with something missing from it.
