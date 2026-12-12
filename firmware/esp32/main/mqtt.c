/*
 * MQTT (docs/MQTT.md): state, events, commands, Home Assistant discovery.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "esp_log.h"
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
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "type", irr_event_name(ev->type));
    cJSON_AddNumberToObject(e, "zone", ev->zone);
    cJSON_AddNumberToObject(e, "program", ev->program);
    cJSON_AddStringToObject(e, "source", irr_source_name(ev->source));
    if (ev->type == IRR_EV_SKIP) cJSON_AddStringToObject(e, "reason", irr_skip_name(ev->skip));
    cJSON_AddNumberToObject(e, "seconds", ev->seconds);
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
        pub_json("sensors", cJSON_Duplicate(cJSON_GetObjectItem(st, "sensors"), true), true);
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
    const char *id = s_base + (strncmp(s_base, "irrig/", 6) == 0 ? 6 : 0);
    app_lock();
    cJSON *dev = cJSON_CreateObject();
    cJSON *ids = cJSON_AddArrayToObject(dev, "identifiers");
    cJSON_AddItemToArray(ids, cJSON_CreateString(id));
    cJSON_AddStringToObject(dev, "name", g_set.device_name);
    cJSON_AddStringToObject(dev, "model", "Irrigation controller");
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
        { "binary_sensor", "rain", "Rain sensor", "{{ 'ON' if value_json.rain else 'OFF' }}", NULL, "sensors" },
    };
    for (size_t i = 0; i < sizeof(S) / sizeof(S[0]); i++) {
        cJSON *c = cJSON_CreateObject();
        snprintf(uid, sizeof(uid), "%s_%s", id, S[i].key);
        cJSON_AddStringToObject(c, "name", S[i].name);
        cJSON_AddStringToObject(c, "unique_id", uid);
        snprintf(topic, sizeof(topic), "%s/%s", s_base, S[i].src);
        cJSON_AddStringToObject(c, "state_topic", topic);
        cJSON_AddStringToObject(c, "value_template", S[i].tmpl);
        if (S[i].unit) cJSON_AddStringToObject(c, "unit_of_measurement", S[i].unit);
        if (strcmp(S[i].key, "rain") == 0) cJSON_AddStringToObject(c, "device_class", "moisture");
        cJSON_AddItemToObject(c, "device", cJSON_Duplicate(dev, true));
        char *t = cJSON_PrintUnformatted(c);
        snprintf(topic, sizeof(topic), "homeassistant/%s/%s/config", S[i].comp, uid);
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

/* ---------------------------------------------------------- commands */

static void handle_cmd(const char *sub, const char *data)
{
    irr_now_t n;
    cJSON *j = cJSON_Parse(data);
    const cJSON *action = cJSON_GetObjectItem(j, "action");
    const char *act = cJSON_IsString(action) ? action->valuestring : NULL;
    int id = 0;

    app_lock();
    app_now(&n);
    if (sscanf(sub, "zone/%d", &id) == 1) {
        uint32_t secs = g_set.manual_default_min * 60;
        const cJSON *d = cJSON_GetObjectItem(j, "duration");
        if (cJSON_IsNumber(d) && d->valuedouble > 0) secs = (uint32_t)d->valuedouble;
        bool on;
        if (act) {
            on = strcmp(act, "on") == 0;
        } else if (strcasecmp(data, "ON") == 0) {
            on = true;
        } else if (strcasecmp(data, "OFF") == 0) {
            on = false;
        } else {
            int mins = atoi(data);      /* plain number = minutes */
            on = mins > 0;
            if (on) secs = (uint32_t)mins * 60;
        }
        if (on) irr_engine_run_zone(&g_engine, (uint8_t)id, secs, IRR_SRC_REMOTE, &n);
        else irr_engine_stop_zone(&g_engine, (uint8_t)id, &n);
    } else if (sscanf(sub, "program/%d", &id) == 1) {
        if (act && strcmp(act, "stop") == 0) irr_engine_stop_all(&g_engine, &n);
        else irr_engine_run_program(&g_engine, (uint8_t)id, IRR_SRC_REMOTE, true, &n);
    } else if (strcmp(sub, "stop_all") == 0) {
        irr_engine_stop_all(&g_engine, &n);
    } else if (strcmp(sub, "mode") == 0) {
        const cJSON *m = cJSON_GetObjectItem(j, "mode");
        if (cJSON_IsString(m)) {
            irr_engine_set_mode(&g_engine, strcmp(m->valuestring, "off") == 0 ? IRR_MODE_OFF : IRR_MODE_AUTO, &n);
            app_save_runtime();
        }
    } else if (strcmp(sub, "rain_delay") == 0) {
        const cJSON *d = cJSON_GetObjectItem(j, "days");
        if (cJSON_IsNumber(d) && d->valueint >= 0 && d->valueint <= 30) {
            irr_engine_set_rain_delay(&g_engine, (uint8_t)d->valueint, &n);
            app_save_runtime();
        }
    } else {
        ESP_LOGW(TAG, "unknown command %s", sub);
    }
    app_unlock();
    cJSON_Delete(j);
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
        size_t bl = strlen(s_base) + 5;     /* "<base>/cmd/" */
        if (e->topic_len <= (int)bl || e->data_len > 512) break;
        char sub[48], payload[513];
        int sl = e->topic_len - (int)bl;
        if (sl >= (int)sizeof(sub)) break;
        memcpy(sub, e->topic + bl, sl);
        sub[sl] = 0;
        memcpy(payload, e->data, e->data_len);
        payload[e->data_len] = 0;
        handle_cmd(sub, payload);
        break;
    }
    default:
        break;
    }
}

void mqtt_start(void)
{
    app_lock();
    bool en = g_set.mqtt_enabled && g_set.mqtt_uri[0];
    snprintf(s_base, sizeof(s_base), "%s", g_set.mqtt_base);
    static char lwt_topic[64];
    snprintf(lwt_topic, sizeof(lwt_topic), "%s/status", s_base);
    esp_mqtt_client_config_t c = {
        .broker.address.uri = g_set.mqtt_uri,
        .credentials.username = g_set.mqtt_user[0] ? g_set.mqtt_user : NULL,
        .credentials.authentication.password = g_set.mqtt_pass[0] ? g_set.mqtt_pass : NULL,
        .session.last_will = { .topic = lwt_topic, .msg = "offline", .qos = 1, .retain = 1 },
        .network.reconnect_timeout_ms = 10000,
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
