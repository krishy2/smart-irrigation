# Smart irrigation controller

Weather-aware irrigation controller with web UI, MQTT and Control4 integration. Product: ESP32 in 4-zone and 8-zone variants. Test bed: Sonoff 4CH R2.

Status: design phase. No firmware yet.

## Docs

| Doc | Content |
|---|---|
| [Architecture](docs/ARCHITECTURE.md) | System overview, firmware components, hardware abstraction, safety |
| [Scheduling](docs/SCHEDULING.md) | Data model, sequence editor, ET₀ water balance, skip rules |
| [MQTT](docs/MQTT.md) | Topics, payloads, Home Assistant discovery |
| [HTTP API](docs/HTTP_API.md) | REST + WebSocket |
| [Control4](docs/CONTROL4.md) | DriverWorks driver over MQTT, HTTP fallback, WebView |
| [Remote access](docs/REMOTE_ACCESS.md) | Cloud relay vs VPN, recommendation |
| [Security](docs/SECURITY.md) | Factory provisioning, setup/AP mode, secure boot, OTA |
| [ESP8285 assessment](docs/ESP8285_ASSESSMENT.md) | Why the Sonoff is a test bed, not the product |
| [Roadmap](docs/ROADMAP.md) | Milestones M0–M8 |

## Layout

```
core/               portable C irrigation engine (shared by both firmwares)
firmware/esp32/     product firmware (ESP-IDF)
firmware/sonoff4ch/ test-bed firmware (Arduino-ESP8266, PlatformIO)
webui/              Preact SPA (served by the device and the cloud)
control4/           DriverWorks driver
cloud/              relay broker + backend
shared/schema/      JSON schemas (zones, programs, settings)
```
