# Instruments and effects

Lathe comes with its own instruments, effects, a tuner and a note generator, so a new song has synths, drums, a reverb, a delay and the rest before you've installed anything. It also hosts your VST3 plug-ins.

Lathe's own devices load like any plug-in (the same chain, undo, saving and AI assistant tools), but nothing needs installing or scanning, and a bandmate who opens your [Lathe Cloud](lathe-cloud.md) song has them too.

## The device panel

Click a track to see its plug-ins and channel EQ in the panel under the song, in the order the sound goes through them.

![The Keys track's device panel: Poly Synth, then Compressor and Saturator, then the channel EQ.](https://getlathe.app/img/daw/daw-devices.jpg)

- **+ Add plug-in** picks one from a list, your [favourites](#favourites) first. **Browse...** opens the [plug-in browser](#the-plug-in-browser).
- **Drag a card by its name** to move it in the chain. A line shows where it will land; Escape leaves it where it was.
- **Right-click a card** for **Open** (its own window), **Bypass**, **Move earlier**, **Move later**, **Remove** and, for VST3 plug-ins, **Run Separately**.
- On a MIDI track, the instrument comes first and the effects after it. A note generator goes before the instrument it drives.

Every device has **presets**: the menu and the arrows at the top of its panel. Put Reverb or Delay on a return and it starts at Mix 100%, since the return's dry sound is already in the mix.

## Instruments

### Bass Synth

A mono synth for basslines: saw, square or triangle, a sub an octave down, detune and glide, a 24 dB filter with its own envelope and drive, and an amp envelope.

![Bass Synth](https://getlathe.app/img/docs/docs-device-bass.jpg)

### Poly Synth

Eight voices for pads, keys, brass and plucks: two oscillators (unison, an octave or a fifth apart), filter, envelope, vibrato (plus the mod wheel) and chorus.

![Poly Synth](https://getlathe.app/img/docs/docs-device-poly.jpg)

### Piano

A modelled piano, no samples: grand, upright, felt or electric.

- Each key is one to three strings struck by a felt hammer. In the acoustic types the hammer drives the strings through the soundboard's own response, and a small body rings around them, longer with the sustain pedal down. **Electric** is the clean version, an electric-piano sound.
- Playing harder is louder and brighter.
- The sustain pedal (CC 64) and the soft pedal (CC 67) work. Letting go of a key damps it, except the top keys, which have no dampers on a real piano either.
- Controls: hammer, stiffness (how sharp the upper partials stretch), unison (in tune to honky-tonk), decay, dampers, body and width.

![Piano](https://getlathe.app/img/docs/docs-device-piano.jpg)

### Drums

Synthesized kits in the style of the classic drum machines: **Simple 909**, **Simple 808**, **Simple 606** and **Simple 707**. Tune and decay for the kick, tune and snap for the snare, hat decay and tone, and tom tune.

It plays the usual drum notes:

| Note | Drum |
|---|---|
| 36 | Kick |
| 37 | Rim |
| 38 | Snare |
| 39 | Clap |
| 42 | Closed hat (chokes the open hat) |
| 46 | Open hat |
| 41, 45, 48 | Toms |
| 49 | Crash |
| 51 | Ride |
| 56 | Cowbell |

![Drums](https://getlathe.app/img/docs/docs-device-drums.jpg)

### Drum Sampler

Sixteen pads, one sample each: put your own kick, snare and hats on a MIDI track.

- **Load a sample:** drop a WAV, AIFF, FLAC, MP3 or Ogg file from the Finder or Explorer onto a pad. Drop several and they fill the pads after it. Dropped on the Drum Sampler's card in the device panel, or on its track in the arrangement, they go onto the next empty pads. Or [bounce a range](arranging.md#bounce-a-range-to-a-sampler) of bars from your song onto a pad.
- **Click a pad** to hear it: harder at the top of the pad, softer at the bottom. Each pad shows its note, its sample's name and a small waveform, and lights up when it plays.
- **Right-click a pad** for **Load Sample** (or **Replace Sample**), **Clear**, **Show in Finder** (or Explorer), **Copy** and **Paste**. Copy and Paste work between Drum Samplers too.
- **Drum Sequencer** at the top (or right-click a pad > **Show in Drum Sequencer**) opens the track's drum part as steps, at the picked pad's row. Its rows are the pads, named after their samples: see [The Drum Sequencer](midi.md#the-drum-sequencer).
- The sample is copied into the song's `Audio` folder, like an imported clip. Save, Save As and [Lathe Cloud](lathe-cloud.md) keep it with the song, and a bandmate who pulls the track gets it.
- A pad takes samples **up to 30 seconds or 25 MB**. A longer recording belongs on an audio track, and Lathe says so instead of loading it.

Click a pad to see its controls:

- **Pitch:** Tune (semitones) and Fine (cents).
- **Sample:** Start and End (the part of the sample it plays, shown on the waveform) and Reverse.
- **Envelope:** Attack, Decay (Full plays the whole sample) and Mode. **One-shot** plays to the end, however short the note, even when the loop jumps back or you press Stop. **Gate** stops when the note ends.
- **Filter:** a low-pass, with Cutoff (Open: no filter), Resonance and **Vel > Filter**, which makes softer notes darker.
- **Pad:** Level, Pan and **Choke**. Pads in the same choke group cut each other off. The three hats start in group 1, so the closed and pedal hats stop the open hat. Hits on the same step don't cut each other: an open and a closed hat together both sound, and the next closed hat cuts the open one.
- Playing harder is louder, as on Drums. **Output** sets the level of every pad together.

Every knob can be [automated](automation.md). Loading, clearing and pasting samples, loading a kit and letting go of a knob are all undo steps.

**Kits:** the menu at the top loads a kit, and **Save Kit...** saves every pad's sample and controls as one, in `Documents/Lathe/Kits`, to use in any song. Lathe comes with two starter kits, **Simple 909** and **Simple 808**: the Drums kits, rendered onto the pads the first time you load one.

The pads play the same notes as Drums, so a drum part (and the piano roll's drum names, and the [assistant's](ai-assistant.md) drum grids) plays the same on either:

| Pad | Note | | Pad | Note |
|---|---|---|---|---|
| 1 Kick | C1 (36) | | 9 Low tom | F1 (41) |
| 2 Snare | D1 (38) | | 10 Mid tom | A1 (45) |
| 3 Rim | C#1 (37) | | 11 High tom | C2 (48) |
| 4 Clap | D#1 (39) | | 12 Cowbell | G#2 (56) |
| 5 Closed hat | F#1 (42) | | 13 Crash | C#2 (49) |
| 6 Pedal hat | G#1 (44) | | 14 Ride | D#2 (51) |
| 7 Open hat | A#1 (46) | | 15 Kick 2 | B0 (35) |
| 8 Tambourine | F#2 (54) | | 16 Snare 2 | E1 (40) |

The General MIDI kit's other drums play the nearest pad: 43, 47 and 50 the toms, 52, 55 and 57 the crash, 53 and 59 the ride. An empty Kick 2, Snare 2 or Pedal hat plays the kick, snare or closed hat.

![Drum Sampler](https://getlathe.app/img/docs/docs-device-drumsampler.jpg)

### Keys Sampler

One sample, played across the keyboard: a piano note, a choir "ah", a bass you recorded, a synth you sampled. Each note plays the sample faster or slower, from its **root note** (the note it plays as recorded).

- **Load a sample:** drop a WAV, AIFF, FLAC, MP3 or Ogg file from the Finder or Explorer onto the Keys Sampler, its card in the device panel, or its track in the arrangement. Or click **Load Sample...**, or [bounce a range](arranging.md#bounce-a-range-to-a-sampler) of bars from your song into it.
- **The root** is guessed from the sample's pitch when it loads, using the [Tuner](#the-tuner)'s pitch detection, and the panel says what it heard. A sample with no one clear pitch (noise, a chord) starts at C3. Change it with the **Root** knob, or right-click a key > **Make ... the Root**. Right-click the waveform > **Guess the Root Again** listens again.
- **The keyboard** under the waveform shows the root (the dot) and the keys it plays, brighter. Click a key to hear it: harder at the bottom of the key. Right-click a key to make it the root, the lowest key or the highest key.
- **The waveform** shows Start and End (the white lines) and the loop (shaded, with its crossfade). Drag a line to move it.
- The sample is copied into the song's `Audio` folder, like an imported clip. Save, Save As and [Lathe Cloud](lathe-cloud.md) keep it with the song.
- It takes samples **up to 60 seconds or 50 MB**. A longer recording belongs on an audio track, and Lathe says so instead of loading it.

The controls:

- **Sample:** Start and End: the part of the sample notes play.
- **Loop:** turn it on and a held note plays the loop round and round until you let go, so a short sample can hold a long chord. Start and End set the loop, and **Crossfade** fades its end into its start so the jump doesn't click.
- **Keys:** Root, and the Lowest and Highest keys it plays. Notes outside them are silent, so two Keys Samplers can split the keyboard.
- **Pitch:** Tune (semitones) and Fine (cents) move every note. **Voices:** Poly plays chords; Mono plays one note at a time, and a note played while another is held slides over without starting again. **Glide** (Mono) is how long the slide takes.
- **Amp:** Attack, Decay, Sustain and Release shape each note's level. **Velocity** is how much harder notes play louder: at 0% every note plays at the same level.
- **Filter:** a low-pass with Cutoff (Open: no filter) and Resonance, and its own envelope: **Envelope** says how far it moves the cutoff (up to six octaves up, or down with a minus), and its Attack, Decay, Sustain and Release how it moves.
- **Output:** Level.

It follows the sustain pedal. Every knob can be [automated](automation.md). Loading or clearing a sample, picking a preset and letting go of a knob (or a line on the waveform) are undo steps. The presets (Init, Keys, Pad, Pluck, Swell, Mono Lead and Mono Bass) set the sound, never the sample, its root, keys or loop.

![Keys Sampler](https://getlathe.app/img/docs/docs-device-keyssampler.jpg)

### Multi Synth

Eight voices, each one of 24 models: analog, waveshaped, FM (two-op, and six-op keys, bells and basses), phase distortion, wavetables, wave terrain, harmonics, formants, chords, string ensemble, chiptune, speech, swarm, filtered noise, particles, plucked string, struck bell, kick, snare and hi-hat.

Every model has the same three tone controls (**Harmonics**, **Timbre**, **Morph**), an envelope that can move Timbre, Morph and pitch, and an alternate output with a different version of the sound. Drums, strings, bells and six-op FM ring on their own and **Decay** sets how long; the rest follow **Attack** and **Release**.

![Multi Synth](https://getlathe.app/img/docs/docs-device-multi.jpg)

### Resonator

Strikes and plucks a resonating body: bells and bars, sympathetic strings, a single string, FM tones, chord strings, or a string into reverb. Structure, brightness, damping and position shape it, and playing harder sounds louder and brighter. One, two or four notes at once, with stereo width.

![Resonator](https://getlathe.app/img/docs/docs-device-resonator.jpg)

## Note generator

### Random Notes

Put it before an instrument on a MIDI track and press play. It writes a melody in time with the song, from seven rhythms and a chosen scale (major, minor, pentatonic and three others), over a range you set.

- **Déjà vu** decides how much it repeats itself. All the way up, it loops the last 1 to 16 steps.
- **Variation** picks a different melody. The same Variation plays the same notes every time you press play.
- With **Follow keys** on, it only plays the notes you're holding.

To keep a melody you like, record it: see [Record what a note generator plays](recording.md#record-what-a-note-generator-plays).

![Random Notes](https://getlathe.app/img/docs/docs-device-randomnotes.jpg)

## Effects

### Reverb

Small room, room, chamber, hall, plate and spring. Decay, size, pre-delay, tone, low end and mix.

![Reverb](https://getlathe.app/img/docs/docs-device-reverb.jpg)

### Delay

Digital, tape, analog and lo-fi echoes, synced to the song (a note value) or free (milliseconds). Repeats, tone, grit, wobble, stereo or ping-pong, and mix.

![Delay](https://getlathe.app/img/docs/docs-device-delay.jpg)

### Grains

Cuts what you play into grains and plays them back: shorter or longer, earlier or later, shifted up to two octaves either way, regular or scattered, each with its own amount of randomness. **Freeze** holds what's in it. Four qualities, from clean to worn tape, plus feedback, its own reverb, and mix.

![Grains](https://getlathe.app/img/docs/docs-device-grains.jpg)

### Loop Effects

The four knobs on each of [the Looper](looper.md#the-four-knobs)'s rings: **Filter** (darker to the left, thinner to the right), **Echo** in time with the song, **Space**, and **Fade**. Works on any track, except for Fade, which only means something on a ring.

### Compressor

Threshold, ratio, attack, release, makeup (with auto makeup) and a parallel mix, with a gain-reduction meter.

![Compressor](https://getlathe.app/img/docs/docs-device-compressor.jpg)

### Saturator

Tape, tube or clip, oversampled. Drive (level-matched), tone, mix and output.

![Saturator](https://getlathe.app/img/docs/docs-device-saturator.jpg)

### Mastering

Finishes a mix to a loudness target (streaming, download, CD or vinyl) in one of five styles. Put it on the master, press **Learn** and play the song through so it sets its levels for this mix; **Amount** and **Push** do the rest.

![Mastering](https://getlathe.app/img/docs/docs-device-mastering.jpg)

## The tuner

**Tuner** shows the pitch of what goes through it: the note, a needle from -50 to +50 cents (green within 3), and the exact frequency.

1. Put it on the track you're tuning.
2. Arm the track (or set its monitoring to **In**) and play.
3. **Mute** silences the track while you tune.

**A4** sets the reference: 440 Hz unless the band tunes elsewhere, with presets for 442, 443, 432 and 415. It reads a bass's low B up to the top of a guitar, and isn't fooled into the octave above by a string's strong harmonics. Notes are named as in the piano roll, with C3 as middle C, so a guitar's low E shows as E1.

![Tuner](https://getlathe.app/img/docs/docs-device-tuner.jpg)

## The plug-in browser

**Options > Plug-in Browser** (Cmd/Ctrl+B), or **Browse...** in the device panel, lists Lathe's own devices and then every plug-in Lathe has found on this computer, with a search box and **Effects**, **Instruments** and **Favourites** filters. Note generators such as Random Notes are listed with the instruments.

![The plug-in browser, listing Lathe's own devices.](https://getlathe.app/img/docs/docs-browser.jpg)

- **Add** (or double-click) puts an effect on the selected track (or the master), and an instrument on the selected MIDI track, or on a new MIDI track if that one already has an instrument. A note generator goes before the instrument.
- Right-click an installed plug-in to show it in the Finder or Explorer.
- To use a plug-in you've just installed, choose **Options > Scan for New Plug-ins**.

### Favourites

Click the star on a plug-in (or right-click it > **Add to Favourites**) to make it a favourite. Lathe's own devices can be favourites too.

- **Favourites** at the top of the browser lists only your favourites, by name. Click a star again to take it off.
- **+ Add plug-in** in the device panel, and **+** on a mixer strip, list your favourites first, so the plug-ins you use most are one click away.
- Favourites belong to this computer, not the song, and stay after a plug-in scan. A favourite you've uninstalled is remembered but not listed, and comes back if you install it again.

## Plug-ins that crash

A plug-in that scans fine but crashes while you work can **run separately**: right-click it on the track and tick **Run Separately**.

- It then runs in its own helper program, `LatheHost`. If it crashes, Lathe keeps playing: the plug-in goes silent (an effect lets the sound through untouched) and the status bar says so.
- Right-click it > **Restart** brings it back with its settings.
- Its window opens on its own, from the helper. The project remembers the choice.
- It costs a little more CPU than running inside Lathe, so leave it off for plug-ins that behave.

If a plug-in crashes Lathe while a song is opening (some can't take settings saved by another version, or on someone else's computer), Lathe remembers which one it was and runs it separately from then on, so the song opens next time instead of crashing again. Turning Run Separately off undoes that.

## Plug-ins someone else doesn't have

A song with a plug-in that isn't installed on this computer still opens, and nothing is lost. The plug-in shows in red ("Not installed. Settings are kept.") and keeps its settings, so it sounds as it did once it's installed again. Until then, a missing effect is skipped (the track plays dry) and a missing instrument is silent. You can still mix, move, bypass or remove it.

A bar under the transport says which plug-ins are missing when the song opens. Once you've installed one, choose **Scan for Plug-ins** in [File > Missing Files and Plug-ins](project-files.md#missing-files-and-plug-ins) and it loads into the song.
