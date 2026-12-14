# Soil moisture probe (wired, capacitive, analogue)

Status: firmware and web UI done for ESP32. **Nothing here has been tested on hardware**: the
circuit values, voltages and cable lengths below are design figures from datasheets and
common probe behaviour, not measurements.

## What it does

One or two probes per controller (`IRR_MAX_PROBES` = 2). Each probe is assigned to one or more
zones in Settings → Soil moisture. For scheduled (weather-adjusted) runs:

| Probe reading | Effect on the zone |
|---|---|
| ≥ wet threshold (default 70 %) | Zone skipped. A program whose zones are all wet is skipped as `soil_wet`. |
| ≤ dry threshold (default 35 %) | Zone always watered. In water-balance mode it gets at least the refill from the watering threshold, even if the ET₀ model thinks the soil is still moist. |
| In between | Fixed / percent programs run as usual; water-balance programs follow the deficit. |
| Fault or no reading for 1 h | Ignored: the forecast and the water balance work alone, as without a probe. |

With "Correct the water balance" (default on) every reading resets the deficit of the probe's
zones: wet threshold = 0 mm, dry threshold = TAW × MAD (the watering point of the zone
profile), linear in between. The ET₀ model then carries on from the measured value, so it
no longer drifts over the season. Manual runs and "run as programmed" ignore the probe.

Readings are percent of the span between the two calibration points (dry air = 0 %, water =
100 %). Real soil rarely goes above ~70–80 % of that span.

Fault detection: a reading more than 15 % of the span (at least 150 mV) outside the two
calibration points is a fault: `low` (cut wire, no probe supply, shorted signal: the input
pull-down reads ~0 V) or `high` (signal shorted to the supply, pull-up fitted). Shown in the
web UI, in `state.probes[].status` and over MQTT.

## Which probe

The common 3-wire capacitive boards sold as "Capacitive Soil Moisture Sensor v1.2 / v2.0"
(about 1 to 3 USD) work, **if** they are built right. Cheap batches have known faults; check
before buying in volume:

- Timer chip must be a **TLC555** (CMOS, runs at 3.3 V). Boards with an NE555 need 5 V and
  give a wrong or saturated output at 3.3 V.
- The 662K (or similar) 3.3 V regulator must be fitted.
- The ~1 MΩ resistor from the output filter to GND must be connected to GND. Without it the
  output does not fall back and the probe barely reacts.
- Output at 3.3 V supply, typical: ~2.4–2.8 V in air, ~1.0–1.3 V in water. Calibrate every
  probe anyway.

Probes whose output rises with moisture also work: the calibration can be either way round.

Lifetime: the sensing electrodes are under solder mask, so they do not corrode like resistive
(two-fork) probes. The weak point is the cut PCB edge and the electronics at the top: water
creeps in over a season. Coat the top part (conformal coating or epoxy) and seal with
adhesive-lined heat shrink; insert the probe only up to the line. For the product, a potted
(IP67) capacitive probe with a 0–3 V output is the better choice; it plugs into the same input.

Placement: in the root zone (lawn 5–10 cm, shrubs and beds 15–20 cm), in a spot that gets
average water: not right at a sprinkler head, not at the dry edge. Vertical, firm soil
contact, no air gap.

## Hardware: our own ESP32 board (cost-down)

Per probe input, on a 3-pin pluggable screw terminal (`V+`, `SIG`, `GND`):

```
3V3 ──PTC 50 mA──┬── P-MOSFET (shared, e.g. AO3401) ──┬── V+ terminal
                 │   gate: 100k to source,            │   TVS 3.3 V to GND
                 │   pulled low by 2N7002 (gate =     │
                 │   SOIL_PWR GPIO, 100k to GND)      │
                                                      
SIG terminal ──┬── 22k ──┬── ADC1 GPIO
               │         ├── 47k to GND   (divider 0.68 and pull-down: open wire reads 0 V)
             TVS/ESD     └── 100 nF to GND (RC filter, low impedance for the ADC)
             to GND
GND terminal ── GND
```

- **ADC1 only.** ADC2 cannot be read while Wi-Fi is on. ESP32: GPIO32–39. ESP32-C3: GPIO0–4. ESP32-S3: GPIO1–10.
- **Divider** 22k/47k: the C3 ADC only measures up to ~2.5 V at 12 dB attenuation (S3: ~3.1 V).
  A 3.0 V probe output becomes 2.0 V. The calibration is done through the divider, so the
  firmware needs no ratio.
- **Switched supply** (`CONFIG_IRR_SOIL_PWR_GPIO`, high = on): the probes get power only for
  each reading (every 10 min, ~0.6 s). Saves ~5 mA per probe and keeps the probe cold. One
  switch feeds both inputs. GPIO low or floating at boot = off.
- **Protection:** PTC on the supply (a cable short does not brown out the ESP32), TVS/ESD
  diodes on both terminal pins (long garden cables pick up ESD and nearby lightning).
- Evapo rev A (classic ESP32, `hardware/evapo-a`): probes on IO32 and IO33 (ADC1), supply
  switch on IO5 (AO3400 + AO3401 high-side, 50 mA PTC), 22k/47k dividers on the board.
  ESP32 ADC at 12 dB reads up to ~2.45 V, so the divider is needed there too.
- C3 + OLED reference pins (placeholders, like the relay pins, until the board is drawn):
  probes on GPIO0 and GPIO1, supply switch on GPIO7 (`sdkconfig.defaults.c3-oled`).
- Added cost per board, rough estimate: under 0.5 USD for both inputs plus the terminal.

## Hardware: ZoneFlow rev A

The AUX terminal (GPIO6, ADC1_CH5) takes a probe **if the pull-up R80 is not fitted**
(ZoneFlow pin map: "analogue 0 to 3.3 V through 10k if the pull-up R80 is not fitted"). With
R80 fitted the input reads ~3.3 V and the probe shows a `high` fault. Power the probe from the
5 V sensor terminal; the board's switched 5 V rail also feeds the flow meter, so it stays on
(`CONFIG_IRR_SOIL_PWR_GPIO = -1`). Add a 100k pull-down at AUX so that a cut wire reads 0 V
(fault) instead of floating. `CONFIG_IRR_SOIL_GPIOS = "6"` by default on ZoneFlow.

## Cable

The signal is a slow DC voltage, filtered (RC + 32 samples over ~0.3 s, trimmed mean). Design
figure: up to ~10 m of ordinary 3-core cable. Use twisted or shielded cable when it runs next to
the 24 VAC valve wires (50/60 Hz pickup). Beyond ~20 m, or for many probes, a digital probe
(RS-485/Modbus or SDI-12) is the better route; not supported yet.

## Sonoff 4CH R2 (ESP8285)

Not supported. The ESP8285 ADC pin (TOUT) is not brought out to any header on the 4CH/4CH Pro
(only GPIO2 and the serial pins are, see the Tasmota "Expanding 4CH" page), and its range is
0–1 V, so a probe would need a divider soldered onto the module pin. The Sonoff web UI hides
the setting (`info.soil` absent).

## Firmware and API

- Settings: `soil_pins` (array, one GPIO per probe slot, -1 = none; installer setting) and
  `irrigation.probes[]`: `{ zones: [ids], dry_mv, wet_mv, dry_pct, wet_pct, correct }`.
- `POST /api/soil/read` reads the probes now and returns `{ "mv": [1830, null] }` (calibration).
- `GET /api/info` → `soil: { pins: [{gpio}], probes: 2, switched: true }` (absent = no inputs).
- State: `probes: [{ id, status: off|ok|stale|low|high, zones, mv, pct, level: dry|ok|wet }]`,
  only when a probe input is set. Also in `evapo/<id>/sensors` as `probes`.
- Home Assistant: one `Soil moisture N` sensor (%, device class moisture) per probe with an
  input; removed when the input is set back to none.
- Zone extenders do not read probes; a probe must be wired to the controller.
