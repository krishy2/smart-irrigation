/*
 * Open-Meteo forecast: ET0 (FAO-56), rain, temperature, wind, sunrise/sunset.
 * Fetched every 3 h and on demand. Index 0 = yesterday, 1 = today, 2 = tomorrow.
 */
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/task.h"
#include "irr/engine.h"

static const char *TAG = "weather";
static TaskHandle_t s_task;

#define REFRESH_MS (3 * 3600 * 1000)
#define RETRY_MS   (5 * 60 * 1000)
#define MAX_RESP   8192

/* past_days=7, forecast_days=2: index 6 = yesterday, 7 = today, 8 = tomorrow. */
#define W_DAYS  9
#define W_YEST  6

/* Copy yesterday/today/tomorrow into out[3]; optionally the 7-day mean (index 1..7). */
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

static char *http_get(const char *url, int *status)
{
    esp_http_client_config_t c = { .url = url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 15000 };
    esp_http_client_handle_t h = esp_http_client_init(&c);
    char *buf = NULL;
    *status = 0;
    if (esp_http_client_open(h, 0) == ESP_OK) {
        esp_http_client_fetch_headers(h);
        *status = esp_http_client_get_status_code(h);
        buf = malloc(MAX_RESP);
        int n = 0, r;
        while (buf && n < MAX_RESP - 1 && (r = esp_http_client_read(h, buf + n, MAX_RESP - 1 - n)) > 0) {
            n += r;
        }
        if (buf) buf[n] = 0;
    }
    esp_http_client_cleanup(h);
    return buf;
}

static void fetch(void)
{
    double lat, lon;
    app_lock();
    bool enabled = g_set.weather_enabled && (g_set.lat != 0 || g_set.lon != 0);
    lat = g_set.lat;
    lon = g_set.lon;
    app_unlock();
    if (!enabled || !g_net.sta_connected) {
        return;
    }
    char url[400];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&daily=et0_fao_evapotranspiration,precipitation_sum,precipitation_probability_max,"
             "temperature_2m_min,temperature_2m_max,wind_speed_10m_max,sunrise,sunset"
             "&timezone=auto&past_days=7&forecast_days=2",
             lat, lon);
    int status;
    char *body = http_get(url, &status);
    cJSON *j = body ? cJSON_Parse(body) : NULL;
    free(body);

    app_lock();
    if (!j || status != 200) {
        snprintf(g_weather.error, sizeof(g_weather.error), "fetch failed (HTTP %d)", status);
        ESP_LOGW(TAG, "%s", g_weather.error);
        app_unlock();
        cJSON_Delete(j);
        return;
    }
    const cJSON *daily = cJSON_GetObjectItem(j, "daily");
    weather_info_t w = { 0 };
    float prob[3] = { 0 };
    bool ok = daily && arr3(daily, "et0_fao_evapotranspiration", w.et0, NULL) && arr3(daily, "precipitation_sum", w.rain, NULL) &&
              arr3(daily, "temperature_2m_min", w.tmin, NULL) && arr3(daily, "temperature_2m_max", w.tmax, NULL) &&
              arr3(daily, "wind_speed_10m_max", w.wind, NULL);
    arr3(daily, "precipitation_probability_max", prob, NULL);
    float tmp3[3];
    w.has_week = ok && arr3(daily, "temperature_2m_max", tmp3, &w.tmax_mean7) &&
                 arr3(daily, "et0_fao_evapotranspiration", tmp3, &w.et0_mean7);
    const cJSON *t1 = cJSON_GetArrayItem(cJSON_GetObjectItem(daily, "time"), W_YEST + 1);
    unsigned y, m, d;
    if (!ok || !cJSON_IsString(t1) || sscanf(t1->valuestring, "%u-%u-%u", &y, &m, &d) != 3) {
        snprintf(g_weather.error, sizeof(g_weather.error), "unexpected response");
        app_unlock();
        cJSON_Delete(j);
        return;
    }
    for (int i = 0; i < 3; i++) w.rain_prob[i] = (uint8_t)prob[i];
    w.today = irr_days_from_civil((int)y, m, d);
    w.valid = true;
    w.fetched = app_utc();
    const cJSON *tz = cJSON_GetObjectItem(j, "timezone");
    if (cJSON_IsString(tz)) snprintf(w.tz_name, sizeof(w.tz_name), "%s", tz->valuestring);
    const cJSON *off = cJSON_GetObjectItem(j, "utc_offset_seconds");
    if (g_set.tz_auto && cJSON_IsNumber(off) && off->valueint != g_set.utc_offset_s) {
        g_set.utc_offset_s = off->valueint;
        snprintf(g_set.tz_name, sizeof(g_set.tz_name), "%s", w.tz_name);
        app_save_settings();
    }
    g_weather = w;

    irr_weather_t ew = {
        .valid = true,
        .et0_today = w.et0[1],
        .et0_yesterday = w.et0[0],
        .rain_yesterday = w.rain[0],
        .rain_next24 = w.rain[1],
        .rain_prob = w.rain_prob[1],
        .tmin_today = w.tmin[1],
        .tmax_today = w.tmax[1],
        .wind_max_kmh = w.wind[1],
        .sunrise_min = iso_minute(daily, "sunrise", W_YEST + 1),
        .sunset_min = iso_minute(daily, "sunset", W_YEST + 1),
        .has_week = w.has_week,
        .tmax_mean7 = w.tmax_mean7,
        .et0_mean7 = w.et0_mean7,
    };
    irr_engine_set_weather(&g_engine, &ew, w.today);
    app_unlock();
    cJSON_Delete(j);

    board_rtc_write(app_utc());     /* internet works, so SNTP time is good */
    ESP_LOGI(TAG, "ET0 today %.1f mm, rain %.1f mm (%u%%)", ew.et0_today, ew.rain_next24, ew.rain_prob);
    app_notify();
}

static void task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(10000));   /* let Wi-Fi and SNTP settle */
    for (;;) {
        fetch();
        uint32_t wait = g_weather.valid && !g_weather.error[0] ? REFRESH_MS : RETRY_MS;
        if (g_weather.valid && app_utc() - g_weather.fetched < 600) {
            g_weather.error[0] = 0;
            wait = REFRESH_MS;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait));
    }
}

void weather_refresh_now(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}

void weather_start(void)
{
    xTaskCreate(task, "weather", 8192, NULL, 3, &s_task);
}
