/*
 * Sonoff 4CH R2 (ESP8285, 1 MB) irrigation firmware: shared application state.
 * Arduino core is single-threaded (loop()), so no locking is needed.
 */
#pragma once

#include <Arduino.h>
#include <time.h>

extern "C" {
#include "cJSON.h"
#include "irr/api.h"
#include "irr/engine.h"
#include "irr/forecast.h"
#include "irr/json.h"
#include "irr/usage.h"
}

#define FW_VERSION  "0.1.0"
#define FW_MODEL    "SONOFF-4CH"
#define N_OUTPUTS   4
#define MAX_TOKENS  2

/* Fixed hardware cap per output, independent of the engine and of any configuration.
 * Zone outputs: min(HW_MAX_RUN_S, max_zone_runtime + HW_GRACE_S). */
#define HW_MAX_RUN_S (4 * 3600)
#define HW_GRACE_S   120

enum { SCOPE_READ = 0, SCOPE_CONTROL = 1, SCOPE_ADMIN = 2 };

struct api_token_t {
    char name[24];
    char hash[65];
    uint8_t scope;
};

struct app_settings_t {
    bool provisioned;
    char device_name[32];
    char wifi_ssid[33];         /* display only; the SDK stores the credentials */
    char admin_salt[17];
    char admin_hash[65];
    irr_location_t loc;
    bool mqtt_enabled;
    char mqtt_uri[96];          /* mqtt://host[:port] (plain MQTT only) */
    char mqtt_user[32];
    char mqtt_pass[64];
    char mqtt_base[48];
    bool mqtt_ha_discovery;
    uint16_t manual_default_min;
    int8_t temp_pin;            /* DS18B20 GPIO, -1 = none */
    float temp_offset;          /* calibration, C */
    int8_t flow_pin;            /* flow meter pulse / contact input GPIO, -1 = none */
    api_token_t tokens[MAX_TOKENS];
};

/* fc: Open-Meteo cache (last known plan); the 3-day view (yesterday, today, tomorrow) is
 * rebuilt from it every day. */
struct weather_info_t {
    bool valid;                 /* 3-day view valid */
    time_t fetched;             /* last successful fetch (UTC), 0 = never */
    char error[48];
    int32_t today;
    float et0[3], rain[3], tmin[3], tmax[3], wind[3];
    uint8_t rain_prob[3];
    irr_forecast_t fc;
};

struct net_status_t {
    bool sta_connected;
    bool ap_active;
    char ip[16];
    char ap_ssid[24];
    char hostname[16];          /* evapo-<id>, also the mDNS name */
    int8_t rssi;
};

extern irr_config_t g_cfg;
extern irr_config_t g_scratch;     /* shared work copy for config edits (loop() is single-threaded) */
extern irr_engine_t g_engine;
extern app_settings_t g_set;
extern weather_info_t g_weather;
extern net_status_t g_net;
extern irr_ext_rain_t g_ext_rain;
extern uint32_t g_config_rev;
extern char g_device_id[8];         /* last 3 MAC bytes, hex */
extern irr_usage_t g_usage;

/* app.cpp */
void app_now(irr_now_t *now);
time_t app_utc();
bool app_time_valid();
void app_save_config();             /* bumps config rev */
void app_save_settings();
void app_save_runtime();
void app_mark_runtime_dirty();
void app_notify();                  /* state changed: publish soon */
cJSON *app_state_json();
cJSON *app_weather_json();
cJSON *app_info_json();
cJSON *app_settings_view();
void app_factory_reset();
void app_restart_soon(uint32_t ms);
void app_on_event(const irr_event_t *ev);
void app_save_usage();
cJSON *app_usage_json();
bool app_flow_metered();            /* flow meter enabled and its input set */

/* settings.cpp */
void settings_defaults(app_settings_t *s);
cJSON *settings_to_json(const app_settings_t *s, bool secrets);
void settings_from_json(const cJSON *j, app_settings_t *s);
void settings_set_password(app_settings_t *s, const char *pw);
bool settings_check_password(const app_settings_t *s, const char *pw);
void sha256_hex(const char *in, char out[65]);
void random_hex(char *out, size_t n_chars);

/* history.cpp: RAM ring, last events (lost on reboot) */
void history_add(const irr_event_t *ev, uint32_t ts);
cJSON *history_json(uint32_t from, uint32_t to, int limit);

/* board.cpp */
void board_init();
void board_loop();                  /* buttons, LED, hardware runtime cap */
void board_set_output(uint8_t idx, bool on);
void board_all_off();
bool board_temp_pin_ok(int pin);    /* free GPIO usable for the DS18B20 or the flow meter */
void board_serial_apply();          /* serial on/off for sensor use of GPIO1/3 */
cJSON *board_temp_pins_json();

/* temp.cpp: DS18B20 garden temperature */
void temp_start();                  /* (re)apply g_set.temp_pin */
void temp_loop();
void temp_json(cJSON *sensors);

/* net.cpp */
void net_start();
void net_loop();
void net_force_ap();
cJSON *net_scan_json();
void net_set_wifi(const char *ssid, const char *pass);

/* web.cpp */
void web_start();
void web_loop();

/* mqtt.cpp */
void mqtt_start();
void mqtt_loop();
void mqtt_restart();
void mqtt_publish_event(const irr_event_t *ev);
void mqtt_publish_state();
void mqtt_config_dirty();
bool mqtt_connected();

/* weather.cpp */
void weather_start();               /* load the cached forecast */
void weather_loop();
void weather_refresh_now();
void weather_apply(const irr_now_t *now);   /* engine weather for today from the cache (call each second) */
void weather_plan(irr_plan_src_t *p, const irr_now_t *now);

/* flow.cpp: flow meter pulse input */
void flow_start();                  /* (re)apply g_set.flow_pin */
uint32_t flow_take();               /* pulses since the last call */
