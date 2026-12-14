# HTTP / WebSocket API (draft)

Base: `http://<device>/api`. JSON. Used by the device web UI (also when shown in the Control4 WebView) and, through MQTT RPC, the cloud UI. Integrations such as the Control4 driver use [MQTT](MQTT.md), not this API.

## Auth

- `POST /api/login` `{user, password}` → session cookie (HttpOnly, SameSite=Strict).
- API tokens (Control4 WebView login, scripts): `Authorization: Bearer <token>`, created in Settings → Integrations, scoped `read` / `control` / `admin`.
- Setup endpoints are open only while the device is unprovisioned (see [SECURITY.md](SECURITY.md)).

## Endpoints

| Method | Path | Purpose |
|---|---|---|
| GET | `/api/info` | Model, firmware, zones, uptime, network |
| GET | `/api/state` | Same as MQTT `state` + zones + sensors |
| POST | `/api/zones/{n}/run` | `{duration}` |
| POST | `/api/zones/{n}/stop` | |
| POST | `/api/stop` | Stop all |
| POST | `/api/mode` | `{mode}` |
| POST | `/api/rain-delay` | `{days}` |
| POST | `/api/budget` | `{pct}` water budget 10..200 % (control scope, for the Home slider) |
| POST | `/api/alerts/clear` | Clear the flow alert (and the high-flow lockout) |
| POST | `/api/soil/read` | ESP32: read the soil probes now (takes ~0.6 s), returns `{ "mv": [1930, null] }` per probe slot. For calibration; the result also updates `state.probes`. See [SOIL_PROBE.md](SOIL_PROBE.md) |
| GET | `/api/usage` | Water usage per zone: `days` (last 31) and `months` (last 13), newest first. Each record: `date`/`month`, `s` (seconds per zone, index = zone id − 1), `l` (litres per zone), `other` (litres with no zone on), `metered`. Plus `metered` (flow meter active now) and `zones` (`id`, `name`, `lpm` = normal flow used for estimates). Without a flow meter, litres = run time × normal flow. |
| GET/PUT | `/api/zones`, `/api/zones/{n}` | Zone config |
| GET/POST | `/api/programs` | List, create |
| GET/PUT/DELETE | `/api/programs/{n}` | Program config |
| POST | `/api/programs/{n}/run` | |
| GET | `/api/programs/{n}/preview?days=7` | Planned runs with adjustments |
| GET | `/api/weather` | Current data, factor, skip reason |
| GET | `/api/history?from=&to=` | Run log, water volume |
| GET/PUT | `/api/settings/{section}` | `network`, `location`, `mqtt`, `cloud`, `sensors`, `skip_rules`, `time` |
| GET/POST/DELETE | `/api/tokens` | Integration tokens |
| POST | `/api/ota` | Firmware upload (admin) |
| GET | `/api/backup`, POST `/api/restore[?location=1]` | Config backup file (envelope `cp-backup`, same as cloud backups, no secrets) / restore it. Restore also accepts the bare config files of older firmware. The file's location is used with `?location=1` or when the unit has none yet. |
| GET | `/api/link` | ESP32, admin: master/extender status, pairing code, paired extenders ([LINK.md](LINK.md)) |
| POST | `/api/link/code` | Master: new pairing code |
| PUT/DELETE | `/api/link/{slot}` | Master: rename (`{name}`) / remove an extender and its zones |

`GET /api/state` also carries `budget_pct`, `flow` (`null` without a meter; else `lpm`, `total_l` since boot, `learned` l/min per zone), `alert` (`null` or `{type: no_flow|leak|high_flow, zone, lpm, lockout}`) and `plan` (`source`: `live` = forecast younger than 12 h, `last_known` = offline, adjusting from the stored forecast, `programmed` = no forecast for today, run times as programmed; `fetched` UTC; `days_left` forecast days after today). `/api/info` lists `flow_pins`; settings key `flow_pin` (−1 = none).

| GET | `/api/installer` | ESP32: `{pin_set, unlocked, expires_in}`; when unlocked also `outputs`, `master_output`, `test` |
| POST | `/api/installer/unlock` | `{pin}` → unlocks this login session for 30 min (5 wrong PINs = 60 s block) |
| POST | `/api/installer/lock` | Lock again (also stops a wiring test) |
| PUT | `/api/installer/pin` | `{pin}` 4–8 digits, `""` removes the PIN. Needs installer access |
| POST | `/api/installer/test` | `{output, seconds}` wiring test: switches one output (0-based, extender outputs allowed) plus the master valve; `seconds` 0 stops, max 600. 409 while watering. Running test also in `state.test` |

### Installer mode (ESP32)

Without an installer PIN nothing changes. With a PIN, an admin session that is not unlocked (the client) cannot: replace the zone list, change a zone's output, create/revoke tokens, upload firmware, change the link (`/api/link` writes), or run the wiring test (403 `installer_required`). `PUT /api/settings` from such a session silently ignores the advanced keys: `mqtt_*`, `temp_pin`, `temp_offset`, `role`, `link_*`, `rep_*`, `irrigation.master`, `irrigation.max_zone_runtime`. Admin-scope tokens count as installer. A factory reset clears the PIN. Settings key `lang` (`en`/`hu`) sets the OLED language.

ESP32 settings keys for the link and repeater (`PUT /api/settings`): `role` (`controller`/`extender`, restarts), `link_enabled`, `link_host`, `link_code`, `rep_enabled`, `rep_ssid`, `rep_pass`.

## Sonoff 4CH R2 differences

Same paths and payloads, except:

- No WebSocket (`/api/info` → `caps.ws:false`); the UI polls `GET /api/state` every 2 s.
- `/api/ota` takes `multipart/form-data` (field `fw`), `.bin` or `.bin.gz`; `/api/info` → `ota { free, size, minimal }` tells the UI whether the two-step path is needed.
- History is kept in RAM only (last 48 runs).
- No cloud settings, no RPC over MQTT.

## WebSocket

`/api/ws` pushes the same messages as MQTT `state`, `zone/<n>/state`, `sensors` and `event`, as `{ "topic":"state", "data":{…} }`. Clients re-sync with `GET /api/state` after reconnect.

Errors: `{ "error":"code", "message":"…" }` with 4xx/5xx status.
