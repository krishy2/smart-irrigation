# SPDX-License-Identifier: CERN-OHL-P-2.0
"""Writes design/board.toml for the Evapo rev A board. `make` runs it.

Board coordinates: origin at the top-left corner of the outline seen from the
component side, x to the right, y down. Rotation counter-clockwise, degrees.

Floor plan (120 x 85 mm, two layers, all parts on the top side):
  top left      OLED module socket, the module covers x 6..33, y 3..31; three
                buttons below it
  top middle    ESP32-WROOM-32E, antenna over the top edge, nothing under it
  top right     programming header; 24 VAC rectifier, 3.3 V buck regulator
  middle row    nine triac channels (MV, Z1..Z8), 7.8 mm apart
  bottom edge   valve terminals, 5.0 mm pitch: 24VAC 24VAC | COM COM MV | Z1..Z8
  right edge    sensor terminals, 3.5 mm pitch, with their input parts
"""

import sys
from pathlib import Path

W, H = 120.0, 85.0
CH_Y = 60.0
CH_X0, CH_DX = 11.0, 7.8
ZONES = ["MV", "Z1", "Z2", "Z3", "Z4", "Z5", "Z6", "Z7", "Z8"]

place = {
    # valve terminals, pads on y = 77
    "J1": (6.0, 77.0, 0), "J2": (16.0, 77.0, 0), "J3": (31.0, 77.0, 0),
    "J4": (41.0, 77.0, 0), "J5": (51.0, 77.0, 0), "J6": (61.0, 77.0, 0),
    "H1": (4.0, 36.0, 0), "H2": (116.0, 4.0, 0), "H3": (116.0, 81.0, 0), "H4": (4.0, 50.0, 0),
    # OLED module M2 holes: module centred on the J12 pin row (x 20.19), 23.5 x 23.8 mm pattern
    "H5": (8.44, 5.7, 0), "H6": (8.44, 29.5, 0), "H7": (31.94, 29.5, 0),  # 4th corner is in the antenna keep-out
    # MCU
    "U2": (52.0, 12.6, 0),
    "C7": (40.0, 18.0, 90), "C8": (40.0, 21.5, 90), "C9": (40.0, 25.5, 90),
    "R9": (63.5, 27.5, 0), "C10": (63.5, 30.0, 0),
    "J12": (16.38, 5.0, 90),  # OLED socket, pads along x, pin 1 (GND) on the left
    "R14": (20.0, 9.0, 0), "R15": (20.0, 11.0, 0), "C11": (20.0, 13.0, 0),
    "SW1": (14.0, 40.0, 0), "SW2": (25.5, 40.0, 0), "SW3": (37.0, 40.0, 0),
    "R10": (14.0, 45.5, 0), "R11": (25.5, 45.5, 0), "R12": (37.0, 45.5, 0),
    "R13": (44.0, 30.0, 90), "D6": (44.0, 34.0, 90),
    "J13": (80.0, 4.0, 90),  # programming header, pads along x
    # 24 VAC input and rectifier
    "F1": (79.0, 21.0, 0), "D1": (91.0, 21.0, 0), "R1": (79.0, 27.5, 0), "D2": (91.0, 27.5, 0),
    "C1": (84.0, 36.0, 0), "D3": (95.0, 35.0, 90), "C2": (95.0, 42.0, 90),
    # buck regulator
    "U1": (81.0, 46.0, 0), "R2": (77.0, 44.5, 90), "R3": (77.0, 48.0, 90), "C3": (81.0, 49.5, 0),
    "D4": (86.0, 48.0, 270), "L1": (91.2, 48.0, 0), "R4": (81.0, 52.5, 0), "R5": (84.5, 52.5, 0),
    "C4": (91.0, 53.0, 0), "C5": (96.2, 48.5, 90),
    # valve current sense, right of the channel row
    "R6": (80.5, 62.0, 90), "R7": (85.0, 58.5, 90), "R8": (85.0, 62.0, 90), "D5": (89.0, 60.0, 0),
    "C6": (85.0, 65.5, 90),
}

# Sensor terminals on the right edge, pads on x = 112, first pad at the bottom.
TX = 112.0
blocks = [("J7", 3), ("J8", 3), ("J9", 3), ("J10", 2), ("J11", 2)]
y = 74.0
for ref, n in blocks:
    place[ref] = (TX, y, 90)
    y -= 3.5 * (n - 1) + 4.6

# Sensor input parts in three columns left of the terminals, top to bottom.
cols = [98.5, 102.0, 105.5]
grid = [
    # y,    col 99      col 103     col 107
    (24.0, ("F2", 90), ("R16", 90), ("Q2", 0)),
    (29.0, ("F3", 90), ("R17", 90), ("Q3", 0)),
    (34.0, ("R27", 90), ("C15", 90), ("D12", 90)),   # FLOW
    (39.0, ("R26", 90), None, None),
    (43.0, ("R25", 90), ("C14", 90), ("D11", 90)),   # RAIN
    (48.0, ("R24", 90), None, None),
    (52.0, ("R22", 90), ("R23", 90), ("D10", 90)),   # TEMP
    (58.0, ("R21", 90), ("C13", 90), ("D9", 90)),    # SOIL2
    (63.0, ("R20", 90), None, ("D7", 90)),
    (69.0, ("R19", 90), ("C12", 90), ("D8", 90)),    # SOIL1
    (74.0, ("R18", 90), None, None),
]
for yy, *cells in grid:
    for x, cell in zip(cols, cells):
        if cell:
            place[cell[0]] = (x, yy, cell[1])

out = []
w = out.append
w("# WRITTEN BY design/layout.py. Do not edit: change layout.py and run make.")
w("# Board coordinates: origin top-left of the outline, x right, y down, rotation CCW.\n")
w("""[netclass.Default]
track_width = 0.25
clearance = 0.2
via_diameter = 0.6
via_drill = 0.3

# 24 VAC paths and the valve return: up to 1.5 A (the input PTC's hold current).
[netclass.AC24]
track_width = 1.0
clearance = 0.4
via_diameter = 1.0
via_drill = 0.5

[netclass.Power]
track_width = 0.5
clearance = 0.25
via_diameter = 0.6
via_drill = 0.3
""")
w("[board]")
w("origin = [50.0, 40.0]")
w(f"size = [{W}, {H}]")
w("corner_radius = 2.0")
w("layers = 2")
w("thickness = 1.6\n")
w("""# Ground pours on both sides, except under the ESP32 antenna (rule area below).
[[zone]]
net = "GND"
layers = ["F.Cu", "B.Cu"]
clearance = 0.4
min_width = 0.25
thermal_gap = 0.4
thermal_width = 0.5

# The antenna of U2 overhangs nothing: the board edge is at the top of the module.
# Keep copper out of the strip of board beside it as Espressif asks.
[[rule_area]]
name = "antenna keepout"
layers = ["F.Cu", "B.Cu"]
rect = [34.0, 0.0, 70.0, 6.6]
no_pour = true
no_tracks = true
no_vias = true

# GND stitching: ties top-side pour pieces around the rectifier, the shunt and the clamp to B.Cu.
[[via]]
net = "GND"
at = [91.5, 32.5]
[[via]]
net = "GND"
at = [83.0, 56.6]
[[via]]
net = "GND"
at = [88.0, 63.5]

# Short ground stubs to a via for two pads whose top-side pour piece is cut off.
[[track]]
layer = "F.Cu"
net = "GND"
width = 0.4
points = ["D5.1", {via = [87.0, 57.6]}]

[[track]]
layer = "F.Cu"
net = "GND"
width = 0.4
points = ["U1.2", {via = [78.5, 46.0]}]

# The same strip, with a margin, for the autorouter (it does not read KiCad rule areas).
[[route.keepout]]
layers = ["F.Cu", "B.Cu"]
rect = [33.5, 0.0, 70.5, 7.4]
""")
w("[place]")
for ref, (x, yy, r) in place.items():
    w(f"{ref} = [{x:.2f}, {yy:.2f}, {r}]")
w("")
w("[group.channel.at]")
for i, z in enumerate(ZONES):
    w(f'"/{z}/" = [{CH_X0 + CH_DX * i:.2f}, {CH_Y:.2f}]')
w("""
[group.channel.parts]
Q1 = [0.0, 0.0, 90]
D1 = [0.0, 7.6, 0]
R3 = [-1.9, -6.7, 90]
C1 = [1.9, -6.7, 90]
R1 = [-1.6, -10.5, 90]
R2 = [1.6, -10.5, 90]

[silk]
hide = ["H*", "J1", "J2", "J3", "J4", "J5", "J6"]

[[text]]
text = "EVAPO rev A"
layer = "F.SilkS"
at = [84.0, 77.8]
size = 1.5
thickness = 0.25

[[text]]
text = "24 VAC irrigation controller"
layer = "F.SilkS"
at = [84.0, 80.2]
size = 1.0
thickness = 0.15

[[text]]
text = "Do not earth the 24 VAC secondary"
layer = "F.SilkS"
at = [84.0, 82.5]
size = 1.0
thickness = 0.15

[[text]]
text = "J13: GND 3V3 TX RX EN IO0"
layer = "F.SilkS"
at = [86.4, 7.3]
size = 1.0
thickness = 0.15

[[text]]
text = "OLED: GND VCC SCL SDA"
layer = "F.SilkS"
at = [20.2, 1.6]
size = 1.0
thickness = 0.15

[[text]]
text = "SENSORS, top to bottom:"
layer = "F.SilkS"
at = [84.0, 70.2]
size = 1.0
thickness = 0.15

[[text]]
text = "FLOW GND SIG | RAIN GND SIG"
layer = "F.SilkS"
at = [84.0, 71.9]
size = 1.0
thickness = 0.15

[[text]]
text = "TEMP GND DQ V+ | SOIL2 GND SIG V+"
layer = "F.SilkS"
at = [84.0, 73.6]
size = 1.0
thickness = 0.15

[[text]]
text = "SOIL1 GND SIG V+"
layer = "F.SilkS"
at = [84.0, 75.3]
size = 1.0
thickness = 0.15

[[text]]
text = "24V"
layer = "F.SilkS"
at = [6.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "24V"
layer = "F.SilkS"
at = [11.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "COM"
layer = "F.SilkS"
at = [16.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "COM"
layer = "F.SilkS"
at = [21.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "MV"
layer = "F.SilkS"
at = [26.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "1"
layer = "F.SilkS"
at = [31.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "2"
layer = "F.SilkS"
at = [36.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "3"
layer = "F.SilkS"
at = [41.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "4"
layer = "F.SilkS"
at = [46.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "5"
layer = "F.SilkS"
at = [51.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "6"
layer = "F.SilkS"
at = [56.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "7"
layer = "F.SilkS"
at = [61.0, 70.7]
size = 1.0
thickness = 0.15

[[text]]
text = "8"
layer = "F.SilkS"
at = [66.0, 70.7]
size = 1.0
thickness = 0.15

[drc_severity]
# The terminal blocks and the module antenna sit on the board edge on purpose.
silk_edge_clearance = "ignore"
# Reference text of the small parts overlaps on this dense board; the fab clips silkscreen off
# pads. The assembly drawings (output/*-assembly-*.pdf) carry every reference legibly.
silk_overlap = "ignore"
silk_over_copper = "ignore"
""")
Path(sys.argv[1] if len(sys.argv) > 1 else ".", "design", "board.toml").write_text("\n".join(out) + "\n")
