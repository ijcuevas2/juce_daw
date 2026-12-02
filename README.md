# JuceDAW

A digital audio workstation written in C++20 on the [JUCE](https://juce.com) framework (8.0.9).

## Features

| Area | What you get |
|---|---|
| **Timeline** | MIDI, audio and bus tracks; a tempo map (tempo changes anywhere) and time-signature changes (3/4, 6/8, 7/8…); named markers with previous/next navigation; a song overview strip; follow-playhead toggle |
| **Tracks** | Colours, per-track height (drag the header edge; Ctrl+Shift+wheel or Ctrl+Alt+=/- for all tracks), folders (fold a bus to hide the tracks routed into it), duplicate, freeze/unfreeze, bounce in place |
| **Clips** | Multi-select (lasso, Shift/Ctrl-click), move (also across tracks), resize, trim, split, duplicate, cut/copy/paste of several clips, colours, mute (alternative takes) |
| **Audio clips** | Fade-in/out handles, crossfades, clip gain (Alt+wheel), normalise, reverse, time-stretch (WSOLA) and pitch-shift, follow-project-tempo, split at transients, transients→MIDI drum replace, cubic (Hermite) playback interpolation |
| **Range editing** | Insert silence / delete time over the loop range on all tracks (ripple) |
| **Piano roll** | Draw/move/resize/lasso, quantize (with strength) and humanize, scale highlighting + snap-to-scale, drum mode with named rows, ghost notes from other clips, velocity / pitch-bend / aftertouch / CC lanes and per-note MPE lanes (pitch glide, pressure, timbre) — draw with the mouse, right-drag to erase |
| **MPE** | Per-note pitch bend / pressure / timbre stored on each note, recorded from MPE controllers, played on per-note member channels (built-in synth and plugins), MIDI file import/export; per-track MPE switch and pitch-bend range (track menu > MPE) |
| **Session view** | Clip launcher: tracks as columns, scenes as rows, quantised launching (immediately / beat / bar / 2 bars), stop all; send any arrangement clip to a slot (clip menu > Send to Session Slot) |
| **Score** | The selected MIDI clip as a grand staff (rests, ties, dotted values, accidentals), MusicXML export |
| **Video** | Load a video (needs `ffmpeg`/`ffprobe` on the PATH): frame-accurate picture that follows the playhead, thumbnail strip to scrub, start offset, import the video's sound onto a track, export the mix as a copy of the video |
| **MIDI effects** | Per track: scale lock → chord generator → arpeggiator (up/down/up-down/random/as played, rate, octaves, gate) |
| **Instruments** | Built-in synth: 4 waveforms, 2 detuned oscillators, up to 7-voice unison with spread, amp + filter envelopes, LFO (pitch/cutoff/amp), glide, mod wheel + pitch bend, factory and user presets. Sampler (chromatic, ADSR, loop). Drum machine: 16 pads with a synthesised kit, or load your own samples per pad |
| **Effects** | Per track, in any order: filter, 4-band EQ, compressor (with sidechain input), distortion, chorus, delay, reverb. Master: brick-wall limiter |
| **Mixing** | Bus tracks for groups and returns, sends (pre/post fader), output routing with cycle prevention, sidechain inputs for plugins and the compressor, solo that keeps the signal path audible, plugin delay compensation across the whole routing graph |
| **Automation** | Lanes for volume, pan, sends, every built-in parameter and every plugin parameter; draw points, drag them, shape segments (Shift-drag), freehand (Ctrl-drag); Off / Read / Touch / Latch / Write modes that record moves of on-screen controls, plugin editors and MIDI controllers |
| **Plugins** | VST3, LV2 and CLAP hosting (AudioUnit on macOS builds); editor windows, bypass, reorder, presets (save/load), A/B compare, sidechain routing, latency reporting. Scanning runs in a separate process, so a crashing plugin can't take the DAW down; any plugin can also *run* in its own process (Add Plugin menu > Load in a Separate Process): if it crashes, it goes silent, keeps its last state and can be restarted |
| **Recording** | Audio and MIDI, count-in (1–2 bars), punch in/out (loop range), loop recording into takes (comp by muting/unmuting clips), input monitoring, per-track input channel (mono/stereo) and MIDI input device, MIDI overdub or replace, quantize-on-record, recording latency compensation |
| **Sync & hardware** | MIDI clock output (start/stop/continue/song position) and following an external clock, Ableton Link (tempo, phase, start/stop; opt-in build option), MIDI tracks that play external hardware, MIDI learn for any parameter, Mackie Control and HUI control surfaces (motor faders, V-pots, buttons/LEDs, meters, LCD, timecode, banks, transport, jog; Options > Control Surface) |
| **Collaboration** | Host or join a session on the local network (File > Collaborate): edits are shared live as per-track deltas, missing audio files are copied over, and everyone sees who else is there and where their playhead is |
| **Files** | Projects (`.jdaw`), templates, recent files, autosave every 2 minutes with crash recovery, collect-all-files-and-save, relink missing files, file browser with preview and drag-and-drop |
| **Export** | WAV / AIFF / FLAC / Ogg Vorbis / MP3 (if `lame` is installed); 16/24/32-bit float; any sample rate; whole song or loop range; stems (one file per track); normalise; TPDF dither; MIDI file export (per clip or whole project) |
| **Metering** | Peak meters, spectrum analyser, EBU R128 loudness (momentary, short-term, integrated), limiter gain reduction, compressor gain reduction, total delay compensation |
| **UI** | Undo history window (jump to any step), editable keyboard shortcuts, themes (Dark / Midnight / Light), interface scaling (75–200%), mixer and piano roll in separate windows, accessibility titles on the custom views |
| **Scripting** | JavaScript console (`daw.addTrack`, `daw.addClip`, `daw.addNote`, `daw.setTempo`, …) for generating or batch-editing material |

## Building

### Linux

```bash
# dependencies (Debian/Ubuntu)
sudo apt install build-essential cmake git pkg-config libasound2-dev libjack-jackd2-dev \
    libfreetype-dev libfontconfig1-dev libx11-dev libxcomposite-dev libxcursor-dev \
    libxext-dev libxinerama-dev libxrandr-dev libxrender-dev libgl1-mesa-dev
# optional: MP3 export
sudo apt install lame

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
./build/JuceDAW_artefacts/Release/JuceDAW
```

CMake downloads JUCE 8.0.9 and the CLAP headers automatically. To use existing checkouts instead, pass `-DJUCE_DIR=/path/to/JUCE`
and `-DCLAP_DIR=/path/to/clap`. Without `libasound2-dev` the app still builds, but it has no ALSA audio/MIDI devices (CMake warns you).

Build options:

| Option | Default | What it does |
|---|---|---|
| `-DJUCEDAW_WITH_CLAP=ON` | ON | CLAP plugin hosting (MIT-licensed headers, downloaded) and the `JuceDAWTest.clap` test plugin |
| `-DJUCEDAW_WITH_LINK=ON` | OFF | Ableton Link. The Link SDK is GPLv2 unless you have a licence from Ableton, so it is opt-in. Downloads Link 3.1.2, or use `-DLINK_DIR=...`. Adds a **Link** button to the transport bar |
| `-DASIO_SDK_DIR=...` | — | Windows: path to Steinberg's ASIO SDK, enables ASIO drivers |

Video features call `ffmpeg` and `ffprobe` at run time (`sudo apt install ffmpeg`); nothing is linked.

### macOS / Windows

The same CMake commands should work (Xcode / Visual Studio 2022), and AudioUnit hosting is switched on for macOS. These builds
have not been tested yet; `.github/workflows/build.yml` builds all three platforms on GitHub Actions.

### Command line

```bash
JuceDAW --selftest                       # unit + render regression tests (exit code 0 = pass)
JuceDAW --export out.wav                 # renders the built-in demo song
JuceDAW --export out.wav song.jdaw       # renders a project
JuceDAW --demo demo.mp4                  # scripted UI demo, recorded to video (needs ffmpeg)
JuceDAW --tutorial lesson.mp4            # slow, narrated + subtitled lesson that rebuilds the demo track
JuceDAW --tutorial-script lines.txt      # the lesson's narration lines (input for text-to-speech)
```

`ctest --test-dir build` runs the self-test too.

### Recorded demo

`tools/record_demo.sh [out.mp4]` runs `--demo` on a private Xvfb display (if Xvfb is installed).
The demo driver (`Source/DemoDriver.cpp`) builds a 20-bar track from an empty project the way a
person would. It injects mouse, keyboard and menu actions through the window's peer, renders
each video frame from the window and any open popups (adding a cursor, captions and key badges),
and pulls the audio straight from the engine in lock-step with the frames. It writes
`out.mp4` (1920x1080, H.264/AAC) and `out.jdaw`, the finished song; render that song with `--export`.

### Tutorial video

`tools/record_tutorial.sh [out.mp4]` records a slow lesson (about ten minutes) that rebuilds the demo track step by step:
new project and tempo, drums, bass, the chord/arp/lead script, presets and effects, cutoff automation, mixing, and a
full playback. Controls are highlighted before they are used, subtitles are burned in and also included as a
selectable subtitle track (plus an `.srt` file), and a narrator explains each step while the music ducks underneath.
The voice comes from [Piper](https://github.com/rhasspy/piper) text-to-speech; set `PIPER_PYTHON` (a Python with
`piper-tts` installed) and `PIPER_MODEL` (a voice `.onnx`, e.g. `en_US-lessac-high`). Without them the video is made
with subtitles only. The script dumps the narration with `--tutorial-script`, synthesises one clip per line with
`tools/tts_lines.py`, then records with `JUCEDAW_NARRATION_DIR` pointing at the clips.

## Using it

The app opens with a short demo song (synth chords with filter automation, bass, drum machine, arpeggio, reverb bus).
Press **Space** to play it.

| Action | How |
|---|---|
| Create a MIDI clip | Double-click an empty spot on a MIDI track |
| Edit notes | Double-click a MIDI clip to open it in the piano roll |
| Select several clips | Drag a box on empty space, or Shift/Ctrl-click |
| Fades | Drag the small squares at the top corners of an audio clip |
| Automation | Click **A** on a track, pick a parameter, click in the lane to add points (Ctrl-drag draws, Shift-drag curves, double-click deletes). Set the mode to Touch/Latch/Write and move a control while playing to record |
| Markers / tempo / time signature | Right-click the ruler (or double-click the marker or tempo strip) |
| Loop | Shift-drag in the ruler; double-click the bars to toggle |
| Buses & sends | Track > Add Bus Track, then use the output menu or **+ Send** in the mixer (or the track header's context menu) |
| Record | Arm a track (**R**), then press **R**. Use the count-in menu, punch (**P**) and loop for takes |
| MIDI learn | Move a control, choose Options > MIDI Learn, then move a knob on your controller |
| Plugins | Options > Plugin Manager > Options… > Scan, then Devices > + Add Plugin. Tick "Load in a Separate Process" in that menu for crash-safe hosting |
| MPE | Track menu > MPE > Enabled, then pick an "MPE:" lane in the piano roll and draw per-note curves (drawing one enables MPE) |
| Session view | Session tab; double-click a slot to create a clip, click to launch. Right-click a clip in the arrangement > Send to Session Slot |
| Video | Video tab > Load Video…; set "Starts at" to line it up; Import Video Audio / Export Video with Mix |
| Control surface | Options > Control Surface: pick Mackie Control or HUI and the surface's MIDI input/output |
| Collaborate | File > Collaborate on the Network: one person hosts, others join with `address:port` |

**Shortcuts** (all editable under Options > Keyboard Shortcuts): Space play/pause · R record · L loop · M metronome · P punch ·
F follow · A automation lane · Home go to start · , / . previous/next marker · Ctrl+K add marker · Ctrl+Z / Ctrl+Shift+Z undo/redo ·
Ctrl+Shift+H history · Ctrl+X/C/V/D cut/copy/paste/duplicate · Ctrl+E split · Ctrl+Q quantize · Ctrl+T / Ctrl+Shift+T / Ctrl+Shift+B add
MIDI/audio/bus track · Ctrl+S save · Ctrl+Shift+E export · Ctrl+1…5 Mixer/Piano Roll/Devices/Browser/Script

## Architecture

```
Source/
  Main.cpp              app, window, theming look & feel, --export / --selftest / --demo modes
  DemoDriver.cpp        scripted UI automation + frame/audio recorder for --demo
  MainComponent.*       layout, menus, commands, file handling, render jobs (export/stems/freeze/bounce), demo song
  Daw.*                 shared context: model + engine + plugin host, selection, clipboard, grid, undo history,
                        automation recording, MIDI learn, autosave, themes
  Model.*               Project / Track / Clip / Note / CC, tempo + signature map, markers, routing graph (topological
                        order + delay compensation), automation lanes and parameter registry, XML persistence
  Asset.*               audio file cache, peaks, derived assets (WSOLA stretch, pitch shift, reverse), transient detection
  AudioEngine.*         device callback, transport, rendering, buses/sends, master processing, metronome / count-in,
                        recording (punch, loop takes, latency compensation), MIDI clock, offline export
  DSP.h                 synth voice, EQ, compressor, effects chain, loudness meter, analyser FIFO, delay-compensation line
  Instruments.h         sampler and drum machine
  MidiFx.h / MidiTools.h  MIDI effects (scale, chord, arp); quantize, humanize, MIDI file export
  PluginHost.*          plugin formats, scanning, editor windows
  ClapHost.*            CLAP plugin format (juce::AudioPluginFormat): ports, notes, params, state, GUI, timers, fds
  PluginSandbox.*       worker processes: out-of-process scanning and sandboxed plugins (shared-memory audio)
  ControlSurface.*      Mackie Control / HUI
  Collaboration.*       LAN sessions: per-track deltas, id ranges per peer, file transfer, presence
  Video.*               ffmpeg/ffprobe wrapper: probe, streaming frame decoder, thumbnails, audio extract, mux
  LinkSync.h            Ableton Link (no-op unless built with the SDK)
  Notation.*            MIDI clip -> notation model and MusicXML
  RenderPool.h          worker threads that render independent tracks in parallel
  SelfTest.cpp          juce::UnitTest suite (model, DSP, routing, offline renders, MPE, CLAP, sandbox, surfaces,
                        video, collaboration, Link)
  UI/                   ArrangementView, PianoRoll, MixerView, DevicePanel, TransportBar, SessionView, ScoreView,
                        VideoView, CollabPanel, Panels (browser, history, export dialog, script console), Dialogs
tests/clap_test_plugin.cpp  a tiny CLAP plugin the self-test hosts (in-process and sandboxed, incl. a deliberate crash)
```

**Threading.** Only the message thread changes the model. After every edit it publishes an immutable `RenderSnapshot`
(value copies of clips, lanes and routing) that the audio thread picks up through a hazard pointer, so the audio thread
never takes a lock. Parameters are atomics. Tracks on the same level of the routing graph render in parallel on a worker
pool. Long audio files stream from disk (memory-mapped, with prefetch) instead of being decoded into RAM.

**Rendering.** For each block the engine splits the timeline at loop and tempo-change boundaries and renders clips into
each track. Tracks are then processed in dependency order: MIDI effects → instrument → plugin inserts → built-in effects →
pre-fader sends → fader/pan → post-fader sends → delay-compensation line → destination bus or master. The master applies
volume, limiter, metronome, meters, analyser and loudness. Offline export, freeze, bounce and stems all go through the same
`render()` path.

**Undo** is delta-based: each step stores the project header plus per-track XML, sharing unchanged tracks with the
previous step, and undo rebuilds only the tracks that differ (live plugin instances survive). Collaboration reuses the
same per-track snapshots to send only what changed.

## Limitations

- **Untested here**: macOS/Windows builds, AudioUnit hosting, ASIO, CLAP GUIs on Windows/macOS (embedded via the parent
  window handle) and the GitHub CI workflow. CLAP GUIs on Linux embed through XEmbed; real third-party CLAP plugins
  and hardware control surfaces have not been tried (the tests use a bundled test plugin and simulated surface messages).
- **Sandboxed plugins** cost extra CPU (the worker polls for work) and open their editor as a separate window owned by
  the worker process.
- **Collaboration** is for trusted local networks: there is no authentication or encryption, undo is per machine and
  can undo collaborators' edits, and simultaneous edits to the same track keep the later one.
- **HUI** mapping covers faders, strip buttons, V-pots, banks and transport; HUI's scribble strips and other zones are not used.
# juce_daw
