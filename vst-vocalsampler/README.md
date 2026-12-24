# TN Vocal Sampler (Pure VST3 + Standalone)

Always-recording **30-second vocal pitch-tracked circular-buffer sampler** built in C++20 / JUCE 9 (pure VST3 + Standalone, zero VST2 SDK, static `/MT` CRT with zero external DLL dependencies).

## Key Features

- **Continuous 30-Second Rolling Master Ring Buffer + 4 Freeze Slots**:
  - Live audio input records nonstop into a 30-second circular buffer while a background thread continuously tracks pitch, gate state, and word/note onsets alongside it.
  - Press **FREEZE** (UI button or automatable `Freeze` parameter) to snapshot the last 30 seconds into the next Freeze Slot (`Slot 1 -> 2 -> 3 -> 4`) while the Master Buffer keeps rolling uninterrupted — pressing Freeze twice in quick succession fills both slots with a full 30 seconds of audio.
- **5 Selectable Vocal-Tuned Pitch Detection Algorithms** (band-pass pre-filtered `65–1800 Hz`, O(N log N) FFT-accelerated):
  1. **`pYIN (Vocal)`** *(default)* — Probabilistic YIN with Beta threshold bank and continuity prior; best overall for expressive/vibrato singing.
  2. **`YIN-FFT (Fast)`** — Fast FFT cumulative mean normalized difference (Aubio-style).
  3. **`MPM (McLeod)`** — Normalized Square Difference Function with key-maximum peak picking (`k = 0.88`).
  4. **`HPS (Harmonic)`** — 4-harmonic log-domain Harmonic Product Spectrum; great on bright/formant-heavy or missing-fundamental recordings.
  5. **`SpecACF (Cepstral)`** — Real cepstrum / spectral autocorrelation for strong resonant vocals.
  - Switching algorithms or `Gate Thresh` on an already-frozen buffer automatically re-analyzes that slot in ~30 ms so you can compare algorithms on the exact same sung phrase!
- **Silence-Skipping `Start / Seek` & Onset Snapping**:
  - `Skip Silence` maps `Start / Seek` (`0–100%`) exclusively across active non-silent vocal phrases so you never scrub through dead air.
  - `Snap Onsets` clicks directly from sung word/note onset to onset.
- **Top-5 Plausible First-Note Pitch Ranking (`Pitch Rank` 1–5)**:
  - Analyzes the first sung note after `Start` and ranks the 5 most plausible root MIDI notes (including octave/harmonic alternatives).
  - Default `#1` auto-maps your sung phrase chromatically onto the keyboard (with optional `Auto-Tune Root` fractional-cent correction). If detection picked an octave or harmonic off, dial `Pitch Rank` to `#2..#5` (or click a pill below the visualizer) to snap immediately.
- **Dual-Layer Visualizer**:
  - Displays waveform (dimmed silence vs bright voiced phrases), onset ticks, glowing amber piano-roll pitch contour with note names (`C4`, `E4`, ...), draggable Start cursor, and live green polyphonic voice playheads.

## Routing Audio In

- **Standalone (`TN Vocal Sampler.exe`)**: Pick your mic input + MIDI keyboard in `Options -> Audio/MIDI Settings`, sing, hit **FREEZE**, and play!
- **Ableton Live**: Drop `TN Vocal Sampler.vst3` on a MIDI track, then on your Mic/Vocal audio track set **Audio To** -> that MIDI track -> `TN Vocal Sampler` (or route via Sidechain input).
- **Reaper / Bitwig / Cubase / FL Studio / Studio One**: Send/route your vocal track's audio to `TN Vocal Sampler`'s stereo input bus while feeding MIDI notes to the track.

## Building From Source

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Config Release -InstallToVst
```
