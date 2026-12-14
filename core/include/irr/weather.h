/*
 * Weather inputs, skip rules and run-time adjustment.
 */
#pragma once

#include "irr/model.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool valid;
    float et0_today;        /* forecast mm/day (FAO-56 PM, Open-Meteo) */
    float et0_yesterday;    /* actual mm/day */
    float rain_yesterday;   /* mm */
    float rain_next24;      /* forecast mm */
    uint8_t rain_prob;      /* forecast max probability % */
    float tmin_today;       /* forecast C */
    float tmax_today;
    float wind_max_kmh;
    int16_t sunrise_min;    /* minute of day, local */
    int16_t sunset_min;
    bool has_week;          /* 7-day means below are valid */
    float tmax_mean7;       /* mean daily max temperature, last 6 days + today, C */
    float et0_mean7;        /* mean ET0, same window, mm/day */
} irr_weather_t;

typedef struct {
    bool rain_sensor_wet;
    bool has_temp;
    float temp_c;           /* local sensor */
} irr_sensors_t;

typedef enum {
    IRR_SKIP_NONE = 0,
    IRR_SKIP_RAIN_SENSOR,
    IRR_SKIP_RAIN_FORECAST,
    IRR_SKIP_RAIN_PAST,
    IRR_SKIP_FREEZE,
    IRR_SKIP_WIND,
    IRR_SKIP_RAIN_DELAY,
    IRR_SKIP_MODE_OFF,
    IRR_SKIP_SEASON,
    IRR_SKIP_NO_WATER_NEEDED,
    IRR_SKIP_OVERLAP,
    IRR_SKIP_DORMANT,       /* seasonal shutdown */
    IRR_SKIP_FLOW_ALERT,    /* high-flow (broken pipe) alert not cleared yet */
    IRR_SKIP_SOIL_WET,      /* every zone of the program has a soil probe reading wet */
} irr_skip_t;

const char *irr_skip_name(irr_skip_t s);

/* Evaluate global skip rules (rain sensor, forecast, past rain, freeze, wind). */
irr_skip_t irr_check_skip(const irr_skip_rules_t *rules, const irr_weather_t *w,
                          const irr_sensors_t *s);

/* Percent mode factor (0..max_adjust_pct/100). Returns 1.0 when weather is invalid. */
float irr_percent_factor(const irr_config_t *cfg, const irr_weather_t *w);

/* Effective rain: 80% of measured rain, capped. */
float irr_effective_rain(float rain_mm);

/* Water balance: apply one day of ET and rain to a zone's deficit (mm). */
float irr_bucket_daily(const irr_zone_t *z, float deficit, float et0, float rain_mm);

/* Water balance: deficit reduction after `seconds` of watering. */
float irr_bucket_watered(const irr_zone_t *z, float deficit, uint32_t seconds);

/* Water balance: seconds needed to refill the deficit, 0 when below MAD threshold.
 * Result is capped at cap_s (0 = no cap). */
uint32_t irr_bucket_runtime(const irr_zone_t *z, float deficit, uint32_t cap_s);

#ifdef __cplusplus
}
#endif
