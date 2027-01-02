#include "ControlSurfaces.h"

// The controller maps that ship inside Lathe, and the colour palette the APC mk2s and Launchpads
// share. Every note, CC and colour here is from the makers' published documents (Akai's APC mini
// mk2 v1.0 and APC Key 25 mk2 v1.1 communication protocols and user guides, Novation's Launchpad
// Pro [MK3] Programmer's Reference Guide and user guide); see docs/controllers.md. Port names aren't in the protocols:
// these cover macOS, Windows ("MIDIIN2 (...)" is a device's second port) and Linux spellings.

namespace lathe::control
{
/** The APC mk2 velocity palette (both models share it), as 0xRRGGBB, from the protocol docs. */
const uint32 kApcPalette[128] = {
    0x000000, 0x1E1E1E, 0x7F7F7F, 0xFFFFFF, 0xFF4C4C, 0xFF0000, 0x590000, 0x190000,
    0xFFBD6C, 0xFF5400, 0x591D00, 0x271B00, 0xFFFF4C, 0xFFFF00, 0x595900, 0x191900,
    0x88FF4C, 0x54FF00, 0x1D5900, 0x142B00, 0x4CFF4C, 0x00FF00, 0x005900, 0x001900,
    0x4CFF5E, 0x00FF19, 0x00590D, 0x001902, 0x4CFF88, 0x00FF55, 0x00591D, 0x001F12,
    0x4CFFB7, 0x00FF99, 0x005935, 0x001912, 0x4CC3FF, 0x00A9FF, 0x004152, 0x001019,
    0x4C88FF, 0x0055FF, 0x001D59, 0x000819, 0x4C4CFF, 0x0000FF, 0x000059, 0x000019,
    0x874CFF, 0x5400FF, 0x190064, 0x0F0030, 0xFF4CFF, 0xFF00FF, 0x590059, 0x190019,
    0xFF4C87, 0xFF0054, 0x59001D, 0x220013, 0xFF1500, 0x993500, 0x795100, 0x436400,
    0x033900, 0x005735, 0x00547F, 0x0000FF, 0x00454F, 0x2500CC, 0x7F7F7F, 0x202020,
    0xFF0000, 0xBDFF2D, 0xAFED06, 0x64FF09, 0x108B00, 0x00FF87, 0x00A9FF, 0x002AFF,
    0x3F00FF, 0x7A00FF, 0xB21A7D, 0x402100, 0xFF4A00, 0x88E106, 0x72FF15, 0x00FF00,
    0x3BFF26, 0x59FF71, 0x38FFCC, 0x5B8AFF, 0x3151C6, 0x877FE9, 0xD31DFF, 0xFF005D,
    0xFF7F00, 0xB9B000, 0x90FF00, 0x835D07, 0x392B00, 0x144C10, 0x0D5038, 0x15152A,
    0x16205A, 0x693C1C, 0xA8000A, 0xDE513D, 0xD86A1C, 0xFFE126, 0x9EE12F, 0x67B50F,
    0x1E1E30, 0xDCFF6B, 0x80FFBD, 0x9A99FF, 0x8E66FF, 0x404040, 0x757575, 0xE0FFFF,
    0xA00000, 0x350000, 0x1AD000, 0x074200, 0xB9B000, 0x3F3100, 0xB35F00, 0x4B1502,
};

namespace
{
    // APC mini mk2: the control port is the device's first ("Port 1"); its second carries only
    // the pads in Note mode, so it stays an ordinary MIDI input.
    const char* const kApcMiniMk2 = R"LATHEMAP({
 "format": 1,
 "id": "apc-mini-mk2",
 "name": "APC mini mk2",
 "ports": {
  "in": [
   "APC mini mk2",
   "APC mini mk2 Control",
   "*APC mini mk2 Contr*",
   "APC mini mk2 Port 1",
   "APC mini mk2 MIDI 1"
  ],
  "out": [
   "APC mini mk2",
   "APC mini mk2 Control",
   "*APC mini mk2 Contr*",
   "APC mini mk2 Port 1",
   "APC mini mk2 MIDI 1"
  ]
 },
 "modes": {
  "buttons": "clip_stop",
  "faders": "volume"
 },
 "hello": [
  "F0 47 7F 4F 60 00 04 00 01 00 00 F7"
 ],
 "controls": [
  {
   "label": "Pads",
   "midi": "note",
   "channel": 1,
   "number": 56,
   "kind": "button",
   "columns": 8,
   "rows": 8,
   "column_step": 1,
   "row_step": -8,
   "action": "launch_slot",
   "looper": [
    "loop_ring",
    "loop_ring",
    "loop_ring",
    "loop_undo",
    "loop_redo",
    "loop_half_speed",
    "loop_reverse",
    "loop_stop"
   ],
   "lights": {
    "style": "apc_mk2_rgb"
   }
  },
  {
   "label": "Track 1 (Volume with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 100,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 1
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 1
    },
    "solo": {
     "do": "solo",
     "track": 1
    },
    "mute": {
     "do": "mute",
     "track": 1
    },
    "arm": {
     "do": "arm",
     "track": 1
    },
    "select": {
     "do": "select",
     "track": 1
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "set_mode",
    "group": "faders",
    "value": "volume"
   }
  },
  {
   "label": "Track 2 (Pan with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 101,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 2
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 2
    },
    "solo": {
     "do": "solo",
     "track": 2
    },
    "mute": {
     "do": "mute",
     "track": 2
    },
    "arm": {
     "do": "arm",
     "track": 2
    },
    "select": {
     "do": "select",
     "track": 2
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "set_mode",
    "group": "faders",
    "value": "pan"
   }
  },
  {
   "label": "Track 3 (Send with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 102,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 3
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 3
    },
    "solo": {
     "do": "solo",
     "track": 3
    },
    "mute": {
     "do": "mute",
     "track": 3
    },
    "arm": {
     "do": "arm",
     "track": 3
    },
    "select": {
     "do": "select",
     "track": 3
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "set_mode",
    "group": "faders",
    "value": "send"
   }
  },
  {
   "label": "Track 4 (Device with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 103,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 4
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 4
    },
    "solo": {
     "do": "solo",
     "track": 4
    },
    "mute": {
     "do": "mute",
     "track": 4
    },
    "arm": {
     "do": "arm",
     "track": 4
    },
    "select": {
     "do": "select",
     "track": 4
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "set_mode",
    "group": "faders",
    "value": "device"
   }
  },
  {
   "label": "Track 5 (Up with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 104,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 5
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 5
    },
    "solo": {
     "do": "solo",
     "track": 5
    },
    "mute": {
     "do": "mute",
     "track": 5
    },
    "arm": {
     "do": "arm",
     "track": 5
    },
    "select": {
     "do": "select",
     "track": 5
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "move_box",
    "rows": -1
   }
  },
  {
   "label": "Track 6 (Down with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 105,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 6
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 6
    },
    "solo": {
     "do": "solo",
     "track": 6
    },
    "mute": {
     "do": "mute",
     "track": 6
    },
    "arm": {
     "do": "arm",
     "track": 6
    },
    "select": {
     "do": "select",
     "track": 6
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "move_box",
    "rows": 1
   }
  },
  {
   "label": "Track 7 (Left with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 106,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 7
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 7
    },
    "solo": {
     "do": "solo",
     "track": 7
    },
    "mute": {
     "do": "mute",
     "track": 7
    },
    "arm": {
     "do": "arm",
     "track": 7
    },
    "select": {
     "do": "select",
     "track": 7
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "move_box",
    "columns": -1
   }
  },
  {
   "label": "Track 8 (Right with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 107,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 8
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 8
    },
    "solo": {
     "do": "solo",
     "track": 8
    },
    "mute": {
     "do": "mute",
     "track": 8
    },
    "arm": {
     "do": "arm",
     "track": 8
    },
    "select": {
     "do": "select",
     "track": 8
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "move_box",
    "columns": 1
   }
  },
  {
   "label": "Scene 1 (Clip Stop with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 112,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 1
   },
   "shift": {
    "do": "set_mode",
    "group": "buttons",
    "value": "clip_stop"
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 2 (Solo with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 113,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 2
   },
   "shift": {
    "do": "set_mode",
    "group": "buttons",
    "value": "solo"
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 3 (Mute with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 114,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 3
   },
   "shift": {
    "do": "set_mode",
    "group": "buttons",
    "value": "mute"
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 4 (Rec Arm with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 115,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 4
   },
   "shift": {
    "do": "set_mode",
    "group": "buttons",
    "value": "arm"
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 5 (Select with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 116,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 5
   },
   "shift": {
    "do": "set_mode",
    "group": "buttons",
    "value": "select"
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 6 (Drum with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 117,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 6
   },
   "shift": "none",
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 7 (Note with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 118,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 7
   },
   "shift": "none",
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 8 (Stop All Clips with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 119,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 8
   },
   "shift": "stop_all",
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Shift",
   "midi": "note",
   "channel": 1,
   "number": 122,
   "kind": "button",
   "action": "shift"
  },
  {
   "label": "Fader 1",
   "midi": "cc",
   "channel": 1,
   "number": 48,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 1
   },
   "mode_group": "faders",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 1
    },
    "pan": {
     "do": "pan",
     "track": 1
    },
    "send": {
     "do": "send",
     "track": 1
    },
    "device": {
     "do": "device_knob",
     "knob": 1
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 1
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 1
    },
    "send": {
     "do": "loop_echo",
     "ring": 1
    },
    "device": {
     "do": "loop_space",
     "ring": 1
    }
   }
  },
  {
   "label": "Fader 2",
   "midi": "cc",
   "channel": 1,
   "number": 49,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 2
   },
   "mode_group": "faders",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 2
    },
    "pan": {
     "do": "pan",
     "track": 2
    },
    "send": {
     "do": "send",
     "track": 2
    },
    "device": {
     "do": "device_knob",
     "knob": 2
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 2
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 2
    },
    "send": {
     "do": "loop_echo",
     "ring": 2
    },
    "device": {
     "do": "loop_space",
     "ring": 2
    }
   }
  },
  {
   "label": "Fader 3",
   "midi": "cc",
   "channel": 1,
   "number": 50,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 3
   },
   "mode_group": "faders",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 3
    },
    "pan": {
     "do": "pan",
     "track": 3
    },
    "send": {
     "do": "send",
     "track": 3
    },
    "device": {
     "do": "device_knob",
     "knob": 3
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 3
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 3
    },
    "send": {
     "do": "loop_echo",
     "ring": 3
    },
    "device": {
     "do": "loop_space",
     "ring": 3
    }
   }
  },
  {
   "label": "Fader 4",
   "midi": "cc",
   "channel": 1,
   "number": 51,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 4
   },
   "mode_group": "faders",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 4
    },
    "pan": {
     "do": "pan",
     "track": 4
    },
    "send": {
     "do": "send",
     "track": 4
    },
    "device": {
     "do": "device_knob",
     "knob": 4
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 4
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 4
    },
    "send": {
     "do": "loop_echo",
     "ring": 4
    },
    "device": {
     "do": "loop_space",
     "ring": 4
    }
   }
  },
  {
   "label": "Fader 5",
   "midi": "cc",
   "channel": 1,
   "number": 52,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 5
   },
   "mode_group": "faders",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 5
    },
    "pan": {
     "do": "pan",
     "track": 5
    },
    "send": {
     "do": "send",
     "track": 5
    },
    "device": {
     "do": "device_knob",
     "knob": 5
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 5
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 5
    },
    "send": {
     "do": "loop_echo",
     "ring": 5
    },
    "device": {
     "do": "loop_space",
     "ring": 5
    }
   }
  },
  {
   "label": "Fader 6",
   "midi": "cc",
   "channel": 1,
   "number": 53,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 6
   },
   "mode_group": "faders",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 6
    },
    "pan": {
     "do": "pan",
     "track": 6
    },
    "send": {
     "do": "send",
     "track": 6
    },
    "device": {
     "do": "device_knob",
     "knob": 6
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 6
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 6
    },
    "send": {
     "do": "loop_echo",
     "ring": 6
    },
    "device": {
     "do": "loop_space",
     "ring": 6
    }
   }
  },
  {
   "label": "Fader 7",
   "midi": "cc",
   "channel": 1,
   "number": 54,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 7
   },
   "mode_group": "faders",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 7
    },
    "pan": {
     "do": "pan",
     "track": 7
    },
    "send": {
     "do": "send",
     "track": 7
    },
    "device": {
     "do": "device_knob",
     "knob": 7
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 7
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 7
    },
    "send": {
     "do": "loop_echo",
     "ring": 7
    },
    "device": {
     "do": "loop_space",
     "ring": 7
    }
   }
  },
  {
   "label": "Fader 8",
   "midi": "cc",
   "channel": 1,
   "number": 55,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 8
   },
   "mode_group": "faders",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 8
    },
    "pan": {
     "do": "pan",
     "track": 8
    },
    "send": {
     "do": "send",
     "track": 8
    },
    "device": {
     "do": "device_knob",
     "knob": 8
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 8
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 8
    },
    "send": {
     "do": "loop_echo",
     "ring": 8
    },
    "device": {
     "do": "loop_space",
     "ring": 8
    }
   }
  },
  {
   "label": "Master fader",
   "midi": "cc",
   "channel": 1,
   "number": 56,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": "master"
   }
  }
 ]
})LATHEMAP";

    // APC Key 25 mk2: the other way round. The first port is the keyboard (an ordinary MIDI
    // input); the second is the pads, buttons and knobs.
    // Launchpad Pro MK3: Novation's DAW mode on its DAW port (the third), so Note, Chord and Custom
    // still play on its MIDI port as an ordinary input. hello enters DAW mode and shows the Session
    // layout; goodbye leaves DAW mode. From Novation's Programmer's Reference Guide. hello also sets up
    // the four DAW fader banks (volumes, pans, sends, devices: 8 faders each, CCs 16-47 on channel
    // 5); Volume, Pan, Sends and Device show one (mode_messages pick the layout) and the faders'
    // LEDs show Lathe's levels ("level" lights on channel 5) in their track's colour (channel 6).
    // Like Live's own Launchpad script: in Sends the > column picks the return, Clear / Duplicate /
    // Quantise + a pad delete, copy (Shift: double) or quantise its clip (hold_mode "pad"), and
    // Shift + Track Select selects whatever the row's mode. Fixed Length, Record Quantise and
    // Capture MIDI have nothing in Lathe and stay dark.
    const char* const kLaunchpadProMk3 = R"LATHEMAP({
 "format": 1,
 "id": "launchpad-pro-mk3",
 "name": "Launchpad Pro MK3",
 "ports": {
  "in": [
   "*LPProMK3 DAW*",
   "MIDIIN3 (LPProMK3 MIDI)"
  ],
  "out": [
   "*LPProMK3 DAW*",
   "MIDIOUT3 (LPProMK3 MIDI)"
  ]
 },
 "modes": {
  "buttons": "select",
  "layout": "session",
  "pad": "launch"
 },
 "mode_messages": {
  "layout": {
   "session": [
    "F0 00 20 29 02 0E 00 00 00 00 F7"
   ],
   "volume": [
    "F0 00 20 29 02 0E 00 01 00 00 F7"
   ],
   "pan": [
    "F0 00 20 29 02 0E 00 01 01 00 F7"
   ],
   "send": [
    "F0 00 20 29 02 0E 00 01 02 00 F7"
   ],
   "device": [
    "F0 00 20 29 02 0E 00 01 03 00 F7"
   ]
  }
 },
 "hello": [
  "F0 00 20 29 02 0E 10 01 F7",
  "F0 00 20 29 02 0E 00 00 00 00 F7",
  "F0 00 20 29 02 0E 01 00 00 00 00 10 15 01 00 11 15 02 00 12 15 03 00 13 15 04 00 14 15 05 00 15 15 06 00 16 15 07 00 17 15 F7",
  "F0 00 20 29 02 0E 01 01 00 00 01 18 09 01 01 19 09 02 01 1A 09 03 01 1B 09 04 01 1C 09 05 01 1D 09 06 01 1E 09 07 01 1F 09 F7",
  "F0 00 20 29 02 0E 01 02 00 00 00 20 25 01 00 21 25 02 00 22 25 03 00 23 25 04 00 24 25 05 00 25 25 06 00 26 25 07 00 27 25 F7",
  "F0 00 20 29 02 0E 01 03 00 00 00 28 2D 01 00 29 2D 02 00 2A 2D 03 00 2B 2D 04 00 2C 2D 05 00 2D 2D 06 00 2E 2D 07 00 2F 2D F7"
 ],
 "goodbye": [
  "F0 00 20 29 02 0E 10 00 F7"
 ],
 "controls": [
  {
   "label": "Pads (hold Clear, Duplicate or Quantise and press one to change its clip)",
   "midi": "note",
   "channel": 1,
   "number": 81,
   "kind": "button",
   "columns": 8,
   "rows": 8,
   "column_step": 1,
   "row_step": -10,
   "action": "launch_slot",
   "looper": [
    "loop_ring",
    "loop_ring",
    "loop_ring",
    "loop_undo",
    "loop_redo",
    "loop_half_speed",
    "loop_reverse",
    "loop_stop"
   ],
   "lights": {
    "style": "launchpad_rgb"
   },
   "mode_group": "pad",
   "by_mode": {
    "delete": "delete_clip",
    "duplicate": "duplicate_clip",
    "double": "double_clip",
    "quantize": "quantize_clip"
   }
  },
  {
   "label": "Scene launch (the > column; in Sends, picks the return)",
   "midi": "cc",
   "channel": 1,
   "number": 89,
   "kind": "button",
   "columns": 1,
   "rows": 8,
   "column_step": 1,
   "row_step": -10,
   "action": "launch_scene",
   "lights": {
    "style": "launchpad_rgb"
   },
   "mode_group": "layout",
   "by_mode": {
    "send": "select_send"
   }
  },
  {
   "label": "Track Select row (selects with Shift, whatever the mode)",
   "midi": "cc",
   "channel": 1,
   "number": 101,
   "kind": "button",
   "columns": 8,
   "rows": 1,
   "column_step": 1,
   "row_step": 1,
   "action": "select",
   "mode_group": "buttons",
   "by_mode": {
    "select": "select",
    "arm": "arm",
    "mute": "mute",
    "solo": "solo",
    "clip_stop": "stop_track"
   },
   "lights": {
    "style": "launchpad_rgb"
   },
   "shift": "select"
  },
  {
   "label": "Record Arm (Undo with Shift)",
   "midi": "cc",
   "channel": 1,
   "number": 1,
   "kind": "button",
   "action": {
    "do": "set_mode",
    "group": "buttons",
    "value": "arm"
   },
   "shift": "undo",
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Mute (Redo with Shift)",
   "midi": "cc",
   "channel": 1,
   "number": 2,
   "kind": "button",
   "action": {
    "do": "set_mode",
    "group": "buttons",
    "value": "mute"
   },
   "shift": "redo",
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Solo (Click with Shift)",
   "midi": "cc",
   "channel": 1,
   "number": 3,
   "kind": "button",
   "action": {
    "do": "set_mode",
    "group": "buttons",
    "value": "solo"
   },
   "shift": "metronome",
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Volume (Looper layout with Shift): the pads become 8 volume faders; again for the clips",
   "midi": "cc",
   "channel": 1,
   "number": 4,
   "kind": "button",
   "action": {
    "do": "set_mode",
    "group": "layout",
    "value": "volume"
   },
   "shift": "looper_layout",
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Pan: the pads become 8 pan faders; again for the clips",
   "midi": "cc",
   "channel": 1,
   "number": 5,
   "kind": "button",
   "action": {
    "do": "set_mode",
    "group": "layout",
    "value": "pan"
   },
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Sends (Tap with Shift): faders set a send; again for the next return",
   "midi": "cc",
   "channel": 1,
   "number": 6,
   "kind": "button",
   "action": {
    "do": "set_mode",
    "group": "layout",
    "value": "send"
   },
   "shift": "tap_tempo",
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Device: faders turn the selected track's device's first 8 knobs; again for the next device",
   "midi": "cc",
   "channel": 1,
   "number": 7,
   "kind": "button",
   "action": {
    "do": "set_mode",
    "group": "layout",
    "value": "device"
   },
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Stop Clip (Stop All Clips with Shift)",
   "midi": "cc",
   "channel": 1,
   "number": 8,
   "kind": "button",
   "action": {
    "do": "set_mode",
    "group": "buttons",
    "value": "clip_stop"
   },
   "shift": "stop_all",
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Up",
   "midi": "cc",
   "channel": 1,
   "number": 80,
   "kind": "button",
   "action": {
    "do": "move_box",
    "rows": -1
   },
   "shift": {
    "do": "move_box",
    "rows": -8
   },
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Down",
   "midi": "cc",
   "channel": 1,
   "number": 70,
   "kind": "button",
   "action": {
    "do": "move_box",
    "rows": 1
   },
   "shift": {
    "do": "move_box",
    "rows": 8
   },
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Left",
   "midi": "cc",
   "channel": 1,
   "number": 91,
   "kind": "button",
   "action": {
    "do": "move_box",
    "columns": -1
   },
   "shift": {
    "do": "move_box",
    "columns": -8
   },
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Right",
   "midi": "cc",
   "channel": 1,
   "number": 92,
   "kind": "button",
   "action": {
    "do": "move_box",
    "columns": 1
   },
   "shift": {
    "do": "move_box",
    "columns": 8
   },
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Clear: hold and press a pad to delete its clip",
   "midi": "cc",
   "channel": 1,
   "number": 60,
   "kind": "button",
   "action": {
    "do": "hold_mode",
    "group": "pad",
    "value": "delete"
   },
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Duplicate: hold and press a pad to copy its clip below (Shift: double it)",
   "midi": "cc",
   "channel": 1,
   "number": 50,
   "kind": "button",
   "action": {
    "do": "hold_mode",
    "group": "pad",
    "value": "duplicate"
   },
   "shift": {
    "do": "hold_mode",
    "group": "pad",
    "value": "double"
   },
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Quantise: hold and press a pad to quantise its clip",
   "midi": "cc",
   "channel": 1,
   "number": 40,
   "kind": "button",
   "action": {
    "do": "hold_mode",
    "group": "pad",
    "value": "quantize"
   },
   "shift": "none",
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Play",
   "midi": "cc",
   "channel": 1,
   "number": 20,
   "kind": "button",
   "action": "play",
   "lights": {
    "off": 0,
    "on": 21
   }
  },
  {
   "label": "Record (Capture MIDI with Shift)",
   "midi": "cc",
   "channel": 1,
   "number": 10,
   "kind": "button",
   "action": "record",
   "shift": "none",
   "lights": {
    "off": 0,
    "on": 5
   }
  },
  {
   "label": "Shift",
   "midi": "cc",
   "channel": 1,
   "number": 90,
   "kind": "button",
   "action": "shift"
  },
  {
   "label": "Volume fader 1",
   "midi": "cc",
   "channel": 5,
   "number": 16,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 1
   },
   "looper": {
    "do": "loop_volume",
    "ring": 1
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Volume fader 2",
   "midi": "cc",
   "channel": 5,
   "number": 17,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 2
   },
   "looper": {
    "do": "loop_volume",
    "ring": 2
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Volume fader 3",
   "midi": "cc",
   "channel": 5,
   "number": 18,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 3
   },
   "looper": {
    "do": "loop_volume",
    "ring": 3
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Volume fader 4",
   "midi": "cc",
   "channel": 5,
   "number": 19,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 4
   },
   "looper": {
    "do": "loop_volume",
    "ring": 4
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Volume fader 5",
   "midi": "cc",
   "channel": 5,
   "number": 20,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 5
   },
   "looper": {
    "do": "loop_volume",
    "ring": 5
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Volume fader 6",
   "midi": "cc",
   "channel": 5,
   "number": 21,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 6
   },
   "looper": {
    "do": "loop_volume",
    "ring": 6
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Volume fader 7",
   "midi": "cc",
   "channel": 5,
   "number": 22,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 7
   },
   "looper": {
    "do": "loop_volume",
    "ring": 7
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Volume fader 8",
   "midi": "cc",
   "channel": 5,
   "number": 23,
   "kind": "fader",
   "action": {
    "do": "volume",
    "track": 8
   },
   "looper": {
    "do": "loop_volume",
    "ring": 8
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Pan fader 1",
   "midi": "cc",
   "channel": 5,
   "number": 24,
   "kind": "fader",
   "action": {
    "do": "pan",
    "track": 1
   },
   "looper": {
    "do": "loop_filter",
    "ring": 1
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Pan fader 2",
   "midi": "cc",
   "channel": 5,
   "number": 25,
   "kind": "fader",
   "action": {
    "do": "pan",
    "track": 2
   },
   "looper": {
    "do": "loop_filter",
    "ring": 2
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Pan fader 3",
   "midi": "cc",
   "channel": 5,
   "number": 26,
   "kind": "fader",
   "action": {
    "do": "pan",
    "track": 3
   },
   "looper": {
    "do": "loop_filter",
    "ring": 3
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Pan fader 4",
   "midi": "cc",
   "channel": 5,
   "number": 27,
   "kind": "fader",
   "action": {
    "do": "pan",
    "track": 4
   },
   "looper": {
    "do": "loop_filter",
    "ring": 4
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Pan fader 5",
   "midi": "cc",
   "channel": 5,
   "number": 28,
   "kind": "fader",
   "action": {
    "do": "pan",
    "track": 5
   },
   "looper": {
    "do": "loop_filter",
    "ring": 5
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Pan fader 6",
   "midi": "cc",
   "channel": 5,
   "number": 29,
   "kind": "fader",
   "action": {
    "do": "pan",
    "track": 6
   },
   "looper": {
    "do": "loop_filter",
    "ring": 6
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Pan fader 7",
   "midi": "cc",
   "channel": 5,
   "number": 30,
   "kind": "fader",
   "action": {
    "do": "pan",
    "track": 7
   },
   "looper": {
    "do": "loop_filter",
    "ring": 7
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Pan fader 8",
   "midi": "cc",
   "channel": 5,
   "number": 31,
   "kind": "fader",
   "action": {
    "do": "pan",
    "track": 8
   },
   "looper": {
    "do": "loop_filter",
    "ring": 8
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Send fader 1",
   "midi": "cc",
   "channel": 5,
   "number": 32,
   "kind": "fader",
   "action": {
    "do": "send",
    "track": 1
   },
   "looper": {
    "do": "loop_echo",
    "ring": 1
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Send fader 2",
   "midi": "cc",
   "channel": 5,
   "number": 33,
   "kind": "fader",
   "action": {
    "do": "send",
    "track": 2
   },
   "looper": {
    "do": "loop_echo",
    "ring": 2
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Send fader 3",
   "midi": "cc",
   "channel": 5,
   "number": 34,
   "kind": "fader",
   "action": {
    "do": "send",
    "track": 3
   },
   "looper": {
    "do": "loop_echo",
    "ring": 3
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Send fader 4",
   "midi": "cc",
   "channel": 5,
   "number": 35,
   "kind": "fader",
   "action": {
    "do": "send",
    "track": 4
   },
   "looper": {
    "do": "loop_echo",
    "ring": 4
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Send fader 5",
   "midi": "cc",
   "channel": 5,
   "number": 36,
   "kind": "fader",
   "action": {
    "do": "send",
    "track": 5
   },
   "looper": {
    "do": "loop_echo",
    "ring": 5
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Send fader 6",
   "midi": "cc",
   "channel": 5,
   "number": 37,
   "kind": "fader",
   "action": {
    "do": "send",
    "track": 6
   },
   "looper": {
    "do": "loop_echo",
    "ring": 6
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Send fader 7",
   "midi": "cc",
   "channel": 5,
   "number": 38,
   "kind": "fader",
   "action": {
    "do": "send",
    "track": 7
   },
   "looper": {
    "do": "loop_echo",
    "ring": 7
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Send fader 8",
   "midi": "cc",
   "channel": 5,
   "number": 39,
   "kind": "fader",
   "action": {
    "do": "send",
    "track": 8
   },
   "looper": {
    "do": "loop_echo",
    "ring": 8
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Device fader 1",
   "midi": "cc",
   "channel": 5,
   "number": 40,
   "kind": "fader",
   "action": {
    "do": "device_knob",
    "knob": 1
   },
   "looper": {
    "do": "loop_space",
    "ring": 1
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Device fader 2",
   "midi": "cc",
   "channel": 5,
   "number": 41,
   "kind": "fader",
   "action": {
    "do": "device_knob",
    "knob": 2
   },
   "looper": {
    "do": "loop_space",
    "ring": 2
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Device fader 3",
   "midi": "cc",
   "channel": 5,
   "number": 42,
   "kind": "fader",
   "action": {
    "do": "device_knob",
    "knob": 3
   },
   "looper": {
    "do": "loop_space",
    "ring": 3
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Device fader 4",
   "midi": "cc",
   "channel": 5,
   "number": 43,
   "kind": "fader",
   "action": {
    "do": "device_knob",
    "knob": 4
   },
   "looper": {
    "do": "loop_space",
    "ring": 4
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Device fader 5",
   "midi": "cc",
   "channel": 5,
   "number": 44,
   "kind": "fader",
   "action": {
    "do": "device_knob",
    "knob": 5
   },
   "looper": {
    "do": "loop_space",
    "ring": 5
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Device fader 6",
   "midi": "cc",
   "channel": 5,
   "number": 45,
   "kind": "fader",
   "action": {
    "do": "device_knob",
    "knob": 6
   },
   "looper": {
    "do": "loop_space",
    "ring": 6
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Device fader 7",
   "midi": "cc",
   "channel": 5,
   "number": 46,
   "kind": "fader",
   "action": {
    "do": "device_knob",
    "knob": 7
   },
   "looper": {
    "do": "loop_space",
    "ring": 7
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  },
  {
   "label": "Device fader 8",
   "midi": "cc",
   "channel": 5,
   "number": 47,
   "kind": "fader",
   "action": {
    "do": "device_knob",
    "knob": 8
   },
   "looper": {
    "do": "loop_space",
    "ring": 8
   },
   "lights": {
    "style": "level",
    "channel": 5,
    "colour_channel": 6
   }
  }
 ]
})LATHEMAP";

    const char* const kApcKey25Mk2 = R"LATHEMAP({
 "format": 1,
 "id": "apc-key-25-mk2",
 "name": "APC Key 25 mk2",
 "ports": {
  "in": [
   "MIDIIN2 (APC Key 25 mk2)",
   "APC Key 25 mk2 Control",
   "*APC Key 25 mk2 Contr*",
   "APC Key 25 mk2 C",
   "APC Key 25 mk2 Port 2",
   "APC Key 25 mk2 MIDI 2"
  ],
  "out": [
   "MIDIOUT2 (APC Key 25 mk2)",
   "APC Key 25 mk2 Control",
   "*APC Key 25 mk2 Contr*",
   "APC Key 25 mk2 C",
   "APC Key 25 mk2 Port 2",
   "APC Key 25 mk2 MIDI 2"
  ]
 },
 "modes": {
  "buttons": "clip_stop",
  "knobs": "volume"
 },
 "hello": [
  "F0 47 7F 4E 60 00 04 00 01 00 00 F7"
 ],
 "controls": [
  {
   "label": "Pads",
   "midi": "note",
   "channel": 1,
   "number": 32,
   "kind": "button",
   "columns": 8,
   "rows": 5,
   "column_step": 1,
   "row_step": -8,
   "action": "launch_slot",
   "looper": [
    "loop_ring",
    "loop_undo",
    "loop_half_speed",
    "loop_reverse",
    "loop_stop"
   ],
   "lights": {
    "style": "apc_mk2_rgb"
   }
  },
  {
   "label": "Track 1 (Up with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 64,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 1
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 1
    },
    "solo": {
     "do": "solo",
     "track": 1
    },
    "mute": {
     "do": "mute",
     "track": 1
    },
    "arm": {
     "do": "arm",
     "track": 1
    },
    "select": {
     "do": "select",
     "track": 1
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "move_box",
    "rows": -1
   }
  },
  {
   "label": "Track 2 (Down with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 65,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 2
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 2
    },
    "solo": {
     "do": "solo",
     "track": 2
    },
    "mute": {
     "do": "mute",
     "track": 2
    },
    "arm": {
     "do": "arm",
     "track": 2
    },
    "select": {
     "do": "select",
     "track": 2
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "move_box",
    "rows": 1
   }
  },
  {
   "label": "Track 3 (Left with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 66,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 3
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 3
    },
    "solo": {
     "do": "solo",
     "track": 3
    },
    "mute": {
     "do": "mute",
     "track": 3
    },
    "arm": {
     "do": "arm",
     "track": 3
    },
    "select": {
     "do": "select",
     "track": 3
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "move_box",
    "columns": -1
   }
  },
  {
   "label": "Track 4 (Right with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 67,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 4
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 4
    },
    "solo": {
     "do": "solo",
     "track": 4
    },
    "mute": {
     "do": "mute",
     "track": 4
    },
    "arm": {
     "do": "arm",
     "track": 4
    },
    "select": {
     "do": "select",
     "track": 4
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "move_box",
    "columns": 1
   }
  },
  {
   "label": "Track 5 (Volume with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 68,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 5
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 5
    },
    "solo": {
     "do": "solo",
     "track": 5
    },
    "mute": {
     "do": "mute",
     "track": 5
    },
    "arm": {
     "do": "arm",
     "track": 5
    },
    "select": {
     "do": "select",
     "track": 5
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "set_mode",
    "group": "knobs",
    "value": "volume"
   }
  },
  {
   "label": "Track 6 (Pan with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 69,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 6
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 6
    },
    "solo": {
     "do": "solo",
     "track": 6
    },
    "mute": {
     "do": "mute",
     "track": 6
    },
    "arm": {
     "do": "arm",
     "track": 6
    },
    "select": {
     "do": "select",
     "track": 6
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "set_mode",
    "group": "knobs",
    "value": "pan"
   }
  },
  {
   "label": "Track 7 (Send with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 70,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 7
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 7
    },
    "solo": {
     "do": "solo",
     "track": 7
    },
    "mute": {
     "do": "mute",
     "track": 7
    },
    "arm": {
     "do": "arm",
     "track": 7
    },
    "select": {
     "do": "select",
     "track": 7
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "set_mode",
    "group": "knobs",
    "value": "send"
   }
  },
  {
   "label": "Track 8 (Device with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 71,
   "kind": "button",
   "action": {
    "do": "stop_track",
    "track": 8
   },
   "mode_group": "buttons",
   "by_mode": {
    "clip_stop": {
     "do": "stop_track",
     "track": 8
    },
    "solo": {
     "do": "solo",
     "track": 8
    },
    "mute": {
     "do": "mute",
     "track": 8
    },
    "arm": {
     "do": "arm",
     "track": 8
    },
    "select": {
     "do": "select",
     "track": 8
    }
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   },
   "shift": {
    "do": "set_mode",
    "group": "knobs",
    "value": "device"
   }
  },
  {
   "label": "Scene 1 (Clip Stop with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 82,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 1
   },
   "shift": {
    "do": "set_mode",
    "group": "buttons",
    "value": "clip_stop"
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 2 (Solo with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 83,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 2
   },
   "shift": {
    "do": "set_mode",
    "group": "buttons",
    "value": "solo"
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 3 (Mute with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 84,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 3
   },
   "shift": {
    "do": "set_mode",
    "group": "buttons",
    "value": "mute"
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 4 (Rec Arm with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 85,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 4
   },
   "shift": {
    "do": "set_mode",
    "group": "buttons",
    "value": "arm"
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Scene 5 (Select with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 86,
   "kind": "button",
   "action": {
    "do": "launch_scene",
    "row": 5
   },
   "shift": {
    "do": "set_mode",
    "group": "buttons",
    "value": "select"
   },
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Stop All Clips (Looper layout with Shift)",
   "midi": "note",
   "channel": 1,
   "number": 81,
   "kind": "button",
   "action": "stop_all",
   "shift": "looper_layout",
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Play",
   "midi": "note",
   "channel": 1,
   "number": 91,
   "kind": "button",
   "action": "play",
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Record",
   "midi": "note",
   "channel": 1,
   "number": 93,
   "kind": "button",
   "action": "record",
   "lights": {
    "off": 0,
    "on": 1,
    "blink": 2
   }
  },
  {
   "label": "Shift",
   "midi": "note",
   "channel": 1,
   "number": 98,
   "kind": "button",
   "action": "shift"
  },
  {
   "label": "Knob 1",
   "midi": "cc",
   "channel": 1,
   "number": 48,
   "kind": "endless",
   "action": {
    "do": "volume",
    "track": 1
   },
   "mode_group": "knobs",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 1
    },
    "pan": {
     "do": "pan",
     "track": 1
    },
    "send": {
     "do": "send",
     "track": 1
    },
    "device": {
     "do": "device_knob",
     "knob": 1
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 1
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 1
    },
    "send": {
     "do": "loop_echo",
     "ring": 1
    },
    "device": {
     "do": "loop_space",
     "ring": 1
    }
   }
  },
  {
   "label": "Knob 2",
   "midi": "cc",
   "channel": 1,
   "number": 49,
   "kind": "endless",
   "action": {
    "do": "volume",
    "track": 2
   },
   "mode_group": "knobs",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 2
    },
    "pan": {
     "do": "pan",
     "track": 2
    },
    "send": {
     "do": "send",
     "track": 2
    },
    "device": {
     "do": "device_knob",
     "knob": 2
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 2
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 2
    },
    "send": {
     "do": "loop_echo",
     "ring": 2
    },
    "device": {
     "do": "loop_space",
     "ring": 2
    }
   }
  },
  {
   "label": "Knob 3",
   "midi": "cc",
   "channel": 1,
   "number": 50,
   "kind": "endless",
   "action": {
    "do": "volume",
    "track": 3
   },
   "mode_group": "knobs",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 3
    },
    "pan": {
     "do": "pan",
     "track": 3
    },
    "send": {
     "do": "send",
     "track": 3
    },
    "device": {
     "do": "device_knob",
     "knob": 3
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 3
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 3
    },
    "send": {
     "do": "loop_echo",
     "ring": 3
    },
    "device": {
     "do": "loop_space",
     "ring": 3
    }
   }
  },
  {
   "label": "Knob 4",
   "midi": "cc",
   "channel": 1,
   "number": 51,
   "kind": "endless",
   "action": {
    "do": "volume",
    "track": 4
   },
   "mode_group": "knobs",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 4
    },
    "pan": {
     "do": "pan",
     "track": 4
    },
    "send": {
     "do": "send",
     "track": 4
    },
    "device": {
     "do": "device_knob",
     "knob": 4
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 4
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 4
    },
    "send": {
     "do": "loop_echo",
     "ring": 4
    },
    "device": {
     "do": "loop_space",
     "ring": 4
    }
   }
  },
  {
   "label": "Knob 5",
   "midi": "cc",
   "channel": 1,
   "number": 52,
   "kind": "endless",
   "action": {
    "do": "volume",
    "track": 5
   },
   "mode_group": "knobs",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 5
    },
    "pan": {
     "do": "pan",
     "track": 5
    },
    "send": {
     "do": "send",
     "track": 5
    },
    "device": {
     "do": "device_knob",
     "knob": 5
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 5
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 5
    },
    "send": {
     "do": "loop_echo",
     "ring": 5
    },
    "device": {
     "do": "loop_space",
     "ring": 5
    }
   }
  },
  {
   "label": "Knob 6",
   "midi": "cc",
   "channel": 1,
   "number": 53,
   "kind": "endless",
   "action": {
    "do": "volume",
    "track": 6
   },
   "mode_group": "knobs",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 6
    },
    "pan": {
     "do": "pan",
     "track": 6
    },
    "send": {
     "do": "send",
     "track": 6
    },
    "device": {
     "do": "device_knob",
     "knob": 6
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 6
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 6
    },
    "send": {
     "do": "loop_echo",
     "ring": 6
    },
    "device": {
     "do": "loop_space",
     "ring": 6
    }
   }
  },
  {
   "label": "Knob 7",
   "midi": "cc",
   "channel": 1,
   "number": 54,
   "kind": "endless",
   "action": {
    "do": "volume",
    "track": 7
   },
   "mode_group": "knobs",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 7
    },
    "pan": {
     "do": "pan",
     "track": 7
    },
    "send": {
     "do": "send",
     "track": 7
    },
    "device": {
     "do": "device_knob",
     "knob": 7
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 7
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 7
    },
    "send": {
     "do": "loop_echo",
     "ring": 7
    },
    "device": {
     "do": "loop_space",
     "ring": 7
    }
   }
  },
  {
   "label": "Knob 8",
   "midi": "cc",
   "channel": 1,
   "number": 55,
   "kind": "endless",
   "action": {
    "do": "volume",
    "track": 8
   },
   "mode_group": "knobs",
   "by_mode": {
    "volume": {
     "do": "volume",
     "track": 8
    },
    "pan": {
     "do": "pan",
     "track": 8
    },
    "send": {
     "do": "send",
     "track": 8
    },
    "device": {
     "do": "device_knob",
     "knob": 8
    }
   },
   "looper": {
    "do": "loop_volume",
    "ring": 8
   },
   "looper_by_mode": {
    "pan": {
     "do": "loop_filter",
     "ring": 8
    },
    "send": {
     "do": "loop_echo",
     "ring": 8
    },
    "device": {
     "do": "loop_space",
     "ring": 8
    }
   }
  }
 ]
})LATHEMAP";
}

const std::vector<Map>& builtinMaps()
{
    static const std::vector<Map> maps = []
    {
        std::vector<Map> out;
        for (auto* text : { kApcMiniMk2, kApcKey25Mk2, kLaunchpadProMk3 })
        {
            Map m;
            const auto r = parseMap (String (text), m);
            jassert (r.wasOk());   // the tests read both
            m.builtin = true;
            if (r.wasOk())
                out.push_back (std::move (m));
        }
        return out;
    }();
    return maps;
}

String builtinMapText (const String& id)
{
    if (id == "apc-mini-mk2")   return kApcMiniMk2;
    if (id == "apc-key-25-mk2") return kApcKey25Mk2;
    if (id == "launchpad-pro-mk3") return kLaunchpadProMk3;
    return {};
}
} // namespace lathe::control
