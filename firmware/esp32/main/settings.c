#include <stdio.h>
#include <string.h>

#include "app.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "mbedtls/sha256.h"

void sha256_hex(const char *in, char out[65])
{
    uint8_t h[32];
    mbedtls_sha256((const unsigned char *)in, strlen(in), h, 0);
    for (int i = 0; i < 32; i++) {
        sprintf(out + i * 2, "%02x", h[i]);
    }
    out[64] = 0;
}

void random_hex(char *out, size_t n_chars)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < n_chars; i++) {
        out[i] = hex[esp_random() & 15];
    }
    out[n_chars] = 0;
}

void settings_hash_password(const char *salt, const char *pw, char out[65])
{
    /* Salted SHA-256 iterated; adequate for a device login with rate limiting. */
    char buf[160];
    snprintf(buf, sizeof(buf), "%s:%s", salt, pw);
    sha256_hex(buf, out);
    for (int i = 0; i < 1000; i++) {
        snprintf(buf, sizeof(buf), "%s:%s", salt, out);
        sha256_hex(buf, out);
    }
}

void settings_set_password(app_settings_t *s, const char *pw)
{
    random_hex(s->admin_salt, 16);
    settings_hash_password(s->admin_salt, pw, s->admin_hash);
}

bool settings_check_password(const app_settings_t *s, const char *pw)
{
    if (!s->admin_hash[0]) {
        return false;
    }
    char h[65];
    settings_hash_password(s->admin_salt, pw, h);
    /* constant-time compare */
    uint8_t diff = 0;
    for (int i = 0; i < 64; i++) {
        diff |= (uint8_t)(h[i] ^ s->admin_hash[i]);
    }
    return diff == 0;
}

void settings_defaults(app_settings_t *s)
{
    memset(s, 0, sizeof(*s));
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s->device_name, sizeof(s->device_name), "Evapo %02X%02X", mac[4], mac[5]);
    s->tz_auto = true;
    s->weather_enabled = true;
    s->mqtt_ha_discovery = true;
    snprintf(s->mqtt_base, sizeof(s->mqtt_base), "evapo/%02x%02x%02x", mac[3], mac[4], mac[5]);
    s->manual_default_min = 10;
    s->temp_pin = -1;
    s->flow_pin = -1;
    for (int i = 0; i < IRR_MAX_PROBES; i++) s->soil_pin[i] = -1;
    s->role = ROLE_CONTROLLER;
    strcpy(s->lang, "en");
    snprintf(s->rep_ssid, sizeof(s->rep_ssid), "Evapo-%02X%02X-Repeater", mac[4], mac[5]);
}

#define S(k, f) cJSON_AddStringToObject(j, k, s->f)
#define B(k, f) cJSON_AddBoolToObject(j, k, s->f)
#define N(k, f) cJSON_AddNumberToObject(j, k, s->f)

cJSON *settings_to_json(const app_settings_t *s, bool secrets)
{
    cJSON *j = cJSON_CreateObject();
    B("provisioned", provisioned);
    S("device_name", device_name);
    S("wifi_ssid", wifi_ssid);
    N("lat", lat);
    N("lon", lon);
    S("location_name", location_name);
    N("utc_offset", utc_offset_s);
    B("tz_auto", tz_auto);
    S("tz_name", tz_name);
    B("weather_enabled", weather_enabled);
    B("mqtt_enabled", mqtt_enabled);
    S("mqtt_uri", mqtt_uri);
    S("mqtt_user", mqtt_user);
    S("mqtt_base", mqtt_base);
    B("mqtt_ha_discovery", mqtt_ha_discovery);
    N("manual_default_min", manual_default_min);
    S("lang", lang);
    N("temp_pin", temp_pin);
    N("temp_offset", temp_offset);
    N("flow_pin", flow_pin);
    cJSON *sp = cJSON_AddArrayToObject(j, "soil_pins");
    for (int i = 0; i < IRR_MAX_PROBES; i++) cJSON_AddItemToArray(sp, cJSON_CreateNumber(s->soil_pin[i]));
    cJSON_AddStringToObject(j, "role", s->role == ROLE_EXTENDER ? "extender" : "controller");
    B("link_enabled", link_enabled);
    S("link_host", link_host);
    B("rep_enabled", rep_enabled);
    S("rep_ssid", rep_ssid);
    cJSON *t = cJSON_AddArrayToObject(j, "tokens");
    for (int i = 0; i < MAX_TOKENS; i++) {
        if (!s->tokens[i].name[0]) continue;
        cJSON *x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "id", i);
        cJSON_AddStringToObject(x, "name", s->tokens[i].name);
        cJSON_AddNumberToObject(x, "scope", s->tokens[i].scope);
        if (secrets) cJSON_AddStringToObject(x, "hash", s->tokens[i].hash);
        cJSON_AddItemToArray(t, x);
    }
    if (secrets) {
        S("wifi_pass", wifi_pass);
        S("admin_salt", admin_salt);
        S("admin_hash", admin_hash);
        S("inst_salt", inst_salt);
        S("inst_hash", inst_hash);
        S("mqtt_pass", mqtt_pass);
        S("link_code", link_code);
        S("rep_pass", rep_pass);
        cJSON *pa = cJSON_AddArrayToObject(j, "link_peers");
        for (int i = 0; i < LINK_SLOTS; i++) {
            cJSON *x = cJSON_CreateObject();
            cJSON_AddStringToObject(x, "id", s->peers[i].id);
            cJSON_AddStringToObject(x, "name", s->peers[i].name);
            cJSON_AddNumberToObject(x, "outputs", s->peers[i].outputs);
            cJSON_AddItemToArray(pa, x);
        }
    } else {
        cJSON_AddBoolToObject(j, "mqtt_pass_set", s->mqtt_pass[0] != 0);
        cJSON_AddBoolToObject(j, "link_code_set", s->link_code[0] != 0);
        cJSON_AddBoolToObject(j, "rep_pass_set", s->rep_pass[0] != 0);
    }
    return j;
}

static void gs(const cJSON *j, const char *k, char *dst, size_t n)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(j, k);
    if (cJSON_IsString(x)) snprintf(dst, n, "%s", x->valuestring);
}
static void gb(const cJSON *j, const char *k, bool *dst)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(j, k);
    if (cJSON_IsBool(x)) *dst = cJSON_IsTrue(x);
}
static bool gn(const cJSON *j, const char *k, double *dst)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(j, k);
    if (cJSON_IsNumber(x)) { *dst = x->valuedouble; return true; }
    return false;
}

void settings_from_json(const cJSON *j, app_settings_t *s)
{
    double d;
    gb(j, "provisioned", &s->provisioned);
    gs(j, "device_name", s->device_name, sizeof(s->device_name));
    gs(j, "wifi_ssid", s->wifi_ssid, sizeof(s->wifi_ssid));
    gs(j, "wifi_pass", s->wifi_pass, sizeof(s->wifi_pass));
    gs(j, "admin_salt", s->admin_salt, sizeof(s->admin_salt));
    gs(j, "admin_hash", s->admin_hash, sizeof(s->admin_hash));
    gs(j, "inst_salt", s->inst_salt, sizeof(s->inst_salt));
    gs(j, "inst_hash", s->inst_hash, sizeof(s->inst_hash));
    const cJSON *lg = cJSON_GetObjectItemCaseSensitive(j, "lang");
    if (cJSON_IsString(lg) && (!strcmp(lg->valuestring, "en") || !strcmp(lg->valuestring, "hu"))) strcpy(s->lang, lg->valuestring);
    if (gn(j, "lat", &d) && d >= -90 && d <= 90) s->lat = d;
    if (gn(j, "lon", &d) && d >= -180 && d <= 180) s->lon = d;
    gs(j, "location_name", s->location_name, sizeof(s->location_name));
    if (gn(j, "utc_offset", &d) && d >= -14 * 3600 && d <= 14 * 3600) s->utc_offset_s = (int32_t)d;
    gb(j, "tz_auto", &s->tz_auto);
    gs(j, "tz_name", s->tz_name, sizeof(s->tz_name));
    gb(j, "weather_enabled", &s->weather_enabled);
    gb(j, "mqtt_enabled", &s->mqtt_enabled);
    gs(j, "mqtt_uri", s->mqtt_uri, sizeof(s->mqtt_uri));
    gs(j, "mqtt_user", s->mqtt_user, sizeof(s->mqtt_user));
    gs(j, "mqtt_pass", s->mqtt_pass, sizeof(s->mqtt_pass));
    gs(j, "mqtt_base", s->mqtt_base, sizeof(s->mqtt_base));
    gb(j, "mqtt_ha_discovery", &s->mqtt_ha_discovery);
    if (gn(j, "manual_default_min", &d) && d >= 1 && d <= 240) s->manual_default_min = (uint16_t)d;
    if (gn(j, "temp_pin", &d)) s->temp_pin = board_temp_pin_ok((int)d) ? (int8_t)d : -1;
    if (gn(j, "temp_offset", &d) && d >= -10 && d <= 10) s->temp_offset = (float)d;
    if (gn(j, "flow_pin", &d)) s->flow_pin = board_flow_pin_ok((int)d) ? (int8_t)d : -1;
    if (s->flow_pin >= 0 && s->flow_pin == s->temp_pin) s->flow_pin = -1;     /* one use per pin */
    const cJSON *sp = cJSON_GetObjectItemCaseSensitive(j, "soil_pins");
    if (cJSON_IsArray(sp)) {
        for (int i = 0; i < IRR_MAX_PROBES; i++) {
            const cJSON *x = cJSON_GetArrayItem(sp, i);
            if (!cJSON_IsNumber(x)) continue;
            int p = x->valueint;
            bool ok = board_soil_pin_ok(p) && p != s->temp_pin && p != s->flow_pin;
            for (int k = 0; k < i && ok; k++) ok = s->soil_pin[k] != p;       /* one probe per input */
            s->soil_pin[i] = ok ? (int8_t)p : -1;
        }
    }
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(j, "role");
    if (cJSON_IsString(x)) s->role = strcmp(x->valuestring, "extender") == 0 ? ROLE_EXTENDER : ROLE_CONTROLLER;
    gb(j, "link_enabled", &s->link_enabled);
    gs(j, "link_host", s->link_host, sizeof(s->link_host));
    x = cJSON_GetObjectItemCaseSensitive(j, "link_code");
    if (cJSON_IsString(x)) {
        /* "abcd-efgh" -> "ABCDEFGH" */
        char c[17];
        size_t n = 0;
        for (const char *p = x->valuestring; *p && n < sizeof(c) - 1; p++) {
            if (*p == '-' || *p == ' ') continue;
            c[n++] = (*p >= 'a' && *p <= 'z') ? (char)(*p - 32) : *p;
        }
        c[n] = 0;
        if (n >= 6 || n == 0) memcpy(s->link_code, c, n + 1);
    }
    const cJSON *pa = cJSON_GetObjectItemCaseSensitive(j, "link_peers");
    if (cJSON_IsArray(pa)) {
        int i = 0;
        const cJSON *e;
        cJSON_ArrayForEach(e, pa) {
            if (i >= LINK_SLOTS) break;
            link_peer_t *p = &s->peers[i++];
            memset(p, 0, sizeof(*p));
            gs(e, "id", p->id, sizeof(p->id));
            gs(e, "name", p->name, sizeof(p->name));
            if (gn(e, "outputs", &d) && d >= 0 && d <= LINK_STRIDE) p->outputs = (uint8_t)d;
        }
    }
    gb(j, "rep_enabled", &s->rep_enabled);
    gs(j, "rep_ssid", s->rep_ssid, sizeof(s->rep_ssid));
    x = cJSON_GetObjectItemCaseSensitive(j, "rep_pass");
    if (cJSON_IsString(x) && (strlen(x->valuestring) >= 8 || !x->valuestring[0]) && strlen(x->valuestring) < sizeof(s->rep_pass)) {
        snprintf(s->rep_pass, sizeof(s->rep_pass), "%s", x->valuestring);
    }
    if (!s->rep_ssid[0] || !s->rep_pass[0]) s->rep_enabled = false;
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(j, "tokens");
    if (cJSON_IsArray(t)) {
        const cJSON *x;
        cJSON_ArrayForEach(x, t) {
            double id;
            if (!gn(x, "id", &id) || id < 0 || id >= MAX_TOKENS) continue;
            api_token_t *tk = &s->tokens[(int)id];
            gs(x, "name", tk->name, sizeof(tk->name));
            gs(x, "hash", tk->hash, sizeof(tk->hash));
            if (gn(x, "scope", &d)) tk->scope = (uint8_t)d;
        }
    }
}
