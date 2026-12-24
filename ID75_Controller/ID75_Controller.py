# ID75_Controller/ID75_Controller.py
# Ableton Live 12 Control Surface for "ID75 Rev1" (RP2040 QMK bidirectional USB MIDI)
# Protocol: MIDI Channel 16 (0-indexed channel 15, status byte 0xBF), CC messages only.

from __future__ import absolute_import, print_function, unicode_literals

import colorsys
import math
import socket
import struct

import Live
from _Framework.ControlSurface import ControlSurface

# Hybrid Playback LED Feedback constants (Channels 2..13 = 0-indexed 1..12 = Tracks 0..11)
NUM_FEEDBACK_TRACKS = 12
CC_ALL_NOTES_OFF = 123
FEEDBACK_POLL_TICKS = 1        # schedule_message(1, ...) ~30-60 Hz in Live
LED_TAP_UDP_PORT = 17575       # Localhost UDP OSC bridge for optional [TN] ID75 LED Tap.amxd
LED_TAP_NAME_SUB = "id75 led tap"

# MIDI Channel 16 (0-indexed = 15, CC status byte = 0xBF) — Control Surface protocol
MIDI_CHANNEL = 15
CC_STATUS = 0xB0 | MIDI_CHANNEL  # 0xBF

# MIDI Channel 1 (0-indexed = 0, CC status byte = 0xB0) — UJAM Custom Toggle CCs
UJAM_CC_CHANNEL = 0
UJAM_CC_STATUS = 0xB0 | UJAM_CC_CHANNEL  # 0xB0
CC_UJAM_TOGGLE_1 = 80    # In (Ch 1, UJAM Mode): RISKY+PHR3 toggle 0/127 -> Latch
CC_UJAM_TOGGLE_2 = 81    # In (Ch 1, UJAM Mode): RISKY+PHR5 toggle 0/127 -> per-plugin toggle

# Per-UJAM-plugin mappings for Ch 1 CC 80 & CC 81:
#   substring -> { cc: (param_name_lower, norm_when_0, norm_when_127) }
# All "0" states correspond to each plugin's natural resting default (matching firmware start=0).
UJAM_TOGGLE_MAPPINGS = (
    ("vb-", {
        CC_UJAM_TOGGLE_1: ("latch", 0.0, 1.0),
        CC_UJAM_TOGGLE_2: ("dropd", 0.0, 1.0),
    }),
    ("virtual bassist", {
        CC_UJAM_TOGGLE_1: ("latch", 0.0, 1.0),
        CC_UJAM_TOGGLE_2: ("dropd", 0.0, 1.0),
    }),
    ("vg-", {
        CC_UJAM_TOGGLE_1: ("latch", 0.0, 1.0),
        CC_UJAM_TOGGLE_2: ("open chords", 0.0, 1.0),
    }),
    ("virtual guitarist", {
        CC_UJAM_TOGGLE_1: ("latch", 0.0, 1.0),
        CC_UJAM_TOGGLE_2: ("open chords", 0.0, 1.0),
    }),
    ("se-", {
        CC_UJAM_TOGGLE_1: ("latch", 0.0, 1.0),
        CC_UJAM_TOGGLE_2: ("speed", 0.5, 1.0),  # Normal (0.5) <-> Double (1.0)
    }),
    ("symphonic elements", {
        CC_UJAM_TOGGLE_1: ("latch", 0.0, 1.0),
        CC_UJAM_TOGGLE_2: ("speed", 0.5, 1.0),
    }),
    ("virtual pianist", {
        CC_UJAM_TOGGLE_1: ("latch", 0.0, 1.0),
        CC_UJAM_TOGGLE_2: ("finisher on", 0.0, 1.0),
    }),
    ("usynth", {
        CC_UJAM_TOGGLE_1: ("latch", 0.0, 1.0),
        CC_UJAM_TOGGLE_2: ("ambience on", 0.0, 1.0),
    }),
)
UJAM_TOGGLE_DEFAULT = {
    CC_UJAM_TOGGLE_1: ("latch", 0.0, 1.0),
    CC_UJAM_TOGGLE_2: ("speed", 0.5, 1.0),
}

# Outbound / Bidirectional CC assignments (Ch 16, 0xBF) — capture CC 79..119
CC_TRANSPORT = 79        # Out: bit 0=is_playing, bit 1=session_record
CC_CLIP_INDEX = 80       # Bi : In 0..47 fire clip (row*12+col); Out target 0..47 slot, 48..51 scene, 52..63 track
CC_CLIP_STATE = 81       # Out: 127=clear all 48 slots; 0..5=empty/stopped/playing/trig-play/rec/trig-rec
CC_CLIP_COLOR = 82       # Out: 0=default cyan/white, 1..127=RGB->HSV hue for target clip/scene/track
CC_CLIP_SCENE = 83       # In : 0..3 fire visible scene (scene_offset + val)
CC_CLIP_TRK_ACT = 84     # In : act=val//12 (0=Stop, 1=Mute, 2=Solo, 3=Arm, 4=Select), col=val%12
CC_CLIP_NAV = 85         # In : 0=ScUp, 1=ScDn, 2=TrkL, 3=TrkR, 4=Play/Stop, 5=SessRec, 6=StopAll
CC_CLIP_FLG_LO = 86      # Out: 12-bit track bitmask bits 0..6 (tracks 0..6)
CC_CLIP_FLG_HI = 87      # Out: ((kind & 3) << 5) | ((mask >> 7) & 0x1F) (kind: 0=Mute,1=Solo,2=Arm,3=Playing)
CC_DRUM_BARS = 88        # Bi : In 0=dec, 127=inc (1/2/4/8 bars); Out 1..8 current clip bars
CC_DRUM_CLIP = 89        # Bi : In 0=prev clip slot, 127=next clip slot (auto-creates); Out 0=none, 1..127=clip HSV hue
CC_DRUM_BANK = 90        # Bi : 0=Page 1 (pads 0..7), 1=Page 2 (pads 8..15)
CC_DRUM_RES = 91         # Bi : 0=1/16, 1=1/8, 2=1/32, 3=1/16T
CC_LAYER_BASE = 92       # Bi : CC 92..95 = Drum Layers 0..3 (In: 127=hold, 0=release, 64=clear/reset; Out: 0=off, 127=on, 1..126=hue)
CC_SAMPLE_SLOT = 96      # Bi : 0..24 active 5x5 drum sample slot (127=none); repeat press cycles variation
CC_SAMPLE_COLOR = 97     # Out: 0=default cyan-white, 1..127=HSV rainbow hue for active variation
CC_DRUM_VOL = 98         # Bi : 0..6 selected drum pad chain mixer volume
CC_SCALE_MASK_LO = 99    # Bi : bits 0..5 = scale intervals 0..5 (mask & 0x3F)
CC_SCALE_MASK_HI = 100   # Bi : bits 0..5 = scale intervals 6..11 ((mask >> 6) & 0x3F)
CC_SCALE_ROOT = 101      # Bi : 0..11 (C=0 .. B=11) Live 12 song scale root
CC_MODE_SELECT = 102     # Bi : Out=0 Normal, 1 UJAM, 2 Drum Rack, 3 Clip Launcher; In=request full resync
CC_SELECTED_PAD = 103    # Bi : 0..7 active drum pad
CC_PLAYHEAD_STEP = 104   # Out: 0..31 current step, 127=stopped/none
CC_CLEAR_STEPS = 105     # Bi : 0 clears all 32 step LEDs (In=clear selected pad)
CC_LOADED_PADS_LO = 106  # Out: bits 0..6 = pads 0..6 loaded
CC_LOADED_PADS_HI = 107  # Out: bit 0 = pad 7 loaded
CC_STEP_ON = 108         # Bi : In=explicit step ON 0..31; Out=step 0..31 ON
CC_STEP_OFF = 109        # Bi : In=explicit step OFF 0..31; Out=step 0..31 OFF
CC_BULK_BASE = 110       # Out: CC 110..114 = 32-step bitmask (7 bits per CC)
CC_STEP_SELECT = 115     # Bi : 0..31 target step for P-locks CC 116..119, or 127=all active steps
CC_STEP_TIMING = 116     # Bi : 1..127 micro-timing (64=on-grid, offset_beats=((val-64)/150.0)*step_beats)
CC_STEP_VEL = 117        # Bi : 0..6 velocity index
CC_STEP_PROB = 118       # Bi : 0..6 Live 12 note probability index
CC_STEP_VEL_DEV = 119    # Bi : 0..6 Live 12 note velocity_deviation index

CC_CH16_FIRST = CC_TRANSPORT
CC_CH16_LAST = CC_STEP_VEL_DEV
CLIP_GRID_COLS = 12
CLIP_GRID_ROWS = 4
NUM_DRUM_LAYERS = 4
NUM_DRUM_BANKS = 2
DEFAULT_MAIN_SAMPLE_SLOT = 12

# Drum Sequencer lookup tables
DRUM_BAR_STEPS = (1, 2, 4, 8)
STEP_RES_BEATS = (0.25, 0.50, 0.125, 1.0 / 6.0)  # 0=1/16, 1=1/8, 2=1/32, 3=1/16T
DRUM_VOL_LEVELS = (0.00, 0.50, 0.62, 0.73, 0.79, 0.85, 0.92)
STEP_VEL_LEVELS = (25.0, 45.0, 70.0, 100.0, 110.0, 120.0, 127.0)
STEP_PROB_LEVELS = (0.15, 0.30, 0.50, 0.65, 0.80, 0.90, 1.00)
STEP_VEL_DEV_LEVELS = (0.0, 6.0, 12.0, 20.0, 30.0, 45.0, 64.0)

DEFAULT_STEP_TIMING_CC = 64
DEFAULT_STEP_VEL_IDX = 3
DEFAULT_STEP_PROB_IDX = 6
DEFAULT_STEP_VEL_DEV_IDX = 0
TIMING_STEP_SCALE = 150.0  # offset_beats = ((val - 64) / 150.0) * step_beats (equals /600.0 at 1/16)
NUM_SAMPLE_SLOTS = 25

DEFAULT_SCALE_MASK = 0xAB5  # Major: intervals (0, 2, 4, 5, 7, 9, 11)

# 12-bit scale bitmasks -> (semitone offset to parent Major key, is_pentatonic)
# Used to sync UJAM's diatonic key signature parameter (SongKey / Key / Scale).
DIATONIC_SCALE_OFFSETS = {
    0xAB5: (0, False),   # Major / Ionian      (0,2,4,5,7,9,11)
    0x6AD: (10, False),  # Dorian              (0,2,3,5,7,9,10) -> -2
    0x5AB: (8, False),   # Phrygian            (0,1,3,5,7,8,10) -> -4
    0xAD5: (7, False),   # Lydian              (0,2,4,6,7,9,11) -> -5
    0x6B5: (5, False),   # Mixolydian          (0,2,4,5,7,9,10) -> -7
    0x5AD: (3, False),   # Minor / Aeolian     (0,2,3,5,7,8,10) -> +3 (relative major)
    0x56B: (1, False),   # Locrian             (0,1,3,5,6,8,10) -> +1
    0x295: (0, True),    # Pentatonic Major    (0,2,4,7,9)
    0x4A9: (3, True),    # Pentatonic Minor    (0,3,5,7,10)     -> +3 (relative major penta)
}

# Symmetrical / chromatic scales where UJAM key lock should be set to '-' (Off / Free)
FREE_KEY_SCALE_MASKS = (
    0xFFF,  # Chromatic
    0x555,  # Whole Tone (0,2,4,6,8,10)
    0xDB6,  # Half-Whole Diminished (0,1,3,4,6,7,9,10)
    0x6DB,  # Whole-Half Diminished (0,2,3,5,6,8,9,11)
)

MODE_NORMAL = 0
MODE_UJAM = 1
MODE_DRUM = 2
MODE_CLIP_LAUNCHER = 3

NUM_PADS = 8
NUM_STEPS = 32
STEP_BEATS = 0.25        # 16th note
DEFAULT_CLIP_BEATS = 8.0 # 2 bars (32 x 16th notes)
DEFAULT_DRUM_BASE_NOTE = 36  # C1 = MIDI 36 .. G1 = MIDI 43

# UJAM instrument device name matching (case-insensitive substring match)
# Covers native UJAM VST3/VST2 plugins AND custom [TN] UJAM <ID> M4L hosts.
UJAM_INCLUDE_PATTERNS = (
    "vb-dandy",
    "vb-mellow",
    "vb-royal",
    "vb-rowdy",
    "vb-slap",
    "vb-",
    "vg-amber",
    "vg-sparkle",
    "vg-iron",
    "vg-silk",
    "vg-carbon",
    "vg-cinematic",
    "vg-",
    "se-braaass",
    "se-striiiings",
    "se-perc",
    "se-",
    "virtual bassist",
    "virtual guitarist",
    "virtual pianist",
    "virtual drummer",
    "symphonic elements",
    "beatmaker",
    "usynth",
    "ujam",
)

# Audio effects & helper MIDI devices that should NOT trigger UJAM instrument mode
UJAM_EXCLUDE_PATTERNS = (
    "fin-micro",
    "fin-neo",
    "fin-retro",
    "finisher",
    "macro morpher",
    "tone mapper",
    "attack override",
    "dial follower",
)


class ID75_Controller(ControlSurface):
    """Bidirectional Ch 16 CC Control Surface for ID75 Rev1."""

    def __init__(self, c_instance):
        super(ID75_Controller, self).__init__(c_instance)

        self._song = self.song()
        self._current_mode = -1
        self._selected_pad = 0
        self._drum_base_note = DEFAULT_DRUM_BASE_NOTE
        self._last_playhead_step = -1
        self._last_loaded_lo = -1
        self._last_loaded_hi = -1
        self._last_scale_root = -1
        self._last_scale_mask = -1
        self._rx_scale_lo = None
        self._suppress_scale_echo = False
        self._suppress_root_echo = False
        self._suppress_clip_echo = False
        self._suppress_vol_echo = False
        self._scales_by_name = None
        self._name_by_mask = None
        self._last_bulk_bytes = [None] * 5
        self._last_pad_vol_idx = -1
        self._plock_target_step = 127  # 0..31 or 127=all active steps
        self._tracked_pad_vol_param = None
        self._drum_bank = 0            # 0=Page 1 (pads 0..7), 1=Page 2 (pads 8..15)
        self._drum_res = 0             # 0=1/16, 1=1/8, 2=1/32, 3=1/16T
        self._last_drum_bars = -1
        self._last_drum_clip_color = -1
        self._active_drum_layer = 0    # 0=Main, 1..3=override layers (held via CC 92..95)
        # Per-pad (16 pads across 2 banks), per-layer sample slot/variation tracking
        self._pad_layer_slot = [[127] * NUM_DRUM_LAYERS for _ in range(NUM_PADS * NUM_DRUM_BANKS)]
        self._pad_layer_var = [[0] * NUM_DRUM_LAYERS for _ in range(NUM_PADS * NUM_DRUM_BANKS)]

        # 12x4 Clip Launcher Mode state
        self._clip_track_offset = 0
        self._clip_scene_offset = 0
        self._last_transport_flags = -1
        self._cl_listeners = []        # list of (obj, has_name, rem_name, cb)
        self._cl_slot_clip_listeners = {}  # (row, col) -> list of (obj, has_name, rem_name, cb)

        # Hybrid Multi-Track Playback LED Feedback state (Tracks 0..11 -> MIDI Ch 2..13)
        self._fb_track_color_listeners = []  # (track, cb) for persistent color updates
        self._fb_active_notes = [set() for _ in range(NUM_FEEDBACK_TRACKS)]
        self._fb_tap_owned = [False] * NUM_FEEDBACK_TRACKS
        self._fb_poll_scheduled = False
        self._fb_disconnected = False
        self._led_tap_sock = None
        self._open_led_tap_socket()

        # Active object references for clean listener management
        self._tracked_track = None
        self._tracked_racks = []
        self._tracked_drum_rack = None
        self._tracked_clip = None

        with self.component_guard():
            self._attach_song_listeners()
            self._attach_feedback_track_color_listeners()
            self._sync_scale_root(force=True)
            self._sync_scale_mask(force=True)
            self._sync_all_ujam_keys()
            self._sync_all_feedback_track_colors()
            self._on_selected_track_changed()
            self._ensure_feedback_polling()

        self.log_message("[ID75_Controller] Initialized (Ch 16 / 0xBF CC protocol)")

    # -------------------------------------------------------------------------
    # MIDI I/O & Channel 16 Exclusive CC Forwarding
    # -------------------------------------------------------------------------

    def build_midi_map(self, midi_map_handle):
        """Forward Ch 16 protocol CCs (79..119) and Ch 1 UJAM custom toggle CCs (80..81).
        All other Ch 1..15 notes & CCs (including RND 111..118, chord CCs 27..32, keyswitches 36..59) pass freely."""
        super(ID75_Controller, self).build_midi_map(midi_map_handle)
        script_handle = self._c_instance.handle()
        for cc in range(CC_CH16_FIRST, CC_CH16_LAST + 1):
            try:
                Live.MidiMap.forward_midi_cc(script_handle, midi_map_handle, MIDI_CHANNEL, cc)
            except Exception as exc:
                self.log_message("[ID75_Controller] forward_midi_cc error Ch16 CC %d: %s" % (cc, exc))
        for cc in (CC_UJAM_TOGGLE_1, CC_UJAM_TOGGLE_2):
            try:
                Live.MidiMap.forward_midi_cc(script_handle, midi_map_handle, UJAM_CC_CHANNEL, cc)
            except Exception as exc:
                self.log_message("[ID75_Controller] forward_midi_cc error Ch1 CC %d: %s" % (cc, exc))

    def receive_midi(self, midi_bytes):
        """Handle incoming Ch 16 protocol CCs (96..119) and Ch 1 UJAM custom toggle CCs (80/81) from ID75 Rev1."""
        if not midi_bytes or len(midi_bytes) < 3:
            return
        status = midi_bytes[0]
        cc = midi_bytes[1] & 0x7F
        val = midi_bytes[2] & 0x7F

        if status == UJAM_CC_STATUS and cc in (CC_UJAM_TOGGLE_1, CC_UJAM_TOGGLE_2):
            try:
                self._handle_ujam_custom_toggle(cc, val)
            except Exception as exc:
                self.log_message("[ID75_Controller] UJAM toggle error (CC %d val %d): %s" % (cc, val, exc))
            return

        if status != CC_STATUS:
            return

        try:
            if cc == CC_CLIP_INDEX:
                self._handle_incoming_clip_fire(val)
            elif cc == CC_CLIP_SCENE:
                self._handle_incoming_clip_scene(val)
            elif cc == CC_CLIP_TRK_ACT:
                self._handle_incoming_clip_track_action(val)
            elif cc == CC_CLIP_NAV:
                self._handle_incoming_clip_nav(val)
            elif cc == CC_DRUM_BARS:
                self._handle_incoming_drum_bars(val)
            elif cc == CC_DRUM_CLIP:
                self._handle_incoming_drum_clip(val)
            elif cc == CC_DRUM_BANK:
                self._handle_incoming_drum_bank(val)
            elif cc == CC_DRUM_RES:
                self._handle_incoming_drum_res(val)
            elif CC_LAYER_BASE <= cc < CC_LAYER_BASE + NUM_DRUM_LAYERS:
                self._handle_incoming_drum_layer(cc - CC_LAYER_BASE, val)
            elif cc == CC_SAMPLE_SLOT:
                self._handle_incoming_sample_slot(val)
            elif cc == CC_DRUM_VOL:
                self._handle_incoming_drum_vol(val)
            elif cc == CC_SCALE_MASK_LO:
                self._handle_incoming_scale_lo(val)
            elif cc == CC_SCALE_MASK_HI:
                self._handle_incoming_scale_hi(val)
            elif cc == CC_SCALE_ROOT:
                self._handle_incoming_scale_root(val)
            elif cc == CC_SELECTED_PAD:
                self._handle_incoming_pad_select(val)
            elif cc == CC_STEP_ON:
                self._handle_incoming_step_on(val)
            elif cc == CC_STEP_OFF:
                self._handle_incoming_step_off(val)
            elif cc == CC_STEP_SELECT:
                self._handle_incoming_step_select(val)
            elif cc == CC_STEP_TIMING:
                self._handle_incoming_plock_timing(val)
            elif cc == CC_STEP_VEL:
                self._handle_incoming_plock_vel(val)
            elif cc == CC_STEP_PROB:
                self._handle_incoming_plock_prob(val)
            elif cc == CC_STEP_VEL_DEV:
                self._handle_incoming_plock_vel_dev(val)
            elif cc == CC_MODE_SELECT:
                # Allow ID75 to request a full state resync (e.g. on reconnect/boot) by sending CC 102
                self._full_resync()
            elif cc == CC_CLEAR_STEPS and val == 0:
                # Optional: ID75 requests clearing current pad's 32 steps
                self._handle_incoming_clear_pad()
        except Exception as exc:
            self.log_message("[ID75_Controller] receive_midi error (CC %d val %d): %s" % (cc, val, exc))

    def _send_cc(self, cc, value):
        try:
            self._send_midi((CC_STATUS, int(cc) & 0x7F, int(value) & 0x7F))
        except Exception as exc:
            self.log_message("[ID75_Controller] _send_midi error (CC %d=%d): %s" % (cc, value, exc))

    # -------------------------------------------------------------------------
    # Song / Track / Device Listeners
    # -------------------------------------------------------------------------

    def _attach_song_listeners(self):
        song = self._song
        if not song.view.selected_track_has_listener(self._on_selected_track_changed):
            song.view.add_selected_track_listener(self._on_selected_track_changed)
        if not song.view.detail_clip_has_listener(self._on_active_clip_maybe_changed):
            song.view.add_detail_clip_listener(self._on_active_clip_maybe_changed)
        if not song.view.selected_scene_has_listener(self._on_active_clip_maybe_changed):
            song.view.add_selected_scene_listener(self._on_active_clip_maybe_changed)
        if not song.is_playing_has_listener(self._on_transport_changed):
            song.add_is_playing_listener(self._on_transport_changed)
        try:
            if hasattr(song, "session_record_has_listener") and not song.session_record_has_listener(self._on_transport_changed):
                song.add_session_record_listener(self._on_transport_changed)
        except Exception:
            pass
        try:
            if hasattr(song, "scenes_has_listener") and not song.scenes_has_listener(self._on_scenes_changed):
                song.add_scenes_listener(self._on_scenes_changed)
        except Exception:
            pass
        try:
            if hasattr(song, "tracks_has_listener") and not song.tracks_has_listener(self._on_tracks_changed):
                song.add_tracks_listener(self._on_tracks_changed)
        except Exception:
            pass
        # Live 12 scale root & scale type awareness (safe on older Live)
        try:
            if hasattr(song, "root_note") and not song.root_note_has_listener(self._on_scale_root_changed):
                song.add_root_note_listener(self._on_scale_root_changed)
        except Exception:
            pass
        try:
            if hasattr(song, "scale_name_has_listener") and not song.scale_name_has_listener(self._on_scale_type_changed):
                song.add_scale_name_listener(self._on_scale_type_changed)
        except Exception:
            pass
        try:
            if hasattr(song, "scale_intervals_has_listener") and not song.scale_intervals_has_listener(self._on_scale_type_changed):
                song.add_scale_intervals_listener(self._on_scale_type_changed)
        except Exception:
            pass

    def _detach_song_listeners(self):
        song = self._song
        for check, remove, cb in (
            (song.view.selected_track_has_listener, song.view.remove_selected_track_listener, self._on_selected_track_changed),
            (song.view.detail_clip_has_listener, song.view.remove_detail_clip_listener, self._on_active_clip_maybe_changed),
            (song.view.selected_scene_has_listener, song.view.remove_selected_scene_listener, self._on_active_clip_maybe_changed),
            (song.is_playing_has_listener, song.remove_is_playing_listener, self._on_transport_changed),
        ):
            try:
                if check(cb):
                    remove(cb)
            except Exception:
                pass
        for check_name, remove_name, cb in (
            ("session_record_has_listener", "remove_session_record_listener", self._on_transport_changed),
            ("scenes_has_listener", "remove_scenes_listener", self._on_scenes_changed),
            ("tracks_has_listener", "remove_tracks_listener", self._on_tracks_changed),
            ("root_note_has_listener", "remove_root_note_listener", self._on_scale_root_changed),
            ("scale_name_has_listener", "remove_scale_name_listener", self._on_scale_type_changed),
            ("scale_intervals_has_listener", "remove_scale_intervals_listener", self._on_scale_type_changed),
        ):
            try:
                if hasattr(song, check_name) and getattr(song, check_name)(cb):
                    getattr(song, remove_name)(cb)
            except Exception:
                pass

    def _detach_track_listeners(self):
        if self._tracked_track is not None:
            try:
                if self._tracked_track.devices_has_listener(self._on_track_devices_changed):
                    self._tracked_track.remove_devices_listener(self._on_track_devices_changed)
            except Exception:
                pass
            try:
                if hasattr(self._tracked_track, "playing_slot_index_has_listener") and self._tracked_track.playing_slot_index_has_listener(self._on_active_clip_maybe_changed):
                    self._tracked_track.remove_playing_slot_index_listener(self._on_active_clip_maybe_changed)
            except Exception:
                pass
            self._tracked_track = None

        for rack in self._tracked_racks:
            try:
                if rack.chains_has_listener(self._on_track_devices_changed):
                    rack.remove_chains_listener(self._on_track_devices_changed)
            except Exception:
                pass
        self._tracked_racks = []

        if self._tracked_drum_rack is not None:
            self._detach_pad_vol_listener()
            self._detach_drum_rack_listeners(self._tracked_drum_rack)
            self._tracked_drum_rack = None

    def _detach_pad_vol_listener(self):
        if self._tracked_pad_vol_param is not None:
            try:
                if self._tracked_pad_vol_param.value_has_listener(self._on_pad_vol_changed):
                    self._tracked_pad_vol_param.remove_value_listener(self._on_pad_vol_changed)
            except Exception:
                pass
            self._tracked_pad_vol_param = None

    def _attach_pad_vol_listener(self):
        self._detach_pad_vol_listener()
        vol_param = self._get_selected_pad_vol_param()
        if vol_param is not None:
            self._tracked_pad_vol_param = vol_param
            try:
                if hasattr(vol_param, "value_has_listener") and not vol_param.value_has_listener(self._on_pad_vol_changed):
                    vol_param.add_value_listener(self._on_pad_vol_changed)
            except Exception:
                pass

    def _on_pad_vol_changed(self):
        if self._suppress_vol_echo or self._current_mode != MODE_DRUM:
            return
        self._sync_selected_pad_vol(force=False)

    def _attach_drum_rack_listeners(self, drum_rack):
        if drum_rack is None:
            return
        try:
            if not drum_rack.chains_has_listener(self._on_drum_rack_chains_changed):
                drum_rack.add_chains_listener(self._on_drum_rack_chains_changed)
        except Exception:
            pass
        try:
            view = getattr(drum_rack, "view", None)
            if view is not None and hasattr(view, "selected_drum_pad_has_listener"):
                if not view.selected_drum_pad_has_listener(self._on_selected_drum_pad_changed):
                    view.add_selected_drum_pad_listener(self._on_selected_drum_pad_changed)
        except Exception:
            pass

    def _detach_drum_rack_listeners(self, drum_rack):
        if drum_rack is None:
            return
        try:
            if drum_rack.chains_has_listener(self._on_drum_rack_chains_changed):
                drum_rack.remove_chains_listener(self._on_drum_rack_chains_changed)
        except Exception:
            pass
        try:
            view = getattr(drum_rack, "view", None)
            if view is not None and hasattr(view, "selected_drum_pad_has_listener"):
                if view.selected_drum_pad_has_listener(self._on_selected_drum_pad_changed):
                    view.remove_selected_drum_pad_listener(self._on_selected_drum_pad_changed)
        except Exception:
            pass

    def _detach_clip_listeners(self):
        if self._tracked_clip is not None:
            try:
                if self._tracked_clip.notes_has_listener(self._on_clip_notes_changed):
                    self._tracked_clip.remove_notes_listener(self._on_clip_notes_changed)
            except Exception:
                pass
            try:
                if self._tracked_clip.playing_position_has_listener(self._on_clip_playing_position_changed):
                    self._tracked_clip.remove_playing_position_listener(self._on_clip_playing_position_changed)
            except Exception:
                pass
            try:
                if self._tracked_clip.playing_status_has_listener(self._on_clip_playing_position_changed):
                    self._tracked_clip.remove_playing_status_listener(self._on_clip_playing_position_changed)
            except Exception:
                pass
            for check_name, rem_name, cb in (
                ("loop_end_has_listener", "remove_loop_end_listener", self._on_clip_loop_changed),
                ("loop_start_has_listener", "remove_loop_start_listener", self._on_clip_loop_changed),
                ("color_has_listener", "remove_color_listener", self._on_clip_color_changed),
            ):
                try:
                    if hasattr(self._tracked_clip, check_name) and getattr(self._tracked_clip, check_name)(cb):
                        getattr(self._tracked_clip, rem_name)(cb)
                except Exception:
                    pass
            self._tracked_clip = None

    def _on_selected_track_changed(self):
        self._detach_track_listeners()
        self._detach_clip_listeners()

        track = self._song.view.selected_track
        self._tracked_track = track
        if track is not None:
            try:
                if not track.devices_has_listener(self._on_track_devices_changed):
                    track.add_devices_listener(self._on_track_devices_changed)
            except Exception:
                pass
            try:
                if hasattr(track, "playing_slot_index_has_listener") and not track.playing_slot_index_has_listener(self._on_active_clip_maybe_changed):
                    track.add_playing_slot_index_listener(self._on_active_clip_maybe_changed)
            except Exception:
                pass

        self._evaluate_track_mode(force_send=False)

    def _on_track_devices_changed(self):
        self._evaluate_track_mode(force_send=False)
        if self._tracked_track is not None:
            self._sync_ujam_keys_on_track(self._tracked_track)

    def _on_tracks_changed(self):
        self._sync_all_ujam_keys()
        self._attach_feedback_track_color_listeners()
        self._sync_all_feedback_track_colors()
        if self._current_mode == MODE_CLIP_LAUNCHER:
            self._enter_clip_launcher_sync()

    def _on_scenes_changed(self):
        if self._current_mode == MODE_CLIP_LAUNCHER:
            self._enter_clip_launcher_sync()

    def _on_drum_rack_chains_changed(self):
        self._sync_loaded_drum_pads(force=False)

    def _on_selected_drum_pad_changed(self):
        if self._current_mode != MODE_DRUM or self._tracked_drum_rack is None:
            return
        try:
            pad = self._tracked_drum_rack.view.selected_drum_pad
            if pad is None:
                return
            rel = int(pad.note) - self._drum_base_note
            if 0 <= rel < (NUM_PADS * NUM_DRUM_BANKS):
                new_bank = rel // NUM_PADS
                new_pad = rel % NUM_PADS
                bank_changed = (new_bank != self._drum_bank)
                pad_changed = (new_pad != self._selected_pad)
                if bank_changed or pad_changed:
                    self._drum_bank = new_bank
                    self._selected_pad = new_pad
                    self._active_drum_layer = 0
                    self._attach_pad_vol_listener()
                    if bank_changed:
                        self._send_cc(CC_DRUM_BANK, self._drum_bank)
                        self._sync_loaded_drum_pads(force=True)
                    self._send_cc(CC_SELECTED_PAD, self._selected_pad)
                    self._sync_selected_pad_steps(force=True, sync_plocks=True)
                    self._sync_selected_pad_vol(force=True)
                    self._sync_selected_pad_layers(force=True)
                    self._sync_selected_pad_sample_slot(force=True)
        except Exception:
            pass

    def _on_clip_loop_changed(self):
        if self._current_mode == MODE_DRUM:
            self._sync_drum_bars(force=False)

    def _on_clip_color_changed(self):
        if self._current_mode == MODE_DRUM:
            self._sync_drum_clip_color(force=False)

    def _on_scale_root_changed(self):
        self._sync_scale_root(force=False)
        self._sync_all_ujam_keys()

    def _on_scale_type_changed(self):
        self._sync_scale_mask(force=False)
        self._sync_all_ujam_keys()

    def _on_transport_changed(self):
        self._sync_playhead_step(force=False)
        self._sync_transport_flags(force=False)
        if not getattr(self._song, "is_playing", False):
            self._clear_all_feedback_notes()
        else:
            self._ensure_feedback_polling()

    def _on_active_clip_maybe_changed(self):
        if self._current_mode != MODE_DRUM:
            return
        self._bind_active_drum_clip(force_sync=False)

    def _on_clip_notes_changed(self):
        if self._suppress_clip_echo:
            return
        if self._current_mode == MODE_DRUM:
            self._sync_selected_pad_steps(force=False, sync_plocks=True)

    def _on_clip_playing_position_changed(self):
        if self._current_mode == MODE_DRUM:
            self._sync_playhead_step(force=False)

    # -------------------------------------------------------------------------
    # Device Inspection & Mode Detection (Normal vs UJAM vs Drum Rack)
    # -------------------------------------------------------------------------

    def _iter_all_devices(self, devices):
        """Recursively yield all devices on a track, descending into Racks."""
        for dev in devices:
            yield dev
            if getattr(dev, "can_have_chains", False):
                if dev not in self._tracked_racks:
                    try:
                        if not dev.chains_has_listener(self._on_track_devices_changed):
                            dev.add_chains_listener(self._on_track_devices_changed)
                        self._tracked_racks.append(dev)
                    except Exception:
                        pass
                for chain in getattr(dev, "chains", []):
                    for sub in self._iter_all_devices(getattr(chain, "devices", [])):
                        yield sub

    @staticmethod
    def _is_drum_rack(dev):
        if getattr(dev, "can_have_drum_pads", False):
            return True
        cls = (getattr(dev, "class_name", "") or "").lower()
        return cls == "drumgroupdevice"

    @staticmethod
    def _is_ujam_instrument(dev):
        name = (getattr(dev, "name", "") or "").lower()
        cls_display = (getattr(dev, "class_display_name", "") or "").lower()
        combined = name + " " + cls_display

        for excl in UJAM_EXCLUDE_PATTERNS:
            if excl in combined:
                return False

        # Only match instrument/plugin/M4L-instrument devices (not MIDI/Audio FX)
        cls_name = (getattr(dev, "class_name", "") or "")
        if cls_name in ("MxDeviceMidiEffect", "MxDeviceAudioEffect"):
            return False

        for pat in UJAM_INCLUDE_PATTERNS:
            if pat in combined:
                return True
        return False

    def _evaluate_track_mode(self, force_send=False):
        track = self._tracked_track
        new_mode = MODE_NORMAL
        drum_rack = None

        master = getattr(self._song, "master_track", None)
        if track is not None and master is not None and track == master:
            new_mode = MODE_CLIP_LAUNCHER
        elif track is not None and getattr(track, "has_midi_input", False):
            for dev in self._iter_all_devices(getattr(track, "devices", [])):
                if self._is_drum_rack(dev):
                    drum_rack = dev
                    new_mode = MODE_DRUM
                    break
            if drum_rack is None:
                for dev in self._iter_all_devices(getattr(track, "devices", [])):
                    if self._is_ujam_instrument(dev):
                        new_mode = MODE_UJAM
                        break

        # Update Drum Rack listener binding
        if drum_rack is not self._tracked_drum_rack:
            if self._tracked_drum_rack is not None:
                self._detach_drum_rack_listeners(self._tracked_drum_rack)
            self._tracked_drum_rack = drum_rack
            if drum_rack is not None:
                self._attach_drum_rack_listeners(drum_rack)

        prev_mode = self._current_mode
        mode_changed = (new_mode != prev_mode)
        self._current_mode = new_mode

        if prev_mode == MODE_CLIP_LAUNCHER and new_mode != MODE_CLIP_LAUNCHER:
            self._detach_clip_launcher_listeners()
            self._hide_session_highlight()

        if prev_mode in (MODE_NORMAL, MODE_UJAM) and new_mode not in (MODE_NORMAL, MODE_UJAM):
            self._clear_all_feedback_notes()

        if mode_changed or force_send:
            self._send_cc(CC_MODE_SELECT, new_mode)

        if new_mode == MODE_CLIP_LAUNCHER:
            self._detach_pad_vol_listener()
            self._detach_clip_listeners()
            self._enter_clip_launcher_sync()
        elif new_mode == MODE_DRUM:
            self._drum_base_note = self._resolve_drum_base_note(drum_rack)
            self._active_drum_layer = 0
            self._attach_pad_vol_listener()
            self._send_cc(CC_DRUM_BANK, self._drum_bank)
            self._send_cc(CC_DRUM_RES, self._drum_res)
            self._sync_loaded_drum_pads(force=(mode_changed or force_send))
            self._send_cc(CC_SELECTED_PAD, self._selected_pad)
            self._bind_active_drum_clip(force_sync=True)
            self._sync_drum_bars(force=True)
            self._sync_drum_clip_color(force=True)
            self._sync_selected_pad_vol(force=True)
            self._sync_selected_pad_layers(force=True)
            self._sync_selected_pad_sample_slot(force=True)
            self._sync_playhead_step(force=True)
        else:
            self._detach_pad_vol_listener()
            self._detach_clip_listeners()
            if mode_changed:
                self._send_cc(CC_PLAYHEAD_STEP, 127)
                self._last_playhead_step = 127
                self._send_cc(CC_CLEAR_STEPS, 0)
                self._last_bulk_bytes = [None] * 5

    def _resolve_drum_base_note(self, drum_rack):
        """Standard Ableton Drum Rack base note is C1 (36).
        Falls back to visible scroll offset only if C1..G1 (36..43) are completely empty."""
        if drum_rack is None:
            return DEFAULT_DRUM_BASE_NOTE
        pads = getattr(drum_rack, "drum_pads", None)
        if not pads or len(pads) < 128:
            return DEFAULT_DRUM_BASE_NOTE

        for i in range(NUM_PADS):
            if len(getattr(pads[DEFAULT_DRUM_BASE_NOTE + i], "chains", [])) > 0:
                return DEFAULT_DRUM_BASE_NOTE

        # Check visible scroll offset (4 notes per row in Drum Rack; row 9 = note 36)
        try:
            scroll_pos = getattr(drum_rack.view, "drum_pads_scroll_position", 9)
            cand_base = int(scroll_pos) * 4
            if 0 <= cand_base <= 120:
                for i in range(NUM_PADS):
                    if len(getattr(pads[cand_base + i], "chains", [])) > 0:
                        return cand_base
        except Exception:
            pass
        return DEFAULT_DRUM_BASE_NOTE

    def _full_resync(self):
        self._sync_scale_mask(force=True)
        self._sync_scale_root(force=True)
        self._sync_all_ujam_keys()
        self._sync_all_feedback_track_colors()
        self._evaluate_track_mode(force_send=True)

    # -------------------------------------------------------------------------
    # Outbound State Sync (Scale Root, Scale Bitmask, Loaded Pads, Steps, Playhead)
    # -------------------------------------------------------------------------

    def _ensure_scale_tables(self):
        if self._scales_by_name is not None and self._name_by_mask is not None:
            return
        self._scales_by_name = {}
        self._name_by_mask = {}
        try:
            if hasattr(Live, "Song") and hasattr(Live.Song, "get_all_scales_ordered"):
                for name, intervals in Live.Song.get_all_scales_ordered():
                    iv_tuple = tuple(int(i) for i in intervals)
                    self._scales_by_name[name] = iv_tuple
                    mask = 0
                    for iv in iv_tuple:
                        mask |= (1 << (iv % 12))
                    if mask and mask not in self._name_by_mask:
                        self._name_by_mask[mask] = name
        except Exception as exc:
            self.log_message("[ID75_Controller] _ensure_scale_tables error: %s" % exc)

    def _find_scale_name_by_mask(self, mask):
        self._ensure_scale_tables()
        return self._name_by_mask.get(int(mask) & 0xFFF)

    def _sync_scale_root(self, force=False):
        if self._suppress_root_echo and not force:
            return
        try:
            if not hasattr(self._song, "root_note"):
                return
            root = int(self._song.root_note) % 12
            if force or root != self._last_scale_root:
                self._last_scale_root = root
                self._send_cc(CC_SCALE_ROOT, root)
        except Exception:
            pass

    def _get_scale_intervals(self):
        """Read active scale intervals from Live 12 (via scale_intervals or scale_name lookup)."""
        # 1. Direct scale_intervals attribute if exposed
        try:
            intervals = getattr(self._song, "scale_intervals", None)
            if intervals:
                return tuple(int(i) for i in intervals)
        except Exception:
            pass

        # 2. Live 12 standard API: look up song.scale_name in Live.Song.get_all_scales_ordered()
        try:
            scale_name = getattr(self._song, "scale_name", None)
            if scale_name:
                self._ensure_scale_tables()
                if self._scales_by_name and scale_name in self._scales_by_name:
                    return self._scales_by_name[scale_name]
        except Exception:
            pass

        return None

    def _get_scale_mask(self):
        intervals = self._get_scale_intervals()
        if not intervals:
            return DEFAULT_SCALE_MASK
        mask = 0
        for interval in intervals:
            mask |= (1 << (int(interval) % 12))
        return mask if mask else DEFAULT_SCALE_MASK

    def _sync_scale_mask(self, force=False):
        if self._suppress_scale_echo and not force:
            return
        try:
            mask = self._get_scale_mask()
            if force or mask != self._last_scale_mask:
                self._last_scale_mask = mask
                self._send_cc(CC_SCALE_MASK_LO, mask & 0x3F)
                self._send_cc(CC_SCALE_MASK_HI, (mask >> 6) & 0x3F)
        except Exception:
            pass

    # -------------------------------------------------------------------------
    # Automatic UJAM Plugin Key / Scale Sync (Native VSTs + [TN] UJAM Hosts)
    # -------------------------------------------------------------------------

    def _compute_ujam_key_target(self):
        """Convert Ableton Live 12 song root_note + scale_mask into UJAM key/scale steps.
        Returns (key_step_13, usynth_step_37):
          - key_step_13: 0='-' (Off), 1..12 = C(Am)..B(Abm) for VB/VG/SE/Virtual Pianist
          - usynth_step_37: 0='-', 1..12=diatonic, 13..24=Pentatonic for USYNTH
        """
        if not hasattr(self._song, "root_note"):
            return (0, 0)
        root = int(self._song.root_note) % 12
        mask = self._get_scale_mask()

        if mask in FREE_KEY_SCALE_MASKS:
            return (0, 0)

        if mask in DIATONIC_SCALE_OFFSETS:
            offset, is_penta = DIATONIC_SCALE_OFFSETS[mask]
            parent_major = (root + offset) % 12
            key_step = 1 + parent_major
            usynth_step = (13 + parent_major) if is_penta else key_step
            return (key_step, usynth_step)

        # Near-diatonic fallback (e.g. Harmonic/Melodic Minor, Blues): use relative major if minor-3rd rooted
        has_min3 = bool(mask & (1 << 3))
        has_maj3 = bool(mask & (1 << 4))
        parent_major = (root + 3) % 12 if (has_min3 and not has_maj3) else root
        key_step = 1 + parent_major
        return (key_step, key_step)

    @staticmethod
    def _set_discrete_param(param, step, num_steps):
        if param is None or not getattr(param, "is_enabled", True):
            return
        try:
            lo = float(param.min)
            hi = float(param.max)
            if hi <= lo:
                return
            if getattr(param, "is_quantized", False) and abs((hi - lo) - (num_steps - 1)) < 0.5:
                target = lo + float(step)
            else:
                target = lo + (float(step) / float(num_steps - 1)) * (hi - lo)
            target = max(lo, min(hi, target))
            if abs(float(param.value) - target) > 1e-4:
                param.value = target
        except Exception:
            pass

    def _iter_devices_readonly(self, devices):
        """Recursively yield all devices without attaching listeners."""
        for dev in devices:
            yield dev
            if getattr(dev, "can_have_chains", False):
                for chain in getattr(dev, "chains", []):
                    for sub in self._iter_devices_readonly(getattr(chain, "devices", [])):
                        yield sub

    def _sync_ujam_device_key(self, dev, key_step_13, usynth_step_37):
        if not self._is_ujam_instrument(dev):
            return
        params = getattr(dev, "parameters", None)
        if not params:
            return
        name_low = ((getattr(dev, "name", "") or "") + " " + (getattr(dev, "class_display_name", "") or "")).lower()
        is_usynth = ("usynth" in name_low)

        for p in params:
            p_name = (getattr(p, "name", "") or "").strip().lower()
            if is_usynth and p_name == "scale":
                self._set_discrete_param(p, usynth_step_37, 37)
                return
            if not is_usynth and p_name in ("songkey", "key"):
                self._set_discrete_param(p, key_step_13, 13)
                return

    def _sync_ujam_keys_on_track(self, track):
        if track is None or not getattr(track, "has_midi_input", False):
            return
        try:
            key_step_13, usynth_step_37 = self._compute_ujam_key_target()
            for dev in self._iter_devices_readonly(getattr(track, "devices", [])):
                self._sync_ujam_device_key(dev, key_step_13, usynth_step_37)
        except Exception as exc:
            self.log_message("[ID75_Controller] _sync_ujam_keys_on_track error: %s" % exc)

    def _sync_all_ujam_keys(self):
        try:
            key_step_13, usynth_step_37 = self._compute_ujam_key_target()
            for track in getattr(self._song, "tracks", []):
                if not getattr(track, "has_midi_input", False):
                    continue
                for dev in self._iter_devices_readonly(getattr(track, "devices", [])):
                    self._sync_ujam_device_key(dev, key_step_13, usynth_step_37)
        except Exception as exc:
            self.log_message("[ID75_Controller] _sync_all_ujam_keys error: %s" % exc)

    def _active_bank_base_note(self):
        return self._drum_base_note + (self._drum_bank * NUM_PADS)

    def _active_pad_global_idx(self):
        return (self._drum_bank * NUM_PADS) + self._selected_pad

    def _active_pad_pitch(self):
        return self._active_bank_base_note() + self._selected_pad

    def _step_beats(self):
        return STEP_RES_BEATS[self._drum_res]

    def _sync_loaded_drum_pads(self, force=False):
        lo = 0
        hi = 0
        drum_rack = self._tracked_drum_rack
        if drum_rack is not None:
            pads = getattr(drum_rack, "drum_pads", None)
            base = self._active_bank_base_note()
            if pads and len(pads) >= base + NUM_PADS:
                for i in range(NUM_PADS):
                    loaded = len(getattr(pads[base + i], "chains", [])) > 0
                    if loaded:
                        if i < 7:
                            lo |= (1 << i)
                        else:
                            hi |= 1
        if force or lo != self._last_loaded_lo or hi != self._last_loaded_hi:
            self._last_loaded_lo = lo
            self._last_loaded_hi = hi
            self._send_cc(CC_LOADED_PADS_LO, lo)
            self._send_cc(CC_LOADED_PADS_HI, hi)

    def _find_active_drum_clip(self):
        """Find best MIDI clip on the currently selected Drum Rack track."""
        track = self._tracked_track
        if track is None or not getattr(track, "has_midi_input", False):
            return None

        slots = getattr(track, "clip_slots", [])

        # 1. Currently playing Session clip on this track
        playing_idx = getattr(track, "playing_slot_index", -1)
        if 0 <= playing_idx < len(slots):
            slot = slots[playing_idx]
            if slot.has_clip and slot.clip.is_midi_clip:
                return slot.clip

        # 2. Detail clip if it belongs to this track (handles Arrangement & Session editing)
        detail = getattr(self._song.view, "detail_clip", None)
        if detail is not None and getattr(detail, "is_midi_clip", False):
            try:
                owner = detail.canonical_parent
                # Session clip's canonical_parent is ClipSlot -> Track; Arrangement clip's is Track
                if owner == track or getattr(owner, "canonical_parent", None) == track:
                    return detail
            except Exception:
                pass

        # 3. Highlighted clip slot on this track
        try:
            scenes = list(self._song.scenes)
            sel_scene = self._song.view.selected_scene
            if sel_scene in scenes:
                s_idx = scenes.index(sel_scene)
                if 0 <= s_idx < len(slots) and slots[s_idx].has_clip and slots[s_idx].clip.is_midi_clip:
                    return slots[s_idx].clip
        except Exception:
            pass

        # 4. First existing MIDI clip on this track
        for slot in slots:
            if slot.has_clip and slot.clip.is_midi_clip:
                return slot.clip

        return None

    def _bind_active_drum_clip(self, force_sync=False, suppress_sync=False):
        clip = self._find_active_drum_clip()
        if clip is not self._tracked_clip:
            self._detach_clip_listeners()
            self._tracked_clip = clip
            if clip is not None:
                try:
                    if not clip.notes_has_listener(self._on_clip_notes_changed):
                        clip.add_notes_listener(self._on_clip_notes_changed)
                except Exception:
                    pass
                try:
                    if not clip.playing_position_has_listener(self._on_clip_playing_position_changed):
                        clip.add_playing_position_listener(self._on_clip_playing_position_changed)
                except Exception:
                    pass
                try:
                    if not clip.playing_status_has_listener(self._on_clip_playing_position_changed):
                        clip.add_playing_status_listener(self._on_clip_playing_position_changed)
                except Exception:
                    pass
                for check_name, add_name, cb in (
                    ("loop_end_has_listener", "add_loop_end_listener", self._on_clip_loop_changed),
                    ("loop_start_has_listener", "add_loop_start_listener", self._on_clip_loop_changed),
                    ("color_has_listener", "add_color_listener", self._on_clip_color_changed),
                ):
                    try:
                        if hasattr(clip, check_name) and not getattr(clip, check_name)(cb):
                            getattr(clip, add_name)(cb)
                    except Exception:
                        pass
            if not suppress_sync:
                force_sync = True

        if force_sync and not suppress_sync:
            self._sync_selected_pad_steps(force=True, sync_plocks=True)
            self._sync_drum_bars(force=True)
            self._sync_drum_clip_color(force=True)
            self._sync_playhead_step(force=True)

    @staticmethod
    def _nearest_index(table, value):
        best_i = 0
        best_d = abs(float(value) - float(table[0]))
        for i in range(1, len(table)):
            d = abs(float(value) - float(table[i]))
            if d < best_d:
                best_d = d
                best_i = i
        return best_i

    @staticmethod
    def _clip_loop_beats(clip):
        try:
            le = float(getattr(clip, "loop_end", DEFAULT_CLIP_BEATS))
            if le > 0.0:
                return le
        except Exception:
            pass
        return DEFAULT_CLIP_BEATS

    def _get_pad_notes_extended(self, clip, pitch):
        """Return list of extended Live 12 Note objects for pitch across the clip."""
        if clip is None:
            return []
        span = max(DEFAULT_CLIP_BEATS, self._clip_loop_beats(clip), NUM_STEPS * self._step_beats())
        try:
            if hasattr(clip, "get_notes_extended"):
                return list(clip.get_notes_extended(int(pitch), 1, 0.0, span))
        except Exception as exc:
            self.log_message("[ID75_Controller] get_notes_extended error: %s" % exc)
        return []

    def _note_to_step_and_offset(self, start_time, loop_beats):
        """Map a note's start_time (beats) to (step 0..31, offset_beats) using nearest step grid.
        Wrapped notes near loop_end (step 0 negative micro-timing) map cleanly back to step 0."""
        sb = self._step_beats()
        st = float(start_time)
        step = int(round(st / sb)) % NUM_STEPS
        if step == 0 and st > (loop_beats - 0.5 * sb):
            offset = st - loop_beats
        else:
            offset = st - (step * sb)
        return step, offset

    def _read_pad_step_mask(self, clip, pitch):
        """Return 32-bit integer bitmask of active steps (0..31) at current resolution for pitch."""
        if clip is None:
            return 0
        mask = 0
        sb = self._step_beats()
        loop_beats = self._clip_loop_beats(clip)
        window_beats = NUM_STEPS * sb
        try:
            if hasattr(clip, "get_notes_extended"):
                notes = self._get_pad_notes_extended(clip, pitch)
                for n in notes:
                    if getattr(n, "mute", False):
                        continue
                    st = float(n.start_time)
                    if st >= window_beats and st <= (loop_beats - 0.5 * sb):
                        continue
                    step, offset = self._note_to_step_and_offset(st, loop_beats)
                    if abs(offset) <= (0.49 * sb):
                        mask |= (1 << step)
            else:
                notes = clip.get_notes(0.0, int(pitch), max(DEFAULT_CLIP_BEATS, loop_beats, window_beats), 1)
                for n in notes:
                    if len(n) >= 5 and n[4]:
                        continue
                    step, offset = self._note_to_step_and_offset(float(n[1]), loop_beats)
                    if abs(offset) <= (0.49 * sb):
                        mask |= (1 << step)
        except Exception as exc:
            self.log_message("[ID75_Controller] _read_pad_step_mask error: %s" % exc)
        return mask

    def _send_bulk_step_mask(self, mask, force=False):
        """Send 32-step bitmask over CC 110..114 (7 bits per CC)."""
        for idx in range(5):
            shift = idx * 7
            width_mask = 0x0F if idx == 4 else 0x7F
            byte_val = (mask >> shift) & width_mask
            if force or self._last_bulk_bytes[idx] != byte_val:
                self._last_bulk_bytes[idx] = byte_val
                self._send_cc(CC_BULK_BASE + idx, byte_val)

    def _sync_selected_pad_plocks(self):
        """Send non-default per-step P-locks (CC 115 + CC 116..119) for the selected drum pad."""
        clip = self._tracked_clip
        if clip is None or not hasattr(clip, "get_notes_extended"):
            return
        pitch = self._active_pad_pitch()
        sb = self._step_beats()
        loop_beats = self._clip_loop_beats(clip)
        window_beats = NUM_STEPS * sb
        notes = self._get_pad_notes_extended(clip, pitch)

        # Keep first unmuted note per step
        by_step = {}
        for n in notes:
            if getattr(n, "mute", False):
                continue
            st = float(n.start_time)
            if st >= window_beats and st <= (loop_beats - 0.5 * sb):
                continue
            step, offset = self._note_to_step_and_offset(st, loop_beats)
            if abs(offset) <= (0.49 * sb) and step not in by_step:
                by_step[step] = (n, offset)

        for step in sorted(by_step.keys()):
            n, offset = by_step[step]
            timing_cc = max(1, min(127, int(round((offset / sb) * TIMING_STEP_SCALE)) + DEFAULT_STEP_TIMING_CC))
            vel_idx = self._nearest_index(STEP_VEL_LEVELS, getattr(n, "velocity", 100.0))
            prob_idx = self._nearest_index(STEP_PROB_LEVELS, getattr(n, "probability", 1.0))
            vel_dev_idx = self._nearest_index(STEP_VEL_DEV_LEVELS, getattr(n, "velocity_deviation", 0.0))

            diffs = []
            if timing_cc != DEFAULT_STEP_TIMING_CC:
                diffs.append((CC_STEP_TIMING, timing_cc))
            if vel_idx != DEFAULT_STEP_VEL_IDX:
                diffs.append((CC_STEP_VEL, vel_idx))
            if prob_idx != DEFAULT_STEP_PROB_IDX:
                diffs.append((CC_STEP_PROB, prob_idx))
            if vel_dev_idx != DEFAULT_STEP_VEL_DEV_IDX:
                diffs.append((CC_STEP_VEL_DEV, vel_dev_idx))

            if diffs:
                self._send_cc(CC_STEP_SELECT, step)
                for cc_num, cc_val in diffs:
                    self._send_cc(cc_num, cc_val)

    def _sync_selected_pad_steps(self, force=False, sync_plocks=False):
        if self._tracked_clip is None:
            if force or any(b not in (None, 0) for b in self._last_bulk_bytes):
                self._send_cc(CC_CLEAR_STEPS, 0)
                self._send_bulk_step_mask(0, force=True)
            return

        pitch = self._active_pad_pitch()
        mask = self._read_pad_step_mask(self._tracked_clip, pitch)
        self._send_bulk_step_mask(mask, force=force)
        if sync_plocks:
            self._sync_selected_pad_plocks()

    # -------------------------------------------------------------------------
    # Drum Clip Bars (CC 88) & Active Clip Slot / Color (CC 89)
    # -------------------------------------------------------------------------

    def _get_current_clip_bars(self, clip=None):
        c = clip if clip is not None else self._tracked_clip
        if c is None:
            return 2
        try:
            ls = float(getattr(c, "loop_start", 0.0))
            le = float(getattr(c, "loop_end", DEFAULT_CLIP_BEATS))
            bars = int(round((le - ls) / 4.0))
            return max(1, min(8, bars))
        except Exception:
            return 2

    def _sync_drum_bars(self, force=False):
        if self._current_mode != MODE_DRUM:
            return
        bars = self._get_current_clip_bars()
        if force or bars != self._last_drum_bars:
            self._last_drum_bars = bars
            self._send_cc(CC_DRUM_BARS, bars)

    def _get_active_clip_slot_index(self):
        track = self._tracked_track
        if track is None:
            return 0
        slots = getattr(track, "clip_slots", [])
        if self._tracked_clip is not None:
            for idx, slot in enumerate(slots):
                if slot.has_clip and slot.clip == self._tracked_clip:
                    return idx
        playing_idx = getattr(track, "playing_slot_index", -1)
        if 0 <= playing_idx < len(slots):
            return playing_idx
        try:
            scenes = list(self._song.scenes)
            sel_scene = self._song.view.selected_scene
            if sel_scene in scenes:
                return scenes.index(sel_scene)
        except Exception:
            pass
        return 0

    @staticmethod
    def _clip_color_to_cc89(clip, slot_idx=0):
        """Convert Ableton 24-bit 0xRRGGBB clip.color to CC 89 hue (0=no clip, 1..127=HSV hue)."""
        if clip is None:
            return 0
        try:
            col = getattr(clip, "color", None)
            if col is not None:
                col_int = int(col) & 0xFFFFFF
                r = ((col_int >> 16) & 0xFF) / 255.0
                g = ((col_int >> 8) & 0xFF) / 255.0
                b = (col_int & 0xFF) / 255.0
                h, s, v = colorsys.rgb_to_hsv(r, g, b)
                if s >= 0.12 and v >= 0.10:
                    return 1 + int(round(h * 126.0))
        except Exception:
            pass
        return 1 + ((int(slot_idx) * 23) % 127)

    def _sync_drum_clip_color(self, force=False):
        if self._current_mode != MODE_DRUM:
            return
        slot_idx = self._get_active_clip_slot_index()
        col_val = self._clip_color_to_cc89(self._tracked_clip, slot_idx)
        if force or col_val != self._last_drum_clip_color:
            self._last_drum_clip_color = col_val
            self._send_cc(CC_DRUM_CLIP, col_val)

    # -------------------------------------------------------------------------
    # Drum Pad Chain Volume (CC 98) & 5x5 Sample Selector (CC 96 / CC 97)
    # -------------------------------------------------------------------------

    def _get_selected_drum_pad(self):
        if self._tracked_drum_rack is None:
            return None
        pads = getattr(self._tracked_drum_rack, "drum_pads", None)
        pitch = self._active_pad_pitch()
        if pads and 0 <= pitch < len(pads):
            return pads[pitch]
        return None

    def _get_selected_pad_vol_param(self):
        pad = self._get_selected_drum_pad()
        if pad is None:
            return None
        chains = getattr(pad, "chains", None)
        if not chains:
            return None
        try:
            return chains[0].mixer_device.volume
        except Exception:
            return None

    def _sync_selected_pad_vol(self, force=False):
        vol_param = self._get_selected_pad_vol_param()
        if vol_param is None:
            return
        try:
            idx = self._nearest_index(DRUM_VOL_LEVELS, float(vol_param.value))
            if force or idx != self._last_pad_vol_idx:
                self._last_pad_vol_idx = idx
                self._send_cc(CC_DRUM_VOL, idx)
        except Exception:
            pass

    @staticmethod
    def _sample_color_for_variation(var_idx):
        """CC 97 color: 0 = default bright cyan-white, 1..127 = distinct rainbow hue per variation."""
        v = int(var_idx)
        if v <= 0:
            return 0
        return 1 + ((v * 47) % 127)

    def _find_pad_sample_control(self):
        """Inspect selected Drum Rack pad chain for a sample selector device.
        Returns one of:
          ('tndrumcell', {'cell': p, 'var': p, 'layer': p, 'enabled': p, 'mask': p})
          ('sampler', sel_param)
          ('rack', sel_param)
          (None, None)
        """
        pad = self._get_selected_drum_pad()
        if pad is None:
            return (None, None)
        chains = getattr(pad, "chains", None)
        if not chains:
            return (None, None)

        for dev in self._iter_devices_readonly(getattr(chains[0], "devices", [])):
            name_low = ((getattr(dev, "name", "") or "") + " " + (getattr(dev, "class_display_name", "") or "")).lower()
            cls_low = (getattr(dev, "class_name", "") or "").lower()
            params = getattr(dev, "parameters", None) or []

            # 1. TN Drum Cell VST3 (parameters: Grid Cell, Variation, Active Layer, Layer Enabled, Layers Mask)
            if "tn drum cell" in name_low or "drum cell" in name_low:
                pmap = {}
                for p in params:
                    pn = (getattr(p, "name", "") or "").strip().lower()
                    if pn == "grid cell":
                        pmap["cell"] = p
                    elif pn == "variation":
                        pmap["var"] = p
                    elif pn == "active layer":
                        pmap["layer"] = p
                    elif pn == "layer enabled":
                        pmap["enabled"] = p
                    elif pn == "layers mask":
                        pmap["mask"] = p
                if "cell" in pmap:
                    return ("tndrumcell", pmap)

            # 2. Ableton Sampler ("MultiSampler") with Sample Selector (0..127 -> 25 slots x 5 variations)
            if cls_low == "multisampler" or "sampler" in name_low:
                for p in params:
                    pn = (getattr(p, "name", "") or "").strip().lower()
                    if pn in ("sample selector", "sel", "selector"):
                        return ("sampler", p)

            # 3. Nested Instrument Rack with Chain Selector
            if cls_low == "instrumentgroupdevice":
                for p in params:
                    pn = (getattr(p, "name", "") or "").strip().lower()
                    if pn == "chain selector":
                        return ("rack", p)

        return (None, None)

    @staticmethod
    def _read_int_param(param, max_int):
        lo = float(param.min)
        hi = float(param.max)
        if hi <= lo:
            return 0
        if getattr(param, "is_quantized", False) and abs((hi - lo) - max_int) < 0.5:
            return max(0, min(max_int, int(round(float(param.value) - lo))))
        norm = (float(param.value) - lo) / (hi - lo)
        return max(0, min(max_int, int(round(norm * max_int))))

    def _get_pad_layers_active_mask(self):
        """Return 4-bit mask (bits 0..3) of active layers on the currently selected drum pad."""
        g_pad = self._active_pad_global_idx()
        ctrl = self._find_pad_sample_control()
        kind = ctrl[0]
        if kind == "tndrumcell":
            pmap = ctrl[1]
            if "mask" in pmap:
                return self._read_int_param(pmap["mask"], 63) & 0x0F
            m = 1
            for k in range(1, NUM_DRUM_LAYERS):
                if self._pad_layer_slot[g_pad][k] < NUM_SAMPLE_SLOTS:
                    m |= (1 << k)
            return m

        pad = self._get_selected_drum_pad()
        has_chain = bool(pad is not None and getattr(pad, "chains", None))
        mask = 1 if has_chain else 0
        for k in range(1, NUM_DRUM_LAYERS):
            if self._pad_layer_slot[g_pad][k] < NUM_SAMPLE_SLOTS:
                mask |= (1 << k)
        return mask

    def _sync_selected_pad_layers(self, force=True):
        """Send CC 92..95 LED states (0=off, 127=on) for all 4 drum layers of the selected pad."""
        if self._current_mode != MODE_DRUM or not force:
            return
        mask = self._get_pad_layers_active_mask()
        for k in range(NUM_DRUM_LAYERS):
            is_on = bool(mask & (1 << k))
            self._send_cc(CC_LAYER_BASE + k, 127 if is_on else 0)

    def _sync_selected_pad_sample_slot(self, force=True, layer_idx=None):
        if self._current_mode != MODE_DRUM:
            return
        if layer_idx is None:
            layer_idx = self._active_drum_layer
        layer_idx = max(0, min(NUM_DRUM_LAYERS - 1, int(layer_idx)))
        g_pad = self._active_pad_global_idx()

        ctrl = self._find_pad_sample_control()
        kind = ctrl[0]
        slot = 127
        color = 0

        if kind == "tndrumcell":
            pmap = ctrl[1]
            if "layer" in pmap:
                self._set_discrete_param(pmap["layer"], layer_idx, 6)
            mask = self._get_pad_layers_active_mask()
            if mask & (1 << layer_idx):
                slot = self._read_int_param(pmap["cell"], NUM_SAMPLE_SLOTS - 1)
                var_idx = self._read_int_param(pmap["var"], 127) if "var" in pmap else 0
                color = self._sample_color_for_variation(var_idx)
            else:
                slot = 127
                color = 0
        elif kind in ("sampler", "rack"):
            if layer_idx == 0:
                sel_val = self._read_int_param(ctrl[1], 127)
                slot = min(NUM_SAMPLE_SLOTS - 1, sel_val // 5)
                sub_var = sel_val % 5
                color = self._sample_color_for_variation(sub_var)
            else:
                slot = self._pad_layer_slot[g_pad][layer_idx]
                var_idx = self._pad_layer_var[g_pad][layer_idx]
                color = self._sample_color_for_variation(var_idx) if slot < NUM_SAMPLE_SLOTS else 0
        else:
            slot = self._pad_layer_slot[g_pad][layer_idx]
            var_idx = self._pad_layer_var[g_pad][layer_idx]
            color = self._sample_color_for_variation(var_idx) if slot < NUM_SAMPLE_SLOTS else 0

        if force:
            self._send_cc(CC_SAMPLE_SLOT, slot)
            self._send_cc(CC_SAMPLE_COLOR, color)

    def _sync_playhead_step(self, force=False):
        step_val = 127
        if self._current_mode == MODE_DRUM and self._song.is_playing and self._tracked_clip is not None:
            try:
                if getattr(self._tracked_clip, "is_playing", False):
                    pos = float(self._tracked_clip.playing_position)
                    if pos >= 0.0:
                        step_val = int(pos / self._step_beats()) % NUM_STEPS
            except Exception:
                step_val = 127

        if force or step_val != self._last_playhead_step:
            self._last_playhead_step = step_val
            self._send_cc(CC_PLAYHEAD_STEP, step_val)

    # -------------------------------------------------------------------------
    # Inbound ID75 -> Ableton Actions (UJAM Custom Toggles, Scale Root, Pad Select & Step Toggle)
    # -------------------------------------------------------------------------

    @staticmethod
    def _set_normalized_param(param, norm):
        if param is None or not getattr(param, "is_enabled", True):
            return
        try:
            lo = float(param.min)
            hi = float(param.max)
            if hi <= lo:
                return
            target = lo + float(norm) * (hi - lo)
            if getattr(param, "is_quantized", False):
                target = round(target)
            target = max(lo, min(hi, target))
            if abs(float(param.value) - target) > 1e-4:
                param.value = target
        except Exception:
            pass

    def _handle_ujam_custom_toggle(self, cc, val):
        """Map Ch 1 CC 80 (RISKY+PHR3) & CC 81 (RISKY+PHR5) to per-plugin toggles on the active UJAM track."""
        if self._current_mode != MODE_UJAM or self._tracked_track is None:
            return
        is_on = (val >= 64)
        for dev in self._iter_devices_readonly(getattr(self._tracked_track, "devices", [])):
            if not self._is_ujam_instrument(dev):
                continue
            params = getattr(dev, "parameters", None)
            if not params:
                continue
            name_low = ((getattr(dev, "name", "") or "") + " " + (getattr(dev, "class_display_name", "") or "")).lower()
            mapping = UJAM_TOGGLE_DEFAULT
            for pat, m in UJAM_TOGGLE_MAPPINGS:
                if pat in name_low:
                    mapping = m
                    break
            spec = mapping.get(cc)
            if not spec:
                continue
            target_name, norm_off, norm_on = spec
            norm = norm_on if is_on else norm_off
            for p in params:
                if (getattr(p, "name", "") or "").strip().lower() == target_name:
                    self._set_normalized_param(p, norm)
                    return

    def _handle_incoming_scale_lo(self, val):
        self._rx_scale_lo = int(val) & 0x3F

    def _handle_incoming_scale_hi(self, val):
        hi = int(val) & 0x3F
        lo = self._rx_scale_lo if self._rx_scale_lo is not None else (
            (self._last_scale_mask & 0x3F) if self._last_scale_mask >= 0 else (DEFAULT_SCALE_MASK & 0x3F)
        )
        mask = lo | (hi << 6)
        scale_name = self._find_scale_name_by_mask(mask)
        if not scale_name or not hasattr(self._song, "scale_name"):
            return
        self._suppress_scale_echo = True
        try:
            self._last_scale_mask = mask
            if self._song.scale_name != scale_name:
                self._song.scale_name = scale_name
            self._sync_all_ujam_keys()
        except Exception as exc:
            self.log_message("[ID75_Controller] set scale_name error (mask=0x%03X -> %s): %s" % (mask, scale_name, exc))
        finally:
            self._suppress_scale_echo = False

    def _handle_incoming_scale_root(self, val):
        if not (0 <= val <= 11):
            return
        if not hasattr(self._song, "root_note"):
            return
        self._suppress_root_echo = True
        try:
            # Record before assigning so Live's root_note listener won't echo back (no feedback loop)
            self._last_scale_root = val
            if int(self._song.root_note) != val:
                self._song.root_note = val
            self._sync_all_ujam_keys()
        except Exception as exc:
            self.log_message("[ID75_Controller] set root_note error (%d): %s" % (val, exc))
        finally:
            self._suppress_root_echo = False

    def _handle_incoming_drum_bars(self, val):
        """CC 88: val==0 decreases bars (8->4->2->1), val==127 increases bars (1->2->4->8)."""
        if self._current_mode != MODE_DRUM:
            return
        clip = self._ensure_editable_drum_clip()
        if clip is None:
            return

        cur_bars = self._get_current_clip_bars(clip)
        if val == 0:
            smaller = [b for b in DRUM_BAR_STEPS if b < cur_bars]
            new_bars = smaller[-1] if smaller else DRUM_BAR_STEPS[0]
        elif val == 127:
            larger = [b for b in DRUM_BAR_STEPS if b > cur_bars]
            new_bars = larger[0] if larger else DRUM_BAR_STEPS[-1]
        elif 1 <= val <= 8:
            new_bars = val
        else:
            return

        loop_start = float(getattr(clip, "loop_start", 0.0))
        old_beats = float(cur_bars) * 4.0
        new_beats = float(new_bars) * 4.0
        new_end = loop_start + new_beats

        self._suppress_clip_echo = True
        try:
            clip.looping = True
            clip.loop_end = new_end
            if hasattr(clip, "end_marker") and float(clip.end_marker) < new_end:
                clip.end_marker = new_end

            # When doubling loop (e.g. 1->2 or 2->4 bars) and second half is empty, duplicate first half!
            if new_bars == cur_bars * 2 and hasattr(clip, "get_notes_extended") and hasattr(clip, "add_new_notes"):
                existing_hi = clip.get_notes_extended(0, 128, loop_start + old_beats, old_beats)
                if len(existing_hi) == 0:
                    src_notes = clip.get_notes_extended(0, 128, loop_start, old_beats)
                    if len(src_notes) > 0:
                        dups = []
                        for n in src_notes:
                            dups.append(Live.Clip.MidiNoteSpecification(
                                pitch=int(n.pitch),
                                start_time=float(n.start_time) + old_beats,
                                duration=float(n.duration),
                                velocity=float(getattr(n, "velocity", 100.0)),
                                mute=bool(getattr(n, "mute", False)),
                                probability=float(getattr(n, "probability", 1.0)),
                                velocity_deviation=float(getattr(n, "velocity_deviation", 0.0)),
                            ))
                        clip.add_new_notes(tuple(dups))
        except Exception as exc:
            self.log_message("[ID75_Controller] set drum bars error (%d): %s" % (new_bars, exc))
        finally:
            self._suppress_clip_echo = False

        self._last_drum_bars = new_bars
        self._send_cc(CC_DRUM_BARS, new_bars)
        self._sync_selected_pad_steps(force=True, sync_plocks=True)

    def _handle_incoming_drum_clip(self, val):
        """CC 89: val==0 previous clip slot, val==127 next clip slot (auto-creates looping clip if empty)."""
        if self._current_mode != MODE_DRUM or self._tracked_track is None:
            return
        track = self._tracked_track
        slots = getattr(track, "clip_slots", [])
        if not slots:
            return

        cur_idx = self._get_active_clip_slot_index()
        if val == 0:
            target_idx = max(0, cur_idx - 1)
        elif val == 127:
            target_idx = cur_idx + 1
            if target_idx >= len(slots):
                try:
                    if hasattr(self._song, "create_scene"):
                        self._song.create_scene(-1)
                        slots = getattr(track, "clip_slots", [])
                except Exception:
                    pass
                target_idx = min(len(slots) - 1, target_idx)
        else:
            return

        slot = slots[target_idx]
        bars = self._get_current_clip_bars()
        clip_beats = float(bars) * 4.0

        try:
            if not slot.has_clip:
                slot.create_clip(clip_beats)
                clip = slot.clip
                clip.looping = True
                clip.loop_start = 0.0
                clip.loop_end = clip_beats
                if hasattr(clip, "end_marker"):
                    clip.end_marker = clip_beats
            clip = slot.clip
            scenes = list(self._song.scenes)
            if 0 <= target_idx < len(scenes):
                self._song.view.selected_scene = scenes[target_idx]
            self._song.view.detail_clip = clip
            if hasattr(slot, "fire"):
                slot.fire()
        except Exception as exc:
            self.log_message("[ID75_Controller] drum clip switch error (slot %d): %s" % (target_idx, exc))
            return

        # Rebind directly to the target clip & full-sync grid, bars, color & P-locks
        self._bind_active_drum_clip(force_sync=True)

    def _handle_incoming_drum_bank(self, val):
        """CC 90: 0=Page 1 (pads 0..7), 1=Page 2 (pads 8..15)."""
        if self._current_mode != MODE_DRUM:
            return
        new_bank = 1 if val >= 1 else 0
        self._drum_bank = new_bank
        self._active_drum_layer = 0

        # Highlight pad in Ableton's Drum Rack UI
        pad = self._get_selected_drum_pad()
        if pad is not None and self._tracked_drum_rack is not None:
            try:
                self._tracked_drum_rack.view.selected_drum_pad = pad
            except Exception:
                pass

        self._attach_pad_vol_listener()
        self._send_cc(CC_DRUM_BANK, self._drum_bank)
        self._sync_loaded_drum_pads(force=True)
        self._send_cc(CC_SELECTED_PAD, self._selected_pad)
        self._sync_selected_pad_steps(force=True, sync_plocks=True)
        self._sync_selected_pad_vol(force=True)
        self._sync_selected_pad_layers(force=True)
        self._sync_selected_pad_sample_slot(force=True, layer_idx=0)

    def _handle_incoming_drum_res(self, val):
        """CC 91: 0=1/16, 1=1/8, 2=1/32, 3=1/16T."""
        if not (0 <= val < len(STEP_RES_BEATS)):
            return
        self._drum_res = val
        self._send_cc(CC_DRUM_RES, self._drum_res)
        if self._current_mode == MODE_DRUM:
            self._sync_selected_pad_steps(force=True, sync_plocks=True)
            self._sync_playhead_step(force=True)

    def _handle_incoming_pad_select(self, pad_idx):
        if pad_idx >= NUM_PADS:
            return
        self._selected_pad = pad_idx
        self._active_drum_layer = 0

        # Also highlight the pad in Ableton's Drum Rack UI if present
        pad = self._get_selected_drum_pad()
        if pad is not None and self._tracked_drum_rack is not None:
            try:
                self._tracked_drum_rack.view.selected_drum_pad = pad
            except Exception:
                pass

        self._attach_pad_vol_listener()
        self._send_cc(CC_SELECTED_PAD, self._selected_pad)
        if self._current_mode == MODE_DRUM:
            self._bind_active_drum_clip(force_sync=False)
            self._sync_selected_pad_steps(force=True, sync_plocks=True)
            self._sync_selected_pad_vol(force=True)
            self._sync_selected_pad_layers(force=True)
            self._sync_selected_pad_sample_slot(force=True, layer_idx=0)

    def _handle_incoming_drum_layer(self, layer_idx, val):
        """CC 92..95: 2x2 Drum Layer buttons for the selected pad.
          val == 127: Layer k held -> route CC 96 to Layer k, echo Layer k's CC 96 + CC 97.
          val == 0  : Layer k released -> route CC 96 back to Layer 0, echo Layer 0's CC 96 + CC 97.
          val == 64 : Triple-tap clear/reset on Layer k (clear L1..3; reset Main L0 to default).
        """
        if self._current_mode != MODE_DRUM or not (0 <= layer_idx < NUM_DRUM_LAYERS):
            return

        ctrl = self._find_pad_sample_control()
        kind = ctrl[0]

        if val == 127:
            self._active_drum_layer = layer_idx
            self._sync_selected_pad_sample_slot(force=True, layer_idx=layer_idx)
        elif val == 0:
            self._active_drum_layer = 0
            self._sync_selected_pad_sample_slot(force=True, layer_idx=0)
        elif val == 64:
            if layer_idx == 0:
                # Reset Main Layer 0 to default sample
                default_slot = DEFAULT_MAIN_SAMPLE_SLOT
                if kind == "tndrumcell":
                    pmap = ctrl[1]
                    if "layer" in pmap:
                        self._set_discrete_param(pmap["layer"], 0, 6)
                    if "enabled" in pmap:
                        self._set_discrete_param(pmap["enabled"], 1, 2)
                    self._set_discrete_param(pmap["cell"], default_slot, NUM_SAMPLE_SLOTS)
                    if "var" in pmap:
                        self._set_discrete_param(pmap["var"], 0, 128)
                elif kind in ("sampler", "rack"):
                    default_slot = 0
                    self._set_discrete_param(ctrl[1], 0, 128)
                g_pad = self._active_pad_global_idx()
                self._pad_layer_slot[g_pad][0] = default_slot
                self._pad_layer_var[g_pad][0] = 0
                self._send_cc(CC_LAYER_BASE, 127)
                self._send_cc(CC_SAMPLE_SLOT, default_slot)
                self._send_cc(CC_SAMPLE_COLOR, 0)
            else:
                # Clear override Layer 1..3
                if kind == "tndrumcell":
                    pmap = ctrl[1]
                    if "layer" in pmap:
                        self._set_discrete_param(pmap["layer"], layer_idx, 6)
                    if "enabled" in pmap:
                        self._set_discrete_param(pmap["enabled"], 0, 2)
                    if "layer" in pmap and self._active_drum_layer != layer_idx:
                        self._set_discrete_param(pmap["layer"], self._active_drum_layer, 6)
                g_pad = self._active_pad_global_idx()
                self._pad_layer_slot[g_pad][layer_idx] = 127
                self._pad_layer_var[g_pad][layer_idx] = 0
                self._send_cc(CC_LAYER_BASE + layer_idx, 0)
                if self._active_drum_layer == layer_idx:
                    self._send_cc(CC_SAMPLE_SLOT, 127)
                    self._send_cc(CC_SAMPLE_COLOR, 0)

    def _handle_incoming_drum_vol(self, val):
        """CC 98 (0..6): Set mixer volume of the currently selected Drum Rack pad chain."""
        if not (0 <= val < len(DRUM_VOL_LEVELS)):
            return
        vol_param = self._get_selected_pad_vol_param()
        if vol_param is None:
            return
        self._suppress_vol_echo = True
        try:
            self._last_pad_vol_idx = val
            target = DRUM_VOL_LEVELS[val]
            if abs(float(vol_param.value) - target) > 1e-4:
                vol_param.value = target
        except Exception as exc:
            self.log_message("[ID75_Controller] set pad vol error (%d): %s" % (val, exc))
        finally:
            self._suppress_vol_echo = False

    def _handle_incoming_sample_slot(self, slot):
        """CC 96 (0..24): Select 5x5 drum sample slot for active pad & active layer (0..3); repeat press cycles variation."""
        if self._current_mode != MODE_DRUM or not (0 <= slot < NUM_SAMPLE_SLOTS):
            return
        layer_idx = self._active_drum_layer
        ctrl = self._find_pad_sample_control()
        kind = ctrl[0]
        new_var = 0

        if kind == "tndrumcell":
            pmap = ctrl[1]
            if "layer" in pmap:
                self._set_discrete_param(pmap["layer"], layer_idx, 6)
            was_enabled = bool(self._get_pad_layers_active_mask() & (1 << layer_idx))
            p_cell = pmap["cell"]
            p_var = pmap.get("var")
            cur_slot = self._read_int_param(p_cell, NUM_SAMPLE_SLOTS - 1)
            cur_var = self._read_int_param(p_var, 127) if p_var is not None else 0
            if was_enabled and slot == cur_slot:
                new_var = (cur_var + 1) % 128
            else:
                new_var = 0
                self._set_discrete_param(p_cell, slot, NUM_SAMPLE_SLOTS)
            if p_var is not None:
                self._set_discrete_param(p_var, new_var, 128)
            if not was_enabled and "enabled" in pmap:
                self._set_discrete_param(pmap["enabled"], 1, 2)
        elif kind in ("sampler", "rack") and layer_idx == 0:
            p_sel = ctrl[1]
            cur_sel = self._read_int_param(p_sel, 127)
            cur_slot = min(NUM_SAMPLE_SLOTS - 1, cur_sel // 5)
            cur_var = cur_sel % 5
            new_var = (cur_var + 1) % 5 if slot == cur_slot else 0
            target_sel = min(127, slot * 5 + new_var)
            self._set_discrete_param(p_sel, target_sel, 128)
        else:
            g_pad = self._active_pad_global_idx()
            cur_slot = self._pad_layer_slot[g_pad][layer_idx]
            cur_var = self._pad_layer_var[g_pad][layer_idx]
            new_var = (cur_var + 1) % 128 if slot == cur_slot else 0

        g_pad = self._active_pad_global_idx()
        self._pad_layer_slot[g_pad][layer_idx] = slot
        self._pad_layer_var[g_pad][layer_idx] = new_var
        self._send_cc(CC_SAMPLE_SLOT, slot)
        self._send_cc(CC_SAMPLE_COLOR, self._sample_color_for_variation(new_var))
        self._send_cc(CC_LAYER_BASE + layer_idx, 127)

    def _ensure_editable_drum_clip(self):
        clip = self._find_active_drum_clip()
        if clip is not None:
            self._bind_active_drum_clip(force_sync=False)
            return clip

        track = self._tracked_track
        if track is None or not getattr(track, "has_midi_input", False):
            return None

        slots = getattr(track, "clip_slots", [])
        target_slot = None

        # Prefer currently selected scene slot if empty
        try:
            scenes = list(self._song.scenes)
            sel_scene = self._song.view.selected_scene
            if sel_scene in scenes:
                s_idx = scenes.index(sel_scene)
                if 0 <= s_idx < len(slots) and not slots[s_idx].has_clip:
                    target_slot = slots[s_idx]
        except Exception:
            pass

        if target_slot is None:
            for slot in slots:
                if not slot.has_clip:
                    target_slot = slot
                    break

        if target_slot is None:
            return None

        try:
            target_slot.create_clip(DEFAULT_CLIP_BEATS)
            clip = target_slot.clip
            clip.looping = True
            clip.loop_start = 0.0
            clip.loop_end = DEFAULT_CLIP_BEATS
            self._song.view.detail_clip = clip
            self._bind_active_drum_clip(force_sync=False, suppress_sync=True)
            return clip
        except Exception as exc:
            self.log_message("[ID75_Controller] create_clip error: %s" % exc)
            return None

    def _find_notes_at_step(self, clip, pitch, step):
        """Find all Live 12 extended notes on pitch whose nearest step grid matches step (0..31)."""
        sb = self._step_beats()
        loop_beats = self._clip_loop_beats(clip)
        window_beats = NUM_STEPS * sb
        matches = []
        for n in self._get_pad_notes_extended(clip, pitch):
            st = float(n.start_time)
            if st >= window_beats and st <= (loop_beats - 0.5 * sb):
                continue
            s, offset = self._note_to_step_and_offset(st, loop_beats)
            if s == step and abs(offset) <= (0.49 * sb):
                matches.append(n)
        return matches

    def _handle_incoming_step_on(self, step):
        """CC 108 (0..31): Explicit Step ON — ensure a note exists at step (never deletes existing)."""
        if step >= NUM_STEPS:
            return
        if self._current_mode != MODE_DRUM:
            self._evaluate_track_mode(force_send=False)
            if self._current_mode != MODE_DRUM:
                return

        clip = self._ensure_editable_drum_clip()
        if clip is None:
            return

        pitch = self._active_pad_pitch()
        sb = self._step_beats()
        step_start = step * sb

        self._suppress_clip_echo = True
        try:
            if hasattr(clip, "get_notes_extended"):
                existing = self._find_notes_at_step(clip, pitch, step)
                if len(existing) == 0:
                    needed_end = max(DEFAULT_CLIP_BEATS, math.ceil((step_start + sb) / 4.0) * 4.0)
                    if step_start + sb > getattr(clip, "loop_end", DEFAULT_CLIP_BEATS):
                        try:
                            clip.loop_end = needed_end
                            if hasattr(clip, "end_marker") and clip.end_marker < needed_end:
                                clip.end_marker = needed_end
                        except Exception:
                            pass
                    spec = Live.Clip.MidiNoteSpecification(
                        pitch=int(pitch),
                        start_time=step_start,
                        duration=sb,
                        velocity=STEP_VEL_LEVELS[DEFAULT_STEP_VEL_IDX],
                        mute=False,
                    )
                    clip.add_new_notes((spec,))
            else:
                win_start = max(0.0, step_start - 0.48 * sb)
                win_span = (step_start + 0.48 * sb) - win_start
                existing = clip.get_notes(win_start, int(pitch), win_span, 1)
                if len(existing) == 0:
                    needed_end = max(DEFAULT_CLIP_BEATS, math.ceil((step_start + sb) / 4.0) * 4.0)
                    if step_start + sb > getattr(clip, "loop_end", DEFAULT_CLIP_BEATS):
                        try:
                            clip.loop_end = needed_end
                        except Exception:
                            pass
                    clip.set_notes(((int(pitch), step_start, sb, 100, False),))
        except Exception as exc:
            self.log_message("[ID75_Controller] step ON error (step %d): %s" % (step, exc))
        finally:
            self._suppress_clip_echo = False

    def _handle_incoming_step_off(self, step):
        """CC 109 (0..31): Explicit Step OFF — remove any note belonging to step (nearest step grid)."""
        if step >= NUM_STEPS or self._current_mode != MODE_DRUM:
            return
        clip = self._find_active_drum_clip()
        if clip is None:
            return

        pitch = self._active_pad_pitch()
        sb = self._step_beats()
        self._suppress_clip_echo = True
        try:
            if hasattr(clip, "get_notes_extended"):
                matches = self._find_notes_at_step(clip, pitch, step)
                if matches:
                    if hasattr(clip, "remove_notes_by_id"):
                        clip.remove_notes_by_id([n.note_id for n in matches])
                    else:
                        for n in matches:
                            clip.remove_notes_extended(int(pitch), 1, max(0.0, float(n.start_time) - 0.005), 0.01)
            else:
                step_start = step * sb
                win_start = max(0.0, step_start - 0.48 * sb)
                win_span = (step_start + 0.48 * sb) - win_start
                clip.remove_notes(win_start, int(pitch), win_span, 1)
        except Exception as exc:
            self.log_message("[ID75_Controller] step OFF error (step %d): %s" % (step, exc))
        finally:
            self._suppress_clip_echo = False

    def _handle_incoming_step_select(self, val):
        """CC 115: Select target step (0..31) or 127 (all active steps) for subsequent P-lock CCs 116..119."""
        if val < NUM_STEPS or val == 127:
            self._plock_target_step = val

    def _get_plock_target_notes(self, clip, pitch):
        if clip is None or not hasattr(clip, "get_notes_extended"):
            return []
        if self._plock_target_step == 127:
            return [n for n in self._get_pad_notes_extended(clip, pitch) if not getattr(n, "mute", False)]
        if 0 <= self._plock_target_step < NUM_STEPS:
            return self._find_notes_at_step(clip, pitch, self._plock_target_step)
        return []

    def _apply_plock(self, mutator):
        if self._current_mode != MODE_DRUM:
            return
        clip = self._find_active_drum_clip()
        if clip is None or not hasattr(clip, "apply_note_modifications"):
            return
        pitch = self._active_pad_pitch()
        targets = self._get_plock_target_notes(clip, pitch)
        if not targets:
            return
        loop_beats = self._clip_loop_beats(clip)
        self._suppress_clip_echo = True
        try:
            for n in targets:
                mutator(n, clip, loop_beats)
            clip.apply_note_modifications(targets)
        except Exception as exc:
            self.log_message("[ID75_Controller] apply_note_modifications error: %s" % exc)
        finally:
            self._suppress_clip_echo = False

    def _handle_incoming_plock_timing(self, val):
        """CC 116 (1..127): Proportional micro-timing around step grid; 64=on-grid, offset=((val-64)/150.0)*step_beats."""
        if val < 1:
            return
        sb = self._step_beats()
        offset_beats = ((float(val) - float(DEFAULT_STEP_TIMING_CC)) / TIMING_STEP_SCALE) * sb

        def mutate(note, clip, loop_beats):
            step, _ = self._note_to_step_and_offset(note.start_time, loop_beats)
            new_start = (step * sb) + offset_beats
            if new_start < 0.0:
                if getattr(clip, "looping", True) and loop_beats > sb:
                    new_start = loop_beats + new_start
                else:
                    new_start = 0.0
            note.start_time = new_start

        self._apply_plock(mutate)

    def _handle_incoming_plock_vel(self, val):
        """CC 117 (0..6): Per-step MIDI velocity."""
        if not (0 <= val < len(STEP_VEL_LEVELS)):
            return
        vel = STEP_VEL_LEVELS[val]
        self._apply_plock(lambda note, _c, _lb: setattr(note, "velocity", vel))

    def _handle_incoming_plock_prob(self, val):
        """CC 118 (0..6): Live 12 per-note probability."""
        if not (0 <= val < len(STEP_PROB_LEVELS)):
            return
        prob = STEP_PROB_LEVELS[val]
        self._apply_plock(lambda note, _c, _lb: setattr(note, "probability", prob))

    def _handle_incoming_plock_vel_dev(self, val):
        """CC 119 (0..6): Live 12 per-note velocity_deviation."""
        if not (0 <= val < len(STEP_VEL_DEV_LEVELS)):
            return
        vdev = STEP_VEL_DEV_LEVELS[val]
        self._apply_plock(lambda note, _c, _lb: setattr(note, "velocity_deviation", vdev))

    def _handle_incoming_clear_pad(self):
        if self._current_mode != MODE_DRUM or self._tracked_clip is None:
            return
        pitch = self._active_pad_pitch()
        self._suppress_clip_echo = True
        try:
            span = max(DEFAULT_CLIP_BEATS, self._clip_loop_beats(self._tracked_clip), NUM_STEPS * self._step_beats())
            if hasattr(self._tracked_clip, "remove_notes_extended"):
                self._tracked_clip.remove_notes_extended(
                    int(pitch),
                    1,
                    0.0,
                    span,
                )
            else:
                self._tracked_clip.remove_notes(0.0, int(pitch), span, 1)
        except Exception as exc:
            self.log_message("[ID75_Controller] clear pad error: %s" % exc)
        finally:
            self._suppress_clip_echo = False
        self._send_cc(CC_CLEAR_STEPS, 0)
        self._sync_selected_pad_steps(force=True)

    # -------------------------------------------------------------------------
    # 12x4 Session View Clip Launcher Mode (MODE_CLIP_LAUNCHER = 3, CC 79..87)
    # -------------------------------------------------------------------------

    def _get_visible_tracks(self):
        v = getattr(self._song, "visible_tracks", None)
        if v is not None:
            return list(v)
        return list(getattr(self._song, "tracks", []))

    def _clamp_clip_offsets(self):
        tracks = self._get_visible_tracks()
        scenes = list(getattr(self._song, "scenes", []))
        max_t = max(0, len(tracks) - CLIP_GRID_COLS)
        max_s = max(0, len(scenes) - CLIP_GRID_ROWS)
        self._clip_track_offset = max(0, min(max_t, self._clip_track_offset))
        self._clip_scene_offset = max(0, min(max_s, self._clip_scene_offset))

    def _update_session_highlight(self):
        try:
            if hasattr(self._c_instance, "set_session_highlight"):
                self._c_instance.set_session_highlight(
                    self._clip_track_offset, self._clip_scene_offset, CLIP_GRID_COLS, CLIP_GRID_ROWS, False
                )
        except Exception:
            pass

    def _hide_session_highlight(self):
        try:
            if hasattr(self._c_instance, "set_session_highlight"):
                self._c_instance.set_session_highlight(-1, -1, -1, -1, False)
        except Exception:
            pass

    @staticmethod
    def _rgb_to_cc_hue(color_val):
        """Convert Ableton 24-bit 0xRRGGBB color to CC 82 hue (0=default cyan/white, 1..127=HSV hue)."""
        if color_val is None:
            return 0
        try:
            col_int = int(color_val) & 0xFFFFFF
            r = ((col_int >> 16) & 0xFF) / 255.0
            g = ((col_int >> 8) & 0xFF) / 255.0
            b = (col_int & 0xFF) / 255.0
            h, s, v = colorsys.rgb_to_hsv(r, g, b)
            if s >= 0.12 and v >= 0.10:
                return 1 + int(round(h * 126.0))
        except Exception:
            pass
        return 0

    @staticmethod
    def _get_clip_slot_state(slot):
        """Return CC 81 clip state: 0=empty, 1=stopped, 2=playing, 3=trig-play, 4=recording, 5=trig-rec."""
        if slot is None:
            return 0
        if getattr(slot, "has_clip", False):
            clip = slot.clip
            if getattr(clip, "is_recording", False):
                return 4
            if getattr(clip, "is_triggered", False):
                if getattr(clip, "will_record_on_start", False) or getattr(slot, "will_record_on_start", False):
                    return 5
                return 3
            if getattr(clip, "is_playing", False):
                return 2
            return 1
        if getattr(slot, "is_triggered", False):
            if getattr(slot, "will_record_on_start", False):
                return 5
            return 3
        return 0

    def _cl_add_listener(self, obj, has_name, add_name, rem_name, cb, bucket=None):
        try:
            if hasattr(obj, has_name) and hasattr(obj, add_name):
                if not getattr(obj, has_name)(cb):
                    getattr(obj, add_name)(cb)
                    entry = (obj, has_name, rem_name, cb)
                    if bucket is not None:
                        bucket.append(entry)
                    else:
                        self._cl_listeners.append(entry)
        except Exception:
            pass

    def _detach_cl_slot_clip_listeners(self, key):
        entries = self._cl_slot_clip_listeners.pop(key, [])
        for obj, has_name, rem_name, cb in entries:
            try:
                if hasattr(obj, has_name) and getattr(obj, has_name)(cb):
                    getattr(obj, rem_name)(cb)
            except Exception:
                pass

    def _detach_clip_launcher_listeners(self):
        for key in list(self._cl_slot_clip_listeners.keys()):
            self._detach_cl_slot_clip_listeners(key)
        for obj, has_name, rem_name, cb in self._cl_listeners:
            try:
                if hasattr(obj, has_name) and getattr(obj, has_name)(cb):
                    getattr(obj, rem_name)(cb)
            except Exception:
                pass
        self._cl_listeners = []

    def _bind_cl_clip_listeners(self, row, col, slot):
        key = (row, col)
        self._detach_cl_slot_clip_listeners(key)
        if slot is None or not getattr(slot, "has_clip", False):
            return
        clip = slot.clip
        bucket = []
        cb = lambda r=row, c=col, s=slot: self._send_clip_slot_update(r, c, s)
        self._cl_add_listener(clip, "playing_status_has_listener", "add_playing_status_listener", "remove_playing_status_listener", cb, bucket)
        self._cl_add_listener(clip, "color_has_listener", "add_color_listener", "remove_color_listener", cb, bucket)
        if bucket:
            self._cl_slot_clip_listeners[key] = bucket

    def _attach_clip_launcher_listeners(self):
        self._detach_clip_launcher_listeners()
        tracks = self._get_visible_tracks()
        scenes = list(getattr(self._song, "scenes", []))

        # Scene color listeners (4 visible scenes)
        for row in range(CLIP_GRID_ROWS):
            s_idx = self._clip_scene_offset + row
            if s_idx >= len(scenes):
                break
            sc = scenes[s_idx]
            cb_sc = lambda r=row, scene=sc: self._send_scene_color(r, scene)
            self._cl_add_listener(sc, "color_has_listener", "add_color_listener", "remove_color_listener", cb_sc)

        # Visible track & 12x4 clip slot listeners
        for col in range(CLIP_GRID_COLS):
            t_idx = self._clip_track_offset + col
            if t_idx >= len(tracks):
                break
            tr = tracks[t_idx]
            self._cl_add_listener(tr, "mute_has_listener", "add_mute_listener", "remove_mute_listener",
                                  lambda: self._sync_clip_launcher_track_flags(0))
            self._cl_add_listener(tr, "solo_has_listener", "add_solo_listener", "remove_solo_listener",
                                  lambda: self._sync_clip_launcher_track_flags(1))
            if getattr(tr, "can_be_armed", False):
                self._cl_add_listener(tr, "arm_has_listener", "add_arm_listener", "remove_arm_listener",
                                      lambda: self._sync_clip_launcher_track_flags(2))
            self._cl_add_listener(tr, "playing_slot_index_has_listener", "add_playing_slot_index_listener", "remove_playing_slot_index_listener",
                                  lambda: self._sync_clip_launcher_track_flags(3))
            cb_tc = lambda c=col, track=tr: self._send_track_color(c, track)
            self._cl_add_listener(tr, "color_has_listener", "add_color_listener", "remove_color_listener", cb_tc)

            slots = getattr(tr, "clip_slots", [])
            for row in range(CLIP_GRID_ROWS):
                s_idx = self._clip_scene_offset + row
                if s_idx >= len(slots):
                    break
                slot = slots[s_idx]
                def _on_has_clip(r=row, c=col, s=slot):
                    self._bind_cl_clip_listeners(r, c, s)
                    self._send_clip_slot_update(r, c, s)
                cb_ps = lambda r=row, c=col, s=slot: self._send_clip_slot_update(r, c, s)
                self._cl_add_listener(slot, "has_clip_has_listener", "add_has_clip_listener", "remove_has_clip_listener", _on_has_clip)
                self._cl_add_listener(slot, "playing_status_has_listener", "add_playing_status_listener", "remove_playing_status_listener", cb_ps)
                self._bind_cl_clip_listeners(row, col, slot)

    def _sync_transport_flags(self, force=False):
        flags = 0
        try:
            if getattr(self._song, "is_playing", False):
                flags |= 1
            if getattr(self._song, "session_record", False):
                flags |= 2
        except Exception:
            pass
        if force or flags != self._last_transport_flags:
            self._last_transport_flags = flags
            if self._current_mode == MODE_CLIP_LAUNCHER or force:
                self._send_cc(CC_TRANSPORT, flags)

    def _send_clip_slot_update(self, row, col, slot):
        if self._current_mode != MODE_CLIP_LAUNCHER:
            return
        idx = (row * CLIP_GRID_COLS) + col
        state = self._get_clip_slot_state(slot)
        hue = self._rgb_to_cc_hue(getattr(slot.clip, "color", None)) if (slot is not None and getattr(slot, "has_clip", False)) else 0
        self._send_cc(CC_CLIP_INDEX, idx)
        self._send_cc(CC_CLIP_STATE, state)
        if state > 0:
            self._send_cc(CC_CLIP_COLOR, hue)

    def _send_scene_color(self, row, scene):
        if self._current_mode != MODE_CLIP_LAUNCHER:
            return
        hue = self._rgb_to_cc_hue(getattr(scene, "color", None)) if scene is not None else 0
        self._send_cc(CC_CLIP_INDEX, 48 + row)
        self._send_cc(CC_CLIP_COLOR, hue)

    def _send_track_color(self, col, track):
        if self._current_mode != MODE_CLIP_LAUNCHER:
            return
        hue = self._rgb_to_cc_hue(getattr(track, "color", None)) if track is not None else 0
        self._send_cc(CC_CLIP_INDEX, 52 + col)
        self._send_cc(CC_CLIP_COLOR, hue)

    def _sync_clip_launcher_track_flags(self, kind):
        """Send 12-bit track bitmask via CC 86 (bits 0..6) & CC 87 (kind<<5 | bits 7..11)."""
        if self._current_mode != MODE_CLIP_LAUNCHER:
            return
        tracks = self._get_visible_tracks()
        mask = 0
        for col in range(CLIP_GRID_COLS):
            t_idx = self._clip_track_offset + col
            if t_idx >= len(tracks):
                break
            tr = tracks[t_idx]
            active = False
            if kind == 0:
                active = bool(getattr(tr, "mute", False))
            elif kind == 1:
                active = bool(getattr(tr, "solo", False))
            elif kind == 2:
                active = bool(getattr(tr, "can_be_armed", False) and getattr(tr, "arm", False))
            elif kind == 3:
                active = (getattr(tr, "playing_slot_index", -1) >= 0)
            if active:
                mask |= (1 << col)
        self._send_cc(CC_CLIP_FLG_LO, mask & 0x7F)
        self._send_cc(CC_CLIP_FLG_HI, ((kind & 0x03) << 5) | ((mask >> 7) & 0x1F))

    def _sync_clip_launcher_full(self):
        if self._current_mode != MODE_CLIP_LAUNCHER:
            return
        self._sync_transport_flags(force=True)
        # Bulk clear all 48 clip states & colors before full redraw
        self._send_cc(CC_CLIP_STATE, 127)

        tracks = self._get_visible_tracks()
        scenes = list(getattr(self._song, "scenes", []))

        for col in range(CLIP_GRID_COLS):
            t_idx = self._clip_track_offset + col
            if t_idx >= len(tracks):
                break
            tr = tracks[t_idx]
            self._send_track_color(col, tr)
            slots = getattr(tr, "clip_slots", [])
            for row in range(CLIP_GRID_ROWS):
                s_idx = self._clip_scene_offset + row
                if s_idx >= len(slots):
                    break
                slot = slots[s_idx]
                state = self._get_clip_slot_state(slot)
                if state > 0:
                    self._send_clip_slot_update(row, col, slot)

        for row in range(CLIP_GRID_ROWS):
            s_idx = self._clip_scene_offset + row
            if s_idx >= len(scenes):
                break
            self._send_scene_color(row, scenes[s_idx])

        for kind in range(4):
            self._sync_clip_launcher_track_flags(kind)

    def _enter_clip_launcher_sync(self):
        self._clamp_clip_offsets()
        self._update_session_highlight()
        self._attach_clip_launcher_listeners()
        self._sync_clip_launcher_full()

    def _handle_incoming_clip_fire(self, val):
        """CC 80 (0..47): Fire clip slot (row=val//12, col=val%12) in visible 12x4 window."""
        if val >= (CLIP_GRID_COLS * CLIP_GRID_ROWS):
            return
        row = val // CLIP_GRID_COLS
        col = val % CLIP_GRID_COLS
        tracks = self._get_visible_tracks()
        t_idx = self._clip_track_offset + col
        s_idx = self._clip_scene_offset + row
        if 0 <= t_idx < len(tracks):
            slots = getattr(tracks[t_idx], "clip_slots", [])
            if 0 <= s_idx < len(slots):
                slots[s_idx].fire()

    def _handle_incoming_clip_scene(self, val):
        """CC 83 (0..3): Fire visible scene (scene_offset + val)."""
        if val >= CLIP_GRID_ROWS:
            return
        scenes = list(getattr(self._song, "scenes", []))
        s_idx = self._clip_scene_offset + val
        if 0 <= s_idx < len(scenes):
            scenes[s_idx].fire()

    def _handle_incoming_clip_track_action(self, val):
        """CC 84 (0..59): act=val//12 (0=Stop,1=Mute,2=Solo,3=Arm,4=Select), col=val%12."""
        act = val // CLIP_GRID_COLS
        col = val % CLIP_GRID_COLS
        tracks = self._get_visible_tracks()
        t_idx = self._clip_track_offset + col
        if not (0 <= t_idx < len(tracks)):
            return
        tr = tracks[t_idx]
        if act == 0:
            if hasattr(tr, "stop_all_clips"):
                tr.stop_all_clips()
        elif act == 1:
            tr.mute = not bool(getattr(tr, "mute", False))
        elif act == 2:
            tr.solo = not bool(getattr(tr, "solo", False))
        elif act == 3:
            if getattr(tr, "can_be_armed", False):
                tr.arm = not bool(getattr(tr, "arm", False))
        elif act == 4:
            self._song.view.selected_track = tr

    def _handle_incoming_clip_nav(self, val):
        """CC 85: 0=SceneUp, 1=SceneDn, 2=TrackLeft, 3=TrackRight, 4=Play/Stop, 5=SessionRec, 6=StopAll."""
        if val in (0, 1, 2, 3):
            if val == 0:
                self._clip_scene_offset -= 1
            elif val == 1:
                self._clip_scene_offset += 1
            elif val == 2:
                self._clip_track_offset -= 1
            elif val == 3:
                self._clip_track_offset += 1
            self._clamp_clip_offsets()
            if self._current_mode == MODE_CLIP_LAUNCHER:
                self._enter_clip_launcher_sync()
        elif val == 4:
            self._song.is_playing = not bool(getattr(self._song, "is_playing", False))
        elif val == 5:
            if hasattr(self._song, "session_record"):
                self._song.session_record = not bool(getattr(self._song, "session_record", False))
        elif val == 6:
            if hasattr(self._song, "stop_all_clips"):
                self._song.stop_all_clips()

    # -------------------------------------------------------------------------
    # Hybrid Multi-Track Playback LED Feedback (No-M4L Baseline + M4L LED Tap)
    # -------------------------------------------------------------------------

    def _open_led_tap_socket(self):
        self._close_led_tap_socket()
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            sock.bind(("127.0.0.1", LED_TAP_UDP_PORT))
            sock.setblocking(False)
            self._led_tap_sock = sock
        except Exception:
            self._led_tap_sock = None

    def _close_led_tap_socket(self):
        if self._led_tap_sock is not None:
            try:
                self._led_tap_sock.close()
            except Exception:
                pass
            self._led_tap_sock = None

    def _detach_feedback_track_color_listeners(self):
        for tr, cb in self._fb_track_color_listeners:
            try:
                if hasattr(tr, "color_has_listener") and tr.color_has_listener(cb):
                    tr.remove_color_listener(cb)
            except Exception:
                pass
        self._fb_track_color_listeners = []

    def _attach_feedback_track_color_listeners(self):
        self._detach_feedback_track_color_listeners()
        tracks = self._get_visible_tracks()
        for t_idx in range(min(NUM_FEEDBACK_TRACKS, len(tracks))):
            tr = tracks[t_idx]
            cb = lambda idx=t_idx, track=tr: self._send_feedback_track_color(idx, track)
            try:
                if hasattr(tr, "color_has_listener") and not tr.color_has_listener(cb):
                    tr.add_color_listener(cb)
                    self._fb_track_color_listeners.append((tr, cb))
            except Exception:
                pass

    def _send_feedback_track_color(self, track_idx, track):
        if not (0 <= track_idx < NUM_FEEDBACK_TRACKS):
            return
        hue = self._rgb_to_cc_hue(getattr(track, "color", None)) if track is not None else 0
        self._send_cc(CC_CLIP_INDEX, 52 + track_idx)
        self._send_cc(CC_CLIP_COLOR, hue)

    def _sync_all_feedback_track_colors(self):
        tracks = self._get_visible_tracks()
        for t_idx in range(min(NUM_FEEDBACK_TRACKS, len(tracks))):
            self._send_feedback_track_color(t_idx, tracks[t_idx])

    def _clear_track_feedback_notes(self, track_idx):
        if not (0 <= track_idx < NUM_FEEDBACK_TRACKS):
            return
        self._fb_active_notes[track_idx].clear()
        status = 0xB0 | (1 + track_idx)  # MIDI Ch 2..13 CC 123 = All Notes Off
        try:
            self._send_midi((status, CC_ALL_NOTES_OFF, 0))
        except Exception:
            pass

    def _clear_all_feedback_notes(self):
        for s in self._fb_active_notes:
            s.clear()
        self._send_cc(CC_ALL_NOTES_OFF, 0)  # 0xBF 123 0 clears all 12 feedback tracks

    def _track_has_drum_rack(self, track):
        for dev in self._iter_devices_readonly(getattr(track, "devices", [])):
            if self._is_drum_rack(dev):
                return True
        return False

    def _track_has_active_led_tap(self, track):
        """Return True if track has an enabled [TN] ID75 LED Tap device whose Mode != Off."""
        for dev in self._iter_devices_readonly(getattr(track, "devices", [])):
            name_low = (getattr(dev, "name", "") or "").lower()
            if LED_TAP_NAME_SUB not in name_low:
                continue
            params = getattr(dev, "parameters", None) or []
            dev_on = True
            mode_on = True
            for p in params:
                pn = (getattr(p, "name", "") or "").strip().lower()
                if pn == "device on":
                    dev_on = (float(p.value) >= 0.5)
                elif pn == "mode":
                    mode_on = (float(p.value) >= 0.5)
            if dev_on and mode_on:
                return True
        return False

    @staticmethod
    def _parse_led_tap_packet(data):
        """Parse OSC '/id75 ,iiii' (track_idx, status, d1, d2) or raw 3/4-byte packet from M4L LED Tap."""
        if not data:
            return None
        # Raw 3-byte MIDI: (status, d1, d2)
        if len(data) == 3:
            st = data[0] & 0xFF
            t_idx = (st & 0x0F) - 1
            return (t_idx, st, data[1] & 0x7F, data[2] & 0x7F)
        # Raw 4-byte: (track_idx, status, d1, d2)
        if len(data) == 4:
            return (data[0] & 0xFF, data[1] & 0xFF, data[2] & 0x7F, data[3] & 0x7F)
        # Max [udpsend] OSC packet: "/id75\0\0\0,iiii\0\0\0" + 4 big-endian ints (or ,iii + 3 ints)
        if data.startswith(b"/id75\x00"):
            comma = data.find(b",", 4)
            if comma < 0:
                return None
            tag_end = data.find(b"\x00", comma)
            if tag_end < 0:
                return None
            tags = data[comma + 1 : tag_end]
            payload_off = (tag_end + 4) & ~3
            if tags == b"iiii" and len(data) >= payload_off + 16:
                t_idx, st, d1, d2 = struct.unpack(">iiii", data[payload_off : payload_off + 16])
                return (int(t_idx), int(st) & 0xFF, int(d1) & 0x7F, int(d2) & 0x7F)
            if tags == b"iii" and len(data) >= payload_off + 12:
                st, d1, d2 = struct.unpack(">iii", data[payload_off : payload_off + 12])
                t_idx = (int(st) & 0x0F) - 1
                return (t_idx, int(st) & 0xFF, int(d1) & 0x7F, int(d2) & 0x7F)
        return None

    def _drain_led_tap_udp(self, tracks, any_solo):
        if self._led_tap_sock is None:
            return
        allow_send = (self._current_mode in (MODE_NORMAL, MODE_UJAM))
        for _ in range(64):
            try:
                data, _addr = self._led_tap_sock.recvfrom(128)
            except Exception:
                break
            if not allow_send:
                continue
            parsed = self._parse_led_tap_packet(data)
            if parsed is None:
                continue
            t_idx, st, d1, d2 = parsed
            if not (0 <= t_idx < NUM_FEEDBACK_TRACKS):
                continue
            # Gate muted/solo-excluded tracks (still allow All Notes Off CC 123 through)
            is_ano = ((st & 0xF0) == 0xB0 and d1 == CC_ALL_NOTES_OFF)
            if not is_ano and t_idx < len(tracks):
                tr = tracks[t_idx]
                if getattr(tr, "mute", False) or (any_solo and not getattr(tr, "solo", False)):
                    continue
            try:
                self._send_midi((st, d1, d2))
            except Exception:
                pass

    def _ensure_feedback_polling(self):
        if self._fb_disconnected or self._fb_poll_scheduled:
            return
        if hasattr(self, "schedule_message"):
            self._fb_poll_scheduled = True
            try:
                self.schedule_message(FEEDBACK_POLL_TICKS, self._playback_feedback_tick)
            except Exception:
                self._fb_poll_scheduled = False

    def _playback_feedback_tick(self):
        self._fb_poll_scheduled = False
        if self._fb_disconnected:
            return
        try:
            self._poll_playback_feedback()
        except Exception as exc:
            self.log_message("[ID75_Controller] _poll_playback_feedback error: %s" % exc)
        # Keep polling at ~30-60 Hz while alive so both baseline playback and M4L LED Tap stay live
        self._ensure_feedback_polling()

    def _poll_playback_feedback(self):
        tracks = self._get_visible_tracks()
        any_solo = any(bool(getattr(tr, "solo", False)) for tr in tracks)

        # Always drain M4L LED Tap UDP bridge first (discards cleanly if in Drum/Clip mode)
        self._drain_led_tap_udp(tracks, any_solo)

        if self._current_mode not in (MODE_NORMAL, MODE_UJAM):
            return
        if not getattr(self._song, "is_playing", False):
            return

        for t_idx in range(NUM_FEEDBACK_TRACKS):
            if t_idx >= len(tracks):
                if self._fb_active_notes[t_idx]:
                    self._clear_track_feedback_notes(t_idx)
                continue

            tr = tracks[t_idx]
            if not getattr(tr, "has_midi_input", False):
                if self._fb_active_notes[t_idx]:
                    self._clear_track_feedback_notes(t_idx)
                continue

            muted = bool(getattr(tr, "mute", False)) or (any_solo and not bool(getattr(tr, "solo", False)))
            if muted or self._track_has_drum_rack(tr):
                if self._fb_active_notes[t_idx]:
                    self._clear_track_feedback_notes(t_idx)
                continue

            # If optional [TN] ID75 LED Tap is active on this track, let M4L own its feedback channel!
            has_tap = self._track_has_active_led_tap(tr)
            if has_tap:
                if not self._fb_tap_owned[t_idx] and self._fb_active_notes[t_idx]:
                    self._clear_track_feedback_notes(t_idx)
                self._fb_tap_owned[t_idx] = True
                continue
            self._fb_tap_owned[t_idx] = False

            # Find playing MIDI clip on this track
            playing_idx = getattr(tr, "playing_slot_index", -1)
            slots = getattr(tr, "clip_slots", [])
            clip = None
            if 0 <= playing_idx < len(slots):
                slot = slots[playing_idx]
                if slot.has_clip and getattr(slot.clip, "is_midi_clip", False) and getattr(slot.clip, "is_playing", False):
                    clip = slot.clip

            desired = set()
            if clip is not None:
                try:
                    pos = float(clip.playing_position)
                    if pos >= 0.0 and hasattr(clip, "get_notes_extended"):
                        win_start = max(0.0, pos - 4.0)
                        win_span = (pos - win_start) + 0.05
                        notes = clip.get_notes_extended(0, 128, win_start, win_span)
                        active_pitches = [
                            int(n.pitch)
                            for n in notes
                            if not getattr(n, "mute", False)
                            and float(n.start_time) <= pos < (float(n.start_time) + float(n.duration))
                        ]
                        if active_pitches:
                            # Lowest active note = chord root on chord tracks, exact note on mono/bass tracks
                            desired.add(min(active_pitches))
                except Exception:
                    pass

            prev = self._fb_active_notes[t_idx]
            if desired != prev:
                ch = 1 + t_idx  # 0-indexed Ch 1..12 = MIDI Ch 2..13
                for p in sorted(prev - desired):
                    self._send_midi((0x80 | ch, p & 0x7F, 0))
                for p in sorted(desired - prev):
                    # vel = 127 = bit 6 (+64 All Octaves) + 63 (full brightness)
                    self._send_midi((0x90 | ch, p & 0x7F, 127))
                self._fb_active_notes[t_idx] = desired

    # -------------------------------------------------------------------------
    # Cleanup
    # -------------------------------------------------------------------------

    def disconnect(self):
        self._fb_disconnected = True
        self._close_led_tap_socket()
        self._detach_feedback_track_color_listeners()
        self._clear_all_feedback_notes()
        self._detach_clip_launcher_listeners()
        self._hide_session_highlight()
        self._detach_clip_listeners()
        self._detach_track_listeners()
        self._detach_song_listeners()
        try:
            self._send_cc(CC_PLAYHEAD_STEP, 127)
        except Exception:
            pass
        super(ID75_Controller, self).disconnect()
