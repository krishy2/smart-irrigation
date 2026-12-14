#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "app.h"
#include "board.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "irr/json.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "app";

irr_config_t g_cfg;
irr_engine_t g_engine;
app_settings_t g_set;
weather_info_t g_weather;
net_status_t g_net;
irr_ext_rain_t g_ext_rain;
uint32_t g_config_rev;
irr_usage_t g_usage;

static SemaphoreHandle_t s_lock;
static TaskHandle_t s_pub_task;
static QueueHandle_t s_events;
static bool s_runtime_dirty;

void app_lock(void) { xSemaphoreTakeRecursive(s_lock, portMAX_DELAY); }
void app_unlock(void) { xSemaphoreGiveRecursive(s_lock); }

/* ------------------------------------------------------------------ time */

time_t app_utc(void)
{
    return time(NULL);
}

void app_now(irr_now_t *now)
{
    uint32_t mono = (uint32_t)(esp_timer_get_time() / 1000000);
    time_t t = time(NULL);
    if (t < 1735689600) {           /* before 2025: not synced */
        memset(now, 0, sizeof(*now));
        now->mono_s = mono;
        return;
    }
    int64_t local = (int64_t)t + g_set.utc_offset_s;
    int32_t day = (int32_t)(local / 86400);
    uint32_t sod = (uint32_t)(local % 86400);
    irr_now_from_local(now, day, sod, mono);
}

/* ------------------------------------------------------------- persistence */

static void nvs_put_json(const char *key, cJSON *j)
{
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!txt) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open("irr", NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t err = nvs_set_blob(h, key, txt, strlen(txt) + 1);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "save %s: %s", key, esp_err_to_name(err));
        }
        nvs_close(h);
    }
    cJSON_free(txt);
}

static cJSON *nvs_get_json(const char *key)
{
    nvs_handle_t h;
    cJSON *j = NULL;
    if (nvs_open("irr", NVS_READONLY, &h) != ESP_OK) {
        return NULL;
    }
    size_t len = 0;
    if (nvs_get_blob(h, key, NULL, &len) == ESP_OK && len > 0) {
        char *buf = malloc(len);
        if (buf && nvs_get_blob(h, key, buf, &len) == ESP_OK) {
            j = cJSON_ParseWithLength(buf, len);
        }
        free(buf);
    }
    nvs_close(h);
    return j;
}

/* Bulk data: the 896 KB "storage" NVS partition (the default "nvs" one is 24 KB). */
static const char *store_part(void)
{
    static int ok = -1;
    if (ok < 0) {
        esp_err_t err = nvs_flash_init_partition("storage");
        if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
            nvs_flash_erase_partition("storage");
            err = nvs_flash_init_partition("storage");
        }
        ok = err == ESP_OK;
        if (!ok) ESP_LOGW(TAG, "storage partition: %s, using nvs", esp_err_to_name(err));
    }
    return ok ? "storage" : NVS_DEFAULT_PART_NAME;
}

void app_store_put(const char *key, cJSON *j)
{
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!txt) return;
    nvs_handle_t h;
    if (nvs_open_from_partition(store_part(), "irr", NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t err = nvs_set_blob(h, key, txt, strlen(txt) + 1);
        if (err == ESP_OK) err = nvs_commit(h);
        if (err != ESP_OK) ESP_LOGE(TAG, "save %s: %s", key, esp_err_to_name(err));
        nvs_close(h);
    }
    cJSON_free(txt);
}

cJSON *app_store_get(const char *key)
{
    nvs_handle_t h;
    cJSON *j = NULL;
    if (nvs_open_from_partition(store_part(), "irr", NVS_READONLY, &h) != ESP_OK) return NULL;
    size_t len = 0;
    if (nvs_get_blob(h, key, NULL, &len) == ESP_OK && len > 0) {
        char *buf = malloc(len);
        if (buf && nvs_get_blob(h, key, buf, &len) == ESP_OK) j = cJSON_ParseWithLength(buf, len);
        free(buf);
    }
    nvs_close(h);
    return j;
}

void app_save_usage(void)
{
    app_store_put("usage", irr_usage_to_json(&g_usage));
    g_usage.dirty = false;
}

bool app_flow_metered(void)
{
    return g_cfg.flow.enabled && board_flow_pin_ok(g_set.flow_pin) && g_set.role != ROLE_EXTENDER;
}

cJSON *app_usage_json(void)
{
    cJSON *j = irr_usage_to_json(&g_usage);
    cJSON_AddBoolToObject(j, "metered", app_flow_metered());
    cJSON *z = cJSON_AddArrayToObject(j, "zones");
    for (uint8_t i = 0; i < g_cfg.n_zones; i++) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "id", g_cfg.zones[i].id);
        cJSON_AddStringToObject(x, "name", g_cfg.zones[i].name);
        cJSON_AddNumberToObject(x, "lpm", (int)(irr_flow_expected(&g_engine, &g_cfg.zones[i]) * 10 + 0.5f) / 10.0);
        cJSON_AddItemToArray(z, x);
    }
    return j;
}

void app_save_config(void)
{
    g_config_rev++;
    cJSON *j = irr_json_config(&g_cfg);
    cJSON_AddNumberToObject(j, "rev", g_config_rev);
    nvs_put_json("cfg", j);
    mqtt_config_dirty();
}

void app_save_settings(void)
{
    irr_engine_set_latitude(&g_engine, g_set.lat);
    nvs_put_json("set", settings_to_json(&g_set, true));
    mqtt_config_dirty();
}

void app_location_get(irr_location_t *l)
{
    memset(l, 0, sizeof(*l));
    l->lat = g_set.lat;
    l->lon = g_set.lon;
    snprintf(l->name, sizeof(l->name), "%s", g_set.location_name);
    l->weather_enabled = g_set.weather_enabled;
    l->tz_auto = g_set.tz_auto;
    l->utc_offset_s = g_set.utc_offset_s;
    snprintf(l->tz_name, sizeof(l->tz_name), "%s", g_set.tz_name);
}

void app_location_set(const irr_location_t *l)
{
    g_set.lat = l->lat;
    g_set.lon = l->lon;
    snprintf(g_set.location_name, sizeof(g_set.location_name), "%s", l->name);
    g_set.weather_enabled = l->weather_enabled;
    g_set.tz_auto = l->tz_auto;
    g_set.utc_offset_s = l->utc_offset_s;
    snprintf(g_set.tz_name, sizeof(g_set.tz_name), "%s", l->tz_name);
}

void app_save_runtime(void)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "mode", g_engine.mode);
    cJSON_AddNumberToObject(j, "rain_delay_until", g_engine.rain_delay_until);
    cJSON_AddNumberToObject(j, "bucket_day", g_engine.bucket_day);
    cJSON_AddBoolToObject(j, "dormant", g_engine.dormant);
    cJSON_AddNumberToObject(j, "resume_count", g_engine.resume_count);
    cJSON_AddNumberToObject(j, "dormancy_day", g_engine.dormancy_day);
    cJSON *d = cJSON_AddArrayToObject(j, "deficit");
    for (int i = 0; i < IRR_MAX_ZONES; i++) {
        cJSON_AddItemToArray(d, cJSON_CreateNumber(g_engine.deficit[i]));
    }
    const irr_flow_t *f = &g_engine.flow;
    cJSON *fl = cJSON_AddArrayToObject(j, "flow_learned");
    for (int i = 0; i < IRR_MAX_ZONES; i++) cJSON_AddItemToArray(fl, cJSON_CreateNumber((int)(f->learned[i] * 100) / 100.0));
    cJSON_AddNumberToObject(j, "alert", f->alert);
    cJSON_AddNumberToObject(j, "alert_zone", f->alert_zone);
    cJSON_AddNumberToObject(j, "alert_lpm", f->alert_lpm);
    cJSON_AddBoolToObject(j, "lockout", f->lockout);
    nvs_put_json("rt", j);
    s_runtime_dirty = false;
}

static void load_runtime(void)
{
    cJSON *j = nvs_get_json("rt");
    if (!j) {
        return;
    }
    cJSON *x;
    if ((x = cJSON_GetObjectItem(j, "mode")) && cJSON_IsNumber(x)) g_engine.mode = (irr_mode_t)x->valueint;
    if ((x = cJSON_GetObjectItem(j, "rain_delay_until")) && cJSON_IsNumber(x)) g_engine.rain_delay_until = x->valueint;
    if ((x = cJSON_GetObjectItem(j, "bucket_day")) && cJSON_IsNumber(x)) g_engine.bucket_day = x->valueint;
    const cJSON *dm = cJSON_GetObjectItem(j, "dormant");
    const cJSON *rc = cJSON_GetObjectItem(j, "resume_count");
    const cJSON *dd = cJSON_GetObjectItem(j, "dormancy_day");
    if (cJSON_IsBool(dm) && cJSON_IsNumber(rc) && cJSON_IsNumber(dd)) {
        irr_engine_set_dormancy_state(&g_engine, cJSON_IsTrue(dm), (uint8_t)rc->valueint, dd->valueint);
    }
    cJSON *d = cJSON_GetObjectItem(j, "deficit");
    int i = 0;
    cJSON_ArrayForEach(x, d) {
        if (i < IRR_MAX_ZONES && cJSON_IsNumber(x)) g_engine.deficit[i] = (float)x->valuedouble;
        i++;
    }
    irr_flow_t *f = &g_engine.flow;
    i = 0;
    cJSON_ArrayForEach(x, cJSON_GetObjectItem(j, "flow_learned")) {
        if (i < IRR_MAX_ZONES && cJSON_IsNumber(x)) f->learned[i] = (float)x->valuedouble;
        i++;
    }
    if ((x = cJSON_GetObjectItem(j, "alert")) && cJSON_IsNumber(x)) f->alert = (irr_alert_t)x->valueint;
    if ((x = cJSON_GetObjectItem(j, "alert_zone")) && cJSON_IsNumber(x)) f->alert_zone = (uint8_t)x->valueint;
    if ((x = cJSON_GetObjectItem(j, "alert_lpm")) && cJSON_IsNumber(x)) f->alert_lpm = (float)x->valuedouble;
    f->lockout = cJSON_IsTrue(cJSON_GetObjectItem(j, "lockout"));
    cJSON_Delete(j);
    cJSON *u = app_store_get("usage");
    if (u) {
        irr_usage_from_json(u, &g_usage);
        cJSON_Delete(u);
    }
}

void app_load_all(void)
{
    settings_defaults(&g_set);
    cJSON *s = nvs_get_json("set");
    if (s) {
        settings_from_json(s, &g_set);
        cJSON_Delete(s);
    }

    const board_info_t *bi = board_info();
    uint8_t outs = bi->n_outputs;
    irr_config_defaults(&g_cfg, bi->n_zones ? bi->n_zones : 4);
    if (bi->master_output != BOARD_NO_MASTER) {
        g_cfg.master.enabled = true;
        g_cfg.master.output = bi->master_output;
    }
    cJSON *c = nvs_get_json("cfg");
    if (c) {
        static irr_config_t tmp;
        tmp = g_cfg;
        const cJSON *rev = cJSON_GetObjectItem(c, "rev");
        if (cJSON_IsNumber(rev)) g_config_rev = (uint32_t)rev->valuedouble;
        const char *err = irr_json_parse_config(c, &tmp);
        if (!err) {
            err = irr_config_validate(&tmp, outs);
        }
        if (err) {
            ESP_LOGE(TAG, "stored config rejected: %s (using defaults)", err);
        } else {
            g_cfg = tmp;
        }
        cJSON_Delete(c);
    }
}

void factory_reset(void)
{
    ESP_LOGW(TAG, "factory reset");
    board_all_off();
    nvs_handle_t h;
    if (nvs_open("irr", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    esp_restart();
}

/* ------------------------------------------------------------- events */

static void hook_output(void *ctx, uint8_t output, bool on)
{
    (void)ctx;
    if (g_set.role == ROLE_EXTENDER) return;    /* extender outputs follow the master only */
    if (link_is_remote(output)) link_set_output(output, on);
    else board_set_output(output, on);
}

/* ------------------------------------------------------- wiring test */

static uint8_t s_test_out = 0xFF, s_test_master = 0xFF;
static int64_t s_test_until;     /* us, esp_timer */

static void test_set(uint8_t out, bool on)
{
    if (link_is_remote(out)) link_set_output(out, on);
    else board_set_output(out, on);
}

static void test_stop(void)
{
    if (s_test_out != 0xFF) test_set(s_test_out, false);
    if (s_test_master != 0xFF) test_set(s_test_master, false);
    s_test_out = s_test_master = 0xFF;
}

int app_test_output(uint8_t output, uint32_t seconds)
{
    if (!seconds) { test_stop(); return 0; }
    if (g_set.role == ROLE_EXTENDER) return -3;
    if (g_engine.phase != IRR_PHASE_IDLE) return -2;
    bool local = output < board_info()->n_outputs;
    if (!local && !(link_is_remote(output) && link_output_valid(output))) return -1;
    test_stop();
    s_test_out = output;
    /* open the master valve / pump too, so water flows like a real run */
    if (g_cfg.master.enabled && g_cfg.master.output != IRR_NO_OUTPUT && g_cfg.master.output != output) {
        s_test_master = g_cfg.master.output;
        test_set(s_test_master, true);
    }
    test_set(output, true);
    s_test_until = esp_timer_get_time() + (int64_t)seconds * 1000000;
    return 0;
}

void app_test_tick(void)
{
    if (s_test_out == 0xFF) return;
    if (esp_timer_get_time() >= s_test_until || g_engine.phase != IRR_PHASE_IDLE) {
        test_stop();
        app_notify();
    }
}

cJSON *app_test_json(void)
{
    if (s_test_out == 0xFF) return NULL;
    cJSON *t = cJSON_CreateObject();
    cJSON_AddNumberToObject(t, "output", s_test_out);
    int64_t left = (s_test_until - esp_timer_get_time()) / 1000000;
    cJSON_AddNumberToObject(t, "remaining", left > 0 ? (double)left : 0);
    if (s_test_master != 0xFF) cJSON_AddNumberToObject(t, "master_output", s_test_master);
    return t;
}

static void hook_event(void *ctx, const irr_event_t *ev)
{
    (void)ctx;
    app_on_event(ev);
}

void app_on_event(const irr_event_t *ev)
{
    history_add(ev, (uint32_t)app_utc());
    if (ev->type == IRR_EV_ZONE_STOP || ev->type == IRR_EV_ALERT) {
        s_runtime_dirty = true;
    }
    if (ev->type == IRR_EV_ZONE_STOP && ev->zone) {
        irr_now_t now;
        app_now(&now);
        bool metered = app_flow_metered();      /* litres come from the meter, second by second */
        float est = metered ? 0 : ev->seconds / 60.0f * irr_flow_expected(&g_engine, irr_find_zone(&g_cfg, ev->zone));
        if (now.valid) irr_usage_add(&g_usage, now.day, ev->zone, ev->seconds, est, false);
    }
    if (s_events) {
        xQueueSend(s_events, ev, 0);
    }
    app_notify();
}

void app_notify(void)
{
    if (s_pub_task) {
        xTaskNotifyGive(s_pub_task);
    }
}

/* ------------------------------------------------------------- JSON views */

static const char *phase_name(irr_phase_t p)
{
    switch (p) {
    case IRR_PHASE_LEAD: return "master_lead";
    case IRR_PHASE_RUN: return "running";
    case IRR_PHASE_PAUSE: return "soak";
    default: return "idle";
    }
}

static void add_local_iso(cJSON *j, const char *key, int32_t day, uint16_t minute)
{
    uint16_t y; uint8_t m, d;
    irr_civil_from_days(day, &y, &m, &d, NULL);
    char buf[24];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u", y, m, d, minute / 60, minute % 60);
    cJSON_AddStringToObject(j, key, buf);
}

cJSON *app_state_json(void)
{
    irr_now_t now;
    app_now(&now);
    irr_status_t st;
    irr_engine_status(&g_engine, &now, &st);

    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "mode", st.mode == IRR_MODE_OFF ? "off" : (st.rain_delay_until ? "rain_delay" : "auto"));
    if (st.rain_delay_until) {
        add_local_iso(j, "rain_delay_until", st.rain_delay_until, 0);
    } else {
        cJSON_AddNullToObject(j, "rain_delay_until");
    }
    cJSON *run = cJSON_AddObjectToObject(j, "running");
    cJSON_AddStringToObject(run, "phase", phase_name(st.phase));
    cJSON_AddNumberToObject(run, "zone", st.zone);
    cJSON_AddNumberToObject(run, "program", st.program);
    cJSON_AddNumberToObject(run, "remaining", st.zone_remaining);
    cJSON_AddNumberToObject(run, "queue_remaining", st.queue_remaining);
    cJSON_AddBoolToObject(j, "master_on", st.master_on);
    cJSON *tj = app_test_json();
    if (tj) cJSON_AddItemToObject(j, "test", tj);    /* installer wiring test running */

    int32_t nd; uint16_t nm; uint8_t np;
    if (irr_engine_next_run(&g_engine, &now, &nd, &nm, &np)) {
        cJSON *nx = cJSON_AddObjectToObject(j, "next_run");
        add_local_iso(nx, "at", nd, nm);
        cJSON_AddNumberToObject(nx, "program", np);
    } else {
        cJSON_AddNullToObject(j, "next_run");
    }

    cJSON *zones = cJSON_AddArrayToObject(j, "zones");
    for (uint8_t i = 0; i < g_cfg.n_zones; i++) {
        const irr_zone_t *z = &g_cfg.zones[i];
        cJSON *zj = cJSON_CreateObject();
        cJSON_AddNumberToObject(zj, "id", z->id);
        cJSON_AddBoolToObject(zj, "on", st.phase == IRR_PHASE_RUN && st.zone == z->id);
        cJSON_AddNumberToObject(zj, "remaining", st.zone == z->id ? st.zone_remaining : 0);
        cJSON_AddNumberToObject(zj, "deficit", g_engine.deficit[z->id - 1]);
        if (!link_output_online(z->output)) cJSON_AddBoolToObject(zj, "offline", true);   /* extender not connected */
        cJSON_AddItemToArray(zones, zj);
    }

    cJSON *sens = cJSON_AddObjectToObject(j, "sensors");
    if (board_has_rain_input() || g_ext_rain.wet) {
        cJSON_AddBoolToObject(sens, "rain", g_engine.sensors.rain_sensor_wet);
    } else {
        cJSON_AddNullToObject(sens, "rain");
    }
    temp_json(sens);
    if (g_engine.last_skip) {
        cJSON *ls = cJSON_AddObjectToObject(j, "last_skip");
        cJSON_AddStringToObject(ls, "reason", irr_skip_name(g_engine.last_skip));
        cJSON_AddNumberToObject(ls, "program", g_engine.last_skip_program);
    } else {
        cJSON_AddNullToObject(j, "last_skip");
    }
    cJSON *season = cJSON_AddObjectToObject(j, "season");
    cJSON_AddBoolToObject(season, "dormant", st.dormant);
    if (g_engine.weather.has_week) {
        cJSON_AddNumberToObject(season, "tmax7", (int)(g_engine.weather.tmax_mean7 * 10) / 10.0);
        cJSON_AddNumberToObject(season, "et07", (int)(g_engine.weather.et0_mean7 * 10) / 10.0);
    }
    cJSON_AddBoolToObject(j, "time_valid", now.valid);
    if (now.valid) {
        add_local_iso(j, "local_time", now.day, (uint16_t)(now.sec_of_day / 60));
    }
    irr_plan_src_t plan;
    weather_plan(&plan, &now);
    irr_json_state_extras(j, &g_engine, &plan, app_flow_metered());
    return j;
}

cJSON *app_weather_json(void)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "valid", g_weather.valid);
    cJSON_AddBoolToObject(j, "enabled", g_set.weather_enabled);
    cJSON_AddNumberToObject(j, "fetched", (double)g_weather.fetched);
    cJSON_AddStringToObject(j, "error", g_weather.error);
    if (g_weather.valid) {
        cJSON *days = cJSON_AddArrayToObject(j, "days");
        for (int i = 0; i < 3; i++) {
            cJSON *d = cJSON_CreateObject();
            add_local_iso(d, "date", g_weather.today - 1 + i, 0);
            cJSON_AddNumberToObject(d, "et0", g_weather.et0[i]);
            cJSON_AddNumberToObject(d, "rain", g_weather.rain[i]);
            cJSON_AddNumberToObject(d, "rain_prob", g_weather.rain_prob[i]);
            cJSON_AddNumberToObject(d, "tmin", g_weather.tmin[i]);
            cJSON_AddNumberToObject(d, "tmax", g_weather.tmax[i]);
            cJSON_AddNumberToObject(d, "wind", g_weather.wind[i]);
            cJSON_AddItemToArray(days, d);
        }
    }
    float f = irr_percent_factor(&g_cfg, &g_engine.weather);
    cJSON_AddNumberToObject(j, "factor", (int)(f * 100 + 0.5f));
    irr_skip_t sk = irr_check_skip(&g_cfg.skip, &g_engine.weather, &g_engine.sensors);
    if (sk) {
        cJSON_AddStringToObject(j, "skip", irr_skip_name(sk));
    } else {
        cJSON_AddNullToObject(j, "skip");
    }
    cJSON_AddNumberToObject(j, "sunrise", g_engine.weather.sunrise_min);
    cJSON_AddNumberToObject(j, "sunset", g_engine.weather.sunset_min);
    return j;
}

const char *app_model(void)
{
    return board_info()->n_outputs > 6 ? "IRR-8" : "IRR-4";
}

/* Backup envelope (docs/SHARED_BACKEND.md 5.6): config, location, manual default; never secrets. Lock held. */
cJSON *app_backup_json(const char *reason, const char *req)
{
    irr_location_t loc;
    app_location_get(&loc);
    irr_backup_meta_t m = {
        .product = "evapo", .model = app_model(), .fw = FW_VERSION, .name = g_set.device_name,
        .reason = reason, .req = req, .created = (uint32_t)app_utc(),
    };
    return irr_backup_build(&g_cfg, &loc, g_set.manual_default_min, &m);
}

/* Apply a backup envelope (or a bare config file). The backup's location is used when `use_location` is set
 * or this unit has no location yet. Takes the lock. Returns NULL or an error. */
const char *app_backup_apply(const cJSON *j, bool use_location)
{
    static irr_config_t tmp;
    irr_backup_extra_t x;
    bool loc_applied = false;
    app_lock();
    tmp = g_cfg;
    app_location_get(&x.location);
    const char *err = irr_backup_parse(j, "evapo", &tmp, &x);
    if (!err) err = irr_config_validate(&tmp, board_info()->n_outputs);
    if (!err) {
        irr_now_t n;
        app_now(&n);
        irr_engine_stop_all(&g_engine, &n);
        g_cfg = tmp;
        irr_engine_config_changed(&g_engine);
        app_save_config();
        if (x.has_location && (use_location || (g_set.lat == 0 && g_set.lon == 0))) {
            app_location_set(&x.location);
            loc_applied = true;
        }
        if (x.has_manual) g_set.manual_default_min = x.manual_default_min;
        if (loc_applied || x.has_manual) app_save_settings();
    }
    app_unlock();
    if (!err) {
        if (loc_applied) weather_refresh_now();
        app_notify();
    }
    return err;
}

cJSON *app_info_json(void)
{
    const esp_app_desc_t *d = esp_app_get_description();
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "model", app_model());
    cJSON_AddStringToObject(j, "board", board_info()->name);
    cJSON_AddNumberToObject(j, "outputs", board_info()->n_outputs);
    cJSON_AddNumberToObject(j, "zones", g_cfg.n_zones);
    cJSON_AddNumberToObject(j, "api", IRR_API_VERSION);
    cJSON *lim = cJSON_AddObjectToObject(j, "limits");
    int ext_outs = 0;
    for (int i = 0; i < LINK_SLOTS; i++) ext_outs += g_set.peers[i].outputs;
    int lz = board_info()->n_outputs + ext_outs;
    cJSON_AddNumberToObject(lim, "zones", lz < IRR_MAX_ZONES ? lz : IRR_MAX_ZONES);
    cJSON_AddNumberToObject(lim, "programs", IRR_MAX_PROGRAMS);
    cJSON_AddNumberToObject(lim, "steps", IRR_MAX_STEPS);
    cJSON_AddNumberToObject(lim, "starts", IRR_MAX_STARTS);
    cJSON_AddNumberToObject(lim, "payload", IRR_API_MAX_PAYLOAD);
    cJSON *caps = cJSON_AddObjectToObject(j, "caps");
    cJSON_AddBoolToObject(caps, "ws", true);
    cJSON_AddBoolToObject(caps, "tokens", true);
    cJSON_AddBoolToObject(caps, "history", true);
    cJSON_AddBoolToObject(caps, "link", true);
    cJSON_AddBoolToObject(caps, "repeater", true);
    cJSON_AddBoolToObject(caps, "flow", true);
    cJSON_AddBoolToObject(caps, "installer", true);
#ifdef CONFIG_IRR_OLED
    cJSON_AddBoolToObject(caps, "oled", true);
#endif
    cJSON_AddBoolToObject(j, "installer_pin", g_set.inst_hash[0] != 0);
    cJSON_AddStringToObject(j, "role", g_set.role == ROLE_EXTENDER ? "extender" : "controller");
    if (g_set.role == ROLE_CONTROLLER) cJSON_AddItemToObject(j, "ext_outputs", link_outputs_json());
    cJSON_AddStringToObject(j, "fw", d->version);
    cJSON_AddStringToObject(j, "build", d->date);
    cJSON_AddStringToObject(j, "name", g_set.device_name);
    cJSON_AddBoolToObject(j, "provisioned", g_set.provisioned);
    cJSON_AddBoolToObject(j, "rain_input", board_has_rain_input());
    cJSON_AddItemToObject(j, "temp_pins", board_temp_pins_json());
    cJSON_AddItemToObject(j, "flow_pins", board_flow_pins_json());
    cJSON_AddItemToObject(j, "soil", board_soil_json());
    cJSON_AddNumberToObject(j, "uptime", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(j, "free_heap", esp_get_free_heap_size());
    cJSON *n = cJSON_AddObjectToObject(j, "network");
    cJSON_AddBoolToObject(n, "connected", g_net.sta_connected);
    cJSON_AddStringToObject(n, "ssid", g_set.wifi_ssid);
    cJSON_AddStringToObject(n, "ip", g_net.ip);
    cJSON_AddStringToObject(n, "hostname", g_net.hostname);
    cJSON_AddNumberToObject(n, "rssi", g_net.rssi);
    cJSON_AddBoolToObject(n, "ap", g_net.ap_active);
    cJSON_AddStringToObject(n, "ap_ssid", g_net.ap_ssid);
    cJSON_AddBoolToObject(n, "repeater", g_net.rep_active);
    cJSON_AddNumberToObject(n, "repeater_clients", g_net.rep_clients);
    return j;
}

/* ------------------------------------------------------------- tasks */

static void publisher_task(void *arg)
{
    (void)arg;
    irr_event_t ev;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        while (xQueueReceive(s_events, &ev, 0) == pdTRUE) {
            http_ws_broadcast("event", irr_json_event(&ev));
            mqtt_publish_event(&ev);
        }
        mqtt_publish_config();
        app_lock();
        cJSON *st = app_state_json();
        app_unlock();
        http_ws_broadcast("state", st);
        mqtt_publish_state();
    }
}

static void engine_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    uint32_t n = 0;
    irr_phase_t prev_phase = IRR_PHASE_IDLE;
    bool changed_dormancy = false;
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(1000));
        board_heartbeat();
        irr_now_t now;
        app_lock();
        irr_sensors_t s = g_engine.sensors;
        app_now(&now);
        s.rain_sensor_wet = board_rain_wet() || irr_ext_rain_active(&g_ext_rain, now.mono_s);
        irr_engine_set_sensors(&g_engine, &s);
        bool was_dormant = g_engine.dormant;
        if (g_set.role != ROLE_EXTENDER) {          /* extenders run no schedule */
            weather_apply(&now);
            irr_engine_tick(&g_engine, &now);
        }
        uint32_t pulses = flow_take();
        bool flow_changed = false;
        if (app_flow_metered() && s_test_out == 0xFF) {   /* a wiring test opens valves the engine doesn't know about */
            uint8_t fz;
            float litres, before = g_engine.flow.rate_lpm;
            irr_flow_tick(&g_engine, pulses, &now, &fz, &litres);
            if (litres > 0 && now.valid) irr_usage_add(&g_usage, now.day, fz, 0, litres, true);
            flow_changed = (int)(before * 10) != (int)(g_engine.flow.rate_lpm * 10);
        }
        static int32_t usage_day;
        if (now.valid && now.day != usage_day) {
            if (usage_day && g_usage.dirty) app_save_usage();
            usage_day = now.day;
        }
        app_test_tick();
        if (g_engine.dormant != was_dormant) {
            s_runtime_dirty = true;
            changed_dormancy = true;
        }
        bool active = g_engine.phase != IRR_PHASE_IDLE || s_test_out != 0xFF;
        if (++n % 3600 == 0 || (s_runtime_dirty && !active)) {
            app_save_runtime();
            history_flush();
            if (g_usage.dirty) app_save_usage();
        }
        bool changed = g_engine.phase != prev_phase || changed_dormancy || flow_changed;
        changed_dormancy = false;
        prev_phase = g_engine.phase;
        app_unlock();
        if (active || changed) {
            app_notify();   /* countdown updates once per second while running */
        }
    }
}

static void confirm_ota_task(void *arg)
{
    (void)arg;
    /* New image must survive 60 s with the engine running before it is marked valid. */
    vTaskDelay(pdMS_TO_TICKS(60000));
    esp_ota_img_states_t st;
    const esp_partition_t *p = esp_ota_get_running_partition();
    if (esp_ota_get_state_partition(p, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGI(TAG, "marking OTA image valid");
        esp_ota_mark_app_valid_cancel_rollback();
    }
    vTaskDelete(NULL);
}

void app_main(void)
{
    s_lock = xSemaphoreCreateRecursiveMutex();
    s_events = xQueueCreate(16, sizeof(irr_event_t));

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    board_init();
    board_all_off();
    time_t rtc;
    if (time(NULL) < 1735689600 && board_rtc_read(&rtc)) {
        struct timeval tv = { .tv_sec = rtc };
        settimeofday(&tv, NULL);
        ESP_LOGI(TAG, "time from RTC");
    }
    irr_output_valid = link_output_valid;      /* zones may use outputs on zone extenders */
    app_load_all();
    history_init();

    irr_hooks_t hooks = { .set_output = hook_output, .on_event = hook_event, .ctx = NULL };
    irr_engine_init(&g_engine, &g_cfg, &hooks);
    irr_engine_set_latitude(&g_engine, g_set.lat);
    load_runtime();

    ESP_LOGI(TAG, "Evapo %s, %s, %u zones, %u programs, provisioned=%d", FW_VERSION,
             g_set.role == ROLE_EXTENDER ? "zone extender" : "controller", g_cfg.n_zones, g_cfg.n_programs, g_set.provisioned);

    net_start();
    http_start();
    link_start();
    if (g_set.role != ROLE_EXTENDER) {          /* an extender is only remote outputs of its master */
        mqtt_start();
        weather_start();
    }
    display_start();
    temp_start();
    if (g_set.role != ROLE_EXTENDER) soil_start();      /* extenders run no schedule */

    xTaskCreate(publisher_task, "publisher", 6144, NULL, 4, &s_pub_task);
    xTaskCreate(engine_task, "engine", 6144, NULL, 6, NULL);
    xTaskCreate(confirm_ota_task, "ota_ok", 3072, NULL, 2, NULL);
}
