/*
 * Master / zone extender link over MQTT. See link.h and docs/LINK.md.
 *
 * Topics (all below evapo/link/<extender-mac>/):
 *   hello  extender -> master  {"name","outputs","fw","board"}       on every connect
 *   state  extender -> master  {"mask","rssi","fault","failsafe"}   on change and every 10 s
 *   set    master -> extender  {"mask","max","seq"}                 on change and every 2 s
 *
 * Safety: the extender switches everything off when the MQTT session drops or no "set" arrived
 * for LINK_FAILSAFE_S, and each output has its own max-on time ("max", from the master's
 * max run per zone) as a second guard.
 */
#include "link.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "link_broker.h"
#include "mqtt_client.h"

static const char *TAG = "link";

static int64_t mono_ms(void) { return esp_timer_get_time() / 1000; }

/* ================================================================ master */

typedef struct {
    bool online;
    uint32_t ip;
    int8_t rssi;
    uint16_t mask;          /* reported by the extender */
    bool failsafe;
    char fault[24];
    char fw[16];
    int64_t last_seen;
} peer_rt_t;

static peer_rt_t s_rt[LINK_SLOTS];
static uint16_t s_want[LINK_SLOTS];     /* desired output mask, written by the engine hook */
static volatile bool s_dirty;
static volatile bool s_reconfigure;
static uint32_t s_seq;

static int slot_of_output(uint8_t out, uint8_t *ch)
{
    if (!link_is_remote(out)) return -1;
    int slot = out / LINK_STRIDE - 1;
    if (slot < 0 || slot >= LINK_SLOTS) return -1;
    if (ch) *ch = out % LINK_STRIDE;
    return slot;
}

bool link_output_valid(uint8_t out)
{
    if (!link_is_remote(out)) return out < board_info()->n_outputs;
    uint8_t ch;
    int slot = slot_of_output(out, &ch);
    return slot >= 0 && g_set.peers[slot].id[0] && ch < g_set.peers[slot].outputs;
}

bool link_output_online(uint8_t out)
{
    if (!link_is_remote(out)) return true;
    int slot = slot_of_output(out, NULL);
    return slot >= 0 && s_rt[slot].online;
}

void link_set_output(uint8_t out, bool on)
{
    uint8_t ch;
    int slot = slot_of_output(out, &ch);
    if (slot < 0) return;
    uint16_t m = on ? (uint16_t)(s_want[slot] | (1u << ch)) : (uint16_t)(s_want[slot] & ~(1u << ch));
    if (m != s_want[slot]) {
        s_want[slot] = m;
        s_dirty = true;
    }
}

void link_all_off(void)
{
    memset(s_want, 0, sizeof(s_want));
    s_dirty = true;
}

static int slot_of_client(const char *client_id)
{
    if (strncmp(client_id, "ext-", 4) != 0) return -1;
    for (int i = 0; i < LINK_SLOTS; i++) {
        if (g_set.peers[i].id[0] && strcmp(g_set.peers[i].id, client_id + 4) == 0) return i;
    }
    return -1;
}

static bool code_equal(const char *a, const char *b)
{
    size_t n = strlen(a);
    if (n != strlen(b) || n == 0) return false;
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}

static bool valid_mac_id(const char *s)
{
    if (strlen(s) != 12) return false;
    for (int i = 0; i < 12; i++) {
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    }
    return true;
}

static bool hk_auth(void *ctx, const char *client_id, const char *user, const char *pass, char prefix[LB_TOPIC_MAX])
{
    (void)ctx;
    if (strncmp(user, "ext-", 4) != 0 || strcmp(client_id, user) != 0 || !valid_mac_id(user + 4)) return false;
    bool ok = false;
    app_lock();
    if (g_set.role == ROLE_CONTROLLER && g_set.link_enabled && code_equal(pass, g_set.link_code)) {
        int slot = slot_of_client(client_id);
        if (slot < 0) {
            /* pairing: first free slot */
            for (int i = 0; i < LINK_SLOTS && slot < 0; i++) {
                if (!g_set.peers[i].id[0]) slot = i;
            }
            if (slot >= 0) {
                link_peer_t *p = &g_set.peers[slot];
                memset(p, 0, sizeof(*p));
                snprintf(p->id, sizeof(p->id), "%s", user + 4);
                snprintf(p->name, sizeof(p->name), "Extender %d", slot + 1);
                app_save_settings();
                ESP_LOGI(TAG, "paired %s as extender %d", p->id, slot + 1);
            } else {
                ESP_LOGW(TAG, "%s refused: all %d extender slots used", user, LINK_SLOTS);
            }
        }
        if (slot >= 0) {
            snprintf(prefix, LB_TOPIC_MAX, "evapo/link/%s/", user + 4);
            ok = true;
        }
    }
    app_unlock();
    if (!ok) ESP_LOGW(TAG, "link login refused for %s", user);
    return ok;
}

static void hk_client(void *ctx, const char *client_id, bool up, uint32_t ip)
{
    (void)ctx;
    app_lock();
    int slot = slot_of_client(client_id);
    if (slot >= 0) {
        s_rt[slot].online = up;
        s_rt[slot].ip = ip;
        s_rt[slot].last_seen = mono_ms();
        if (!up) s_rt[slot].mask = 0;
        ESP_LOGI(TAG, "extender %d %s", slot + 1, up ? "online" : "offline");
    }
    app_unlock();
    s_dirty = true;     /* push the current mask right away */
    app_notify();
}

/* Give the extender's outputs a zone each (first free zone ids), on first pairing. */
static int add_zones_for(int slot)
{
    int added = 0;
    const link_peer_t *p = &g_set.peers[slot];
    for (uint8_t ch = 0; ch < p->outputs && g_cfg.n_zones < IRR_MAX_ZONES; ch++) {
        uint8_t out = (uint8_t)(LINK_STRIDE * (slot + 1) + ch);
        bool used = g_cfg.master.enabled && g_cfg.master.output == out;
        for (uint8_t i = 0; i < g_cfg.n_zones; i++) used |= g_cfg.zones[i].output == out;
        if (used) continue;
        uint8_t id = 1;
        while (irr_find_zone(&g_cfg, id)) id++;
        irr_zone_t *z = &g_cfg.zones[g_cfg.n_zones++];
        memset(z, 0, sizeof(*z));
        z->id = id;
        z->enabled = true;
        snprintf(z->name, sizeof(z->name), "%.20s %u", p->name, ch + 1);
        z->output = out;
        z->use_master = false;      /* the master valve is usually at the master's own board */
        irr_zone_defaults(z, IRR_ZONE_LAWN);
        g_engine.deficit[id - 1] = 0;
        added++;
    }
    return added;
}

static void hk_publish(void *ctx, const char *client_id, const char *topic, const uint8_t *payload, size_t len)
{
    (void)ctx;
    const char *leaf = strrchr(topic, '/');
    if (!leaf) return;
    leaf++;
    cJSON *j = cJSON_ParseWithLength((const char *)payload, len);
    if (!cJSON_IsObject(j)) { cJSON_Delete(j); return; }
    app_lock();
    int slot = slot_of_client(client_id);
    if (slot >= 0) {
        peer_rt_t *rt = &s_rt[slot];
        link_peer_t *p = &g_set.peers[slot];
        rt->last_seen = mono_ms();
        const cJSON *x;
        if (strcmp(leaf, "hello") == 0) {
            if ((x = cJSON_GetObjectItem(j, "fw")) && cJSON_IsString(x)) snprintf(rt->fw, sizeof(rt->fw), "%s", x->valuestring);
            bool changed = false;
            if ((x = cJSON_GetObjectItem(j, "name")) && cJSON_IsString(x) && x->valuestring[0] && strcmp(p->name, x->valuestring) != 0 &&
                strncmp(p->name, "Extender ", 9) == 0) {
                snprintf(p->name, sizeof(p->name), "%s", x->valuestring);    /* keep a name the user set on the master */
                changed = true;
            }
            x = cJSON_GetObjectItem(j, "outputs");
            if (cJSON_IsNumber(x) && x->valueint > 0 && x->valueint <= LINK_STRIDE && p->outputs == 0) {
                p->outputs = (uint8_t)x->valueint;
                changed = true;
                int n = add_zones_for(slot);
                if (n) app_save_config();
                ESP_LOGI(TAG, "extender %d: %u outputs, %d zones added", slot + 1, p->outputs, n);
            }
            if (changed) app_save_settings();
        } else if (strcmp(leaf, "state") == 0) {
            if ((x = cJSON_GetObjectItem(j, "mask")) && cJSON_IsNumber(x)) rt->mask = (uint16_t)x->valueint;
            if ((x = cJSON_GetObjectItem(j, "rssi")) && cJSON_IsNumber(x)) rt->rssi = (int8_t)x->valueint;
            rt->failsafe = cJSON_IsTrue(cJSON_GetObjectItem(j, "failsafe"));
            x = cJSON_GetObjectItem(j, "fault");
            snprintf(rt->fault, sizeof(rt->fault), "%s", cJSON_IsString(x) ? x->valuestring : "");
        }
    }
    app_unlock();
    cJSON_Delete(j);
    app_notify();
}

static void master_push(void)
{
    char topic[48], msg[64];
    uint16_t want[LINK_SLOTS];
    char ids[LINK_SLOTS][13];
    bool online[LINK_SLOTS];
    app_lock();
    memcpy(want, s_want, sizeof(want));
    uint32_t max_s = g_cfg.max_zone_runtime_s + 60;
    for (int i = 0; i < LINK_SLOTS; i++) {
        snprintf(ids[i], sizeof(ids[i]), "%s", g_set.peers[i].id);
        online[i] = s_rt[i].online;
    }
    app_unlock();
    s_seq++;
    for (int i = 0; i < LINK_SLOTS; i++) {
        if (!ids[i][0] || !online[i]) continue;
        snprintf(topic, sizeof(topic), "evapo/link/%s/set", ids[i]);
        int n = snprintf(msg, sizeof(msg), "{\"mask\":%u,\"max\":%lu,\"seq\":%lu}", want[i], (unsigned long)max_s, (unsigned long)s_seq);
        lb_publish(topic, msg, (size_t)n);
    }
}

static void master_loop(void)
{
    static const lb_hooks_t hooks = { .auth = hk_auth, .on_publish = hk_publish, .on_client = hk_client };
    int64_t last_push = 0;
    for (;;) {
        bool want_run = g_set.link_enabled;
        if (want_run && !lb_running()) {
            if (lb_start(LINK_PORT, &hooks) == 0) ESP_LOGI(TAG, "extender link listening on port %d", LINK_PORT);
            else { ESP_LOGE(TAG, "link port %d: bind failed", LINK_PORT); vTaskDelay(pdMS_TO_TICKS(5000)); continue; }
        } else if (!want_run && lb_running()) {
            lb_stop();
            ESP_LOGI(TAG, "extender link stopped");
        }
        lb_poll(200);
        int64_t t = mono_ms();
        if (lb_running() && (s_dirty || t - last_push >= LINK_REFRESH_MS)) {
            s_dirty = false;
            last_push = t;
            master_push();
        }
    }
}

const char *link_remove(int slot)
{
    if (slot < 0 || slot >= LINK_SLOTS) return "unknown extender";
    char cid[20];
    irr_now_t now;
    app_lock();
    link_peer_t *p = &g_set.peers[slot];
    if (!p->id[0]) { app_unlock(); return "unknown extender"; }
    snprintf(cid, sizeof(cid), "ext-%s", p->id);
    /* drop its zones and the program steps that used them */
    uint8_t lo = (uint8_t)(LINK_STRIDE * (slot + 1)), hi = (uint8_t)(lo + LINK_STRIDE);
    app_now(&now);
    irr_engine_stop_all(&g_engine, &now);
    uint8_t n = 0;
    for (uint8_t i = 0; i < g_cfg.n_zones; i++) {
        if (g_cfg.zones[i].output >= lo && g_cfg.zones[i].output < hi) continue;
        g_cfg.zones[n++] = g_cfg.zones[i];
    }
    bool zones_removed = n != g_cfg.n_zones;
    if (n == 0) {       /* every zone was on the extender: keep one zone on the master's first output */
        irr_zone_t *z = &g_cfg.zones[0];
        memset(z, 0, sizeof(*z));
        z->id = 1;
        z->enabled = true;
        snprintf(z->name, sizeof(z->name), "Zone 1");
        irr_zone_defaults(z, IRR_ZONE_LAWN);
        n = 1;
    }
    g_cfg.n_zones = n;
    for (uint8_t i = 0; i < g_cfg.n_programs; i++) {
        irr_program_t *pr = &g_cfg.programs[i];
        uint8_t k = 0;
        for (uint8_t s = 0; s < pr->n_steps; s++) {
            if (irr_find_zone(&g_cfg, pr->steps[s].zone)) pr->steps[k++] = pr->steps[s];
        }
        pr->n_steps = k;
    }
    if (g_cfg.master.enabled && g_cfg.master.output >= lo && g_cfg.master.output < hi) g_cfg.master.enabled = false;
    irr_engine_config_changed(&g_engine);
    memset(p, 0, sizeof(*p));
    memset(&s_rt[slot], 0, sizeof(s_rt[slot]));
    s_want[slot] = 0;
    if (zones_removed) app_save_config();
    app_save_settings();
    app_unlock();
    lb_kick(cid);
    app_notify();
    return NULL;
}

static void make_code(char out[17])
{
    static const char A[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";    /* no 0/O/1/I */
    for (int i = 0; i < 8; i++) out[i] = A[esp_random() % 32];
    out[8] = 0;
}

const char *link_rename(int slot, const char *name)
{
    if (slot < 0 || slot >= LINK_SLOTS || !name || !name[0]) return "invalid";
    app_lock();
    link_peer_t *p = &g_set.peers[slot];
    if (!p->id[0]) { app_unlock(); return "unknown extender"; }
    snprintf(p->name, sizeof(p->name), "%s", name);
    app_save_settings();
    app_unlock();
    return NULL;
}

void link_new_code(void)
{
    app_lock();
    make_code(g_set.link_code);
    app_save_settings();
    app_unlock();
}

/* ================================================================ extender */

static esp_mqtt_client_handle_t s_cli;
static volatile bool s_ext_connected;
static char s_my_id[13];
static uint16_t s_ext_cmd;          /* last commanded mask */
static uint16_t s_ext_out;          /* applied mask */
static uint16_t s_ext_latched;      /* switched off by the max-on guard until the master releases it */
static uint32_t s_ext_max_s = 7200;
static int64_t s_ext_last_cmd;
static int64_t s_on_since[LINK_STRIDE];
static bool s_ext_failsafe = true;
static char s_ext_fault[24];
static volatile bool s_ext_state_dirty;

static void ext_on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    esp_mqtt_event_handle_t e = data;
    char t[48];
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED: {
        s_ext_connected = true;
        if (strcmp(s_ext_fault, "refused") == 0) s_ext_fault[0] = 0;
        snprintf(t, sizeof(t), "evapo/link/%s/set", s_my_id);
        esp_mqtt_client_subscribe(s_cli, t, 0);
        cJSON *h = cJSON_CreateObject();
        app_lock();
        cJSON_AddStringToObject(h, "name", g_set.device_name);
        app_unlock();
        cJSON_AddNumberToObject(h, "outputs", board_info()->n_outputs > LINK_STRIDE ? LINK_STRIDE : board_info()->n_outputs);
        cJSON_AddStringToObject(h, "fw", FW_VERSION);
        cJSON_AddStringToObject(h, "board", board_info()->name);
        char *txt = cJSON_PrintUnformatted(h);
        cJSON_Delete(h);
        snprintf(t, sizeof(t), "evapo/link/%s/hello", s_my_id);
        esp_mqtt_client_publish(s_cli, t, txt, 0, 0, 0);
        cJSON_free(txt);
        s_ext_state_dirty = true;
        ESP_LOGI(TAG, "connected to master");
        app_notify();
        break;
    }
    case MQTT_EVENT_DISCONNECTED:
        if (s_ext_connected) ESP_LOGW(TAG, "master connection lost");
        s_ext_connected = false;
        app_notify();
        break;
    case MQTT_EVENT_DATA: {
        if (e->data_len > 200 || e->current_data_offset) break;
        cJSON *j = cJSON_ParseWithLength(e->data, e->data_len);
        const cJSON *m = cJSON_GetObjectItem(j, "mask");
        const cJSON *mx = cJSON_GetObjectItem(j, "max");
        if (cJSON_IsNumber(m)) {
            app_lock();
            s_ext_cmd = (uint16_t)m->valueint;
            s_ext_latched &= s_ext_cmd;     /* released once the master clears the bit */
            if (cJSON_IsNumber(mx) && mx->valuedouble >= 60) s_ext_max_s = (uint32_t)mx->valuedouble;
            s_ext_last_cmd = mono_ms();
            app_unlock();
        }
        cJSON_Delete(j);
        break;
    }
    case MQTT_EVENT_ERROR:
        if (e->error_handle && e->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
            snprintf(s_ext_fault, sizeof(s_ext_fault), "refused");
            ESP_LOGW(TAG, "master refused the login (pairing code, or all extender slots used)");
        }
        break;
    default:
        break;
    }
}

static void ext_client_start(void)
{
    static char uri[96], user[20], pass[17];
    if (s_cli) {
        esp_mqtt_client_stop(s_cli);
        esp_mqtt_client_destroy(s_cli);
        s_cli = NULL;
        s_ext_connected = false;
    }
    app_lock();
    if (strstr(g_set.link_host, "://")) snprintf(uri, sizeof(uri), "%s", g_set.link_host);
    else if (strchr(g_set.link_host, ':')) snprintf(uri, sizeof(uri), "mqtt://%s", g_set.link_host);
    else snprintf(uri, sizeof(uri), "mqtt://%s:%d", g_set.link_host, LINK_PORT);
    snprintf(pass, sizeof(pass), "%s", g_set.link_code);
    bool ok = g_set.link_host[0] && g_set.link_code[0];
    app_unlock();
    snprintf(user, sizeof(user), "ext-%s", s_my_id);
    s_ext_fault[0] = 0;
    if (!ok) {
        snprintf(s_ext_fault, sizeof(s_ext_fault), "not configured");
        return;
    }
    esp_mqtt_client_config_t c = {
        .broker.address.uri = uri,
        .credentials.client_id = user,
        .credentials.username = user,
        .credentials.authentication.password = pass,
        .session.keepalive = 10,
        .session.disable_clean_session = false,
        .network.reconnect_timeout_ms = 3000,
        .network.timeout_ms = 5000,
        .buffer.size = 512,
    };
    s_cli = esp_mqtt_client_init(&c);
    esp_mqtt_client_register_event(s_cli, ESP_EVENT_ANY_ID, ext_on_event, NULL);
    esp_mqtt_client_start(s_cli);
    ESP_LOGI(TAG, "extender: connecting to %s as %s", uri, user);
}

static void ext_publish_state(void)
{
    if (!s_cli || !s_ext_connected) return;
    char t[48], msg[128];
    snprintf(t, sizeof(t), "evapo/link/%s/state", s_my_id);
    int n = snprintf(msg, sizeof(msg), "{\"mask\":%u,\"rssi\":%d,\"failsafe\":%s,\"fault\":\"%s\"}",
                     s_ext_out, g_net.rssi, s_ext_failsafe ? "true" : "false", s_ext_fault);
    esp_mqtt_client_publish(s_cli, t, msg, n, 0, 0);
}

static void extender_loop(void)
{
    ext_client_start();
    uint8_t n_out = board_info()->n_outputs > LINK_STRIDE ? LINK_STRIDE : board_info()->n_outputs;
    int64_t last_state = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        if (s_reconfigure) {
            s_reconfigure = false;
            ext_client_start();
        }
        int64_t t = mono_ms();
        app_lock();
        bool fs = !s_ext_connected || !s_ext_last_cmd || t - s_ext_last_cmd > LINK_FAILSAFE_S * 1000;
        uint16_t want = fs ? 0 : (uint16_t)(s_ext_cmd & ~s_ext_latched);
        for (uint8_t ch = 0; ch < n_out; ch++) {
            uint16_t bit = (uint16_t)(1u << ch);
            if ((want & bit) && s_on_since[ch] && t - s_on_since[ch] > (int64_t)s_ext_max_s * 1000) {
                s_ext_latched |= bit;
                want &= (uint16_t)~bit;
                snprintf(s_ext_fault, sizeof(s_ext_fault), "max_on %u", ch + 1);
                ESP_LOGW(TAG, "output %u on for more than %lu s: off", ch + 1, (unsigned long)s_ext_max_s);
            }
            bool on = want & bit, was = s_ext_out & bit;
            if (on != was) {
                board_set_output(ch, on);
                s_on_since[ch] = on ? t : 0;
            }
        }
        bool changed = want != s_ext_out || fs != s_ext_failsafe;
        if (fs && !s_ext_failsafe && s_ext_out) ESP_LOGW(TAG, "failsafe: no command from the master, outputs off");
        s_ext_out = want;
        s_ext_failsafe = fs;
        app_unlock();
        if (changed) app_notify();
        if (changed || s_ext_state_dirty || t - last_state > 10000) {
            s_ext_state_dirty = false;
            last_state = t;
            ext_publish_state();
        }
    }
}

/* ================================================================ common */

static void link_task(void *arg)
{
    (void)arg;
    if (g_set.role == ROLE_EXTENDER) extender_loop();
    else master_loop();
}

void link_start(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_my_id, sizeof(s_my_id), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    app_lock();
    if (g_set.role == ROLE_CONTROLLER && !g_set.link_code[0]) {
        make_code(g_set.link_code);
        app_save_settings();
    }
    app_unlock();
    xTaskCreate(link_task, "link", 6144, NULL, 5, NULL);
}

void link_reconfigure(void)
{
    s_reconfigure = true;
}

void link_ext_summary(bool *connected, bool *failsafe, uint16_t *mask)
{
    *connected = s_ext_connected;
    *failsafe = s_ext_failsafe;
    *mask = s_ext_out;
}

static const char *ip_str(uint32_t ip, char buf[16])
{
    const uint8_t *b = (const uint8_t *)&ip;
    snprintf(buf, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    return buf;
}

cJSON *link_status_json(void)
{
    cJSON *j = cJSON_CreateObject();
    char ip[16];
    if (g_set.role == ROLE_EXTENDER) {
        int64_t t = mono_ms();
        cJSON_AddStringToObject(j, "role", "extender");
        cJSON_AddStringToObject(j, "id", s_my_id);
        cJSON_AddStringToObject(j, "host", g_set.link_host);
        cJSON_AddBoolToObject(j, "code_set", g_set.link_code[0] != 0);
        cJSON_AddBoolToObject(j, "connected", s_ext_connected);
        cJSON_AddBoolToObject(j, "failsafe", s_ext_failsafe);
        cJSON_AddNumberToObject(j, "outputs", board_info()->n_outputs > LINK_STRIDE ? LINK_STRIDE : board_info()->n_outputs);
        cJSON_AddNumberToObject(j, "mask", s_ext_out);
        cJSON_AddNumberToObject(j, "last_cmd", s_ext_last_cmd ? (double)((t - s_ext_last_cmd) / 1000) : -1);
        cJSON_AddStringToObject(j, "fault", s_ext_fault);
        return j;
    }
    cJSON_AddStringToObject(j, "role", "controller");
    cJSON_AddBoolToObject(j, "enabled", g_set.link_enabled);
    cJSON_AddBoolToObject(j, "listening", lb_running());
    cJSON_AddStringToObject(j, "ip", g_net.ip);
    cJSON_AddNumberToObject(j, "port", LINK_PORT);
    cJSON_AddStringToObject(j, "code", g_set.link_code);
    cJSON_AddNumberToObject(j, "slots", LINK_SLOTS);
    cJSON *arr = cJSON_AddArrayToObject(j, "extenders");
    for (int i = 0; i < LINK_SLOTS; i++) {
        const link_peer_t *p = &g_set.peers[i];
        if (!p->id[0]) continue;
        const peer_rt_t *rt = &s_rt[i];
        cJSON *x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "slot", i);
        cJSON_AddStringToObject(x, "id", p->id);
        cJSON_AddStringToObject(x, "name", p->name);
        cJSON_AddNumberToObject(x, "outputs", p->outputs);
        cJSON_AddBoolToObject(x, "online", rt->online);
        cJSON_AddStringToObject(x, "ip", rt->online ? ip_str(rt->ip, ip) : "");
        cJSON_AddNumberToObject(x, "rssi", rt->rssi);
        cJSON_AddStringToObject(x, "fw", rt->fw);
        cJSON_AddNumberToObject(x, "mask", rt->mask);
        cJSON_AddBoolToObject(x, "failsafe", rt->failsafe);
        cJSON_AddStringToObject(x, "fault", rt->fault);
        cJSON *zs = cJSON_AddArrayToObject(x, "zones");
        for (uint8_t k = 0; k < g_cfg.n_zones; k++) {
            if (slot_of_output(g_cfg.zones[k].output, NULL) == i) cJSON_AddItemToArray(zs, cJSON_CreateNumber(g_cfg.zones[k].id));
        }
        cJSON_AddItemToArray(arr, x);
    }
    return j;
}

cJSON *link_outputs_json(void)
{
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < LINK_SLOTS; i++) {
        const link_peer_t *p = &g_set.peers[i];
        if (!p->id[0]) continue;
        for (uint8_t ch = 0; ch < p->outputs; ch++) {
            cJSON *x = cJSON_CreateObject();
            char label[48];
            snprintf(label, sizeof(label), "%s · %u", p->name, ch + 1);
            cJSON_AddNumberToObject(x, "output", LINK_STRIDE * (i + 1) + ch);
            cJSON_AddStringToObject(x, "label", label);
            cJSON_AddBoolToObject(x, "online", s_rt[i].online);
            cJSON_AddItemToArray(arr, x);
        }
    }
    return arr;
}
