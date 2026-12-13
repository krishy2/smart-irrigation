/*
 * Water usage per zone: run time and litres per day (last IRR_USAGE_DAYS days) and per month
 * (last IRR_USAGE_MONTHS months). Litres are measured by the flow meter when one is enabled,
 * otherwise estimated from run time x the zone's expected (or learned) flow.
 */
#pragma once

#include "cJSON.h"
#include "irr/model.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef IRR_USAGE_DAYS
#define IRR_USAGE_DAYS 31
#endif
#define IRR_USAGE_MONTHS 13

typedef struct {
    int32_t key;                    /* day number, or year * 12 + month - 1 */
    uint32_t secs[IRR_MAX_ZONES];   /* indexed by zone id - 1 */
    float litres[IRR_MAX_ZONES];
    float other_l;                  /* measured with no zone running (leaks, other taps on the line) */
    bool metered;                   /* litres measured (else estimated) */
} irr_usage_rec_t;

typedef struct {
    irr_usage_rec_t days[IRR_USAGE_DAYS];       /* newest first */
    irr_usage_rec_t months[IRR_USAGE_MONTHS];
    uint8_t n_days, n_months;
    bool dirty;                     /* changed since the last save */
} irr_usage_t;

void irr_usage_clear(irr_usage_t *u);
/* zone 0 = no zone (other_l). */
void irr_usage_add(irr_usage_t *u, int32_t day, uint8_t zone, uint32_t secs, float litres, bool metered);
cJSON *irr_usage_to_json(const irr_usage_t *u);
void irr_usage_from_json(const cJSON *j, irr_usage_t *u);

#ifdef __cplusplus
}
#endif
