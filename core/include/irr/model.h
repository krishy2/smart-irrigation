/*
 * Irrigation core: data model.
 * Portable C99, no platform dependencies.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Limits can be lowered per firmware (e.g. -DIRR_MAX_PROGRAMS=8 on the ESP8285). */
#ifndef IRR_MAX_ZONES
#define IRR_MAX_ZONES 16
#endif
#ifndef IRR_MAX_PROGRAMS
#define IRR_MAX_PROGRAMS 16
#endif
#ifndef IRR_MAX_STEPS
#define IRR_MAX_STEPS 32
#endif
#ifndef IRR_MAX_STARTS
#define IRR_MAX_STARTS 6
#endif
#define IRR_NAME_LEN       32
#ifndef IRR_MAX_SLOTS
#define IRR_MAX_SLOTS 128  /* after cycle/soak expansion */
#endif
#define IRR_NO_OUTPUT      0xFF

typedef enum {
    IRR_ZONE_LAWN = 0,
    IRR_ZONE_SHRUBS,
    IRR_ZONE_TREES,
    IRR_ZONE_DRIP,
    IRR_ZONE_VEGETABLES,
    IRR_ZONE_CUSTOM,
} irr_zone_type_t;

/* Soil texture: water holding capacity and how fast water soaks in. */
typedef enum {
    IRR_SOIL_SAND = 0,
    IRR_SOIL_SANDY_LOAM,
    IRR_SOIL_LOAM,
    IRR_SOIL_CLAY_LOAM,
    IRR_SOIL_CLAY,
} irr_soil_t;

/* Ground slope: steeper ground takes water in more slowly before it runs off. */
typedef enum {
    IRR_SLOPE_FLAT = 0,         /* < 5 % */
    IRR_SLOPE_GENTLE,           /* 5..8 % */
    IRR_SLOPE_MODERATE,         /* 8..12 % */
    IRR_SLOPE_STEEP,            /* > 12 % */
} irr_slope_t;

typedef struct {
    uint8_t id;                 /* 1..n */
    bool enabled;
    char name[IRR_NAME_LEN];
    uint8_t output;             /* HAL output index, 0-based */
    bool use_master;
    irr_zone_type_t type;       /* plant / emitter type */
    irr_soil_t soil;
    irr_slope_t slope;
    bool profile;               /* true: kc, taw, mad, cycle/soak follow type + soil + slope (irr_zone_apply_profile) */
    float kc;                   /* crop coefficient */
    float precip_rate;          /* mm/h applied by the emitters */
    float efficiency;           /* 0.3..1.0 */
    float taw;                  /* total available water in root zone, mm */
    float mad;                  /* management allowed depletion, 0..1 */
    uint16_t max_cycle_s;       /* 0 = no cycle/soak */
    uint16_t min_soak_s;
    float flow_expected;        /* l/min, 0 = unknown */
} irr_zone_t;

typedef enum {
    IRR_START_FIXED = 0,        /* minute = minute of day */
    IRR_START_SUNRISE,          /* minute = offset from sunrise */
    IRR_START_SUNSET,           /* minute = offset from sunset */
} irr_start_type_t;

typedef struct {
    irr_start_type_t type;
    int16_t minute;
} irr_start_t;

typedef enum {
    IRR_DAYS_WEEKDAYS = 0,      /* weekday_mask bit 0 = Sunday */
    IRR_DAYS_INTERVAL,          /* every `interval` days counted from `anchor_day` */
    IRR_DAYS_ODD,
    IRR_DAYS_EVEN,
} irr_days_mode_t;

typedef struct {
    irr_days_mode_t mode;
    uint8_t weekday_mask;
    uint8_t interval;
    int32_t anchor_day;         /* days since 1970-01-01 */
} irr_days_t;

typedef struct {
    uint8_t zone;               /* zone id */
    uint32_t duration_s;
    uint16_t max_cycle_s;       /* 0 = inherit from zone */
    uint16_t min_soak_s;        /* 0 = inherit from zone */
} irr_step_t;

typedef enum {
    IRR_ADJUST_OFF = 0,
    IRR_ADJUST_PERCENT,
    IRR_ADJUST_WATER_BALANCE,
} irr_adjust_mode_t;

typedef enum {
    IRR_OVERLAP_QUEUE = 0,
    IRR_OVERLAP_SKIP,
} irr_overlap_t;

typedef struct {
    uint8_t id;
    bool enabled;
    char name[IRR_NAME_LEN];
    irr_start_t starts[IRR_MAX_STARTS];
    uint8_t n_starts;
    irr_days_t days;
    uint16_t season_from;       /* MMDD, 0 = whole year */
    uint16_t season_to;         /* MMDD inclusive */
    uint8_t monthly_pct[12];    /* manual seasonal adjust, 100 = unchanged */
    irr_step_t steps[IRR_MAX_STEPS];
    uint8_t n_steps;
    uint16_t zone_delay_s;
    irr_adjust_mode_t adjust;
    irr_overlap_t overlap;
} irr_program_t;

typedef struct {
    bool rain_sensor;           /* skip when rain sensor reports wet */
    float rain_forecast_mm;     /* skip if forecast next 24h >= mm ... */
    uint8_t rain_forecast_prob; /* ... with probability >= % (0 = ignore probability) */
    float rain_past_mm;         /* skip if rain in last 24 h >= mm (0 = off) */
    bool freeze;
    float freeze_c;
    bool wind;
    float wind_kmh;
} irr_skip_rules_t;

/* Seasonal shutdown (no irrigation in the cold season). */
typedef enum {
    IRR_DORMANT_OFF = 0,        /* never dormant */
    IRR_DORMANT_CLIMATE,        /* from the 7-day weather means, with hysteresis */
    IRR_DORMANT_DATES,          /* fixed date window (northern-hemisphere dates, shifted 6 months south of the equator) */
} irr_dormant_mode_t;

typedef struct {
    irr_dormant_mode_t mode;
    float tmax_c;               /* climate: dormant when 7-day mean daily max temperature < tmax_c ... */
    float et0_mm;               /* ... or 7-day mean ET0 < et0_mm (0 = ignore ET0) */
    float margin_c;             /* resume when mean Tmax >= tmax_c + margin_c (and ET0 >= et0_mm) ... */
    uint8_t resume_days;        /* ... on this many consecutive days */
    uint16_t from, to;          /* dates: MMDD window, inclusive */
} irr_dormancy_t;

typedef struct {
    bool enabled;
    uint8_t output;
    uint16_t lead_s;            /* master on before zone */
    uint16_t lag_s;             /* master off after zone */
} irr_master_t;

/* Flow meter on a pulse / contact input (firmware picks the GPIO). */
typedef struct {
    bool enabled;
    float pulses_per_l;         /* meter K factor, e.g. 450 (hall sensor) or 0.1 (reed contact, 10 l per pulse) */
    float leak_lpm;             /* alert when this much flows with all valves closed (0 = off) */
    uint8_t high_pct;           /* alert + stop all when zone flow > expected * high_pct / 100 (0 = off) */
    uint8_t low_pct;            /* alert when zone flow < expected * low_pct / 100 (0 = off) */
    uint16_t settle_s;          /* ignore this long after a valve opens or closes */
    uint16_t alert_s;           /* condition must last this long */
} irr_flow_cfg_t;

/* Soil moisture probes (capacitive, analogue). The firmware picks the input pin and
 * feeds readings in millivolts; everything else is here. */
#ifndef IRR_MAX_PROBES
#define IRR_MAX_PROBES 2
#endif

typedef struct {
    uint32_t zones;             /* bit (id-1) set: probe sits in that zone (0 = not assigned) */
    uint16_t dry_mv;            /* calibration: reading in dry air (0 %) */
    uint16_t wet_mv;            /* calibration: reading in a glass of water (100 %) */
    uint8_t dry_pct;            /* at or below: the zone needs water */
    uint8_t wet_pct;            /* at or above: the zone is skipped */
    bool correct;               /* reading resets the zone's water balance (deficit) */
} irr_probe_cfg_t;

typedef struct {
    irr_zone_t zones[IRR_MAX_ZONES];
    uint8_t n_zones;
    irr_program_t programs[IRR_MAX_PROGRAMS];
    uint8_t n_programs;
    irr_master_t master;
    irr_skip_rules_t skip;
    irr_dormancy_t dormancy;
    irr_flow_cfg_t flow;
    irr_probe_cfg_t probes[IRR_MAX_PROBES];
    uint8_t budget_pct;             /* water budget: scales every weather-adjusted run, 100 = unchanged */
    uint32_t max_zone_runtime_s;    /* hard safety limit per slot */
    float et0_reference;            /* mm/day, typical peak-season ET0 for percent mode */
    uint8_t max_adjust_pct;         /* clamp for percent mode, e.g. 200 */
} irr_config_t;

/* Defaults for a zone type (kc, precip rate, efficiency, taw, mad, cycle/soak). */
void irr_zone_defaults(irr_zone_t *z, irr_zone_type_t type);
/* Derive kc, taw, mad, max cycle and min soak from type, soil, slope and precip_rate. */
void irr_zone_apply_profile(irr_zone_t *z);
void irr_config_defaults(irr_config_t *cfg, uint8_t n_zones);
void irr_program_defaults(irr_program_t *p, uint8_t id);

const irr_zone_t *irr_find_zone(const irr_config_t *cfg, uint8_t zone_id);
irr_zone_t *irr_find_zone_mut(irr_config_t *cfg, uint8_t zone_id);
const irr_program_t *irr_find_program(const irr_config_t *cfg, uint8_t program_id);

/* Returns NULL when valid, otherwise a static error string. */
const char *irr_config_validate(const irr_config_t *cfg, uint8_t n_outputs);

/* Optional firmware check for sparse output numbering (e.g. outputs on zone extenders).
 * When set, zone outputs are checked with it instead of `output < n_outputs`. */
extern bool (*irr_output_valid)(uint8_t output);

#ifdef __cplusplus
}
#endif
