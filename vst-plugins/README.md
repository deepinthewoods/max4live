# TN VST3 Plugin Suite (Cross-DAW JUCE 9 / C++20 Ports)

Native, **pure-VST3 + Standalone** (zero VST2 SDK, static `/MT` CRT with zero external DLL dependencies) cross-DAW ports of our Max for Live MIDI & morphing devices so anyone can use them in **any DAW** (Ableton Live, Reaper, Bitwig, FL Studio, Cubase, Studio One, etc.) without Max for Live.

## Plugins Included

| Plugin | File | Category | Ported From | What It Does |
|---|---|---|---|---|
| **TN Note Dropper** | `TN Note Dropper.vst3` | MIDI FX / Instrument | `[TN] Note Dropper.amxd` | Seeded deterministic MIDI probability gate (`Probability`, `Seed Coarse/Fine`, `Chord Gap` / `Bar` / `Free` reset modes, zero hanging notes). |
| **TN Mite** | `TN Mite.vst3` | MIDI FX / Instrument | `[TN] Mite.amxd` | Tempo-synced polyphonic MIDI rhythm repeater (`1/64`–`1/1` or `50–1000 ms`, chord-preserving seeded `Random Drop %`, `Bars`/`Notes`/`NoteOn` reset, `Quantize`, `Retrigger`, `Random Delay` jitter, `Gate %`, zero hanging notes). |
| **TN Morphling** | `TN Morphling.vst3` | Audio FX Container | `[TN] Morphling.amxd` | Pure-VST3 container hosting **any VST3 audio effect** with 128-slot parameter snapshot morphing, `Partial` changed-params-only mode, `Power Gate` bypass remapping, discrete parameter snapping, and JSON snapshot export/import. |
| **TN Morphling Synth** | `TN Morphling Synth.vst3` | Instrument Container | `[TN] Morphling.amxd` | Instrument-typed build of TN Morphling so DAWs like Ableton Live let you drop it directly on a MIDI track to host & morph **any VST3 synthesizer**. |
| **TN Auto Strum** | `TN Auto Strum.vst3` | MIDI FX / Instrument | `[TN] Auto Strum.amxd` | Chord strummer with `Strum Time` (0–400 ms), `Tension` curve, `Crescendo` velocity ramp, `Looseness`, `Up/Down/Alternate/Random` direction, and serial-tracked zero-stuck-note Note-Offs. |
| **TN Attack Override** | `TN Attack Override.vst3` | Instrument Container | `[TN] Attack Override.amxd` | Universal VST3 synth wrapper: `0–124` overrides attack (`1 ms..4 s`) with calibrated v2 recipes (**Dexed** 32-alg carrier-only, **Vital**, **Surge XT**, **Generic**) + **Pad Assist** + **Audio Onset-Swell VCA** fallback, and `125–127` (`PRESET`) transparently restores original preset defaults. |

## DAW Routing Notes

- **Reaper / Bitwig / Cubase / FL Studio / Studio One**: Drop `TN Note Dropper.vst3` or `TN Mite.vst3` inline directly before any synth on the same track.
- **Ableton Live**: Live does not allow inline third-party VST3 MIDI effects before an instrument on the same track. Instead, place `TN Note Dropper.vst3` or `TN Mite.vst3` on a MIDI track and set your synth track's **MIDI From** to that track (Post FX).
- **`TN Morphling` & `TN Morphling Synth`**: Work **directly inline in every DAW** (including Ableton Live) with zero routing — load your target VST3 inside Morphling, click **Plugin UI** to tweak it, click **Set** to store snapshots in any of the 128 slots, and automate **Morph** (`0–127`).

## Building From Source (Windows, Zero-UAC Portable MSVC + JUCE 9)

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Config Release -InstallToVst
```

All 4 plugins compile from a single shared CMake + JUCE 9 build and install directly to `C:\Vst\`.

## Credits & Attribution

- **TN Note Dropper** builds on the seeded probability gate concept from `[TN] Note Dropper.amxd` (originally inspired by `[MM4L] Probability Gate` by Michael Gary Dean, GPLv3).
- **TN Mite** builds on the polyphonic MIDI note repeater concept from `[TN] Mite.amxd` (originally inspired by *Mite* by Victor Kashirin, extended with seeded phrase-synced random dropout and DAW grid quantization).
- **TN Morphling** is a clean-room C++20 VST3 host port of `[TN] Morphling.amxd` (`morpher.js`).
