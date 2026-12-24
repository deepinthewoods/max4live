# TN Vocal Sampler (Pure VST3 + Standalone)

Always-recording **30-second vocal pitch-tracked circular-buffer sampler** built in C++20 / JUCE 9 (pure VST3 + Standalone, zero VST2 SDK, static `/MT` CRT with zero external DLL dependencies).

## Key Features

- **Continuous 30-Second Rolling Master Ring Buffer + 4 Freeze Slots**:
  - Live audio input records nonstop into a 30-second circular buffer while a background thread continuously tracks pitch, gate state, and word/note onsets alongside it.
  - Press **FREEZE** (UI button or automatable `Freeze` parameter) to snapshot the last 30 seconds into the next Freeze Slot (`S1 → S2 → S3 → S4`) while the master buffer keeps rolling uninterrupted.
- **4 Selectable Pitch-Shifting Engines (`Shift` menu)**:
  1. **`Varispeed`** — 4-point Catmull-Rom cubic resampling (zero latency, classic tape/sampler feel).
  2. **`Vocal PSOLA`** — Pitch-Synchronous Overlap-Add driven directly by our tracked vocal pitch contour (zero latency, constant `Speed`, natural vocal formant preservation, crisp unvoiced consonants).
  3. **`Stretch (Pro)`** — Powered by MIT-licensed **Signalsmith Stretch** (`signalsmith-stretch.h`), giving studio-grade spectral pitch shifting + time stretching (`Speed` `0–3x`) + formant compensation & **`Formant`** knob (`-12..+12 st`).
  4. **`Granular`** — Stereo granular texture engine (`Grain Size`, `Density`, `Spray`, `Detune` + `Speed` down to `0.0x` time-freeze pads). The Granular controls are automatically disabled/grayed out whenever another pitch mode is selected.
- **2 Keyboard Play Modes (`Mode` menu) + `Snap Pitch` Correction**:
  - **`Chromatic`**: Takes the phrase at `Start / Seek` (skipping silence or snapping to onsets), ranks the **Top 5 plausible MIDI root notes** for the first sung note (`Pitch Rank #1..#5`), and maps it chromatically across your keyboard.
  - **`Slice (Gaps)`**: Maps every detected non-silent vocal section across the keyboard starting at **`C3` (48)** (`C3`, `C#3`, `D3`, ...) without chromatic transposition, labeled directly on the visualizer.
  - **`Snap Pitch` toggle**: Gently corrects out-of-tune singing toward the nearest chromatic semitone (both root alignment and live frame-by-frame pitch correction in PSOLA / Stretch Pro / Granular) so sung phrases sit cleanly in tune with your song in either mode.
- **5 Selectable Vocal-Tuned Pitch Detection Algorithms**:
  - `pYIN (Vocal)`, `YIN-FFT (Fast)`, `MPM (McLeod)`, `HPS (Harmonic)`, `SpecACF (Cepstral)` — changing algorithm or `Gate Thresh` immediately re-analyzes the active frozen slot.
- **One-Click Send to Ableton Live (`→ Simpler`, `→ Sampler`, `→ Granulator`)**:
  - Exports a 24-bit stereo `.wav` (with standard RIFF `smpl` unity-note & pitch-fraction metadata) to `User Library/Samples/TN Vocal Sampler/` and builds a ready-to-play gzipped Ableton `.adv` preset in `User Library/Presets/Instruments/TN Vocal Sampler/` with exact root-note tuning, fine cent detune, silence-skipped start point, and (in `Slice (Gaps)` mode) Simpler `ManualSlicePoints` or multi-zone Sampler key ranges (`C3` upward).
  - **Click**: Automatically creates a new named MIDI track in Ableton Live and loads the newly generated **Simpler**, **Sampler**, or **Granulator III** preset onto it (via Ableton Live's `AbletonMCP` Remote Script on `127.0.0.1:9877`).
  - **Drag**: Drag directly off any of the 3 buttons onto Ableton's track area (native OS file drag-and-drop) — works on any Ableton setup even without a Remote Script.

## Routing Audio In

- **Standalone (`TN Vocal Sampler.exe`)**: Pick your mic input + MIDI keyboard in `Options → Audio/MIDI Settings`, sing, hit **FREEZE**, and play!
- **Ableton Live**: Drop `TN Vocal Sampler.vst3` on a MIDI track, then on your Mic/Vocal audio track set **Audio To** → that MIDI track → `TN Vocal Sampler`.
- **Reaper / Bitwig / Cubase / FL Studio / Studio One**: Send your vocal track's audio to `TN Vocal Sampler`'s stereo input bus while feeding MIDI notes to the track.

## Third-Party Credits

- **Signalsmith Stretch** & **Signalsmith Linear** (`Source/third_party/signalsmith-stretch/`): MIT License by Geraint Luff / Signalsmith Audio.

## Building From Source

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Config Release -InstallToVst
```
