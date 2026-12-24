# Tone Mapper — Synth & Preset Pack Sources & Licensing Audit

*Last updated: 2026-12-24*

This document tracks **every synthesizer binary and preset pack** downloaded or analyzed for the standalone `tone-mapper/` project, along with its exact source URL, license, and **redistribution status** for releasing pre-compiled tone maps publicly.

---

## Key Legal Distinction: Parameter Dumps vs. Coordinate-Only Index Maps

When releasing a free public Tone Mapper plugin/app with pre-compiled mappings, there are **two distinct artifacts** with very different legal footprints:

1. **Full Parameter-Embedded Bank (`*_tonemap.json` containing `"values": [...]`)**
   - Contains the actual synth parameter values of every preset (effectively a functional copy/derivative of the preset bank).
   - **Safe to redistribute ONLY when the underlying presets are explicitly CC0 / Public Domain / GPL / MIT / permissive open-licensed** (or created by you).
   - **NOT safe to redistribute** for proprietary factory libraries (Ableton Operator, Vital Factory, commercial Yamaha DX7 ROMs, unlicensed third-party freeware).

2. **Coordinate-Only Index Map (`*_index_map.json` containing ONLY `sha256_hash` + `4D coordinates` + `preset_name/path`, NO synth parameters)**
   - Contains only mathematical acoustic analysis coordinates (`[x, y, z, w]`) extracted from rendered audio, keyed by a hash or relative filename of presets the **end user already owns/downloads themselves**.
   - Much cleaner legally (factual audio descriptors + index pointers rather than copying patch data), AND the user can also re-run the built-in offline analyzer on any local folder of presets they own!

---

## Summary Matrix

| Synth | Binary License | Pack / Source | Preset Count | Pack License | Redistribute Full Params? | Redistribute Coords-Only Index? |
|---|---|---|---:|---|---|---|
| **Ableton Operator** | Proprietary (Ableton Live) | Live Core Library + Factory Packs | 396 | Proprietary (Ableton EULA) | **NO** | Local-only / User-generated |
| **Synth1** | Freeware (Ichiro Toda) | Factory (`Synth1V113beta3.zip`) | ~128 | Freeware (non-commercial) | **NO** (ask/check) | Likely OK (user installs Synth1) |
| **Synth1** | Freeware | `letsdig/OpenSynth1` Factory Soundbank | ~128 | MIT / Open-source repo | Check upstream author | Yes |
| **Synth1** | Freeware | Archive.org `synth1_202202` (25k zipbank) | ~25,000 raw | Mixed / Unspecified 3rd-party freeware | **NO** | Likely OK (user downloads pack) |
| **Synth1** | Freeware | Archive.org `synth1presets` | ~14,000 raw | Mixed / Unspecified 3rd-party freeware | **NO** | Likely OK (user downloads pack) |
| **Synth1** | Freeware | Aveline's Dungeon Synth Bank | 32 | Free download (no explicit redistribution license) | **NO** (ask author) | Likely OK |
| **Synth1** | Freeware | Eyezer Free Hardstyle Presets | 47 | Free download (no explicit redistribution license) | **NO** (ask author) | Likely OK |
| **Dexed** | **GPL-3.0** (`asb2m10/dexed`) | `aquanode-soundscapes` (Dexed `.syx`) | 268 mapped (12 banks) | **CC0-1.0 (Public Domain)** | **YES** | **YES** |
| **Dexed** | **GPL-3.0** | `Dexed_cart_1.0` / `Yamaha-DX7-patch-library` (BlackWinny) | 30,934 mapped (31,135 unique) | Repo marked **CC0-1.0**, **BUT contains legacy 1980s commercial cartridges** (Original Yamaha, Bo Tomlyn, Kid Nepro, Patchman, etc.) | **CAUTION / NO** (mixed provenance) | Likely OK (hash-keyed, user supplies `.syx`) |
| **Surge XT** | **GPL-3.0** (`surge-synthesizer/surge`) | Bundled `patches_factory` + `patches_3rdparty` (v1.4.0) + community | 3,719 mapped (`3,748` unique) | **CC0-1.0 / Open-Source GPL-3.0** | **YES** (best gold-standard pack!) | **YES** |
| **Surge XT** | **GPL-3.0** | `ironcross32/Surge-XT-Patches` | 201 | **CC0-1.0 (Public Domain)** | **YES** | **YES** |
| **Surge XT** | **GPL-3.0** | `antoinegehinstudios/agehin-preset-surgeXT` | 3 | **GPL-3.0** | **YES** (with GPL-3.0 notice) | **YES** |
| **Vital** | Code **GPL-3.0** (`mtytel/vital`); Official binary + Factory Assets **Proprietary** | Official Vital Basic/Plus/Pro Factory | — (user installed `C:\Vst\Vital.vst3`) | **Proprietary — Redistribution strictly prohibited** | **NO** | Local-only / User-generated |
| **Vital** | — | `aquanodemusic/aquanode-soundscapes` (Vital) | 450 unique (part of **689** Open CC0+GPL map) | **CC0-1.0 (Public Domain)** | **YES** | **YES** |
| **Vital** | — | `abstractionmage/Vital-Presets` | 8 unique | **CC0-1.0 (Public Domain)** | **YES** | **YES** |
| **Vital** | — | `christ-offer/vitalium-presets` | 3 unique | **CC0-1.0 (Public Domain)** | **YES** | **YES** |
| **Vital** | — | `nahush2321/Vitalium-presets` | 229 unique | **GPL-3.0** | **YES** (with GPL-3.0 notice) | **YES** |
| **Vital** | — | `jpriebe/qub1t-vital-presets` | 195 unique (part of **3,338** Vital All map) | No LICENSE file (All Rights Reserved by default) | **NO** (ask author) | Likely OK |
| **Vital** | — | `Miserlou/VitalPresets` | 2,461 unique (part of **3,338** Vital All map) | No LICENSE file (contains tweaks of other free packs) | **NO** (ask author) | Likely OK |
| **UJAM SE-BRAAASS** | Proprietary (UJAM EULA) | Local Factory `GlobalPresets` | 271 | **Proprietary — Redistribution strictly prohibited** | **NO** | Local-only / User-generated |
| **UJAM SE-STRIIIINGS** | Proprietary (UJAM EULA) | Local Factory `GlobalPresets` | 413 | **Proprietary — Redistribution strictly prohibited** | **NO** | Local-only / User-generated |
| **UJAM VB-DANDY** | Proprietary (UJAM EULA) | Local Factory Presets | 100 | **Proprietary — Redistribution strictly prohibited** | **NO** | Local-only / User-generated |
| **UJAM VB-MELLOW** | Proprietary (UJAM EULA) | Local Factory Presets | 160 | **Proprietary — Redistribution strictly prohibited** | **NO** | Local-only / User-generated |
| **UJAM VG-AMBER2** | Proprietary (UJAM EULA) | Local Factory Presets | 268 | **Proprietary — Redistribution strictly prohibited** | **NO** | Local-only / User-generated |
| **UJAM VG-SPARKLE2** | Proprietary (UJAM EULA) | Local Factory Presets | 281 | **Proprietary — Redistribution strictly prohibited** | **NO** | Local-only / User-generated |
| **UJAM USYNTH / Virtual Pianist** | Proprietary (UJAM v4 container) | `USYNTH-2080/CORE/DELUXE`, `VP-VIBE/VOGUE` | Not mapped (v4 auth-gated in headless hosts) | **Proprietary — Redistribution strictly prohibited** | **NO** | N/A |

---

## Detailed Source Links & Provenance

### 1. Ableton Operator
- **Source**: Built-in Ableton Live 12 Core Library & Factory Packs (local installation).
- **License**: Proprietary (Ableton EULA). **Do not redistribute** preset parameter values.

### 2. Synth1 (VST2 x64)
- **Synth Binary**: `Synth1V113beta3.zip` — `https://daichilab.sakura.ne.jp/softsynth/Synth1V113beta3.zip` (Freeware by Ichiro Toda, installed to `C:\Vst\Synth1\Synth1 VST64.dll`).
- **Pack 1 — Archive.org 25,000 Presets (`synth1_202202`)**: `https://archive.org/details/synth1_202202` (file: `synth1_202202_zipbank.zip`). Mixed community freeware banks; no unified redistribution license.
- **Pack 2 — Archive.org `synth1presets`**: `https://archive.org/details/synth1presets` (file: `synth1presets.zip`). Mixed community freeware banks; no unified redistribution license.
- **Pack 3 — OpenSynth1 Factory Soundbank**: `https://github.com/letsdig/OpenSynth1` (archive: `OpenSynth1-Factory-Soundbank.tar.gz`). Open-source community repository.
- **Pack 4 — Aveline's Dungeon Synth Bank**: Archive.org `avelines-synth1-dungeon-synth-bank` (32 presets). Free community bank; no explicit redistribution license file.
- **Pack 5 — Eyezer Free Hardstyle Presets**: Archive.org `deekay` / `Eyezer Free Hardstyle Presets For Synth1.zip` (47 presets). Free community bank; no explicit redistribution license file.

### 3. Dexed (v1.1.1, VST3 / CLAP / Standalone)
- **Synth Binary**: `https://github.com/asb2m10/dexed/releases/tag/v1.1.1` (`Dexed-1.1.1-win.zip`, **GPL-3.0**, installed to `C:\Vst\Dexed\`).
- **Pack 1 — Aquanode Soundscapes (Dexed section)**: `https://github.com/aquanodemusic/aquanode-soundscapes` — **CC0-1.0 Universal** (12 `.syx` banks = 384 voices, explicitly public domain).
- **Pack 2 — Dexed Cart 1.0 (BlackWinny All-The-Web)**:
  - Archive.org mirror: `https://archive.org/details/3221-dexed-cart-1.0` (`3221-Dexed_cart_1.0.zip`, 3,837 `.syx` files).
  - GitHub mirror: `https://github.com/visualizersdotnl/Yamaha-DX7-patch-library` (3,874 `.syx` files, repo includes `CC0-1.0` `LICENSE`, curated by Jacques Prestreau / BlackWinny 2015-01-04).
  - **Provenance Warning**: Archive contains historical folders attributed to commercial 1980s/90s makers (`Original Yamaha`, `Bo Tomlyn`, `Kid Nepro`, `Patchman Music`, `Easy Sounds`, `GreyMatter`, `Sound Source Unlimited`, `LiveWire`, etc.). Do NOT treat the entire 30,869-voice bundle as clean CC0 for commercial/public redistribution of parameter dumps.

### 4. Surge XT (v1.4.0, VST3 / CLAP / Standalone / CLI)
- **Synth Binary + Bundled Library**: `https://github.com/surge-synthesizer/surge/releases/tag/v1.4.0` (`surge-xt-win64-1.4.0-portable-install.zip`, **GPL-3.0**, installed to `C:\Vst\Surge Synth Team\`).
  - Includes **3,563 `.fxp` patches** (`641` `patches_factory` + `2,922` `patches_3rdparty`), licensed **CC0-1.0 / GPL-3.0** by the Surge Synth Team & contributors.
- **Pack 1 — ironcross32 Surge XT Patches**: `https://github.com/ironcross32/Surge-XT-Patches` — **CC0-1.0 Universal** (201 `.fxp` patches).
- **Pack 2 — Antoine Géhin Surge XT Presets**: `https://github.com/antoinegehinstudios/agehin-preset-surgeXT` — **GPL-3.0** (3 `.fxp` patches).

### 5. Vital (VST3 / Standalone)
- **Synth Binary**: Official Windows installer (`VitalInstaller.exe`) is available free at `https://vital.audio/` (**requires free user account login**). Source code is **GPL-3.0** at `https://github.com/mtytel/vital`, but official factory presets & wavetables are **proprietary and cannot be redistributed**.
- **Pack 1 — Aquanode Soundscapes (Vital section)**: `https://github.com/aquanodemusic/aquanode-soundscapes` — **CC0-1.0 Universal** (451 `.vital` presets).
- **Pack 2 — AbstractionMage Vital Presets**: `https://github.com/abstractionmage/Vital-Presets` — **CC0-1.0 Universal** (8 `.vital` presets).
- **Pack 3 — christ-offer Vitalium Presets**: `https://github.com/christ-offer/vitalium-presets` — **CC0-1.0 Universal** (3 `.vital` presets).
- **Pack 4 — nahush2321 Vitalium Presets**: `https://github.com/nahush2321/Vitalium-presets` — **GPL-3.0** (229 `.vital` presets + original wavetables/LFOs).
- **Pack 5 — qub1t Vital Presets (`jpriebe`)**: `https://github.com/jpriebe/qub1t-vital-presets` — **No explicit LICENSE file** (195 `.vital` + 3 `.vitalbank`). Contact author before redistributing.
- **Pack 6 — Miserlou VitalPresets**: `https://github.com/Miserlou/VitalPresets` — **No explicit LICENSE file** (2,461 `.vital` presets; README notes some are tweaks of other free packs). Do not redistribute parameter dumps without clearance.

### 6. UJAM Instruments (Local Commercial / Proprietary)
- **Instruments Mapped (6 unlocked VST2 plugins, 1,493 presets total)**: `SE-BRAAASS` (271), `SE-STRIIIINGS` (413), `VB-DANDY` (100), `VB-MELLOW` (160), `VG-AMBER2` (268), `VG-SPARKLE2` (281) installed locally in `C:\Vst\UJAM\` with factory presets in `C:\ProgramData\UJAM\`.
- **Skipped (UJAM v4 container plugins)**: `USYNTH` (`2080`, `CORE`, `DELUXE`) and `Virtual Pianist` (`VIBE`, `VOGUE`) threw `Error: Version 4 not supported` inside UJAM's own v4 authorization service when loaded headlessly; intentionally left unmapped without bypassing authorization.
- **License**: Commercial / Proprietary (UJAM EULA). Neither `.fxb` chunks nor `UJAM_*_tonemap.json` files are committed to git or redistributed; users with legally licensed UJAM instruments generate their own local maps via `build_ujam_tonemaps.py`.

---

## Recommended Strategy for a Public Free Release

1. **Ship pre-built full banks ONLY for cleanly open-licensed packs**:
   - **Surge XT** (`3,764` CC0-1.0 patches + `3` GPL-3.0 patches) — huge, rich, modern, 100% legally clean!
   - **Dexed Aquanode** (`384` CC0-1.0 voices) — 100% clean starter pack!
   - **Vital Open Community Pack** (`462` CC0-1.0 + `229` GPL-3.0 = `691` patches) — 100% clean starter pack!
2. **For massive legacy/mixed packs (Synth1 17k, DX7 BlackWinny 30k, Vital community packs)**:
   - Ship either a **1-click local analyzer** built into the plugin/app (which scans any folder/cartridge the user points it at in seconds–minutes), OR **coordinate-only index maps** keyed by preset content SHA-256 so the plugin automatically attaches coordinates when the user drops in their own downloaded banks.
3. **Reference tooling credited**:
   - JUCE `VC2!` VST3 state-wrapping technique inspired by `hyu-man/headless-presets` (**MIT License**, `https://github.com/hyu-man/headless-presets`).
