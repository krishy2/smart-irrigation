# Can the ESP8285 (Sonoff 4CH R2, 1 MB) run the product firmware?

**Verdict: no for the product, yes for a reduced test-bed firmware.** The ESP8285 can run the core engine, local MQTT, a small web page, Open-Meteo and OTA. It cannot hold the full web UI together with OTA, cannot reliably run two TLS connections, and has no secure boot or flash encryption. The product stays on ESP32 (S3).

## Flash (1 MB)

OTA needs room for the running image and the new one, so usable app size is about half the flash.

| Item | Size (approx.) |
|---|---|
| 1 MB total | 1024 KB |
| Bootloader, config/NVS sectors, Wi-Fi RF cal | ~20 KB |
| Max app image with OTA, no filesystem | ~480 KB |
| Max app image with OTA + 64 KB LittleFS | ~440 KB |

Estimated firmware (Arduino-ESP8266 core, measured ranges from comparable projects, to be confirmed on first build):

| Module | Size |
|---|---|
| Core + Wi-Fi + lwIP | 260–300 KB |
| BearSSL TLS client | 60–80 KB |
| HTTP server + DNS (captive portal) | 30–40 KB |
| MQTT client | ~10 KB |
| JSON (ArduinoJson) | ~20 KB |
| Engine, weather, config, API | 40–60 KB |
| **Total without UI** | **~420–510 KB** |
| Full SPA (gzipped) | ~150 KB |

So the firmware without UI is already at or over the OTA limit when TLS is included. The full UI does not fit.

## RAM

ESP8266/8285 has ~80 KB of user DRAM; ~40–45 KB free heap after Wi-Fi and the web server start.

| Consumer | Heap |
|---|---|
| One BearSSL TLS session (16 KB RX + ~1–4 KB TX buffers + state) | ~22–27 KB (5–8 KB if the server supports MFLN, not guaranteed) |
| Cloud MQTT with mTLS (second TLS session) | another ~22–27 KB |
| Web server + one WebSocket client | ~5–8 KB |
| JSON documents for programs/weather | ~4–8 KB |

One TLS connection at a time is feasible; weather TLS plus cloud mTLS at the same time is not.

## Security

The ESP8266/8285 has no secure boot, no flash encryption and no hardware crypto. Firmware and stored credentials (Wi-Fi password, MQTT/cloud keys) can be read with a USB-serial adapter. Unacceptable for a client product, acceptable on a test board at home.

## Other limits

- 4 relays only. Master valve/pump costs one zone.
- Single core at 80/160 MHz; TLS handshake blocks for ~1–2 s (watchdog-safe if handled carefully).
- Arduino-ESP8266 is in maintenance mode; ESP8266_RTOS_SDK is deprecated by Espressif.

## What the Sonoff firmware will do

| Feature | Sonoff 4CH R2 |
|---|---|
| Core engine (same C library as product) | Yes |
| Programs, cycle/soak, skip rules, ET adjustment | Yes |
| REST API (same as product) | Yes, subset |
| Local MQTT (plain, LAN) incl. HA discovery | Yes |
| Open-Meteo | Yes, one TLS session at a time (or plain HTTP if accepted by Open-Meteo, to verify) |
| AP fallback + setup page | Yes, minimal HTML (~10 KB) |
| Full SPA / sequence editor | Served from a PC or the cloud UI, talking to the device API |
| Cloud relay (mTLS) | No |
| OTA | Yes, signed with an MD5/SHA check, not secure boot |
| Display | No (none on board) |

If the full UI on the Sonoff becomes important, replacing the flash chip with 4 MB (25Q32) removes the flash limit but not the RAM or security limits.
