/* Application state, persistence (LittleFS), JSON views and the main loop. */
#include <ESP8266WiFi.h>
#include <LittleFS.h>

#include "app.h"
#include "provision.h"

irr_config_t g_cfg;
irr_config_t g_scratch;
irr_engine_t g_engine;
app_settings_t g_set;
weather_info_t g_weather;
net_status_t g_net;
irr_ext_rain_t g_ext_rain;
uint32_t g_config_rev;
char g_device_id[8];
irr_usage_t g_usage;

static bool s_runtime_dirty;
static bool s_notify;
static uint32_t s_restart_at;

/* ------------------------------------------------------------------ time */

time_t app_utc() { return time(nullptr); }
bool app_time_valid() { return time(nullptr) > 1735689600; }    /* after 2025 */

void app_now(irr_now_t *now)
{
    uint32_t mono = (uint32_t)(micros64() / 1000000ULL);
    time_t t = time(nullptr);
    if (t < 1735689600) {
        memset(now, 0, sizeof(*now));
        now->mono_s = mono;
        return;
    }
    int64_t local = (int64_t)t + g_set.loc.utc_offset_s;
    irr_now_from_local(now, (int32_t)(local / 86400), (uint32_t)(local % 86400), mono);
}

/* ------------------------------------------------------------- persistence */

static bool put_json(const char *path, cJSON *j)
{
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!txt) return false;
    String tmp = String(path) + ".tmp";
    File f = LittleFS.open(tmp, "w");
    bool ok = f && f.write((const uint8_t *)txt, strlen(txt)) == strlen(txt);
    if (f) f.close();
    cJSON_free(txt);
    ok = ok && LittleFS.rename(tmp, path);      /* atomic replace */
    if (!ok) Serial.printf("save %s failed\n", path);
    return ok;
}

static cJSON *get_json(const char *path)
{
    File f = LittleFS.open(path, "r");
    if (!f) return nullptr;
    size_t n = f.size();
    char *buf = (char *)malloc(n + 1);
    cJSON *j = nullptr;
    if (buf && f.readBytes(buf, n) == n) {
        buf[n] = 0;
        j = cJSON_Parse(buf);
    }
    free(buf);
    f.close();
    return j;
}

void app_save_config()
{
    g_config_rev++;
    cJSON *j = irr_json_config(&g_cfg);
    cJSON_AddNumberToObject(j, "rev", g_config_rev);
    put_json("/cfg.json", j);
    mqtt_config_dirty();
}

void app_save_settings()
{
    irr_engine_set_latitude(&g_engine, g_set.loc.lat);
    put_json("/set.json", settings_to_json(&g_set, true));
    mqtt_config_dirty();
}

void app_save_runtime()
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "mode", g_engine.mode);
    cJSON_AddNumberToObject(j, "rain_delay_until", g_engine.rain_delay_until);
    cJSON_AddNumberToObject(j, "bucket_day", g_engine.bucket_day);
    cJSON_AddBoolToObject(j, "dormant", g_engine.dormant);
    cJSON_AddNumberToObject(j, "resume_count", g_engine.resume_count);
    cJSON_AddNumberToObject(j, "dormancy_day", g_engine.dormancy_day);
    cJSON *d = cJSON_AddArrayToObject(j, "deficit");
    for (int i = 0; i < IRR_MAX_ZONES; i++) cJSON_AddItemToArray(d, cJSON_CreateNumber(g_engine.deficit[i]));
    const irr_flow_t &f = g_engine.flow;
    cJSON *fl = cJSON_AddArrayToObject(j, "flow_learned");
    for (int i = 0; i < IRR_MAX_ZONES; i++) cJSON_AddItemToArray(fl, cJSON_CreateNumber((int)(f.learned[i] * 100) / 100.0));
    cJSON_AddNumberToObject(j, "alert", f.alert);
    cJSON_AddNumberToObject(j, "alert_zone", f.alert_zone);
    cJSON_AddNumberToObject(j, "alert_lpm", f.alert_lpm);
    cJSON_AddBoolToObject(j, "lockout", f.lockout);
    put_json("/rt.json", j);
    s_runtime_dirty = false;
}

void app_save_usage()
{
    put_json("/usage.json", irr_usage_to_json(&g_usage));
    g_usage.dirty = false;
}

cJSON *app_usage_json()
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

bool app_flow_metered() { return g_cfg.flow.enabled && board_temp_pin_ok(g_set.flow_pin); }

void app_mark_runtime_dirty() { s_runtime_dirty = true; }

static void load_runtime()
{
    cJSON *j = get_json("/rt.json");
    if (!j) return;
    const cJSON *x;
    if (cJSON_IsNumber(x = cJSON_GetObjectItem(j, "mode"))) g_engine.mode = (irr_mode_t)x->valueint;
    if (cJSON_IsNumber(x = cJSON_GetObjectItem(j, "rain_delay_until"))) g_engine.rain_delay_until = x->valueint;
    if (cJSON_IsNumber(x = cJSON_GetObjectItem(j, "bucket_day"))) g_engine.bucket_day = x->valueint;
    const cJSON *dm = cJSON_GetObjectItem(j, "dormant");
    const cJSON *rc = cJSON_GetObjectItem(j, "resume_count");
    const cJSON *dd = cJSON_GetObjectItem(j, "dormancy_day");
    if (cJSON_IsBool(dm) && cJSON_IsNumber(rc) && cJSON_IsNumber(dd)) {
        irr_engine_set_dormancy_state(&g_engine, cJSON_IsTrue(dm), (uint8_t)rc->valueint, dd->valueint);
    }
    int i = 0;
    cJSON_ArrayForEach(x, cJSON_GetObjectItem(j, "deficit")) {
        if (i < IRR_MAX_ZONES && cJSON_IsNumber(x)) g_engine.deficit[i] = (float)x->valuedouble;
        i++;
    }
    irr_flow_t &f = g_engine.flow;
    i = 0;
    cJSON_ArrayForEach(x, cJSON_GetObjectItem(j, "flow_learned")) {
        if (i < IRR_MAX_ZONES && cJSON_IsNumber(x)) f.learned[i] = (float)x->valuedouble;
        i++;
    }
    if (cJSON_IsNumber(x = cJSON_GetObjectItem(j, "alert"))) f.alert = (irr_alert_t)x->valueint;
    if (cJSON_IsNumber(x = cJSON_GetObjectItem(j, "alert_zone"))) f.alert_zone = (uint8_t)x->valueint;
    if (cJSON_IsNumber(x = cJSON_GetObjectItem(j, "alert_lpm"))) f.alert_lpm = (float)x->valuedouble;
    f.lockout = cJSON_IsTrue(cJSON_GetObjectItem(j, "lockout"));
    cJSON_Delete(j);
    cJSON *u = get_json("/usage.json");
    if (u) {
        irr_usage_from_json(u, &g_usage);
        cJSON_Delete(u);
    }
}

static void load_all()
{
    settings_defaults(&g_set);
    cJSON *s = get_json("/set.json");
    if (s) {
        settings_from_json(s, &g_set);
        cJSON_Delete(s);
    }
    irr_config_defaults(&g_cfg, N_OUTPUTS);
    cJSON *c = get_json("/cfg.json");
    if (c) {
        irr_config_t &tmp = g_scratch;
        tmp = g_cfg;
        const cJSON *rev = cJSON_GetObjectItem(c, "rev");
        if (cJSON_IsNumber(rev)) g_config_rev = (uint32_t)rev->valuedouble;
        const char *err = irr_json_parse_config(c, &tmp);
        if (!err) err = irr_config_validate(&tmp, N_OUTPUTS);
        if (err) Serial.printf("stored config rejected: %s (using defaults)\n", err);
        else g_cfg = tmp;
        cJSON_Delete(c);
    }
}

void app_factory_reset()
{
    Serial.println("factory reset");
    board_all_off();
    LittleFS.format();
    WiFi.persistent(true);
    WiFi.disconnect(true);      /* erases the SDK-stored credentials */
    delay(200);
    ESP.restart();
}

void app_restart_soon(uint32_t ms)
{
    s_restart_at = (millis() + ms) | 1;
}

/* ------------------------------------------------------------------ events */

static void hook_output(void *, uint8_t output, bool on) { board_set_output(output, on); }
static void hook_event(void *, const irr_event_t *ev) { app_on_event(ev); }

void app_on_event(const irr_event_t *ev)
{
    history_add(ev, (uint32_t)app_utc());
    if (ev->type == IRR_EV_ZONE_STOP || ev->type == IRR_EV_ALERT) s_runtime_dirty = true;
    if (ev->type == IRR_EV_ZONE_STOP && ev->zone) {
        irr_now_t now;
        app_now(&now);
        bool metered = app_flow_metered();      /* litres come from the meter, second by second */
        float est = metered ? 0 : ev->seconds / 60.0f * irr_flow_expected(&g_engine, irr_find_zone(&g_cfg, ev->zone));
        if (now.valid) irr_usage_add(&g_usage, now.day, ev->zone, ev->seconds, est, false);
    }
    mqtt_publish_event(ev);
    app_notify();
}

void app_notify() { s_notify = true; }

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
    uint16_t y;
    uint8_t m, d;
    irr_civil_from_days(day, &y, &m, &d, nullptr);
    char buf[24];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u", y, m, d, minute / 60, minute % 60);
    cJSON_AddStringToObject(j, key, buf);
}

cJSON *app_state_json()
{
    irr_now_t now;
    app_now(&now);
    irr_status_t st;
    irr_engine_status(&g_engine, &now, &st);
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "mode", st.mode == IRR_MODE_OFF ? "off" : (st.rain_delay_until ? "rain_delay" : "auto"));
    if (st.rain_delay_until) add_local_iso(j, "rain_delay_until", st.rain_delay_until, 0);
    else cJSON_AddNullToObject(j, "rain_delay_until");
    cJSON *run = cJSON_AddObjectToObject(j, "running");
    cJSON_AddStringToObject(run, "phase", phase_name(st.phase));
    cJSON_AddNumberToObject(run, "zone", st.zone);
    cJSON_AddNumberToObject(run, "program", st.program);
    cJSON_AddNumberToObject(run, "remaining", st.zone_remaining);
    cJSON_AddNumberToObject(run, "queue_remaining", st.queue_remaining);
    cJSON_AddBoolToObject(j, "master_on", st.master_on);
    int32_t nd;
    uint16_t nm;
    uint8_t np;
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
        cJSON_AddNumberToObject(zj, "deficit", (int)(g_engine.deficit[z->id - 1] * 10) / 10.0);
        cJSON_AddItemToArray(zones, zj);
    }
    cJSON *sens = cJSON_AddObjectToObject(j, "sensors");
    if (g_ext_rain.wet || g_cfg.skip.rain_sensor) cJSON_AddBoolToObject(sens, "rain", g_engine.sensors.rain_sensor_wet);
    else cJSON_AddNullToObject(sens, "rain");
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
    if (now.valid) add_local_iso(j, "local_time", now.day, (uint16_t)(now.sec_of_day / 60));
    irr_plan_src_t plan;
    weather_plan(&plan, &now);
    irr_json_state_extras(j, &g_engine, &plan, app_flow_metered());
    return j;
}

cJSON *app_weather_json()
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "valid", g_weather.valid);
    cJSON_AddBoolToObject(j, "enabled", g_set.loc.weather_enabled);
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
    if (sk) cJSON_AddStringToObject(j, "skip", irr_skip_name(sk));
    else cJSON_AddNullToObject(j, "skip");
    cJSON_AddNumberToObject(j, "sunrise", g_engine.weather.sunrise_min);
    cJSON_AddNumberToObject(j, "sunset", g_engine.weather.sunset_min);
    return j;
}

cJSON *app_info_json()
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "model", FW_MODEL);
    cJSON_AddStringToObject(j, "board", "Sonoff 4CH R2 (ESP8285)");
    cJSON_AddNumberToObject(j, "outputs", N_OUTPUTS);
    cJSON_AddNumberToObject(j, "zones", g_cfg.n_zones);
    cJSON_AddStringToObject(j, "fw", FW_VERSION);
    cJSON_AddStringToObject(j, "build", __DATE__);
    cJSON_AddStringToObject(j, "name", g_set.device_name);
    cJSON_AddBoolToObject(j, "provisioned", g_set.provisioned);
    cJSON_AddBoolToObject(j, "rain_input", false);
    cJSON_AddItemToObject(j, "temp_pins", board_temp_pins_json());
    cJSON_AddItemToObject(j, "flow_pins", board_temp_pins_json());
    cJSON_AddNumberToObject(j, "uptime", (double)(micros64() / 1000000ULL));
    cJSON_AddNumberToObject(j, "free_heap", ESP.getFreeHeap());
    cJSON_AddNumberToObject(j, "api", IRR_API_VERSION);
    cJSON *lim = cJSON_AddObjectToObject(j, "limits");
    cJSON_AddNumberToObject(lim, "zones", N_OUTPUTS);
    cJSON_AddNumberToObject(lim, "programs", IRR_MAX_PROGRAMS);
    cJSON_AddNumberToObject(lim, "steps", IRR_MAX_STEPS);
    cJSON_AddNumberToObject(lim, "starts", IRR_MAX_STARTS);
    cJSON_AddNumberToObject(lim, "payload", IRR_API_MAX_PAYLOAD);
    cJSON *caps = cJSON_AddObjectToObject(j, "caps");
    cJSON_AddBoolToObject(caps, "ws", false);
    cJSON_AddBoolToObject(caps, "tokens", true);
    cJSON_AddBoolToObject(caps, "history", true);
    cJSON_AddBoolToObject(caps, "ota_two_step", true);
    cJSON_AddBoolToObject(caps, "flow", true);
    cJSON *ota = cJSON_AddObjectToObject(j, "ota");
    cJSON_AddNumberToObject(ota, "free", ESP.getFreeSketchSpace());
    cJSON_AddNumberToObject(ota, "size", ESP.getSketchSize());
    cJSON_AddBoolToObject(ota, "minimal", false);
    cJSON *n = cJSON_AddObjectToObject(j, "network");
    cJSON_AddBoolToObject(n, "connected", g_net.sta_connected);
    cJSON_AddStringToObject(n, "ssid", g_set.wifi_ssid);
    cJSON_AddStringToObject(n, "ip", g_net.ip);
    cJSON_AddStringToObject(n, "hostname", g_net.hostname);
    cJSON_AddNumberToObject(n, "rssi", g_net.rssi);
    cJSON_AddBoolToObject(n, "ap", g_net.ap_active);
    cJSON_AddStringToObject(n, "ap_ssid", g_net.ap_ssid);
    return j;
}

cJSON *app_settings_view()
{
    cJSON *j = settings_to_json(&g_set, false);
    cJSON *irr = irr_json_config(&g_cfg);
    cJSON_DeleteItemFromObject(irr, "zones");
    cJSON_DeleteItemFromObject(irr, "programs");
    cJSON_AddItemToObject(j, "irrigation", irr);
    return j;
}

/* ------------------------------------------------------------- main loop */

void setup()
{
    board_init();                   /* relays were already forced off in preinit() */
    Serial.begin(115200);
    uint8_t mac[6];
    WiFi.macAddress(mac);
    snprintf(g_device_id, sizeof(g_device_id), "%02x%02x%02x", mac[3], mac[4], mac[5]);
    Serial.printf("\nEvapo %s (%s), id %s, sketch %u B, free OTA space %u B\n", FW_VERSION, FW_MODEL,
                  g_device_id, ESP.getSketchSize(), ESP.getFreeSketchSpace());

    /* No auto-format: on the first boot after a migration from Tasmota, its settings sit in
     * our LittleFS area and are read before the area is formatted. */
    LittleFSConfig fs_cfg;
    fs_cfg.setAutoFormat(false);
    LittleFS.setConfig(fs_cfg);
    bool fs_ok = LittleFS.begin();
    tasmota_import_t tas = {};
    if (!fs_ok) {
        tasmota_import(&tas);
        Serial.println("formatting LittleFS");
        LittleFS.format();
        LittleFS.begin();
    }
    bool first_boot = !LittleFS.exists("/set.json");
    load_all();
    if (first_boot) provision_first_boot(&tas);
    irr_hooks_t hooks = { hook_output, hook_event, nullptr };
    irr_engine_init(&g_engine, &g_cfg, &hooks);
    irr_engine_set_latitude(&g_engine, g_set.loc.lat);
    load_runtime();
    weather_start();
    temp_start();
    flow_start();
    Serial.printf("%u zones, %u programs, provisioned=%d, heap %u\n", g_cfg.n_zones, g_cfg.n_programs,
                  g_set.provisioned, ESP.getFreeHeap());

    net_start();
    web_start();
    mqtt_start();
}

void loop()
{
    static uint32_t last_tick, n;
    static irr_phase_t prev_phase = IRR_PHASE_IDLE;
    uint32_t ms = millis();

    if (ms - last_tick >= 1000) {
        last_tick += 1000;
        if (ms - last_tick > 5000) last_tick = ms;      /* after a long blocking call */
        irr_now_t now;
        app_now(&now);
        irr_sensors_t s = g_engine.sensors;
        s.rain_sensor_wet = irr_ext_rain_active(&g_ext_rain, now.mono_s);
        irr_engine_set_sensors(&g_engine, &s);
        bool was_dormant = g_engine.dormant;
        weather_apply(&now);
        irr_engine_tick(&g_engine, &now);
        if (app_flow_metered()) {
            uint8_t fz;
            float litres;
            float before = g_engine.flow.rate_lpm;
            irr_flow_tick(&g_engine, flow_take(), &now, &fz, &litres);
            if (litres > 0 && now.valid) irr_usage_add(&g_usage, now.day, fz, 0, litres, true);
            if ((int)(before * 10) != (int)(g_engine.flow.rate_lpm * 10)) s_notify = true;
        }
        static int32_t usage_day;
        if (now.valid && now.day != usage_day) {
            if (usage_day && g_usage.dirty) app_save_usage();
            usage_day = now.day;
        }
        bool active = g_engine.phase != IRR_PHASE_IDLE;
        if (g_engine.dormant != was_dormant) {
            s_runtime_dirty = true;
            s_notify = true;
        }
        if (++n % 3600 == 0 || (s_runtime_dirty && !active)) {
            app_save_runtime();
            if (g_usage.dirty) app_save_usage();
        }
        if (active || g_engine.phase != prev_phase) s_notify = true;
        prev_phase = g_engine.phase;
    }

    board_loop();
    net_loop();
    web_loop();
    mqtt_loop();
    weather_loop();
    temp_loop();

    if (s_notify) {
        s_notify = false;
        mqtt_publish_state();
    }
    if (s_restart_at && (int32_t)(millis() - s_restart_at) > 0) {
        board_all_off();
        app_save_runtime();
        if (g_usage.dirty) app_save_usage();
        ESP.restart();
    }
}
