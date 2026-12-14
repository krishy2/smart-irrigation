#include "irr/json.h"

#include <stdio.h>
#include <string.h>

static const char *ZONE_TYPES[] = { "lawn", "shrubs", "trees", "drip", "vegetables", "custom" };
static const char *SOILS[] = { "sand", "sandy_loam", "loam", "clay_loam", "clay" };
static const char *SLOPES[] = { "flat", "gentle", "moderate", "steep" };
static const char *ADJUST[] = { "off", "percent", "water_balance" };
static const char *START_TYPES[] = { "fixed", "sunrise", "sunset" };
static const char *DAY_MODES[] = { "weekdays", "interval", "odd", "even" };
static const char *OVERLAP[] = { "queue", "skip" };
static const char *DORMANT[] = { "off", "climate", "dates" };
static const char *EVENTS[] = { "zone_start", "zone_stop", "program_start", "program_end",
                                "skip", "safety_stop", "alert" };
static const char *SOURCES[] = { "schedule", "manual", "remote" };

#define COUNT(a) (int)(sizeof(a) / sizeof((a)[0]))

static int lookup(const char *const *names, int n, const char *s)
{
    if (!s) return -1;
    for (int i = 0; i < n; i++) {
        if (strcmp(names[i], s) == 0) return i;
    }
    return -1;
}

const char *irr_zone_type_name(irr_zone_type_t t) { return (int)t < COUNT(ZONE_TYPES) ? ZONE_TYPES[t] : "custom"; }
const char *irr_adjust_name(irr_adjust_mode_t a) { return (int)a < COUNT(ADJUST) ? ADJUST[a] : "off"; }
const char *irr_event_name(irr_event_type_t t) { return (int)t < COUNT(EVENTS) ? EVENTS[t] : "unknown"; }
const char *irr_source_name(irr_source_t s) { return (int)s < COUNT(SOURCES) ? SOURCES[s] : "unknown"; }

/* ------------------------------------------------------------------ helpers */

static bool get_num(const cJSON *j, const char *k, double *v)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(j, k);
    if (cJSON_IsNumber(x)) { *v = x->valuedouble; return true; }
    return false;
}
static void get_f(const cJSON *j, const char *k, float *v) { double d; if (get_num(j, k, &d)) *v = (float)d; }
static void get_u8(const cJSON *j, const char *k, uint8_t *v) { double d; if (get_num(j, k, &d) && d >= 0 && d <= 255) *v = (uint8_t)d; }
static void get_u16(const cJSON *j, const char *k, uint16_t *v) { double d; if (get_num(j, k, &d) && d >= 0 && d <= 65535) *v = (uint16_t)d; }
static void get_u32(const cJSON *j, const char *k, uint32_t *v) { double d; if (get_num(j, k, &d) && d >= 0) *v = (uint32_t)d; }
static void get_bool(const cJSON *j, const char *k, bool *v)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(j, k);
    if (cJSON_IsBool(x)) *v = cJSON_IsTrue(x);
}
static void get_str(const cJSON *j, const char *k, char *dst, size_t n)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(j, k);
    if (cJSON_IsString(x) && x->valuestring) {
        snprintf(dst, n, "%s", x->valuestring);
    }
}
static int get_enum(const cJSON *j, const char *k, const char *const *names, int n, int cur)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(j, k);
    if (!cJSON_IsString(x)) return cur;
    int v = lookup(names, n, x->valuestring);
    return v < 0 ? -2 : v;
}

static void mmdd_str(uint16_t mmdd, char *buf, size_t n)
{
    snprintf(buf, n, "%02u-%02u", mmdd / 100, mmdd % 100);
}
static bool parse_mmdd(const char *s, uint16_t *out)
{
    unsigned m, d;
    if (!s || sscanf(s, "%u-%u", &m, &d) != 2 || m < 1 || m > 12 || d < 1 || d > 31) return false;
    *out = (uint16_t)(m * 100 + d);
    return true;
}

/* -------------------------------------------------------------------- zone */

cJSON *irr_json_zone(const irr_zone_t *z)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "id", z->id);
    cJSON_AddBoolToObject(j, "enabled", z->enabled);
    cJSON_AddStringToObject(j, "name", z->name);
    cJSON_AddNumberToObject(j, "output", z->output);
    cJSON_AddBoolToObject(j, "use_master", z->use_master);
    cJSON_AddStringToObject(j, "type", irr_zone_type_name(z->type));
    cJSON_AddStringToObject(j, "soil", SOILS[z->soil < COUNT(SOILS) ? z->soil : IRR_SOIL_LOAM]);
    cJSON_AddStringToObject(j, "slope", SLOPES[z->slope < COUNT(SLOPES) ? z->slope : 0]);
    cJSON_AddBoolToObject(j, "profile", z->profile);
    cJSON_AddNumberToObject(j, "kc", z->kc);
    cJSON_AddNumberToObject(j, "precip_rate", z->precip_rate);
    cJSON_AddNumberToObject(j, "efficiency", z->efficiency);
    cJSON_AddNumberToObject(j, "taw", z->taw);
    cJSON_AddNumberToObject(j, "mad", z->mad);
    cJSON_AddNumberToObject(j, "max_cycle", z->max_cycle_s);
    cJSON_AddNumberToObject(j, "min_soak", z->min_soak_s);
    cJSON_AddNumberToObject(j, "flow_expected", z->flow_expected);
    return j;
}

const char *irr_json_parse_zone(const cJSON *j, irr_zone_t *z)
{
    if (!cJSON_IsObject(j)) return "zone must be an object";
    int t = get_enum(j, "type", ZONE_TYPES, COUNT(ZONE_TYPES), (int)z->type);
    if (t == -2) return "unknown zone type";
    int soil = get_enum(j, "soil", SOILS, COUNT(SOILS), (int)z->soil);
    if (soil == -2) return "unknown soil";
    int slope = get_enum(j, "slope", SLOPES, COUNT(SLOPES), (int)z->slope);
    if (slope == -2) return "unknown slope";
    z->soil = (irr_soil_t)soil;
    z->slope = (irr_slope_t)slope;
    get_bool(j, "profile", &z->profile);
    if (t != (int)z->type) {
        irr_zone_defaults(z, (irr_zone_type_t)t);   /* type change resets defaults */
    }
    get_u8(j, "id", &z->id);
    get_bool(j, "enabled", &z->enabled);
    get_str(j, "name", z->name, sizeof(z->name));
    get_u8(j, "output", &z->output);
    get_bool(j, "use_master", &z->use_master);
    get_f(j, "kc", &z->kc);
    get_f(j, "precip_rate", &z->precip_rate);
    get_f(j, "efficiency", &z->efficiency);
    get_f(j, "taw", &z->taw);
    get_f(j, "mad", &z->mad);
    get_u16(j, "max_cycle", &z->max_cycle_s);
    get_u16(j, "min_soak", &z->min_soak_s);
    get_f(j, "flow_expected", &z->flow_expected);
    if (z->profile) {
        irr_zone_apply_profile(z);      /* profile values win over explicit ones */
    }
    return NULL;
}

/* ----------------------------------------------------------------- program */

cJSON *irr_json_program(const irr_program_t *p)
{
    char buf[16];
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "id", p->id);
    cJSON_AddBoolToObject(j, "enabled", p->enabled);
    cJSON_AddStringToObject(j, "name", p->name);

    cJSON *starts = cJSON_AddArrayToObject(j, "starts");
    for (uint8_t i = 0; i < p->n_starts; i++) {
        cJSON *s = cJSON_CreateObject();
        cJSON_AddStringToObject(s, "type", START_TYPES[p->starts[i].type]);
        cJSON_AddNumberToObject(s, "minute", p->starts[i].minute);
        cJSON_AddItemToArray(starts, s);
    }

    cJSON *days = cJSON_AddObjectToObject(j, "days");
    cJSON_AddStringToObject(days, "mode", DAY_MODES[p->days.mode]);
    cJSON *wd = cJSON_AddArrayToObject(days, "weekdays");
    for (int i = 0; i < 7; i++) {
        if ((p->days.weekday_mask >> i) & 1) cJSON_AddItemToArray(wd, cJSON_CreateNumber(i));
    }
    cJSON_AddNumberToObject(days, "interval", p->days.interval);
    uint16_t y; uint8_t m, d;
    irr_civil_from_days(p->days.anchor_day, &y, &m, &d, NULL);
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u", y, m, d);
    cJSON_AddStringToObject(days, "anchor", buf);

    if (p->season_from && p->season_to) {
        cJSON *season = cJSON_AddObjectToObject(j, "season");
        mmdd_str(p->season_from, buf, sizeof(buf));
        cJSON_AddStringToObject(season, "from", buf);
        mmdd_str(p->season_to, buf, sizeof(buf));
        cJSON_AddStringToObject(season, "to", buf);
    } else {
        cJSON_AddNullToObject(j, "season");
    }

    cJSON *mon = cJSON_AddArrayToObject(j, "monthly");
    for (int i = 0; i < 12; i++) cJSON_AddItemToArray(mon, cJSON_CreateNumber(p->monthly_pct[i]));

    cJSON *steps = cJSON_AddArrayToObject(j, "steps");
    for (uint8_t i = 0; i < p->n_steps; i++) {
        cJSON *s = cJSON_CreateObject();
        cJSON_AddNumberToObject(s, "zone", p->steps[i].zone);
        cJSON_AddNumberToObject(s, "duration", p->steps[i].duration_s);
        cJSON_AddNumberToObject(s, "max_cycle", p->steps[i].max_cycle_s);
        cJSON_AddNumberToObject(s, "min_soak", p->steps[i].min_soak_s);
        cJSON_AddItemToArray(steps, s);
    }
    cJSON_AddNumberToObject(j, "zone_delay", p->zone_delay_s);
    cJSON_AddStringToObject(j, "adjust", irr_adjust_name(p->adjust));
    cJSON_AddStringToObject(j, "overlap", OVERLAP[p->overlap]);
    return j;
}

const char *irr_json_parse_program(const cJSON *j, irr_program_t *p)
{
    if (!cJSON_IsObject(j)) return "program must be an object";
    get_u8(j, "id", &p->id);
    get_bool(j, "enabled", &p->enabled);
    get_str(j, "name", p->name, sizeof(p->name));

    const cJSON *starts = cJSON_GetObjectItemCaseSensitive(j, "starts");
    if (starts) {
        if (!cJSON_IsArray(starts) || cJSON_GetArraySize(starts) > IRR_MAX_STARTS) return "invalid starts";
        p->n_starts = 0;
        const cJSON *s;
        cJSON_ArrayForEach(s, starts) {
            int t = get_enum(s, "type", START_TYPES, COUNT(START_TYPES), 0);
            if (t < 0) return "unknown start type";
            double m = 0;
            if (!get_num(s, "minute", &m)) return "start needs minute";
            p->starts[p->n_starts].type = (irr_start_type_t)t;
            p->starts[p->n_starts].minute = (int16_t)m;
            p->n_starts++;
        }
    }

    const cJSON *days = cJSON_GetObjectItemCaseSensitive(j, "days");
    if (days) {
        int mode = get_enum(days, "mode", DAY_MODES, COUNT(DAY_MODES), (int)p->days.mode);
        if (mode < 0) return "unknown days mode";
        p->days.mode = (irr_days_mode_t)mode;
        const cJSON *wd = cJSON_GetObjectItemCaseSensitive(days, "weekdays");
        if (cJSON_IsArray(wd)) {
            uint8_t mask = 0;
            const cJSON *x;
            cJSON_ArrayForEach(x, wd) {
                if (cJSON_IsNumber(x) && x->valueint >= 0 && x->valueint < 7) mask |= (uint8_t)(1u << x->valueint);
            }
            p->days.weekday_mask = mask;
        }
        get_u8(days, "interval", &p->days.interval);
        const cJSON *a = cJSON_GetObjectItemCaseSensitive(days, "anchor");
        if (cJSON_IsString(a)) {
            unsigned y, m, d;
            if (sscanf(a->valuestring, "%u-%u-%u", &y, &m, &d) != 3) return "invalid anchor date";
            p->days.anchor_day = irr_days_from_civil((int)y, m, d);
        }
    }

    const cJSON *season = cJSON_GetObjectItemCaseSensitive(j, "season");
    if (cJSON_IsNull(season)) {
        p->season_from = p->season_to = 0;
    } else if (cJSON_IsObject(season)) {
        const cJSON *f = cJSON_GetObjectItemCaseSensitive(season, "from");
        const cJSON *t = cJSON_GetObjectItemCaseSensitive(season, "to");
        if (!cJSON_IsString(f) || !cJSON_IsString(t) ||
            !parse_mmdd(f->valuestring, &p->season_from) || !parse_mmdd(t->valuestring, &p->season_to)) {
            return "invalid season";
        }
    }

    const cJSON *mon = cJSON_GetObjectItemCaseSensitive(j, "monthly");
    if (cJSON_IsArray(mon)) {
        if (cJSON_GetArraySize(mon) != 12) return "monthly needs 12 values";
        int i = 0;
        const cJSON *x;
        cJSON_ArrayForEach(x, mon) {
            if (!cJSON_IsNumber(x) || x->valuedouble < 0 || x->valuedouble > 250) return "monthly value out of range";
            p->monthly_pct[i++] = (uint8_t)x->valuedouble;
        }
    }

    const cJSON *steps = cJSON_GetObjectItemCaseSensitive(j, "steps");
    if (steps) {
        if (!cJSON_IsArray(steps) || cJSON_GetArraySize(steps) > IRR_MAX_STEPS) return "invalid steps";
        p->n_steps = 0;
        const cJSON *s;
        cJSON_ArrayForEach(s, steps) {
            irr_step_t *st = &p->steps[p->n_steps];
            memset(st, 0, sizeof(*st));
            get_u8(s, "zone", &st->zone);
            get_u32(s, "duration", &st->duration_s);
            get_u16(s, "max_cycle", &st->max_cycle_s);
            get_u16(s, "min_soak", &st->min_soak_s);
            p->n_steps++;
        }
    }
    get_u16(j, "zone_delay", &p->zone_delay_s);
    int adj = get_enum(j, "adjust", ADJUST, COUNT(ADJUST), (int)p->adjust);
    if (adj < 0) return "unknown adjust mode";
    p->adjust = (irr_adjust_mode_t)adj;
    int ov = get_enum(j, "overlap", OVERLAP, COUNT(OVERLAP), (int)p->overlap);
    if (ov < 0) return "unknown overlap mode";
    p->overlap = (irr_overlap_t)ov;
    return NULL;
}

/* ------------------------------------------------------------------ config */

cJSON *irr_json_config(const irr_config_t *cfg)
{
    cJSON *j = cJSON_CreateObject();
    cJSON *zones = cJSON_AddArrayToObject(j, "zones");
    for (uint8_t i = 0; i < cfg->n_zones; i++) cJSON_AddItemToArray(zones, irr_json_zone(&cfg->zones[i]));
    cJSON *progs = cJSON_AddArrayToObject(j, "programs");
    for (uint8_t i = 0; i < cfg->n_programs; i++) cJSON_AddItemToArray(progs, irr_json_program(&cfg->programs[i]));

    cJSON *m = cJSON_AddObjectToObject(j, "master");
    cJSON_AddBoolToObject(m, "enabled", cfg->master.enabled);
    cJSON_AddNumberToObject(m, "output", cfg->master.output);
    cJSON_AddNumberToObject(m, "lead", cfg->master.lead_s);
    cJSON_AddNumberToObject(m, "lag", cfg->master.lag_s);

    cJSON *s = cJSON_AddObjectToObject(j, "skip");
    cJSON_AddBoolToObject(s, "rain_sensor", cfg->skip.rain_sensor);
    cJSON_AddNumberToObject(s, "rain_forecast_mm", cfg->skip.rain_forecast_mm);
    cJSON_AddNumberToObject(s, "rain_forecast_prob", cfg->skip.rain_forecast_prob);
    cJSON_AddNumberToObject(s, "rain_past_mm", cfg->skip.rain_past_mm);
    cJSON_AddBoolToObject(s, "freeze", cfg->skip.freeze);
    cJSON_AddNumberToObject(s, "freeze_c", cfg->skip.freeze_c);
    cJSON_AddBoolToObject(s, "wind", cfg->skip.wind);
    cJSON_AddNumberToObject(s, "wind_kmh", cfg->skip.wind_kmh);

    cJSON *d = cJSON_AddObjectToObject(j, "dormancy");
    cJSON_AddStringToObject(d, "mode", DORMANT[cfg->dormancy.mode]);
    cJSON_AddNumberToObject(d, "tmax_c", cfg->dormancy.tmax_c);
    cJSON_AddNumberToObject(d, "et0_mm", cfg->dormancy.et0_mm);
    cJSON_AddNumberToObject(d, "margin_c", cfg->dormancy.margin_c);
    cJSON_AddNumberToObject(d, "resume_days", cfg->dormancy.resume_days);
    char buf[8];
    mmdd_str(cfg->dormancy.from, buf, sizeof(buf));
    cJSON_AddStringToObject(d, "from", buf);
    mmdd_str(cfg->dormancy.to, buf, sizeof(buf));
    cJSON_AddStringToObject(d, "to", buf);

    cJSON *fl = cJSON_AddObjectToObject(j, "flow");
    cJSON_AddBoolToObject(fl, "enabled", cfg->flow.enabled);
    cJSON_AddNumberToObject(fl, "pulses_per_l", cfg->flow.pulses_per_l);
    cJSON_AddNumberToObject(fl, "leak_lpm", cfg->flow.leak_lpm);
    cJSON_AddNumberToObject(fl, "high_pct", cfg->flow.high_pct);
    cJSON_AddNumberToObject(fl, "low_pct", cfg->flow.low_pct);
    cJSON_AddNumberToObject(fl, "settle", cfg->flow.settle_s);
    cJSON_AddNumberToObject(fl, "alert_delay", cfg->flow.alert_s);

    cJSON *sl = cJSON_AddArrayToObject(j, "probes");
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        const irr_probe_cfg_t *pc = &cfg->probes[i];
        cJSON *x = cJSON_CreateObject();
        cJSON *zs = cJSON_AddArrayToObject(x, "zones");
        for (int id = 1; id <= IRR_MAX_ZONES && id <= 32; id++) {
            if (pc->zones & (1u << (id - 1))) cJSON_AddItemToArray(zs, cJSON_CreateNumber(id));
        }
        cJSON_AddNumberToObject(x, "dry_mv", pc->dry_mv);
        cJSON_AddNumberToObject(x, "wet_mv", pc->wet_mv);
        cJSON_AddNumberToObject(x, "dry_pct", pc->dry_pct);
        cJSON_AddNumberToObject(x, "wet_pct", pc->wet_pct);
        cJSON_AddBoolToObject(x, "correct", pc->correct);
        cJSON_AddItemToArray(sl, x);
    }

    cJSON_AddNumberToObject(j, "budget_pct", cfg->budget_pct);
    cJSON_AddNumberToObject(j, "max_zone_runtime", cfg->max_zone_runtime_s);
    cJSON_AddNumberToObject(j, "et0_reference", cfg->et0_reference);
    cJSON_AddNumberToObject(j, "max_adjust_pct", cfg->max_adjust_pct);
    return j;
}

const char *irr_json_parse_config(const cJSON *j, irr_config_t *cfg)
{
    if (!cJSON_IsObject(j)) return "config must be an object";
    const char *err;
    const cJSON *zones = cJSON_GetObjectItemCaseSensitive(j, "zones");
    if (zones) {
        if (!cJSON_IsArray(zones) || cJSON_GetArraySize(zones) > IRR_MAX_ZONES) return "invalid zones";
        uint8_t n = 0;
        const cJSON *z;
        cJSON_ArrayForEach(z, zones) {
            irr_zone_t tmp;
            memset(&tmp, 0, sizeof(tmp));
            tmp.id = (uint8_t)(n + 1);
            tmp.enabled = true;
            tmp.output = n;
            tmp.soil = IRR_SOIL_LOAM;
            tmp.profile = true;
            irr_zone_defaults(&tmp, IRR_ZONE_LAWN);
            if (n < cfg->n_zones) tmp = cfg->zones[n];
            if ((err = irr_json_parse_zone(z, &tmp))) return err;
            cfg->zones[n++] = tmp;
        }
        cfg->n_zones = n;
    }
    const cJSON *progs = cJSON_GetObjectItemCaseSensitive(j, "programs");
    if (progs) {
        if (!cJSON_IsArray(progs) || cJSON_GetArraySize(progs) > IRR_MAX_PROGRAMS) return "invalid programs";
        uint8_t n = 0;
        const cJSON *p;
        cJSON_ArrayForEach(p, progs) {
            irr_program_t tmp;
            irr_program_defaults(&tmp, (uint8_t)(n + 1));
            if ((err = irr_json_parse_program(p, &tmp))) return err;
            cfg->programs[n++] = tmp;
        }
        cfg->n_programs = n;
    }
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(j, "master");
    if (cJSON_IsObject(m)) {
        get_bool(m, "enabled", &cfg->master.enabled);
        get_u8(m, "output", &cfg->master.output);
        get_u16(m, "lead", &cfg->master.lead_s);
        get_u16(m, "lag", &cfg->master.lag_s);
    }
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(j, "skip");
    if (cJSON_IsObject(s)) {
        get_bool(s, "rain_sensor", &cfg->skip.rain_sensor);
        get_f(s, "rain_forecast_mm", &cfg->skip.rain_forecast_mm);
        get_u8(s, "rain_forecast_prob", &cfg->skip.rain_forecast_prob);
        get_f(s, "rain_past_mm", &cfg->skip.rain_past_mm);
        get_bool(s, "freeze", &cfg->skip.freeze);
        get_f(s, "freeze_c", &cfg->skip.freeze_c);
        get_bool(s, "wind", &cfg->skip.wind);
        get_f(s, "wind_kmh", &cfg->skip.wind_kmh);
    }
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(j, "dormancy");
    if (cJSON_IsObject(d)) {
        int mode = get_enum(d, "mode", DORMANT, COUNT(DORMANT), (int)cfg->dormancy.mode);
        if (mode < 0) return "unknown dormancy mode";
        cfg->dormancy.mode = (irr_dormant_mode_t)mode;
        get_f(d, "tmax_c", &cfg->dormancy.tmax_c);
        get_f(d, "et0_mm", &cfg->dormancy.et0_mm);
        get_f(d, "margin_c", &cfg->dormancy.margin_c);
        get_u8(d, "resume_days", &cfg->dormancy.resume_days);
        const cJSON *f = cJSON_GetObjectItemCaseSensitive(d, "from");
        const cJSON *t = cJSON_GetObjectItemCaseSensitive(d, "to");
        if (f && (!cJSON_IsString(f) || !parse_mmdd(f->valuestring, &cfg->dormancy.from))) return "invalid dormancy from";
        if (t && (!cJSON_IsString(t) || !parse_mmdd(t->valuestring, &cfg->dormancy.to))) return "invalid dormancy to";
    }
    const cJSON *fl = cJSON_GetObjectItemCaseSensitive(j, "flow");
    if (cJSON_IsObject(fl)) {
        get_bool(fl, "enabled", &cfg->flow.enabled);
        get_f(fl, "pulses_per_l", &cfg->flow.pulses_per_l);
        get_f(fl, "leak_lpm", &cfg->flow.leak_lpm);
        get_u8(fl, "high_pct", &cfg->flow.high_pct);
        get_u8(fl, "low_pct", &cfg->flow.low_pct);
        get_u16(fl, "settle", &cfg->flow.settle_s);
        get_u16(fl, "alert_delay", &cfg->flow.alert_s);
    }
    const cJSON *sl = cJSON_GetObjectItemCaseSensitive(j, "probes");
    if (sl) {
        if (!cJSON_IsArray(sl) || cJSON_GetArraySize(sl) > IRR_MAX_PROBES) return "invalid soil probes";
        int i = 0;
        const cJSON *x;
        cJSON_ArrayForEach(x, sl) {
            irr_probe_cfg_t *pc = &cfg->probes[i++];
            if (!cJSON_IsObject(x)) return "invalid soil probe";
            const cJSON *zs = cJSON_GetObjectItemCaseSensitive(x, "zones");
            if (zs) {
                if (!cJSON_IsArray(zs)) return "invalid soil probe zones";
                uint32_t mask = 0;
                const cJSON *z;
                cJSON_ArrayForEach(z, zs) {
                    if (!cJSON_IsNumber(z) || z->valueint < 1 || z->valueint > IRR_MAX_ZONES || z->valueint > 32) {
                        return "invalid soil probe zone";
                    }
                    mask |= 1u << (z->valueint - 1);
                }
                pc->zones = mask;
            }
            get_u16(x, "dry_mv", &pc->dry_mv);
            get_u16(x, "wet_mv", &pc->wet_mv);
            get_u8(x, "dry_pct", &pc->dry_pct);
            get_u8(x, "wet_pct", &pc->wet_pct);
            get_bool(x, "correct", &pc->correct);
        }
    }
    get_u8(j, "budget_pct", &cfg->budget_pct);
    get_u32(j, "max_zone_runtime", &cfg->max_zone_runtime_s);
    get_f(j, "et0_reference", &cfg->et0_reference);
    get_u8(j, "max_adjust_pct", &cfg->max_adjust_pct);
    return NULL;
}
