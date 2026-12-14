# Evapo hardware

`evapo-a/` is the Evapo controller board, rev A: classic ESP32 (ESP32-WROOM-32E-N4),
24 VAC powered, 8 zones + master valve (or a 4-zone build of the same PCB), 0.96" I2C OLED
socket, 3 buttons, sensor inputs (flow, rain, DS18B20, 2 soil probes). 2-layer, 120 x 85 mm,
made for JLCPCB (PCB + SMT/THT assembly from LCSC parts).

**Status: design only. Nothing has been built or measured.** Order 5-10 prototypes first.

## Order files (JLCPCB)

All in `evapo-a/output/`:

| What | 8-zone build | 4-zone build |
|---|---|---|
| Gerbers + drill | `gerbers/` (zip the folder) | same PCB |
| BOM | `evapo-a-bom-jlcpcb.csv` | `evapo-a-bom-jlcpcb-4-zone.csv` |
| CPL (pick and place) | `evapo-a-cpl-jlcpcb.csv` | `evapo-a-cpl-jlcpcb-4-zone.csv` |

Also: `evapo-a-schematic.pdf`, assembly drawings, `evapo-a-ibom.html` (interactive BOM for
hand work and bring-up), `evapo-a.step` (3D, for the enclosure), DRC/ERC reports in `reports/`.

PCB order settings: 2 layers, 1.6 mm FR-4, 1 oz copper, HASL lead-free or ENIG, any colour.
Assembly: top side, "Standard" PCBA (the board has THT terminals and an ESP32 module).

Before you confirm the order, in the JLCPCB preview:
1. Placement: every placement was checked against JLCPCB's own library footprint for its LCSC
   number (`make cpl-check`, report in `output/reports/placement-check.md`, picture in
   `output/evapo-a-cpl-preview.png`): 132 of 132 land pad on pad, pin 1 on pin 1, cathode on
   cathode. Still look at the preview: the terminal blocks' wire openings must face the board edge.
2. Check that the THT terminal blocks and headers are in the THT assembly list, or remove
   them and solder by hand.
3. Check stock: prices and stock were read from the jlcparts database on 2026-12-14.

Not on the board BOM: the OLED module (0.96" SSD1306 I2C, pin order GND VCC SCL SDA, plugs
into J12), the 24 VAC transformer and the enclosure.

## Cost (parts only, LCSC prices 2026-12-14)

| Quantity | 8-zone | 4-zone |
|---|---|---|
| 10 | 9.12 USD | 8.18 USD |
| 200 | 7.00 USD | 6.32 USD |
| 1000 | 6.22 USD | 5.60 USD |

Add PCB (~1-2 USD at 200), assembly, the OLED module (~1.5-2 USD) and the box. 21 of the
44 BOM lines are JLCPCB "extended" parts (3 USD loading fee each per order), which matters
for a 10-board order (~63 USD) and not much at volume. Rough total at 200: 12-16 USD a unit
without the transformer (estimate, not a quote).

## Circuit summary

- 24 VAC in (J1): terminal 2 = circuit ground (the valve common return side). Do not earth
  the 24 VAC secondary. F1 1.5 A PTC feeds the COM terminals.
- Supply: SMBJ48CA across the input, 3R + M7 half-wave, 100 uF 63 V, LMR16006 buck to 3.3 V.
- Valves: Z0103MN triac per output, driven straight from an ESP32 GPIO (220R, 1k gate to MT1),
  100R + 10 nF snubber and SMAJ48CA per output. All triac returns share a 0.33 R shunt; the
  load current is on IO36 (ISENSE).
- Sensors: flow IO34, rain IO39, DS18B20 IO15, soil IO32/IO33 (22k/47k dividers), soil
  supply switched by IO5 (50 mA PTC). ESD diodes on every sensor terminal.
- UART/programming header J13: GND 3V3 TX RX EN IO0 (USB-serial adapter, auto-reset by hand
  or by an adapter with DTR/RTS).

Pin map in firmware: `firmware/esp32/main/board.c` (`IRR_BOARD_EVAPO_A`); build with
`sdkconfig.defaults.evapo-a`.

## Known risks for rev A

- Triac: Z0103MN from WeEn (C256471) replaces ST Z0103MN5AA4 (C163595, out of stock at JLCPCB
  on 2026-12-14); same part number and pinout (1 T1, 2 T2, 3 G, tab T2).
- Footprints of the KF301/KF350 terminal blocks and the tactile buttons are generic ones,
  not checked against the maker's drawing (LCSC datasheets were not reachable).
- Direct GPIO triac drive: 3.3 V through 220R gives ~10 mA gate current; Z0103MN needs
  3-5 mA (quadrant dependent). Check every valve turns on at low line voltage and in the cold.
- Firmware does not yet use the current sense for short-circuit cut-off.
- No zero-cross detection; no RTC (time comes from NTP).
- Certification (EMC, safety for the target markets) not done.

## Rebuild

The design is code: `evapo-a/design/circuit.py` (schematic), `design/layout.py` (writes
`design/board.toml`: placement, netclasses, zones), `design/footprints.py`. The flow in
`tools/hwflow` makes the KiCad files, routes with Freerouting, runs ERC/DRC and exports.

Needs KiCad 10, Java 25 (Freerouting 2.5), make and uv. We use the `kicad/kicad:10.0-full`
Docker image plus a JRE and uv. Then:

```sh
cd hardware/evapo-a
make            # schematic, placement, routing, ERC, DRC, all outputs
```

A build only succeeds when ERC and DRC pass and the PCB matches the schematic.

## Licences and credits

`tools/hwflow`, `hardware/flow.mk` and `hardware/rules/` come from ZoneFlow
(github.com/syntroniks/zoneflow): the flow is Apache-2.0 (`tools/hwflow/LICENSE`), the
hardware rules CERN-OHL-P (`hardware/rules/LICENSE-CERN-OHL-P`). Changed here: KiCad 10
stacked pin numbers in the netlist check, our design and layout.
