# Roadmap

ESP32 standalone product first; integrations (Home Assistant, Control4, cloud) come after the device works on its own. The Sonoff 4CH R2 gets a LAN-only variant of the same firmware (`firmware/esp8266`), used for testing at Chris's home.

| # | Milestone | Output | Done when |
|---|---|---|---|
| M0 | Design | These docs, repo layout | PR merged |
| M1 | Core engine | `core/` portable C: model, scheduler, cycle/soak, skip rules, water balance; host unit tests + CLI simulator replaying a season of Open-Meteo data | Tests pass in CI; simulated season looks sane |
| M2 | Dev board bring-up | Chosen ESP32 board: relays, inputs, OLED, 24 VAC supply, HAL drivers | All outputs/inputs work from a test build |
| M3 | ESP32 standalone firmware | `firmware/esp32/`: core engine, Wi-Fi/AP setup, NVS, API, WebSocket, local MQTT + HA discovery, OLED, OTA (local) | Running Chris's zones for 2 weeks without manual intervention |
| M4 | Web UI | `webui/`: setup wizard, dashboard, manual, zones, sequence editor, history, settings | Full setup and editing from a phone without other tools |
| M5 | Weather and sensors | Open-Meteo on ESP32, skip rules, rain sensor, BME280, flow meter alarms | Season simulation and live runs agree |
| M6 | Control4 driver (optional integration) | `control4/`: MQTT transport (embedded broker), commands/events/variables, zone proxies, WebView | Tested on Chris's Control4 system |
| M7 | Cloud relay | `cloud/`: broker, backend, claim flow, hosted UI, OTA manifest | Remote control from mobile data; OTA rolled out to 2 devices |
| M8 | Productisation | Secure boot + flash encryption, factory provisioning script, labels, 8-zone variant, soil moisture, docs for installers, CE/RED (ESP32 module is pre-certified, end product still needs a declaration) | First client installation |

| S1 | Sonoff 4CH R2 firmware | `firmware/esp8266/`: engine, web UI, MQTT, Open-Meteo over HTTP, two-step OTA, Tasmota migration | Built (2026-12-12). Done when it has run Chris's zones for 2 weeks |

## Decisions still open

- ESP32 board (other thread). Note: an 8-relay board gives 8 zones **or** 7 zones + master valve/pump. 8 zones + master needs 9 outputs.
- 24 VAC to board supply: most ready-made boards take DC; a small AC→DC module (or rectifier + buck) is needed.
- Open-Meteo commercial plan vs self-hosted instance.
- Cloud hosting provider and pricing model.
