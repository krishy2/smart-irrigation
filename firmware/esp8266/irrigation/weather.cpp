/*
 * Open-Meteo forecast over plain HTTP (no TLS on this variant): ET0 (FAO-56), rain,
 * temperature, wind, sunrise/sunset, 7 past + 7 forecast days (core/forecast.h).
 * Fetched every 3 h, retried after 5 min on failure. The response is kept in /wx.json, so
 * without internet (or after a reboot without internet) the controller keeps adjusting from
 * the last forecast for up to a week ("last known plan"). Open-Meteo is model data only.
 */
#include <ESP8266HTTPClient.h>
#include <ESP8266WiFi.h>
#include <LittleFS.h>

#include "app.h"

#define REFRESH_MS (3UL * 3600 * 1000)
#define RETRY_MS   (5UL * 60 * 1000)
#define LIVE_S     (12UL * 3600)    /* older than this = "last known plan" */
#define MAX_RESP   8192

static uint32_t s_next = 15000;     /* first fetch 15 s after boot (Wi-Fi + SNTP) */
static bool s_now;
static int32_t s_applied = INT32_MIN;

void weather_refresh_now() { s_now = true; }

/* 3-day view + engine input for today. */
void weather_apply(const irr_now_t *now)
{
    int32_t key = now->day * 2 + (g_set.loc.weather_enabled ? 1 : 0);
    if (!now->valid || key == s_applied) return;
    s_applied = key;
    weather_info_t &w = g_weather;
    irr_weather_t ew;
    if (irr_forecast_weather(&w.fc, now->day, &ew) && g_set.loc.weather_enabled) {
        int i = (int)(now->day - w.fc.day0);
        w.today = now->day;
        for (int k = 0; k < 3; k++) {
            int x = i - 1 + k < w.fc.n ? i - 1 + k : i;
            w.et0[k] = w.fc.et0[x];
            w.rain[k] = w.fc.rain[x];
            w.tmin[k] = w.fc.tmin[x];
            w.tmax[k] = w.fc.tmax[x];
            w.wind[k] = w.fc.wind[x];
            w.rain_prob[k] = w.fc.prob[x];
        }
        w.valid = true;
    } else {
        w.valid = false;        /* no forecast for today: programmed run times */
        ew.valid = false;
    }
    irr_engine_set_weather(&g_engine, &ew, now->day);
    app_notify();
}

void weather_plan(irr_plan_src_t *p, const irr_now_t *now)
{
    p->weather_enabled = g_set.loc.weather_enabled;
    p->fetched = (uint32_t)g_weather.fetched;
    p->live = g_weather.fetched && (uint32_t)(app_utc() - g_weather.fetched) < LIVE_S;
    p->days_left = now->valid ? irr_forecast_days_left(&g_weather.fc, now->day) : -1;
}

void weather_start()
{
    File f = LittleFS.open("/wx.json", "r");
    if (!f) return;
    String s = f.readString();
    f.close();
    cJSON *j = cJSON_Parse(s.c_str());
    if (j && irr_forecast_from_json(cJSON_GetObjectItem(j, "fc"), &g_weather.fc)) {
        const cJSON *t = cJSON_GetObjectItem(j, "fetched");
        g_weather.fetched = cJSON_IsNumber(t) ? (time_t)t->valuedouble : 0;
    }
    cJSON_Delete(j);
}

static void save()
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "fetched", (double)g_weather.fetched);
    cJSON_AddItemToObject(j, "fc", irr_forecast_to_json(&g_weather.fc));
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!txt) return;
    File f = LittleFS.open("/wx.json", "w");
    if (f) {
        f.write((const uint8_t *)txt, strlen(txt));
        f.close();
    }
    cJSON_free(txt);
}

static bool fetch()
{
    char url[360];
    irr_forecast_url(url, sizeof(url), "http", g_set.loc.lat, g_set.loc.lon);
    WiFiClient client;
    HTTPClient http;
    http.setTimeout(8000);
    http.setReuse(false);
    if (!http.begin(client, url)) return false;
    int status = http.GET();
    cJSON *j = nullptr;
    if (status == 200 && http.getSize() < MAX_RESP) {
        String body = http.getString();
        j = cJSON_Parse(body.c_str());
    }
    http.end();
    if (!j) {
        snprintf(g_weather.error, sizeof(g_weather.error), "fetch failed (HTTP %d)", status);
        Serial.printf("weather: %s\n", g_weather.error);
        return false;
    }
    irr_forecast_t fc;
    const char *err = irr_forecast_parse(j, &fc);
    if (err) {
        snprintf(g_weather.error, sizeof(g_weather.error), "%s", err);
        cJSON_Delete(j);
        return false;
    }
    const cJSON *tz = cJSON_GetObjectItem(j, "timezone");
    const cJSON *off = cJSON_GetObjectItem(j, "utc_offset_seconds");
    if (g_set.loc.tz_auto && cJSON_IsNumber(off) &&
        (off->valueint != g_set.loc.utc_offset_s || (cJSON_IsString(tz) && strcmp(tz->valuestring, g_set.loc.tz_name)))) {
        g_set.loc.utc_offset_s = off->valueint;
        if (cJSON_IsString(tz)) snprintf(g_set.loc.tz_name, sizeof(g_set.loc.tz_name), "%s", tz->valuestring);
        app_save_settings();
    }
    cJSON_Delete(j);
    g_weather.fc = fc;
    g_weather.fetched = app_utc();
    g_weather.error[0] = 0;
    save();
    s_applied = INT32_MIN;          /* rebuild today's input */
    irr_now_t now;
    app_now(&now);
    weather_apply(&now);
    Serial.printf("weather: ET0 %.1f mm, rain %.1f mm (%u%%)\n", g_engine.weather.et0_today,
                  g_engine.weather.rain_next24, g_engine.weather.rain_prob);
    return true;
}

void weather_loop()
{
    uint32_t now = millis();
    if (!s_now && (int32_t)(now - s_next) < 0) return;
    bool enabled = g_set.loc.weather_enabled && (g_set.loc.lat != 0 || g_set.loc.lon != 0);
    if (!enabled || !g_net.sta_connected) {
        s_next = now + 10000;
        return;
    }
    s_now = false;
    s_next = now + (fetch() ? REFRESH_MS : RETRY_MS);
}
