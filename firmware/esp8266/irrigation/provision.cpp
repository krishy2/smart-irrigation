/*
 * First-boot provisioning, so a device migrated over the air comes back on the network:
 *
 * 1. Build-time values from firmware/esp8266/local_config.h (gitignored, see local_config.example.h).
 * 2. Otherwise Wi-Fi and MQTT broker imported from the Tasmota settings left in flash.
 * 3. Otherwise the access point (net.cpp).
 *
 * Tasmota's settings (common/tasmota_settings.h) partly lie inside our LittleFS area,
 * so they are read before LittleFS is formatted.
 */
#include <ESP8266WiFi.h>

#include "app.h"
#include "provision.h"

#if __has_include("../local_config.h")
#include "../local_config.h"
#endif

void provision_first_boot(const tasmota_import_t *tas)
{
    bool changed = false;
#if defined(WIFI_SSID) && defined(WIFI_PASS)
    net_set_wifi(WIFI_SSID, WIFI_PASS);
    changed = true;
    Serial.println("Wi-Fi from build config");
#else
    if (tas->ok) {
        net_set_wifi(tas->ssid, tas->pass);
        changed = true;
        Serial.println("Wi-Fi imported from Tasmota");
    }
#endif
#if defined(MQTT_URI)
    snprintf(g_set.mqtt_uri, sizeof(g_set.mqtt_uri), "%s", MQTT_URI);
    g_set.mqtt_enabled = true;
    changed = true;
#else
    /* Tasmota's default host is empty; only import a real one. */
    if (tas->ok && tas->mqtt_host[0]) {
        snprintf(g_set.mqtt_uri, sizeof(g_set.mqtt_uri), "mqtt://%s:%u", tas->mqtt_host, tas->mqtt_port);
        snprintf(g_set.mqtt_user, sizeof(g_set.mqtt_user), "%s", tas->mqtt_user);
        snprintf(g_set.mqtt_pass, sizeof(g_set.mqtt_pass), "%s", tas->mqtt_pass);
        g_set.mqtt_enabled = true;
        changed = true;
    }
#endif
#if defined(MQTT_USER)
    snprintf(g_set.mqtt_user, sizeof(g_set.mqtt_user), "%s", MQTT_USER);
#endif
#if defined(MQTT_PASS)
    snprintf(g_set.mqtt_pass, sizeof(g_set.mqtt_pass), "%s", MQTT_PASS);
#endif
#if defined(LOCATION_LAT) && defined(LOCATION_LON)
    g_set.loc.lat = LOCATION_LAT;
    g_set.loc.lon = LOCATION_LON;
    changed = true;
#endif
#if defined(ADMIN_PASSWORD)
    /* With an admin password the device is provisioned right away (no setup wizard). */
    settings_set_password(&g_set, ADMIN_PASSWORD);
    g_set.provisioned = true;
    changed = true;
#endif
    if (changed) app_save_settings();
}
