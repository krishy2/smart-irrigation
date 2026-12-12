/*
 * Optional build-time configuration. Copy to local_config.h (gitignored) and fill in.
 * Applied once, on the first boot with an empty configuration (new device, factory reset,
 * or migration from Tasmota). Everything is optional.
 *
 * The values end up in plain text inside build/irrigation.bin: do not share that file.
 */
#pragma once

#define WIFI_SSID "MyNetwork"
#define WIFI_PASS "secret"

/* Plain MQTT only (no TLS on this device). */
#define MQTT_URI  "mqtt://192.168.1.10:1883"
// #define MQTT_USER "irrigation"
// #define MQTT_PASS "secret"

/* Location for the weather forecast. */
// #define LOCATION_LAT 32.8872
// #define LOCATION_LON 13.1913

/* Set this to skip the setup wizard (the web UI then asks for this password). */
// #define ADMIN_PASSWORD "change-me-please"
