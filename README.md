# max4live

Max for Live devices, JavaScript engines, and offline synth tone-mapping / envelope calibration tools for Ableton Live.

## Folder Structure

- **Root (`/`)**: Core live-performance & MIDI/audio Max for Live devices (`[TN] Dial Follower`, `[TN] Instrument Rack Power Manager`, `[TN] Note Dropper`, `[TN] Mite`, `[TN] Auto Strum`, `[TN] Morphling`, `[TN] Loop Ender`, `[TN] Arm Selected Track`, etc.).
- **`desktop-composing/`**: In-place PresetSwapper, UJAM background stepper, Molecular LCD rewrite, and desktop composing workflow scripts.
- **`tone-mapper/`**: Standalone **4D Multi-Mode Synth Preset Tone Mapper** + lossless VST2 hosts + mapping & interpolation experiments.
- **`attack-override/`**: Universal **Synth-Aware Attack Override** (`[TN] Attack Override.amxd`) with acoustically calibrated envelope curves and Pad Assist.
- **`vst-tonemapper/`**: Native C++20 / JUCE 9 **pure-VST3 + Standalone** Tone Mapper (`Tone Mapper.vst3`, zero VST2) with child VST3 synth hosting, lossless state injection, built-in offline folder analyzer, and MIDI Out mode.
- **`vst-plugins/`**: Native C++20 / JUCE 9 **pure-VST3 + Standalone** cross-DAW ports of our Max for Live devices (`TN Note Dropper.vst3`, `TN Mite.vst3`, `TN Auto Strum.vst3`, `TN Morphling.vst3`, `TN Morphling Synth.vst3`, and `TN Attack Override.vst3`).
- **`vst-vocalsampler/`**: Native C++20 / JUCE 9 **pure-VST3 + Standalone** always-recording 30-second vocal pitch-tracked circular-buffer sampler (`TN Vocal Sampler.vst3`: 5 vocal pitch detection algorithms, 4 pitch-shifting engines — Varispeed, Vocal TD-PSOLA, MIT Signalsmith Stretch Pro with Formant/Speed, and Granular with Size/Density/Spray/Detune — 4 Freeze slots, `Chromatic` + `Slice (Gaps)` keyboard modes, `Snap Pitch` nearest-note correction, Top-5 Pitch Rank, and dual-layer visualizer).

---

## Tone Mapper (`tone-mapper/`)

Maps thousands of synthesizer & instrument presets into a unified **4-dial or 2-dial** space with **6 switchable modes**:
1. **UMAP 4D** — Perceptually block-balanced 3-slice DSP features (liftered MFCCs 1–12, spectral contrast, HPSS harmonicity, envelope & movement) projected via UMAP + PCA-aligned 50% Soft-Blend.
2. **Musical 4D** — Explicit interpretable axes: `Env` (Pluck → Pad), `Bright` (Dark → Bright), `Char` (Pure Harmonic → Harsh/Percussive via HPSS + Contrast), `Move` (Static → Evolving).
3. **Hybrid 2+2** — Residualized 2D Timbre UMAP (2D Optimal Transport onto a Sobol lattice for 96% space reachability) + explicit `Env` & `Move`.
4. **Att / Sus** — Independent 2D Attack transient plane + 2D Sustain/Evolution plane.
5. **2D UMAP** *(2 knobs: D1/D2 only)* — Full acoustic manifold compressed onto a single smooth 2D plane (`Map X`, `Map Y`, using 2D Optimal Transport for `N ≤ 1500` and PCA Soft-Blend50 for huge banks; D3 & D4 ignored).
6. **2D Env/Brt** *(2 knobs: D1/D2 only)* — Direct `Env` (Pluck → Pad) × `Bright` (Dark → Bright) 2-knob mode (D3 & D4 ignored).

### Devices
- `[TN] Tone Mapper.amxd` + `tone-mapper.js`: Auto-detects the synth on the track, supports 15 banks (Operator, Synth1, Dexed, Surge XT via UDP OSC `:53280`, Vital via `[TN] Vital Host`, and 6 UJAM VST2 instruments via `[TN] UJAM <ID>` hosts), and features **Topology-Aware Discrete-Compatibility-Weighted IDW interpolation** (`Interp On` + `Snap Disc On`), verified in real audio benchmarks (`tone-mapper/experiments/EXPERIMENTS.md`) to reduce Synth1 interpolation mud by **95%** (`38% -> 2%`) and Dexed FM dead-silent morphs by **83%** (`13.3% -> 2.2%`).
- `[TN] Tone Dial Follower.amxd` + `tone-dial-follower.js`: Routes `control` track hardware dials automatically to whichever track is currently selected (`M7/M8 -> D1/D2`, `T7/2T7 -> Attack Override`; on 4D synth tracks `B7/B8 -> D3/D4`; on 2D UJAM tracks with `[TN] UJAM Macro Morpher`, `B7/B8/T6/M6/B6 -> K1..K5`).
- `[TN] UJAM Macro Morpher.amxd` + `ujam-macro-morpher.js`: Auto-detecting 2-, 3-, and 5-knob multi-parameter morphing controller for all UJAM plugins (`SE-BRAAASS`, `SE-STRIIIINGS`, `VB-DANDY`, `VB-MELLOW`, `VG-AMBER2`, `VG-SPARKLE2`, `USYNTH`, `Virtual Pianist`, `FIN-NEO`, `FIN-RETRO`, `FIN-MICRO`), supporting both `[TN] UJAM *.amxd` hosts (`tn_ujam_param`) and native VSTs.
- `[TN] Vital Host.amxd` & `ujam/hosts/[TN] UJAM *.amxd`: Native Max `[vst~]` VST2 hosts enabling instant lossless `.fxp`/`.fxb` preset recall, Attack Override, and live parameter morphing (`SE-BRAAASS`, `SE-STRIIIINGS`, `VB-DANDY`, `VB-MELLOW`, `VG-AMBER2`, `VG-SPARKLE2`).

### Licensing & Pre-built Banks
Only strictly **CC0-1.0 / GPL-3.0** open-licensed tone maps are committed under `tone-mapper/banks/`:
- `Dexed_Aquanode_CC0_tonemap.json` (268 voices, CC0-1.0)
- `SurgeXT_All_tonemap.json` (3,719 patches, CC0-1.0 / GPL-3.0)
- `Vital_Open_CC0_GPL_tonemap.json` (689 patches, CC0-1.0 / GPL-3.0)

Proprietary / commercial / mixed-provenance banks (Ableton Operator, UJAM instruments, Vital factory/unlicensed packs, Synth1 mega-packs, BlackWinny DX7 ROMs) are excluded via `.gitignore` and generated locally by users from their own installed libraries using the included `build_*_tonemaps.py` scripts. See [`tone-mapper/SOURCES_AND_LICENSES.md`](tone-mapper/SOURCES_AND_LICENSES.md) for the complete provenance & licensing audit.

---

## Attack Override (`attack-override/`)

`[TN] Attack Override.amxd` + `attack-override.js` sits on any MIDI track ahead of an instrument:
- **0 .. 124**: Logarithmic attack override (`1 ms` snappy pluck → `4,000 ms` lush cinematic pad).
- **125 .. 127 (`PRESET`)**: Transparent bypass restoring the current preset's original envelope.
- **Synth-aware v2 calibrated recipes**:
  - **Operator & Dexed (FM)**: Carrier-only envelope override across all 11 Operator / 32 DX7 algorithms, exponential-dB Pad Assist knee (`16/16` pluck-to-pad survival on Dexed), and fast-side modulator speedup.
  - **Synth1, Surge XT & Vital**: Acoustically calibrated curves (`norm = 0.0785 + 0.2096·log10(ms)` on Synth1, `32·norm^4` + linear attack power on Vital) + Filter-Closed Pluck Fix (`16/16` survival at `1500 ms` on Synth1).
  - **UJAM Hosts**: Built-in Latch-safe onset-triggered quadratic audio swell VCA (`1.0` bit-exact transparent pass-through in `PRESET` mode).

---

## Deprecated / Superseded Experiments

The following files in the root folder are archived experiments and should not be used for new projects or VST ports:
- **Ping Pong Pitch & Retune Sampler** (`[TN] pingpongpitch.amxd`, `[TN] Ping Pong Pitch Preparer.amxd`, `pingpong.js`, `TN retune pitch sampler.amxd`, `bufferrec2.amxd`) — deprecated audio-capture experiments.
- **Early Morphling Prototype** (`vst_param_morpher.js`) — superseded by `[TN] Morphling.amxd` (`morpher.js`) and `TN Morphling.vst3` / `TN Morphling Synth.vst3`.
- **Early Probability Gate / Sequencer** (`Prob Gate Seq controllable 4.amxd`, `[MM4L] Probability Gate 1.3 seeded.amxd`) — superseded by `[TN] Mite.amxd` (`TN Mite.vst3`) and `[TN] Note Dropper.amxd` (`TN Note Dropper.vst3`).
