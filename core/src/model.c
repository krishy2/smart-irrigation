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
