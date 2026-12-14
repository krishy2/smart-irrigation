# MQTT interface (v1)

MQTT is the only integration transport (Control4, Home Assistant, Node-RED, BMS …). There is no HTTP or WebSocket fallback for integrations; the HTTP API only serves the device's own web UI.

The irrigation logic (schedules, sequences, weather adjustment, safety) runs **in the device**. An integration such as Control4 **parametrizes** the device over MQTT (zones, programs/sequences, location, limits, skip rules) and sends live commands. The device keeps watering on its own when the integration or the broker is offline.

The same topics and payloads are implemented by every firmware:

| Firmware | Model in `info` | Notes |
|---|---|---|
| ESP32 (`firmware/esp32`) | `IRR-4`, `IRR-8`, … | Plain MQTT on the LAN; the cloud client (mTLS) uses the same layout. |
| Sonoff 4CH R2, ESP8285 (`firmware/esp8266`) | `SONOFF-4CH` | LAN only, plain MQTT (no TLS), 4 outputs. |

The command and config handling is shared C code in [`core/src/api.c`](../core/src/api.c), so both firmwares behave identically.

## Conventions

- Base topic `evapo/<id>`, where `<id>` is the last 3 bytes of the Wi-Fi MAC in lower-case hex (e.g. `evapo/a1b2c3`). Configurable in the web UI (MQTT settings).
- Payloads are UTF-8 JSON. Maximum command payload: **4096 bytes** (all models). Larger messages are dropped.
- Device → broker messages are published with QoS 1 on the ESP32 and QoS 0 on the Sonoff (its small client keeps no outgoing queue). Retained state topics make up for a lost message on the next change or reconnect. Subscribe with QoS 0 or 1.
- Commands must be published **non-retained**. The device ignores retained messages on `cmd/…` (so a stale retained command never replays after a reboot).
- Every command may carry an optional `"req"` string (≤ 31 chars). Config commands echo it in `config/result`.
- Ids: zones `1..n_zones`, programs `1..16` (`1..8` on the Sonoff). Weekdays `0 = Sunday … 6 = Saturday`. Durations are in seconds unless the field name says otherwise.

## State (device → broker, retained)

| Topic | Payload |
|---|---|
| `evapo/<id>/status` | `online` / `offline` (LWT) |
| `evapo/<id>/info` | `{ "model":"SONOFF-4CH", "fw":"0.1.0", "ip":"192.168.1.50", "zones":4, "outputs":4, "api":1, "limits":{ "zones":4, "programs":8, "steps":16, "starts":6, "payload":4096 } }` |
| `evapo/<id>/state` | `{ "mode":"auto|off|rain_delay", "rain_delay_until":null, "running":{ "phase":"idle|lead|run|pause", "zone":3, "program":1, "remaining":312, "queue_remaining":900 }, "master_on":false, "next_run":{ "at":"2026-12-13T05:30", "program":1 }, "zones":[…], "sensors":{…}, "last_skip":null, "season":{ "dormant":false, "tmax7":24.3, "et07":4.8 }, "time_valid":true, "local_time":"2026-12-12T14:02" }` |
| `evapo/<id>/zone/<n>/state` | `{ "id":3, "on":true, "remaining":312, "deficit":4.2 }` |
| `evapo/<id>/sensors` | `{ "rain":false, "temp":14.6 }`. `rain` is `null` when no rain input is configured. `temp` (°C, DS18B20 garden sensor) is absent when no sensor GPIO is set, `null` without a valid reading; then `temp_error` is `not_found` or `crc`. `probes` (ESP32, only when a soil probe input is set): `[{ "id":1, "status":"ok|stale|low|high|off", "zones":[1,2], "mv":1930, "pct":45, "level":"dry|ok|wet" }]`; `pct` and `level` are `null` unless `status` is `ok`. |
| `evapo/<id>/weather` | `{ "et0":4.1, "rain_fc":0.0, "factor":92, "skip":null }` (`factor` in %) |

## Events (device → broker, not retained)

`evapo/<id>/event`: `{ "type":"zone_start|zone_stop|program_start|program_end|skip|safety_stop|alert", "zone":3, "program":1, "source":"schedule|manual|remote", "reason":"rain_forecast", "seconds":600, "ts":1765540800 }`

`reason` is present for `skip`: `rain_sensor`, `rain_forecast`, `rain_past`, `freeze`, `wind`, `rain_delay`, `mode_off`, `season` (program date window), `season_off` (winter shutdown), `no_water_needed`, `overlap`, `flow_alert` (high-flow lockout not cleared), `soil_wet` (every zone of the program has a soil probe reading wet). For `alert` (flow meter): `no_flow`, `leak`, `high_flow`, plus `lpm` (measured l/min); `zone` is 0 for a leak. These are the events for push notifications (app/cloud).

`state` also has `budget_pct`, `flow`, `alert` and `plan` (see [HTTP_API.md](HTTP_API.md)).

`season` in `state`: `dormant` is true while the winter shutdown is active (scheduled programs skipped, manual runs still allowed); `tmax7` / `et07` are the 7-day means of the daily high (°C) and ET₀ (mm) used for the decision (absent until weather data is available). `seconds` is the actual run time for `zone_stop` and the planned total for `program_start`. `ts` is UTC epoch seconds.

## Live commands (broker → device)

| Topic | Payload | Effect |
|---|---|---|
| `cmd/zone/<n>` | `{ "action":"on", "duration":600 }` / `{ "action":"off" }` | Run / stop one zone. `duration` defaults to the device's manual default (10 min). Also accepted: `ON`, `OFF`, or a bare number of **minutes**. |
| `cmd/program/<n>` | `{ "action":"run", "adjust":true }` / `{ "action":"stop" }` | Run a program now (`adjust:false` = base durations, no weather scaling). `stop` stops all watering. |
| `cmd/stop_all` | `{}` | Stop everything, clear the queue. |
| `cmd/skip` | `{}` | Skip to the next zone of the running queue. |
| `cmd/mode` | `{ "mode":"auto" }` / `{ "mode":"off" }` | `off` stops watering and blocks schedules. |
| `cmd/rain_delay` | `{ "days":2 }` | Skip scheduled runs for N days (0 cancels, max 30). |
| `cmd/sensor/rain` | `{ "wet":true, "ttl":3600 }` | External rain sensor (e.g. a Control4 contact). Wet blocks scheduled runs when the `rain_sensor` skip rule is on. `ttl` seconds, 0 = until changed. The value is combined (OR) with a wired rain input. Not persisted across reboots. |
| `cmd/weather/refresh` | `{}` | Fetch the forecast now. |
| `cmd/budget` | `{ "pct":90 }` or a bare number | Water budget 10..200 % (saved, bumps the config rev). |
| `cmd/alert/clear` | `{}` | Clear the flow alert and the high-flow lockout. |

All topics are relative to `evapo/<id>/`.

## Configuration (parametrization)

### Published by the device (retained)

Published after connecting, after every change (from MQTT or the web UI) and on `cmd/config/get`.

| Topic | Payload |
|---|---|
| `config/rev` | Revision number, e.g. `17`. Increments on every config change. An integration caches the config and re-reads only when this changes. |
| `config/zones` | Array of zone objects |
| `config/programs` | Array of program ids, e.g. `[1,2,5]` |
| `config/program/<n>` | Program object. A deleted program's topic is cleared (empty retained message). |
| `config/system` | System object |
| `config/location` | Location object |

### Commands (broker → device)

| Topic | Payload | Effect |
|---|---|---|
| `cmd/config/zone/<n>` | Partial zone object | Merge into zone `n` (must exist). |
| `cmd/config/zones` | Array of zone objects | Replace the zone list (count 1..outputs). Array index `i` becomes zone id `i+1`. Stops running watering. |
| `cmd/config/program/<n>` | Partial program object | Merge into program `n`; creates it from defaults if it does not exist. |
| `cmd/config/program/<n>` | `{ "delete":true }` | Delete program `n`. |
| `cmd/config/system` | Partial system object | Merge. |
| `cmd/config/location` | Partial location object | Merge. Refreshes the weather. |
| `cmd/config/get` | `{}` | Re-publish all `config/…` topics. |

"Partial" means missing fields keep their current value. Arrays (`starts`, `steps`, `monthly`, `days.weekdays`) are replaced as a whole when present.

Every change is validated against the complete configuration before it is applied. An invalid change is rejected and nothing is modified. Changes are saved to flash immediately.

Result (device → broker, not retained) on `config/result`:

```json
{ "req":"c4-17", "ok":true,  "target":"program/2", "rev":18 }
{ "req":"c4-18", "ok":false, "target":"program/2", "error":"step duration out of range" }
```

Program edits do not interrupt watering that is already running; they apply from the next start. Changing the zone list (`cmd/config/zones`) or a zone's `output` stops all watering first.

Not configurable over MQTT, by design (lock-out risk): Wi-Fi, MQTT broker settings, admin password, OTA. Those are set in the web UI.

### Zone object

```json
{ "id":1, "enabled":true, "name":"Front lawn", "output":0, "use_master":false,
  "type":"lawn", "soil":"loam", "slope":"flat", "profile":true,
  "kc":0.8, "precip_rate":12, "efficiency":0.75, "taw":25, "mad":0.5,
  "max_cycle":0, "min_soak":0, "flow_expected":0 }
```

| Field | Meaning |
|---|---|
| `output` | Relay index, 0-based (Sonoff: 0..3) |
| `use_master` | Switch the master valve/pump output with this zone |
| `type` | `lawn`, `shrubs`, `trees`, `drip`, `vegetables`, `custom`. Changing the type resets the agronomic defaults below (sent fields still win). |
| `soil` | `sand`, `sandy_loam`, `loam`, `clay_loam`, `clay` |
| `slope` | `flat` (< 5 %), `gentle` (5–8 %), `moderate` (8–12 %), `steep` (> 12 %) |
| `profile` | `true` (default): `kc`, `taw`, `mad`, `max_cycle`, `min_soak` are derived from `type` + `soil` + `slope` + `precip_rate` (sent values for them are ignored). `false`: the values are used as sent. See [SCHEDULING.md](SCHEDULING.md#plant-and-soil-profile). |
| `kc` | Crop coefficient |
| `precip_rate` | Emitter application rate, mm/h |
| `efficiency` | Irrigation efficiency, 0.3..1.0 |
| `taw`, `mad` | Root-zone total available water (mm) and allowed depletion (0..1), water-balance mode |
| `max_cycle`, `min_soak` | Cycle/soak in seconds (0 = off) |
| `flow_expected` | Normal flow, l/min. 0 = use the value learned by the flow meter. Used for high/low-flow alerts and for usage estimates without a meter. |

### Program (sequence) object

```json
{ "id":1, "enabled":true, "name":"Morning",
  "starts":[ { "type":"fixed", "minute":330 }, { "type":"sunset", "minute":-30 } ],
  "days":{ "mode":"weekdays", "weekdays":[1,3,5], "interval":2, "anchor":"2026-12-01" },
  "season":{ "from":"03-01", "to":"10-31" },
  "monthly":[100,100,100,100,100,100,100,100,100,100,100,100],
  "steps":[ { "zone":1, "duration":600, "max_cycle":0, "min_soak":0 },
            { "zone":3, "duration":300 } ],
  "zone_delay":10, "adjust":"water_balance", "overlap":"queue" }
```

| Field | Meaning |
|---|---|
| `starts` | Up to 6. `fixed`: `minute` of day (330 = 05:30). `sunrise` / `sunset`: offset in minutes (needs the weather/location). |
| `days.mode` | `weekdays` (uses `weekdays`), `interval` (every `interval` days from `anchor`), `odd`, `even` |
| `season` | Active date range `MM-DD`, or `null` for all year |
| `monthly` | 12 manual percentages (0..250), applied on top of the weather factor |
| `steps` | The sequence, in order. Up to 32 (16 on the Sonoff). A zone may appear more than once. `max_cycle`/`min_soak` 0 = use the zone's value. `duration` ≤ `system.max_zone_runtime`. |
| `zone_delay` | Seconds between zones |
| `adjust` | `off`, `percent` (ET₀ / `et0_reference`), `water_balance` (per-zone FAO-56 bucket) |
| `overlap` | `queue` (append behind a running program) or `skip` |

### System object

```json
{ "master":{ "enabled":false, "output":3, "lead":2, "lag":5 },
  "skip":{ "rain_sensor":true, "rain_forecast_mm":3, "rain_forecast_prob":60, "rain_past_mm":5,
           "freeze":true, "freeze_c":2, "wind":false, "wind_kmh":35 },
  "dormancy":{ "mode":"climate", "tmax_c":15, "et0_mm":1.0, "margin_c":3, "resume_days":3,
               "from":"11-01", "to":"02-28" },
  "flow":{ "enabled":false, "pulses_per_l":450, "leak_lpm":0.5, "high_pct":150, "low_pct":30,
           "settle":60, "alert_delay":30 },
  "budget_pct":100,
  "max_zone_runtime":7200, "et0_reference":6, "max_adjust_pct":200, "manual_default_min":10 }
```

| Field | Meaning |
|---|---|
| `master` | Master valve / pump output, seconds on before (`lead`) and after (`lag`) a zone |
| `skip` | Skip rules. Rain forecast skips when ≥ `rain_forecast_mm` with probability ≥ `rain_forecast_prob` % (0 = ignore probability). Open-Meteo is model data only (no radar), so `cmd/sensor/rain` is the way to feed a real rain sensor. |
| `dormancy` | Winter shutdown, see below |
| `flow` | Flow meter on a pulse/contact input (GPIO in the device settings, `flow_pin`). `pulses_per_l` = meter K factor (hall sensor ≈ 450; a reed water meter with 10 l/pulse = 0.1). Alerts after `settle` s from a valve change, when the condition lasts `alert_delay` s: **leak** = ≥ `leak_lpm` with no zone on (all outputs forced off); **high_flow** = zone flow > normal × `high_pct` % (stops everything incl. the master valve; scheduled runs are skipped with `flow_alert` until `cmd/alert/clear`); **no_flow** = zone flow < normal × `low_pct` %, or nothing at all (alert only). 0 disables a rule. Each zone's normal flow is learned from runs without an alert (unless `flow_expected` is set). Leak and no-flow detection need ≥ 1 pulse per litre. |
| `probes` | Soil moisture probes (ESP32), one entry per probe slot: `zones` (zone ids), `dry_mv` / `wet_mv` (calibration in air / water), `dry_pct` / `wet_pct` (water at or below / skip at or above), `correct` (reading resets the zones' water balance). Input GPIOs are device settings (`soil_pins`). See [SOIL_PROBE.md](SOIL_PROBE.md). |
| `budget_pct` | Water budget, 10..200 %: multiplies every weather-adjusted run (percent, off and water-balance modes). Manual runs and "run as programmed" are not scaled. |
| `max_zone_runtime` | Software cap per zone run, seconds (60..14400). The output layer additionally enforces a fixed hardware cap that MQTT cannot change (Sonoff: 4 h). |
| `et0_reference` | Typical peak-season ET₀ (mm/day) for `percent` mode |
| `max_adjust_pct` | Upper clamp of the weather factor in `percent` mode |
| `manual_default_min` | Default duration for `cmd/zone/<n>` without `duration` |

#### Winter shutdown (`dormancy`)

Stops scheduled watering in the cold season. Manual and MQTT zone runs still work.

| `mode` | Behaviour |
|---|---|
| `climate` (default) | Once a day, from the last 7 days of weather: shut down when the mean daily high < `tmax_c` (−10..40 °C) **or** the mean ET₀ < `et0_mm` (0..10 mm, 0 = ignore). Resume when the mean high ≥ `tmax_c` + `margin_c` (0..15 °C) and ET₀ ≥ `et0_mm`, on `resume_days` (1..30) days in a row. Works anywhere on the globe without dates. Needs weather enabled; without weather data the state does not change. |
| `dates` | Shut down between `from` and `to` (`"MM-DD"`, may wrap over New Year). Written for the northern hemisphere; with a southern latitude (`lat` < 0) the window is shifted by 6 months automatically. |
| `off` | Never shut down. |

The current state is in `state.season` and on the Home Assistant `binary_sensor` "Winter shutdown". It survives reboots.

### Location object

```json
{ "lat":32.8872, "lon":13.1913, "location_name":"Tripoli", "weather_enabled":true,
  "tz_auto":true, "utc_offset":7200, "tz_name":"Africa/Tripoli" }
```

With `tz_auto` the UTC offset is taken from Open-Meteo for the location. Without it, set `utc_offset` (seconds) yourself.

## Typical Control4 flow

1. Subscribe to `evapo/<id>/#`. Retained topics give the current state and the full configuration.
2. Compare `config/rev` with the cached revision; re-read `config/…` only when it changed.
3. Edit: publish `cmd/config/program/2` with only the changed fields and a `req` id; wait for `config/result` with the same `req`.
4. Live control: `cmd/zone/<n>`, `cmd/program/<n>`, `cmd/stop_all`, `cmd/mode`, `cmd/rain_delay`, `cmd/sensor/rain`.

## Home Assistant discovery

Optional (on by default). Publishes `homeassistant/…/config` for one `switch` per zone, sensors for ET₀ and weather factor, next run, a `binary_sensor` for the winter shutdown, the rain sensor (ESP32, when present), a `Garden temperature` sensor (when a DS18B20 GPIO is set; the entity is removed when it is set back to none), a `Soil moisture N` sensor per soil probe with an input (ESP32, %, same removal rule) and a `button` for stop all.

## Security

LAN brokers are often unauthenticated (the Control4 MQTT broker driver has no auth and no TLS). Anyone who can publish to the broker can control and reconfigure the device. Use broker credentials and ACLs where the broker supports them. The Sonoff firmware supports plain MQTT only (no TLS).

## Cloud RPC (ESP32 only)

The cloud web UI calls the HTTP handlers through request/response topics on the cloud client only:

- request: `evapo/<id>/rpc/req` `{ "id":"uuid", "method":"GET", "path":"/api/programs", "body":… }`
- response: `evapo/<id>/rpc/res/<client>` `{ "id":"uuid", "status":200, "body":… }`

Planned change for the shared backend: the request carries `"reply":"<user id>/<session>"` and the response goes to `evapo/<id>/rpc/res/<user id>/<session>`, so the broker ACL keeps users of one device from reading each other's replies. Cloud topics and ACLs: [SHARED_BACKEND.md](SHARED_BACKEND.md).

## Cloud backup, summary and notifications (ESP32 cloud client, planned)

Platform topics from [SHARED_BACKEND.md](SHARED_BACKEND.md) §5.5 to §5.7, implemented with the cloud client (M7).
The backup envelope is the same JSON as the file from `GET /api/backup` (`app_backup_json()` / `app_backup_apply()`
in `firmware/esp32/main/main.c`, envelope code in `core/src/api.c`): config, location and manual default run time,
never Wi-Fi, passwords, tokens, MQTT credentials, link pairing or cloud identity.

| Topic | Dir | Payload |
|---|---|---|
| `evapo/<id>/backup/data` | device → | Envelope, `"reason":"auto"` 15 min after the last config change (max 1/h), `"manual"` with `"req"` after `sys/backup`, `"pre_restore"` before applying a restore |
| `evapo/<id>/backup/result` | device → | `{"req":"<job>","ok":true}` or `{"req":…,"ok":false,"error":"…"}` |
| `evapo/<id>/sys/backup` | → device | `{"req":"<job>"}` |
| `evapo/<id>/sys/restore` | → device | `{"req":"<job>","backup":<envelope>,"options":{"location":false}}`. The backup's location is applied when `location` is true or the unit has none yet. An 8-zone backup onto a 4-output unit fails validation (`error` from `irr_config_validate`). |
| `evapo/<id>/summary` | device →, retained | `{"state":"active","text":"Zone 2 running, 6 min left","next":<unix>,"alerts":0,"ts":<unix>}`; `state` is `ok`, `active`, `info` (skipped for rain, winter shutdown), `warn` or `fault` |
| `evapo/<id>/notify` | device → | `{"id":"…","kind":"run_done|skip|fault|leak|…","severity":"info|warn|alert","params":{…},"ts":<unix>}` |

Restore payloads can exceed the MQTT client buffer, so the cloud client reassembles `MQTT_EVENT_DATA` chunks
(up to 64 KB) before parsing.
