# Desktop Composing Tools

Companion scripts, presets, and `AbletonMCP` Remote Script extensions built alongside the Max for Live devices in this repo.

## Layout & Install Locations

- `remote-scripts/AbletonMCP/preset_swapper.py` & `ujam_win32_helper.py`
  - Install to `User Library/Remote Scripts/AbletonMCP/`.
  - Hooked from `AbletonMCP/__init__.py` via `importlib.reload`:
    ```python
    import importlib
    from . import preset_swapper as _ps_mod
    _ps_mod = importlib.reload(_ps_mod)
    self._preset_swapper = _ps_mod.PresetSwapper(self)
    ```
    and torn down via `self._preset_swapper.disconnect()`.
  - Watches `control/T8` (`Input`) and adapts automatically to the selected MIDI track:
    1. **In-Place Synth Bank** (`<5 ms`): writes parameters directly to native synths (`Operator`, `Drift`, `LoungeLizard`, `UltraAnalog`, `InstrumentMeld`, `StringStudio`) using JSON banks from `presets/InPlace/`.
    2. **UJAM `SE-BRAAASS` / `SE-STRIIIINGS` Stepper**: auto-opens via Live's wrench icon if closed, clears `GWLP_HWNDPARENT` so the plugin sits behind Live, and invisibly clicks `<` / `>` via `ujam_win32_helper.py` (needed because Live's embedded Python omits `ctypes`).
    3. **Browser `.adv`/`.adg` Fallback**: swaps single-device presets from `User Library/Presets/Instruments/Desktop Composing/`.
- `presets/InPlace/*.json`
  - Install to `User Library/Presets/Instruments/Desktop Composing/InPlace/`.
  - Includes captured parameter banks for 6 Ableton native synths plus `ujam_ui_coords.json`.
- `scripts/`
  - `make_molecular_lcd.py` — patches a local copy of `MOLECULAR 1.1.amxd` into `MOLECULAR 1.1 (LCD).amxd` (replaces the OpenGL `jit.pwindow` visualizer with a 2D `lcd` + JS to eliminate the 4 s first-click UI freeze).
  - `capture_synth_bank.py` — captures native synth `.adv` presets into `InPlace/<ClassName>.json` via `AbletonMCP`.
  - `test_3way.py` — automated unit test suite for `dial-follower.js` (30 checks covering leftmost-off M3/T1/T2, reversed M2, and 3-way routing).
