"""Comprehensive unit test suite for ID75_Controller Ableton Live Control Surface."""
import sys
import types

# --- Mock Live & _Framework modules ---
live_mod = types.ModuleType("Live")

class MockMidiMap:
    forwarded = []
    @staticmethod
    def forward_midi_cc(script_h, map_h, ch, cc):
        MockMidiMap.forwarded.append((ch, cc))

_next_note_id = 1

class MockNoteSpec:
    def __init__(self, pitch, start_time, duration, velocity=100.0, mute=False, probability=1.0, velocity_deviation=0.0):
        global _next_note_id
        self.note_id = _next_note_id
        _next_note_id += 1
        self.pitch = pitch
        self.start_time = float(start_time)
        self.duration = float(duration)
        self.velocity = float(velocity)
        self.mute = bool(mute)
        self.probability = float(probability)
        self.velocity_deviation = float(velocity_deviation)

class MockClipNamespace:
    MidiNoteSpecification = MockNoteSpec

class MockSongNamespace:
    @staticmethod
    def get_all_scales_ordered():
        return [
            ("Major", (0, 2, 4, 5, 7, 9, 11)),
            ("Minor", (0, 2, 3, 5, 7, 8, 10)),
            ("Dorian", (0, 2, 3, 5, 7, 9, 10)),
            ("Phrygian", (0, 1, 3, 5, 7, 8, 10)),
            ("Lydian", (0, 2, 4, 6, 7, 9, 11)),
            ("Mixolydian", (0, 2, 4, 5, 7, 9, 10)),
            ("Locrian", (0, 1, 3, 5, 6, 8, 10)),
            ("Harmonic Minor", (0, 2, 3, 5, 7, 8, 11)),
            ("Melodic Minor", (0, 2, 3, 5, 7, 9, 11)),
            ("Major Pentatonic", (0, 2, 4, 7, 9)),
            ("Minor Pentatonic", (0, 3, 5, 7, 10)),
            ("Blues", (0, 3, 5, 6, 7, 10)),
        ]

live_mod.MidiMap = MockMidiMap
live_mod.Clip = MockClipNamespace
live_mod.Song = MockSongNamespace
sys.modules["Live"] = live_mod

fw_pkg = types.ModuleType("_Framework")
fw_cs = types.ModuleType("_Framework.ControlSurface")
fw_caps = types.ModuleType("_Framework.Capabilities")

class _Guard:
    def __enter__(self): return self
    def __exit__(self, *a): return False

class MockControlSurface:
    def __init__(self, c_instance):
        self._c_instance = c_instance
        self.sent_midi = []
        self.logs = []
        self.scheduled = []
    def song(self): return self._c_instance._song
    def component_guard(self): return _Guard()
    def _send_midi(self, msg): self.sent_midi.append(msg)
    def log_message(self, m): self.logs.append(m)
    def build_midi_map(self, h): pass
    def schedule_message(self, ticks, cb): self.scheduled.append((ticks, cb))
    def disconnect(self): pass

fw_cs.ControlSurface = MockControlSurface
fw_caps.CONTROLLER_ID_KEY = "controller_id"
fw_caps.PORTS_KEY = "ports"
fw_caps.NOTES_CC = "notes_cc"
fw_caps.SCRIPT = "script"
fw_caps.controller_id = lambda **kw: kw
fw_caps.inport = lambda **kw: ("in", kw)
fw_caps.outport = lambda **kw: ("out", kw)

sys.modules["_Framework"] = fw_pkg
sys.modules["_Framework.ControlSurface"] = fw_cs
sys.modules["_Framework.Capabilities"] = fw_caps

# --- Mock Ableton Song / Track / Device / DrumRack / Clip ---
class ListenerSet:
    def __init__(self): self.cbs = []
    def add(self, cb): self.cbs.append(cb)
    def remove(self, cb): self.cbs.remove(cb)
    def has(self, cb): return cb in self.cbs
    def fire(self):
        for cb in list(self.cbs): cb()

class MockParam:
    def __init__(self, name, mn=0.0, mx=1.0, val=0.0, quantized=False):
        self.name = name
        self.min = mn
        self.max = mx
        self._value = val
        self.is_enabled = True
        self.is_quantized = quantized
        self._val_l = ListenerSet()
    @property
    def value(self): return self._value
    @value.setter
    def value(self, v):
        if abs(float(v) - float(self._value)) > 1e-6:
            self._value = float(v)
            self._val_l.fire()
    def value_has_listener(self, cb): return self._val_l.has(cb)
    def add_value_listener(self, cb): self._val_l.add(cb)
    def remove_value_listener(self, cb): self._val_l.remove(cb)

class MockClip:
    def __init__(self, parent, length=8.0, color=0x00FF80):
        self.canonical_parent = parent
        self.is_midi_clip = True
        self.looping = True
        self._loop_start = 0.0
        self._loop_end = length
        self.end_marker = length
        self._color = color
        self.is_playing = False
        self.playing_position = 0.0
        self.notes = []
        self._notes_l = ListenerSet()
        self._pos_l = ListenerSet()
        self._stat_l = ListenerSet()
        self._le_l = ListenerSet()
        self._ls_l = ListenerSet()
        self._col_l = ListenerSet()
    @property
    def loop_start(self): return self._loop_start
    @loop_start.setter
    def loop_start(self, v):
        self._loop_start = float(v)
        self._ls_l.fire()
    @property
    def loop_end(self): return self._loop_end
    @loop_end.setter
    def loop_end(self, v):
        self._loop_end = float(v)
        self._le_l.fire()
    @property
    def color(self): return self._color
    @color.setter
    def color(self, v):
        self._color = int(v)
        self._col_l.fire()
    def notes_has_listener(self, cb): return self._notes_l.has(cb)
    def add_notes_listener(self, cb): self._notes_l.add(cb)
    def remove_notes_listener(self, cb): self._notes_l.remove(cb)
    def playing_position_has_listener(self, cb): return self._pos_l.has(cb)
    def add_playing_position_listener(self, cb): self._pos_l.add(cb)
    def remove_playing_position_listener(self, cb): self._pos_l.remove(cb)
    def playing_status_has_listener(self, cb): return self._stat_l.has(cb)
    def add_playing_status_listener(self, cb): self._stat_l.add(cb)
    def remove_playing_status_listener(self, cb): self._stat_l.remove(cb)
    def loop_end_has_listener(self, cb): return self._le_l.has(cb)
    def add_loop_end_listener(self, cb): self._le_l.add(cb)
    def remove_loop_end_listener(self, cb): self._le_l.remove(cb)
    def loop_start_has_listener(self, cb): return self._ls_l.has(cb)
    def add_loop_start_listener(self, cb): self._ls_l.add(cb)
    def remove_loop_start_listener(self, cb): self._ls_l.remove(cb)
    def color_has_listener(self, cb): return self._col_l.has(cb)
    def add_color_listener(self, cb): self._col_l.add(cb)
    def remove_color_listener(self, cb): self._col_l.remove(cb)

    def get_notes_extended(self, from_pitch, pitch_span, from_time, time_span):
        return [n for n in self.notes if from_pitch <= n.pitch < from_pitch + pitch_span
                and from_time <= n.start_time < from_time + time_span]
    def add_new_notes(self, specs):
        self.notes.extend(specs)
        self._notes_l.fire()
    def apply_note_modifications(self, modified):
        # Notes are modified in place in this mock; fire listener like Live 12
        self._notes_l.fire()
    def remove_notes_by_id(self, ids):
        id_set = set(ids)
        self.notes = [n for n in self.notes if n.note_id not in id_set]
        self._notes_l.fire()
    def remove_notes_extended(self, from_pitch, pitch_span, from_time, time_span):
        self.notes = [n for n in self.notes if not (from_pitch <= n.pitch < from_pitch + pitch_span
                      and from_time <= n.start_time < from_time + time_span)]
        self._notes_l.fire()

class MockClipSlot:
    def __init__(self, track, idx=0):
        self.canonical_parent = track
        self.idx = idx
        self.clip = None
        self.fired = False
        self.is_triggered = False
        self.will_record_on_start = False
        self._hc_l = ListenerSet()
        self._ps_l = ListenerSet()
    @property
    def has_clip(self): return self.clip is not None
    def create_clip(self, length):
        colors = (0xFF3030, 0x30FF60, 0x3080FF, 0xFFCC00)
        self.clip = MockClip(self, length, color=colors[self.idx % len(colors)])
        self._hc_l.fire()
    def fire(self):
        self.fired = True
        self.canonical_parent.playing_slot_index = self.idx
        if self.clip is not None:
            self.clip.is_playing = True
            self.clip._stat_l.fire()
        self._ps_l.fire()
    def has_clip_has_listener(self, cb): return self._hc_l.has(cb)
    def add_has_clip_listener(self, cb): self._hc_l.add(cb)
    def remove_has_clip_listener(self, cb): self._hc_l.remove(cb)
    def playing_status_has_listener(self, cb): return self._ps_l.has(cb)
    def add_playing_status_listener(self, cb): self._ps_l.add(cb)
    def remove_playing_status_listener(self, cb): self._ps_l.remove(cb)

class MockScene:
    def __init__(self, idx, color=0xFF8800):
        self.idx = idx
        self.color = color
        self.fired = False
        self._col_l = ListenerSet()
    def fire(self): self.fired = True
    def color_has_listener(self, cb): return self._col_l.has(cb)
    def add_color_listener(self, cb): self._col_l.add(cb)
    def remove_color_listener(self, cb): self._col_l.remove(cb)

class MockDrumChain:
    def __init__(self, vol=0.85, devices=None):
        self.mixer_device = types.SimpleNamespace(volume=MockParam("Volume", 0.0, 1.0, vol))
        self.devices = devices or []

class MockDrumPad:
    def __init__(self, note, chains=None):
        self.note = note
        self.chains = chains or []

class MockDevice:
    def __init__(self, name, class_name, class_display_name="", is_drum=False, pad_chains=None, parameters=None):
        self.name = name
        self.class_name = class_name
        self.class_display_name = class_display_name or name
        self.can_have_chains = is_drum
        self.can_have_drum_pads = is_drum
        self.chains = []
        self.parameters = parameters or []
        self._chains_l = ListenerSet()
        self._pad_l = ListenerSet()
        if is_drum:
            pad_chains = pad_chains or {}
            self.drum_pads = [MockDrumPad(i, pad_chains.get(i, [])) for i in range(128)]
            self.view = types.SimpleNamespace(
                drum_pads_scroll_position=9,
                selected_drum_pad=None,
                selected_drum_pad_has_listener=self._pad_l.has,
                add_selected_drum_pad_listener=self._pad_l.add,
                remove_selected_drum_pad_listener=self._pad_l.remove,
            )
    def chains_has_listener(self, cb): return self._chains_l.has(cb)
    def add_chains_listener(self, cb): self._chains_l.add(cb)
    def remove_chains_listener(self, cb): self._chains_l.remove(cb)

class MockTrack:
    def __init__(self, name, midi=True, devices=None, color=0x30A0FF, num_slots=6):
        self.name = name
        self.has_midi_input = midi
        self.can_be_armed = midi
        self.devices = devices or []
        self.clip_slots = [MockClipSlot(self, i) for i in range(num_slots)]
        self._playing_slot_index = -1
        self._mute = False
        self._solo = False
        self._arm = False
        self._color = color
        self.stopped_all = False
        self._dev_l = ListenerSet()
        self._play_l = ListenerSet()
        self._mute_l = ListenerSet()
        self._solo_l = ListenerSet()
        self._arm_l = ListenerSet()
        self._col_l = ListenerSet()
    @property
    def playing_slot_index(self): return self._playing_slot_index
    @playing_slot_index.setter
    def playing_slot_index(self, v):
        self._playing_slot_index = v
        self._play_l.fire()
    @property
    def mute(self): return self._mute
    @mute.setter
    def mute(self, v):
        self._mute = bool(v)
        self._mute_l.fire()
    @property
    def solo(self): return self._solo
    @solo.setter
    def solo(self, v):
        self._solo = bool(v)
        self._solo_l.fire()
    @property
    def arm(self): return self._arm
    @arm.setter
    def arm(self, v):
        self._arm = bool(v)
        self._arm_l.fire()
    @property
    def color(self): return self._color
    @color.setter
    def color(self, v):
        self._color = int(v)
        self._col_l.fire()
    def stop_all_clips(self):
        self.stopped_all = True
        self.playing_slot_index = -1
    def devices_has_listener(self, cb): return self._dev_l.has(cb)
    def add_devices_listener(self, cb): self._dev_l.add(cb)
    def remove_devices_listener(self, cb): self._dev_l.remove(cb)
    def playing_slot_index_has_listener(self, cb): return self._play_l.has(cb)
    def add_playing_slot_index_listener(self, cb): self._play_l.add(cb)
    def remove_playing_slot_index_listener(self, cb): self._play_l.remove(cb)
    def mute_has_listener(self, cb): return self._mute_l.has(cb)
    def add_mute_listener(self, cb): self._mute_l.add(cb)
    def remove_mute_listener(self, cb): self._mute_l.remove(cb)
    def solo_has_listener(self, cb): return self._solo_l.has(cb)
    def add_solo_listener(self, cb): self._solo_l.add(cb)
    def remove_solo_listener(self, cb): self._solo_l.remove(cb)
    def arm_has_listener(self, cb): return self._arm_l.has(cb)
    def add_arm_listener(self, cb): self._arm_l.add(cb)
    def remove_arm_listener(self, cb): self._arm_l.remove(cb)
    def color_has_listener(self, cb): return self._col_l.has(cb)
    def add_color_listener(self, cb): self._col_l.add(cb)
    def remove_color_listener(self, cb): self._col_l.remove(cb)

class MockSong:
    def __init__(self, tracks):
        self.tracks = tracks
        self.visible_tracks = tracks
        self.master_track = MockTrack("Master", midi=False, num_slots=0)
        self.scenes = [MockScene(i, color=(0xFF4040 if i % 2 == 0 else 0x40FF80)) for i in range(6)]
        self._is_playing = False
        self._session_record = False
        self.stopped_all = False
        self._root_note = 2  # D
        self._scale_name = "Major"
        self.scale_intervals = None
        self._play_l = ListenerSet()
        self._rec_l = ListenerSet()
        self._scenes_l = ListenerSet()
        self._tracks_l = ListenerSet()
        self._root_l = ListenerSet()
        self._scale_name_l = ListenerSet()
        self._scale_int_l = ListenerSet()
        self._tr_l = ListenerSet()
        self._dc_l = ListenerSet()
        self._sc_l = ListenerSet()
        self.view = types.SimpleNamespace(
            selected_track=tracks[0],
            detail_clip=None,
            selected_scene=self.scenes[0],
            selected_track_has_listener=self._tr_l.has,
            add_selected_track_listener=self._tr_l.add,
            remove_selected_track_listener=self._tr_l.remove,
            detail_clip_has_listener=self._dc_l.has,
            add_detail_clip_listener=self._dc_l.add,
            remove_detail_clip_listener=self._dc_l.remove,
            selected_scene_has_listener=self._sc_l.has,
            add_selected_scene_listener=self._sc_l.add,
            remove_selected_scene_listener=self._sc_l.remove,
        )
    @property
    def is_playing(self): return self._is_playing
    @is_playing.setter
    def is_playing(self, v):
        self._is_playing = bool(v)
        self._play_l.fire()
    @property
    def session_record(self): return self._session_record
    @session_record.setter
    def session_record(self, v):
        self._session_record = bool(v)
        self._rec_l.fire()
    def stop_all_clips(self): self.stopped_all = True
    @property
    def root_note(self): return self._root_note
    @root_note.setter
    def root_note(self, v):
        if v != self._root_note:
            self._root_note = v
            self._root_l.fire()
    @property
    def scale_name(self): return self._scale_name
    @scale_name.setter
    def scale_name(self, v):
        if v != self._scale_name:
            self._scale_name = v
            self._scale_name_l.fire()
    def is_playing_has_listener(self, cb): return self._play_l.has(cb)
    def add_is_playing_listener(self, cb): self._play_l.add(cb)
    def remove_is_playing_listener(self, cb): self._play_l.remove(cb)
    def session_record_has_listener(self, cb): return self._rec_l.has(cb)
    def add_session_record_listener(self, cb): self._rec_l.add(cb)
    def remove_session_record_listener(self, cb): self._rec_l.remove(cb)
    def scenes_has_listener(self, cb): return self._scenes_l.has(cb)
    def add_scenes_listener(self, cb): self._scenes_l.add(cb)
    def remove_scenes_listener(self, cb): self._scenes_l.remove(cb)
    def tracks_has_listener(self, cb): return self._tracks_l.has(cb)
    def add_tracks_listener(self, cb): self._tracks_l.add(cb)
    def remove_tracks_listener(self, cb): self._tracks_l.remove(cb)
    def root_note_has_listener(self, cb): return self._root_l.has(cb)
    def add_root_note_listener(self, cb): self._root_l.add(cb)
    def remove_root_note_listener(self, cb): self._root_l.remove(cb)
    def scale_name_has_listener(self, cb): return self._scale_name_l.has(cb)
    def add_scale_name_listener(self, cb): self._scale_name_l.add(cb)
    def remove_scale_name_listener(self, cb): self._scale_name_l.remove(cb)
    def scale_intervals_has_listener(self, cb): return self._scale_int_l.has(cb)
    def add_scale_intervals_listener(self, cb): self._scale_int_l.add(cb)
    def remove_scale_intervals_listener(self, cb): self._scale_int_l.remove(cb)

sys.path.insert(0, r"C:\Users\gubernetic\Documents\Ableton\User Library\Remote Scripts")
import ID75_Controller

# Stateful mock TN Drum Cell with 6 layers mirroring Active Layer, Layer Enabled, Layers Mask, Grid Cell, Variation
class MockDrumCellDevice(MockDevice):
    def __init__(self):
        self._layers = [{"enabled": i == 0, "cell": 12, "var": 0} for i in range(6)]
        self._active = 0
        self.p_layer   = MockParam("Active Layer", 0.0, 5.0, 0.0, True)
        self.p_enabled = MockParam("Layer Enabled", 0.0, 1.0, 1.0, True)
        self.p_mask    = MockParam("Layers Mask", 0.0, 63.0, 1.0, True)
        self.p_cell    = MockParam("Grid Cell", 0.0, 24.0, 12.0, True)
        self.p_var     = MockParam("Variation", 0.0, 127.0, 0.0, True)
        super().__init__("TN Drum Cell", "PluginDevice",
                         parameters=[self.p_layer, self.p_enabled, self.p_mask, self.p_cell, self.p_var])
        self.p_layer.add_value_listener(self._on_layer)
        self.p_enabled.add_value_listener(self._on_enabled)
        self.p_cell.add_value_listener(self._on_cell)
        self.p_var.add_value_listener(self._on_var)
    def _sync_mask(self):
        m = sum((1 << i) for i, l in enumerate(self._layers) if l["enabled"])
        self.p_mask._value = float(m)
    def _on_layer(self):
        self._active = int(round(self.p_layer.value))
        l = self._layers[self._active]
        self.p_enabled._value = 1.0 if l["enabled"] else 0.0
        self.p_cell._value = float(l["cell"])
        self.p_var._value = float(l["var"])
    def _on_enabled(self):
        en = self.p_enabled.value >= 0.5
        self._layers[self._active]["enabled"] = en
        if not en:
            self._layers[self._active]["cell"] = 12
            self._layers[self._active]["var"] = 0
        self._sync_mask()
    def _on_cell(self):
        self._layers[self._active]["cell"] = int(round(self.p_cell.value))
        self._layers[self._active]["enabled"] = True
        self.p_enabled._value = 1.0
        self._sync_mask()
    def _on_var(self):
        self._layers[self._active]["var"] = int(round(self.p_var.value))
        self._layers[self._active]["enabled"] = True
        self.p_enabled._value = 1.0
        self._sync_mask()

dc_dev = MockDrumCellDevice()
p_dc_cell = dc_dev.p_cell
p_dc_var  = dc_dev.p_var
p_smp_sel = MockParam("Sample Selector", 0.0, 127.0, 15.0, True)  # slot 3, var 0

chain_pad0 = MockDrumChain(0.85, [dc_dev])
chain_pad1 = MockDrumChain(0.73, [MockDevice("Sampler", "MultiSampler", parameters=[p_smp_sel])])
chain_pad2 = MockDrumChain(0.62, [])
chain_pad7 = MockDrumChain(0.85, [])
chain_pad8 = MockDrumChain(0.79, [])   # Bank 1, Pad 0 -> MIDI 44 (G#1)
chain_pad9 = MockDrumChain(0.85, [])   # Bank 1, Pad 1 -> MIDI 45 (A1)

p_se_key = MockParam("Key", 0.0, 1.0, 0.0, False)
p_se_latch = MockParam("Latch", 0.0, 1.0, 0.0, False)
p_se_speed = MockParam("Speed", 0.0, 1.0, 0.5, False)

t_normal   = MockTrack("Operator", True, [MockDevice("Operator", "Operator")])
t_ujam_vst = MockTrack("UJAM Native", True, [MockDevice("SE-BRAAASS", "PluginDevice", parameters=[p_se_key, p_se_latch, p_se_speed])])
t_drum     = MockTrack("Drums", True, [MockDevice("Drum Rack", "DrumGroupDevice", is_drum=True,
                        pad_chains={36: [chain_pad0], 37: [chain_pad1], 38: [chain_pad2], 43: [chain_pad7],
                                    44: [chain_pad8], 45: [chain_pad9]})])

extra_tracks = [MockTrack(f"Extra{i}", True) for i in range(11)]
song = MockSong([t_normal, t_ujam_vst, t_drum] + extra_tracks)
highlights = []
c_inst = types.SimpleNamespace(
    _song=song,
    handle=lambda: 1234,
    set_session_highlight=lambda t, s, w, h, inc: highlights.append((t, s, w, h, inc)),
)
ctrl = ID75_Controller.create_instance(c_inst)

# 1. Verify CC 79..119 forwarding on Ch 16 + CC 80..81 on Ch 1
ctrl.build_midi_map(999)
for cc in range(79, 120):
    assert (15, cc) in MockMidiMap.forwarded, f"Ch 16 CC {cc} not forwarded!"
assert (0, 80) in MockMidiMap.forwarded and (0, 81) in MockMidiMap.forwarded
print("PASS 1: Ch 16 CC 79..119 & Ch 1 CC 80..81 forwarding verified")

# 2. Switch to Drum Rack -> verify Mode 2, Loaded Pads, Pad 0 Vol (CC 98=5), Layers (CC 92=127, 93..95=0), Sample Slot (CC 96=12, CC 97=0)
ctrl.sent_midi.clear()
song.view.selected_track = t_drum
song._tr_l.fire()
assert (0xBF, 102, 2) in ctrl.sent_midi
assert (0xBF, 106, 0b0000111) in ctrl.sent_midi and (0xBF, 107, 1) in ctrl.sent_midi
assert (0xBF, 98, 5) in ctrl.sent_midi, f"Expected Pad 0 vol CC 98=5, got {ctrl.sent_midi}"
assert (0xBF, 92, 127) in ctrl.sent_midi and (0xBF, 93, 0) in ctrl.sent_midi and (0xBF, 94, 0) in ctrl.sent_midi and (0xBF, 95, 0) in ctrl.sent_midi
assert (0xBF, 96, 12) in ctrl.sent_midi and (0xBF, 97, 0) in ctrl.sent_midi
print("PASS 2: Drum Rack init syncs CC 102=2, CC 106/107, Pad Vol CC 98=5, Layers CC 92..95, Sample Slot CC 96/97")

# 3. Pad Volume CC 98 bidirectional (no echo on inbound, syncs on mouse change!)
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 98, 2))  # 0.62 (-12 dB)
assert abs(chain_pad0.mixer_device.volume.value - 0.62) < 1e-4
assert ctrl.sent_midi == [], f"Unexpected echo on CC 98: {ctrl.sent_midi}"
chain_pad0.mixer_device.volume.value = 0.92  # mouse drag -> CC 98 = 6
assert (0xBF, 98, 6) in ctrl.sent_midi
print("PASS 3: Pad Volume CC 98 bidirectional (0..6 table, zero echo loop)")

# 4. 5x5 Sample Selector CC 96 & CC 97 on TN Drum Cell (Pad 0) and Sampler 128s (Pad 1)
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 96, 7))  # Jump to slot 7 -> var 0 -> color 0
assert int(p_dc_cell.value) == 7 and int(p_dc_var.value) == 0
assert (0xBF, 96, 7) in ctrl.sent_midi and (0xBF, 97, 0) in ctrl.sent_midi
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 96, 7))  # Press slot 7 again -> var 1 -> distinct rainbow hue (1 + 47 = 48)
assert int(p_dc_cell.value) == 7 and int(p_dc_var.value) == 1
assert (0xBF, 96, 7) in ctrl.sent_midi and (0xBF, 97, 48) in ctrl.sent_midi
# Switch to Pad 1 (Sampler 128s: currently sel=15 -> slot 3, var 0)
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 103, 1))
assert (0xBF, 98, 3) in ctrl.sent_midi  # 0.73 -> idx 3
assert (0xBF, 96, 3) in ctrl.sent_midi and (0xBF, 97, 0) in ctrl.sent_midi
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 96, 3))  # Press slot 3 again -> sel=16 (sub_var 1)
assert int(p_smp_sel.value) == 16 and (0xBF, 97, 48) in ctrl.sent_midi
print("PASS 4: 5x5 Sample Selector CC 96/97 works on TN Drum Cell & Sampler 128s + pad switch resync")

# 4b. 2x2 Drum Layering CC 92..95 (Hold, Assign, Cycle, Release, Triple-tap Clear L1 & Reset Main L0)
ctrl.receive_midi((0xBF, 103, 0))  # Pad 0 (TN Drum Cell: Layer 0 is slot 7, var 1; Layer 1 empty)
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 93, 127))  # Hold Layer 1 -> currently empty -> echoes CC 96=127, CC 97=0
assert (0xBF, 96, 127) in ctrl.sent_midi and (0xBF, 97, 0) in ctrl.sent_midi
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 96, 5))    # Pick slot 5 for Layer 1 -> activates Layer 1 & lights CC 93=127!
assert dc_dev._layers[1]["enabled"] and dc_dev._layers[1]["cell"] == 5 and dc_dev._layers[1]["var"] == 0
assert (0xBF, 96, 5) in ctrl.sent_midi and (0xBF, 97, 0) in ctrl.sent_midi and (0xBF, 93, 127) in ctrl.sent_midi
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 96, 5))    # Tap slot 5 again while holding Layer 1 -> var 1 -> color 48!
assert dc_dev._layers[1]["var"] == 1 and (0xBF, 97, 48) in ctrl.sent_midi and (0xBF, 93, 127) in ctrl.sent_midi
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 93, 0))    # Release Layer 1 -> returns to Layer 0 (slot 7, var 1 -> color 48)!
assert (0xBF, 96, 7) in ctrl.sent_midi and (0xBF, 97, 48) in ctrl.sent_midi
# Triple-tap clear Layer 1 (CC 93=64) -> clears Layer 1 & sends CC 93=0!
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 93, 64))
assert not dc_dev._layers[1]["enabled"] and (0xBF, 93, 0) in ctrl.sent_midi
# Triple-tap reset Main Layer 0 (CC 92=64) -> resets Main to default slot 12, var 0!
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 92, 64))
assert dc_dev._layers[0]["cell"] == 12 and dc_dev._layers[0]["var"] == 0
assert (0xBF, 92, 127) in ctrl.sent_midi and (0xBF, 96, 12) in ctrl.sent_midi and (0xBF, 97, 0) in ctrl.sent_midi
print("PASS 4b: 2x2 Drum Layers CC 92..95 (hold/assign/cycle/release/triple-tap clear & reset)")

# 5. Explicit Step ON (CC 108) & Step OFF (CC 109) with zero echo loop
ctrl.receive_midi((0xBF, 103, 0))  # Back to Pad 0
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 108, 0))  # Step 0 ON (creates 2-bar clip)
ctrl.receive_midi((0xBF, 108, 0))  # Repeat CC 108 -> must NOT delete!
ctrl.receive_midi((0xBF, 108, 4))  # Step 4 ON
ctrl.receive_midi((0xBF, 108, 8))  # Step 8 ON
assert ctrl.sent_midi == [], f"Unexpected echo on CC 108: {ctrl.sent_midi}"
clip = t_drum.clip_slots[0].clip
assert len(clip.notes) == 3

# 6. P-locks CC 115..119: Step 0 negative micro-timing wrap + Vel + Prob + VelDev
ctrl.receive_midi((0xBF, 115, 0))    # Target step 0
ctrl.receive_midi((0xBF, 116, 10))   # -0.090 beats -> wraps to 8.0 - 0.090 = 7.910!
ctrl.receive_midi((0xBF, 117, 6))    # Vel 127
ctrl.receive_midi((0xBF, 118, 2))    # Prob 0.50
ctrl.receive_midi((0xBF, 119, 4))    # VelDev 30
assert ctrl.sent_midi == [], "Unexpected echo on P-lock writes!"
n0 = clip.notes[0]
assert abs(n0.start_time - 7.910) < 1e-4, n0.start_time
assert abs(n0.velocity - 127.0) < 1e-4
assert abs(n0.probability - 0.50) < 1e-4
assert abs(n0.velocity_deviation - 30.0) < 1e-4

# Step 127 = ALL active steps on selected pad (set velocity idx 5 = 120 on all 3 notes!)
ctrl.receive_midi((0xBF, 115, 127))
ctrl.receive_midi((0xBF, 117, 5))
assert all(abs(n.velocity - 120.0) < 1e-4 for n in clip.notes)
print("PASS 5: Explicit CC 108 ON, Step 0 negative wrap (7.910), P-locks CC 115..119 & 127=all steps")

# 7. Outbound P-lock sync on Resync (CC 102=0) -> maps wrapped 7.910 back to step 0 timing=10!
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 102, 0))
assert (0xBF, 115, 0) in ctrl.sent_midi
assert (0xBF, 116, 10) in ctrl.sent_midi, f"Expected wrapped step 0 timing CC 116=10, got {ctrl.sent_midi}"
assert (0xBF, 117, 5) in ctrl.sent_midi
assert (0xBF, 118, 2) in ctrl.sent_midi
assert (0xBF, 119, 4) in ctrl.sent_midi

# 8. Explicit CC 109 OFF on micro-timed wrapped step 0 deletes it cleanly via nearest-16th match!
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 109, 0))
assert len(clip.notes) == 2
assert ctrl.sent_midi == []
print("PASS 6: Outbound P-lock sync + CC 109 removes wrapped micro-timed Step 0 cleanly")

# 9. CC 88 Bars (2 -> 1 -> 2 auto-duplicates bar 1 notes into bar 2 -> 4 -> 8)
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 88, 0))   # 2 -> 1 bar (4.0 beats)
assert clip.loop_end == 4.0 and (0xBF, 88, 1) in ctrl.sent_midi
# Clear any bar 2 notes, put a note at step 0 (0.0) in bar 1, then expand 1 -> 2 bars
clip.notes = [MockNoteSpec(36, 0.0, 0.25, 110.0, False, 0.80, 12.0)]
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 88, 127)) # 1 -> 2 bars (8.0 beats), duplicates beat 0.0 -> beat 4.0!
assert clip.loop_end == 8.0 and (0xBF, 88, 2) in ctrl.sent_midi
assert len(clip.notes) == 2 and any(abs(n.start_time - 4.0) < 1e-4 and abs(n.probability - 0.80) < 1e-4 for n in clip.notes)
ctrl.receive_midi((0xBF, 88, 127)) # 2 -> 4 bars
assert clip.loop_end == 16.0
ctrl.receive_midi((0xBF, 88, 127)) # 4 -> 8 bars
assert clip.loop_end == 32.0
print("PASS 7: CC 88 Drum Bars (1/2/4/8 stepping + bar-1->bar-2 P-lock duplication)")

# 10. CC 89 Active Clip Slot (next auto-creates & fires + RGB->Hue color; prev returns to slot 0)
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 89, 127)) # Slot 0 -> Slot 1 (auto-creates 8-bar clip & fires!)
assert t_drum.clip_slots[1].has_clip and t_drum.clip_slots[1].fired
assert t_drum.clip_slots[1].clip.loop_end == 32.0
cc89_vals = [v for (_, c, v) in ctrl.sent_midi if c == 89]
assert cc89_vals and 1 <= cc89_vals[-1] <= 127, f"Expected HSV hue 1..127 on CC 89, got {cc89_vals}"
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 89, 0))   # Back to Slot 0
assert ctrl._tracked_clip is t_drum.clip_slots[0].clip
print("PASS 8: CC 89 Active Clip Slot (auto-create, fire, RGB->Hue LED sync, prev/next)")

# 11. CC 90 16-Pad Bank Page (0=36..43, 1=44..51 + mouse click auto-bank switch!)
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 90, 1))   # Switch to Page 2 (pads 8..15 -> MIDI 44..51; 44 & 45 loaded -> CC 106 = 0b11 = 3)
assert (0xBF, 90, 1) in ctrl.sent_midi
assert (0xBF, 106, 0b0000011) in ctrl.sent_midi and (0xBF, 107, 0) in ctrl.sent_midi
assert (0xBF, 98, 4) in ctrl.sent_midi  # chain_pad8 vol 0.79 -> idx 4
ctrl.receive_midi((0xBF, 108, 0))  # Step 0 ON on Bank 1 Pad 0 -> writes MIDI pitch 44 (G#1)!
assert any(n.pitch == 44 for n in t_drum.clip_slots[0].clip.notes)
# Mouse-clicking Pad 36 (Bank 0, Pad 0) in Ableton UI switches bank back to 0!
ctrl.sent_midi.clear()
drum_dev = t_drum.devices[0]
drum_dev.view.selected_drum_pad = drum_dev.drum_pads[36]
drum_dev._pad_l.fire()
assert (0xBF, 90, 0) in ctrl.sent_midi and (0xBF, 103, 0) in ctrl.sent_midi
print("PASS 9: CC 90 16-Pad Bank Page (MIDI 44..51, loaded mask, vol, mouse auto-bank switch)")

# 12. CC 91 Step Resolution (1/16, 1/8, 1/32, 1/16T + proportional micro-timing + playhead)
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 91, 2))   # 1/32 (step_beats = 0.125)
assert (0xBF, 91, 2) in ctrl.sent_midi
t_drum.clip_slots[0].clip.notes.clear()
ctrl.receive_midi((0xBF, 108, 3))  # Step 3 at 1/32 -> 0.375 beats!
assert any(abs(n.start_time - 0.375) < 1e-5 and abs(n.duration - 0.125) < 1e-5 for n in t_drum.clip_slots[0].clip.notes)
# Proportional micro-timing at 1/32: CC 116 = 94 (+30/150 * 0.125 = +0.025 beats -> 0.400 beats!)
ctrl.receive_midi((0xBF, 115, 3))
ctrl.receive_midi((0xBF, 116, 94))
assert abs(t_drum.clip_slots[0].clip.notes[0].start_time - 0.400) < 1e-5
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 102, 0))  # Resync reads back exact CC 116 = 94!
assert (0xBF, 91, 2) in ctrl.sent_midi and (0xBF, 116, 94) in ctrl.sent_midi
# Test 1/16T (step_beats = 1/6)
ctrl.receive_midi((0xBF, 91, 3))
t_drum.clip_slots[0].clip.notes.clear()
ctrl.receive_midi((0xBF, 108, 3))  # Step 3 at 1/16T -> 0.500 beats!
assert abs(t_drum.clip_slots[0].clip.notes[0].start_time - 0.500) < 1e-5
print("PASS 10: CC 91 Step Resolution (1/16, 1/8, 1/32, 1/16T + proportional micro-timing round-trip)")

# 12b. 12x4 Clip Launching Mode (MODE_CLIP_LAUNCHER = 3, CC 79..87)
# Put a clip on Track 0 Slot 0 and mute Track 9 (bit 9 -> CC 87 hi bit 2 = 4)
t_normal.clip_slots[0].create_clip(8.0)
song.tracks[9].mute = True
song.tracks[1].solo = True
song.tracks[2].arm = True

ctrl.sent_midi.clear()
highlights.clear()
song.view.selected_track = song.master_track
song._tr_l.fire()
assert ctrl._current_mode == 3
assert (0xBF, 102, 3) in ctrl.sent_midi
assert highlights[-1] == (0, 0, 12, 4, False), highlights
assert (0xBF, 79, 0) in ctrl.sent_midi
assert (0xBF, 81, 127) in ctrl.sent_midi  # Bulk clear before full grid redraw
assert (0xBF, 80, 0) in ctrl.sent_midi and (0xBF, 81, 1) in ctrl.sent_midi  # Track 0 Slot 0 stopped clip
# Check track 9 mute bitmask (kind=0 -> hi = (0<<5)|(1<<2) = 4, lo = 0)
assert (0xBF, 86, 0) in ctrl.sent_midi and (0xBF, 87, 4) in ctrl.sent_midi
# Check track 1 solo bitmask (kind=1 -> hi = (1<<5) = 32, lo = 2)
assert (0xBF, 86, 2) in ctrl.sent_midi and (0xBF, 87, 32) in ctrl.sent_midi

# Inbound CC 80 (fire slot row=0, col=0) -> fires clip & live listener sends state=2 (playing)!
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 80, 0))
assert t_normal.clip_slots[0].fired
assert (0xBF, 80, 0) in ctrl.sent_midi and (0xBF, 81, 2) in ctrl.sent_midi

# Inbound CC 83 (fire scene 2)
ctrl.receive_midi((0xBF, 83, 2))
assert song.scenes[2].fired

# Inbound CC 84: Stop(0), Mute(12+1=13), Solo(24+2=26), Arm(36+0=36)
ctrl.receive_midi((0xBF, 84, 0))   # Stop Track 0
assert t_normal.stopped_all
ctrl.receive_midi((0xBF, 84, 13))  # Mute Track 1
assert t_ujam_vst.mute
ctrl.receive_midi((0xBF, 84, 26))  # Solo Track 2
assert t_drum.solo
ctrl.receive_midi((0xBF, 84, 36))  # Arm Track 0
assert t_normal.arm

# Inbound CC 85: Scroll Scene Down (1), Track Right (3), Play/Stop (4), Session Rec (5), Stop All (6)
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 85, 1))
ctrl.receive_midi((0xBF, 85, 3))
assert highlights[-1] == (1, 1, 12, 4, False), highlights
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 85, 4))  # Play ON -> CC 79 = 1
assert song.is_playing and (0xBF, 79, 1) in ctrl.sent_midi
ctrl.receive_midi((0xBF, 85, 5))  # Session Rec ON -> CC 79 = 3
assert song.session_record and (0xBF, 79, 3) in ctrl.sent_midi
ctrl.receive_midi((0xBF, 85, 6))  # Stop all clips
assert song.stopped_all

# Inbound CC 84 Select (48 + col 1 -> visible track 1+1 = track 2 = t_drum!) exits Clip Mode & hides highlight!
ctrl.sent_midi.clear()
ctrl.receive_midi((0xBF, 84, 49))
assert song.view.selected_track is t_drum
song._tr_l.fire()
assert ctrl._current_mode == 2 and (0xBF, 102, 2) in ctrl.sent_midi
assert highlights[-1] == (-1, -1, -1, -1, False)
assert len(ctrl._cl_listeners) == 0 and len(ctrl._cl_slot_clip_listeners) == 0
print("PASS 10b: 12x4 Clip Launcher Mode (Master->Mode 3, Session Box, CC 79..87, Scroll, Select exit & cleanup)")

# 12c. Hybrid Multi-Track Playback LED Feedback (Track colors, No-M4L baseline lowest note, Mute/Stop ANO, M4L LED Tap handoff & OSC UDP bridge)
import socket, struct
# Switch to Normal track (Mode 0), unmute tracks 0..1, set Track 0 playing a C-major chord (48, 52, 55) at pos=0.5!
song.tracks[0].mute = False
song.tracks[1].mute = False
song.tracks[1].solo = False
song.tracks[2].solo = False
song.view.selected_track = t_normal
song._tr_l.fire()
assert ctrl._current_mode == 0

# Verify Track color change sends CC 80 (52+t) + CC 82 (hue)
ctrl.sent_midi.clear()
t_normal.color = 0xFF0000  # Pure red -> hue=1
assert (0xBF, 80, 52) in ctrl.sent_midi and (0xBF, 82, 1) in ctrl.sent_midi, ctrl.sent_midi

# Put chord (48, 52, 55) on Track 0 clip and bass note (36) on Track 1 clip, start playback!
t_normal.clip_slots[0].clip.notes = [
    MockNoteSpec(55, 0.0, 2.0, 90),
    MockNoteSpec(48, 0.0, 2.0, 100),  # lowest active note = 48 (C2)
    MockNoteSpec(52, 0.0, 2.0, 85),
]
t_normal.clip_slots[0].clip.is_playing = True
t_normal.clip_slots[0].clip.playing_position = 0.5
t_normal.playing_slot_index = 0

t_ujam_vst.clip_slots[0].create_clip(8.0)
t_ujam_vst.clip_slots[0].clip.notes = [MockNoteSpec(40, 0.0, 1.0, 100)]
t_ujam_vst.clip_slots[0].clip.is_playing = True
t_ujam_vst.clip_slots[0].clip.playing_position = 0.25
t_ujam_vst.playing_slot_index = 0

song.is_playing = True
ctrl.sent_midi.clear()
ctrl._poll_playback_feedback()
# Track 0 -> Ch 2 (0x91) lowest note 48 vel 127; Track 1 -> Ch 3 (0x92) note 40 vel 127; Track 2 (Drum Rack) skipped!
assert (0x91, 48, 127) in ctrl.sent_midi, f"Expected Track 0 lowest note 48 on 0x91, got {ctrl.sent_midi}"
assert (0x92, 40, 127) in ctrl.sent_midi, f"Expected Track 1 note 40 on 0x92, got {ctrl.sent_midi}"
assert not any(m[0] == 0x93 for m in ctrl.sent_midi), "Drum Rack track should be skipped!"

# Advance Track 1 past note end -> Note-Off 0x82 40 0!
ctrl.sent_midi.clear()
t_ujam_vst.clip_slots[0].clip.playing_position = 1.5
ctrl._poll_playback_feedback()
assert (0x82, 40, 0) in ctrl.sent_midi

# Mute Track 0 -> sends per-track All Notes Off (0xB1 123 0)!
ctrl.sent_midi.clear()
t_normal.mute = True
ctrl._poll_playback_feedback()
assert (0xB1, 123, 0) in ctrl.sent_midi

# Add active [TN] ID75 LED Tap to Track 0 -> baseline yields ownership, and UDP OSC packet forwards cleanly!
t_normal.mute = False
tap_dev = MockDevice("[TN] ID75 LED Tap", "MxDeviceMidiEffect", parameters=[
    MockParam("Device On", 0.0, 1.0, 1.0, True),
    MockParam("Mode", 0.0, 3.0, 3.0, True),  # Root + Dim
])
t_normal.devices.append(tap_dev)
ctrl.sent_midi.clear()
ctrl._poll_playback_feedback()
assert ctrl._fb_tap_owned[0] is True
assert not any(m[0] == 0x91 for m in ctrl.sent_midi), "Baseline should yield when LED Tap is active!"

# Send real Max [udpsend] OSC packet ("/id75", track_idx=0, status=0x91, note=60, vel=86) over loopback UDP!
if ctrl._led_tap_sock is not None:
    osc_pkt = b"/id75\x00\x00\x00,iiii\x00\x00\x00" + struct.pack(">iiii", 0, 0x91, 60, 86)
    s_tx = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s_tx.sendto(osc_pkt, ("127.0.0.1", 17575))
    s_tx.close()
    import time
    time.sleep(0.02)
    ctrl.sent_midi.clear()
    ctrl._poll_playback_feedback()
    assert (0x91, 60, 86) in ctrl.sent_midi, f"Expected UDP OSC LED Tap note (0x91, 60, 86), got {ctrl.sent_midi}"

# Stop transport -> sends global All Notes Off (0xBF 123 0)!
ctrl.sent_midi.clear()
song.is_playing = False
assert (0xBF, 123, 0) in ctrl.sent_midi
print("PASS 10c: Hybrid Playback LED Feedback (Track colors, No-M4L lowest note, Mute/Stop ANO, M4L Tap handoff & OSC UDP)")

# 13. Clean disconnect
ctrl.disconnect()
assert len(ctrl._fb_track_color_listeners) == 0 and ctrl._led_tap_sock is None
assert not chain_pad0.mixer_device.volume.value_has_listener(ctrl._on_pad_vol_changed)
assert not song.view.selected_track_has_listener(ctrl._on_selected_track_changed)
assert not song.session_record_has_listener(ctrl._on_transport_changed)
assert not t_drum.clip_slots[0].clip.loop_end_has_listener(ctrl._on_clip_loop_changed)
assert not t_drum.clip_slots[0].clip.color_has_listener(ctrl._on_clip_color_changed)
print("PASS 11: Clean disconnect with zero lingering listeners\nALL ID75_CONTROLLER TESTS PASSED!")
