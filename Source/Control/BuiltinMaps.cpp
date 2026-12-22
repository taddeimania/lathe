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
    // layout; goodbye leaves DAW mode. From Novation's Programmer's Reference Guide.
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
  "buttons": "select"
 },
 "hello": [
  "F0 00 20 29 02 0E 10 01 F7",
  "F0 00 20 29 02 0E 00 00 00 00 F7"
 ],
 "goodbye": [
  "F0 00 20 29 02 0E 10 00 F7"
 ],
 "controls": [
  {
   "label": "Pads",
   "midi": "note",
   "channel": 1,
   "number": 81,
   "kind": "button",
   "columns": 8,
   "rows": 8,
   "column_step": 1,
   "row_step": -10,
   "action": "launch_slot",
   "lights": {
    "style": "launchpad_rgb"
   }
  },
  {
   "label": "Scene launch (the > column)",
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
   }
  },
  {
   "label": "Track Select row",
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
   }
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
   "label": "Sends (Tap with Shift)",
   "midi": "cc",
   "channel": 1,
   "number": 6,
   "kind": "button",
   "action": "none",
   "shift": "tap_tempo"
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
   "label": "Stop All Clips",
   "midi": "note",
   "channel": 1,
   "number": 81,
   "kind": "button",
   "action": "stop_all",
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
