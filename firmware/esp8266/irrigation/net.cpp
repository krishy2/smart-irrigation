/*
 * Wi-Fi: station with access-point fallback and captive DNS, SNTP.
 *
 * Unprovisioned or no Wi-Fi configured: AP "Evapo-XXXX" (open; setup is only
 * possible while unprovisioned, everything else needs the admin login).
 * Provisioned: station; if not connected for AP_FALLBACK_S the AP comes up while the
 * station keeps retrying. The AP closes AP_OFF_DELAY_S after the station connects.
 *
 * Wi-Fi credentials are stored by the SDK (WiFi.persistent), so the minimal OTA image
 * can reconnect with them.
 *
 * mDNS (LEAmDNS): http://evapo-<id>.local plus an _http._tcp service; it re-announces by
 * itself whenever the station (or the AP) gets an address.
 */
#include <DNSServer.h>
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>

#include "app.h"

#define AP_FALLBACK_S 300
#define AP_OFF_DELAY_S 60

static DNSServer s_dns;
static uint32_t s_disconnected_since;   /* millis, 0 = connected */
static uint32_t s_connected_at;
static uint32_t s_force_at;           /* millis of a forced AP (button), 0 = none */

static void set_ap(bool on)
{
    if (on == g_net.ap_active) return;
    if (on) {
        WiFi.mode(WIFI_AP_STA);
        WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
        WiFi.softAP(g_net.ap_ssid);
        s_dns.start(53, "*", IPAddress(192, 168, 4, 1));
        Serial.printf("AP on: %s\n", g_net.ap_ssid);
    } else {
        s_dns.stop();
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
        Serial.println("AP off");
    }
    g_net.ap_active = on;
}

void net_start()
{
    snprintf(g_net.ap_ssid, sizeof(g_net.ap_ssid), "Evapo-%s", g_device_id + 2);
    WiFi.persistent(true);
    WiFi.setAutoReconnect(true);
    snprintf(g_net.hostname, sizeof(g_net.hostname), "evapo-%s", g_device_id);
    WiFi.hostname(g_net.hostname);
    String ssid = WiFi.SSID();      /* from SDK flash */
    if (ssid.length()) {
        WiFi.mode(WIFI_STA);
        WiFi.begin();
        snprintf(g_set.wifi_ssid, sizeof(g_set.wifi_ssid), "%s", ssid.c_str());
    }
    s_disconnected_since = millis() | 1;
    if (!ssid.length() || !g_set.provisioned) set_ap(true);
    configTime(0, 0, "pool.ntp.org", "time.google.com");    /* UTC; local offset applied in app_now */
    if (MDNS.begin(g_net.hostname)) {
        MDNS.setInstanceName(g_set.device_name[0] ? g_set.device_name : g_net.hostname);
        MDNS.addService("http", "tcp", 80);
        MDNS.addServiceTxt("http", "tcp", "model", FW_MODEL);
        MDNS.addServiceTxt("http", "tcp", "fw", FW_VERSION);
        MDNS.addServiceTxt("http", "tcp", "id", g_device_id);
    }
}

void net_set_wifi(const char *ssid, const char *pass)
{
    snprintf(g_set.wifi_ssid, sizeof(g_set.wifi_ssid), "%s", ssid);
    WiFi.persistent(true);
    WiFi.begin(ssid, pass);
}

void net_force_ap()
{
    s_force_at = millis() | 1;
    set_ap(true);
}

cJSON *net_scan_json()
{
    int n = WiFi.scanNetworks();
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < n && i < 20; i++) {
        bool dup = false;
        for (int k = 0; k < i; k++) dup |= WiFi.SSID(k) == WiFi.SSID(i);
        if (dup || !WiFi.SSID(i).length()) continue;
        cJSON *x = cJSON_CreateObject();
        cJSON_AddStringToObject(x, "ssid", WiFi.SSID(i).c_str());
        cJSON_AddNumberToObject(x, "rssi", WiFi.RSSI(i));
        cJSON_AddBoolToObject(x, "secure", WiFi.encryptionType(i) != ENC_TYPE_NONE);
        cJSON_AddItemToArray(arr, x);
    }
    WiFi.scanDelete();
    return arr;
}

void net_loop()
{
    if (g_net.ap_active) s_dns.processNextRequest();
    MDNS.update();
    static uint32_t last;
    uint32_t now = millis();
    if (now - last < 500) return;
    last = now;

    bool up = WiFi.status() == WL_CONNECTED;
    if (up && !g_net.sta_connected) {
        s_connected_at = now;
        s_disconnected_since = 0;
        snprintf(g_net.ip, sizeof(g_net.ip), "%s", WiFi.localIP().toString().c_str());
        Serial.printf("Wi-Fi connected, %s\n", g_net.ip);
        app_notify();
    } else if (!up && g_net.sta_connected) {
        s_disconnected_since = now | 1;
        g_net.ip[0] = 0;
        app_notify();
    }
    g_net.sta_connected = up;
    if (up) g_net.rssi = (int8_t)WiFi.RSSI();

    if (s_force_at && now - s_force_at > 15 * 60 * 1000UL && WiFi.softAPgetStationNum() == 0) s_force_at = 0;
    bool want_ap = !g_set.provisioned || !g_set.wifi_ssid[0] || s_force_at ||
                   (!up && s_disconnected_since && now - s_disconnected_since > AP_FALLBACK_S * 1000UL);
    if (!want_ap && g_net.ap_active && up && now - s_connected_at < AP_OFF_DELAY_S * 1000UL) want_ap = true;
    set_ap(want_ap);
}
