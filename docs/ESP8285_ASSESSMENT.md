# ESP8285 (Sonoff 4CH R2, 1 MB): what fits

**Verdict:** the ESP8285 runs a **LAN-only** variant of the firmware well: same engine, full web UI, MQTT, Open-Meteo, OTA. It cannot be the client product: no TLS budget for cloud access, no secure boot or flash encryption, 4 outputs.

**Decision history:** first planned to stay on stock Tasmota (2026-12-12 morning). Reversed the same day by Chris: our own LAN-only, no-TLS firmware ([firmware/esp8266](../firmware/esp8266/README.md)), with the logic in the device and Control4 parametrizing it over MQTT.

## Flash (1 MB), measured

Layout `1M64`: sketch area 940 KB (0x0–0xEB000), LittleFS 64 KB, 20 KB for EEPROM, RF calibration and SDK Wi-Fi.

| Image | .bin | .bin.gz |
|---|---|---|
| Full firmware (Arduino core 3.1.2, engine, web UI 23 KB gz, MQTT, HTTP client, captive portal) | 420 KB | 312 KB |
| Minimal update image | 310 KB | 225 KB |

The earlier estimate (~440 KB max with OTA) assumed OTA needs half the flash for a full-size second image. ESP8266 OTA is copy-based instead: the new image is staged after the running one, and eboot decompresses `.gz` images. So:

- One-step OTA works today: 420 KB running + 312 KB gzipped upload ≤ 940 KB (204 KB left).
- If the firmware grows, the two-step path (full → minimal → full) allows a full image up to 628 KB.

What made it fit: no TLS client, the shared C engine and cJSON instead of ArduinoJson, and the 23 KB gzipped Preact UI (the old estimate assumed 150 KB).

## RAM, measured (static)

| | Full | Minimal |
|---|---|---|
| Static RAM (data + rodata + bss) | 45.1 / 80 KB | 29.1 / 80 KB |
| IRAM | 60.9 / 64 KB (mostly core + SDK) | 60.4 / 64 KB |

The MQTT receive buffer (up to 4 KB) and JSON documents are allocated on demand. Free heap at runtime is not measured yet (needs hardware). One TLS session (~22–27 KB) would fit; two would not, which is why there is no cloud client on this board.

## Security

No secure boot, no flash encryption, no hardware crypto. Firmware and stored credentials (Wi-Fi password, MQTT password) can be read with a USB-serial adapter. The setup access point is open. Acceptable for a test board at home, not for client devices.

## Other limits

- 4 relays. A master valve/pump costs one zone.
- No WebSocket; the UI polls every 2 s.
- History in RAM only (last 48 runs, lost on reboot).
- Arduino-ESP8266 core is in maintenance mode; ESP8266_RTOS_SDK is deprecated by Espressif.
