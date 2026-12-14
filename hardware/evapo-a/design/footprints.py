# SPDX-License-Identifier: CERN-OHL-P-2.0
"""Project-local footprints for Evapo rev A.

Run by ``make`` (``/usr/bin/python3 design/footprints.py lib/Evapo.pretty``): it
writes ``lib/Evapo.pretty`` through KiCad's ``pcbnew`` module. A footprint is
here only where the stock KiCad one needs a change for this board.
"""

import sys
from pathlib import Path

from hwflow.fpgen import Footprint, write_library


def esp32_wroom_32e() -> Footprint:
    """ESP32-WROOM-32E. KiCad's footprint with its ground-pad vias drilled 0.3 mm.

    The stock footprint has small vias (0.2 mm hole) in the exposed ground pad. JLCPCB
    charges extra for holes under 0.3 mm (../rules/jlcpcb.toml). Espressif's module
    datasheet draws thermal vias without a size; this copy drills them 0.3 mm in a
    0.7 mm land and leaves them where the stock footprint has them. The antenna
    keep-out is put on every copper layer.
    """
    f = Footprint("ESP32-WROOM-32E", "ESP32-WROOM-32E module, KiCad land pattern, ground-pad vias 0.3 mm",
                  "ESP32 WiFi BLE module", from_stock="RF_Module:ESP32-WROOM-32E")
    import pcbnew
    vias = [p for p in f.fp.Pads() if p.GetAttribute() == pcbnew.PAD_ATTRIB_PTH]
    if not vias:
        raise SystemExit("the stock ESP32-WROOM-32E footprint has no ground-pad vias any more")
    for p in vias:
        p.SetDrillSize(pcbnew.VECTOR2I(pcbnew.FromMM(0.3), pcbnew.FromMM(0.3)))
        p.SetSize(pcbnew.F_Cu, pcbnew.VECTOR2I(pcbnew.FromMM(0.7), pcbnew.FromMM(0.7)))
    for z in f.zones():
        z.SetLayerSet(pcbnew.LSET.AllCuMask())
    return f


if __name__ == "__main__":
    write_library(Path(sys.argv[1]), [esp32_wroom_32e()])
