#include "irr/forecast.h"

#include <stdio.h>
#include <string.h>

#include "irr/engine.h"

void irr_forecast_url(char *buf, size_t n, const char *scheme, double lat, double lon)
{
    snprintf(buf, n,
             "%s://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&daily=et0_fao_evapotranspiration,precipitation_sum,precipitation_probability_max,"
             "temperature_2m_min,temperature_2m_max,wind_speed_10m_max,sunrise,sunset"
             "&timezone=auto&past_days=%d&forecast_days=%d",
             scheme, lat, lon, IRR_FC_PAST, IRR_FC_AHEAD);
}

static bool num_array(const cJSON *daily, const char *key, float *out, int n, bool required)
{
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(daily, key);
    if (!cJSON_IsArray(a) || cJSON_GetArraySize(a) < n) {
        if (!required) memset(out, 0, sizeof(float) * (size_t)n);
        return !required;
    }
    for (int i = 0; i < n; i++) {
        const cJSON *x = cJSON_GetArrayItem(a, i);
        out[i] = cJSON_IsNumber(x) ? (float)x->valuedouble : 0;
    }
    return true;
}

static void minutes(const cJSON *daily, const char *key, int16_t *out, int n)
{
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(daily, key);
    for (int i = 0; i < n; i++) {
        const cJSON *x = cJSON_GetArrayItem(a, i);
        unsigned h, m;
        out[i] = 0;
        if (cJSON_IsString(x) && strlen(x->valuestring) >= 16 && sscanf(x->valuestring + 11, "%u:%u", &h, &m) == 2) {
            out[i] = (int16_t)(h * 60 + m);
        }
    }
}

const char *irr_forecast_parse(const cJSON *j, irr_forecast_t *fc)
{
    const cJSON *daily = cJSON_GetObjectItemCaseSensitive(j, "daily");
    const cJSON *time = cJSON_GetObjectItemCaseSensitive(daily, "time");
    int n = cJSON_GetArraySize(time);
    if (!cJSON_IsArray(time) || n < IRR_FC_PAST + 2) return "unexpected response";
    if (n > IRR_FC_DAYS) n = IRR_FC_DAYS;
    const cJSON *t0 = cJSON_GetArrayItem(time, 0);
    unsigned y, m, d;
    if (!cJSON_IsString(t0) || sscanf(t0->valuestring, "%u-%u-%u", &y, &m, &d) != 3) return "unexpected response";
    irr_forecast_t f;
    memset(&f, 0, sizeof(f));
    float prob[IRR_FC_DAYS];
    if (!num_array(daily, "et0_fao_evapotranspiration", f.et0, n, true) ||
        !num_array(daily, "precipitation_sum", f.rain, n, true) ||
        !num_array(daily, "temperature_2m_min", f.tmin, n, true) ||
        !num_array(daily, "temperature_2m_max", f.tmax, n, true) ||
        !num_array(daily, "wind_speed_10m_max", f.wind, n, true)) {
        return "unexpected response";
    }
    num_array(daily, "precipitation_probability_max", prob, n, false);
    for (int i = 0; i < n; i++) f.prob[i] = (uint8_t)(prob[i] < 0 ? 0 : prob[i] > 100 ? 100 : prob[i]);
    minutes(daily, "sunrise", f.sunrise, n);
    minutes(daily, "sunset", f.sunset, n);
    f.day0 = irr_days_from_civil((int)y, m, d);
    f.n = (uint8_t)n;
    f.valid = true;
    *fc = f;
    return NULL;
}

int irr_forecast_days_left(const irr_forecast_t *fc, int32_t today)
{
    if (!fc->valid) return -1;
    int32_t i = today - fc->day0;
    if (i < 1 || i >= fc->n) return -1;     /* need yesterday too */
    return (int)(fc->n - 1 - i);
}

bool irr_forecast_weather(const irr_forecast_t *fc, int32_t today, irr_weather_t *w)
{
    memset(w, 0, sizeof(*w));
    if (irr_forecast_days_left(fc, today) < 0) return false;
    int i = (int)(today - fc->day0);
    w->valid = true;
    w->et0_today = fc->et0[i];
    w->et0_yesterday = fc->et0[i - 1];
    w->rain_yesterday = fc->rain[i - 1];
    w->rain_next24 = fc->rain[i];
    w->rain_prob = fc->prob[i];
    w->tmin_today = fc->tmin[i];
    w->tmax_today = fc->tmax[i];
    w->wind_max_kmh = fc->wind[i];
    w->sunrise_min = fc->sunrise[i];
    w->sunset_min = fc->sunset[i];
    if (i >= 4) {           /* 7-day means (today and up to 6 days back), need >= 5 days */
        float st = 0, se = 0;
        int k = 0;
        for (int x = i; x >= 0 && x > i - 7; x--, k++) {
            st += fc->tmax[x];
            se += fc->et0[x];
        }
        w->has_week = true;
        w->tmax_mean7 = st / k;
        w->et0_mean7 = se / k;
    }
    return true;
}

static void put_arr(cJSON *j, const char *k, const float *v, int n)
{
    cJSON *a = cJSON_AddArrayToObject(j, k);
    for (int i = 0; i < n; i++) cJSON_AddItemToArray(a, cJSON_CreateNumber((int)(v[i] * 100 + (v[i] < 0 ? -0.5f : 0.5f)) / 100.0));
}

cJSON *irr_forecast_to_json(const irr_forecast_t *fc)
{
    cJSON *j = cJSON_CreateObject();
    if (!fc->valid) return j;
    cJSON_AddNumberToObject(j, "day0", fc->day0);
    put_arr(j, "et0", fc->et0, fc->n);
    put_arr(j, "rain", fc->rain, fc->n);
    put_arr(j, "tmin", fc->tmin, fc->n);
    put_arr(j, "tmax", fc->tmax, fc->n);
    put_arr(j, "wind", fc->wind, fc->n);
    float tmp[IRR_FC_DAYS];
    for (int i = 0; i < fc->n; i++) tmp[i] = fc->prob[i];
    put_arr(j, "prob", tmp, fc->n);
    for (int i = 0; i < fc->n; i++) tmp[i] = fc->sunrise[i];
    put_arr(j, "sunrise", tmp, fc->n);
    for (int i = 0; i < fc->n; i++) tmp[i] = fc->sunset[i];
    put_arr(j, "sunset", tmp, fc->n);
    return j;
}

static bool get_arr(const cJSON *j, const char *k, float *v, int n)
{
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(j, k);
    if (!cJSON_IsArray(a) || cJSON_GetArraySize(a) != n) return false;
    for (int i = 0; i < n; i++) {
        const cJSON *x = cJSON_GetArrayItem(a, i);
        v[i] = cJSON_IsNumber(x) ? (float)x->valuedouble : 0;
    }
    return true;
}

bool irr_forecast_from_json(const cJSON *j, irr_forecast_t *fc)
{
    irr_forecast_t f;
    memset(&f, 0, sizeof(f));
    const cJSON *d0 = cJSON_GetObjectItemCaseSensitive(j, "day0");
    int n = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(j, "et0"));
    if (!cJSON_IsNumber(d0) || n < 2 || n > IRR_FC_DAYS) return false;
    float p[IRR_FC_DAYS], sr[IRR_FC_DAYS], ss[IRR_FC_DAYS];
    if (!get_arr(j, "et0", f.et0, n) || !get_arr(j, "rain", f.rain, n) || !get_arr(j, "tmin", f.tmin, n) ||
        !get_arr(j, "tmax", f.tmax, n) || !get_arr(j, "wind", f.wind, n) || !get_arr(j, "prob", p, n) ||
        !get_arr(j, "sunrise", sr, n) || !get_arr(j, "sunset", ss, n)) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        f.prob[i] = (uint8_t)p[i];
        f.sunrise[i] = (int16_t)sr[i];
        f.sunset[i] = (int16_t)ss[i];
    }
    f.day0 = d0->valueint;
    f.n = (uint8_t)n;
    f.valid = true;
    *fc = f;
    return true;
}
