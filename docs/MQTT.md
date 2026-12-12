# MQTT interface

MQTT is mandatory and always available. The device has two independent MQTT clients with the same topic layout:

- **Local**: user's broker (Home Assistant, Node-RED, BMS…). Configured in the web UI. Optional TLS, username/password.
- **Cloud**: the relay broker (see [REMOTE_ACCESS.md](REMOTE_ACCESS.md)). mTLS, device certificate.

Payloads are JSON (UTF-8). Base topic default: `irrig/<device_id>` (configurable for local).

## State (device → broker, retained)

| Topic | Payload |
|---|---|
| `irrig/<id>/status` | `online` / `offline` (LWT) |
| `irrig/<id>/state` | `{ "mode":"auto|off|rain_delay", "running":{ "program":1, "zone":3, "remaining":312 }, "rain_delay_until":null, "next_run":"2026-12-13T05:30:00+01:00" }` |
| `irrig/<id>/zone/<n>/state` | `{ "on":true, "remaining":312, "source":"program|manual|mqtt|c4" }` |
| `irrig/<id>/sensors` | `{ "rain":false, "flow_lpm":12.4, "temp":18.2, "pressure":1013.1, "soil":{ "2":34 } }` |
| `irrig/<id>/weather` | `{ "et0":4.1, "rain_fc":0.0, "factor":0.92, "skip":null }` |
| `irrig/<id>/info` | `{ "model":"IRR-8", "fw":"0.1.0", "ip":"…", "zones":8 }` |

## Events (device → broker, not retained)

`irrig/<id>/event` : `{ "type":"zone_start|zone_stop|program_start|program_end|skip|alarm", "zone":3, "program":1, "reason":"rain_sensor", "volume_l":120, "ts":"…" }`

## Commands (broker → device)

| Topic | Payload |
|---|---|
| `irrig/<id>/cmd/zone/<n>` | `{ "action":"on", "duration":600 }` / `{ "action":"off" }` |
| `irrig/<id>/cmd/program/<n>` | `{ "action":"run" }` / `{ "action":"stop" }` |
| `irrig/<id>/cmd/stop_all` | `{}` |
| `irrig/<id>/cmd/mode` | `{ "mode":"auto|off" }` |
| `irrig/<id>/cmd/rain_delay` | `{ "days":2 }` (0 cancels) |

Simple payloads `ON` / `OFF` / a number of minutes are also accepted on `cmd/zone/<n>` for basic systems.

## RPC (cloud remote UI)

The remote web UI calls the same handlers as the HTTP API through request/response topics:

- request: `irrig/<id>/rpc/req` `{ "id":"uuid", "method":"GET", "path":"/api/programs", "body":… }`
- response: `irrig/<id>/rpc/res/<client>` `{ "id":"uuid", "status":200, "body":… }`

Only enabled on the cloud client. Broker ACLs restrict each user to their own devices.

## Home Assistant discovery

Optional (on by default for local broker). Publishes `homeassistant/…/config` for: one `valve` (or `switch`) per zone, `switch` for auto mode, `number` for rain delay, `binary_sensor` rain, `sensor` flow/temp/pressure/ET₀/factor, `button` stop all.
