# System architecture

Status: draft v0.1 (2026-12-12). Hardware board not selected yet, so the hardware layer is kept abstract.

## 1. Goals

A weather-aware irrigation controller sold to clients in 4-zone and 8-zone variants, built on ESP32.

- **Standalone product.** No cloud, internet, Control4 or Home Assistant is required to water on schedule.
- **Integrations are optional add-ons**: Control4, Home Assistant and any other MQTT-capable system.
- Set up from any phone, tablet or Control4 touchscreen via the device's own web page. Falls back to a Wi-Fi access point when it has no network.
- Adjusts run times from the local weather forecast (Open-Meteo, FAO-56 ET₀).
- Full sequence (program) editor.
- Integrates through MQTT (generic), Home Assistant discovery, and a Control4 driver.
- Remote access for clients without Control4.
- Optional add-ons: rain sensor, flow meter, temperature/barometric sensor, soil moisture.

## 2. Products and codebases

| Target | Role | Firmware | Notes |
|---|---|---|---|
| **ESP32 controller** (4 / 8 zones) | The product | Custom, ESP-IDF (C) | Board TBD. Tasmota rejected: GPL licence conflicts with closed product firmware. |
| **Web UI** | Local and remote UI | Preact + Vite SPA, gzipped into firmware | One codebase for device, cloud and Control4 WebView. |
| **Sonoff 4CH R2** | LAN-only variant, 4 zones | Custom, Arduino ESP8266 core (C/C++) | Same engine, UI and MQTT topics. No TLS, no cloud. |
| **Control4 driver** | C4 integration | DriverWorks (Lua) `.c4z` | MQTT transport only, native controls plus WebView for the editor. |
| **Cloud relay** | Remote access, fleet OTA | MQTT broker + small backend | Optional per client. |

The irrigation logic lives in a **portable C library** (`core/`) with no ESP-IDF dependency, so it is unit-tested and simulated on a PC before it touches hardware.

### Sonoff 4CH R2 (LAN-only variant)

Chris's Sonoff 4CH R2 (ESP8285, 1 MB) runs our own firmware ([firmware/esp8266](../firmware/esp8266/README.md)), built on the Arduino ESP8266 core with the same `core/` engine, web UI and MQTT topics. Trade-offs accepted by Chris: LAN only, no TLS anywhere (Open-Meteo over plain HTTP, plain MQTT), no cloud/remote access, no secure boot. 4 outputs. OTA in one step with gzipped images, or in two steps through a minimal image. Installable over the air from Tasmota. Limits and measured sizes: [ESP8285_ASSESSMENT.md](ESP8285_ASSESSMENT.md).

## 3. Block diagram

```
                ┌──────────────────────── ESP32 controller ────────────────────────┐
 Open-Meteo ◄──►│ Weather svc ─► ET / adjust ─┐                                    │
                │                             ▼                                    │
 Phone/tablet ◄►│ HTTP + WebSocket API ◄─► CORE ENGINE ◄─► Scheduler ◄─ Clock/SNTP  │
 C4 WebView     │  (serves SPA)              (portable C)                          │
                │                             │  ▲                                 │
 Local broker ◄►│ MQTT client (local) ◄───────┤  │                                 │
 Cloud broker ◄►│ MQTT client (cloud, mTLS) ◄─┘  │                                 │
                │                                │                                 │
                │ HAL: outputs (zones + master/pump), rain input, flow (PCNT),     │
                │      OLED + buttons, BME280 (opt), soil moisture (opt)           │
                │ Platform: Wi-Fi/AP provisioning, NVS config, LittleFS logs, OTA  │
                └───────────────────────────────────────────────────────────────────┘
 Control4 controller ── DriverWorks driver ── MQTT ──► device
```

## 4. Firmware (ESP32, ESP-IDF)

### 4.1 Components

| Component | Responsibility |
|---|---|
| `core` | Data model, program evaluation, run queue, cycle/soak, adjustments, skip rules. Pure C, deterministic, takes time and inputs as parameters. |
| `hal` | Abstract interfaces: `outputs`, `inputs`, `display`, `buttons`, `sensors`. One implementation per board. |
| `net` | Wi-Fi station, SoftAP fallback, captive portal, mDNS (`irrigation-XXXX.local`), SNTP. |
| `api_http` | `esp_http_server`: REST + WebSocket push, serves embedded SPA. |
| `mqtt` | Two independent `esp-mqtt` clients: local (user broker) and cloud. Same topic schema. Optional embedded LAN broker (Espressif `mosquitto` component) for Control4 when the site has no broker. |
| `weather` | Open-Meteo fetch, cache, fallbacks. |
| `storage` | Config in NVS (encrypted), run history and event log in LittleFS (ring buffer). |
| `ota` | Pull (cloud manifest) and push (upload via web UI), signed images, rollback. |
| `ui_local` | OLED screens and button navigation. |
| `safety` | Output watchdog, max runtime, boot-safe state. |

Tasks communicate through `esp_event` and queues; only the `core` task touches outputs (through `hal`).

### 4.2 Hardware abstraction

The board thread will pick the hardware. Firmware assumes only:

- N zone outputs (4 or 8) plus 1 master valve/pump output. Driver can be GPIO, I²C expander or shift register.
- Inputs: rain sensor (optional, dry contact, NO/NC configurable; often hard to install, so the forecast alone must work well), flow meter pulse input (ESP32 PCNT), 1–3 buttons.
- Display: 128×64 monochrome OLED (SSD1306/SH1106, I²C).
- Optional I²C sensor (BME280/BMP280) and analog/I²C soil moisture.
- 8-zone variant needs 9 outputs (8 zones + master/pump). An 8-relay board gives 8 zones without master, or 7 + master.
- 24 VAC supply; most ready-made boards need DC, so an AC→DC stage is required. Default: one zone at a time (transformer load), configurable concurrency limit.

Candidate boards (other thread): Waveshare ESP32-S3-ETH-8DI-8RO (8 zones) and ESP32-S3-Relay-6CH (4 zones + master + spare). Board selection is a compile-time Kconfig choice (`BOARD_xxx`) mapping to a pin/driver table.

### 4.3 Flash layout (assumes ≥ 4 MB)

| Partition | Size | Use |
|---|---|---|
| nvs / nvs_keys | 24 KB + 4 KB | Config, encrypted |
| otadata, phy | 8 KB + 4 KB | |
| ota_0 / ota_1 | 1.75 MB each | Firmware with embedded gzipped SPA (atomic UI+FW updates) |
| storage | rest | LittleFS: history, logs, weather cache |

### 4.4 Safety rules

- All outputs off on boot, crash, OTA and config reload.
- Hard max runtime per zone (default 120 min) enforced independently of the schedule.
- Master valve/pump only on while a zone is on (plus configured lead/lag).
- Run is not resumed after power loss mid-run (configurable).
- Schedules only run with valid time (SNTP or RTC); manual runs always allowed.
- Flow alarms (if flow meter): no-flow, high-flow (broken pipe), flow with all valves closed (leak) → stop + alert.

## 5. Scheduling and weather

See [SCHEDULING.md](SCHEDULING.md) for the data model, sequence editor features and ET calculation.

Summary: programs are sequences of zone steps with start times, day rules, cycle/soak, delays and master/pump control. Run times scale daily by a water-balance model fed by Open-Meteo `et0_fao_evapotranspiration` and precipitation. Rain sensor, forecast rain, freeze and wind rules can skip or shorten runs. Forecast and rain sensor complement each other: the forecast avoids watering before rain; the sensor catches rain the forecast missed and local conditions.

## 6. Interfaces

- **HTTP/WebSocket API**: [HTTP_API.md](HTTP_API.md). Used by the device web UI (setup, editor, WebView).
- **MQTT**: [MQTT.md](MQTT.md). The only transport for integrations (Control4, Home Assistant, others). Includes Home Assistant discovery.
- **Control4** (optional): [CONTROL4.md](CONTROL4.md).
- **Home Assistant** (optional): MQTT discovery, see [MQTT.md](MQTT.md).

## 7. Provisioning, remote access, security, OTA

- Setup, AP fallback, factory provisioning, local auth, secure boot, OTA: [SECURITY.md](SECURITY.md).
- Remote access (cloud relay vs VPN, recommendation): [REMOTE_ACCESS.md](REMOTE_ACCESS.md).

## 8. Web UI

- Preact + Vite + TypeScript. Budget ≤ 150 KB gzipped, no external CDN (must work offline in AP mode).
- Transport abstraction: `HttpTransport` (local, same origin) and `MqttRpcTransport` (cloud, MQTT over WebSocket). Screens do not know which they use.
- Screens: dashboard (now/next run, weather, skip reason), manual control, zones, programs (sequence editor), history/water usage, settings (network, location, MQTT, cloud, sensors, users), firmware.
- Responsive for phone, tablet and Control4 T-series touchscreens. `?kiosk=1` hides navigation chrome for WebView.

## 9. Repository layout

```
core/              portable C engine + host unit tests (Unity/CMake)
firmware/esp32/    ESP-IDF project (product)
webui/             Preact SPA
control4/          DriverWorks driver
cloud/             relay backend + broker config
shared/schema/     JSON schemas shared by all of the above
docs/              this documentation
```

## 10. Open questions

1. ESP32 board (separate thread). Affects output driver, flash size, sensor headers.
2. Cloud hosting choice and who pays for it (subscription or included).
3. Languages for UI/OLED (English only at first?).
4. Licence/branding: proprietary firmware assumed.
5. Control4 driver distribution (DriverCentral, direct to dealers).
