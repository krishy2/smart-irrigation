/*
 * Open-Meteo forecast over plain HTTP (no TLS on this variant): ET0 (FAO-56), rain,
 * temperature, wind, sunrise/sunset, and the 7-day means for the winter shutdown.
 * Fetched every 3 h, retried after 5 min on failure. Open-Meteo is model data only
 * (no radar / observed rain).
 */
#include <ESP8266HTTPClient.h>
#include <ESP8266WiFi.h>

#include "app.h"

#define REFRESH_MS (3UL * 3600 * 1000)
#define RETRY_MS   (5UL * 60 * 1000)
#define MAX_RESP   6144

/* past_days=7, forecast_days=2: index 6 = yesterday, 7 = today, 8 = tomorrow. */
#define W_DAYS 9
#define W_YEST 6

static uint32_t s_next = 15000;     /* first fetch 15 s after boot (Wi-Fi + SNTP) */
static bool s_now;

void weather_refresh_now() { s_now = true; }

static bool arr3(const cJSON *daily, const char *key, float out[3], float *mean7)
{
    const cJSON *a = cJSON_GetObjectItem(daily, key);
    if (!cJSON_IsArray(a) || cJSON_GetArraySize(a) < W_DAYS) return false;
    for (int i = 0; i < 3; i++) {
        const cJSON *x = cJSON_GetArrayItem(a, W_YEST + i);
        out[i] = cJSON_IsNumber(x) ? (float)x->valuedouble : 0;
    }
    if (mean7) {
        float sum = 0;
        int n = 0;
        for (int i = W_YEST - 5; i <= W_YEST + 1; i++) {
            const cJSON *x = cJSON_GetArrayItem(a, i);
            if (cJSON_IsNumber(x)) { sum += (float)x->valuedouble; n++; }
        }
        if (n < 5) return false;
        *mean7 = sum / n;
    }
    return true;
}

static int16_t iso_minute(const cJSON *daily, const char *key, int idx)
{
    const cJSON *x = cJSON_GetArrayItem(cJSON_GetObjectItem(daily, key), idx);
    unsigned h, m;
    if (cJSON_IsString(x) && strlen(x->valuestring) >= 16 && sscanf(x->valuestring + 11, "%u:%u", &h, &m) == 2) {
        return (int16_t)(h * 60 + m);
    }
    return 0;
}

static bool fetch()
{
    char url[360];
    snprintf(url, sizeof(url),
             "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&daily=et0_fao_evapotranspiration,precipitation_sum,precipitation_probability_max,"
             "temperature_2m_min,temperature_2m_max,wind_speed_10m_max,sunrise,sunset"
             "&timezone=auto&past_days=7&forecast_days=2",
             g_set.loc.lat, g_set.loc.lon);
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

    const cJSON *daily = cJSON_GetObjectItem(j, "daily");
    weather_info_t w = {};
    float prob[3] = { 0 }, tmp3[3], tmax7 = 0, et07 = 0;
    bool ok = daily && arr3(daily, "et0_fao_evapotranspiration", w.et0, nullptr) &&
              arr3(daily, "precipitation_sum", w.rain, nullptr) && arr3(daily, "temperature_2m_min", w.tmin, nullptr) &&
              arr3(daily, "temperature_2m_max", w.tmax, nullptr) && arr3(daily, "wind_speed_10m_max", w.wind, nullptr);
    arr3(daily, "precipitation_probability_max", prob, nullptr);
    bool week = ok && arr3(daily, "temperature_2m_max", tmp3, &tmax7) && arr3(daily, "et0_fao_evapotranspiration", tmp3, &et07);
    const cJSON *t1 = cJSON_GetArrayItem(cJSON_GetObjectItem(daily, "time"), W_YEST + 1);
    unsigned y, m, d;
    if (!ok || !cJSON_IsString(t1) || sscanf(t1->valuestring, "%u-%u-%u", &y, &m, &d) != 3) {
        snprintf(g_weather.error, sizeof(g_weather.error), "unexpected response");
        cJSON_Delete(j);
        return false;
    }
    for (int i = 0; i < 3; i++) w.rain_prob[i] = (uint8_t)prob[i];
    w.today = irr_days_from_civil((int)y, m, d);
    w.valid = true;
    w.fetched = app_utc();
    const cJSON *tz = cJSON_GetObjectItem(j, "timezone");
    const cJSON *off = cJSON_GetObjectItem(j, "utc_offset_seconds");
    if (g_set.loc.tz_auto && cJSON_IsNumber(off) &&
        (off->valueint != g_set.loc.utc_offset_s || (cJSON_IsString(tz) && strcmp(tz->valuestring, g_set.loc.tz_name)))) {
        g_set.loc.utc_offset_s = off->valueint;
        if (cJSON_IsString(tz)) snprintf(g_set.loc.tz_name, sizeof(g_set.loc.tz_name), "%s", tz->valuestring);
        app_save_settings();
    }
    g_weather = w;

    irr_weather_t ew = {};
    ew.valid = true;
    ew.et0_today = w.et0[1];
    ew.et0_yesterday = w.et0[0];
    ew.rain_yesterday = w.rain[0];
    ew.rain_next24 = w.rain[1];
    ew.rain_prob = w.rain_prob[1];
    ew.tmin_today = w.tmin[1];
    ew.tmax_today = w.tmax[1];
    ew.wind_max_kmh = w.wind[1];
    ew.sunrise_min = iso_minute(daily, "sunrise", W_YEST + 1);
    ew.sunset_min = iso_minute(daily, "sunset", W_YEST + 1);
    ew.has_week = week;
    ew.tmax_mean7 = tmax7;
    ew.et0_mean7 = et07;
    irr_engine_set_weather(&g_engine, &ew, w.today);
    cJSON_Delete(j);
    Serial.printf("weather: ET0 %.1f mm, rain %.1f mm (%u%%), 7d Tmax %.1f C\n", ew.et0_today, ew.rain_next24,
                  ew.rain_prob, tmax7);
    app_notify();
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
