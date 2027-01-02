# Code map

```
Source/
  Model/Edit.*          project model, clip split/trim/clear, clip tempo/pitch and key matching, duplicating a track, undo (with step labels and who), JSON, monitor (cue) mixes
  Model/Missing.*       audio files and plug-ins the song uses that aren't here: listing them, and looking for files in a folder
                        (UI/MissingWindow.* is the window, Engine::useFoundFiles puts them in the song)
  Model/Range.cpp       range selection (docs/arranging.md, "Selecting a range"): copy, delete and paste a span of bars on some tracks,
                        clips cut at the edges (Edit::clipPart), automation points and LFO regions with it (Automation.cpp's pointsOver,
                        lfosOver, cutLfos), lanes retargeted on paste; the UI's range is AppContext::range, drawn and dragged in UI/Arrangement.cpp,
                        and the piano roll's and Drum Sequencer's ranges use NoteEdit's copyRange/eraseRange/pasteRange
  Model/Session.cpp     the Launch view (docs/launch.md; "session" in the code): scenes and slots on Edit (add,
                        move, paste, copy to and from the arrangement), launch quantize and follow-action names and sentences; the engine
                        side is in Engine.cpp's "Session" section (launch queue, quantized launches, follow
                        actions, recording into a slot, the launch log), the assistant's in Assistant/SessionTool.cpp;
                        writeLaunchRecording puts a recorded performance on the arrangement
  Model/Loops.*         the looper's model (docs/looper-engine.md): a loop is a launch clip with layers (LoopLayer, LoopInfo), a looper track's
                        settings for its next recording (LoopSetup), and their JSON
  Model/LoopSong.cpp    loops into songs: keeping a scene, splitting layers, what a fold leaves, and a clip made into a loop
  Control/ControlMap.*  controller maps (docs/controllers.md): the map format (JSON), the action list with permanent names, parsing that refuses bad maps
  Control/ControlSurfaces.* control surfaces: finds a map's ports, the MIDI thread only queues, the message thread runs actions (launches
                        through Engine's launch queue), fader pickup, the session box, lights every 30 ms; BuiltinMaps.cpp holds the
                        APC mini mk2, APC Key 25 mk2 and Launchpad Pro MK3 maps and their shared palette, from the makers' docs
  Model/Keys.*          the key lane: scales, key names (read and spelled), the key at a beat; where notes sit on a guitar, bass, ukulele and keyboard
  Model/Chords.*        a key's chords by degree (numerals, 7ths, sus, power; letter spelling) and their voicings on guitar, bass, ukulele and keyboard
  Model/GettingStarted.* Help > Getting Started's steps, ticked in the settings at the milestones' moments (kept locally either way)
  Model/NoteEdit.*      the piano roll's note edits without the UI: copy/paste, duplicate, nudge, velocity ramps, legato, split, glue, reverse, invert, quantize with strength and swing
  Model/DrumGrid.*      the Drum Sequencer's steps without the UI: hits in a step, toggle and paint, velocity, lanes (a Drum Sampler's pads or the drum notes), lanes as text for drum_pattern
  Model/Automation.*    automation lanes (docs/automation.md): points, shapes, units, range replace, ramps, JSON; AutoCurve, a lane compiled for playback (samples, declicked steps); plug-in parameter targets (slot tag + parameter id, steps for switches); LFO regions (LfoRegion: waveforms riding on the line, a pure function of position, flatten to points)
  Model/TempoMap.*      where the song's beats fall in time: beats to samples and back over steps, lines and bends. Everything that
                        turns one into the other goes through Edit::tempoMap (the Tempo lane, or the song's single tempo);
                        every tempo change goes through Edit::retime, which keeps own-speed audio's seconds
  Model/ChannelEq.*     the built-in channel EQ: settings, biquads, response curve
  Model/MidiImport.*    reads .mid files into parts and places them as MIDI clips (drag and drop, import_midi)
  Model/MidiExport.*    writes MIDI clips as a .mid file (File menu, clip menu, dragging out, export_midi)
  Model/PluginFiles.h   what a plug-in tells the project beyond its settings: audio files it plays (saved, Save As, Cloud) and settings that undo
  Model/StemFolder.h    File > Import Folder as New Project: which files in a folder, in what order, track names
  Model/AudioToMidi.*   Convert to MIDI: a melody's notes (the Tuner's YIN) and drum hits (three bands) in an audio clip
  Engine/Stretch.*      clip tempo and pitch (docs/tempo-and-pitch.md): Signalsmith Stretch renders a clip's file stretched/shifted into a
                        disk cache in the background (StretchCache, owned by the AudioPool), the engine plays the render; tempo detection
  Engine/LiveStretch.*  launch clips that follow a changing tempo, stretched on the audio thread: primed stretchers made ahead
                        (LiveVoices), and the launch clock in ticks of a beat (SessionTime)
  Devices/LoopEffects.* the four knobs on a looper ring: filter, echo and space; Fade is read from it by the ring
  UI/LoopView.*         the Looper (docs/looper.md): rings, layers, the Input column and the strip; UI/LoopLayout.h works out the sizes
  UI/TempoLane.*        the Tempo lane under the bar numbers
  UI/ClipTempoPitch.*   the clip menu's Tempo and Pitch panel, Follow Song Tempo, Match Song Key, the clip's title-bar badge
  Engine/Engine.*       audio callback, render snapshot, PDC, recording, metronome, export, launch clips
  Engine/Looper.*       the looper on the audio thread (docs/looper-engine.md): the rolling input, recording into memory with the file alongside
                        (Take, Tape), what a tap, hold and double-tap do (Ring), loops and layers as they play (LoopPlay, LayerPlay)
  Engine/LooperEngine.* the looper on the message thread: presses going down, recordings and undos going into the song, tempo changes that
                        wait for the loops, the crash note
  Engine/TakeNote.*     the note of running takes that brings them back after a crash (Song.lathe-takes)
  Engine/Bounce.*       Bounce Group to Audio Track: a group's bus (or its tracks summed) rendered onto a new audio track; Bounce a range
                        to a sampler (planRange, renderRange, loadOntoSampler) onto a Drum Sampler pad or the Keys Sampler
  Engine/Mp3Writer.*    MP3 export through LAME (fetched by CMake, cmake/lame/config.h)
  Cloud/Milestones.*    the opt-in, anonymous one-time milestones (asked once, MilestonesPanel in UI/Dialogs.cpp)
  Cloud/CrashReports.*  crash reports: written on a crash, sent next launch only if the person says so (CrashPanel in UI/Dialogs.cpp)
  Cloud/Contact.*       Help > Contact Lathe (mailto hello@getlathe.app) and Report a Problem (new GitHub issue), with version and system
  Engine/PluginHost.*   VST3 loading, background scan through LatheScanner, skipped list, favourites, plug-in menu
  Scanner/              LatheScanner: describes one plug-in in its own process
  Host/                 "Run separately": RemotePlugin (Lathe's side, an AudioPluginInstance), HostMain (LatheHost,
                        runs the plug-in), RemoteShared (the shared audio block and semaphore)
  Demo/                 the "Night Drive" demo song and pretend audio interface, for --screenshots; Welcome.*
                        writes "Welcome to Lathe" (Resources/Welcome.lathe), the song a new install opens
  Assistant/            AI assistant (MCP): Server (127.0.0.1 HTTP, key, JSON-RPC), Tools (what the AI can
                        read and do), MixAnalysis (what analyze_mix measures in an offline render), Service
                        (on/off, message thread), BridgeMain (LatheMCP, stdio <-> Lathe), Notation (the
                        note notation write_notes and get_notes use: parse and format, docs/notation.md), SessionTool
                        (the launch_view tool: the Launch view's grid), LooperTool (the looper tool), RangeTool (the range tool: select, cut, copy,
                        paste, delete and bounce a range of bars)
  Cloud/                cloud sharing: CloudClient (sign-in, API, uploads), Revisions (local history,
                        snapshots, push / pull), ProjectDiff (change summaries)
  Patcher/              Lathe Patcher: Updater.* (GitHub lookup, download, verify, swap in place) + its window
  Devices/              Lathe's built-in devices: Device.* (base class, shared panel, catalogue), Effects.cpp
                        (Reverb, Delay, Compressor, Saturator, Mastering), and their engines in
                        Reverb/, Delay/ and Master/; Instruments.* (Bass Synth, Poly Synth, Drums);
                        Sampler.* (Drum Sampler, and the sample engine under it: loading and the
                        30 s / 25 MB cap, a voice, kits) and SamplerPanel.cpp (its pads panel);
                        KeysSampler.* (Keys Sampler: one sample across the keys on that engine, its
                        own voice with a loop, envelopes, filter and glide, the 60 s / 50 MB cap,
                        the root guess) and KeysSamplerPanel.cpp (waveform, keyboard, knobs);
                        Piano.cpp (the modelled piano: waveguide strings, hammer, soundboard);
                        Tuner.* (the Tuner: YIN pitch detection, its own panel);
                        Mutable.* (Multi Synth, Resonator, Grains, Random Notes, and CoreRate, which
                        runs a fixed-rate core at any sample rate)
ThirdParty/mutable/     the vendored MIT DSP behind those four (see its README for source and changes)
ThirdParty/signalsmith/ Signalsmith Stretch and its FFT (MIT, three headers as-is; see its README)
  Engine/MappedReader.* reads a mapped WAV, giving silence instead of crashing if its disk or file goes away. Lathe
                        opens every mapped file through it (Edit::isAway and MainComponent::checkAway do the rest)
  Engine/AudioPool.*    memory-mapped WAV playback, thumbnails, import/convert, copying with progress
  UI/CloudLinks.*       invite links and listening links (pages on getlathe.app), Cloud menu
  UI/GettingStartedCard.* the checklist card in the main window's corner, and Show Me's pulsing ring
  UI/PlayAlong.*        View > Play Along: the key at the playhead on guitar, bass, ukulele or keyboard, the next key fading in; the chord sheet for that instrument
  UI/UndoHistory.*      Edit > Undo History: every undo step, who made it (you or the assistant), click to go back
  UI/AutomationLane.*   automation lanes under a track in the arrangement and their headers, the dot beside an automated control, its right-click menu
  Compare/Compare.*     View > Compare: renders Before/Now, reads a reference, measures them, plays them in step
  UI/CompareWindow.*    its window
  UI/DrumSequencer.*    the Drum Sequencer: a clip's notes as a step grid, a row per drum or Drum Sampler pad (Track::noteView picks it or the piano roll)
  UI/                   transport, arrangement, mixer (+ mix tabs), device chain, EQ editor, piano roll, dialogs
Tests/EngineTests.cpp   headless engine checks
```

The audio thread never takes a blocking lock and never allocates. After any structural change, the message thread builds a new immutable render snapshot and swaps it in. Faders, mute, solo, arm, monitor, sends, and bypass are atomics, which the audio thread reads live.

Automation is in the snapshot too, as its own `AutomationSet` (compiled lanes, positions in samples). Editing points swaps in just that (`Engine::updateAutomation`), not the whole graph. In the ordered mixing pass, `applyFader` and `mixSends` work out every sample's gain from the lanes, as a function of the timeline position alone, read where that sound left the timeline (`pos` minus the plug-in delay compensation ahead of it). That makes automation identical at any block size, on any number of cores, live and offline. Plug-in parameter lanes find their plug-in by `PluginSlot::uid` (unique on its track) and the parameter by its id (`Edit::parameterId`). `Engine::runPlugin` sets them on a fixed 64-sample grid of the timeline (`kParameterGrid`), read where the plug-in's input left the timeline (minus the latency before it): in this process it splits the plug-in's pass at the grid, MIDI and play head included; a built-in device also gets its raw APVTS value; a plug-in run separately gets a table of changes in the shared block (`RemoteShared::params`), and LatheHost splits there. A `ParamWatch` on each automated parameter overrides its lane when the knob is grabbed (a gesture, or a change that isn't an echo of the lane). A moved control overrides its lane (`Track::volumeOverridden` and friends, `Send::overridden`, `PluginSlot::paramOverrides`) until re-enabled, and the engine writes what the lanes played (`playedVolumeDb`...) for the controls to follow. LFO regions are compiled into the same AutoCurve (`AutoCurve::Lfo`, period in samples) and evaluated per sample as a function of the position alone (cycles from the region's start, random values from seed + cycle number), so loops, seeks, exports and threads agree to the bit; `isFlat` is false over a region, so a parameter lane splits the plug-in's pass there. Mute and switches snap to their steps, and on mute each step is averaged over the 3 ms declick. Lathe Cloud sends `"requires": "0.17.0"` (`"0.17.1"` with plug-in lanes, `"0.26.0"` with LFO regions) with a push of a song that has lanes, and the backend refuses pushes from older apps to that song.
