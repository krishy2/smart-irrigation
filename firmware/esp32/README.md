# ESP32 product firmware

ESP-IDF v5.4 project. The irrigation logic lives in the portable [`core/`](../../core) component; this folder adds the board drivers (HAL), Wi-Fi/AP setup, HTTP + WebSocket API for the built-in web UI only, MQTT for all integrations (Control4, Home Assistant discovery), Open-Meteo weather, OLED, OTA and NVS storage.

## Build

```sh
# 1. Web UI (optional; without it a placeholder page is embedded)
cd webui && npm ci && npm run build && cd ..

# 2. Firmware (ZoneFlow rev A, ESP32-S3, default)
cd firmware/esp32
idf.py set-target esp32s3 build flash monitor

# Other boards: add the board defaults file
idf.py -B build-evapo -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.evapo-a" set-target esp32 build
idf.py -B build-c3 -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.c3-oled" set-target esp32c3 build
idf.py -B build-ws -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.waveshare-8ch" set-target esp32s3 build
```

Without a local toolchain: `docker run --rm -v $PWD:/p -w /p/firmware/esp32 espressif/idf:v5.4.1 idf.py build`.

Release builds add `sdkconfig.defaults.release` (secure boot v2, flash + NVS encryption). Only use it on production units: it burns eFuses.

Note: the web UI is picked up at CMake configure time. After the first UI build, delete the build folder once (or run `idf.py reconfigure`).

## Boards (select in `idf.py menuconfig` → Irrigation board)

| Board | Target | Outputs | Status |
|---|---|---|---|
| ZoneFlow rev A (default) | ESP32-S3 | 8 zones + master, TCA9539, keep-alive fail-safe, PCF8563 RTC | Driver ported from ZoneFlow (Apache-2.0). Pin map taken from their design files. **Never run on hardware** (no board exists yet). |
| Evapo rev A (our board, `hardware/evapo-a`) | ESP32 (WROOM-32E) | 8 zones + master (4-zone build: `CONFIG_IRR_EVAPO_ZONES=4`), direct triac gates, SSD1306 OLED socket, 3 buttons | Builds. Pins match the KiCad design. **No board built yet.** Load current sense (IO36) not used by the firmware yet. |
| Generic GPIO relays (cost-down C3 + OLED) | ESP32-C3 | configurable list of relay GPIOs, SSD1306 OLED, 1 button | Builds. Pins are placeholders until the cost-down board is drawn. |
| Waveshare ESP32-S3-Relay-6CH | ESP32-S3 | 6 relays | Pins from the Waveshare wiki, unverified. |
| Waveshare ESP32-S3-ETH-8DI-8RO | ESP32-S3 | 8 relays via TCA9554 | Pins/address from the wiki, unverified. |

Not yet ported from ZoneFlow: per-zone current sensing, zero-cross supervision, relay weld check, TFT + encoder UI.

## Behaviour

- First boot / no Wi-Fi for 5 min: opens AP `Evapo-XXXX` with a captive portal for the setup wizard. AP closes 60 s after joining Wi-Fi.
- DS18B20 garden temperature (optional): the web UI offers the GPIOs in `CONFIG_IRR_TEMP_GPIOS` (menuconfig, per board; empty by default on every board because no board's free pins are confirmed yet, which hides the setting). Same behaviour and JSON as the Sonoff firmware: feeds the freeze rule, `sensors.temp` in state/MQTT, HA sensor.
- Soil moisture probes (optional, up to 2): capacitive probes on ADC1 inputs from `CONFIG_IRR_SOIL_GPIOS` (ZoneFlow: AUX, GPIO6, R80 not fitted; C3 + OLED: GPIO0, GPIO1), probe supply switched by `CONFIG_IRR_SOIL_PWR_GPIO` (C3 + OLED: GPIO7). Read every 10 min; dry/wet calibration and zone assignment in Settings. See [docs/SOIL_PROBE.md](../../docs/SOIL_PROBE.md).
- Buttons and OLED: the setup button, plus optional NEXT/PREV buttons (`CONFIG_IRR_BUTTON_NEXT_GPIO` / `_PREV_GPIO`, default none). One button: short press = next page, hold 1 s and release = OK. Three buttons: NEXT/PREV move, OK selects. Hold OK 10 s = AP mode, 30 s = factory reset.
- OLED pages: status, QR code of `http://evapo-<id>.local` (with the IP beside it), network. While the setup AP is open: join instructions, Wi-Fi join QR, `http://192.168.4.1` QR. QR codes from the vendored [qrcodegen](https://github.com/nayuki/QR-Code-generator) (MIT).
- Quick water (no phone needed): OK on a home page opens the menu: Stop watering (when running), Quick water → zone → 1 to 120 min → starts as a manual run. Menus go back home after 30 s idle.
- OLED text in English or Hungarian (Settings → Display language; accents are drawn without the accent).
- Installer mode: an optional installer PIN (web UI Settings → Installer) hides the zone wiring test and advanced setup from the client. See [HTTP_API.md](../../docs/HTTP_API.md#installer-mode-esp32).
- Safety: every valve has a max runtime; the ZoneFlow keep-alive drops all outputs if the firmware stops ticking for 3 s.
- Master / zone extenders: one unit runs the schedule, up to 3 others add their outputs as zones (MQTT link on port 1884, fail-safe off after 10 s without a command). Wi-Fi repeater option (NAT, off by default). See [docs/LINK.md](../../docs/LINK.md).
- OTA via web UI, with rollback if the new image does not confirm within 60 s.
- API: see [docs/HTTP_API.md](../../docs/HTTP_API.md) and [docs/MQTT.md](../../docs/MQTT.md).

## mDNS

`http://evapo-<id>.local` (id = last 3 bytes of the station MAC) plus an `_http._tcp` service (TXT: model, fw, id). The `espressif/mdns` component is fetched from GitHub by the component manager at the first build (see `main/idf_component.yml`), not from the registry. Cost on the S3: +32.3 KB flash, +2.3 KB static RAM, plus its task stack (4 KB) and a few KB heap.

## Not available in this build

A general embedded MQTT broker (for Home Assistant/Control4 without a site broker) needs a component from the Espressif registry; it is deferred. The small broker in `link_broker.c` serves zone extenders only.
