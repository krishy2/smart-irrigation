/* Device settings: JSON (de)serialisation, password hashing. Same fields as the ESP32. */
#include <bearssl/bearssl_hash.h>

#include "app.h"

void sha256_hex(const char *in, char out[65])
{
    br_sha256_context c;
    uint8_t h[32];
    br_sha256_init(&c);
    br_sha256_update(&c, in, strlen(in));
    br_sha256_out(&c, h);
    for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", h[i]);
    out[64] = 0;
}

void random_hex(char *out, size_t n)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) out[i] = hex[RANDOM_REG32 & 15];
    out[n] = 0;
}

static void hash_pw(const char *salt, const char *pw, char out[65])
{
    char buf[160];
    snprintf(buf, sizeof(buf), "%s:%s", salt, pw);
    sha256_hex(buf, out);
    for (int i = 0; i < 1000; i++) {
        snprintf(buf, sizeof(buf), "%s:%s", salt, out);
        sha256_hex(buf, out);
        if ((i & 127) == 0) yield();
    }
}

void settings_set_password(app_settings_t *s, const char *pw)
{
    random_hex(s->admin_salt, 16);
    hash_pw(s->admin_salt, pw, s->admin_hash);
}

bool settings_check_password(const app_settings_t *s, const char *pw)
{
    if (!s->admin_hash[0]) return false;
    char h[65];
    hash_pw(s->admin_salt, pw, h);
    uint8_t diff = 0;
    for (int i = 0; i < 64; i++) diff |= (uint8_t)(h[i] ^ s->admin_hash[i]);
    return diff == 0;
}

void settings_defaults(app_settings_t *s)
{
    memset(s, 0, sizeof(*s));
    snprintf(s->device_name, sizeof(s->device_name), "Evapo %s", g_device_id + 2);
    s->loc.tz_auto = true;
    s->loc.weather_enabled = true;
    s->mqtt_ha_discovery = true;
    snprintf(s->mqtt_base, sizeof(s->mqtt_base), "evapo/%s", g_device_id);
    s->manual_default_min = 10;
    s->temp_pin = -1;
    s->flow_pin = -1;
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
    N("lat", loc.lat);
    N("lon", loc.lon);
    S("location_name", loc.name);
    N("utc_offset", loc.utc_offset_s);
    B("tz_auto", loc.tz_auto);
    S("tz_name", loc.tz_name);
    B("weather_enabled", loc.weather_enabled);
    B("mqtt_enabled", mqtt_enabled);
    S("mqtt_uri", mqtt_uri);
    S("mqtt_user", mqtt_user);
    S("mqtt_base", mqtt_base);
    B("mqtt_ha_discovery", mqtt_ha_discovery);
    N("manual_default_min", manual_default_min);
    N("temp_pin", temp_pin);
    N("temp_offset", temp_offset);
    N("flow_pin", flow_pin);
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
        S("admin_salt", admin_salt);
        S("admin_hash", admin_hash);
        S("mqtt_pass", mqtt_pass);
    } else {
        cJSON_AddBoolToObject(j, "mqtt_pass_set", s->mqtt_pass[0] != 0);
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

void settings_from_json(const cJSON *j, app_settings_t *s)
{
    gb(j, "provisioned", &s->provisioned);
    gs(j, "device_name", s->device_name, sizeof(s->device_name));
    gs(j, "wifi_ssid", s->wifi_ssid, sizeof(s->wifi_ssid));
    gs(j, "admin_salt", s->admin_salt, sizeof(s->admin_salt));
    gs(j, "admin_hash", s->admin_hash, sizeof(s->admin_hash));
    irr_json_parse_location(j, &s->loc);       /* lat, lon, location_name, tz, weather_enabled */
    gb(j, "mqtt_enabled", &s->mqtt_enabled);
    gs(j, "mqtt_uri", s->mqtt_uri, sizeof(s->mqtt_uri));
    gs(j, "mqtt_user", s->mqtt_user, sizeof(s->mqtt_user));
    gs(j, "mqtt_pass", s->mqtt_pass, sizeof(s->mqtt_pass));
    gs(j, "mqtt_base", s->mqtt_base, sizeof(s->mqtt_base));
    gb(j, "mqtt_ha_discovery", &s->mqtt_ha_discovery);
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(j, "manual_default_min");
    if (cJSON_IsNumber(m) && m->valuedouble >= 1 && m->valuedouble <= 240) s->manual_default_min = (uint16_t)m->valuedouble;
    const cJSON *tp = cJSON_GetObjectItemCaseSensitive(j, "temp_pin");
    if (cJSON_IsNumber(tp)) s->temp_pin = board_temp_pin_ok(tp->valueint) ? (int8_t)tp->valueint : -1;
    const cJSON *fp = cJSON_GetObjectItemCaseSensitive(j, "flow_pin");
    if (cJSON_IsNumber(fp)) s->flow_pin = board_temp_pin_ok(fp->valueint) ? (int8_t)fp->valueint : -1;
    if (s->flow_pin >= 0 && s->flow_pin == s->temp_pin) s->flow_pin = -1;     /* one use per pin */
    const cJSON *to = cJSON_GetObjectItemCaseSensitive(j, "temp_offset");
    if (cJSON_IsNumber(to) && to->valuedouble >= -10 && to->valuedouble <= 10) s->temp_offset = (float)to->valuedouble;
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(j, "tokens");
    if (cJSON_IsArray(t)) {
        const cJSON *x;
        cJSON_ArrayForEach(x, t) {
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(x, "id");
            if (!cJSON_IsNumber(id) || id->valueint < 0 || id->valueint >= MAX_TOKENS) continue;
            api_token_t *tk = &s->tokens[id->valueint];
            gs(x, "name", tk->name, sizeof(tk->name));
            gs(x, "hash", tk->hash, sizeof(tk->hash));
            const cJSON *sc = cJSON_GetObjectItemCaseSensitive(x, "scope");
            if (cJSON_IsNumber(sc)) tk->scope = (uint8_t)sc->valueint;
        }
    }
}
