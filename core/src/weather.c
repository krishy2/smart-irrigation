#include "irr/weather.h"

const char *irr_skip_name(irr_skip_t s)
{
    switch (s) {
    case IRR_SKIP_NONE: return "none";
    case IRR_SKIP_RAIN_SENSOR: return "rain_sensor";
    case IRR_SKIP_RAIN_FORECAST: return "rain_forecast";
    case IRR_SKIP_RAIN_PAST: return "rain_past";
    case IRR_SKIP_FREEZE: return "freeze";
    case IRR_SKIP_WIND: return "wind";
    case IRR_SKIP_RAIN_DELAY: return "rain_delay";
    case IRR_SKIP_MODE_OFF: return "mode_off";
    case IRR_SKIP_SEASON: return "season";
    case IRR_SKIP_NO_WATER_NEEDED: return "no_water_needed";
    case IRR_SKIP_OVERLAP: return "overlap";
    case IRR_SKIP_DORMANT: return "season_off";
    case IRR_SKIP_FLOW_ALERT: return "flow_alert";
    case IRR_SKIP_SOIL_WET: return "soil_wet";
    }
    return "unknown";
}

irr_skip_t irr_check_skip(const irr_skip_rules_t *r, const irr_weather_t *w,
                          const irr_sensors_t *s)
{
    if (r->rain_sensor && s && s->rain_sensor_wet) {
        return IRR_SKIP_RAIN_SENSOR;
    }
    if (r->freeze) {
        if (s && s->has_temp && s->temp_c <= r->freeze_c) {
            return IRR_SKIP_FREEZE;
        }
        if (w && w->valid && w->tmin_today <= r->freeze_c) {
            return IRR_SKIP_FREEZE;
        }
    }
    if (w && w->valid) {
        if (r->rain_forecast_mm > 0 && w->rain_next24 >= r->rain_forecast_mm &&
            w->rain_prob >= r->rain_forecast_prob) {
            return IRR_SKIP_RAIN_FORECAST;
        }
        if (r->rain_past_mm > 0 && w->rain_yesterday >= r->rain_past_mm) {
            return IRR_SKIP_RAIN_PAST;
        }
        if (r->wind && w->wind_max_kmh >= r->wind_kmh) {
            return IRR_SKIP_WIND;
        }
    }
    return IRR_SKIP_NONE;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

float irr_effective_rain(float rain_mm)
{
    if (rain_mm < 2.0f) {
        return 0;   /* light rain mostly evaporates from foliage */
    }
    return rain_mm * 0.8f;
}

float irr_percent_factor(const irr_config_t *cfg, const irr_weather_t *w)
{
    if (!w || !w->valid || cfg->et0_reference <= 0) {
        return 1.0f;
    }
    float need = w->et0_today;
    /* Expected rain (weighted by probability) offsets demand. */
    need -= irr_effective_rain(w->rain_next24) * (w->rain_prob / 100.0f);
    float f = need / cfg->et0_reference;
    return clampf(f, 0.0f, cfg->max_adjust_pct / 100.0f);
}

float irr_bucket_daily(const irr_zone_t *z, float deficit, float et0, float rain_mm)
{
    float d = deficit + et0 * z->kc - irr_effective_rain(rain_mm);
    return clampf(d, 0.0f, z->taw);
}

float irr_bucket_watered(const irr_zone_t *z, float deficit, uint32_t seconds)
{
    float applied = z->precip_rate * z->efficiency * (float)seconds / 3600.0f;
    return clampf(deficit - applied, 0.0f, z->taw);
}

uint32_t irr_bucket_runtime(const irr_zone_t *z, float deficit, uint32_t cap_s)
{
    if (deficit < z->mad * z->taw) {
        return 0;
    }
    float rate = z->precip_rate * z->efficiency;
    if (rate <= 0) {
        return 0;
    }
    uint32_t s = (uint32_t)(deficit / rate * 3600.0f + 0.5f);
    if (cap_s && s > cap_s) {
        s = cap_s;
    }
    return s;
}
