/*
 * Irrigation engine: scheduler, run queue, cycle/soak, master valve, safety.
 *
 * The engine is driven by irr_engine_tick() (call at least once per second)
 * and never touches hardware directly: outputs and events go through hooks.
 */
#pragma once

#include "irr/model.h"
#include "irr/weather.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool valid;             /* calendar fields valid (time synced) */
    int32_t day;            /* local days since 1970-01-01 */
    uint16_t year;
    uint8_t month;          /* 1..12 */
    uint8_t mday;           /* 1..31 */
    uint8_t wday;           /* 0 = Sunday */
    uint32_t sec_of_day;    /* local */
    uint32_t mono_s;        /* monotonic seconds, always valid */
} irr_now_t;

/* Fill calendar fields from a local days-since-epoch value and seconds of day. */
void irr_now_from_local(irr_now_t *now, int32_t day, uint32_t sec_of_day, uint32_t mono_s);
void irr_civil_from_days(int32_t day, uint16_t *y, uint8_t *m, uint8_t *d, uint8_t *wday);
int32_t irr_days_from_civil(int y, unsigned m, unsigned d);

typedef enum {
    IRR_SRC_SCHEDULE = 0,
    IRR_SRC_MANUAL,     /* local UI / button */
    IRR_SRC_REMOTE,     /* MQTT, Control4, cloud */
} irr_source_t;

typedef struct {
    uint8_t zone;       /* 0 = pause */
    uint8_t program;    /* 0 = manual zone run */
    uint8_t source;     /* irr_source_t */
    uint32_t seconds;
} irr_slot_t;

typedef enum {
    IRR_EV_ZONE_START = 0,
    IRR_EV_ZONE_STOP,
    IRR_EV_PROGRAM_START,
    IRR_EV_PROGRAM_END,
    IRR_EV_SKIP,
    IRR_EV_SAFETY_STOP,
    IRR_EV_ALERT,       /* flow meter alert (irr_event_t.alert) */
} irr_event_type_t;

typedef enum {
    IRR_ALERT_NONE = 0,
    IRR_ALERT_NO_FLOW,      /* zone running, (almost) nothing flows: valve not opening, supply off */
    IRR_ALERT_LEAK,         /* water flows with all valves closed */
    IRR_ALERT_HIGH_FLOW,    /* zone flow far above expected: broken pipe / head. Everything stopped. */
} irr_alert_t;

#define IRR_FLOW_WIN 60     /* seconds in the flow rate window */

/* Flow meter state (inside the engine; fed by irr_flow_tick). */
typedef struct {
    uint16_t win[IRR_FLOW_WIN];     /* pulses per second, ring */
    uint8_t wpos;
    uint8_t wfill;
    float rate_lpm;                 /* current flow, l/min */
    double total_l;                 /* meter reading since boot, litres */
    irr_alert_t alert;              /* latched alert (cleared by the user) */
    uint8_t alert_zone;
    float alert_lpm;
    bool lockout;                   /* high-flow alert: scheduled runs are skipped until cleared */
    irr_alert_t cond;               /* condition being timed */
    uint32_t cond_since;
    uint32_t calm_since;            /* mono time since which no zone runs */
    uint8_t run_zone;               /* zone being measured */
    uint32_t run_since;
    uint32_t run_pulses;            /* pulses after the settle time */
    uint32_t run_secs;
    bool run_alerted;
    float learned[IRR_MAX_ZONES];   /* learned zone flow, l/min, indexed by zone id-1 */
} irr_flow_t;

/* Soil probe health. */
typedef enum {
    IRR_PROBE_OFF = 0,      /* no input configured */
    IRR_PROBE_OK,
    IRR_PROBE_STALE,        /* no reading for IRR_PROBE_STALE_S */
    IRR_PROBE_LOW,          /* far below the wet calibration: open wire, no supply or shorted signal */
    IRR_PROBE_HIGH,         /* far above the dry calibration: pull-up fitted, signal shorted to supply */
} irr_probe_status_t;

/* Soil level of a zone as seen by its probe. */
typedef enum {
    IRR_MOIST_NONE = 0,      /* no healthy probe: weather / water balance decide alone */
    IRR_MOIST_DRY,           /* <= dry_pct: water */
    IRR_MOIST_OK,            /* between the thresholds */
    IRR_MOIST_WET,           /* >= wet_pct: skip */
} irr_soil_level_t;

#define IRR_PROBE_STALE_S 3600  /* a reading older than this is ignored (firmware reads every 10 min) */

typedef struct {
    irr_probe_status_t status;
    uint16_t mv;            /* last raw reading */
    float pct;              /* 0..100, valid when status == OK */
    uint32_t at;            /* mono_s of the last reading */
} irr_probe_t;

typedef struct {
    irr_event_type_t type;
    uint8_t zone;
    uint8_t program;
    irr_source_t source;
    irr_skip_t skip;
    uint32_t seconds;       /* ZONE_STOP: actual seconds run; PROGRAM_START: planned total */
    uint16_t factor_pct;    /* PROGRAM_START: weather factor */
    irr_alert_t alert;      /* ALERT */
    float lpm;              /* ALERT: measured flow, l/min */
} irr_event_t;

typedef struct {
    void (*set_output)(void *ctx, uint8_t output, bool on);
    void (*on_event)(void *ctx, const irr_event_t *ev);
    void *ctx;
} irr_hooks_t;

typedef enum {
    IRR_MODE_AUTO = 0,
    IRR_MODE_OFF,
} irr_mode_t;

typedef enum {
    IRR_PHASE_IDLE = 0,
    IRR_PHASE_LEAD,     /* master on, waiting before zone */
    IRR_PHASE_RUN,
    IRR_PHASE_PAUSE,
} irr_phase_t;

typedef struct {
    const irr_config_t *cfg;
    irr_hooks_t hooks;
    irr_mode_t mode;
    int32_t rain_delay_until;   /* skip scheduled runs while day < this */

    irr_slot_t queue[IRR_MAX_SLOTS];
    uint16_t q_head;
    uint16_t q_len;

    irr_phase_t phase;
    irr_slot_t cur;
    uint32_t phase_start;
    uint32_t phase_end;
    uint32_t run_started;

    bool master_on;
    uint32_t master_off_at;     /* 0 = no pending off */

    int32_t last_trigger[IRR_MAX_PROGRAMS][IRR_MAX_STARTS];  /* day*1440+minute */
    uint8_t running_programs[IRR_MAX_PROGRAMS];               /* ids with slots outstanding */
    uint8_t n_running_programs;

    float deficit[IRR_MAX_ZONES];   /* water balance, mm, indexed by zone id-1 */
    int32_t bucket_day;
    int32_t weather_day;            /* day the weather "today" values refer to */

    irr_weather_t weather;
    irr_sensors_t sensors;
    irr_skip_t last_skip;
    uint8_t last_skip_program;

    /* seasonal shutdown */
    bool dormant;
    uint8_t resume_count;
    int32_t dormancy_day;           /* last day the climate rule was evaluated */
    bool southern;                  /* southern hemisphere: shift date window by 6 months */

    irr_flow_t flow;
    irr_probe_t probes[IRR_MAX_PROBES];
} irr_engine_t;

typedef struct {
    irr_mode_t mode;
    int32_t rain_delay_until;
    uint8_t zone;               /* running zone id, 0 = none */
    uint8_t program;            /* program of running slot, 0 = manual */
    irr_phase_t phase;
    uint32_t zone_remaining;    /* s */
    uint32_t queue_remaining;   /* s, including current */
    bool master_on;
    bool dormant;
} irr_status_t;

void irr_engine_init(irr_engine_t *e, const irr_config_t *cfg, const irr_hooks_t *hooks);

/* Call after the config changed (e.g. zones re-mapped). Stops everything. */
void irr_engine_config_changed(irr_engine_t *e);

void irr_engine_tick(irr_engine_t *e, const irr_now_t *now);

int irr_engine_run_zone(irr_engine_t *e, uint8_t zone, uint32_t seconds, irr_source_t src,
                        const irr_now_t *now);
/* adjust=false runs base durations (manual "run as programmed"). */
int irr_engine_run_program(irr_engine_t *e, uint8_t program, irr_source_t src, bool adjust,
                           const irr_now_t *now);
void irr_engine_stop_zone(irr_engine_t *e, uint8_t zone, const irr_now_t *now);
void irr_engine_stop_all(irr_engine_t *e, const irr_now_t *now);
/* Skip to the next slot of the queue. */
void irr_engine_skip_current(irr_engine_t *e, const irr_now_t *now);

void irr_engine_set_mode(irr_engine_t *e, irr_mode_t mode, const irr_now_t *now);
void irr_engine_set_rain_delay(irr_engine_t *e, uint8_t days, const irr_now_t *now);
void irr_engine_set_weather(irr_engine_t *e, const irr_weather_t *w, int32_t for_day);
void irr_engine_set_sensors(irr_engine_t *e, const irr_sensors_t *s);
/* Latitude decides the hemisphere for the dormancy date window. */
void irr_engine_set_latitude(irr_engine_t *e, double lat);
/* Restore persisted dormancy state after boot. */
void irr_engine_set_dormancy_state(irr_engine_t *e, bool dormant, uint8_t resume_count, int32_t day);

/* Pure: is MMDD date (month, mday) inside the window from..to (MMDD, may wrap the new year)? */
bool irr_date_in_window(uint16_t from, uint16_t to, uint8_t month, uint8_t mday);

void irr_engine_status(const irr_engine_t *e, const irr_now_t *now, irr_status_t *st);

/* Next scheduled start within 14 days (ignores weather). Returns false if none. */
bool irr_engine_next_run(const irr_engine_t *e, const irr_now_t *now, int32_t *day,
                         uint16_t *minute, uint8_t *program);

/* ---- Flow meter (cfg->flow) ----
 * Call once per second (after irr_engine_tick) with the pulses counted since the last call.
 * Measures the flow, learns each zone's normal flow, raises alerts (IRR_EV_ALERT):
 *  - leak: flow >= leak_lpm with no zone running (after settle_s), for alert_s;
 *  - high flow: zone flow > expected * high_pct %, for alert_s -> stops everything (master
 *    valve closes) and skips scheduled runs until cleared;
 *  - no / low flow: zone flow < expected * low_pct % (or nothing at all), for alert_s.
 * Expected flow = zone flow_expected, or the learned value when that is 0.
 * *zone / *litres: water measured this second and the zone it belongs to (0 = no zone running). */
void irr_flow_tick(irr_engine_t *e, uint32_t pulses, const irr_now_t *now, uint8_t *zone, float *litres);
void irr_flow_clear(irr_engine_t *e);
float irr_flow_expected(const irr_engine_t *e, const irr_zone_t *z);
const char *irr_alert_name(irr_alert_t a);

/* Soil moisture probes (soil.c). */
#define IRR_PROBE_NONE (-1)
/* Feed a reading in mV (IRR_PROBE_NONE: input removed). With cfg.correct the deficit of the
 * probe's zones is reset from the reading. */
void irr_soil_update(irr_engine_t *e, uint8_t idx, int32_t mv, uint32_t mono_s);
/* Marks readings older than IRR_PROBE_STALE_S as stale; call once a second or so. */
void irr_soil_tick(irr_engine_t *e, uint32_t mono_s);
/* Moisture in % from a raw reading (clamped 0..100). */
float irr_probe_pct(const irr_probe_cfg_t *pc, uint16_t mv);
/* Zone deficit (mm) that a moisture reading stands for: wet_pct = 0, dry_pct = taw * mad. */
float irr_soil_deficit(const irr_zone_t *z, const irr_probe_cfg_t *pc, float pct);
/* Index of the healthy probe for a zone, or -1. The first assigned probe wins. */
int irr_soil_zone_probe(const irr_engine_t *e, uint8_t zone_id);
irr_soil_level_t irr_soil_zone_level(const irr_engine_t *e, uint8_t zone_id);
/* Fill levels[id-1] for every zone (IRR_MOIST_NONE where no healthy probe). */
void irr_soil_levels(const irr_engine_t *e, uint8_t *levels);
const char *irr_probe_status_name(irr_probe_status_t s);
const char *irr_soil_level_name(irr_soil_level_t l);

/* ---- Pure planning helpers (also used for UI preview) ---- */

bool irr_program_runs_on(const irr_program_t *p, int32_t day, uint8_t month, uint8_t mday,
                         uint8_t wday);
bool irr_program_in_season(const irr_program_t *p, uint8_t month, uint8_t mday);
int16_t irr_start_minute(const irr_start_t *s, const irr_weather_t *w);

/*
 * Build the slot list for a program: weather adjustment, cycle/soak, zone delays.
 * deficits: per-zone water balance (may be NULL when not in water balance mode).
 * Returns number of slots written; *factor_pct gets the applied factor.
 */
uint16_t irr_plan_program(const irr_config_t *cfg, const irr_program_t *p,
                          const irr_weather_t *w, const float *deficits, uint8_t month,
                          bool adjust, irr_slot_t *out, uint16_t max_out,
                          uint16_t *factor_pct);

/* Same, with soil probe levels (irr_soil_levels; NULL = no probes). Only when adjust is true:
 * WET zones are left out; DRY zones always get water (water balance: at least the refill
 * from the watering threshold). *soil_skipped (may be NULL) = number of steps left out as wet. */
uint16_t irr_plan_program_soil(const irr_config_t *cfg, const irr_program_t *p,
                               const irr_weather_t *w, const float *deficits, const uint8_t *soil,
                               uint8_t month, bool adjust, irr_slot_t *out, uint16_t max_out,
                               uint16_t *factor_pct, uint8_t *soil_skipped);

#ifdef __cplusplus
}
#endif
