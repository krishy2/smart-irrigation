/*
 * Shared application state. All access to g_cfg / g_engine / g_set must hold app_lock().
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "irr/api.h"
#include "irr/engine.h"
#include "irr/forecast.h"
#include "irr/usage.h"
#include "link.h"

#define FW_VERSION "0.1.0"
#define MAX_TOKENS 4

typedef enum { SCOPE_READ = 0, SCOPE_CONTROL = 1, SCOPE_ADMIN = 2 } scope_t;

typedef struct {
    char name[24];
    char hash[65];      /* sha256 hex of the token */
    uint8_t scope;
} api_token_t;

typedef struct {
    bool provisioned;
    char device_name[32];

    char wifi_ssid[33];
    char wifi_pass[65];

    char admin_salt[17];
    char admin_hash[65];

    /* installer mode: PIN unlocks wiring test and advanced setup; empty hash = off */
    char inst_salt[17];
    char inst_hash[65];

    char lang[3];               /* OLED language: "en" or "hu" */

    double lat, lon;
    char location_name[48];
    int32_t utc_offset_s;       /* updated from Open-Meteo when tz_auto */
    bool tz_auto;
    char tz_name[48];

    bool weather_enabled;

    bool mqtt_enabled;
    char mqtt_uri[96];
    char mqtt_user[32];
    char mqtt_pass[64];
    char mqtt_base[48];
    bool mqtt_ha_discovery;

    uint16_t manual_default_min;
    int8_t temp_pin;            /* DS18B20 GPIO, -1 = none */
    float temp_offset;          /* calibration, C */
    int8_t flow_pin;            /* flow meter pulse input GPIO, -1 = none */
    int8_t soil_pin[IRR_MAX_PROBES];    /* soil probe ADC1 GPIO, -1 = none */

    /* master / zone extender link (link.h) */
    uint8_t role;               /* link_role_t */
    bool link_enabled;          /* controller: accept zone extenders */
    char link_code[17];         /* controller: pairing code (generated); extender: code entered */
    char link_host[64];         /* extender: master address */
    link_peer_t peers[LINK_SLOTS];

    /* Wi-Fi repeater (NAT router on the AP interface) */
    bool rep_enabled;
    char rep_ssid[33];
    char rep_pass[65];
    api_token_t tokens[MAX_TOKENS];
} app_settings_t;

/* Weather as shown in the UI (3 days: yesterday, today, tomorrow). */
typedef struct {
    bool valid;
    time_t fetched;             /* UTC */
    char error[64];
    int32_t today;              /* local day number of index 1 */
    float et0[3], rain[3], tmin[3], tmax[3], wind[3];
    bool has_week;
    float tmax_mean7, et0_mean7;
    uint8_t rain_prob[3];
    char tz_name[48];
    irr_forecast_t fc;          /* Open-Meteo cache: last known plan (the 3-day view is rebuilt from it daily) */
} weather_info_t;

typedef struct {
    bool sta_connected;
    bool ap_active;             /* setup access point */
    bool rep_active;            /* Wi-Fi repeater access point */
    uint8_t rep_clients;
    char rep_ip[16];
    char ip[16];
    char ap_ssid[33];
    char hostname[16];          /* evapo-<id>, also the mDNS name */
    char ap_pass[17];
    int8_t rssi;
} net_status_t;

extern irr_config_t g_cfg;
extern irr_engine_t g_engine;
extern app_settings_t g_set;
extern weather_info_t g_weather;
extern net_status_t g_net;
extern irr_ext_rain_t g_ext_rain;   /* rain sensor over MQTT */
extern uint32_t g_config_rev;       /* bumped on every config/settings save */
extern irr_usage_t g_usage;

void app_lock(void);
void app_unlock(void);

/* Current local time for the engine. now->valid is false until time is synced. */
void app_now(irr_now_t *now);
time_t app_utc(void);

/* Persistence (call with lock held). */
void app_save_config(void);
void app_save_settings(void);
void app_save_runtime(void);    /* mode, rain delay, water balance */
void app_load_all(void);

void app_save_usage(void);
cJSON *app_usage_json(void);
bool app_flow_metered(void);    /* flow meter enabled and its input set */
/* Bulk data (usage, forecast) in the large "storage" NVS partition (falls back to "nvs"). */
void app_store_put(const char *key, cJSON *j);   /* takes ownership */
cJSON *app_store_get(const char *key);

/* Signal that state changed: wakes WebSocket and MQTT publishers. */
void app_notify(void);

/* Engine event hook target (history + publishers). */
void app_on_event(const irr_event_t *ev);

/* JSON snapshots (call with lock held). Caller frees. */
cJSON *app_state_json(void);
cJSON *app_weather_json(void);
cJSON *app_info_json(void);
void app_location_get(irr_location_t *loc);
void app_location_set(const irr_location_t *loc);
const char *app_model(void);

/* Config backup envelope (docs/SHARED_BACKEND.md 5.6), used by the local web page and the cloud client. */
cJSON *app_backup_json(const char *reason, const char *req);           /* lock held; caller frees */
const char *app_backup_apply(const cJSON *backup, bool use_location);  /* takes the lock */

/* settings.c */
void settings_defaults(app_settings_t *s);
cJSON *settings_to_json(const app_settings_t *s, bool include_secrets);
void settings_from_json(const cJSON *j, app_settings_t *s);
void settings_hash_password(const char *salt, const char *pw, char out[65]);
void settings_set_password(app_settings_t *s, const char *pw);
bool settings_check_password(const app_settings_t *s, const char *pw);
void sha256_hex(const char *in, char out[65]);
void random_hex(char *out, size_t n_chars);

/* history.c */
typedef struct {
    uint32_t ts;        /* UTC */
    uint8_t type;       /* irr_event_type_t */
    uint8_t zone;
    uint8_t program;
    uint8_t source;
    uint8_t skip;
    uint16_t factor;
    uint32_t seconds;
} history_entry_t;
void history_init(void);
void history_add(const irr_event_t *ev, uint32_t ts);
cJSON *history_json(uint32_t from, uint32_t to, int limit);
void history_flush(void);

/* modules */
void board_start(void);
void net_start(void);
void net_force_ap(void);
void net_apply_repeater(void);   /* repeater settings changed */
cJSON *net_scan_json(void);
void http_start(void);
void http_ws_broadcast(const char *topic, cJSON *data);  /* takes ownership of data */
void mqtt_start(void);
void mqtt_restart(void);
void mqtt_publish_event(const irr_event_t *ev);
void mqtt_publish_state(void);
void mqtt_publish_config(void);     /* if changed since last call (or forced) */
void mqtt_config_dirty(void);
void weather_start(void);
void weather_refresh_now(void);
void weather_apply(const irr_now_t *now);   /* engine weather for today from the cache (lock held, each second) */
void weather_plan(irr_plan_src_t *p, const irr_now_t *now);

/* flow.c: flow meter pulse input */
bool board_flow_pin_ok(int pin);
cJSON *board_flow_pins_json(void);
uint32_t flow_take(void);       /* pulses since the last call; follows g_set.flow_pin */
void display_start(void);

/* soil.c: capacitive soil moisture probes on ADC1 (CONFIG_IRR_SOIL_GPIOS) */
void soil_start(void);
void soil_settings_changed(void);
bool soil_read_now(int32_t mv[IRR_MAX_PROBES]);     /* blocks ~0.6 s; takes the lock itself */
bool board_soil_pin_ok(int pin);
cJSON *board_soil_json(void);       /* {pins:[{gpio}], probes, switched} */

/* temp.c: DS18B20 garden temperature on a GPIO from CONFIG_IRR_TEMP_GPIOS */
void temp_start(void);
void temp_json(cJSON *sensors);
bool board_temp_pin_ok(int pin);
cJSON *board_temp_pins_json(void);
void factory_reset(void);

/* Installer wiring test: drive one output directly (lock held).
 * seconds = 0 stops. Returns 0, -1 invalid output, -2 watering in progress, -3 not on an extender. */
#define TEST_MAX_S 600
int app_test_output(uint8_t output, uint32_t seconds);
void app_test_tick(void);           /* engine task, lock held */
cJSON *app_test_json(void);         /* NULL when no test is running (lock held) */

/* OLED text in the display language: TR("Stop", "Leállítás") */
#define TR(en, hu) (g_set.lang[0] == 'h' ? (hu) : (en))
