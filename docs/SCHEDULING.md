# Scheduling, sequence editor and ET calculation

## 1. Data model

JSON schemas will live in `shared/schema/`. All durations are seconds, all times local (device time zone from location).

### Zone

| Field | Type | Notes |
|---|---|---|
| `id` | int | 1..N |
| `name` | string | |
| `enabled` | bool | |
| `output` | int | HAL output index |
| `use_master` | bool | Open master valve/pump with this zone |
| `type` | enum | `lawn`, `shrubs`, `trees`, `drip`, `vegetables`, `custom` (sets Kc default) |
| `kc` | float | Crop coefficient (lawn ≈ 0.8, drip shrubs ≈ 0.5) |
| `precip_rate` | float mm/h | From sprinkler type (spray ≈ 40, rotor ≈ 15, drip ≈ 5) or measured |
| `efficiency` | float | 0.5–1.0 (spray 0.7, rotor 0.75, drip 0.9) |
| `root_depth` / `awc` / `mad` | float | For water-balance mode (defaults from type and soil) |
| `max_cycle` / `min_soak` | s | Cycle/soak defaults for this zone |
| `flow_expected` | L/min | Learned or entered, for flow alarms |
| `soil_sensor` | ref, optional | Skip if moisture above threshold |

### Program (sequence)

| Field | Notes |
|---|---|
| `name`, `enabled`, `priority` | |
| `start_times[]` | Fixed time, or `sunrise±min` / `sunset±min` |
| `days` | `weekdays` mask, `interval` (every N days from date), `odd` / `even` |
| `season` | Optional date range, and monthly % adjust (manual mode) |
| `steps[]` | `{zone, duration, max_cycle?, min_soak?}` Order matters. Same zone may appear twice. |
| `zone_delay` | Gap between steps (pressure recovery) |
| `master` | `lead`, `lag` seconds for master valve/pump |
| `weather_adjust` | `off`, `percent`, `water_balance` |
| `skip_rules` | Inherit global or override (rain, freeze, wind) |
| `overlap` | `queue` (default) or `skip` if another program is running |

Global: rain delay (N days), concurrency limit (default 1), max runtime per zone, master valve config.

### Run queue

A run (scheduled, manual zone, manual program, MQTT/C4 command) becomes a list of **slots** `{zone, seconds}` after cycle/soak expansion. The engine executes one queue; `concurrency` > 1 allows parallel zones. Every slot logs actual start, stop, reason, adjustment factor and flow volume.

## 2. Sequence editor (UI)

- Drag-and-drop step list, per-step duration, duplicate/reorder.
- Start times list with sunrise/sunset offsets.
- Day rules picker with next 14 days preview.
- Cycle/soak per step or per zone.
- Preview: timeline of today's/tomorrow's run with weather adjustment applied and total water.
- "Run now", "test each zone for 1 min", copy program, enable/disable.

## 3. Weather adjustment

### Data

Open-Meteo forecast API, fetched every 3 h and at 30 min before each program start:

- daily: `et0_fao_evapotranspiration`, `precipitation_sum`, `precipitation_probability_max`, `temperature_2m_min`, `temperature_2m_max`, `wind_speed_10m_max`
- `past_days=7` (yesterday's actual values, and the 7-day means for the winter shutdown); `forecast_days=7`
- `timezone=auto`, location from setup (lat/lon picked on map or browser geolocation)

Note: Open-Meteo's free API is for non-commercial use. A commercial product needs their paid API plan or a self-hosted Open-Meteo instance. To be decided before sale.

**Run on last known plan** (implemented, `core/src/forecast.c`): the 14-day response is stored in flash. Every day the engine input for *today* is taken from that cache, so without internet (also after a reboot) the controller keeps adjusting, skipping for rain/freeze/wind and updating the water balance from the last forecast for up to 7 days. After that, programs run their programmed times (100 %) until the forecast is back. The UI shows a banner (`state.plan.source` = `last_known` / `programmed`), the OLED marks the rain line `old`.

### Method (default: water balance per zone)

ET₀ is FAO-56 Penman-Monteith, computed by Open-Meteo. Per zone, a soil-water "bucket" is kept:

```
ETc        = ET₀ × Kc                              (mm/day)
deficit   += ETc − effective_rain                  (clamped 0..TAW)
effective_rain = rain_measured_or_forecast × 0.8   (cap at deficit)
TAW        = awc × root_depth                       (mm)
water when deficit ≥ MAD × TAW  (or on every scheduled day in "fixed days" mode)
runtime_s  = deficit / (precip_rate × efficiency) × 3600
```

Bucket updates daily at local midnight with yesterday's actual ET₀ and rain; the scheduled run uses the current deficit. Watering resets it by the applied depth.

### Plant and soil profile

Implemented per zone (`type`, `soil`, `slope`, `profile`; `core/src/model.c irr_zone_apply_profile`):

| | sand | sandy loam | loam | clay loam | clay |
|---|---|---|---|---|---|
| Available water, mm per m of soil | 70 | 120 | 170 | 180 | 170 |
| Intake rate on flat ground, mm/h | 30 | 20 | 12 | 8 | 5 |

Root depth by type: lawn 0.15 m, shrubs 0.45 m, trees 0.75 m, drip / vegetables / custom 0.3 m. Kc by type: lawn 0.8, shrubs 0.5, trees 0.6, drip 0.5, vegetables 0.9, custom 0.7. MAD 0.5 (0.4 for vegetables and sand). Slope multiplies the intake rate: flat 1.0, gentle 0.8, moderate 0.6, steep 0.4.

- `taw = available water × root depth`
- Cycle and soak only when the emitters apply water faster than the soil takes it in (`precip_rate > intake`): a cycle lasts until ~3 mm stands on the surface, `max_cycle = 3 mm / (precip − intake)` (3..60 min, rounded down to a minute); the soak lets that water in, `min_soak = max_cycle × (precip / intake − 1)` (10..120 min, rounded up). Example: spray lawn 35 mm/h on flat loam = 7 min cycles, 14 min soak; on steep clay = 5 min / 83 min. Drip and rotors on most soils need none.

### Water budget

`budget_pct` (10..200 %, Home screen slider 50..150 %) multiplies every weather-adjusted run on top of the weather and monthly factors, also in water-balance mode. A quick seasonal tweak without editing programs.

### Simple mode (`percent`)

For users who set durations by hand: `factor = ET₀_forecast_today / ET₀_reference`, where reference is the typical peak-season ET₀ for that location (calculated at setup). Clamped 0–200%, then reduced by forecast rain.

### Skip rules (global, overridable)

| Rule | Default |
|---|---|
| Rain sensor wet | Skip, until dry + optional delay |
| Forecast rain next 24 h ≥ X mm with probability ≥ Y% | 5 mm, 60% |
| Rain in last 24 h ≥ X mm | 5 mm (water balance mode handles this automatically) |
| Freeze: min temp (forecast or local sensor) ≤ X | 2 °C |
| Wind ≥ X km/h | 30 km/h, off by default (applies to all zones in v1) |
| Soil moisture above threshold | Per zone, if sensor present |
| Manual rain delay | N days |

Each skip/adjust is logged with the reason and shown on the dashboard and OLED.

### Winter shutdown (seasonal)

No scheduled irrigation in the cold season. Climate-based by default, so it works at any latitude without dates:

- Once a day, the 7-day mean of the daily high and of ET₀ are compared with thresholds (defaults 15 °C and 1.0 mm/day). Below either → shut down.
- Resume needs the mean high ≥ threshold + margin (default +3 °C) and ET₀ ≥ its threshold on N days in a row (default 3). The gap and the day count stop it flapping in spring and autumn.
- Optional date mode: a `MM-DD` window for the northern hemisphere, shifted by 6 months automatically for a southern latitude. Or off.
- Skipped runs are logged with reason `season_off`; the dashboard shows a banner; MQTT `state.season.dormant` and a Home Assistant binary sensor expose it. Manual runs still work.

Parameters: web UI Settings → Winter shutdown, or MQTT `cmd/config/system` (`dormancy`), see [MQTT.md](MQTT.md).

### Local sensors

**DS18B20 garden temperature** (implemented, Sonoff and ESP32): GPIO chosen in Settings (default none; ESP32 boards list their free pins in `CONFIG_IRR_TEMP_GPIOS`). Used only by the freeze skip rule: a scheduled run is skipped when the live reading or the forecast low is ≤ `freeze_c`. It is deliberately not used for the winter shutdown (7-day forecast Tmax/ET₀ stays the input there): a single sensor's daily max swings with sun exposure and placement, and the forecast already covers the season trend.

BME280 (temp/humidity/pressure) is optional. Used for freeze check, local min/max, and display. It does not replace forecast ET₀ (one sensor in a shaded box is not accurate enough for ET). Pressure trend can be logged but is not used for decisions in v1.

**Soil moisture probe** (implemented, ESP32 only; see [SOIL_PROBE.md](SOIL_PROBE.md)): up to 2 wired capacitive probes on ADC inputs, each assigned to zones. For scheduled runs a wet reading (≥ `wet_pct`) leaves the zone out (program skipped as `soil_wet` when all its zones are wet), a dry reading (≤ `dry_pct`) always waters it (water balance: at least the refill from the watering threshold). With `correct` each reading resets the zones' deficit (wet = 0 mm, dry = TAW × MAD, linear), so the ET₀ model continues from a measured state. Stale (> 1 h) or out-of-range readings are ignored and the forecast/water balance decide alone.
