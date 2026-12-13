#include "irr/usage.h"

#include <stdio.h>
#include <string.h>

#include "irr/engine.h"

void irr_usage_clear(irr_usage_t *u)
{
    memset(u, 0, sizeof(*u));
}

/* Record for key (newest first); a newer key is inserted at the front. */
static irr_usage_rec_t *rec(irr_usage_rec_t *a, uint8_t *n, uint8_t max, int32_t key)
{
    for (uint8_t i = 0; i < *n; i++) {
        if (a[i].key == key) return &a[i];
        if (a[i].key < key) {           /* insert before i */
            if (*n < max) (*n)++;
            memmove(&a[i + 1], &a[i], (size_t)(*n - 1 - i) * sizeof(*a));
            memset(&a[i], 0, sizeof(*a));
            a[i].key = key;
            return &a[i];
        }
    }
    if (*n >= max) return NULL;         /* older than everything kept */
    memset(&a[*n], 0, sizeof(*a));
    a[*n].key = key;
    return &a[(*n)++];
}

static void add(irr_usage_rec_t *r, uint8_t zone, uint32_t secs, float litres, bool metered)
{
    if (!r) return;
    if (metered) r->metered = true;
    if (zone == 0) {
        r->other_l += litres;
    } else if (zone <= IRR_MAX_ZONES) {
        r->secs[zone - 1] += secs;
        r->litres[zone - 1] += litres;
    }
}

void irr_usage_add(irr_usage_t *u, int32_t day, uint8_t zone, uint32_t secs, float litres, bool metered)
{
    if (secs == 0 && litres <= 0) return;
    uint16_t y;
    uint8_t m;
    irr_civil_from_days(day, &y, &m, NULL, NULL);
    add(rec(u->days, &u->n_days, IRR_USAGE_DAYS, day), zone, secs, litres, metered);
    add(rec(u->months, &u->n_months, IRR_USAGE_MONTHS, (int32_t)y * 12 + m - 1), zone, secs, litres, metered);
    u->dirty = true;
}

static uint8_t used_zones(const irr_usage_rec_t *r)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < IRR_MAX_ZONES; i++) {
        if (r->secs[i] || r->litres[i] > 0) n = (uint8_t)(i + 1);
    }
    return n;
}

static cJSON *rec_json(const irr_usage_rec_t *r, bool month)
{
    char buf[16];
    cJSON *j = cJSON_CreateObject();
    if (month) {
        snprintf(buf, sizeof(buf), "%04d-%02d", (int)(r->key / 12), (int)(r->key % 12 + 1));
    } else {
        uint16_t y;
        uint8_t m, d;
        irr_civil_from_days(r->key, &y, &m, &d, NULL);
        snprintf(buf, sizeof(buf), "%04u-%02u-%02u", y, m, d);
    }
    cJSON_AddStringToObject(j, month ? "month" : "date", buf);
    uint8_t n = used_zones(r);
    cJSON *s = cJSON_AddArrayToObject(j, "s");
    cJSON *l = cJSON_AddArrayToObject(j, "l");
    for (uint8_t i = 0; i < n; i++) {
        cJSON_AddItemToArray(s, cJSON_CreateNumber(r->secs[i]));
        cJSON_AddItemToArray(l, cJSON_CreateNumber((double)(int)(r->litres[i] * 10 + 0.5f) / 10));
    }
    cJSON_AddNumberToObject(j, "other", (double)(int)(r->other_l * 10 + 0.5f) / 10);
    cJSON_AddBoolToObject(j, "metered", r->metered);
    return j;
}

cJSON *irr_usage_to_json(const irr_usage_t *u)
{
    cJSON *j = cJSON_CreateObject();
    cJSON *d = cJSON_AddArrayToObject(j, "days");
    for (uint8_t i = 0; i < u->n_days; i++) cJSON_AddItemToArray(d, rec_json(&u->days[i], false));
    cJSON *m = cJSON_AddArrayToObject(j, "months");
    for (uint8_t i = 0; i < u->n_months; i++) cJSON_AddItemToArray(m, rec_json(&u->months[i], true));
    return j;
}

static void rec_from_json(const cJSON *x, irr_usage_rec_t *a, uint8_t *n, uint8_t max, bool month)
{
    const cJSON *k = cJSON_GetObjectItemCaseSensitive(x, month ? "month" : "date");
    unsigned y, m, d = 1;
    if (!cJSON_IsString(k)) return;
    if (month ? sscanf(k->valuestring, "%u-%u", &y, &m) != 2 : sscanf(k->valuestring, "%u-%u-%u", &y, &m, &d) != 3) return;
    if (m < 1 || m > 12) return;
    int32_t key = month ? (int32_t)(y * 12 + m - 1) : irr_days_from_civil((int)y, m, d);
    irr_usage_rec_t *r = rec(a, n, max, key);
    if (!r) return;
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(x, "s");
    const cJSON *l = cJSON_GetObjectItemCaseSensitive(x, "l");
    for (int i = 0; i < IRR_MAX_ZONES; i++) {
        const cJSON *sv = cJSON_GetArrayItem(s, i);
        const cJSON *lv = cJSON_GetArrayItem(l, i);
        if (cJSON_IsNumber(sv)) r->secs[i] = (uint32_t)sv->valuedouble;
        if (cJSON_IsNumber(lv)) r->litres[i] = (float)lv->valuedouble;
    }
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(x, "other");
    if (cJSON_IsNumber(o)) r->other_l = (float)o->valuedouble;
    r->metered = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(x, "metered"));
}

void irr_usage_from_json(const cJSON *j, irr_usage_t *u)
{
    irr_usage_clear(u);
    const cJSON *x;
    cJSON_ArrayForEach(x, cJSON_GetObjectItemCaseSensitive(j, "days")) rec_from_json(x, u->days, &u->n_days, IRR_USAGE_DAYS, false);
    cJSON_ArrayForEach(x, cJSON_GetObjectItemCaseSensitive(j, "months")) rec_from_json(x, u->months, &u->n_months, IRR_USAGE_MONTHS, true);
    u->dirty = false;
}
