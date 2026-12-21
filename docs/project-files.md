# Project files

A Lathe project is a folder you can copy, move or back up whole: the project file, its audio and its exports, with nothing kept anywhere else.

```
Song/
  Song.lathe          the project (JSON, readable and diff-friendly)
  Song.lathe.bak      the previous save
  Audio/              recordings and imported audio (WAV at the project rate)
  Exports/
```

`.lathe` files are plain JSON. They hold tempo, time signature, loop, tracks (input, output, sends, fader, pan, mute, solo, arm, monitor, EQ), monitor mixes, key changes (`"keys"`: each a beat and a name such as `"A minor pentatonic"`; a track with keys of its own has a `"keys"` list too), [automation](automation.md) lanes (`"automation"` on a track, return or the master: what each lane drives, whether it's on, and its points as `[beat, value]`, with `"step"` or `"curve"` and a bend when it isn't a straight line), plug-ins (VST3 description plus base64 state; a [Drum Sampler](devices.md#drum-sampler)'s samples are listed beside its state as `"samples"`, each a pad and a file in `Audio/`, and a [Keys Sampler](devices.md#keys-sampler)'s one sample the same way, as pad 1), and clips (an audio clip with a [tempo or pitch](tempo-and-pitch.md) change also has `"bpm"`, `"warp"`, `"pitch"`, `"cents"` and `"key"`). A song that uses the Session view also has `"scenes"` (its rows in order, each with a permanent `"uid"` tag and an optional `"name"`) and `"launchQuantize"` (when it isn't 1 bar), and a track with session clips has `"slots"`: each a `"scene"` (the scene's tag, so a clip stays with its scene when rows move) and a `"clip"`, saved like an arrangement clip with a `"launch"` object for any launch setting that isn't the default (`"quantize"`, `"loop"`, `"after"` in beats, `"then"` and `"or"` follow actions, `"chance"` for "then" in %, `"thenClip"`/`"orClip"` rows, `"colour"`). A song that has never used the session saves as before, and the format version stays the same: an older Lathe keeps these as things it doesn't know. Audio paths are relative to the project folder, so you can move or copy the folder between your Mac and the Windows machine. Plug-ins are matched by identity, not by file path. A plug-in that isn't installed on the current machine keeps its saved settings and comes back when it's installed. Templates use the same format without clips (but with the Session view's clips and scenes: a set ready to play).

A song with automation is format version 2 (`"version": 2`, `"needs": 2`). Lathe 0.17 and newer refuse a file that needs a newer format, and say so, instead of opening it without what they don't know. Anything in a file that this Lathe doesn't know (a newer Lathe's lanes or settings) is kept and written back as it was. Lathe 0.16 and older don't check, and drop automation if they save the song: update everyone who works on it.

Opening a project with plug-ins (other than Lathe's own) shows a progress bar naming each one as it loads ("Loading Kontakt 7 (3 of 12)..."). Big instruments can take a few seconds each. **Cancel** stops after the one that's loading and leaves the song you had open as it was.

**File > Save As** makes a new project folder and copies every audio file the project uses (Drum Sampler and Keys Sampler samples included) into its `Audio/` folder, so the new project stands on its own. A progress bar shows the file it's copying ("Copying Kick.wav (3 of 20)"); **Cancel** stops it, deletes what was copied, and leaves the project where it was.

Saves are atomic: the file is written beside the old one, then swapped in. While a saved project has unsaved changes, Lathe also writes `Song.lathe-autosave` every minute. Closing or quitting with unsaved changes asks whether to save them first. **Save** saves; **Don't save** drops them, autosave and all. So Lathe only offers to recover changes the next time you open the project if it quit unexpectedly.
