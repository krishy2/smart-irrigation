/*
 * Soil moisture probes (capacitive, analogue output).
 *
 * The firmware reads the probe voltage (mV) every few minutes and calls irr_soil_update().
 * The reading:
 *  - gates scheduled runs per zone: >= wet_pct skips the zone, <= dry_pct always waters it;
 *  - with `correct`, resets the zone's water balance deficit, so the ET0 model continues from
 *    the measured state instead of drifting;
 *  - is ignored when stale or out of range (wire cut, probe missing): the weather forecast and
 *    the water balance then work alone, exactly as without a probe.
 */
#include <string.h>

#include "irr/engine.h"

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

const char *irr_probe_status_name(irr_probe_status_t s)
{
    switch (s) {
    case IRR_PROBE_OFF: return "off";
    case IRR_PROBE_OK: return "ok";
    case IRR_PROBE_STALE: return "stale";
    case IRR_PROBE_LOW: return "low";
    case IRR_PROBE_HIGH: return "high";
    }
    return "unknown";
}

const char *irr_soil_level_name(irr_soil_level_t l)
{
    switch (l) {
    case IRR_MOIST_NONE: return "none";
    case IRR_MOIST_DRY: return "dry";
    case IRR_MOIST_OK: return "ok";
    case IRR_MOIST_WET: return "wet";
    }
    return "none";
}

float irr_probe_pct(const irr_probe_cfg_t *pc, uint16_t mv)
{
    float span = (float)pc->dry_mv - (float)pc->wet_mv;
    if (span > -1.0f && span < 1.0f) {
        return 0;
    }
    return clampf(((float)pc->dry_mv - (float)mv) / span * 100.0f, 0.0f, 100.0f);
}

/* Out of range: more than 15 % of the span (min 150 mV) past either calibration point.
 * An unpowered probe or a cut signal wire reads ~0 V (input pull-down), a missing probe on
 * an input with a pull-up reads ~3.3 V; both are far outside a real soil reading. */
static irr_probe_status_t range_check(const irr_probe_cfg_t *pc, uint16_t mv)
{
    int lo = pc->wet_mv < pc->dry_mv ? pc->wet_mv : pc->dry_mv;
    int hi = pc->wet_mv < pc->dry_mv ? pc->dry_mv : pc->wet_mv;
    int margin = (hi - lo) * 15 / 100;
    if (margin < 150) margin = 150;
    if ((int)mv < lo - margin) return IRR_PROBE_LOW;
    if ((int)mv > hi + margin) return IRR_PROBE_HIGH;
    return IRR_PROBE_OK;
}

float irr_soil_deficit(const irr_zone_t *z, const irr_probe_cfg_t *pc, float pct)
{
    float band = (float)pc->wet_pct - (float)pc->dry_pct;
    if (band < 1.0f) band = 1.0f;
    /* linear: wet_pct -> 0 mm (field capacity), dry_pct -> watering threshold, drier -> more */
    float d = ((float)pc->wet_pct - pct) / band * z->taw * z->mad;
    return clampf(d, 0.0f, z->taw);
}

void irr_soil_update(irr_engine_t *e, uint8_t idx, int32_t mv, uint32_t mono_s)
{
    if (idx >= IRR_MAX_PROBES) return;
    irr_probe_t *p = &e->probes[idx];
    if (mv < 0) {
        memset(p, 0, sizeof(*p));
        return;
    }
    const irr_probe_cfg_t *pc = &e->cfg->probes[idx];
    p->mv = (uint16_t)(mv > 65535 ? 65535 : mv);
    p->at = mono_s;
    p->status = range_check(pc, p->mv);
    p->pct = p->status == IRR_PROBE_OK ? irr_probe_pct(pc, p->mv) : 0;
    if (p->status != IRR_PROBE_OK || !pc->correct) return;
    for (uint8_t i = 0; i < e->cfg->n_zones; i++) {
        const irr_zone_t *z = &e->cfg->zones[i];
        if (z->id < 1 || z->id > IRR_MAX_ZONES) continue;
        if (irr_soil_zone_probe(e, z->id) != idx) continue;     /* zone follows another probe */
        e->deficit[z->id - 1] = irr_soil_deficit(z, pc, p->pct);
    }
}

void irr_soil_tick(irr_engine_t *e, uint32_t mono_s)
{
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        irr_probe_t *p = &e->probes[i];
        if (p->status != IRR_PROBE_OFF && p->status != IRR_PROBE_STALE && mono_s - p->at > IRR_PROBE_STALE_S) {
            p->status = IRR_PROBE_STALE;
        }
    }
}

int irr_soil_zone_probe(const irr_engine_t *e, uint8_t zone_id)
{
    if (zone_id < 1 || zone_id > 32) return -1;
    uint32_t bit = 1u << (zone_id - 1);
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        if ((e->cfg->probes[i].zones & bit) && e->probes[i].status == IRR_PROBE_OK) return i;
    }
    return -1;
}

irr_soil_level_t irr_soil_zone_level(const irr_engine_t *e, uint8_t zone_id)
{
    int i = irr_soil_zone_probe(e, zone_id);
    if (i < 0) return IRR_MOIST_NONE;
    const irr_probe_cfg_t *pc = &e->cfg->probes[i];
    float pct = e->probes[i].pct;
    if (pct >= pc->wet_pct) return IRR_MOIST_WET;
    if (pct <= pc->dry_pct) return IRR_MOIST_DRY;
    return IRR_MOIST_OK;
}

void irr_soil_levels(const irr_engine_t *e, uint8_t *levels)
{
    for (int id = 1; id <= IRR_MAX_ZONES; id++) {
        levels[id - 1] = (uint8_t)irr_soil_zone_level(e, (uint8_t)id);
    }
}
