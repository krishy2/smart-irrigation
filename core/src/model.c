#include "irr/model.h"

#include <stdio.h>
#include <string.h>

void irr_zone_defaults(irr_zone_t *z, irr_zone_type_t type)
{
    z->type = type;
    z->mad = 0.5f;
    z->flow_expected = 0;
    switch (type) {
    case IRR_ZONE_LAWN:       /* spray heads */
        z->kc = 0.8f; z->precip_rate = 35; z->efficiency = 0.7f; z->taw = 25;
        z->max_cycle_s = 600; z->min_soak_s = 1200; break;
    case IRR_ZONE_SHRUBS:
        z->kc = 0.5f; z->precip_rate = 15; z->efficiency = 0.75f; z->taw = 40;
        z->max_cycle_s = 0; z->min_soak_s = 0; break;
    case IRR_ZONE_TREES:
        z->kc = 0.6f; z->precip_rate = 10; z->efficiency = 0.8f; z->taw = 75;
        z->max_cycle_s = 0; z->min_soak_s = 0; break;
    case IRR_ZONE_DRIP:
        z->kc = 0.5f; z->precip_rate = 5; z->efficiency = 0.9f; z->taw = 30;
        z->max_cycle_s = 0; z->min_soak_s = 0; break;
    case IRR_ZONE_VEGETABLES:
        z->kc = 0.9f; z->precip_rate = 10; z->efficiency = 0.85f; z->taw = 20;
        z->max_cycle_s = 0; z->min_soak_s = 0; z->mad = 0.4f; break;
    case IRR_ZONE_CUSTOM:
    default:
        z->kc = 0.7f; z->precip_rate = 20; z->efficiency = 0.75f; z->taw = 30;
        z->max_cycle_s = 0; z->min_soak_s = 0; break;
    }
    if (z->profile) {
        irr_zone_apply_profile(z);
    }
}

/*
 * Plant and soil profile.
 * - Root-zone water (taw) = available water of the soil (mm per m of soil) x root depth of the plant type.
 * - Cycle and soak: when the emitters apply water faster than the soil takes it in (intake rate,
 *   lower on slopes), a cycle may only last until ~3 mm stands on the surface, then the water
 *   needs (precip / intake - 1) x cycle time to soak in before the next cycle.
 * Values are typical textbook figures (FAO-56, irrigation association intake rates), rounded.
 */
static const float ROOT_M[] = { 0.15f, 0.45f, 0.75f, 0.30f, 0.30f, 0.30f };     /* by irr_zone_type_t */
static const float AWC_MM_PER_M[] = { 70, 120, 170, 180, 170 };                 /* by irr_soil_t */
static const float INTAKE_MM_H[] = { 30, 20, 12, 8, 5 };                        /* by irr_soil_t, flat */
static const float SLOPE_F[] = { 1.0f, 0.8f, 0.6f, 0.4f };                      /* by irr_slope_t */
#define SURFACE_MM 3.0f

void irr_zone_apply_profile(irr_zone_t *z)
{
    unsigned t = (unsigned)z->type < 6 ? (unsigned)z->type : 5;
    unsigned s = (unsigned)z->soil < 5 ? (unsigned)z->soil : IRR_SOIL_LOAM;
    unsigned sl = (unsigned)z->slope < 4 ? (unsigned)z->slope : 0;
    static const float KC[] = { 0.8f, 0.5f, 0.6f, 0.5f, 0.9f, 0.7f };
    z->kc = KC[t];
    z->mad = t == IRR_ZONE_VEGETABLES || s == IRR_SOIL_SAND ? 0.4f : 0.5f;
    z->taw = (float)(int)(AWC_MM_PER_M[s] * ROOT_M[t] + 0.5f);
    float ir = INTAKE_MM_H[s] * SLOPE_F[sl];
    float pr = z->precip_rate;
    if (pr <= ir) {
        z->max_cycle_s = 0;
        z->min_soak_s = 0;
        return;
    }
    float cycle = 3600.0f * SURFACE_MM / (pr - ir);
    if (cycle < 180) cycle = 180;
    if (cycle > 3600) cycle = 3600;
    uint32_t c = (uint32_t)cycle / 60 * 60;
    float soak = (float)c * (pr / ir - 1.0f);
    if (soak < 600) soak = 600;
    if (soak > 7200) soak = 7200;
    z->max_cycle_s = (uint16_t)c;
    z->min_soak_s = (uint16_t)(((uint32_t)soak + 59) / 60 * 60);
}

void irr_program_defaults(irr_program_t *p, uint8_t id)
{
    memset(p, 0, sizeof(*p));
    p->id = id;
    p->enabled = true;
    snprintf(p->name, sizeof(p->name), "Program %u", id);
    p->n_starts = 1;
    p->starts[0].type = IRR_START_FIXED;
    p->starts[0].minute = 5 * 60 + 30;
    p->days.mode = IRR_DAYS_WEEKDAYS;
    p->days.weekday_mask = 0x7F;
    p->days.interval = 2;
    for (int i = 0; i < 12; i++) {
        p->monthly_pct[i] = 100;
    }
    p->zone_delay_s = 5;
    p->adjust = IRR_ADJUST_PERCENT;
    p->overlap = IRR_OVERLAP_QUEUE;
}

void irr_config_defaults(irr_config_t *cfg, uint8_t n_zones)
{
    memset(cfg, 0, sizeof(*cfg));
    if (n_zones > IRR_MAX_ZONES) {
        n_zones = IRR_MAX_ZONES;
    }
    cfg->n_zones = n_zones;
    for (uint8_t i = 0; i < n_zones; i++) {
        irr_zone_t *z = &cfg->zones[i];
        z->id = i + 1;
        z->enabled = true;
        snprintf(z->name, sizeof(z->name), "Zone %u", i + 1);
        z->output = i;
        z->use_master = true;
        z->soil = IRR_SOIL_LOAM;
        z->slope = IRR_SLOPE_FLAT;
        z->profile = true;
        irr_zone_defaults(z, IRR_ZONE_LAWN);
    }
    cfg->master.enabled = false;
    cfg->master.output = IRR_NO_OUTPUT;
    cfg->master.lead_s = 2;
    cfg->master.lag_s = 5;
    cfg->skip.rain_sensor = true;
    cfg->skip.rain_forecast_mm = 5;
    cfg->skip.rain_forecast_prob = 60;
    cfg->skip.rain_past_mm = 0;
    cfg->skip.freeze = true;
    cfg->skip.freeze_c = 2;
    cfg->skip.wind = false;
    cfg->skip.wind_kmh = 30;
    cfg->dormancy.mode = IRR_DORMANT_CLIMATE;
    cfg->dormancy.tmax_c = 15;
    cfg->dormancy.et0_mm = 1.0f;
    cfg->dormancy.margin_c = 3;
    cfg->dormancy.resume_days = 3;
    cfg->dormancy.from = 1101;
    cfg->dormancy.to = 228;
    cfg->flow.enabled = false;
    cfg->flow.pulses_per_l = 450;
    cfg->flow.leak_lpm = 0.5f;
    cfg->flow.high_pct = 150;
    cfg->flow.low_pct = 30;
    cfg->flow.settle_s = 60;
    cfg->flow.alert_s = 30;
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        irr_probe_cfg_t *pc = &cfg->probes[i];
        pc->zones = 0;
        pc->dry_mv = 2600;      /* typical v1.2/v2.0 capacitive board at 3.3 V: ~2.6 V in air ... */
        pc->wet_mv = 1100;      /* ... ~1.1 V in water. Calibrate every probe. */
        pc->dry_pct = 35;
        pc->wet_pct = 70;
        pc->correct = true;
    }
    cfg->budget_pct = 100;
    cfg->max_zone_runtime_s = 120 * 60;
    cfg->et0_reference = 6.0f;
    cfg->max_adjust_pct = 200;
}

const irr_zone_t *irr_find_zone(const irr_config_t *cfg, uint8_t zone_id)
{
    for (uint8_t i = 0; i < cfg->n_zones; i++) {
        if (cfg->zones[i].id == zone_id) {
            return &cfg->zones[i];
        }
    }
    return NULL;
}

irr_zone_t *irr_find_zone_mut(irr_config_t *cfg, uint8_t zone_id)
{
    return (irr_zone_t *)irr_find_zone(cfg, zone_id);
}

const irr_program_t *irr_find_program(const irr_config_t *cfg, uint8_t program_id)
{
    for (uint8_t i = 0; i < cfg->n_programs; i++) {
        if (cfg->programs[i].id == program_id) {
            return &cfg->programs[i];
        }
    }
    return NULL;
}

bool (*irr_output_valid)(uint8_t output) = 0;

const char *irr_config_validate(const irr_config_t *cfg, uint8_t n_outputs)
{
    if (cfg->n_zones == 0 || cfg->n_zones > IRR_MAX_ZONES) {
        return "invalid zone count";
    }
    if (cfg->n_programs > IRR_MAX_PROGRAMS) {
        return "too many programs";
    }
    for (uint8_t i = 0; i < cfg->n_zones; i++) {
        const irr_zone_t *z = &cfg->zones[i];
        if (z->id == 0 || z->id > IRR_MAX_ZONES) {
            return "invalid zone id";
        }
        for (uint8_t j = 0; j < i; j++) {
            if (cfg->zones[j].id == z->id) {
                return "duplicate zone id";
            }
        }
        if (irr_output_valid ? !irr_output_valid(z->output) : z->output >= n_outputs) {
            return "zone output out of range";
        }
        if (cfg->master.enabled && z->output == cfg->master.output) {
            return "zone uses master valve output";
        }
        if (z->precip_rate <= 0 || z->efficiency <= 0 || z->efficiency > 1) {
            return "invalid zone precipitation rate or efficiency";
        }
        if (z->kc < 0 || z->kc > 2 || z->taw <= 0 || z->mad <= 0 || z->mad > 1) {
            return "invalid zone water balance parameters";
        }
    }
    if (cfg->budget_pct < 10 || cfg->budget_pct > 200) {
        return "water budget out of range (10..200 %)";
    }
    if (cfg->flow.enabled && (cfg->flow.pulses_per_l < 0.001f || cfg->flow.pulses_per_l > 10000 ||
                              cfg->flow.leak_lpm < 0 || cfg->flow.settle_s > 600 || cfg->flow.alert_s < 5 ||
                              cfg->flow.alert_s > 3600)) {
        return "flow meter parameters out of range";
    }
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        const irr_probe_cfg_t *pc = &cfg->probes[i];
        int span = (int)pc->dry_mv - (int)pc->wet_mv;     /* either sign: some probes rise when wet */
        if (pc->dry_mv > 3300 || pc->wet_mv > 3300) {
            return "soil probe calibration out of range (0..3300 mV)";
        }
        if (span < 200 && span > -200) {
            return "soil probe calibration: dry and wet readings must differ by at least 200 mV";
        }
        if (pc->wet_pct > 100 || pc->dry_pct >= pc->wet_pct) {
            return "soil probe thresholds: dry must be below wet (0..100 %)";
        }
    }
    if (cfg->dormancy.mode == IRR_DORMANT_DATES && (cfg->dormancy.from == 0 || cfg->dormancy.to == 0)) {
        return "dormancy dates missing";
    }
    if (cfg->dormancy.mode == IRR_DORMANT_CLIMATE &&
        (cfg->dormancy.tmax_c < -10 || cfg->dormancy.tmax_c > 40 || cfg->dormancy.et0_mm < 0 ||
         cfg->dormancy.et0_mm > 10 || cfg->dormancy.margin_c < 0 || cfg->dormancy.margin_c > 15 ||
         cfg->dormancy.resume_days < 1 || cfg->dormancy.resume_days > 30)) {
        return "dormancy parameters out of range";
    }
    if (cfg->master.enabled && (irr_output_valid ? !irr_output_valid(cfg->master.output) : cfg->master.output >= n_outputs)) {
        return "master output out of range";
    }
    for (uint8_t i = 0; i < cfg->n_programs; i++) {
        const irr_program_t *p = &cfg->programs[i];
        if (p->id == 0 || p->id > IRR_MAX_PROGRAMS) {
            return "invalid program id";
        }
        for (uint8_t j = 0; j < i; j++) {
            if (cfg->programs[j].id == p->id) {
                return "duplicate program id";
            }
        }
        if (p->n_starts > IRR_MAX_STARTS || p->n_steps > IRR_MAX_STEPS) {
            return "too many starts or steps";
        }
        for (uint8_t s = 0; s < p->n_starts; s++) {
            if (p->starts[s].type == IRR_START_FIXED &&
                (p->starts[s].minute < 0 || p->starts[s].minute >= 1440)) {
                return "invalid start time";
            }
            if (p->starts[s].type != IRR_START_FIXED &&
                (p->starts[s].minute < -720 || p->starts[s].minute > 720)) {
                return "invalid sunrise/sunset offset";
            }
        }
        if (p->days.mode == IRR_DAYS_INTERVAL && p->days.interval == 0) {
            return "interval must be at least 1 day";
        }
        for (uint8_t s = 0; s < p->n_steps; s++) {
            if (!irr_find_zone(cfg, p->steps[s].zone)) {
                return "program step uses unknown zone";
            }
            if (p->steps[s].duration_s == 0 || p->steps[s].duration_s > cfg->max_zone_runtime_s) {
                return "step duration out of range";
            }
        }
    }
    return NULL;
}
