/*
 * HTTP API for the built-in web UI (docs/HTTP_API.md subset, same paths as the ESP32).
 * No WebSocket: the UI polls /api/state (info.caps.ws = false). Integrations use MQTT.
 * OTA upload: multipart POST /api/ota (two-step when the image does not fit, see README).
 */
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>

#include "app.h"
#include "www.h"            /* generated: gzipped web UI (WWW_GZ, WWW_GZ_LEN) */

static ESP8266WebServer s_srv(80);

#define MAX_SESSIONS 4
#define SESSION_S (7UL * 24 * 3600)

struct session_t {
    char sid[33];
    uint32_t expires;       /* uptime seconds */
};
static session_t s_sessions[MAX_SESSIONS];
static int s_login_fail;
static uint32_t s_login_block_until;
static String s_ota_error;
static bool s_ota_ok;

static uint32_t up_s() { return (uint32_t)(micros64() / 1000000ULL); }

/* ---------------------------------------------------------------- helpers */

static void send_json(int code, cJSON *j)
{
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    s_srv.sendHeader("Cache-Control", "no-store");
    s_srv.send(code, "application/json", txt ? txt : "{}");
    cJSON_free(txt);
}

static void send_ok()
{
    s_srv.sendHeader("Cache-Control", "no-store");
    s_srv.send(200, "application/json", "{\"ok\":true}");
}

static void send_err(int code, const char *err, const char *msg)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "error", err);
    cJSON_AddStringToObject(j, "message", msg ? msg : err);
    send_json(code, j);
}

static cJSON *body_json()
{
    if (!s_srv.hasArg("plain")) return nullptr;
    return cJSON_Parse(s_srv.arg("plain").c_str());
}

static const char *session_new()
{
    int slot = 0;
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (s_sessions[i].expires < s_sessions[slot].expires) slot = i;
    }
    random_hex(s_sessions[slot].sid, 32);
    s_sessions[slot].expires = up_s() + SESSION_S;
    return s_sessions[slot].sid;
}

static bool cookie_session()
{
    String c = s_srv.header("Cookie");
    int p = c.indexOf("sid=");
    if (p < 0) return false;
    String sid = c.substring(p + 4, p + 4 + 32);
    uint32_t t = up_s();
    for (auto &s : s_sessions) {
        if (s.expires > t && sid == s.sid) return true;
    }
    return false;
}

static int token_scope(const char *tok)
{
    char h[65];
    sha256_hex(tok, h);
    for (auto &t : g_set.tokens) {
        if (t.name[0] && strcmp(t.hash, h) == 0) return t.scope;
    }
    return -1;
}

static bool auth(int need)
{
    if (!g_set.provisioned || cookie_session()) return true;
    String h = s_srv.header("Authorization");
    int sc = -1;
    if (h.startsWith("Bearer ")) sc = token_scope(h.c_str() + 7);
    else if (s_srv.hasArg("token")) sc = token_scope(s_srv.arg("token").c_str());
    if (sc >= need) return true;
    if (sc >= 0) send_err(403, "forbidden", "token scope too low");
    else send_err(401, "unauthorized", "login required");
    return false;
}

/* "/api/zones/3/run" with prefix "/api/zones/" -> id 3, rest "run" */
static int path_id(const String &uri, const char *prefix, String *rest)
{
    const char *p = uri.c_str() + strlen(prefix);
    char *end;
    long id = strtol(p, &end, 10);
    if (end == p) return -1;
    if (rest) *rest = *end == '/' ? String(end + 1) : String();
    return (int)id;
}

/* Validate and make a config live. */
static bool apply_config(irr_config_t *tmp, bool stop_all)
{
    const char *err = irr_config_validate(tmp, N_OUTPUTS);
    if (err) {
        send_err(400, "invalid", err);
        return false;
    }
    irr_now_t n;
    app_now(&n);
    if (stop_all) irr_engine_stop_all(&g_engine, &n);
    g_cfg = *tmp;
    if (stop_all) irr_engine_config_changed(&g_engine);
    app_save_config();
    app_notify();
    return true;
}

#define s_tmp g_scratch

/* ---------------------------------------------------------------- handlers */

static void h_login()
{
    if (up_s() < s_login_block_until) return send_err(429, "rate_limited", "too many attempts, wait a minute");
    cJSON *j = body_json();
    const cJSON *pw = cJSON_GetObjectItem(j, "password");
    bool ok = cJSON_IsString(pw) && settings_check_password(&g_set, pw->valuestring);
    cJSON_Delete(j);
    if (!ok) {
        if (++s_login_fail >= 5) {
            s_login_block_until = up_s() + 60;
            s_login_fail = 0;
        }
        return send_err(401, "bad_password", "wrong password");
    }
    s_login_fail = 0;
    char cookie[100];
    snprintf(cookie, sizeof(cookie), "sid=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=%lu", session_new(),
             (unsigned long)SESSION_S);
    s_srv.sendHeader("Set-Cookie", cookie);
    send_ok();
}

static void h_logout()
{
    String c = s_srv.header("Cookie");
    int p = c.indexOf("sid=");
    if (p >= 0) {
        String sid = c.substring(p + 4, p + 4 + 32);
        for (auto &s : s_sessions) {
            if (sid == s.sid) s.expires = 0;
        }
    }
    s_srv.sendHeader("Set-Cookie", "sid=; Path=/; Max-Age=0");
    send_ok();
}

static void h_mode()
{
    if (!auth(SCOPE_CONTROL)) return;
    cJSON *j = body_json();
    const cJSON *m = cJSON_GetObjectItem(j, "mode");
    if (!cJSON_IsString(m) || (strcmp(m->valuestring, "auto") && strcmp(m->valuestring, "off"))) {
        cJSON_Delete(j);
        return send_err(400, "bad_request", "mode must be auto or off");
    }
    irr_now_t n;
    app_now(&n);
    irr_engine_set_mode(&g_engine, strcmp(m->valuestring, "off") == 0 ? IRR_MODE_OFF : IRR_MODE_AUTO, &n);
    cJSON_Delete(j);
    app_save_runtime();
    app_notify();
    send_ok();
}

static void h_rain_delay()
{
    if (!auth(SCOPE_CONTROL)) return;
    cJSON *j = body_json();
    const cJSON *d = cJSON_GetObjectItem(j, "days");
    int days = cJSON_IsNumber(d) ? d->valueint : -1;
    cJSON_Delete(j);
    if (days < 0 || days > 30) return send_err(400, "bad_request", "days must be 0..30");
    irr_now_t n;
    app_now(&n);
    if (days && !n.valid) return send_err(409, "no_time", "clock not set yet");
    irr_engine_set_rain_delay(&g_engine, (uint8_t)days, &n);
    app_save_runtime();
    app_notify();
    send_ok();
}

/* POST /api/budget {"pct": 10..200}: control scope, so a client can use the slider. */
static void h_budget()
{
    if (!auth(SCOPE_CONTROL)) return;
    cJSON *j = body_json();
    const cJSON *p = cJSON_GetObjectItem(j, "pct");
    int pct = cJSON_IsNumber(p) ? (int)(p->valuedouble + 0.5) : -1;
    cJSON_Delete(j);
    if (pct < 10 || pct > 200) return send_err(400, "bad_request", "pct must be 10..200");
    g_cfg.budget_pct = (uint8_t)pct;
    app_save_config();
    app_notify();
    send_ok();
}

static void h_zones(HTTPMethod m)
{
    if (m == HTTP_GET) {
        if (!auth(SCOPE_READ)) return;
        cJSON *arr = cJSON_CreateArray();
        for (uint8_t i = 0; i < g_cfg.n_zones; i++) cJSON_AddItemToArray(arr, irr_json_zone(&g_cfg.zones[i]));
        return send_json(200, arr);
    }
    if (!auth(SCOPE_ADMIN)) return;
    cJSON *j = body_json();
    if (!cJSON_IsArray(j) || cJSON_GetArraySize(j) < 1 || cJSON_GetArraySize(j) > N_OUTPUTS) {
        cJSON_Delete(j);
        return send_err(400, "bad_request", "array of 1..4 zones expected");
    }
    s_tmp = g_cfg;
    cJSON *wrap = cJSON_CreateObject();
    cJSON_AddItemToObject(wrap, "zones", j);
    const char *err = irr_json_parse_config(wrap, &s_tmp);
    cJSON_Delete(wrap);
    if (err) return send_err(400, "invalid", err);
    for (uint8_t i = 0; i < s_tmp.n_zones; i++) s_tmp.zones[i].id = i + 1;
    if (apply_config(&s_tmp, true)) h_zones(HTTP_GET);
}

static void h_zone_item(HTTPMethod m, const String &uri)
{
    String rest;
    int id = path_id(uri, "/api/zones/", &rest);
    if (id <= 0) return send_err(404, "not_found", "zone");
    irr_now_t n;
    if (m == HTTP_POST && (rest == "run" || rest == "stop")) {
        if (!auth(SCOPE_CONTROL)) return;
        uint32_t secs = (uint32_t)g_set.manual_default_min * 60;
        cJSON *j = body_json();
        const cJSON *d = cJSON_GetObjectItem(j, "duration");
        if (cJSON_IsNumber(d) && d->valuedouble > 0) secs = (uint32_t)d->valuedouble;
        cJSON_Delete(j);
        app_now(&n);
        int rc = 0;
        if (rest == "run") rc = irr_engine_run_zone(&g_engine, (uint8_t)id, secs, IRR_SRC_MANUAL, &n);
        else irr_engine_stop_zone(&g_engine, (uint8_t)id, &n);
        app_notify();
        return rc ? send_err(404, "not_found", "zone") : send_ok();
    }
    if (m == HTTP_PUT && !rest.length()) {
        if (!auth(SCOPE_ADMIN)) return;
        s_tmp = g_cfg;
        irr_zone_t *z = irr_find_zone_mut(&s_tmp, (uint8_t)id);
        if (!z) return send_err(404, "not_found", "zone");
        cJSON *j = body_json();
        uint8_t old_out = z->output;
        const char *err = j ? irr_json_parse_zone(j, z) : "bad json";
        cJSON_Delete(j);
        z->id = (uint8_t)id;
        if (err) return send_err(400, "invalid", err);
        if (apply_config(&s_tmp, z->output != old_out)) send_json(200, irr_json_zone(irr_find_zone(&g_cfg, (uint8_t)id)));
        return;
    }
    send_err(405, "method", nullptr);
}

static void h_programs(HTTPMethod m)
{
    if (m == HTTP_GET) {
        if (!auth(SCOPE_READ)) return;
        cJSON *arr = cJSON_CreateArray();
        for (uint8_t i = 0; i < g_cfg.n_programs; i++) cJSON_AddItemToArray(arr, irr_json_program(&g_cfg.programs[i]));
        return send_json(200, arr);
    }
    if (!auth(SCOPE_ADMIN)) return;
    s_tmp = g_cfg;
    if (s_tmp.n_programs >= IRR_MAX_PROGRAMS) return send_err(409, "full", "program limit reached");
    uint8_t id = 1;
    while (irr_find_program(&s_tmp, id)) id++;
    irr_program_t *p = &s_tmp.programs[s_tmp.n_programs];
    irr_program_defaults(p, id);
    cJSON *j = body_json();
    const char *err = j ? irr_json_parse_program(j, p) : nullptr;
    cJSON_Delete(j);
    p->id = id;
    if (err) return send_err(400, "invalid", err);
    s_tmp.n_programs++;
    if (apply_config(&s_tmp, false)) send_json(201, irr_json_program(irr_find_program(&g_cfg, id)));
}

static cJSON *preview_json(const irr_program_t *p)
{
    static irr_slot_t slots[IRR_MAX_SLOTS];
    irr_now_t n;
    app_now(&n);
    uint16_t factor = 100;
    uint16_t cnt = irr_plan_program(&g_cfg, p, &g_engine.weather, g_engine.deficit, n.valid ? n.month : 0, true,
                                    slots, IRR_MAX_SLOTS, &factor);
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "factor", factor);
    irr_skip_t sk = irr_check_skip(&g_cfg.skip, &g_engine.weather, &g_engine.sensors);
    if (!sk && g_engine.dormant) sk = IRR_SKIP_DORMANT;
    if (sk) cJSON_AddStringToObject(j, "skip", irr_skip_name(sk));
    else cJSON_AddNullToObject(j, "skip");
    cJSON *arr = cJSON_AddArrayToObject(j, "slots");
    uint32_t total = 0, water = 0;
    for (uint16_t i = 0; i < cnt; i++) {
        cJSON *s = cJSON_CreateObject();
        cJSON_AddNumberToObject(s, "zone", slots[i].zone);
        cJSON_AddNumberToObject(s, "seconds", slots[i].seconds);
        cJSON_AddItemToArray(arr, s);
        total += slots[i].seconds;
        if (slots[i].zone) water += slots[i].seconds;
    }
    cJSON_AddNumberToObject(j, "total", total);
    cJSON_AddNumberToObject(j, "watering", water);
    return j;
}

static void h_program_item(HTTPMethod m, const String &uri)
{
    String rest;
    int id = path_id(uri, "/api/programs/", &rest);
    if (id <= 0) return send_err(404, "not_found", "program");
    if (m == HTTP_GET) {
        if (!auth(SCOPE_READ)) return;
        const irr_program_t *p = irr_find_program(&g_cfg, (uint8_t)id);
        if (!p) return send_err(404, "not_found", "program");
        return send_json(200, rest == "preview" ? preview_json(p) : irr_json_program(p));
    }
    if (m == HTTP_POST && (rest == "run" || rest == "stop")) {
        if (!auth(SCOPE_CONTROL)) return;
        irr_now_t n;
        app_now(&n);
        if (rest == "stop") {
            irr_engine_stop_all(&g_engine, &n);
            app_notify();
            return send_ok();
        }
        bool adjust = true;
        cJSON *j = body_json();
        const cJSON *a = cJSON_GetObjectItem(j, "adjust");
        if (cJSON_IsBool(a)) adjust = cJSON_IsTrue(a);
        cJSON_Delete(j);
        int rc = irr_engine_run_program(&g_engine, (uint8_t)id, IRR_SRC_MANUAL, adjust, &n);
        app_notify();
        if (rc < 0) return send_err(404, "not_found", "program or queue full");
        cJSON *out = cJSON_CreateObject();
        cJSON_AddBoolToObject(out, "ok", true);
        cJSON_AddBoolToObject(out, "started", rc == 0);
        return send_json(200, out);
    }
    if (m == HTTP_PUT || m == HTTP_DELETE) {
        if (!auth(SCOPE_ADMIN)) return;
        s_tmp = g_cfg;
        int idx = -1;
        for (uint8_t i = 0; i < s_tmp.n_programs; i++) {
            if (s_tmp.programs[i].id == id) idx = i;
        }
        if (idx < 0) return send_err(404, "not_found", "program");
        if (m == HTTP_DELETE) {
            memmove(&s_tmp.programs[idx], &s_tmp.programs[idx + 1], (s_tmp.n_programs - idx - 1) * sizeof(irr_program_t));
            s_tmp.n_programs--;
            if (apply_config(&s_tmp, false)) send_ok();
            return;
        }
        cJSON *j = body_json();
        if (!j) return send_err(400, "bad_json", nullptr);
        const char *err = irr_json_parse_program(j, &s_tmp.programs[idx]);
        cJSON_Delete(j);
        s_tmp.programs[idx].id = (uint8_t)id;
        if (err) return send_err(400, "invalid", err);
        if (apply_config(&s_tmp, false)) send_json(200, irr_json_program(irr_find_program(&g_cfg, (uint8_t)id)));
        return;
    }
    send_err(405, "method", nullptr);
}

static void h_settings_put()
{
    if (!auth(SCOPE_ADMIN)) return;
    cJSON *j = body_json();
    if (!cJSON_IsObject(j)) {
        cJSON_Delete(j);
        return send_err(400, "bad_json", nullptr);
    }
    static const char *const LOCKED[] = { "provisioned", "admin_salt", "admin_hash", "tokens" };
    for (const char *k : LOCKED) cJSON_DeleteItemFromObject(j, k);
    const cJSON *mp = cJSON_GetObjectItem(j, "mqtt_pass");
    if (cJSON_IsString(mp) && !mp->valuestring[0]) cJSON_DeleteItemFromObject(j, "mqtt_pass");
    cJSON *irr = cJSON_GetObjectItem(j, "irrigation");
    if (irr) {
        cJSON_DeleteItemFromObject(irr, "zones");
        cJSON_DeleteItemFromObject(irr, "programs");
        s_tmp = g_cfg;
        const char *err = irr_json_parse_config(irr, &s_tmp);
        if (err) {
            cJSON_Delete(j);
            return send_err(400, "invalid", err);
        }
        bool master_changed = memcmp(&s_tmp.master, &g_cfg.master, sizeof(s_tmp.master)) != 0;
        if (!apply_config(&s_tmp, master_changed)) {
            cJSON_Delete(j);
            return;
        }
    }
    char old_uri[96];
    bool old_mqtt = g_set.mqtt_enabled;
    strcpy(old_uri, g_set.mqtt_uri);
    const cJSON *ssid = cJSON_GetObjectItem(j, "wifi_ssid");
    const cJSON *wpass = cJSON_GetObjectItem(j, "wifi_pass");
    bool wifi_changed = cJSON_IsString(ssid) && ssid->valuestring[0] &&
                        (strcmp(ssid->valuestring, g_set.wifi_ssid) != 0 || (cJSON_IsString(wpass) && wpass->valuestring[0]));
    String new_ssid = wifi_changed ? ssid->valuestring : "";
    String new_pass = wifi_changed && cJSON_IsString(wpass) ? wpass->valuestring : "";
    cJSON_DeleteItemFromObject(j, "wifi_ssid");
    cJSON_DeleteItemFromObject(j, "wifi_pass");
    settings_from_json(j, &g_set);
    app_save_settings();
    bool mqtt_changed = old_mqtt != g_set.mqtt_enabled || strcmp(old_uri, g_set.mqtt_uri) != 0 ||
                        cJSON_GetObjectItem(j, "mqtt_user") || cJSON_GetObjectItem(j, "mqtt_pass") ||
                        cJSON_GetObjectItem(j, "mqtt_base");
    bool loc_changed = cJSON_GetObjectItem(j, "lat") || cJSON_GetObjectItem(j, "lon");
    if (cJSON_GetObjectItem(j, "flow_pin")) flow_start();
    if (cJSON_GetObjectItem(j, "temp_pin") || cJSON_GetObjectItem(j, "temp_offset")) {
        temp_start();
        mqtt_changed = true;        /* reconnect: re-publishes the HA discovery for the sensor */
    }
    cJSON_Delete(j);
    if (mqtt_changed) mqtt_restart();
    if (loc_changed) weather_refresh_now();
    cJSON *out = app_settings_view();
    if (wifi_changed) {
        net_set_wifi(new_ssid.c_str(), new_pass.c_str());
        app_save_settings();
        cJSON_AddBoolToObject(out, "restarting", true);
        app_restart_soon(1500);
    }
    send_json(200, out);
}

/* First-time setup: Wi-Fi, admin password, location, zones. Only while unprovisioned. */
static void h_setup()
{
    if (g_set.provisioned) return send_err(409, "provisioned", "already set up; factory reset to run setup again");
    cJSON *j = body_json();
    const cJSON *pw = cJSON_GetObjectItem(j, "admin_password");
    const cJSON *ssid = cJSON_GetObjectItem(j, "wifi_ssid");
    const cJSON *wpass = cJSON_GetObjectItem(j, "wifi_pass");
    if (!cJSON_IsString(pw) || strlen(pw->valuestring) < 8 || !cJSON_IsString(ssid) || !ssid->valuestring[0]) {
        cJSON_Delete(j);
        return send_err(400, "invalid", "Wi-Fi network and an admin password of at least 8 characters are required");
    }
    s_tmp = g_cfg;
    const cJSON *zones = cJSON_GetObjectItem(j, "zones");
    if (cJSON_IsArray(zones)) {
        cJSON *wrap = cJSON_CreateObject();
        cJSON_AddItemReferenceToObject(wrap, "zones", (cJSON *)zones);
        const char *err = irr_json_parse_config(wrap, &s_tmp);
        cJSON_Delete(wrap);
        if (!err) err = irr_config_validate(&s_tmp, N_OUTPUTS);
        if (err) {
            cJSON_Delete(j);
            return send_err(400, "invalid", err);
        }
    }
    g_cfg = s_tmp;
    irr_engine_config_changed(&g_engine);
    String sid = ssid->valuestring, spw = cJSON_IsString(wpass) ? wpass->valuestring : "";
    cJSON_DeleteItemFromObject(j, "wifi_ssid");
    cJSON_DeleteItemFromObject(j, "wifi_pass");
    settings_from_json(j, &g_set);
    settings_set_password(&g_set, pw->valuestring);
    g_set.provisioned = true;
    cJSON_Delete(j);
    net_set_wifi(sid.c_str(), spw.c_str());
    app_save_settings();
    app_save_config();
    s_srv.send(200, "application/json", "{\"ok\":true,\"restarting\":true}");
    app_restart_soon(1500);
}

static void h_password()
{
    if (!auth(SCOPE_ADMIN)) return;
    cJSON *j = body_json();
    const cJSON *pw = cJSON_GetObjectItem(j, "password");
    if (!cJSON_IsString(pw) || strlen(pw->valuestring) < 8) {
        cJSON_Delete(j);
        return send_err(400, "invalid", "at least 8 characters");
    }
    settings_set_password(&g_set, pw->valuestring);
    cJSON_Delete(j);
    app_save_settings();
    memset(s_sessions, 0, sizeof(s_sessions));
    send_ok();
}

static void h_tokens(HTTPMethod m, const String &uri)
{
    if (!auth(SCOPE_ADMIN)) return;
    if (m == HTTP_GET) {
        cJSON *s = settings_to_json(&g_set, false);
        cJSON *t = cJSON_DetachItemFromObject(s, "tokens");
        cJSON_Delete(s);
        return send_json(200, t);
    }
    if (m == HTTP_DELETE) {
        int id = path_id(uri, "/api/tokens/", nullptr);
        if (id < 0 || id >= MAX_TOKENS) return send_err(404, "not_found", "token");
        memset(&g_set.tokens[id], 0, sizeof(api_token_t));
        app_save_settings();
        return send_ok();
    }
    cJSON *j = body_json();
    const cJSON *name = cJSON_GetObjectItem(j, "name");
    const cJSON *scope = cJSON_GetObjectItem(j, "scope");
    int sc = cJSON_IsNumber(scope) ? scope->valueint : SCOPE_CONTROL;
    if (!cJSON_IsString(name) || !name->valuestring[0] || sc < 0 || sc > SCOPE_ADMIN) {
        cJSON_Delete(j);
        return send_err(400, "invalid", "name and scope 0..2 required");
    }
    int slot = -1;
    for (int i = 0; i < MAX_TOKENS; i++) {
        if (!g_set.tokens[i].name[0]) { slot = i; break; }
    }
    if (slot < 0) {
        cJSON_Delete(j);
        return send_err(409, "full", "token limit reached");
    }
    char tok[33];
    random_hex(tok, 32);
    snprintf(g_set.tokens[slot].name, sizeof(g_set.tokens[slot].name), "%s", name->valuestring);
    sha256_hex(tok, g_set.tokens[slot].hash);
    g_set.tokens[slot].scope = (uint8_t)sc;
    cJSON_Delete(j);
    app_save_settings();
    cJSON *out = cJSON_CreateObject();
    cJSON_AddNumberToObject(out, "id", slot);
    cJSON_AddStringToObject(out, "token", tok);
    send_json(201, out);
}

static void h_restore()
{
    if (!auth(SCOPE_ADMIN)) return;
    cJSON *j = body_json();
    s_tmp = g_cfg;
    /* backup envelope (docs/SHARED_BACKEND.md 5.6) or a bare config; location stays as set on this unit */
    const char *err = j ? irr_backup_parse(j, "evapo", &s_tmp, NULL) : "bad json";
    cJSON_Delete(j);
    if (err) return send_err(400, "invalid", err);
    if (apply_config(&s_tmp, true)) send_ok();
}

/* ------------------------------------------------------------------- OTA */

static void ota_upload()
{
    HTTPUpload &u = s_srv.upload();
    if (u.status == UPLOAD_FILE_START) {
        s_ota_error = "";
        s_ota_ok = false;
        if (g_set.provisioned && !cookie_session()) {
            s_ota_error = "login required";
            return;
        }
        if (g_engine.phase != IRR_PHASE_IDLE) {
            s_ota_error = "irrigation running; stop it first";
            return;
        }
        board_all_off();
        uint32_t space = ESP.getFreeSketchSpace() & ~0xFFFu;
        size_t total = s_srv.header("Content-Length").toInt();
        if (total && total > space + 1024) {
            char msg[160];
            snprintf(msg, sizeof(msg),
                     "Image too large for one step (%u KB free). Upload evapo-minimal.bin.gz first, then this image.",
                     space / 1024);
            s_ota_error = msg;
            return;
        }
        if (!Update.begin(space)) s_ota_error = Update.getErrorString();
    } else if (u.status == UPLOAD_FILE_WRITE) {
        if (s_ota_error.length()) return;
        if (Update.write(u.buf, u.currentSize) != u.currentSize) s_ota_error = Update.getErrorString();
    } else if (u.status == UPLOAD_FILE_END) {
        if (s_ota_error.length()) return;
        if (Update.end(true)) s_ota_ok = true;
        else s_ota_error = Update.getErrorString();
    } else if (u.status == UPLOAD_FILE_ABORTED) {
        Update.end(false);
        s_ota_error = "upload aborted";
    }
}

static void h_ota_done()
{
    if (!s_ota_ok) return send_err(400, "ota", s_ota_error.length() ? s_ota_error.c_str() : "no file");
    send_ok();
    app_restart_soon(800);
}

/* ---------------------------------------------------------------- routing */

static const char WEB_MANIFEST[] PROGMEM =
    "{\"name\":\"Evapo\",\"short_name\":\"Evapo\",\"start_url\":\"/\",\"display\":\"standalone\","
    "\"background_color\":\"#f3f5f4\",\"theme_color\":\"#0f766e\","
    "\"icons\":[{\"src\":\"/apple-touch-icon.png\",\"sizes\":\"180x180\",\"type\":\"image/png\"}]}";

static void h_static()
{
    String uri = s_srv.uri();
    if (g_net.ap_active && (uri.indexOf("generate_204") >= 0 || uri.indexOf("hotspot-detect") >= 0 ||
                            uri.indexOf("connecttest") >= 0 || uri.indexOf("ncsi.txt") >= 0)) {
        s_srv.sendHeader("Location", "http://192.168.4.1/");
        s_srv.send(302, "text/plain", "");
        return;
    }
    /* Home screen app: icon (iOS also probes the -precomposed name) and manifest. */
    if (ICON_PNG_LEN > 1 && (uri == "/apple-touch-icon.png" || uri == "/apple-touch-icon-precomposed.png" || uri == "/favicon.ico")) {
        s_srv.sendHeader("Cache-Control", "max-age=604800");
        s_srv.send_P(200, "image/png", (PGM_P)ICON_PNG, ICON_PNG_LEN);
        return;
    }
    if (uri == "/manifest.json") {
        s_srv.send_P(200, "application/manifest+json", WEB_MANIFEST);
        return;
    }
    s_srv.sendHeader("Content-Encoding", "gzip");
    s_srv.sendHeader("Cache-Control", "no-cache");
    s_srv.send_P(200, "text/html", (PGM_P)WWW_GZ, WWW_GZ_LEN);
}

static void dispatch()
{
    const String &uri = s_srv.uri();
    HTTPMethod m = s_srv.method();
    if (!uri.startsWith("/api/")) {
        if (m == HTTP_GET) return h_static();
        return send_err(404, "not_found", uri.c_str());
    }
    const char *p = uri.c_str() + 5;

    if (!strcmp(p, "info") && m == HTTP_GET) return send_json(200, app_info_json());
    if (!strcmp(p, "login") && m == HTTP_POST) return h_login();
    if (!strcmp(p, "logout") && m == HTTP_POST) return h_logout();
    if (!strcmp(p, "setup") && m == HTTP_POST) return h_setup();
    if (!strcmp(p, "state") && m == HTTP_GET) { if (auth(SCOPE_READ)) send_json(200, app_state_json()); return; }
    if (!strcmp(p, "weather") && m == HTTP_GET) { if (auth(SCOPE_READ)) send_json(200, app_weather_json()); return; }
    if (!strcmp(p, "weather/refresh") && m == HTTP_POST) { if (auth(SCOPE_CONTROL)) { weather_refresh_now(); send_ok(); } return; }
    if (!strcmp(p, "stop") && m == HTTP_POST) {
        if (!auth(SCOPE_CONTROL)) return;
        irr_now_t n;
        app_now(&n);
        irr_engine_stop_all(&g_engine, &n);
        app_notify();
        return send_ok();
    }
    if (!strcmp(p, "mode") && m == HTTP_POST) return h_mode();
    if (!strcmp(p, "rain-delay") && m == HTTP_POST) return h_rain_delay();
    if (!strcmp(p, "budget") && m == HTTP_POST) return h_budget();
    if (!strcmp(p, "alerts/clear") && m == HTTP_POST) {
        if (!auth(SCOPE_CONTROL)) return;
        irr_flow_clear(&g_engine);
        app_save_runtime();
        app_notify();
        return send_ok();
    }
    if (!strcmp(p, "usage") && m == HTTP_GET) { if (auth(SCOPE_READ)) send_json(200, app_usage_json()); return; }
    if (!strcmp(p, "zones")) return h_zones(m);
    if (!strncmp(p, "zones/", 6)) return h_zone_item(m, uri);
    if (!strcmp(p, "programs")) return h_programs(m);
    if (!strncmp(p, "programs/", 9)) return h_program_item(m, uri);
    if (!strcmp(p, "history") && m == HTTP_GET) {
        if (!auth(SCOPE_READ)) return;
        uint32_t from = s_srv.arg("from").toInt(), to = s_srv.arg("to").toInt();
        int limit = s_srv.hasArg("limit") ? s_srv.arg("limit").toInt() : 100;
        return send_json(200, history_json(from, to, limit));
    }
    if (!strcmp(p, "settings")) {
        if (m == HTTP_GET) { if (auth(SCOPE_ADMIN)) send_json(200, app_settings_view()); return; }
        if (m == HTTP_PUT) return h_settings_put();
    }
    if (!strcmp(p, "wifi/scan") && m == HTTP_GET) { if (auth(SCOPE_ADMIN)) send_json(200, net_scan_json()); return; }
    if (!strcmp(p, "password") && m == HTTP_POST) return h_password();
    if (!strncmp(p, "tokens", 6)) return h_tokens(m, uri);
    if (!strcmp(p, "backup") && m == HTTP_GET) {
        if (!auth(SCOPE_ADMIN)) return;
        s_srv.sendHeader("Content-Disposition", "attachment; filename=evapo-backup.json");
        irr_backup_meta_t bm = {};
        bm.product = "evapo";
        bm.model = FW_MODEL;
        bm.fw = FW_VERSION;
        bm.name = g_set.device_name;
        bm.reason = "file";
        bm.created = (uint32_t)app_utc();
        return send_json(200, irr_backup_build(&g_cfg, NULL, g_set.manual_default_min, &bm));
    }
    if (!strcmp(p, "restore") && m == HTTP_POST) return h_restore();
    if (!strcmp(p, "reboot") && m == HTTP_POST) {
        if (!auth(SCOPE_ADMIN)) return;
        send_ok();
        return app_restart_soon(500);
    }
    send_err(404, "not_found", uri.c_str());
}

void web_start()
{
    s_srv.collectHeaders("Cookie", "Authorization", "Content-Length");
    s_srv.on("/api/ota", HTTP_POST, h_ota_done, ota_upload);
    s_srv.onNotFound(dispatch);
    s_srv.begin();
}

void web_loop()
{
    s_srv.handleClient();
}
