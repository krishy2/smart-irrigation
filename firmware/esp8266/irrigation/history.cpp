/* Run history: RAM ring of the last events. Not persisted (flash wear, 64 KB FS). */
#include "app.h"

#define HIST_N 48

struct hist_t {
    uint32_t ts;
    uint8_t type, zone, program, source, skip;
    uint16_t factor;
    uint32_t seconds;
};

static hist_t s_h[HIST_N];
static uint16_t s_head, s_len;

void history_add(const irr_event_t *ev, uint32_t ts)
{
    if (ev->type == IRR_EV_ZONE_START) return;      /* zone_stop carries the run */
    hist_t &h = s_h[(s_head + s_len) % HIST_N];
    bool alert = ev->type == IRR_EV_ALERT;     /* alert type in skip, l/min x 10 in factor */
    h = { ts, (uint8_t)ev->type, ev->zone, ev->program, (uint8_t)(alert ? ev->alert : ev->skip),
          (uint16_t)(alert ? ev->lpm * 10 + 0.5f : ev->factor_pct), ev->seconds };
    if (s_len < HIST_N) s_len++;
    else s_head = (s_head + 1) % HIST_N;
}

cJSON *history_json(uint32_t from, uint32_t to, int limit)
{
    cJSON *arr = cJSON_CreateArray();
    int n = 0;
    for (int i = s_len - 1; i >= 0 && n < limit; i--) {     /* newest first */
        const hist_t &e = s_h[(s_head + i) % HIST_N];
        if ((from && e.ts < from) || (to && e.ts > to)) continue;
        cJSON *j = cJSON_CreateObject();
        cJSON_AddNumberToObject(j, "ts", e.ts);
        cJSON_AddStringToObject(j, "type", irr_event_name((irr_event_type_t)e.type));
        cJSON_AddNumberToObject(j, "zone", e.zone);
        cJSON_AddNumberToObject(j, "program", e.program);
        cJSON_AddStringToObject(j, "source", irr_source_name((irr_source_t)e.source));
        if (e.type == IRR_EV_SKIP) cJSON_AddStringToObject(j, "reason", irr_skip_name((irr_skip_t)e.skip));
        if (e.type == IRR_EV_PROGRAM_START) cJSON_AddNumberToObject(j, "factor", e.factor);
        if (e.type == IRR_EV_ALERT) {
            cJSON_AddStringToObject(j, "reason", irr_alert_name((irr_alert_t)e.skip));
            cJSON_AddNumberToObject(j, "lpm", e.factor / 10.0);
        }
        cJSON_AddNumberToObject(j, "seconds", e.seconds);
        cJSON_AddItemToArray(arr, j);
        n++;
    }
    return arr;
}
