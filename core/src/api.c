#include "irr/api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "irr/json.h"

/* ------------------------------------------------------------------ helpers */

static const char *str_item(const cJSON *j, const char *k)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(j, k);
    return cJSON_IsString(x) ? x->valuestring : NULL;
}

static bool num_item(const cJSON *j, const char *k, double *v)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(j, k);
    if (!cJSON_IsNumber(x)) return false;
    *v = x->valuedouble;
    return true;
}

static int find_program_idx(const irr_config_t *cfg, uint8_t id)
{
    for (uint8_t i = 0; i < cfg->n_programs; i++) {
        if (cfg->programs[i].id == id) return i;
    }
    return -1;
}

bool irr_ext_rain_active(const irr_ext_rain_t *r, uint32_t mono_s)
{
    return r && r->wet && (r->until_mono == 0 || mono_s < r->until_mono);
}

/* ------------------------------------------------------------- system/location */

cJSON *irr_json_system(const irr_config_t *cfg, uint16_t manual_default_min)
{
    cJSON *full = irr_json_config(cfg);
    cJSON *j = cJSON_CreateObject();
    static const char *const KEYS[] = { "master", "skip", "dormancy", "flow", "probes", "budget_pct", "max_zone_runtime", "et0_reference", "max_adjust_pct" };
    for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++) {
        cJSON_AddItemToObject(j, KEYS[i], cJSON_DetachItemFromObjectCaseSensitive(full, KEYS[i]));
    }
    cJSON_Delete(full);
    cJSON_AddNumberToObject(j, "manual_default_min", manual_default_min);
    return j;
}

const char *irr_json_parse_system(const cJSON *j, irr_config_t *cfg, uint16_t *manual_default_min)
{
    if (!cJSON_IsObject(j)) return "system must be an object";
    double d;
    if (num_item(j, "max_zone_runtime", &d) && (d < 60 || d > 14400)) return "max_zone_runtime out of range (60..14400)";
    if (num_item(j, "max_adjust_pct", &d) && (d < 100 || d > 250)) return "max_adjust_pct out of range (100..250)";
    if (num_item(j, "et0_reference", &d) && (d <= 0 || d > 20)) return "et0_reference out of range";
    if (num_item(j, "budget_pct", &d) && (d < 10 || d > 200)) return "budget_pct out of range (10..200)";
    if (num_item(j, "manual_default_min", &d)) {
        if (d < 1 || d > 240) return "manual_default_min out of range (1..240)";
        *manual_default_min = (uint16_t)d;
    }
    /* Only pass the system keys to the config parser (never zones/programs). */
    cJSON *w = cJSON_CreateObject();
    static const char *const KEYS[] = { "master", "skip", "dormancy", "flow", "probes", "budget_pct", "max_zone_runtime", "et0_reference", "max_adjust_pct" };
    for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++) {
        cJSON *x = cJSON_GetObjectItemCaseSensitive(j, KEYS[i]);
        if (x) cJSON_AddItemReferenceToObject(w, KEYS[i], x);
    }
    const char *err = irr_json_parse_config(w, cfg);
    cJSON_Delete(w);
    return err;
}

cJSON *irr_json_location(const irr_location_t *l)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "lat", l->lat);
    cJSON_AddNumberToObject(j, "lon", l->lon);
    cJSON_AddStringToObject(j, "location_name", l->name);
    cJSON_AddBoolToObject(j, "weather_enabled", l->weather_enabled);
    cJSON_AddBoolToObject(j, "tz_auto", l->tz_auto);
    cJSON_AddNumberToObject(j, "utc_offset", l->utc_offset_s);
    cJSON_AddStringToObject(j, "tz_name", l->tz_name);
    return j;
}

const char *irr_json_parse_location(const cJSON *j, irr_location_t *l)
{
    if (!cJSON_IsObject(j)) return "location must be an object";
    irr_location_t t = *l;
    double d;
    if (num_item(j, "lat", &d)) { if (d < -90 || d > 90) return "lat out of range"; t.lat = d; }
    if (num_item(j, "lon", &d)) { if (d < -180 || d > 180) return "lon out of range"; t.lon = d; }
    if (num_item(j, "utc_offset", &d)) {
        if (d < -14 * 3600 || d > 14 * 3600) return "utc_offset out of range";
        t.utc_offset_s = (int32_t)d;
    }
    const char *s;
    if ((s = str_item(j, "location_name"))) snprintf(t.name, sizeof(t.name), "%s", s);
    if ((s = str_item(j, "tz_name"))) snprintf(t.tz_name, sizeof(t.tz_name), "%s", s);
    const cJSON *b;
    if (cJSON_IsBool(b = cJSON_GetObjectItemCaseSensitive(j, "weather_enabled"))) t.weather_enabled = cJSON_IsTrue(b);
    if (cJSON_IsBool(b = cJSON_GetObjectItemCaseSensitive(j, "tz_auto"))) t.tz_auto = cJSON_IsTrue(b);
    *l = t;
    return NULL;
}

cJSON *irr_json_event(const irr_event_t *ev)
{
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "type", irr_event_name(ev->type));
    cJSON_AddNumberToObject(e, "zone", ev->zone);
    cJSON_AddNumberToObject(e, "program", ev->program);
    cJSON_AddStringToObject(e, "source", irr_source_name(ev->source));
    if (ev->type == IRR_EV_SKIP) cJSON_AddStringToObject(e, "reason", irr_skip_name(ev->skip));
    if (ev->type == IRR_EV_ALERT) {
        cJSON_AddStringToObject(e, "reason", irr_alert_name(ev->alert));
        cJSON_AddNumberToObject(e, "lpm", (int)(ev->lpm * 10 + 0.5f) / 10.0);
    }
    if (ev->type == IRR_EV_PROGRAM_START) cJSON_AddNumberToObject(e, "factor", ev->factor_pct);
    cJSON_AddNumberToObject(e, "seconds", ev->seconds);
    return e;
}

void irr_json_soil_state(cJSON *st, const irr_engine_t *e)
{
    const irr_config_t *cfg = e->cfg;
    bool any = false;
    for (int i = 0; i < IRR_MAX_PROBES; i++) any |= e->probes[i].status != IRR_PROBE_OFF;
    if (!any) return;               /* no probe input configured: keep the state small (Sonoff) */
    cJSON *a = cJSON_AddArrayToObject(st, "probes");
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        const irr_probe_t *p = &e->probes[i];
        const irr_probe_cfg_t *pc = &cfg->probes[i];
        cJSON *x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "id", i + 1);
        cJSON_AddStringToObject(x, "status", irr_probe_status_name(p->status));
        cJSON *zs = cJSON_AddArrayToObject(x, "zones");
        for (int id = 1; id <= IRR_MAX_ZONES && id <= 32; id++) {
            if (pc->zones & (1u << (id - 1))) cJSON_AddItemToArray(zs, cJSON_CreateNumber(id));
        }
        if (p->status != IRR_PROBE_OFF) cJSON_AddNumberToObject(x, "mv", p->mv);
        else cJSON_AddNullToObject(x, "mv");
        if (p->status == IRR_PROBE_OK) {
            cJSON_AddNumberToObject(x, "pct", (int)(p->pct + 0.5f));
            const char *lvl = p->pct >= pc->wet_pct ? "wet" : p->pct <= pc->dry_pct ? "dry" : "ok";
            cJSON_AddStringToObject(x, "level", lvl);
        } else {
            cJSON_AddNullToObject(x, "pct");
            cJSON_AddNullToObject(x, "level");
        }
        cJSON_AddItemToArray(a, x);
    }
}

void irr_json_state_extras(cJSON *st, const irr_engine_t *e, const irr_plan_src_t *plan, bool flow_input)
{
    const irr_config_t *cfg = e->cfg;
    cJSON_AddNumberToObject(st, "budget_pct", cfg->budget_pct);
    const irr_flow_t *f = &e->flow;
    if (cfg->flow.enabled && flow_input) {
        cJSON *fl = cJSON_AddObjectToObject(st, "flow");
        cJSON_AddNumberToObject(fl, "lpm", (int)(f->rate_lpm * 10 + 0.5f) / 10.0);
        cJSON_AddNumberToObject(fl, "total_l", (double)(int64_t)(f->total_l + 0.5));
        cJSON *lr = cJSON_AddArrayToObject(fl, "learned");
        for (uint8_t i = 0; i < cfg->n_zones; i++) {
            const irr_zone_t *z = &cfg->zones[i];
            cJSON_AddItemToArray(lr, cJSON_CreateNumber((int)(f->learned[z->id - 1] * 10 + 0.5f) / 10.0));
        }
    } else {
        cJSON_AddNullToObject(st, "flow");
    }
    if (f->alert != IRR_ALERT_NONE) {
        cJSON *a = cJSON_AddObjectToObject(st, "alert");
        cJSON_AddStringToObject(a, "type", irr_alert_name(f->alert));
        cJSON_AddNumberToObject(a, "zone", f->alert_zone);
        cJSON_AddNumberToObject(a, "lpm", (int)(f->alert_lpm * 10 + 0.5f) / 10.0);
        cJSON_AddBoolToObject(a, "lockout", f->lockout);
    } else {
        cJSON_AddNullToObject(st, "alert");
    }
    irr_json_soil_state(st, e);
    cJSON *p = cJSON_AddObjectToObject(st, "plan");
    const char *src = "programmed";            /* no usable forecast: programmed run times */
    if (plan->weather_enabled && plan->days_left >= 0) src = plan->live ? "live" : "last_known";
    cJSON_AddStringToObject(p, "source", src);
    cJSON_AddNumberToObject(p, "fetched", plan->fetched);
    cJSON_AddNumberToObject(p, "days_left", plan->days_left);
}

cJSON *irr_backup_build(const irr_config_t *cfg, const irr_location_t *loc, uint16_t manual_default_min,
                        const irr_backup_meta_t *m)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "format", IRR_BACKUP_FORMAT);
    cJSON_AddNumberToObject(j, "v", 1);
    cJSON_AddStringToObject(j, "product", m && m->product ? m->product : "evapo");
    if (m && m->model) cJSON_AddStringToObject(j, "model", m->model);
    if (m && m->fw) cJSON_AddStringToObject(j, "fw", m->fw);
    cJSON_AddNumberToObject(j, "schema", IRR_BACKUP_SCHEMA);
    if (m && m->created) cJSON_AddNumberToObject(j, "created", m->created);
    if (m && m->device) cJSON_AddStringToObject(j, "device", m->device);
    if (m && m->name) cJSON_AddStringToObject(j, "name", m->name);
    if (m && m->reason) cJSON_AddStringToObject(j, "reason", m->reason);
    if (m && m->req) cJSON_AddStringToObject(j, "req", m->req);
    cJSON *d = cJSON_AddObjectToObject(j, "data");
    cJSON_AddItemToObject(d, "config", irr_json_config(cfg));
    if (loc) cJSON_AddItemToObject(d, "location", irr_json_location(loc));
    cJSON_AddNumberToObject(d, "manual_default_min", manual_default_min);
    return j;
}

const char *irr_backup_parse(const cJSON *j, const char *product, irr_config_t *cfg, irr_backup_extra_t *extra)
{
    if (!cJSON_IsObject(j)) return "backup must be an object";
    if (extra) {
        extra->has_location = false;
        extra->has_manual = false;
    }
    const cJSON *fmt = cJSON_GetObjectItemCaseSensitive(j, "format");
    if (!fmt) return irr_json_parse_config(j, cfg);       /* bare config (files from older firmware) */
    if (!cJSON_IsString(fmt) || strcmp(fmt->valuestring, IRR_BACKUP_FORMAT) != 0) return "not a backup file";
    const char *p = str_item(j, "product");
    if (product && (!p || strcmp(p, product) != 0)) return "backup is for another product";
    double d;
    if (num_item(j, "schema", &d) && d > IRR_BACKUP_SCHEMA) return "backup is from newer firmware";
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(j, "data");
    if (!cJSON_IsObject(data)) return "backup has no data";
    const cJSON *c = cJSON_GetObjectItemCaseSensitive(data, "config");
    if (!cJSON_IsObject(c)) return "backup has no config";
    const cJSON *loc = cJSON_GetObjectItemCaseSensitive(data, "location");
    irr_location_t l;
    if (loc && extra) {
        l = extra->location;
        const char *err = irr_json_parse_location(loc, &l);
        if (err) return err;
    }
    if (num_item(data, "manual_default_min", &d) && (d < 1 || d > 240)) return "manual_default_min out of range (1..240)";
    const char *err = irr_json_parse_config(c, cfg);
    if (err) return err;
    if (extra) {
        if (loc) { extra->location = l; extra->has_location = true; }
        if (num_item(data, "manual_default_min", &d)) { extra->manual_default_min = (uint16_t)d; extra->has_manual = true; }
    }
    return NULL;
}

cJSON *irr_api_result_json(const irr_api_result_t *r, uint32_t rev)
{
    cJSON *j = cJSON_CreateObject();
    if (r->req[0]) cJSON_AddStringToObject(j, "req", r->req);
    cJSON_AddBoolToObject(j, "ok", r->ok);
    cJSON_AddStringToObject(j, "target", r->target);
    if (r->ok) cJSON_AddNumberToObject(j, "rev", rev);
    else cJSON_AddStringToObject(j, "error", r->error ? r->error : "error");
    return j;
}

/* --------------------------------------------------------------- live commands */

static void cmd_zone(irr_api_ctx_t *c, int id, const char *payload, const cJSON *j)
{
    uint32_t secs = (uint32_t)*c->manual_default_min * 60;
    const char *act = str_item(j, "action");
    double d;
    if (num_item(j, "duration", &d) && d > 0) secs = (uint32_t)d;
    bool on;
    if (act) {
        on = strcmp(act, "on") == 0 || strcmp(act, "run") == 0;
    } else if (strcasecmp(payload, "ON") == 0) {
        on = true;
    } else if (strcasecmp(payload, "OFF") == 0) {
        on = false;
    } else if (cJSON_IsNumber(j)) {
        on = j->valuedouble > 0;            /* bare number = minutes */
        if (on) secs = (uint32_t)(j->valuedouble * 60);
    } else {
        return;
    }
    if (on) irr_engine_run_zone(c->engine, (uint8_t)id, secs, IRR_SRC_REMOTE, c->now);
    else irr_engine_stop_zone(c->engine, (uint8_t)id, c->now);
}

/* ----------------------------------------------------------- config commands */

/* Validate the scratch config and make it live. */
static bool commit(irr_api_ctx_t *c, irr_api_result_t *r, bool stop_all)
{
    const char *err = irr_config_validate(c->scratch, c->n_outputs);
    if (err) {
        r->error = err;
        return false;
    }
    if (stop_all) irr_engine_stop_all(c->engine, c->now);
    *c->cfg = *c->scratch;
    if (stop_all) irr_engine_config_changed(c->engine);
    r->flags |= IRR_API_CONFIG | IRR_API_STATE;
    return true;
}

static void cmd_config(irr_api_ctx_t *c, const char *what, cJSON *j, irr_api_result_t *r)
{
    int id = 0;
    r->flags |= IRR_API_RESULT;
    snprintf(r->target, sizeof(r->target), "%s", what);
    r->error = NULL;

    if (strcmp(what, "get") == 0) {
        r->flags |= IRR_API_REPUBLISH;
        r->ok = true;
        return;
    }
    if (!cJSON_IsObject(j) && !cJSON_IsArray(j)) {
        r->error = "invalid JSON";
        return;
    }
    *c->scratch = *c->cfg;

    if (strcmp(what, "zones") == 0) {
        if (!cJSON_IsArray(j)) { r->error = "array expected"; return; }
        if (cJSON_GetArraySize(j) < 1 || cJSON_GetArraySize(j) > c->n_outputs) { r->error = "zone count out of range"; return; }
        cJSON *w = cJSON_CreateObject();
        cJSON_AddItemReferenceToObject(w, "zones", j);
        const char *err = irr_json_parse_config(w, c->scratch);
        cJSON_Delete(w);
        if (err) { r->error = err; return; }
        for (uint8_t i = 0; i < c->scratch->n_zones; i++) c->scratch->zones[i].id = (uint8_t)(i + 1);
        r->ok = commit(c, r, true);
    } else if (sscanf(what, "zone/%d", &id) == 1) {
        irr_zone_t *z = irr_find_zone_mut(c->scratch, (uint8_t)id);
        if (id <= 0 || !z) { r->error = "unknown zone"; return; }
        uint8_t old_output = z->output;
        const char *err = irr_json_parse_zone(j, z);
        if (err) { r->error = err; return; }
        z->id = (uint8_t)id;
        r->ok = commit(c, r, z->output != old_output);
    } else if (sscanf(what, "program/%d", &id) == 1) {
        if (id <= 0 || id > IRR_MAX_PROGRAMS) { r->error = "program id out of range"; return; }
        int idx = find_program_idx(c->scratch, (uint8_t)id);
        const cJSON *del = cJSON_GetObjectItemCaseSensitive(j, "delete");
        if (cJSON_IsTrue(del)) {
            if (idx < 0) { r->error = "unknown program"; return; }
            irr_config_t *s = c->scratch;
            memmove(&s->programs[idx], &s->programs[idx + 1], (size_t)(s->n_programs - idx - 1) * sizeof(irr_program_t));
            s->n_programs--;
            r->ok = commit(c, r, false);
            if (r->ok) r->deleted_program = (uint8_t)id;
            return;
        }
        if (idx < 0) {
            if (c->scratch->n_programs >= IRR_MAX_PROGRAMS) { r->error = "too many programs"; return; }
            idx = c->scratch->n_programs++;
            irr_program_defaults(&c->scratch->programs[idx], (uint8_t)id);
        }
        irr_program_t *p = &c->scratch->programs[idx];
        const char *err = irr_json_parse_program(j, p);
        if (err) { r->error = err; return; }
        p->id = (uint8_t)id;
        r->ok = commit(c, r, false);
    } else if (strcmp(what, "system") == 0) {
        uint16_t mdm = *c->manual_default_min;
        irr_master_t old_master = c->scratch->master;
        const char *err = irr_json_parse_system(j, c->scratch, &mdm);
        if (err) { r->error = err; return; }
        bool master_changed = memcmp(&old_master, &c->scratch->master, sizeof(old_master)) != 0;
        r->ok = commit(c, r, master_changed);
        if (r->ok && mdm != *c->manual_default_min) {
            *c->manual_default_min = mdm;
            r->flags |= IRR_API_SETTINGS;
        }
    } else if (strcmp(what, "location") == 0) {
        const char *err = irr_json_parse_location(j, c->loc);
        if (err) { r->error = err; return; }
        r->ok = true;
        r->flags |= IRR_API_SETTINGS | IRR_API_WEATHER | IRR_API_CONFIG;
    } else {
        r->error = "unknown config target";
    }
}

/* ------------------------------------------------------------------- dispatch */

int irr_api_handle(irr_api_ctx_t *c, const char *sub, const char *payload, irr_api_result_t *r)
{
    memset(r, 0, sizeof(*r));
    if (!payload) payload = "";
    cJSON *j = cJSON_Parse(payload);
    const char *req = str_item(j, "req");
    if (req) snprintf(r->req, sizeof(r->req), "%s", req);
    int id = 0;
    double d;

    if (strncmp(sub, "config/", 7) == 0) {
        cmd_config(c, sub + 7, j, r);
    } else if (sscanf(sub, "zone/%d", &id) == 1) {
        cmd_zone(c, id, payload, j);
        r->flags |= IRR_API_STATE;
    } else if (sscanf(sub, "program/%d", &id) == 1) {
        const char *act = str_item(j, "action");
        if (act && strcmp(act, "stop") == 0) {
            irr_engine_stop_all(c->engine, c->now);
        } else {
            const cJSON *a = cJSON_GetObjectItemCaseSensitive(j, "adjust");
            irr_engine_run_program(c->engine, (uint8_t)id, IRR_SRC_REMOTE, !cJSON_IsFalse(a), c->now);
        }
        r->flags |= IRR_API_STATE;
    } else if (strcmp(sub, "stop_all") == 0) {
        irr_engine_stop_all(c->engine, c->now);
        r->flags |= IRR_API_STATE;
    } else if (strcmp(sub, "skip") == 0) {
        irr_engine_skip_current(c->engine, c->now);
        r->flags |= IRR_API_STATE;
    } else if (strcmp(sub, "mode") == 0) {
        const char *m = str_item(j, "mode");
        if (m && (strcmp(m, "auto") == 0 || strcmp(m, "off") == 0)) {
            irr_engine_set_mode(c->engine, strcmp(m, "off") == 0 ? IRR_MODE_OFF : IRR_MODE_AUTO, c->now);
            r->flags |= IRR_API_STATE | IRR_API_RUNTIME;
        }
    } else if (strcmp(sub, "rain_delay") == 0) {
        if (num_item(j, "days", &d) && d >= 0 && d <= 30) {
            irr_engine_set_rain_delay(c->engine, (uint8_t)d, c->now);
            r->flags |= IRR_API_STATE | IRR_API_RUNTIME;
        }
    } else if (strcmp(sub, "sensor/rain") == 0) {
        const cJSON *w = cJSON_GetObjectItemCaseSensitive(j, "wet");
        if (cJSON_IsBool(w) && c->ext_rain) {
            c->ext_rain->wet = cJSON_IsTrue(w);
            uint32_t ttl = num_item(j, "ttl", &d) && d > 0 ? (uint32_t)d : 0;
            c->ext_rain->until_mono = ttl ? c->now->mono_s + ttl : 0;
            if (c->ext_rain->until_mono == 0 && ttl) c->ext_rain->until_mono = 1;
            r->flags |= IRR_API_STATE;
        }
    } else if (strcmp(sub, "budget") == 0) {
        /* {"pct":90} or a bare number */
        if ((num_item(j, "pct", &d) || (cJSON_IsNumber(j) && (d = j->valuedouble, true))) && d >= 10 && d <= 200) {
            c->cfg->budget_pct = (uint8_t)(d + 0.5);
            r->flags |= IRR_API_STATE | IRR_API_CONFIG;
        }
    } else if (strcmp(sub, "alert/clear") == 0) {
        irr_flow_clear(c->engine);
        r->flags |= IRR_API_STATE | IRR_API_RUNTIME;
    } else if (strcmp(sub, "weather/refresh") == 0) {
        r->flags |= IRR_API_WEATHER;
    }
    cJSON_Delete(j);
    return r->flags;
}
