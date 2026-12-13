/* Event history: RAM ring buffer, persisted to NVS (debounced). */
#include <string.h>

#include "app.h"
#include "irr/json.h"
#include "nvs.h"

#define HIST_N 160

static history_entry_t s_ring[HIST_N];
static uint16_t s_head;     /* next write */
static uint16_t s_count;
static bool s_dirty;

void history_init(void)
{
    nvs_handle_t h;
    if (nvs_open("irr", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t len = sizeof(s_ring);
    if (nvs_get_blob(h, "hist", s_ring, &len) == ESP_OK && len == sizeof(s_ring)) {
        uint16_t meta[2];
        size_t ml = sizeof(meta);
        if (nvs_get_blob(h, "hist_meta", meta, &ml) == ESP_OK && meta[0] < HIST_N && meta[1] <= HIST_N) {
            s_head = meta[0];
            s_count = meta[1];
        }
    }
    nvs_close(h);
}

void history_flush(void)
{
    if (!s_dirty) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open("irr", NVS_READWRITE, &h) == ESP_OK) {
        uint16_t meta[2] = { s_head, s_count };
        nvs_set_blob(h, "hist", s_ring, sizeof(s_ring));
        nvs_set_blob(h, "hist_meta", meta, sizeof(meta));
        nvs_commit(h);
        nvs_close(h);
        s_dirty = false;
    }
}

void history_add(const irr_event_t *ev, uint32_t ts)
{
    /* ZONE_START is implied by ZONE_STOP (with duration); keep the log compact. */
    if (ev->type == IRR_EV_ZONE_START) {
        return;
    }
    history_entry_t *e = &s_ring[s_head];
    e->ts = ts;
    e->type = (uint8_t)ev->type;
    e->zone = ev->zone;
    e->program = ev->program;
    e->source = (uint8_t)ev->source;
    e->skip = (uint8_t)ev->skip;
    e->factor = ev->factor_pct;
    if (ev->type == IRR_EV_ALERT) {         /* alert type in skip, l/min x 10 in factor */
        e->skip = (uint8_t)ev->alert;
        e->factor = (uint16_t)(ev->lpm * 10 + 0.5f);
    }
    e->seconds = ev->seconds;
    s_head = (uint16_t)((s_head + 1) % HIST_N);
    if (s_count < HIST_N) s_count++;
    s_dirty = true;
}

cJSON *history_json(uint32_t from, uint32_t to, int limit)
{
    cJSON *arr = cJSON_CreateArray();
    int n = 0;
    for (uint16_t i = 0; i < s_count && n < limit; i++) {
        const history_entry_t *e = &s_ring[(s_head + HIST_N - 1 - i) % HIST_N];   /* newest first */
        if ((from && e->ts < from) || (to && e->ts > to)) continue;
        cJSON *j = cJSON_CreateObject();
        cJSON_AddNumberToObject(j, "ts", e->ts);
        cJSON_AddStringToObject(j, "type", irr_event_name((irr_event_type_t)e->type));
        cJSON_AddNumberToObject(j, "zone", e->zone);
        cJSON_AddNumberToObject(j, "program", e->program);
        cJSON_AddStringToObject(j, "source", irr_source_name((irr_source_t)e->source));
        if (e->type == IRR_EV_SKIP) cJSON_AddStringToObject(j, "reason", irr_skip_name((irr_skip_t)e->skip));
        if (e->type == IRR_EV_PROGRAM_START) cJSON_AddNumberToObject(j, "factor", e->factor);
        if (e->type == IRR_EV_ALERT) {
            cJSON_AddStringToObject(j, "reason", irr_alert_name((irr_alert_t)e->skip));
            cJSON_AddNumberToObject(j, "lpm", e->factor / 10.0);
        }
        cJSON_AddNumberToObject(j, "seconds", e->seconds);
        cJSON_AddItemToArray(arr, j);
        n++;
    }
    return arr;
}
