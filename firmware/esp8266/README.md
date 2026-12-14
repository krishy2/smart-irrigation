# Sonoff 4CH R2 firmware (ESP8285, 1 MB)

LAN-only variant of the controller for the Sonoff 4CH R2: 4 zones, same engine (`core/`), same web UI and same MQTT topics as the ESP32 product.

**Status: builds, not tested on hardware.** Nothing here has run on a real Sonoff yet.

What it does not have, by design: TLS (anywhere), cloud/remote access, secure boot, flash encryption. Anyone with a USB-serial adapter can read the flash, including the Wi-Fi password. MQTT and OTA are LAN-only.

![Dashboard](../../docs/screenshots/sonoff-dashboard.png)

| | |
|---|---|
| ![Phone](../../docs/screenshots/sonoff-dashboard-phone.png) | ![Winter shutdown](../../docs/screenshots/sonoff-dashboard-winter.png) |
| ![Program editor](../../docs/screenshots/sonoff-program-editor.png) | ![Settings](../../docs/screenshots/sonoff-settings.png) |

## Features

- Shared engine: programs/sequences, cycle and soak, ET₀ water balance or percent adjustment, skip rules (rain, freeze, wind), rain delay, winter shutdown.
- Weather: Open-Meteo over plain HTTP (`http://api.open-meteo.com/v1/forecast`), every 3 h, 7 past days + 2 forecast days. Open-Meteo has no live/radar rain, so skip and scaling use the forecast.
- Web UI (Preact, 36 KB gzipped, English and Hungarian, served from flash): setup wizard, dashboard, manual runs, zones, full sequence editor, history (RAM, last 48 runs), settings, backup/restore, firmware upload. No WebSocket on this board; the UI polls `/api/state` every 2 s.
- MQTT 3.1.1, plain TCP only (`mqtt://`). Same topics and config API as the ESP32 ([docs/MQTT.md](../../docs/MQTT.md)), so Control4 can fully parametrize it. Home Assistant discovery. QoS 0 publishes.
- Access point `Evapo-xxxx` (open, 192.168.4.1, captive portal) when unprovisioned, without Wi-Fi for 5 min, or forced with the button.

## Toolchain

Arduino ESP8266 core 3.1.2 + [makeEspArduino](https://github.com/plerup/makeEspArduino), toolchain from GitHub releases (gcc 10.3).

- ESP8266_RTOS_SDK was rejected: deprecated by Espressif, and its toolchain is only on dl.espressif.com.
- The Arduino core uses the standard eboot bootloader, which is what Tasmota uses, so OTA images are interchangeable both ways.
- Licence: the core is LGPL-2.1. Shipping binaries means offering the object files (or source) so users can relink against a modified core.

```sh
cd firmware/esp8266
make tools      # once: core 3.1.2, toolchain, makeEspArduino, cJSON into .deps/
make            # build/evapo.bin(.gz), build/evapo-minimal.bin(.gz), size report
make flash PORT=/dev/ttyUSB0
```

The web UI is embedded from `webui/dist/index.html.gz` (`npm run build` in `webui/` first). CI builds both images (job `sonoff`).

### Your Wi-Fi in the build (optional)

Copy `local_config.example.h` to `local_config.h` (gitignored, never commit it) and fill in `WIFI_SSID`/`WIFI_PASS`, optionally `MQTT_URI`/`MQTT_USER`/`MQTT_PASS`, location and `ADMIN_PASSWORD`. Values apply once, on the first boot with an empty configuration. They end up in plain text in the `.bin`, so don't share that file.

## Sizes (measured, this build)

Flash layout `1M64`: sketch area 0x0–0xEB000 (940 KB), LittleFS 64 KB (0xEB000–0xFB000), EEPROM, RF cal and SDK Wi-Fi above.

| Image | .bin | .bin.gz |
|---|---|---|
| `evapo.bin` (full) | 458.0 KB | 342.6 KB |
| `evapo-minimal.bin` | 310.0 KB | 225.3 KB |

| OTA path | Fits | Free after |
|---|---|---|
| full → full `.bin` (one step) | yes | 20 KB |
| full → full `.bin.gz` (one step) | yes | 136 KB |
| full → minimal → full (two step) | yes | 168 KB |
| Largest full image the two-step path allows | | 628 KB |

RAM: static 45.4 KB of 80 KB (minimal 29.1 KB). IRAM 61.2 / 64 KB (93%, mostly the core and SDK). Free heap at runtime not measured yet.

mDNS (LEAmDNS from the core) costs +20.7 KB .bin / +14.6 KB .gz, +0.2 KB static RAM, +0.4 KB IRAM; its heap use (a few KB) is not measured on hardware yet. The device answers as `evapo-<id>.local` and advertises `_http._tcp` (TXT: model, fw, id).

## OTA

OTA on the ESP8266 is copy-based: the new image is staged in the free space after the running one, then eboot copies (and decompresses `.gz`) it to 0x0. So running + new must fit in 940 KB.

- **Normal update:** Settings → Firmware → upload `evapo.bin.gz` (or `.bin`). Refused while a zone is running.
- **Two-step (when the image no longer fits next to itself):** upload `evapo-minimal.bin.gz`; the device reboots into a small upload page (relays off, same Wi-Fi); upload `evapo.bin.gz` there. The configuration in LittleFS is kept. The UI says when this is needed.

## Migrating from Tasmota

Tasmota accepts our images through **Firmware Upgrade → Upgrade by file upload**: same bootloader, it checks only the magic byte (0xE9, or 0x1F for gzip) and the flash size in the header (1 MB, DOUT). Checked against the Tasmota source; **not tried on a device**.

1. In Tasmota, open **Information** and note **Free Program Space**.
2. If it is **≥ 343 KB**, upload `evapo.bin.gz` directly. Tasmota 16.0.0 full (`tasmota.bin`, 651 KB) leaves about 348 KB on a 1 MB device, so this should work for a stock Tasmota.
3. Otherwise upload `evapo-minimal.bin.gz` (225 KB) first, then `evapo.bin.gz` from the page it shows. No `tasmota-minimal` needed.
4. On its first boot the firmware gets Wi-Fi in this order:
   1. `local_config.h`, if you built with one;
   2. the SSID/password (and MQTT host/user/password) **imported from Tasmota's settings** left in flash;
   3. otherwise the `Evapo-xxxx` access point.
   The minimal image does the same, so you are not locked out between steps.
5. Open `http://evapo-<id>.local` (id = last 6 hex digits of the MAC, shown in Settings → Local address) or find the device on your router, open it and finish the setup wizard (admin password, location, zones), or let Control4 push the config over MQTT.

How the import works: before a web upload Tasmota calls `SettingsSave(1)`, which writes its settings page to sector 0xFB. The upload staging can overwrite Tasmota's rotating copies (0xF4–0xFA) but not 0xFB, and our LittleFS ends below 0xFB. The firmware reads 0xF4–0xFB, keeps the newest page with a valid CRC32, and only then formats LittleFS. Read-only; the code is in `common/tasmota_settings.h`. If Tasmota's settings layout changes in a future version, the import fails safely to the access point.

**Back to Tasmota:** upload `tasmota-minimal.bin.gz` (258 KB) from our Settings → Firmware, then `tasmota.bin.gz` from Tasmota. Our firmware never writes sector 0xFB, so Tasmota will probably come back with its old settings; if not, it starts with defaults (its own access point).

## Hardware

| Function | GPIO |
|---|---|
| Relays 1–4 | 12, 5, 4, 15 |
| Buttons 1–4 | 0, 9, 10, 14 |
| LED (blue, active low) | 13 |
| DS18B20 garden temperature (optional) | 2, 3 (RX) or 1 (TX), chosen in Settings |
| Soil moisture probe | not supported: the ADC pin (TOUT) is not on any header and its range is 0–1 V ([SOIL_PROBE.md](../../docs/SOIL_PROBE.md#sonoff-4ch-r2-esp8285)) |

- **Buttons:** short press starts zone *n* for the manual default time, or stops it. Button 1 held 10 s: access point for 15 min. Held 30 s: factory reset.
- **DS18B20 (optional):** Settings → Garden temperature → pick the GPIO (default *None*). Wire DQ to the pin with a 4.7 kΩ pull-up to 3.3 V, VDD to 3.3 V, GND to GND (parasite power also works). GPIO2 is the best choice: its boot-strap requirement (high at boot) is met by the pull-up. GPIO3/GPIO1 are the RX/TX pads of the programming header: choosing them turns off serial input / the serial log. Relay, button, LED and flash pins are never offered. Read every 15 s; the reading feeds the **freeze** skip rule (alongside the forecast low), and shows on Home, in `state.sensors.temp` and on `evapo/<id>/sensors`. One sensor per pin; DS18B20 only (not DS18S20). Not yet tested on hardware.
- **LED:** fast blink = access point, slow blink = no Wi-Fi, short flash = MQTT enabled but not connected, on = OK.

## Safety

- All relays driven low in `preinit()`, before anything else runs; the minimal image does the same.
- Hardware run cap, independent of the engine: a zone output is forced off after `max_zone_runtime` + 2 min (never more than 4 h), the master output after 4 h. Trip → stop all, `SAFETY_STOP` event.
- OTA refused while irrigating; all outputs off before flashing.
- Retained MQTT commands are ignored, so a stale retained message cannot start a valve after a reconnect.

## Layout

```
Makefile                build, flash, sizes, tools
local_config.example.h  optional build-time Wi-Fi/MQTT (copy to local_config.h)
common/                 Tasmota settings import (shared by both images)
irrigation/             full firmware: app, board, net, web, mqtt, weather, provision, settings, history
minimal/                minimal update image for the two-step OTA
tools/                  embed.py (web UI → www.h), sizes.py (flash budget)
```
