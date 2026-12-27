# Tempo and pitch

An audio clip can change its tempo and its pitch separately: slow a track down without it sounding lower, or move it to another key without it getting faster. That's what a DJ-style mashup needs. Two techno tracks, one at 160 BPM in A minor and one at 143 BPM in F# minor, play together like this:

1. Set the song to 143 BPM (the tempo box in the transport).
2. Right-click the 160 BPM clip > **Tempo and Pitch...**, click **Detect** (it hears 160), and tick **Follow song tempo**. The clip now plays at 143 BPM, at its own pitch, and gets longer on the timeline to match.
3. Set its **Key** to A minor, and click **Match Song Key**. With the song's key lane on F# minor, that's **-3** semitones (the smaller move; +9 would be the same notes an octave up). Now it sounds in F# minor, still at 143 BPM.

## The Tempo and Pitch panel

Right-click an audio clip > **Tempo and Pitch...**:

| Control | What it does |
|---|---|
| **Tempo** | The tempo the audio was played at. Type it, drag the arrows, or click **Detect** to have Lathe listen for it. **x2** and **/2** fix a tempo heard an octave off (detection prefers the faster of two that fit, so it says 160, not 80). |
| **Follow song tempo** | Stretches the clip to the song's tempo, keeping its pitch: its beats stay on the song's, and keep following when you change the song's tempo. Off, the clip plays at its own speed as it always did. Beside it: how fast it plays against how it was recorded ("plays at 89.4%"). |
| **Pitch** | Moves the pitch up or down, -24 to +24 semitones, keeping the tempo. Double-click puts it back to 0. |
| **Fine** | Cents (-100 to +100), for audio that's slightly out of tune with the rest. |
| **Key** | The key the audio was played in, before any shift. Beside it: the key it sounds in now. |
| **Match Song Key** | Sets the pitch so the clip's key lands on the song's key where the clip starts (a track's own key, if it has one), by the smaller move: A minor to F# minor is -3. A minor key and a major one match by their relative major, as DJs mix: A minor already fits C major. A tritone apart goes down 6. |
| **Reset** | Back to the clip as recorded: its own speed and no pitch change. The tempo and key you set are kept. |

The clip's menu also has **Follow Song Tempo** (ticked when it's on; it detects the tempo first if it isn't set) and **Match Song Key**. A clip with a change shows it at the right of its title bar: **160 > 143  -3 st**.

Every change is one undo step.

## How it sounds, and when

Lathe stretches with [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch), a phase vocoder built for music: drums stay tight (a kick slowed from 160 to 143 BPM lands within a fraction of a millisecond of its beat) and the stretch doesn't change the pitch. A clip can stretch from a quarter to four times its length.

The stretching isn't done while the song plays. When a clip's tempo or pitch changes, Lathe renders the whole file stretched and shifted in the background, once, and plays that. For a few seconds after a change the clip is silent and says **Stretching... 40%**; then it plays. Renders are kept (in your computer's cache folder, Lathe/Stretched Audio, at most 4 GB, oldest out first), so opening the song again, or going back to a setting you had, is instant.

Export, Bounce Group to Audio Track, Compare and the assistant's `analyze_mix` wait for any render still going, so they always have the stretched, shifted sound. **Join** bakes it into the new clip (which keeps following the song's tempo if a piece did), and **Convert to MIDI** reads what the clip plays, so notes come out in its new key and on the song's beats.

## Where the song's tempo changes

On a [Tempo lane](automation.md#the-tempo-lane), a clip that follows the song's tempo is stretched along the changes, gradual ones too. Lathe renders just the part the clip plays, when you let go of a point, and only for clips the change reaches. The title bar and the panel show the slowest and fastest tempo under it: **160 > 120-143**. The limits (a quarter to four times the length) hold at every moment along the clip.

- **Join** keeps the tempo changes in the audio. The new clip plays at its own speed and no longer follows the song's tempo, because a clip has one tempo; the status bar says so.
- **Split** in the middle of a change puts Lathe's usual very short fades at the cut.
- In the Launch view, such clips are [stretched as they play](launch.md#when-the-tempo-changes).

Trimming a clip that follows the song's tempo moves through the file at the clip's own tempo, so its edges stay on its beats.

## In the song file and in Lathe Cloud

A clip saves `"bpm"`, `"warp"` (following the song's tempo), `"pitch"` (semitones), `"cents"` and `"key"` (`"A minor"`), only when they're set. Older Lathes open the song but play those clips as recorded, and drop the settings when they save, so Lathe Cloud asks for Lathe 0.21.0 or later to push a song that has them.

## With the AI assistant

The `clip_tempo_pitch` tool does what the panel does: read a clip's tempo, pitch and key; set them; detect the tempo; match the song's tempo or key. See [The AI assistant](ai-assistant.md).
