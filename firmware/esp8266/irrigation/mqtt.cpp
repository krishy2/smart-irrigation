/*
 * MQTT (docs/MQTT.md): state, events, config, commands, Home Assistant discovery.
 * Plain MQTT 3.1.1 over TCP (LAN only, no TLS). A small client is built in so that the
 * retain flag of incoming messages is visible (retained commands are ignored) and
 * 4 KB config payloads fit.
 */
#include <ESP8266WiFi.h>

#include "app.h"

#define RX_MAX (IRR_API_MAX_PAYLOAD + 160)
#define KEEPALIVE_S 30

/* ------------------------------------------------------------ MQTT client */

class MiniMqtt {
public:
    bool connect(const char *host, uint16_t port, const char *id, const char *user, const char *pass,
                 const char *will_topic, const char *will_msg)
    {
        _c.stop();
        _c.setTimeout(3000);
        if (!_c.connect(host, port)) return false;
        _c.setNoDelay(true);
        uint8_t flags = 0x02 | 0x04 | 0x20;                 /* clean session, will, will retain, will QoS 0 */
        if (user && *user) flags |= 0x80;
        if (pass && *pass) flags |= 0x40;
        size_t len = 10 + 2 + strlen(id) + 2 + strlen(will_topic) + 2 + strlen(will_msg);
        if (flags & 0x80) len += 2 + strlen(user);
        if (flags & 0x40) len += 2 + strlen(pass);
        header(0x10, len);
        const uint8_t vh[] = { 0, 4, 'M', 'Q', 'T', 'T', 4, flags, 0, KEEPALIVE_S };
        _c.write(vh, sizeof(vh));
        str(id);
        str(will_topic);
        str(will_msg);
        if (flags & 0x80) str(user);
        if (flags & 0x40) str(pass);
        uint32_t t = millis();
        while (_c.connected() && _c.available() < 4 && millis() - t < 3000) delay(10);
        uint8_t ack[4];
        if (_c.available() < 4 || _c.read(ack, 4) != 4 || ack[0] != 0x20 || ack[3] != 0) {
            _c.stop();
            return false;
        }
        _last_rx = _last_tx = millis();
        _state = 0;
        return true;
    }

    bool connected() { return _c.connected(); }
    void stop() { _c.stop(); }

    bool publish(const char *topic, const char *payload, bool retain)
    {
        if (!_c.connected()) return false;
        size_t tl = strlen(topic), pl = strlen(payload);
        header(retain ? 0x31 : 0x30, 2 + tl + pl);
        str(topic);
        size_t w = _c.write((const uint8_t *)payload, pl);
        _last_tx = millis();
        return w == pl;
    }

    bool subscribe(const char *topic)
    {
        if (!_c.connected()) return false;
        header(0x82, 2 + 2 + strlen(topic) + 1);
        const uint8_t pid[] = { 0, 1 };
        _c.write(pid, 2);
        str(topic);
        const uint8_t qos = 0;
        _c.write(&qos, 1);
        _last_tx = millis();
        return true;
    }

    /* cb(topic, payload, retained) for each PUBLISH received. */
    template <typename F> void loop(F cb)
    {
        if (!_c.connected()) return;
        uint32_t now = millis();
        if (now - _last_tx > KEEPALIVE_S * 500UL) {
            const uint8_t ping[] = { 0xC0, 0 };
            _c.write(ping, 2);
            _last_tx = now;
        }
        if (now - _last_rx > KEEPALIVE_S * 1500UL) {
            _c.stop();
            return;
        }
        while (_c.available()) {
            int b = _c.read();
            if (b < 0) break;
            _last_rx = now;
            if (_state == 0) {                  /* fixed header */
                _type = (uint8_t)b;
                _len = 0;
                _mult = 1;
                _state = 1;
            } else if (_state == 1) {           /* remaining length */
                _len += (b & 127) * _mult;
                _mult *= 128;
                if (!(b & 128)) {
                    _pos = 0;
                    _state = _len ? 2 : 0;
                    free(_buf);
                    _buf = nullptr;
                    /* only PUBLISH payloads are kept; anything larger than the limit is skipped */
                    if ((_type & 0xF0) == 0x30 && _len <= RX_MAX) _buf = (uint8_t *)malloc(_len);
                }
            } else {
                if (_buf) _buf[_pos] = (uint8_t)b;
                _pos++;
                if (_pos >= _len) {
                    _state = 0;
                    if (_buf) packet(cb);
                    free(_buf);
                    _buf = nullptr;
                }
            }
        }
    }

private:
    template <typename F> void packet(F cb)
    {
        if ((_type & 0xF0) != 0x30 || _len < 2) return;     /* only PUBLISH matters */
        uint16_t tl = (uint16_t)(_buf[0] << 8 | _buf[1]);
        uint8_t qos = (_type >> 1) & 3;
        size_t off = 2 + tl + (qos ? 2 : 0);
        if (off > _len || tl > 127) return;
        if (qos == 1) {
            const uint8_t ack[] = { 0x40, 2, _buf[2 + tl], _buf[3 + tl] };
            _c.write(ack, 4);
        }
        char topic[128];
        memcpy(topic, _buf + 2, tl);
        topic[tl] = 0;
        size_t pl = _len - off;
        char *payload = (char *)malloc(pl + 1);
        if (!payload) return;
        memcpy(payload, _buf + off, pl);
        payload[pl] = 0;
        cb(topic, payload, (_type & 1) != 0);
        free(payload);
    }

    void header(uint8_t type, size_t len)
    {
        uint8_t h[5];
        size_t n = 0;
        h[n++] = type;
        do {
            uint8_t d = len % 128;
            len /= 128;
            h[n++] = d | (len ? 128 : 0);
        } while (len && n < 5);
        _c.write(h, n);
    }

    void str(const char *s)
    {
        size_t l = strlen(s);
        const uint8_t h[] = { (uint8_t)(l >> 8), (uint8_t)l };
        _c.write(h, 2);
        _c.write((const uint8_t *)s, l);
    }

    WiFiClient _c;
    uint32_t _last_rx = 0, _last_tx = 0;
    uint8_t _state = 0, _type = 0;
    size_t _len = 0, _mult = 1, _pos = 0;
    uint8_t *_buf = nullptr;
};

static MiniMqtt s_mq;
static char s_base[48];
static bool s_connected;
static bool s_cfg_dirty = true;
static uint32_t s_retry_at;
static char *s_last_state;

bool mqtt_connected() { return s_connected; }
void mqtt_config_dirty() { s_cfg_dirty = true; }

static void pub(const char *sub, const char *payload, bool retain)
{
    if (!s_connected) return;
    char topic[96];
    snprintf(topic, sizeof(topic), "%s/%s", s_base, sub);
    s_mq.publish(topic, payload, retain);
}

static void pub_json(const char *sub, cJSON *j, bool retain)
{
    char *t = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (t) {
        pub(sub, t, retain);
        cJSON_free(t);
    }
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

void mqtt_publish_state()
{
    if (!s_connected) return;
    cJSON *st = app_state_json();
    char *txt = cJSON_PrintUnformatted(st);
    if (txt && (!s_last_state || strcmp(txt, s_last_state) != 0)) {
        pub("state", txt, true);
        const cJSON *z;
        cJSON_ArrayForEach(z, cJSON_GetObjectItem(st, "zones")) {
            char sub[24];
            snprintf(sub, sizeof(sub), "zone/%d/state", cJSON_GetObjectItem(z, "id")->valueint);
            pub_json(sub, cJSON_Duplicate(z, true), true);
        }
        pub_json("sensors", cJSON_Duplicate(cJSON_GetObjectItem(st, "sensors"), true), true);
        cJSON *wc = cJSON_CreateObject();
        if (g_weather.valid) {
            cJSON_AddNumberToObject(wc, "et0", g_weather.et0[1]);
            cJSON_AddNumberToObject(wc, "rain_fc", g_weather.rain[1]);
        }
        cJSON_AddNumberToObject(wc, "factor", (int)(irr_percent_factor(&g_cfg, &g_engine.weather) * 100 + 0.5f));
        irr_skip_t sk = irr_check_skip(&g_cfg.skip, &g_engine.weather, &g_engine.sensors);
        if (sk) cJSON_AddStringToObject(wc, "skip", irr_skip_name(sk));
        else cJSON_AddNullToObject(wc, "skip");
        pub_json("weather", wc, true);
        free(s_last_state);
        s_last_state = txt;
        txt = nullptr;
    }
    cJSON_free(txt);
    cJSON_Delete(st);
}

static void publish_config()
{
    s_cfg_dirty = false;
    char sub[32], rev[12];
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
            pub(sub, "", true);         /* clear retained */
        }
        yield();
    }
    pub_json("config/programs", ids, true);
    pub_json("config/system", irr_json_system(&g_cfg, g_set.manual_default_min), true);
    pub_json("config/location", irr_json_location(&g_set.loc), true);
    snprintf(rev, sizeof(rev), "%lu", (unsigned long)g_config_rev);
    pub("config/rev", rev, true);
}

/* ---------------------------------------------------------- HA discovery */

static void ha_discovery()
{
    char topic[128], uid[40], t2[96];
    for (uint8_t i = 0; i < g_cfg.n_zones; i++) {
        const irr_zone_t *z = &g_cfg.zones[i];
        cJSON *c = cJSON_CreateObject();
        snprintf(uid, sizeof(uid), "%s_zone%u", g_device_id, z->id);
        cJSON_AddStringToObject(c, "name", z->name);
        cJSON_AddStringToObject(c, "unique_id", uid);
        snprintf(t2, sizeof(t2), "%s/zone/%u/state", s_base, z->id);
        cJSON_AddStringToObject(c, "state_topic", t2);
        cJSON_AddStringToObject(c, "value_template", "{{ 'ON' if value_json.on else 'OFF' }}");
        snprintf(t2, sizeof(t2), "%s/cmd/zone/%u", s_base, z->id);
        cJSON_AddStringToObject(c, "command_topic", t2);
        cJSON_AddStringToObject(c, "icon", "mdi:sprinkler-variant");
        snprintf(t2, sizeof(t2), "%s/status", s_base);
        cJSON_AddStringToObject(c, "availability_topic", t2);
        cJSON *dev = cJSON_AddObjectToObject(c, "device");
        cJSON_AddItemToArray(cJSON_AddArrayToObject(dev, "identifiers"), cJSON_CreateString(g_device_id));
        cJSON_AddStringToObject(dev, "name", g_set.device_name);
        cJSON_AddStringToObject(dev, "model", FW_MODEL);
        cJSON_AddStringToObject(dev, "sw_version", FW_VERSION);
        char *txt = cJSON_PrintUnformatted(c);
        cJSON_Delete(c);
        snprintf(topic, sizeof(topic), "homeassistant/switch/%s/config", uid);
        if (txt) s_mq.publish(topic, txt, true);
        cJSON_free(txt);
        yield();
    }
    static const struct { const char *comp, *key, *name, *tmpl, *unit, *src; } S[] = {
        { "sensor", "et0", "ET0 today", "{{ value_json.et0 }}", "mm", "weather" },
        { "sensor", "factor", "Weather adjustment", "{{ value_json.factor }}", "%", "weather" },
        { "sensor", "next", "Next run", "{{ value_json.next_run.at if value_json.next_run else 'none' }}", nullptr, "state" },
        { "sensor", "temp", "Garden temperature", "{{ value_json.temp }}", "\u00b0C", "sensors" },
        { "binary_sensor", "dormant", "Winter shutdown", "{{ 'ON' if value_json.season.dormant else 'OFF' }}", nullptr, "state" },
        { "button", "stop", "Stop all", nullptr, nullptr, nullptr },
    };
    for (const auto &e : S) {
        snprintf(uid, sizeof(uid), "%s_%s", g_device_id, e.key);
        bool temp = !strcmp(e.key, "temp");
        if (temp && g_set.temp_pin < 0) {         /* no sensor: remove the entity */
            snprintf(topic, sizeof(topic), "homeassistant/%s/%s/config", e.comp, uid);
            s_mq.publish(topic, "", true);
            continue;
        }
        cJSON *c = cJSON_CreateObject();
        if (temp) cJSON_AddStringToObject(c, "device_class", "temperature");
        cJSON_AddStringToObject(c, "name", e.name);
        cJSON_AddStringToObject(c, "unique_id", uid);
        if (e.src) {
            snprintf(t2, sizeof(t2), "%s/%s", s_base, e.src);
            cJSON_AddStringToObject(c, "state_topic", t2);
            cJSON_AddStringToObject(c, "value_template", e.tmpl);
        } else {
            snprintf(t2, sizeof(t2), "%s/cmd/stop_all", s_base);
            cJSON_AddStringToObject(c, "command_topic", t2);
            cJSON_AddStringToObject(c, "payload_press", "{}");
        }
        if (e.unit) cJSON_AddStringToObject(c, "unit_of_measurement", e.unit);
        cJSON *dev = cJSON_AddObjectToObject(c, "device");
        cJSON_AddItemToArray(cJSON_AddArrayToObject(dev, "identifiers"), cJSON_CreateString(g_device_id));
        char *txt = cJSON_PrintUnformatted(c);
        cJSON_Delete(c);
        snprintf(topic, sizeof(topic), "homeassistant/%s/%s/config", e.comp, uid);
        if (txt) s_mq.publish(topic, txt, true);
        cJSON_free(txt);
        yield();
    }
}

/* -------------------------------------------------------------- commands */

static void on_message(const char *topic, const char *payload, bool retained)
{
    size_t bl = strlen(s_base);
    if (retained || strncmp(topic, s_base, bl) != 0 || strncmp(topic + bl, "/cmd/", 5) != 0) return;
    const char *sub = topic + bl + 5;

    irr_now_t n;
    app_now(&n);
    irr_api_ctx_t c = {};
    c.cfg = &g_cfg;
    c.scratch = &g_scratch;
    c.engine = &g_engine;
    c.loc = &g_set.loc;
    c.manual_default_min = &g_set.manual_default_min;
    c.ext_rain = &g_ext_rain;
    c.n_outputs = N_OUTPUTS;
    c.now = &n;
    irr_api_result_t res;
    int f = irr_api_handle(&c, sub, payload, &res);
    if (f & IRR_API_SETTINGS) app_save_settings();
    if (f & IRR_API_CONFIG) app_save_config();
    if (f & IRR_API_RUNTIME) app_save_runtime();
    if (f & IRR_API_REPUBLISH) s_cfg_dirty = true;
    if (f & IRR_API_RESULT) pub_json("config/result", irr_api_result_json(&res, g_config_rev), false);
    if (f & IRR_API_WEATHER) weather_refresh_now();
    if ((f & IRR_API_RESULT) && !res.ok) Serial.printf("cmd/%s rejected: %s\n", sub, res.error);
    app_notify();
}

/* ------------------------------------------------------------ connection */

static bool parse_uri(const char *uri, char *host, size_t hn, uint16_t *port)
{
    const char *p = strstr(uri, "://");
    if (p) {
        if (strncmp(uri, "mqtt://", 7) != 0 && strncmp(uri, "tcp://", 6) != 0) return false;     /* no TLS */
        p += 3;
    } else {
        p = uri;
    }
    const char *colon = strchr(p, ':');
    size_t l = colon ? (size_t)(colon - p) : strlen(p);
    if (!l || l >= hn) return false;
    memcpy(host, p, l);
    host[l] = 0;
    *port = colon ? (uint16_t)atoi(colon + 1) : 1883;
    return *port != 0;
}

void mqtt_start()
{
    snprintf(s_base, sizeof(s_base), "%s", g_set.mqtt_base);
    s_retry_at = 0;
}

void mqtt_restart()
{
    if (s_connected) pub("status", "offline", true);
    s_mq.stop();
    s_connected = false;
    mqtt_start();
}

void mqtt_loop()
{
    if (!g_set.mqtt_enabled || !g_set.mqtt_uri[0] || !g_net.sta_connected) {
        if (s_connected) mqtt_restart();
        return;
    }
    if (s_connected && !s_mq.connected()) {
        s_connected = false;
        s_retry_at = millis() + 5000;
        Serial.println("MQTT disconnected");
    }
    if (!s_connected) {
        if ((int32_t)(millis() - s_retry_at) < 0) return;
        s_retry_at = millis() + 10000;
        char host[64], will[64], id[32];
        uint16_t port;
        if (!parse_uri(g_set.mqtt_uri, host, sizeof(host), &port)) return;
        snprintf(will, sizeof(will), "%s/status", s_base);
        snprintf(id, sizeof(id), "evapo-%s", g_device_id);
        if (!s_mq.connect(host, port, id, g_set.mqtt_user, g_set.mqtt_pass, will, "offline")) return;
        s_connected = true;
        Serial.println("MQTT connected");
        pub("status", "online", true);
        char t[80];
        snprintf(t, sizeof(t), "%s/cmd/#", s_base);
        s_mq.subscribe(t);
        if (g_set.mqtt_ha_discovery) ha_discovery();
        pub_json("info", app_info_json(), true);
        free(s_last_state);
        s_last_state = nullptr;
        s_cfg_dirty = true;
        app_notify();
    }
    s_mq.loop(on_message);
    if (s_connected && s_cfg_dirty) publish_config();
}
