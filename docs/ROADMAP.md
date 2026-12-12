# Roadmap

Ordered so Chris can field-test at home early on the Sonoff, while the product hardware is chosen.

| # | Milestone | Output | Done when |
|---|---|---|---|
| M0 | Design | These docs, repo layout | PR merged |
| M1 | Core engine | `core/` portable C: model, scheduler, cycle/soak, skip rules, water balance; host unit tests + CLI simulator replaying a season of Open-Meteo data | Tests pass in CI; simulated season looks sane |
| M2 | Sonoff 4CH R2 test firmware | `firmware/sonoff4ch/`: core + API subset + local MQTT + Open-Meteo + minimal page + OTA | Running Chris's 4 zones for 2 weeks without manual intervention |
| M3 | ESP32 firmware base | `firmware/esp32/` on the chosen board: HAL, Wi-Fi/AP setup, NVS, API, WebSocket, both MQTT clients, embedded broker, OLED, OTA (local) | Feature parity with M2 + OLED + AP setup |
| M4 | Web UI | `webui/`: setup wizard, dashboard, manual, zones, sequence editor, history, settings | Full setup and editing from a phone without other tools |
| M5 | Weather and sensors | Open-Meteo on ESP32, skip rules, rain sensor, BME280, flow meter alarms | Season simulation and live runs agree |
| M6 | Control4 driver | `control4/`: MQTT transport, HTTP fallback, commands/events/variables, zone proxies, WebView | Tested on Chris's Control4 system |
| M7 | Cloud relay | `cloud/`: broker, backend, claim flow, hosted UI, OTA manifest | Remote control from mobile data; OTA rolled out to 2 devices |
| M8 | Productisation | Secure boot + flash encryption, factory provisioning script, labels, 8-zone variant, soil moisture, docs for installers, CE/RED (ESP32 module is pre-certified, end product still needs a declaration) | First client installation |

## Decisions still open

- ESP32 board (other thread). Note: an 8-relay board gives 8 zones **or** 7 zones + master valve/pump. 8 zones + master needs 9 outputs.
- 24 VAC to board supply: most ready-made boards take DC; a small AC→DC module (or rectifier + buck) is needed.
- Open-Meteo commercial plan vs self-hosted instance.
- Cloud hosting provider and pricing model.
