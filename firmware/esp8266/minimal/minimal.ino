/*
 * Minimal image for the two-step OTA on the Sonoff 4CH R2 (1 MB).
 *
 * Only Wi-Fi, an access-point fallback and a firmware upload page. Wi-Fi comes from the
 * SDK store (written by the full firmware), else from local_config.h, else
 * from the Tasmota settings left in flash (when migrating from Tasmota). All relays stay off. Does not touch the LittleFS config, so the full
 * firmware finds its settings again after the second step.
 *
 * Step 1: upload irrigation-minimal.bin from the full firmware (or from Tasmota).
 * Step 2: upload irrigation.bin here.
 */
#include <DNSServer.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>

#include "../common/tasmota_settings.h"
#if __has_include("../local_config.h")
#include "../local_config.h"
#endif

static const uint8_t RELAY[] = { 12, 5, 4, 15 };
static ESP8266WebServer srv(80);
static DNSServer dns;
static bool ap_on;
static String err;
static bool ok, restart;
static uint32_t restart_at;

extern "C" void preinit(void)
{
    for (uint8_t p : RELAY) {
        pinMode(p, OUTPUT);
        digitalWrite(p, LOW);
    }
}

static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html><head><meta name=viewport content="width=device-width,initial-scale=1">
<title>Irrigation update</title><style>body{font-family:system-ui,sans-serif;max-width:420px;margin:40px auto;padding:0 16px;color:#123}
.c{border:1px solid #cdd;border-radius:12px;padding:20px}button{background:#1a7f5a;color:#fff;border:0;border-radius:8px;padding:10px 16px;font-size:15px}
small{color:#678}</style></head><body><div class=c><h2>Firmware update</h2>
<p>This is the minimal update image. Upload the full firmware (<b>irrigation.bin</b>) to finish.</p>
<form method=POST action=/api/ota enctype=multipart/form-data><input type=file name=fw accept=".bin,.gz" required><br><br>
<button>Upload and restart</button></form><p><small>Valves stay off until the full firmware runs.</small></p></div></body></html>)HTML";

static void upload()
{
    HTTPUpload &u = srv.upload();
    if (u.status == UPLOAD_FILE_START) {
        err = "";
        ok = false;
        if (!Update.begin(ESP.getFreeSketchSpace() & ~0xFFFu)) err = Update.getErrorString();
    } else if (u.status == UPLOAD_FILE_WRITE) {
        if (!err.length() && Update.write(u.buf, u.currentSize) != u.currentSize) err = Update.getErrorString();
    } else if (u.status == UPLOAD_FILE_END) {
        if (!err.length()) {
            if (Update.end(true)) ok = true;
            else err = Update.getErrorString();
        }
    } else if (u.status == UPLOAD_FILE_ABORTED) {
        Update.end(false);
        err = "upload aborted";
    }
}

static void done()
{
    bool json = srv.header("Accept").indexOf("json") >= 0;
    if (!ok) {
        String e = err.length() ? err : "no file";
        if (json) srv.send(400, "application/json", "{\"error\":\"ota\",\"message\":\"" + e + "\"}");
        else srv.send(400, "text/plain", "Update failed: " + e);
        return;
    }
    if (json) srv.send(200, "application/json", "{\"ok\":true}");
    else srv.send(200, "text/html", "<meta http-equiv=refresh content=20;url=/>Update installed, restarting...");
    restart = true;
    restart_at = millis() + 800;
}

static void info()
{
    char buf[200];
    snprintf(buf, sizeof(buf),
             "{\"model\":\"SONOFF-4CH\",\"fw\":\"minimal\",\"provisioned\":false,\"ota\":{\"minimal\":true,\"free\":%u,\"size\":%u}}",
             ESP.getFreeSketchSpace(), ESP.getSketchSize());
    srv.send(200, "application/json", buf);
}

static void set_ap(bool on)
{
    if (on == ap_on) return;
    ap_on = on;
    if (on) {
        char ssid[24];
        uint8_t mac[6];
        WiFi.macAddress(mac);
        snprintf(ssid, sizeof(ssid), "Irrigation-%02x%02x", mac[4], mac[5]);
        WiFi.mode(WIFI_AP_STA);
        WiFi.softAP(ssid);
        dns.start(53, "*", IPAddress(192, 168, 4, 1));
    } else {
        dns.stop();
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
    }
}

void setup()
{
    Serial.begin(115200);
    Serial.printf("\nIrrigation minimal update image, sketch %u B, free %u B\n", ESP.getSketchSize(), ESP.getFreeSketchSpace());
    WiFi.persistent(false);         /* never overwrite the stored credentials */
    tasmota_import_t tas;
    if (WiFi.SSID().length()) {
        WiFi.mode(WIFI_STA);
        WiFi.begin();
#if defined(WIFI_SSID) && defined(WIFI_PASS)
    } else if (true) {
        WiFi.mode(WIFI_STA);
        WiFi.begin(WIFI_SSID, WIFI_PASS);
#endif
    } else if (tasmota_import(&tas)) {
        WiFi.mode(WIFI_STA);
        WiFi.begin(tas.ssid, tas.pass);
    } else {
        set_ap(true);
    }
    srv.collectHeaders("Accept");
    srv.on("/", HTTP_GET, [] { srv.send_P(200, "text/html", PAGE); });
    srv.on("/api/info", HTTP_GET, info);
    srv.on("/api/ota", HTTP_POST, done, upload);
    srv.onNotFound([] {
        srv.sendHeader("Location", "/");
        srv.send(302, "text/plain", "");
    });
    srv.begin();
}

void loop()
{
    srv.handleClient();
    if (ap_on) dns.processNextRequest();
    static uint32_t since = millis();
    if (WiFi.status() == WL_CONNECTED) {
        since = millis();
        if (ap_on && WiFi.softAPgetStationNum() == 0) set_ap(false);
    } else if (millis() - since > 60000) {
        set_ap(true);
    }
    if (restart && (int32_t)(millis() - restart_at) > 0) ESP.restart();
}
