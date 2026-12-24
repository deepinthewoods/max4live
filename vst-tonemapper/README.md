# Tone Mapper VST3 & Standalone (JUCE + C++20)

Native cross-DAW **VST3 Instrument** and **Standalone App** implementation of **Tone Mapper** — hosts any user VST3 synth directly inside itself (`juce::AudioPluginFormatManager` + `VST3PluginFormat`), providing 4D & 2D tone mapping, topology-aware interpolation, and built-in Attack Override without needing Max for Live or virtual MIDI routing.

## Features
- **Pure VST3 Child Hosting (Zero VST2 SDK)**: Load any VST3 synth (Dexed, Vital, Surge XT, UJAM, Serum, etc.) right inside Tone Mapper with one-click native GUI access (**`Synth UI`**) and full DAW state persistence.
- **Lossless Native VST3 State Injection (`Source/Vst3PresetLoader.h`)**:
  - **Vital.vst3** (`.vital` / `.fxp` → `VstW/CcnK/FBCh` `<IComponent>` injection)
  - **Surge XT.vst3** (`.fxp` → native `sub3` `<IComponent>` injection, with UDP OSC `:53280` fallback when external)
  - **UJAM VST3s** (`.fxb` / `.patch` → merged JSON `<IComponent>` injection)
  - **Standard `.vstpreset`** (`VST3` chunk list `'Comp'` extraction)
  - **Parameter-mapped banks** (Dexed, etc., with zero 128-parameter DAW cap!)
- **Built-in `Analyze...` Button (`analyzer/analyze_vst3_folder.py`)**: Pick any folder of `.vital`, `.fxp`, `.fxb`, `.patch`, or `.vstpreset` files right from the plugin UI to render through the hosted VST3, build all 6 modes (4D + 2D), and hot-load the new bank automatically.
- **Optional `MIDI Out` Mode (CC + Program Change)**: Toggle `MIDI Out` On to drive external synths or other DAW tracks without hosting a child plugin — outputs `CC 20–23` (`D1–D4`), `CC 24` (`Attack`), and `Bank Select (CC 0/32) + Program Change` for the matched preset index while passing incoming MIDI thru.
- **6 Switchable Tone-Mapping Modes**: `UMAP 4D`, `Musical 4D`, `Hybrid 2+2`, `Att / Sus`, **`2D UMAP`**, and **`2D Env/Brt`** (auto-dims `D3/D4` in 2D modes).
- **Topology-Aware Interpolation (`Interp` + `Snap Disc`)** & **Built-in Universal Attack Override** (calibrated Dexed/Vital curves + zero-latency Latch-safe quadratic onset-swell VCA).
- **Self-Contained Static Runtime (`/MT`)**: Zero external VC++ runtime DLL dependencies.

## Windows Dev Environment Setup
Installed cleanly in user space (`C:\Users\gubernetic\dev\`, zero admin/UAC required):
- **Compiler**: Official Microsoft MSVC `14.44` (`cl.exe`) + Windows 11 SDK `10.0.26100.0` (`C:\Users\gubernetic\dev\tools\msvc\env.ps1`)
- **Build Tools**: CMake `4.5.2` + Ninja `1.13.2` (`C:\Users\gubernetic\dev\tools\`)
- **Framework**: JUCE `9.0.7` (`C:\Users\gubernetic\dev\JUCE\`)

## Build & Install
```powershell
# Compile Release VST3 + Standalone and install to C:\Vst\Tone Mapper.vst3
.\build.ps1 -InstallToVst
```

## Validate VST3 Headlessly
```powershell
uv run --python 3.12 --with dawdreamer --with numpy python test_vst3.py
```
