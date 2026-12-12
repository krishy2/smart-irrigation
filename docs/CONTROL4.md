# Control4 driver

DriverWorks (Lua) driver, packaged as `.c4z`. Primary transport: **MQTT**, per Chris's decision.

## Transport

### MQTT (primary)

- DriverWorks has no built-in MQTT API that I could find documented. The driver implements a small MQTT 3.1.1 client in Lua over the DriverWorks TCP API (`C4:CreateTCPClient`), the same approach used by existing third-party Control4 MQTT drivers. Those drivers require **Control4 OS 3.3 or later**; we target the same minimum. To verify against the DriverWorks SDK at the start of the driver phase.
- **Which broker?** Default: the irrigation controller runs a small embedded broker (Espressif's `mosquitto` component for ESP-IDF) on the LAN, so the dealer needs no extra server. If the client already has a broker (Home Assistant etc.), the driver and the controller both point to it instead.
- Plain MQTT on port 1883 inside the LAN, username/password per integration. TLS on the Control4 side is not assumed (support in third-party drivers is absent; DriverWorks TLS socket support to verify).
- Topics and payloads: [MQTT.md](MQTT.md). The driver subscribes to `state`, `zone/+/state`, `sensors`, `weather`, `event` and publishes on `cmd/…`.

### Fallback: HTTP + WebSocket

For OS versions before 3.3, or sites where MQTT is blocked: `C4:urlGet`/`urlPost` against the [HTTP API](HTTP_API.md) plus a WebSocket (or polling every 5 s) for state. Same driver, chosen in a property. Both paths share one Lua state model, so features are identical.

The Sonoff test bed has no embedded broker (RAM), so it is tested with an external broker or the HTTP fallback.

## What the driver exposes

| Control4 feature | Content |
|---|---|
| Properties | Connection (MQTT/HTTP), broker IP/port/credentials or device IP/token, device status, firmware, zone names (read from device) |
| Actions | Stop all, sync names, test zones |
| Commands (Programming) | Run zone N for M min, stop zone, run program N, stop all, set mode auto/off, rain delay N days |
| Events | Zone started/stopped, program started/ended, run skipped (with reason), rain detected, flow alarm, device offline |
| Variables | Running zone, remaining time, mode, rain delay, rain sensor, ET₀, weather factor, flow, temperature, next run |
| Per-zone controls in Navigator | One relay-style proxy per zone (on/off with default duration). Exact proxy type to verify. |
| WebView | Device web UI with `?kiosk=1`, for the sequence editor and settings. URL `http://<device>/?kiosk=1&token=<c4 token>` |

## WebView notes

- The SPA is responsive and has a kiosk mode for T-series touchscreens and the Control4 app.
- Remote access through the Control4 app only reaches the WebView if the app can reach the device's LAN address. Otherwise the cloud UI is used. To test on site.
- Integration token is created on the device (Settings → Integrations) and pasted into the driver properties.
