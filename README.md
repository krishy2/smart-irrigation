# Evapo

Evapo is a standalone weather-aware irrigation controller on ESP32, in 4-zone and 8-zone variants. Optional integrations: MQTT, Home Assistant, Control4, cloud remote access.

A LAN-only variant runs on the Sonoff 4CH R2 (ESP8285, 1 MB): same engine, web UI and MQTT topics, 4 zones, no TLS or cloud. It can be installed over the air from Tasmota.

Status: firmware builds for ESP32 (ZoneFlow, Waveshare 8CH, C3 + OLED) and the Sonoff. Not tested on hardware yet.

| Firmware | Docs |
|---|---|
| ESP32 product | [firmware/esp32](firmware/esp32/README.md) |
| Sonoff 4CH R2 (ESP8285) | [firmware/esp8266](firmware/esp8266/README.md) (build, sizes, OTA, Tasmota migration) |

## Docs

| Doc | Content |
|---|---|
| [Architecture](docs/ARCHITECTURE.md) | System overview, firmware components, hardware abstraction, safety |
| [Scheduling](docs/SCHEDULING.md) | Data model, sequence editor, ET₀ water balance, skip rules |
| [MQTT](docs/MQTT.md) | Topics, payloads, Home Assistant discovery |
| [HTTP API](docs/HTTP_API.md) | REST + WebSocket |
| [Control4](docs/CONTROL4.md) | DriverWorks driver over MQTT, WebView for the editor |
| [Soil probe](docs/SOIL_PROBE.md) | Wired capacitive soil moisture probe: behaviour, input circuit, ZoneFlow AUX, cable |
| [Remote access](docs/REMOTE_ACCESS.md) | Cloud relay vs VPN, recommendation |
| [Security](docs/SECURITY.md) | Factory provisioning, setup/AP mode, secure boot, OTA |
| [ESP8285 assessment](docs/ESP8285_ASSESSMENT.md) | What the ESP8285/Sonoff can and cannot do, measured sizes |
| [Roadmap](docs/ROADMAP.md) | Milestones M0–M8 |

## Layout

```
core/               portable C irrigation engine (host-testable)
firmware/esp32/     product firmware (ESP-IDF)
firmware/esp8266/   Sonoff 4CH R2 LAN-only firmware (Arduino ESP8266 core)
webui/              Preact SPA (served by the device and the cloud)
control4/           DriverWorks driver
cloud/              relay broker + backend
shared/schema/      JSON schemas (zones, programs, settings)
```
