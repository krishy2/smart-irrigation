# Routing of the board, as built

Written by `hwflow.routereport` from the board file. Lengths in millimetres. "By hand" is copper
written in `design/layout.py` or `design/board.toml`; "patch router" is the `[[patch]]` tracks that
`hwflow.patchroute` wrote into `design/patches.toml`; the rest is the autorouter's.

| Layer | By hand | Patch router | Autorouter |
|---|---|---|---|
| B.Cu | 0 | 0 | 1640 |
| F.Cu | 3 | 0 | 2157 |

0 nets are routed by hand alone, 74 have autorouted or patched copper. 5 vias were placed by hand or by the plane fan-out, 121 by the autorouter and 0 by the patch router.

## Copper laid by the patch router

A maze router closed these after the autorouter. It keeps the clearances and knows nothing else:
look at each one.

None.

## Tracks narrower than their net class asks

- `+3V3` (Power): 3.4 mm of track, narrowest 0.375 mm, class width 0.5 mm
- `/MCU/EN` (Default): 12.1 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `/MCU/IO0` (Default): 7.3 mm of track, narrowest 0.15 mm, class width 0.25 mm
- `/OUT_Z1` (AC24): 9.2 mm of track, narrowest 0.75 mm, class width 1 mm
- `/OUT_Z2` (AC24): 6.7 mm of track, narrowest 0.75 mm, class width 1 mm
- `/POWER/BUCK_EN` (Default): 1.1 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `/POWER/BUCK_SW` (Power): 2.4 mm of track, narrowest 0.375 mm, class width 0.5 mm
- `/SENSORS/RAIN_T` (Default): 0.6 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `/SENSORS/SOIL2_T` (Default): 1.2 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `/SENSORS/SOIL_V` (Default): 1.2 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `/Z1/GATE` (Default): 0.3 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `/Z3/GATE` (Default): 5.9 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `/Z4/GATE` (Default): 2.2 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `/Z8/SNUB` (AC24): 2 mm of track, narrowest 0.75 mm, class width 1 mm
- `FLOW` (Default): 15 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `GND` (Power): 2.9 mm of track, narrowest 0.375 mm, class width 0.5 mm
- `ISENSE` (Default): 3 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `MV_CTRL` (Default): 8.8 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `RAIN` (Default): 2 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `SOIL1` (Default): 2.7 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `SOIL_PWR_EN` (Default): 1.4 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `TRTN` (AC24): 27.2 mm of track, narrowest 0.5 mm, class width 1 mm
- `VAC` (AC24): 27 mm of track, narrowest 0.75 mm, class width 1 mm
- `Z2_CTRL` (Default): 5.6 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `Z6_CTRL` (Default): 1.3 mm of track, narrowest 0.1874 mm, class width 0.25 mm
- `Z8_CTRL` (Default): 2.6 mm of track, narrowest 0.1874 mm, class width 0.25 mm

Total: 155.1 mm in 26 nets.

## Autorouted vias inside a surface-mount pad

None.

## Nets more than 2.5 times as long as their pins are apart

The distance is half the perimeter of the box round the pins of the net.

- `GND`: 521.2 mm of track for 175 mm
- `TRTN`: 339.2 mm of track for 95.2 mm

## Every net with autorouted copper

| Net | Class | Length | Pins apart | Vias | Layers | Narrowest |
|---|---|---|---|---|---|---|
| `+3V3` | Power | 313 | 142.3 | 6 | B.Cu, F.Cu | 0.375 |
| `/MCU/BTN_NEXT` | Default | 41.3 | 46.4 | 2 | B.Cu, F.Cu | 0.25 |
| `/MCU/BTN_PREV` | Default | 38.3 | 33.2 | 2 | B.Cu, F.Cu | 0.25 |
| `/MCU/EN` | Default | 78.1 | 72.9 | 4 | B.Cu, F.Cu | 0.1874 |
| `/MCU/IO0` | Default | 109.3 | 124.2 | 2 | B.Cu, F.Cu | 0.15 |
| `/MCU/LED` | Default | 27.8 | 19.4 | 2 | B.Cu, F.Cu | 0.25 |
| `/MCU/LED_A` | Default | 4.7 | 4 | 0 | F.Cu | 0.25 |
| `/MCU/RXD0` | Default | 30.4 | 35.3 | 0 | F.Cu | 0.25 |
| `/MCU/SCL` | Default | 51 | 45.9 | 2 | B.Cu, F.Cu | 0.25 |
| `/MCU/SDA` | Default | 45.8 | 48.6 | 1 | B.Cu, F.Cu | 0.25 |
| `/MCU/TXD0` | Default | 27.3 | 31.5 | 0 | F.Cu | 0.25 |
| `/MV/GATE` | Default | 21.6 | 18.4 | 2 | B.Cu, F.Cu | 0.25 |
| `/MV/SNUB` | AC24 | 4.6 | 5.7 | 0 | F.Cu | 1 |
| `/OUT_MV` | AC24 | 42.8 | 39.8 | 0 | F.Cu | 1 |
| `/OUT_Z1` | AC24 | 34.2 | 37 | 0 | F.Cu | 0.75 |
| `/OUT_Z2` | AC24 | 31 | 34.2 | 0 | F.Cu | 0.75 |
| `/OUT_Z3` | AC24 | 45.9 | 31.4 | 1 | B.Cu, F.Cu | 1 |
| `/OUT_Z4` | AC24 | 44.7 | 28.6 | 1 | B.Cu, F.Cu | 1 |
| `/OUT_Z5` | AC24 | 36.6 | 25.8 | 1 | B.Cu, F.Cu | 1 |
| `/OUT_Z6` | AC24 | 24.5 | 24.8 | 0 | F.Cu | 1 |
| `/OUT_Z7` | AC24 | 40.2 | 27.4 | 1 | B.Cu, F.Cu | 1 |
| `/OUT_Z8` | AC24 | 26.6 | 30.2 | 0 | F.Cu | 1 |
| `/POWER/BUCK_CB` | Default | 6.2 | 4.8 | 2 | B.Cu, F.Cu | 0.25 |
| `/POWER/BUCK_EN` | Default | 14.6 | 10.3 | 2 | B.Cu, F.Cu | 0.1874 |
| `/POWER/BUCK_FB` | Default | 10.7 | 9.4 | 2 | B.Cu, F.Cu | 0.25 |
| `/POWER/BUCK_SW` | Power | 14.1 | 12 | 0 | F.Cu | 0.375 |
| `/POWER/ISENSE_RAW` | Default | 14 | 13.5 | 0 | F.Cu | 0.25 |
| `/POWER/RECT_IN` | Power | 12.3 | 11 | 0 | F.Cu | 0.5 |
| `/POWER/VRAW` | Power | 58.6 | 36.5 | 3 | B.Cu, F.Cu | 0.5 |
| `/SENSORS/3V3_SOILF` | Default | 7 | 8.4 | 0 | F.Cu | 0.25 |
| `/SENSORS/FLOW_T` | Default | 17.1 | 22.2 | 0 | F.Cu | 0.25 |
| `/SENSORS/RAIN_T` | Default | 24 | 23.1 | 0 | F.Cu | 0.1874 |
| `/SENSORS/SOIL1_T` | Default | 15.7 | 18.3 | 0 | F.Cu | 0.25 |
| `/SENSORS/SOIL2_T` | Default | 18.2 | 18.4 | 0 | F.Cu | 0.1874 |
| `/SENSORS/SOIL_PG` | Default | 11.1 | 10.4 | 2 | B.Cu, F.Cu | 0.25 |
| `/SENSORS/SOIL_V` | Default | 64.5 | 56.5 | 1 | B.Cu, F.Cu | 0.1874 |
| `/SENSORS/TEMP_T` | Default | 14.1 | 15.8 | 0 | F.Cu | 0.25 |
| `/SENSORS/TEMP_V` | Default | 28.9 | 36.7 | 1 | B.Cu, F.Cu | 0.25 |
| `/Z1/GATE` | Default | 21.4 | 18.4 | 0 | F.Cu | 0.1874 |
| `/Z1/SNUB` | AC24 | 4.6 | 5.7 | 0 | F.Cu | 1 |
| `/Z2/GATE` | Default | 22.2 | 18.4 | 2 | B.Cu, F.Cu | 0.25 |
| `/Z2/SNUB` | AC24 | 4.6 | 5.7 | 0 | F.Cu | 1 |
| `/Z3/GATE` | Default | 26.3 | 18.4 | 0 | F.Cu | 0.1874 |
| `/Z3/SNUB` | AC24 | 4.6 | 5.7 | 0 | F.Cu | 1 |
| `/Z4/GATE` | Default | 33.7 | 18.4 | 3 | B.Cu, F.Cu | 0.1874 |
| `/Z4/SNUB` | AC24 | 4.6 | 5.7 | 0 | F.Cu | 1 |
| `/Z5/GATE` | Default | 19.2 | 18.4 | 2 | B.Cu, F.Cu | 0.25 |
| `/Z5/SNUB` | AC24 | 4.6 | 5.7 | 0 | F.Cu | 1 |
| `/Z6/GATE` | Default | 17.7 | 18.4 | 2 | B.Cu, F.Cu | 0.25 |
| `/Z6/SNUB` | AC24 | 4.6 | 5.7 | 0 | F.Cu | 1 |
| `/Z7/GATE` | Default | 20.7 | 18.4 | 3 | B.Cu, F.Cu | 0.25 |
| `/Z7/SNUB` | AC24 | 4.6 | 5.7 | 0 | F.Cu | 1 |
| `/Z8/GATE` | Default | 21.6 | 18.4 | 2 | B.Cu, F.Cu | 0.25 |
| `/Z8/SNUB` | AC24 | 4.6 | 5.7 | 0 | F.Cu | 0.75 |
| `AC_IN` | AC24 | 95.7 | 125.6 | 1 | B.Cu, F.Cu | 1 |
| `FLOW` | Default | 82.8 | 83.2 | 2 | B.Cu, F.Cu | 0.1874 |
| `GND` | Power | 521.2 | 175 | 11 | B.Cu, F.Cu | 0.375 |
| `ISENSE` | Default | 86.7 | 91.8 | 4 | B.Cu, F.Cu | 0.1874 |
| `MV_CTRL` | Default | 71.4 | 79.1 | 2 | B.Cu, F.Cu | 0.1874 |
| `RAIN` | Default | 88 | 93.5 | 2 | B.Cu, F.Cu | 0.1874 |
| `SOIL1` | Default | 101.2 | 115.7 | 2 | B.Cu, F.Cu | 0.1874 |
| `SOIL2` | Default | 81.1 | 103.4 | 2 | B.Cu, F.Cu | 0.25 |
| `SOIL_PWR_EN` | Default | 56.7 | 54.9 | 4 | B.Cu, F.Cu | 0.1874 |
| `TEMP_DQ` | Default | 69.9 | 73.3 | 2 | B.Cu, F.Cu | 0.25 |
| `TRTN` | AC24 | 339.2 | 95.2 | 6 | B.Cu, F.Cu | 0.5 |
| `VAC` | AC24 | 98.1 | 128.8 | 1 | B.Cu, F.Cu | 0.75 |
| `Z1_CTRL` | Default | 65 | 72.6 | 4 | B.Cu, F.Cu | 0.25 |
| `Z2_CTRL` | Default | 64.1 | 66 | 6 | B.Cu, F.Cu | 0.1874 |
| `Z3_CTRL` | Default | 49.1 | 60.8 | 2 | B.Cu, F.Cu | 0.25 |
| `Z4_CTRL` | Default | 48.4 | 54.2 | 2 | B.Cu, F.Cu | 0.25 |
| `Z5_CTRL` | Default | 56.3 | 54.1 | 2 | B.Cu, F.Cu | 0.25 |
| `Z6_CTRL` | Default | 51 | 44.5 | 6 | B.Cu, F.Cu | 0.1874 |
| `Z7_CTRL` | Default | 50.7 | 51 | 4 | B.Cu, F.Cu | 0.25 |
| `Z8_CTRL` | Default | 52.7 | 57.6 | 2 | B.Cu, F.Cu | 0.1874 |
