/*
 * HTTP API (docs/HTTP_API.md), WebSocket push, embedded web UI, OTA upload.
 */
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "irr/json.h"

static const char *TAG = "http";
static httpd_handle_t s_srv;

extern const uint8_t www_start[] asm("_binary_index_html_gz_start");
extern const uint8_t www_end[] asm("_binary_index_html_gz_end");
extern const uint8_t icon_start[] asm("_binary_apple_touch_icon_png_start");
extern const uint8_t icon_end[] asm("_binary_apple_touch_icon_png_end");

/* Home screen app (Add to Home Screen): web manifest. The icon is embedded from webui/assets. */
static const char WEB_MANIFEST[] =
    "{\"name\":\"Evapo\",\"short_name\":\"Evapo\",\"start_url\":\"/\",\"display\":\"standalone\","
    "\"background_color\":\"#f3f5f4\",\"theme_color\":\"#0f766e\","
    "\"icons\":[{\"src\":\"/apple-touch-icon.png\",\"sizes\":\"180x180\",\"type\":\"image/png\"}]}";

/* ------------------------------------------------------------- helpers */

#define MAX_BODY (24 * 1024)
#define MAX_SESSIONS 6
#define SESSION_S (7 * 24 * 3600)

#define INSTALLER_S (30 * 60)

typedef struct {
    char sid[33];
    int64_t expires;
    int64_t inst_until;     /* installer mode unlocked until (mono s) */
} session_t;
static session_t s_sessions[MAX_SESSIONS];
static int s_login_fail;
static int64_t s_login_block_until;
static int s_pin_fail;
static int64_t s_pin_block_until;

static int64_t mono(void) { return esp_timer_get_time() / 1000000; }

static char *read_body(httpd_req_t *r)
{
    if (r->content_len > MAX_BODY) {
        return NULL;
    }
    char *buf = malloc(r->content_len + 1);
    if (!buf) return NULL;
    size_t got = 0;
    while (got < r->content_len) {
        int n = httpd_req_recv(r, buf + got, r->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) { free(buf); return NULL; }
        got += n;
    }
    buf[got] = 0;
    return buf;
}

static cJSON *read_json(httpd_req_t *r)
{
    char *b = read_body(r);
    if (!b) return NULL;
    cJSON *j = cJSON_Parse(b);
    free(b);
    return j;
}

static esp_err_t send_json(httpd_req_t *r, const char *status, cJSON *j)
{
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    httpd_resp_set_status(r, status);
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    esp_err_t e = httpd_resp_sendstr(r, txt ? txt : "{}");
    cJSON_free(txt);
    return e;
}

static esp_err_t send_ok(httpd_req_t *r)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "ok", true);
    return send_json(r, "200 OK", j);
}

static esp_err_t send_err(httpd_req_t *r, const char *status, const char *code, const char *msg)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "error", code);
    cJSON_AddStringToObject(j, "message", msg ? msg : code);
    return send_json(r, status, j);
}

static const char *session_new(void)
{
    int slot = 0;
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (s_sessions[i].expires < s_sessions[slot].expires) slot = i;
    }
    random_hex(s_sessions[slot].sid, 32);
    s_sessions[slot].expires = mono() + SESSION_S;
    s_sessions[slot].inst_until = 0;
    return s_sessions[slot].sid;
}

static session_t *find_session(httpd_req_t *r)
{
    char sid[40];
    size_t len = sizeof(sid);
    if (httpd_req_get_cookie_val(r, "sid", sid, &len) != ESP_OK) {
        return NULL;
    }
    int64_t t = mono();
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (s_sessions[i].expires > t && strcmp(s_sessions[i].sid, sid) == 0) {
            return &s_sessions[i];
        }
    }
    return NULL;
}

static bool cookie_session(httpd_req_t *r) { return find_session(r) != NULL; }

static int token_scope(const char *tok)
{
    char h[65];
    sha256_hex(tok, h);
    for (int i = 0; i < MAX_TOKENS; i++) {
        if (g_set.tokens[i].name[0] && strcmp(g_set.tokens[i].hash, h) == 0) {
            return g_set.tokens[i].scope;
        }
    }
    return -1;
}

/* Returns true when allowed; otherwise sends 401/403. */
static bool auth(httpd_req_t *r, scope_t need)
{
    if (!g_set.provisioned) {
        return true;                /* setup mode: open on the AP */
    }
    if (cookie_session(r)) {
        return true;                /* admin session */
    }
    char hdr[96];
    if (httpd_req_get_hdr_value_str(r, "Authorization", hdr, sizeof(hdr)) == ESP_OK &&
        strncmp(hdr, "Bearer ", 7) == 0) {
        int sc = token_scope(hdr + 7);
        if (sc >= (int)need) return true;
        if (sc >= 0) { send_err(r, "403 Forbidden", "forbidden", "token scope too low"); return false; }
    }
    send_err(r, "401 Unauthorized", "unauthorized", "login required");
    return false;
}

/* Installer mode. Without an installer PIN everything is open to the admin, as before.
 * With a PIN, the admin session must be unlocked (POST /api/installer/unlock) for the
 * wiring test and advanced setup. Admin-scope tokens (integrations) count as installer. */
static bool installer_ok(httpd_req_t *r)
{
    if (!g_set.provisioned || !g_set.inst_hash[0]) return true;
    session_t *s = find_session(r);
    if (s) return s->inst_until > mono();
    char hdr[96];
    return httpd_req_get_hdr_value_str(r, "Authorization", hdr, sizeof(hdr)) == ESP_OK &&
           strncmp(hdr, "Bearer ", 7) == 0 && token_scope(hdr + 7) >= SCOPE_ADMIN;
}

static bool auth_installer(httpd_req_t *r)
{
    if (!auth(r, SCOPE_ADMIN)) return false;
    if (installer_ok(r)) return true;
    send_err(r, "403 Forbidden", "installer_required", "installer PIN required");
    return false;
}

/* "/api/zones/3/run" with prefix "/api/zones/" -> id=3, rest="run" */
static int path_id(httpd_req_t *r, const char *prefix, char *rest, size_t rest_n)
{
    const char *p = r->uri + strlen(prefix);
    char *end;
    long id = strtol(p, &end, 10);
    if (end == p) return -1;
    if (rest) {
        rest[0] = 0;
        if (*end == '/') snprintf(rest, rest_n, "%s", end + 1);
        char *q = strchr(rest, '?');
        if (q) *q = 0;
    }
    return (int)id;
}

static void now_get(irr_now_t *n) { app_now(n); }

/* ------------------------------------------------------------- handlers */

static esp_err_t h_info(httpd_req_t *r)
{
    app_lock();
    cJSON *j = app_info_json();
    app_unlock();
    return send_json(r, "200 OK", j);
}

static esp_err_t h_login(httpd_req_t *r)
{
    if (mono() < s_login_block_until) {
        return send_err(r, "429 Too Many Requests", "rate_limited", "too many attempts, wait a minute");
    }
    cJSON *j = read_json(r);
    const cJSON *pw = cJSON_GetObjectItem(j, "password");
    bool ok = cJSON_IsString(pw) && settings_check_password(&g_set, pw->valuestring);
    cJSON_Delete(j);
    if (!ok) {
        if (++s_login_fail >= 5) { s_login_block_until = mono() + 60; s_login_fail = 0; }
        return send_err(r, "401 Unauthorized", "bad_password", "wrong password");
    }
    s_login_fail = 0;
    char cookie[96];
    snprintf(cookie, sizeof(cookie), "sid=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=%d", session_new(), SESSION_S);
    httpd_resp_set_hdr(r, "Set-Cookie", cookie);
    return send_ok(r);
}

static esp_err_t h_logout(httpd_req_t *r)
{
    char sid[40];
    size_t len = sizeof(sid);
    if (httpd_req_get_cookie_val(r, "sid", sid, &len) == ESP_OK) {
        for (int i = 0; i < MAX_SESSIONS; i++) {
            if (strcmp(s_sessions[i].sid, sid) == 0) s_sessions[i].expires = 0;
        }
    }
    httpd_resp_set_hdr(r, "Set-Cookie", "sid=; Path=/; Max-Age=0");
    return send_ok(r);
}

static esp_err_t h_state(httpd_req_t *r)
{
    if (!auth(r, SCOPE_READ)) return ESP_OK;
    app_lock();
    cJSON *j = app_state_json();
    app_unlock();
    return send_json(r, "200 OK", j);
}

static esp_err_t h_stop(httpd_req_t *r)
{
    if (!auth(r, SCOPE_CONTROL)) return ESP_OK;
    irr_now_t n;
    app_lock();
    now_get(&n);
    irr_engine_stop_all(&g_engine, &n);
    app_unlock();
    app_notify();
    return send_ok(r);
}

static esp_err_t h_mode(httpd_req_t *r)
{
    if (!auth(r, SCOPE_CONTROL)) return ESP_OK;
    cJSON *j = read_json(r);
    const cJSON *m = cJSON_GetObjectItem(j, "mode");
    if (!cJSON_IsString(m) || (strcmp(m->valuestring, "auto") && strcmp(m->valuestring, "off"))) {
        cJSON_Delete(j);
        return send_err(r, "400 Bad Request", "bad_request", "mode must be auto or off");
    }
    irr_now_t n;
    app_lock();
    now_get(&n);
    irr_engine_set_mode(&g_engine, strcmp(m->valuestring, "off") == 0 ? IRR_MODE_OFF : IRR_MODE_AUTO, &n);
    app_save_runtime();
    app_unlock();
    cJSON_Delete(j);
    app_notify();
    return send_ok(r);
}

static esp_err_t h_rain_delay(httpd_req_t *r)
{
    if (!auth(r, SCOPE_CONTROL)) return ESP_OK;
    cJSON *j = read_json(r);
    const cJSON *d = cJSON_GetObjectItem(j, "days");
    if (!cJSON_IsNumber(d) || d->valueint < 0 || d->valueint > 30) {
        cJSON_Delete(j);
        return send_err(r, "400 Bad Request", "bad_request", "days must be 0..30");
    }
    irr_now_t n;
    app_lock();
    now_get(&n);
    if (d->valueint && !n.valid) {
        app_unlock();
        cJSON_Delete(j);
        return send_err(r, "409 Conflict", "no_time", "clock not set yet");
    }
    irr_engine_set_rain_delay(&g_engine, (uint8_t)d->valueint, &n);
    app_save_runtime();
    app_unlock();
    cJSON_Delete(j);
    app_notify();
    return send_ok(r);
}

/* POST /api/budget {"pct": 10..200}: control scope, so a client can use the slider. */
static esp_err_t h_budget(httpd_req_t *r)
{
    if (!auth(r, SCOPE_CONTROL)) return ESP_OK;
    cJSON *j = read_json(r);
    const cJSON *p = cJSON_GetObjectItem(j, "pct");
    int pct = cJSON_IsNumber(p) ? (int)(p->valuedouble + 0.5) : -1;
    cJSON_Delete(j);
    if (pct < 10 || pct > 200) return send_err(r, "400 Bad Request", "bad_request", "pct must be 10..200");
    app_lock();
    g_cfg.budget_pct = (uint8_t)pct;
    app_save_config();
    app_unlock();
    app_notify();
    return send_ok(r);
}

static esp_err_t h_alerts_clear(httpd_req_t *r)
{
    if (!auth(r, SCOPE_CONTROL)) return ESP_OK;
    app_lock();
    irr_flow_clear(&g_engine);
    app_save_runtime();
    app_unlock();
    app_notify();
    return send_ok(r);
}

/* POST /api/soil/read: read the probes now (calibration). {"mv":[1830,null]} */
static esp_err_t h_soil_read(httpd_req_t *r)
{
    if (!auth(r, SCOPE_CONTROL)) return ESP_OK;
    int32_t mv[IRR_MAX_PROBES];
    soil_read_now(mv);
    cJSON *j = cJSON_CreateObject();
    cJSON *a = cJSON_AddArrayToObject(j, "mv");
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        cJSON_AddItemToArray(a, mv[i] >= 0 ? cJSON_CreateNumber(mv[i]) : cJSON_CreateNull());
    }
    return send_json(r, "200 OK", j);
}

static esp_err_t h_usage(httpd_req_t *r)
{
    if (!auth(r, SCOPE_READ)) return ESP_OK;
    app_lock();
    cJSON *j = app_usage_json();
    app_unlock();
    return send_json(r, "200 OK", j);
}

static esp_err_t h_zones_get(httpd_req_t *r)
{
    if (!auth(r, SCOPE_READ)) return ESP_OK;
    app_lock();
    cJSON *arr = cJSON_CreateArray();
    for (uint8_t i = 0; i < g_cfg.n_zones; i++) cJSON_AddItemToArray(arr, irr_json_zone(&g_cfg.zones[i]));
    app_unlock();
    return send_json(r, "200 OK", arr);
}

static esp_err_t apply_config(httpd_req_t *r, irr_config_t *tmp, bool zones_changed)
{
    const char *err = irr_config_validate(tmp, board_info()->n_outputs);
    if (err) {
        return send_err(r, "400 Bad Request", "invalid", err);
    }
    irr_now_t n;
    app_lock();
    now_get(&n);
    if (zones_changed) {
        irr_engine_stop_all(&g_engine, &n);
    }
    g_cfg = *tmp;
    if (zones_changed) {
        irr_engine_config_changed(&g_engine);
    }
    app_save_config();
    app_unlock();
    app_notify();
    return ESP_OK;
}

/* PUT /api/zones : whole list (count, names, outputs ...) */
static esp_err_t h_zones_put(httpd_req_t *r)
{
    if (!auth_installer(r)) return ESP_OK;
    cJSON *j = read_json(r);
    if (!cJSON_IsArray(j)) { cJSON_Delete(j); return send_err(r, "400 Bad Request", "bad_request", "array expected"); }
    static irr_config_t tmp;
    app_lock();
    tmp = g_cfg;
    app_unlock();
    cJSON *wrap = cJSON_CreateObject();
    cJSON_AddItemToObject(wrap, "zones", j);
    const char *err = irr_json_parse_config(wrap, &tmp);
    cJSON_Delete(wrap);
    if (err) return send_err(r, "400 Bad Request", "invalid", err);
    if (apply_config(r, &tmp, true) != ESP_OK) return ESP_OK;
    return h_zones_get(r);
}

/* PUT /api/zones/{id}, POST /api/zones/{id}/run|stop */
static esp_err_t h_zone_item(httpd_req_t *r)
{
    char rest[16];
    int id = path_id(r, "/api/zones/", rest, sizeof(rest));
    if (id <= 0) return send_err(r, "404 Not Found", "not_found", "zone");
    irr_now_t n;

    if (r->method == HTTP_POST && (strcmp(rest, "run") == 0 || strcmp(rest, "stop") == 0)) {
        if (!auth(r, SCOPE_CONTROL)) return ESP_OK;
        uint32_t secs = g_set.manual_default_min * 60;
        if (rest[0] == 'r' && r->content_len) {
            cJSON *j = read_json(r);
            const cJSON *d = cJSON_GetObjectItem(j, "duration");
            if (cJSON_IsNumber(d) && d->valuedouble > 0) secs = (uint32_t)d->valuedouble;
            cJSON_Delete(j);
        }
        app_lock();
        now_get(&n);
        int rc = 0;
        if (rest[0] == 'r') rc = irr_engine_run_zone(&g_engine, (uint8_t)id, secs, IRR_SRC_MANUAL, &n);
        else irr_engine_stop_zone(&g_engine, (uint8_t)id, &n);
        app_unlock();
        app_notify();
        return rc ? send_err(r, "404 Not Found", "not_found", "zone") : send_ok(r);
    }
    if (r->method == HTTP_PUT && !rest[0]) {
        if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
        cJSON *j = read_json(r);
        static irr_config_t tmp;
        app_lock();
        tmp = g_cfg;
        app_unlock();
        irr_zone_t *z = irr_find_zone_mut(&tmp, (uint8_t)id);
        if (!z) { cJSON_Delete(j); return send_err(r, "404 Not Found", "not_found", "zone"); }
        uint8_t old_out = z->output;
        const char *err = irr_json_parse_zone(j, z);
        cJSON_Delete(j);
        z->id = (uint8_t)id;
        if (err) return send_err(r, "400 Bad Request", "invalid", err);
        if (z->output != old_out && !installer_ok(r)) {
            return send_err(r, "403 Forbidden", "installer_required", "installer PIN required");
        }
        if (apply_config(r, &tmp, z->output != old_out) != ESP_OK) return ESP_OK;
        app_lock();
        cJSON *out = irr_json_zone(irr_find_zone(&g_cfg, (uint8_t)id));
        app_unlock();
        return send_json(r, "200 OK", out);
    }
    return send_err(r, "405 Method Not Allowed", "method", NULL);
}

static esp_err_t h_programs_get(httpd_req_t *r)
{
    if (!auth(r, SCOPE_READ)) return ESP_OK;
    app_lock();
    cJSON *arr = cJSON_CreateArray();
    for (uint8_t i = 0; i < g_cfg.n_programs; i++) cJSON_AddItemToArray(arr, irr_json_program(&g_cfg.programs[i]));
    app_unlock();
    return send_json(r, "200 OK", arr);
}

static esp_err_t h_programs_post(httpd_req_t *r)
{
    if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
    static irr_config_t tmp;
    app_lock();
    tmp = g_cfg;
    app_unlock();
    if (tmp.n_programs >= IRR_MAX_PROGRAMS) return send_err(r, "409 Conflict", "full", "program limit reached");
    uint8_t id = 1;
    while (irr_find_program(&tmp, id)) id++;
    irr_program_t *p = &tmp.programs[tmp.n_programs];
    irr_program_defaults(p, id);
    cJSON *j = read_json(r);
    const char *err = j ? irr_json_parse_program(j, p) : NULL;
    cJSON_Delete(j);
    p->id = id;
    if (err) return send_err(r, "400 Bad Request", "invalid", err);
    tmp.n_programs++;
    if (apply_config(r, &tmp, false) != ESP_OK) return ESP_OK;
    app_lock();
    cJSON *out = irr_json_program(irr_find_program(&g_cfg, id));
    app_unlock();
    return send_json(r, "201 Created", out);
}

static cJSON *preview_json(const irr_program_t *p)
{
    irr_slot_t slots[IRR_MAX_SLOTS];
    irr_now_t n;
    app_now(&n);
    uint16_t factor = 100;
    uint8_t soil[IRR_MAX_ZONES], wet = 0;
    irr_soil_levels(&g_engine, soil);
    uint16_t cnt = irr_plan_program_soil(&g_cfg, p, &g_engine.weather, g_engine.deficit, soil,
                                         n.valid ? n.month : 0, true, slots, IRR_MAX_SLOTS, &factor, &wet);
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "factor", factor);
    irr_skip_t sk = irr_check_skip(&g_cfg.skip, &g_engine.weather, &g_engine.sensors);
    if (sk) cJSON_AddStringToObject(j, "skip", irr_skip_name(sk)); else cJSON_AddNullToObject(j, "skip");
    cJSON_AddNumberToObject(j, "soil_skipped", wet);      /* zones left out: probe reads wet */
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

/* GET/PUT/DELETE /api/programs/{id}, POST /api/programs/{id}/run|stop, GET .../preview */
static esp_err_t h_program_item(httpd_req_t *r)
{
    char rest[16];
    int id = path_id(r, "/api/programs/", rest, sizeof(rest));
    if (id <= 0) return send_err(r, "404 Not Found", "not_found", "program");
    irr_now_t n;

    if (r->method == HTTP_GET) {
        if (!auth(r, SCOPE_READ)) return ESP_OK;
        app_lock();
        const irr_program_t *p = irr_find_program(&g_cfg, (uint8_t)id);
        cJSON *out = p ? (strcmp(rest, "preview") == 0 ? preview_json(p) : irr_json_program(p)) : NULL;
        app_unlock();
        return out ? send_json(r, "200 OK", out) : send_err(r, "404 Not Found", "not_found", "program");
    }
    if (r->method == HTTP_POST && strcmp(rest, "run") == 0) {
        if (!auth(r, SCOPE_CONTROL)) return ESP_OK;
        bool adjust = true;
        if (r->content_len) {
            cJSON *j = read_json(r);
            const cJSON *a = cJSON_GetObjectItem(j, "adjust");
            if (cJSON_IsBool(a)) adjust = cJSON_IsTrue(a);
            cJSON_Delete(j);
        }
        app_lock();
        now_get(&n);
        int rc = irr_engine_run_program(&g_engine, (uint8_t)id, IRR_SRC_MANUAL, adjust, &n);
        app_unlock();
        app_notify();
        if (rc < 0) return send_err(r, "404 Not Found", "not_found", "program or queue full");
        cJSON *j = cJSON_CreateObject();
        cJSON_AddBoolToObject(j, "ok", true);
        cJSON_AddBoolToObject(j, "started", rc == 0);
        return send_json(r, "200 OK", j);
    }
    if (r->method == HTTP_PUT || r->method == HTTP_DELETE) {
        if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
        static irr_config_t tmp;
        app_lock();
        tmp = g_cfg;
        app_unlock();
        int idx = -1;
        for (uint8_t i = 0; i < tmp.n_programs; i++) if (tmp.programs[i].id == id) idx = i;
        if (idx < 0) return send_err(r, "404 Not Found", "not_found", "program");
        if (r->method == HTTP_DELETE) {
            memmove(&tmp.programs[idx], &tmp.programs[idx + 1], (tmp.n_programs - idx - 1) * sizeof(irr_program_t));
            tmp.n_programs--;
            if (apply_config(r, &tmp, false) != ESP_OK) return ESP_OK;
            return send_ok(r);
        }
        cJSON *j = read_json(r);
        if (!j) return send_err(r, "400 Bad Request", "bad_json", NULL);
        const char *err = irr_json_parse_program(j, &tmp.programs[idx]);
        cJSON_Delete(j);
        tmp.programs[idx].id = (uint8_t)id;
        if (err) return send_err(r, "400 Bad Request", "invalid", err);
        if (apply_config(r, &tmp, false) != ESP_OK) return ESP_OK;
        app_lock();
        cJSON *out = irr_json_program(irr_find_program(&g_cfg, (uint8_t)id));
        app_unlock();
        return send_json(r, "200 OK", out);
    }
    return send_err(r, "405 Method Not Allowed", "method", NULL);
}

static esp_err_t h_weather(httpd_req_t *r)
{
    if (!auth(r, SCOPE_READ)) return ESP_OK;
    app_lock();
    cJSON *j = app_weather_json();
    app_unlock();
    return send_json(r, "200 OK", j);
}

static esp_err_t h_weather_refresh(httpd_req_t *r)
{
    if (!auth(r, SCOPE_CONTROL)) return ESP_OK;
    weather_refresh_now();
    return send_ok(r);
}

static esp_err_t h_history(httpd_req_t *r)
{
    if (!auth(r, SCOPE_READ)) return ESP_OK;
    char q[64], v[16];
    uint32_t from = 0, to = 0;
    int limit = 100;
    if (httpd_req_get_url_query_str(r, q, sizeof(q)) == ESP_OK) {
        if (httpd_query_key_value(q, "from", v, sizeof(v)) == ESP_OK) from = strtoul(v, NULL, 10);
        if (httpd_query_key_value(q, "to", v, sizeof(v)) == ESP_OK) to = strtoul(v, NULL, 10);
        if (httpd_query_key_value(q, "limit", v, sizeof(v)) == ESP_OK) limit = atoi(v);
    }
    app_lock();
    cJSON *j = history_json(from, to, limit);
    app_unlock();
    return send_json(r, "200 OK", j);
}

static cJSON *settings_view(void)
{
    cJSON *j = settings_to_json(&g_set, false);
    cJSON *irr = irr_json_config(&g_cfg);
    /* irrigation-wide settings without zones/programs */
    cJSON_DeleteItemFromObject(irr, "zones");
    cJSON_DeleteItemFromObject(irr, "programs");
    cJSON_AddItemToObject(j, "irrigation", irr);
    return j;
}

static esp_err_t h_settings_get(httpd_req_t *r)
{
    if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
    app_lock();
    cJSON *j = settings_view();
    app_unlock();
    return send_json(r, "200 OK", j);
}

static esp_err_t h_settings_put(httpd_req_t *r)
{
    if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
    cJSON *j = read_json(r);
    if (!cJSON_IsObject(j)) { cJSON_Delete(j); return send_err(r, "400 Bad Request", "bad_json", NULL); }
    /* secrets and auth fields are not settable here */
    cJSON_DeleteItemFromObject(j, "provisioned");
    cJSON_DeleteItemFromObject(j, "admin_salt");
    cJSON_DeleteItemFromObject(j, "admin_hash");
    cJSON_DeleteItemFromObject(j, "tokens");
    cJSON_DeleteItemFromObject(j, "link_peers");    /* changed only via /api/link */
    cJSON_DeleteItemFromObject(j, "inst_salt");     /* changed only via /api/installer/pin */
    cJSON_DeleteItemFromObject(j, "inst_hash");
    if (!installer_ok(r)) {
        /* client (installer mode locked): advanced settings are ignored */
        static const char *const adv[] = { "mqtt_enabled", "mqtt_uri", "mqtt_user", "mqtt_pass", "mqtt_base",
            "mqtt_ha_discovery", "temp_pin", "temp_offset", "soil_pins", "role", "link_enabled", "link_host", "link_code",
            "rep_enabled", "rep_ssid", "rep_pass" };
        for (size_t i = 0; i < sizeof(adv) / sizeof(adv[0]); i++) cJSON_DeleteItemFromObject(j, adv[i]);
        cJSON *ir = cJSON_GetObjectItem(j, "irrigation");
        if (ir) {
            cJSON_DeleteItemFromObject(ir, "master");
            cJSON_DeleteItemFromObject(ir, "max_zone_runtime");
        }
    }
    const cJSON *rp = cJSON_GetObjectItem(j, "rep_pass");
    if (cJSON_IsString(rp) && !rp->valuestring[0]) cJSON_DeleteItemFromObject(j, "rep_pass");
    const cJSON *lc = cJSON_GetObjectItem(j, "link_code");
    if (cJSON_IsString(lc) && !lc->valuestring[0]) cJSON_DeleteItemFromObject(j, "link_code");
    const cJSON *mp = cJSON_GetObjectItem(j, "mqtt_pass");
    if (cJSON_IsString(mp) && !mp->valuestring[0]) cJSON_DeleteItemFromObject(j, "mqtt_pass");
    const cJSON *wp = cJSON_GetObjectItem(j, "wifi_pass");
    if (cJSON_IsString(wp) && !wp->valuestring[0]) cJSON_DeleteItemFromObject(j, "wifi_pass");

    static irr_config_t tmp;
    app_lock();
    tmp = g_cfg;
    app_unlock();
    cJSON *irr = cJSON_GetObjectItem(j, "irrigation");
    if (irr) {
        cJSON_DeleteItemFromObject(irr, "zones");
        cJSON_DeleteItemFromObject(irr, "programs");
        const char *err = irr_json_parse_config(irr, &tmp);
        if (err) { cJSON_Delete(j); return send_err(r, "400 Bad Request", "invalid", err); }
        if (apply_config(r, &tmp, true) != ESP_OK) { cJSON_Delete(j); return ESP_OK; }
    }
    app_lock();
    char old_ssid[33], old_uri[96];
    bool old_mqtt = g_set.mqtt_enabled;
    strcpy(old_ssid, g_set.wifi_ssid);
    strcpy(old_uri, g_set.mqtt_uri);
    uint8_t old_role = g_set.role;
    bool old_rep = g_set.rep_enabled;
    settings_from_json(j, &g_set);
    app_save_settings();
    bool role_changed = old_role != g_set.role;
    bool link_changed = cJSON_GetObjectItem(j, "link_host") || cJSON_GetObjectItem(j, "link_code");
    bool rep_changed = old_rep != g_set.rep_enabled || cJSON_GetObjectItem(j, "rep_ssid") || cJSON_GetObjectItem(j, "rep_pass");
    bool mqtt_changed = old_mqtt != g_set.mqtt_enabled || strcmp(old_uri, g_set.mqtt_uri) != 0 ||
                        cJSON_GetObjectItem(j, "mqtt_user") || cJSON_GetObjectItem(j, "mqtt_pass") ||
                        cJSON_GetObjectItem(j, "mqtt_base") ||
                        cJSON_GetObjectItem(j, "temp_pin") ||    /* re-publishes HA discovery */
                        cJSON_GetObjectItem(j, "soil_pins");
    bool soil_changed = cJSON_GetObjectItem(j, "soil_pins") ||
                        (irr && cJSON_GetObjectItem(irr, "probes"));
    bool wifi_changed = strcmp(old_ssid, g_set.wifi_ssid) != 0 || cJSON_GetObjectItem(j, "wifi_pass");
    cJSON *out = settings_view();
    app_unlock();
    cJSON_Delete(j);
    if (mqtt_changed) mqtt_restart();
    if (soil_changed) soil_settings_changed();      /* read the probes again with the new pins/calibration */
    if (cJSON_GetObjectItem(out, "lat")) weather_refresh_now();
    if (link_changed && !role_changed) link_reconfigure();
    if (rep_changed) net_apply_repeater();
    if (wifi_changed || role_changed) {     /* a role change restarts: different tasks run */
        cJSON_AddBoolToObject(out, "restarting", true);
        send_json(r, "200 OK", out);
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    return send_json(r, "200 OK", out);
}

static esp_err_t h_scan(httpd_req_t *r)
{
    if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
    return send_json(r, "200 OK", net_scan_json());
}

/* First-time setup: wifi, admin password, location, zones. Only while unprovisioned. */
static esp_err_t h_setup(httpd_req_t *r)
{
    if (g_set.provisioned) {
        return send_err(r, "409 Conflict", "provisioned", "already set up; factory reset to run setup again");
    }
    cJSON *j = read_json(r);
    const cJSON *pw = cJSON_GetObjectItem(j, "admin_password");
    const cJSON *ssid = cJSON_GetObjectItem(j, "wifi_ssid");
    if (!cJSON_IsString(pw) || strlen(pw->valuestring) < 8 || !cJSON_IsString(ssid) || !ssid->valuestring[0]) {
        cJSON_Delete(j);
        return send_err(r, "400 Bad Request", "invalid", "Wi-Fi network and an admin password of at least 8 characters are required");
    }
    static irr_config_t tmp;
    app_lock();
    tmp = g_cfg;
    app_unlock();
    const cJSON *zones = cJSON_GetObjectItem(j, "zones");
    if (cJSON_IsArray(zones)) {
        cJSON *wrap = cJSON_CreateObject();
        cJSON_AddItemReferenceToObject(wrap, "zones", (cJSON *)zones);
        const char *err = irr_json_parse_config(wrap, &tmp);
        cJSON_Delete(wrap);
        if (!err) err = irr_config_validate(&tmp, board_info()->n_outputs);
        if (err) { cJSON_Delete(j); return send_err(r, "400 Bad Request", "invalid", err); }
    }
    app_lock();
    g_cfg = tmp;
    irr_engine_config_changed(&g_engine);
    settings_from_json(j, &g_set);
    settings_set_password(&g_set, pw->valuestring);
    g_set.provisioned = true;
    app_save_settings();
    app_save_config();
    app_unlock();
    cJSON_Delete(j);
    cJSON *out = cJSON_CreateObject();
    cJSON_AddBoolToObject(out, "ok", true);
    cJSON_AddBoolToObject(out, "restarting", true);
    send_json(r, "200 OK", out);
    vTaskDelay(pdMS_TO_TICKS(800));
    esp_restart();
    return ESP_OK;
}

static esp_err_t h_password(httpd_req_t *r)
{
    if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
    cJSON *j = read_json(r);
    const cJSON *pw = cJSON_GetObjectItem(j, "password");
    if (!cJSON_IsString(pw) || strlen(pw->valuestring) < 8) {
        cJSON_Delete(j);
        return send_err(r, "400 Bad Request", "invalid", "at least 8 characters");
    }
    app_lock();
    settings_set_password(&g_set, pw->valuestring);
    app_save_settings();
    app_unlock();
    cJSON_Delete(j);
    memset(s_sessions, 0, sizeof(s_sessions));
    return send_ok(r);
}

static esp_err_t h_tokens(httpd_req_t *r)
{
    if (r->method == HTTP_GET ? !auth(r, SCOPE_ADMIN) : !auth_installer(r)) return ESP_OK;
    if (r->method == HTTP_GET) {
        app_lock();
        cJSON *s = settings_to_json(&g_set, false);
        app_unlock();
        cJSON *t = cJSON_DetachItemFromObject(s, "tokens");
        cJSON_Delete(s);
        return send_json(r, "200 OK", t);
    }
    if (r->method == HTTP_DELETE) {
        int id = path_id(r, "/api/tokens/", NULL, 0);
        if (id < 0 || id >= MAX_TOKENS) return send_err(r, "404 Not Found", "not_found", "token");
        app_lock();
        memset(&g_set.tokens[id], 0, sizeof(api_token_t));
        app_save_settings();
        app_unlock();
        return send_ok(r);
    }
    cJSON *j = read_json(r);
    const cJSON *name = cJSON_GetObjectItem(j, "name");
    const cJSON *scope = cJSON_GetObjectItem(j, "scope");
    int sc = cJSON_IsNumber(scope) ? scope->valueint : SCOPE_CONTROL;
    if (!cJSON_IsString(name) || !name->valuestring[0] || sc < 0 || sc > SCOPE_ADMIN) {
        cJSON_Delete(j);
        return send_err(r, "400 Bad Request", "invalid", "name and scope 0..2 required");
    }
    app_lock();
    int slot = -1;
    for (int i = 0; i < MAX_TOKENS; i++) if (!g_set.tokens[i].name[0]) { slot = i; break; }
    if (slot < 0) { app_unlock(); cJSON_Delete(j); return send_err(r, "409 Conflict", "full", "token limit reached"); }
    char tok[33];
    random_hex(tok, 32);
    snprintf(g_set.tokens[slot].name, sizeof(g_set.tokens[slot].name), "%s", name->valuestring);
    sha256_hex(tok, g_set.tokens[slot].hash);
    g_set.tokens[slot].scope = (uint8_t)sc;
    app_save_settings();
    app_unlock();
    cJSON_Delete(j);
    cJSON *out = cJSON_CreateObject();
    cJSON_AddNumberToObject(out, "id", slot);
    cJSON_AddStringToObject(out, "token", tok);     /* shown once */
    return send_json(r, "201 Created", out);
}

static esp_err_t h_backup(httpd_req_t *r)
{
    if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
    app_lock();
    cJSON *j = app_backup_json("file", NULL);
    app_unlock();
    httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=evapo-backup.json");
    return send_json(r, "200 OK", j);
}

static esp_err_t h_restore(httpd_req_t *r)
{
    if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
    /* POST /api/restore[?location=1]: backup envelope or bare config. The location in the file is used
     * when ?location=1 or this unit has none yet. */
    char q[32], v[4];
    bool use_loc = httpd_req_get_url_query_str(r, q, sizeof(q)) == ESP_OK &&
                   httpd_query_key_value(q, "location", v, sizeof(v)) == ESP_OK && v[0] == '1';
    cJSON *j = read_json(r);
    const char *err = j ? app_backup_apply(j, use_loc) : "bad json";
    cJSON_Delete(j);
    if (err) return send_err(r, "400 Bad Request", "invalid", err);
    return send_ok(r);
}

static esp_err_t h_reboot(httpd_req_t *r)
{
    if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
    send_ok(r);
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    return ESP_OK;
}

/* POST /api/ota : raw .bin body. Image must be signed when secure boot is on. */
static esp_err_t h_ota(httpd_req_t *r)
{
    if (!auth_installer(r)) return ESP_OK;
    if (g_engine.phase != IRR_PHASE_IDLE) {
        return send_err(r, "409 Conflict", "busy", "irrigation running; stop it first");
    }
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    esp_ota_handle_t h;
    if (!part || esp_ota_begin(part, r->content_len, &h) != ESP_OK) {
        return send_err(r, "500 Internal Server Error", "ota", "cannot start update");
    }
    board_all_off();
    char *buf = malloc(4096);
    size_t left = r->content_len;
    esp_err_t err = ESP_OK;
    while (left > 0 && err == ESP_OK) {
        int n = httpd_req_recv(r, buf, left < 4096 ? left : 4096);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) { err = ESP_FAIL; break; }
        err = esp_ota_write(h, buf, n);
        left -= n;
    }
    free(buf);
    if (err == ESP_OK) err = esp_ota_end(h); else esp_ota_abort(h);
    if (err == ESP_OK) err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA failed: %s", esp_err_to_name(err));
        return send_err(r, "400 Bad Request", "ota", esp_err_to_name(err));
    }
    app_lock();
    app_save_runtime();
    history_flush();
    app_unlock();
    send_ok(r);
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    return ESP_OK;
}

/* ------------------------------------------------------------- websocket */

#define MAX_WS 6
static int s_ws_fds[MAX_WS];

static esp_err_t h_ws(httpd_req_t *r)
{
    if (r->method == HTTP_GET) {
        /* handshake: same auth as the API (cookie or ?token=) */
        bool ok = !g_set.provisioned || cookie_session(r);
        if (!ok) {
            char q[80], tok[40];
            if (httpd_req_get_url_query_str(r, q, sizeof(q)) == ESP_OK &&
                httpd_query_key_value(q, "token", tok, sizeof(tok)) == ESP_OK) {
                ok = token_scope(tok) >= SCOPE_READ;
            }
        }
        if (!ok) {
            return ESP_FAIL;    /* closes the socket */
        }
        int fd = httpd_req_to_sockfd(r);
        for (int i = 0; i < MAX_WS; i++) {
            if (s_ws_fds[i] <= 0) { s_ws_fds[i] = fd; break; }
        }
        return ESP_OK;
    }
    /* drain incoming frames (pings / ignored) */
    httpd_ws_frame_t f = { 0 };
    if (httpd_ws_recv_frame(r, &f, 0) != ESP_OK) return ESP_FAIL;
    if (f.len && f.len < 256) {
        uint8_t buf[256];
        f.payload = buf;
        httpd_ws_recv_frame(r, &f, f.len);
    }
    return ESP_OK;
}

void http_ws_broadcast(const char *topic, cJSON *data)
{
    if (!s_srv) { cJSON_Delete(data); return; }
    cJSON *w = cJSON_CreateObject();
    cJSON_AddStringToObject(w, "topic", topic);
    cJSON_AddItemToObject(w, "data", data);
    char *txt = cJSON_PrintUnformatted(w);
    cJSON_Delete(w);
    if (!txt) return;
    httpd_ws_frame_t f = { .final = true, .type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)txt, .len = strlen(txt) };
    for (int i = 0; i < MAX_WS; i++) {
        int fd = s_ws_fds[i];
        if (fd <= 0) continue;
        if (httpd_ws_get_fd_info(s_srv, fd) != HTTPD_WS_CLIENT_WEBSOCKET ||
            httpd_ws_send_frame_async(s_srv, fd, &f) != ESP_OK) {
            s_ws_fds[i] = 0;
        }
    }
    cJSON_free(txt);
}

/* ------------------------------------------------------------- static */

static esp_err_t h_static(httpd_req_t *r)
{
    /* Captive portal: OS connectivity checks get redirected to the setup page. */
    if (g_net.ap_active && (strstr(r->uri, "generate_204") || strstr(r->uri, "hotspot-detect") ||
                            strstr(r->uri, "connecttest") || strstr(r->uri, "ncsi.txt"))) {
        httpd_resp_set_status(r, "302 Found");
        httpd_resp_set_hdr(r, "Location", "http://192.168.4.1/");
        return httpd_resp_send(r, NULL, 0);
    }
    if (strncmp(r->uri, "/api/", 5) == 0) {
        return send_err(r, "404 Not Found", "not_found", r->uri);
    }
    if (!strcmp(r->uri, "/apple-touch-icon.png") || !strcmp(r->uri, "/apple-touch-icon-precomposed.png") ||
        !strcmp(r->uri, "/favicon.ico")) {
        httpd_resp_set_type(r, "image/png");
        httpd_resp_set_hdr(r, "Cache-Control", "max-age=604800");
        return httpd_resp_send(r, (const char *)icon_start, icon_end - icon_start);
    }
    if (!strcmp(r->uri, "/manifest.json")) {
        httpd_resp_set_type(r, "application/manifest+json");
        return httpd_resp_sendstr(r, WEB_MANIFEST);
    }
    httpd_resp_set_type(r, "text/html");
#if WWW_GZIP
    httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
#endif
    httpd_resp_set_hdr(r, "Cache-Control", "no-cache");
    return httpd_resp_send(r, (const char *)www_start, www_end - www_start);
}

/* ------------------------------------------------------------- start */

typedef struct {
    const char *uri;
    httpd_method_t method;
    esp_err_t (*fn)(httpd_req_t *);
    bool ws;
} route_t;

/* GET /api/link: master/extender status. POST /api/link/code: new pairing code.
 * PUT /api/link/{slot} {"name"}: rename. DELETE /api/link/{slot}: remove extender and its zones. */
static esp_err_t h_link(httpd_req_t *r)
{
    if (r->method == HTTP_GET ? !auth(r, SCOPE_ADMIN) : !auth_installer(r)) return ESP_OK;
    const char *err = NULL;
    if (r->method == HTTP_POST && strcmp(r->uri, "/api/link/code") == 0) {
        if (g_set.role != ROLE_CONTROLLER) return send_err(r, "409 Conflict", "role", "only on the controller");
        link_new_code();
    } else if (r->method == HTTP_PUT || r->method == HTTP_DELETE) {
        int slot = path_id(r, "/api/link/", NULL, 0);
        if (r->method == HTTP_DELETE) {
            err = link_remove(slot);
        } else {
            cJSON *j = read_json(r);
            const cJSON *n = cJSON_GetObjectItem(j, "name");
            err = link_rename(slot, cJSON_IsString(n) ? n->valuestring : NULL);
            cJSON_Delete(j);
        }
    }
    if (err) return send_err(r, "400 Bad Request", "invalid", err);
    app_lock();
    cJSON *j = link_status_json();
    app_unlock();
    return send_json(r, "200 OK", j);
}

/* ------------------------------------------------------------ installer */

static cJSON *installer_view(httpd_req_t *r)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "pin_set", g_set.inst_hash[0] != 0);
    bool ok = installer_ok(r);
    cJSON_AddBoolToObject(j, "unlocked", ok);
    session_t *s = find_session(r);
    int64_t left = s && g_set.inst_hash[0] ? s->inst_until - mono() : 0;
    cJSON_AddNumberToObject(j, "expires_in", left > 0 ? (double)left : 0);
    if (ok) {
        const board_info_t *bi = board_info();
        cJSON_AddNumberToObject(j, "outputs", bi->n_outputs);
        if (bi->master_output != BOARD_NO_MASTER) cJSON_AddNumberToObject(j, "master_output", bi->master_output);
        cJSON *t = app_test_json();
        if (t) cJSON_AddItemToObject(j, "test", t);
        else cJSON_AddNullToObject(j, "test");
    }
    return j;
}

static bool pin_valid(const char *p)
{
    size_t n = strlen(p);
    if (n < 4 || n > 8) return false;
    for (; *p; p++) if (*p < '0' || *p > '9') return false;
    return true;
}

/* GET /api/installer, POST /api/installer/unlock|lock|test, PUT /api/installer/pin */
static esp_err_t h_installer(httpd_req_t *r)
{
    if (!auth(r, SCOPE_ADMIN)) return ESP_OK;
    const char *sub = r->uri + strlen("/api/installer");
    if (*sub == '/') sub++;
    char what[16];
    snprintf(what, sizeof(what), "%s", sub);
    char *q = strchr(what, '?');
    if (q) *q = 0;

    if (r->method == HTTP_GET && !what[0]) {
        app_lock();
        cJSON *j = installer_view(r);
        app_unlock();
        return send_json(r, "200 OK", j);
    }
    if (r->method == HTTP_POST && !strcmp(what, "unlock")) {
        if (mono() < s_pin_block_until) {
            return send_err(r, "429 Too Many Requests", "rate_limited", "too many attempts, wait a minute");
        }
        session_t *s = find_session(r);
        if (!s) return send_err(r, "403 Forbidden", "forbidden", "log in with the password first");
        cJSON *j = read_json(r);
        const cJSON *pin = cJSON_GetObjectItem(j, "pin");
        bool ok = false;
        if (cJSON_IsString(pin) && g_set.inst_hash[0]) {
            char h[65];
            settings_hash_password(g_set.inst_salt, pin->valuestring, h);
            uint8_t diff = 0;
            for (int i = 0; i < 64; i++) diff |= (uint8_t)(h[i] ^ g_set.inst_hash[i]);
            ok = diff == 0;
        }
        cJSON_Delete(j);
        if (!ok) {
            if (++s_pin_fail >= 5) { s_pin_block_until = mono() + 60; s_pin_fail = 0; }
            return send_err(r, "401 Unauthorized", "bad_pin", "wrong PIN");
        }
        s_pin_fail = 0;
        s->inst_until = mono() + INSTALLER_S;
        app_lock();
        cJSON *v = installer_view(r);
        app_unlock();
        return send_json(r, "200 OK", v);
    }
    if (r->method == HTTP_POST && !strcmp(what, "lock")) {
        session_t *s = find_session(r);
        if (s) s->inst_until = 0;
        app_lock();
        app_test_output(0, 0);
        cJSON *v = installer_view(r);
        app_unlock();
        return send_json(r, "200 OK", v);
    }
    if (!installer_ok(r)) return send_err(r, "403 Forbidden", "installer_required", "installer PIN required");

    if (r->method == HTTP_PUT && !strcmp(what, "pin")) {
        cJSON *j = read_json(r);
        const cJSON *pin = cJSON_GetObjectItem(j, "pin");
        if (!cJSON_IsString(pin) || (pin->valuestring[0] && !pin_valid(pin->valuestring))) {
            cJSON_Delete(j);
            return send_err(r, "400 Bad Request", "invalid", "PIN must be 4 to 8 digits");
        }
        app_lock();
        if (pin->valuestring[0]) {
            random_hex(g_set.inst_salt, 16);
            settings_hash_password(g_set.inst_salt, pin->valuestring, g_set.inst_hash);
        } else {
            g_set.inst_salt[0] = g_set.inst_hash[0] = 0;
        }
        app_save_settings();
        app_unlock();
        cJSON_Delete(j);
        session_t *s = find_session(r);
        if (s && g_set.inst_hash[0]) s->inst_until = mono() + INSTALLER_S;   /* stay unlocked */
        app_lock();
        cJSON *v = installer_view(r);
        app_unlock();
        return send_json(r, "200 OK", v);
    }
    if (r->method == HTTP_POST && !strcmp(what, "test")) {
        cJSON *j = read_json(r);
        const cJSON *o = cJSON_GetObjectItem(j, "output");
        const cJSON *d = cJSON_GetObjectItem(j, "seconds");
        if (!cJSON_IsNumber(o) || o->valueint < 0 || o->valueint > 255) {
            cJSON_Delete(j);
            return send_err(r, "400 Bad Request", "invalid", "output required");
        }
        uint32_t secs = cJSON_IsNumber(d) ? (uint32_t)(d->valueint < 0 ? 0 : d->valueint) : 30;
        if (secs > TEST_MAX_S) secs = TEST_MAX_S;
        cJSON_Delete(j);
        app_lock();
        int rc = app_test_output((uint8_t)o->valueint, secs);
        cJSON *v = rc == 0 ? installer_view(r) : NULL;
        app_unlock();
        app_notify();
        if (rc == -1) return send_err(r, "400 Bad Request", "invalid", "no such output");
        if (rc == -2) return send_err(r, "409 Conflict", "busy", "stop watering first");
        if (rc == -3) return send_err(r, "409 Conflict", "extender", "outputs of a zone extender are switched by its master");
        return send_json(r, "200 OK", v);
    }
    return send_err(r, "404 Not Found", "not_found", NULL);
}

static const route_t ROUTES[] = {
    { "/api/info", HTTP_GET, h_info },
    { "/api/login", HTTP_POST, h_login },
    { "/api/logout", HTTP_POST, h_logout },
    { "/api/state", HTTP_GET, h_state },
    { "/api/stop", HTTP_POST, h_stop },
    { "/api/mode", HTTP_POST, h_mode },
    { "/api/rain-delay", HTTP_POST, h_rain_delay },
    { "/api/budget", HTTP_POST, h_budget },
    { "/api/alerts/clear", HTTP_POST, h_alerts_clear },
    { "/api/usage", HTTP_GET, h_usage },
    { "/api/soil/read", HTTP_POST, h_soil_read },
    { "/api/zones", HTTP_GET, h_zones_get },
    { "/api/zones", HTTP_PUT, h_zones_put },
    { "/api/zones/*", HTTP_PUT, h_zone_item },
    { "/api/zones/*", HTTP_POST, h_zone_item },
    { "/api/programs", HTTP_GET, h_programs_get },
    { "/api/programs", HTTP_POST, h_programs_post },
    { "/api/programs/*", HTTP_GET, h_program_item },
    { "/api/programs/*", HTTP_PUT, h_program_item },
    { "/api/programs/*", HTTP_POST, h_program_item },
    { "/api/programs/*", HTTP_DELETE, h_program_item },
    { "/api/weather", HTTP_GET, h_weather },
    { "/api/weather/refresh", HTTP_POST, h_weather_refresh },
    { "/api/history", HTTP_GET, h_history },
    { "/api/settings", HTTP_GET, h_settings_get },
    { "/api/settings", HTTP_PUT, h_settings_put },
    { "/api/wifi/scan", HTTP_GET, h_scan },
    { "/api/setup", HTTP_POST, h_setup },
    { "/api/password", HTTP_POST, h_password },
    { "/api/tokens", HTTP_GET, h_tokens },
    { "/api/tokens", HTTP_POST, h_tokens },
    { "/api/tokens/*", HTTP_DELETE, h_tokens },
    { "/api/backup", HTTP_GET, h_backup },
    { "/api/restore", HTTP_POST, h_restore },
    { "/api/reboot", HTTP_POST, h_reboot },
    { "/api/ota", HTTP_POST, h_ota },
    { "/api/link", HTTP_GET, h_link },
    { "/api/link/*", HTTP_POST, h_link },
    { "/api/link/*", HTTP_PUT, h_link },
    { "/api/link/*", HTTP_DELETE, h_link },
    { "/api/installer", HTTP_GET, h_installer },
    { "/api/installer/*", HTTP_POST, h_installer },
    { "/api/installer/*", HTTP_PUT, h_installer },
    { "/api/ws", HTTP_GET, h_ws, true },
    { "/*", HTTP_GET, h_static },
};

void http_start(void)
{
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.max_uri_handlers = sizeof(ROUTES) / sizeof(ROUTES[0]) + 2;
    c.uri_match_fn = httpd_uri_match_wildcard;
    c.lru_purge_enable = true;
    c.stack_size = 8192;
    c.max_open_sockets = 10;
    if (httpd_start(&s_srv, &c) != ESP_OK) {
        ESP_LOGE(TAG, "server start failed");
        return;
    }
    for (size_t i = 0; i < sizeof(ROUTES) / sizeof(ROUTES[0]); i++) {
        httpd_uri_t u = {
            .uri = ROUTES[i].uri,
            .method = ROUTES[i].method,
            .handler = ROUTES[i].fn,
            .is_websocket = ROUTES[i].ws,
        };
        httpd_register_uri_handler(s_srv, &u);
    }
}
