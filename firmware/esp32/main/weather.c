/*
 * Open-Meteo forecast: ET0 (FAO-56), rain, temperature, wind, sunrise/sunset; 7 past + 7
 * forecast days (core/forecast.h). Fetched every 3 h and on demand, kept in NVS: without
 * internet the controller keeps adjusting from the last forecast for up to a week.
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
#define MAX_RESP   12288

#define LIVE_S     (12 * 3600)     /* older than this = "last known plan" */

static int32_t s_applied = INT32_MIN;

/* 3-day view + engine input for today (lock held). */
void weather_apply(const irr_now_t *now)
{
    int32_t key = now->day * 2 + (g_set.weather_enabled ? 1 : 0);
    if (!now->valid || key == s_applied) return;
    s_applied = key;
    weather_info_t *w = &g_weather;
    irr_weather_t ew;
    if (irr_forecast_weather(&w->fc, now->day, &ew) && g_set.weather_enabled) {
        int i = (int)(now->day - w->fc.day0);
        w->today = now->day;
        for (int k = 0; k < 3; k++) {
            int x = i - 1 + k < w->fc.n ? i - 1 + k : i;
            w->et0[k] = w->fc.et0[x];
            w->rain[k] = w->fc.rain[x];
            w->tmin[k] = w->fc.tmin[x];
            w->tmax[k] = w->fc.tmax[x];
            w->wind[k] = w->fc.wind[x];
            w->rain_prob[k] = w->fc.prob[x];
        }
        w->has_week = ew.has_week;
        w->tmax_mean7 = ew.tmax_mean7;
        w->et0_mean7 = ew.et0_mean7;
        w->valid = true;
    } else {
        w->valid = false;           /* no forecast for today: programmed run times */
        ew.valid = false;
    }
    irr_engine_set_weather(&g_engine, &ew, now->day);
    app_notify();
}

void weather_plan(irr_plan_src_t *p, const irr_now_t *now)
{
    p->weather_enabled = g_set.weather_enabled;
    p->fetched = (uint32_t)g_weather.fetched;
    p->live = g_weather.fetched && (uint32_t)(app_utc() - g_weather.fetched) < LIVE_S;
    p->days_left = now->valid ? irr_forecast_days_left(&g_weather.fc, now->day) : -1;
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
    irr_forecast_url(url, sizeof(url), "https", lat, lon);
    int status;
    char *body = http_get(url, &status);
    cJSON *j = body ? cJSON_Parse(body) : NULL;
    free(body);

    irr_forecast_t fc;
    const char *err = j && status == 200 ? irr_forecast_parse(j, &fc) : "fetch failed";
    app_lock();
    if (err) {
        if (j && status == 200) snprintf(g_weather.error, sizeof(g_weather.error), "%s", err);
        else snprintf(g_weather.error, sizeof(g_weather.error), "fetch failed (HTTP %d)", status);
        ESP_LOGW(TAG, "%s", g_weather.error);
        app_unlock();
        cJSON_Delete(j);
        return;
    }
    const cJSON *tz = cJSON_GetObjectItem(j, "timezone");
    if (cJSON_IsString(tz)) snprintf(g_weather.tz_name, sizeof(g_weather.tz_name), "%s", tz->valuestring);
    const cJSON *off = cJSON_GetObjectItem(j, "utc_offset_seconds");
    if (g_set.tz_auto && cJSON_IsNumber(off) && off->valueint != g_set.utc_offset_s) {
        g_set.utc_offset_s = off->valueint;
        snprintf(g_set.tz_name, sizeof(g_set.tz_name), "%s", g_weather.tz_name);
        app_save_settings();
    }
    cJSON_Delete(j);
    g_weather.fc = fc;
    g_weather.fetched = app_utc();
    g_weather.error[0] = 0;
    cJSON *c = cJSON_CreateObject();
    cJSON_AddNumberToObject(c, "fetched", (double)g_weather.fetched);
    cJSON_AddItemToObject(c, "fc", irr_forecast_to_json(&fc));
    app_store_put("wx", c);
    s_applied = INT32_MIN;              /* rebuild today's input */
    irr_now_t now;
    app_now(&now);
    weather_apply(&now);
    app_unlock();

    board_rtc_write(app_utc());     /* internet works, so SNTP time is good */
    ESP_LOGI(TAG, "ET0 today %.1f mm, rain %.1f mm (%u%%)", g_engine.weather.et0_today, g_engine.weather.rain_next24,
             g_engine.weather.rain_prob);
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
    cJSON *j = app_store_get("wx");
    if (j) {
        app_lock();
        if (irr_forecast_from_json(cJSON_GetObjectItem(j, "fc"), &g_weather.fc)) {
            const cJSON *t = cJSON_GetObjectItem(j, "fetched");
            g_weather.fetched = cJSON_IsNumber(t) ? (time_t)t->valuedouble : 0;
        }
        app_unlock();
        cJSON_Delete(j);
    }
    xTaskCreate(task, "weather", 8192, NULL, 3, &s_task);
}
