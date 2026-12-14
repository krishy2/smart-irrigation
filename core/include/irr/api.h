/*
 * MQTT command and configuration handling (docs/MQTT.md), shared by all firmwares.
 *
 * The firmware strips "<base>/cmd/" from the topic and passes the rest (e.g. "zone/3",
 * "config/program/2") with the payload. The handler changes the live config/engine and
 * reports in the result flags what the firmware must persist or publish.
 */
#pragma once

#include <stddef.h>

#include "cJSON.h"
#include "irr/engine.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IRR_API_VERSION     1
#ifndef IRR_API_MAX_PAYLOAD
#define IRR_API_MAX_PAYLOAD 4096
#endif

typedef struct {
    double lat, lon;
    char name[48];
    bool weather_enabled;
    bool tz_auto;
    int32_t utc_offset_s;
    char tz_name[48];
} irr_location_t;

/* Rain sensor fed over MQTT (cmd/sensor/rain). */
typedef struct {
    bool wet;
    uint32_t until_mono;    /* 0 = no expiry */
} irr_ext_rain_t;

typedef struct {
    irr_config_t *cfg;              /* live config */
    irr_config_t *scratch;          /* caller-provided work buffer (large: keep it static) */
    irr_engine_t *engine;
    irr_location_t *loc;
    uint16_t *manual_default_min;
    irr_ext_rain_t *ext_rain;
    uint8_t n_outputs;
    const irr_now_t *now;
} irr_api_ctx_t;

enum {
    IRR_API_STATE      = 1 << 0,    /* engine state changed: publish state */
    IRR_API_CONFIG     = 1 << 1,    /* config changed: bump rev, save config, publish config topics */
    IRR_API_SETTINGS   = 1 << 2,    /* location / manual default changed: save settings */
    IRR_API_RUNTIME    = 1 << 3,    /* mode / rain delay changed: save runtime */
    IRR_API_WEATHER    = 1 << 4,    /* refresh weather now */
    IRR_API_REPUBLISH  = 1 << 5,    /* re-publish all config topics */
    IRR_API_RESULT     = 1 << 6,    /* publish config/result */
};

typedef struct {
    int flags;
    bool ok;
    const char *error;              /* static string when !ok */
    char target[24];                /* e.g. "program/2" */
    char req[32];                   /* echoed request id */
    uint8_t deleted_program;        /* id whose retained topic must be cleared, 0 = none */
} irr_api_result_t;

/* Handle one command. `sub` is the topic after "<base>/cmd/". Returns res->flags. */
int irr_api_handle(irr_api_ctx_t *c, const char *sub, const char *payload, irr_api_result_t *res);

/* JSON for config/result. */
cJSON *irr_api_result_json(const irr_api_result_t *res, uint32_t rev);

/* System object: master, skip rules, limits, manual default. */
cJSON *irr_json_system(const irr_config_t *cfg, uint16_t manual_default_min);
const char *irr_json_parse_system(const cJSON *j, irr_config_t *cfg, uint16_t *manual_default_min);

cJSON *irr_json_location(const irr_location_t *loc);
const char *irr_json_parse_location(const cJSON *j, irr_location_t *loc);

/* Event object as published on <base>/event and shown in the history. */
cJSON *irr_json_event(const irr_event_t *ev);

/* Where today's run times come from ("run on last known plan"). */
typedef struct {
    bool weather_enabled;
    bool live;                  /* forecast fetched recently */
    uint32_t fetched;           /* UTC of the last successful fetch, 0 = never */
    int days_left;              /* forecast days left after today, -1 = today not covered */
} irr_plan_src_t;

/* Add "budget_pct", "flow" and "plan" to a state object (docs/HTTP_API.md). */
/* state.probes: [{id, status, zones, mv, pct, level}] per probe slot, omitted when no probe has an input. Added by irr_json_state_extras. */
void irr_json_soil_state(cJSON *st, const irr_engine_t *e);
void irr_json_state_extras(cJSON *st, const irr_engine_t *e, const irr_plan_src_t *plan, bool flow_input);

/* ------------------------------------------------------------------ backups
 * Config backup envelope shared by the device's local web page (file download/upload) and the cloud
 * (docs/SHARED_BACKEND.md section 5.6, docs/MQTT.md "Cloud backup"). It never contains secrets: only the
 * irrigation config, the location and the manual default run time.
 */
#define IRR_BACKUP_FORMAT "cp-backup"
#define IRR_BACKUP_SCHEMA 1

typedef struct {
    const char *product;        /* "evapo" */
    const char *model;          /* e.g. "IRR-8" */
    const char *fw;             /* firmware version */
    const char *device;         /* device id, may be NULL */
    const char *name;           /* device name, may be NULL */
    const char *reason;         /* "file", "auto", "manual", "pre_restore"; may be NULL */
    const char *req;            /* request id echoed to the cloud, may be NULL */
    uint32_t created;           /* unix time (UTC), 0 = unknown */
} irr_backup_meta_t;

cJSON *irr_backup_build(const irr_config_t *cfg, const irr_location_t *loc, uint16_t manual_default_min,
                        const irr_backup_meta_t *meta);

typedef struct {
    bool has_location;          /* the backup carried a location (in `location`) */
    irr_location_t location;    /* in: current location; out: location from the backup */
    bool has_manual;
    uint16_t manual_default_min;
} irr_backup_extra_t;

/* Parse an envelope (or a bare config object from older files) into `cfg` (updated in place, as
 * irr_json_parse_config). `product` (may be NULL) must match the envelope's product. The caller validates
 * the result against its outputs (irr_config_validate) before applying it. Returns NULL or an error. */
const char *irr_backup_parse(const cJSON *j, const char *product, irr_config_t *cfg, irr_backup_extra_t *extra);

/* Combined rain input: wired sensor OR unexpired MQTT value. */
bool irr_ext_rain_active(const irr_ext_rain_t *r, uint32_t mono_s);

#ifdef __cplusplus
}
#endif
