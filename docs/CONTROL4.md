# Control4 driver

> **Status (2026-12-12):** implemented in [`control4/`](../control4/README.md) as `cp_mqtt_irrigation.c4z`. It does not carry its own MQTT client: it uses the **MQTT Broker** driver (`cp_mqtt_broker.c4z`) from [krishy2/control4-mqtt](https://github.com/krishy2/control4-mqtt), which has a built-in broker on the controller (port 3883) or connects to an external one. Mode "Smart Irrigation device" parametrizes the device per [MQTT.md](MQTT.md); mode "Tasmota relays" drives a stock-Tasmota board. Once tested, the driver moves into control4-mqtt. The sections below are the original design notes.

Optional integration for the ESP32 controller and the Sonoff 4CH R2 firmware (same MQTT topics). DriverWorks (Lua) driver, packaged as `.c4z`. Transport: **MQTT only**, per Chris's decision. There is no HTTP or WebSocket fallback. A Sonoff still on stock Tasmota is driven in the driver's Tasmota-relays mode.

## Transport

### MQTT

- DriverWorks has no built-in MQTT API that I could find documented. The driver implements a small MQTT 3.1.1 client in Lua over the DriverWorks TCP API (`C4:CreateTCPClient`), the same approach used by existing third-party Control4 MQTT drivers. Those drivers require **Control4 OS 3.3 or later**; we target the same minimum. To verify against the DriverWorks SDK at the start of the driver phase.
- **Which broker?** On the Sonoff: an existing LAN broker (e.g. the Control4 MQTT Broker driver); it has no embedded broker. On the ESP32, default: the irrigation controller runs a small embedded broker (Espressif's `mosquitto` component for ESP-IDF) on the LAN, so the dealer needs no extra server. If the client already has a broker (Home Assistant etc.), the driver and the controller both point to it instead.
- Plain MQTT on port 1883 inside the LAN, username/password per integration. TLS on the Control4 side is not assumed (support in third-party drivers is absent; DriverWorks TLS socket support to verify).
- Topics and payloads: [MQTT.md](MQTT.md). The driver subscribes to `state`, `zone/+/state`, `sensors`, `weather`, `event` and publishes on `cmd/…`.

## What the driver exposes

| Control4 feature | Content |
|---|---|
| Properties | Broker IP/port/credentials, device status, firmware, zone names (read from device) |
| Actions | Stop all, sync names, test zones |
| Commands (Programming) | Run zone N for M min, stop zone, run program N, stop all, set mode auto/off, rain delay N days |
| Events | Zone started/stopped, program started/ended, run skipped (with reason), rain detected, flow alarm, device offline |
| Variables | Running zone, remaining time, mode, rain delay, rain sensor, ET₀, weather factor, flow, temperature, next run |
| Per-zone controls in Navigator | One relay-style proxy per zone (on/off with default duration). Exact proxy type to verify. |
| WebView | Device web UI with `?kiosk=1`, for the sequence editor and settings. URL `http://<device>/?kiosk=1&token=<c4 token>` |

## WebView notes

- The SPA is responsive and has a kiosk mode for T-series touchscreens and the Control4 app.
- Remote access through the Control4 app only reaches the WebView if the app can reach the device's LAN address. Otherwise the cloud UI is used. To test on site.
- The WebView only displays the device's own web UI; it is not a driver transport. Its login token is created on the device (Settings → Integrations).
