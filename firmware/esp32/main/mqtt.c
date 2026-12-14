/*
 * MQTT (docs/MQTT.md): state, events, commands, Home Assistant discovery.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "esp_log.h"
#include "irr/api.h"
#include "irr/json.h"
#include "mqtt_client.h"

static const char *TAG = "mqtt";
static esp_mqtt_client_handle_t s_cli;
static bool s_connected;
static char s_last_state[600];
static char s_base[48];

static void pub(const char *sub, const char *payload, bool retain)
{
    if (!s_connected) return;
    char topic[96];
    snprintf(topic, sizeof(topic), "%s/%s", s_base, sub);
    esp_mqtt_client_enqueue(s_cli, topic, payload, 0, 1, retain, true);
}

static void pub_json(const char *sub, cJSON *j, bool retain)
{
    char *t = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (t) { pub(sub, t, retain); cJSON_free(t); }
}

void mqtt_publish_event(const irr_event_t *ev)
{
    if (!s_connected) return;
    cJSON *e = irr_json_event(ev);
    cJSON_AddNumberToObject(e, "ts", (double)app_utc());
    pub_json("event", e, false);
}

void mqtt_publish_state(void)
{
    if (!s_connected) return;
    app_lock();
    cJSON *st = app_state_json();
    cJSON *w = app_weather_json();
    app_unlock();
    /* remaining-time countdown is in state; publish at most once per call, skip if unchanged */
    char *txt = cJSON_PrintUnformatted(st);
    if (txt && strcmp(txt, s_last_state) != 0) {
        snprintf(s_last_state, sizeof(s_last_state), "%s", txt);
        pub("state", txt, true);
        const cJSON *zones = cJSON_GetObjectItem(st, "zones");
        const cJSON *z;
        cJSON_ArrayForEach(z, zones) {
            char sub[24];
            snprintf(sub, sizeof(sub), "zone/%d/state", cJSON_GetObjectItem(z, "id")->valueint);
            pub_json(sub, cJSON_Duplicate(z, true), true);
        }
        cJSON *sens = cJSON_Duplicate(cJSON_GetObjectItem(st, "sensors"), true);
        bool probes = false;
        for (int i = 0; i < IRR_MAX_PROBES; i++) probes |= g_set.soil_pin[i] >= 0;
        if (sens && probes) cJSON_AddItemToObject(sens, "probes", cJSON_Duplicate(cJSON_GetObjectItem(st, "probes"), true));
        pub_json("sensors", sens, true);
        cJSON *wc = cJSON_CreateObject();
        const cJSON *days = cJSON_GetObjectItem(w, "days");
        const cJSON *today = cJSON_GetArrayItem(days, 1);
        if (today) {
            cJSON_AddNumberToObject(wc, "et0", cJSON_GetObjectItem(today, "et0")->valuedouble);
            cJSON_AddNumberToObject(wc, "rain_fc", cJSON_GetObjectItem(today, "rain")->valuedouble);
        }
        cJSON_AddNumberToObject(wc, "factor", cJSON_GetObjectItem(w, "factor")->valueint);
        cJSON_AddItemToObject(wc, "skip", cJSON_Duplicate(cJSON_GetObjectItem(w, "skip"), true));
        pub_json("weather", wc, true);
    }
    cJSON_free(txt);
    cJSON_Delete(st);
    cJSON_Delete(w);
}

/* ---------------------------------------------------------- HA discovery */

static void ha_discovery(void)
{
    char topic[160], uid[72];
    const char *id = s_base + (strncmp(s_base, "evapo/", 6) == 0 ? 6 : 0);
    app_lock();
    cJSON *dev = cJSON_CreateObject();
    cJSON *ids = cJSON_AddArrayToObject(dev, "identifiers");
    cJSON_AddItemToArray(ids, cJSON_CreateString(id));
    cJSON_AddStringToObject(dev, "name", g_set.device_name);
    cJSON_AddStringToObject(dev, "model", "Evapo irrigation controller");
    cJSON_AddStringToObject(dev, "sw_version", FW_VERSION);

    for (uint8_t i = 0; i < g_cfg.n_zones; i++) {
        const irr_zone_t *z = &g_cfg.zones[i];
        cJSON *c = cJSON_CreateObject();
        snprintf(uid, sizeof(uid), "%s_zone%u", id, z->id);
        cJSON_AddStringToObject(c, "name", z->name);
        cJSON_AddStringToObject(c, "unique_id", uid);
        snprintf(topic, sizeof(topic), "%s/zone/%u/state", s_base, z->id);
        cJSON_AddStringToObject(c, "state_topic", topic);
        cJSON_AddStringToObject(c, "value_template", "{{ 'ON' if value_json.on else 'OFF' }}");
        snprintf(topic, sizeof(topic), "%s/cmd/zone/%u", s_base, z->id);
        cJSON_AddStringToObject(c, "command_topic", topic);
        cJSON_AddStringToObject(c, "icon", "mdi:sprinkler-variant");
        snprintf(topic, sizeof(topic), "%s/status", s_base);
        cJSON_AddStringToObject(c, "availability_topic", topic);
        cJSON_AddItemToObject(c, "device", cJSON_Duplicate(dev, true));
        char *t = cJSON_PrintUnformatted(c);
        snprintf(topic, sizeof(topic), "homeassistant/switch/%s/config", uid);
        esp_mqtt_client_enqueue(s_cli, topic, t, 0, 1, true, true);
        cJSON_free(t);
        cJSON_Delete(c);
    }
    static const struct { const char *comp, *key, *name, *tmpl, *unit, *src; } S[] = {
        { "sensor", "et0", "ET0 today", "{{ value_json.et0 }}", "mm", "weather" },
        { "sensor", "factor", "Weather adjustment", "{{ value_json.factor }}", "%", "weather" },
        { "sensor", "next", "Next run", "{{ value_json.next_run.at if value_json.next_run else 'none' }}", NULL, "state" },
        { "sensor", "temp", "Garden temperature", "{{ value_json.temp }}", "\u00b0C", "sensors" },
        { "binary_sensor", "rain", "Rain sensor", "{{ 'ON' if value_json.rain else 'OFF' }}", NULL, "sensors" },
        { "binary_sensor", "dormant", "Winter shutdown", "{{ 'ON' if value_json.season.dormant else 'OFF' }}", NULL, "state" },
    };
    for (size_t i = 0; i < sizeof(S) / sizeof(S[0]); i++) {
        snprintf(uid, sizeof(uid), "%s_%s", id, S[i].key);
        if (strcmp(S[i].key, "temp") == 0 && g_set.temp_pin < 0) {     /* no sensor: remove the entity */
            snprintf(topic, sizeof(topic), "homeassistant/%s/%s/config", S[i].comp, uid);
            esp_mqtt_client_enqueue(s_cli, topic, "", 0, 1, true, true);
            continue;
        }
        cJSON *c = cJSON_CreateObject();
        cJSON_AddStringToObject(c, "name", S[i].name);
        cJSON_AddStringToObject(c, "unique_id", uid);
        snprintf(topic, sizeof(topic), "%s/%s", s_base, S[i].src);
        cJSON_AddStringToObject(c, "state_topic", topic);
        cJSON_AddStringToObject(c, "value_template", S[i].tmpl);
        if (S[i].unit) cJSON_AddStringToObject(c, "unit_of_measurement", S[i].unit);
        if (strcmp(S[i].key, "rain") == 0) cJSON_AddStringToObject(c, "device_class", "moisture");
        if (strcmp(S[i].key, "temp") == 0) cJSON_AddStringToObject(c, "device_class", "temperature");
        cJSON_AddItemToObject(c, "device", cJSON_Duplicate(dev, true));
        char *t = cJSON_PrintUnformatted(c);
        snprintf(topic, sizeof(topic), "homeassistant/%s/%s/config", S[i].comp, uid);
        esp_mqtt_client_enqueue(s_cli, topic, t, 0, 1, true, true);
        cJSON_free(t);
        cJSON_Delete(c);
    }
    /* Soil probes: one moisture sensor per probe slot, removed when no input is set */
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        snprintf(uid, sizeof(uid), "%s_soil%d", id, i + 1);
        snprintf(topic, sizeof(topic), "homeassistant/sensor/%s/config", uid);
        if (g_set.soil_pin[i] < 0 || g_set.role == ROLE_EXTENDER) {
            esp_mqtt_client_enqueue(s_cli, topic, "", 0, 1, true, true);
            continue;
        }
        cJSON *c = cJSON_CreateObject();
        char name[24], tmpl[96], st[96];
        snprintf(name, sizeof(name), "Soil moisture %d", i + 1);
        cJSON_AddStringToObject(c, "name", name);
        cJSON_AddStringToObject(c, "unique_id", uid);
        snprintf(st, sizeof(st), "%s/sensors", s_base);
        cJSON_AddStringToObject(c, "state_topic", st);
        snprintf(tmpl, sizeof(tmpl), "{{ value_json.probes[%d].pct if value_json.probes is defined else none }}", i);
        cJSON_AddStringToObject(c, "value_template", tmpl);
        cJSON_AddStringToObject(c, "unit_of_measurement", "%");
        cJSON_AddStringToObject(c, "device_class", "moisture");
        cJSON_AddStringToObject(c, "state_class", "measurement");
        cJSON_AddItemToObject(c, "device", cJSON_Duplicate(dev, true));
        char *t = cJSON_PrintUnformatted(c);
        esp_mqtt_client_enqueue(s_cli, topic, t, 0, 1, true, true);
        cJSON_free(t);
        cJSON_Delete(c);
    }
    /* Stop-all button */
    cJSON *b = cJSON_CreateObject();
    snprintf(uid, sizeof(uid), "%s_stop", id);
    cJSON_AddStringToObject(b, "name", "Stop all");
    cJSON_AddStringToObject(b, "unique_id", uid);
    snprintf(topic, sizeof(topic), "%s/cmd/stop_all", s_base);
    cJSON_AddStringToObject(b, "command_topic", topic);
    cJSON_AddStringToObject(b, "payload_press", "{}");
    cJSON_AddItemToObject(b, "device", cJSON_Duplicate(dev, true));
    char *t = cJSON_PrintUnformatted(b);
    snprintf(topic, sizeof(topic), "homeassistant/button/%s/config", uid);
    esp_mqtt_client_enqueue(s_cli, topic, t, 0, 1, true, true);
    cJSON_free(t);
    cJSON_Delete(b);
    cJSON_Delete(dev);
    app_unlock();
}

/* ---------------------------------------------------------- config */

static volatile bool s_cfg_dirty = true;

void mqtt_config_dirty(void)
{
    s_cfg_dirty = true;
}

/* Publish all config/... topics (docs/MQTT.md). */
void mqtt_publish_config(void)
{
    if (!s_connected || !s_cfg_dirty) return;
    s_cfg_dirty = false;
    char sub[32], rev[12];
    app_lock();
    cJSON *zones = cJSON_CreateArray();
    for (uint8_t i = 0; i < g_cfg.n_zones; i++) cJSON_AddItemToArray(zones, irr_json_zone(&g_cfg.zones[i]));
    pub_json("config/zones", zones, true);
    cJSON *ids = cJSON_CreateArray();
    for (uint8_t id = 1; id <= IRR_MAX_PROGRAMS; id++) {
        const irr_program_t *p = irr_find_program(&g_cfg, id);
        snprintf(sub, sizeof(sub), "config/program/%u", id);
        if (p) {
            cJSON_AddItemToArray(ids, cJSON_CreateNumber(id));
            pub_json(sub, irr_json_program(p), true);
        } else {
            pub(sub, "", true);     /* clear retained */
        }
    }
    pub_json("config/programs", ids, true);
    pub_json("config/system", irr_json_system(&g_cfg, g_set.manual_default_min), true);
    irr_location_t loc;
    app_location_get(&loc);
    pub_json("config/location", irr_json_location(&loc), true);
    snprintf(rev, sizeof(rev), "%lu", (unsigned long)g_config_rev);
    pub("config/rev", rev, true);
    app_unlock();
}

/* ---------------------------------------------------------- commands */

static void handle_cmd(const char *sub, const char *data)
{
    static irr_config_t scratch;
    irr_now_t n;
    irr_location_t loc;
    irr_api_result_t res;

    app_lock();
    app_now(&n);
    app_location_get(&loc);
    irr_api_ctx_t c = {
        .cfg = &g_cfg, .scratch = &scratch, .engine = &g_engine, .loc = &loc,
        .manual_default_min = &g_set.manual_default_min, .ext_rain = &g_ext_rain,
        .n_outputs = LINK_STRIDE * (LINK_SLOTS + 1), .now = &n,     /* validity: link_output_valid */
    };
    int f = irr_api_handle(&c, sub, data, &res);
    if (f & IRR_API_SETTINGS) {
        app_location_set(&loc);
        app_save_settings();
    }
    if (f & IRR_API_CONFIG) app_save_config();
    if (f & IRR_API_RUNTIME) app_save_runtime();
    if (f & IRR_API_REPUBLISH) s_cfg_dirty = true;
    if (f & IRR_API_RESULT) pub_json("config/result", irr_api_result_json(&res, g_config_rev), false);
    app_unlock();
    if (f & IRR_API_WEATHER) weather_refresh_now();
    if (!res.ok && (f & IRR_API_RESULT)) ESP_LOGW(TAG, "cmd/%s rejected: %s", sub, res.error);
    app_notify();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    esp_mqtt_event_handle_t e = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED: {
        s_connected = true;
        s_last_state[0] = 0;
        ESP_LOGI(TAG, "connected");
        pub("status", "online", true);
        char t[80];
        snprintf(t, sizeof(t), "%s/cmd/#", s_base);
        esp_mqtt_client_subscribe(s_cli, t, 1);
        if (g_set.mqtt_ha_discovery) ha_discovery();
        s_cfg_dirty = true;
        app_lock();
        cJSON *info = app_info_json();
        app_unlock();
        pub_json("info", info, true);
        app_notify();
        break;
    }
    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        break;
    case MQTT_EVENT_DATA: {
        /* Whole message in one event (buffer >= max payload); retained commands are ignored. */
        size_t bl = strlen(s_base) + 5;     /* "<base>/cmd/" */
        if (e->retain || e->current_data_offset != 0 || e->data_len != e->total_data_len) break;
        if (e->topic_len <= (int)bl || e->data_len > IRR_API_MAX_PAYLOAD) break;
        char sub[48];
        int sl = e->topic_len - (int)bl;
        if (sl >= (int)sizeof(sub)) break;
        memcpy(sub, e->topic + bl, sl);
        sub[sl] = 0;
        char *payload = malloc(e->data_len + 1);
        if (!payload) break;
        memcpy(payload, e->data, e->data_len);
        payload[e->data_len] = 0;
        handle_cmd(sub, payload);
        free(payload);
        break;
    }
    default:
        break;
    }
}

void mqtt_start(void)
{
    app_lock();
    bool en = g_set.mqtt_enabled && g_set.mqtt_uri[0] && g_set.role != ROLE_EXTENDER;
    snprintf(s_base, sizeof(s_base), "%s", g_set.mqtt_base);
    static char lwt_topic[64];
    snprintf(lwt_topic, sizeof(lwt_topic), "%s/status", s_base);
    esp_mqtt_client_config_t c = {
        .broker.address.uri = g_set.mqtt_uri,
        .credentials.username = g_set.mqtt_user[0] ? g_set.mqtt_user : NULL,
        .credentials.authentication.password = g_set.mqtt_pass[0] ? g_set.mqtt_pass : NULL,
        .session.last_will = { .topic = lwt_topic, .msg = "offline", .qos = 1, .retain = 1 },
        .network.reconnect_timeout_ms = 10000,
        .buffer.size = IRR_API_MAX_PAYLOAD + 256,
    };
    app_unlock();
    if (!en) {
        return;
    }
    s_cli = esp_mqtt_client_init(&c);
    esp_mqtt_client_register_event(s_cli, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_mqtt_client_start(s_cli);
}

void mqtt_restart(void)
{
    if (s_cli) {
        if (s_connected) pub("status", "offline", true);
        esp_mqtt_client_stop(s_cli);
        esp_mqtt_client_destroy(s_cli);
        s_cli = NULL;
        s_connected = false;
    }
    mqtt_start();
}
