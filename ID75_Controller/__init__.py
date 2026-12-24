# ID75_Controller/__init__.py
# Ableton Live 12 Control Surface for custom RP2040 QMK MIDI keyboard ("ID75 Rev1")
# Bidirectional MIDI Channel 16 (0xBF) CC protocol for Normal, UJAM, and Drum Rack Step Sequencer modes.

from __future__ import absolute_import, print_function, unicode_literals

import _Framework.Capabilities as caps
from .ID75_Controller import ID75_Controller


def get_capabilities():
    return {
        caps.CONTROLLER_ID_KEY: caps.controller_id(
            vendor_id=0xFEED,
            product_ids=[0x0000],
            model_name=["ID75 Rev1", "ID75"],
        ),
        caps.PORTS_KEY: [
            caps.inport(props=[caps.NOTES_CC, caps.SCRIPT]),
            caps.outport(props=[caps.NOTES_CC, caps.SCRIPT]),
        ],
    }


def create_instance(c_instance):
    return ID75_Controller(c_instance)
