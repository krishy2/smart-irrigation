#include "irr/engine.h"

#include <string.h>

#define MIN_STEP_S 60   /* adjusted steps shorter than this are dropped */

/* ---------------------------------------------------------------- calendar */

/* Howard Hinnant's algorithms, proleptic Gregorian. */
int32_t irr_days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

void irr_civil_from_days(int32_t z, uint16_t *y, uint8_t *m, uint8_t *d, uint8_t *wday)
{
    int32_t zz = z + 719468;
    const int32_t era = (zz >= 0 ? zz : zz - 146096) / 146097;
    const unsigned doe = (unsigned)(zz - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int yy = (int)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned dd = doy - (153 * mp + 2) / 5 + 1;
    const unsigned mm = mp < 10 ? mp + 3 : mp - 9;
    if (y) *y = (uint16_t)(yy + (mm <= 2));
    if (m) *m = (uint8_t)mm;
    if (d) *d = (uint8_t)dd;
    if (wday) *wday = (uint8_t)(z >= -4 ? (z + 4) % 7 : (z + 5) % 7 + 6);
}

void irr_now_from_local(irr_now_t *now, int32_t day, uint32_t sec_of_day, uint32_t mono_s)
{
    now->valid = true;
    now->day = day;
    now->sec_of_day = sec_of_day;
    now->mono_s = mono_s;
    irr_civil_from_days(day, &now->year, &now->month, &now->mday, &now->wday);
}

/* ---------------------------------------------------------------- planning */

bool irr_program_in_season(const irr_program_t *p, uint8_t month, uint8_t mday)
{
    if (p->season_from == 0 || p->season_to == 0) {
        return true;
    }
    uint16_t md = (uint16_t)(month * 100 + mday);
    if (p->season_from <= p->season_to) {
        return md >= p->season_from && md <= p->season_to;
    }
    return md >= p->season_from || md <= p->season_to;     /* wraps over new year */
}

bool irr_program_runs_on(const irr_program_t *p, int32_t day, uint8_t month, uint8_t mday,
                         uint8_t wday)
{
    if (!p->enabled || p->n_steps == 0) {
        return false;
    }
    switch (p->days.mode) {
    case IRR_DAYS_WEEKDAYS:
        return (p->days.weekday_mask >> wday) & 1;
    case IRR_DAYS_INTERVAL: {
        int32_t iv = p->days.interval ? p->days.interval : 1;
        int32_t diff = day - p->days.anchor_day;
        int32_t r = diff % iv;
        return (r < 0 ? r + iv : r) == 0;
    }
    case IRR_DAYS_ODD:
        /* skip 31st and Feb 29th so odd days never run twice in a row */
        return (mday & 1) && mday != 31 && !(month == 2 && mday == 29);
    case IRR_DAYS_EVEN:
        return !(mday & 1);
    }
    return false;
}

int16_t irr_start_minute(const irr_start_t *s, const irr_weather_t *w)
{
    int m;
    switch (s->type) {
    case IRR_START_SUNRISE:
        m = (w && w->valid && w->sunrise_min > 0 ? w->sunrise_min : 6 * 60) + s->minute;
        break;
    case IRR_START_SUNSET:
        m = (w && w->valid && w->sunset_min > 0 ? w->sunset_min : 18 * 60) + s->minute;
        break;
    case IRR_START_FIXED:
    default:
        m = s->minute;
        break;
    }
    if (m < 0) m = 0;
    if (m > 1439) m = 1439;
    return (int16_t)m;
}

typedef struct {
    uint8_t zone;
    uint32_t cycle_s;
    uint32_t last_s;    /* last cycle may be shorter */
    uint16_t cycles_left;
    uint16_t soak_s;
    uint32_t ready_at;
} plan_step_t;

static uint16_t emit(irr_slot_t *out, uint16_t n, uint16_t max, uint8_t zone, uint8_t prog,
                     uint32_t secs)
{
    if (secs == 0) {
        return n;
    }
    if (zone == 0 && n > 0 && out[n - 1].zone == 0) {  /* merge pauses */
        out[n - 1].seconds += secs;
        return n;
    }
    if (n >= max) {
        return n;
    }
    out[n].zone = zone;
    out[n].program = prog;
    out[n].source = IRR_SRC_SCHEDULE;
    out[n].seconds = secs;
    return n + 1;
}

uint16_t irr_plan_program(const irr_config_t *cfg, const irr_program_t *p,
                          const irr_weather_t *w, const float *deficits, uint8_t month,
                          bool adjust, irr_slot_t *out, uint16_t max_out,
                          uint16_t *factor_pct)
{
    return irr_plan_program_soil(cfg, p, w, deficits, NULL, month, adjust, out, max_out, factor_pct, NULL);
}

uint16_t irr_plan_program_soil(const irr_config_t *cfg, const irr_program_t *p,
                               const irr_weather_t *w, const float *deficits, const uint8_t *soil,
                               uint8_t month, bool adjust, irr_slot_t *out, uint16_t max_out,
                               uint16_t *factor_pct, uint8_t *soil_skipped)
{
    if (soil_skipped) {
        *soil_skipped = 0;
    }
    plan_step_t st[IRR_MAX_STEPS];
    uint8_t ns = 0;
    float factor = 1.0f;

    if (adjust) {
        if (p->adjust == IRR_ADJUST_PERCENT) {
            factor = irr_percent_factor(cfg, w);
        }
        if (p->adjust != IRR_ADJUST_WATER_BALANCE && month >= 1 && month <= 12) {
            factor *= p->monthly_pct[month - 1] / 100.0f;
        }
    }
    float budget = adjust && cfg->budget_pct ? cfg->budget_pct / 100.0f : 1.0f;
    factor *= budget;
    if (factor_pct) {
        *factor_pct = (uint16_t)(factor * 100.0f + 0.5f);
    }

    for (uint8_t i = 0; i < p->n_steps && ns < IRR_MAX_STEPS; i++) {
        const irr_step_t *s = &p->steps[i];
        const irr_zone_t *z = irr_find_zone(cfg, s->zone);
        if (!z || !z->enabled) {
            continue;
        }
        uint8_t level = adjust && soil ? soil[z->id - 1] : IRR_MOIST_NONE;
        if (level == IRR_MOIST_WET) {
            if (soil_skipped) {
                (*soil_skipped)++;
            }
            continue;
        }
        uint32_t secs;
        if (adjust && p->adjust == IRR_ADJUST_WATER_BALANCE) {
            float d = deficits ? deficits[z->id - 1] : z->taw;
            if (level == IRR_MOIST_DRY && d < z->taw * z->mad) {
                d = z->taw * z->mad;        /* probe says dry: water even if the model disagrees */
            }
            secs = (uint32_t)(irr_bucket_runtime(z, d, s->duration_s) * budget + 0.5f);
        } else {
            secs = (uint32_t)(s->duration_s * factor + 0.5f);
        }
        if (secs > cfg->max_zone_runtime_s) {
            secs = cfg->max_zone_runtime_s;
        }
        if (secs < MIN_STEP_S) {
            continue;
        }
        uint16_t mc = s->max_cycle_s ? s->max_cycle_s : z->max_cycle_s;
        uint16_t soak = s->min_soak_s ? s->min_soak_s : z->min_soak_s;
        plan_step_t *ps = &st[ns++];
        ps->zone = z->id;
        ps->soak_s = soak;
        ps->ready_at = 0;
        if (mc && soak && secs > mc) {
            uint16_t n = (uint16_t)((secs + mc - 1) / mc);
            ps->cycles_left = n;
            ps->cycle_s = secs / n;
            ps->last_s = secs - ps->cycle_s * (n - 1);
        } else {
            ps->cycles_left = 1;
            ps->cycle_s = secs;
            ps->last_s = secs;
        }
    }

    uint16_t n = 0;
    uint32_t t = 0;
    uint8_t rr = 0;
    bool first = true;
    for (;;) {
        bool any = false;
        uint32_t earliest = UINT32_MAX;
        int pick = -1;
        for (uint8_t k = 0; k < ns; k++) {
            uint8_t i = (uint8_t)((rr + k) % ns);
            if (st[i].cycles_left == 0) {
                continue;
            }
            any = true;
            if (st[i].ready_at <= t) {
                pick = i;
                break;
            }
            if (st[i].ready_at < earliest) {
                earliest = st[i].ready_at;
            }
        }
        if (!any) {
            break;
        }
        if (pick < 0) {
            n = emit(out, n, max_out, 0, p->id, earliest - t);
            t = earliest;
            continue;
        }
        plan_step_t *ps = &st[pick];
        if (!first && p->zone_delay_s) {
            n = emit(out, n, max_out, 0, p->id, p->zone_delay_s);
            t += p->zone_delay_s;
        }
        first = false;
        uint32_t secs = ps->cycles_left == 1 ? ps->last_s : ps->cycle_s;
        n = emit(out, n, max_out, ps->zone, p->id, secs);
        t += secs;
        ps->cycles_left--;
        ps->ready_at = t + ps->soak_s;
        rr = (uint8_t)((pick + 1) % ns);
    }
    /* never end on a pause */
    while (n > 0 && out[n - 1].zone == 0) {
        n--;
    }
    return n;
}

/* ---------------------------------------------------------------- engine */

static void ev(irr_engine_t *e, irr_event_type_t type, uint8_t zone, uint8_t prog,
               irr_source_t src, irr_skip_t skip, uint32_t secs, uint16_t factor)
{
    if (!e->hooks.on_event) {
        return;
    }
    irr_event_t x = {
        .type = type, .zone = zone, .program = prog, .source = src,
        .skip = skip, .seconds = secs, .factor_pct = factor,
    };
    e->hooks.on_event(e->hooks.ctx, &x);
}

static void out_set(irr_engine_t *e, uint8_t output, bool on)
{
    if (output != IRR_NO_OUTPUT && e->hooks.set_output) {
        e->hooks.set_output(e->hooks.ctx, output, on);
    }
}

static void all_outputs_off(irr_engine_t *e)
{
    const irr_config_t *c = e->cfg;
    for (uint8_t i = 0; i < c->n_zones; i++) {
        out_set(e, c->zones[i].output, false);
    }
    if (c->master.enabled) {
        out_set(e, c->master.output, false);
    }
    e->master_on = false;
    e->master_off_at = 0;
}

void irr_engine_init(irr_engine_t *e, const irr_config_t *cfg, const irr_hooks_t *hooks)
{
    memset(e, 0, sizeof(*e));
    e->cfg = cfg;
    if (hooks) {
        e->hooks = *hooks;
    }
    e->mode = IRR_MODE_AUTO;
    e->bucket_day = -1;
    e->weather_day = -1;
    e->dormancy_day = -1;
    for (int i = 0; i < IRR_MAX_PROGRAMS; i++) {
        for (int j = 0; j < IRR_MAX_STARTS; j++) {
            e->last_trigger[i][j] = -1;
        }
    }
    for (uint8_t i = 0; i < cfg->n_zones; i++) {
        const irr_zone_t *z = &cfg->zones[i];
        if (z->id >= 1 && z->id <= IRR_MAX_ZONES) {
            e->deficit[z->id - 1] = z->taw * z->mad;   /* start at the watering threshold */
        }
    }
    all_outputs_off(e);
}

static bool program_running(const irr_engine_t *e, uint8_t id)
{
    for (uint8_t i = 0; i < e->n_running_programs; i++) {
        if (e->running_programs[i] == id) {
            return true;
        }
    }
    return false;
}

static bool program_has_slots(const irr_engine_t *e, uint8_t id)
{
    if (e->phase != IRR_PHASE_IDLE && e->cur.program == id) {
        return true;
    }
    for (uint16_t i = 0; i < e->q_len; i++) {
        if (e->queue[(e->q_head + i) % IRR_MAX_SLOTS].program == id) {
            return true;
        }
    }
    return false;
}

static void check_program_end(irr_engine_t *e)
{
    for (uint8_t i = 0; i < e->n_running_programs;) {
        uint8_t id = e->running_programs[i];
        if (!program_has_slots(e, id)) {
            ev(e, IRR_EV_PROGRAM_END, 0, id, IRR_SRC_SCHEDULE, IRR_SKIP_NONE, 0, 0);
            e->running_programs[i] = e->running_programs[--e->n_running_programs];
        } else {
            i++;
        }
    }
}

static const irr_zone_t *cur_zone(const irr_engine_t *e)
{
    return e->cur.zone ? irr_find_zone(e->cfg, e->cur.zone) : NULL;
}

/* Stop the current slot (if any). */
static void finish_current(irr_engine_t *e, uint32_t mono)
{
    if (e->phase == IRR_PHASE_RUN) {
        const irr_zone_t *z = cur_zone(e);
        uint32_t ran = mono - e->run_started;
        if (z) {
            out_set(e, z->output, false);
            e->deficit[z->id - 1] = irr_bucket_watered(z, e->deficit[z->id - 1], ran);
            if (z->use_master && e->master_on) {
                e->master_off_at = mono + e->cfg->master.lag_s;
                if (e->master_off_at == 0) e->master_off_at = 1;
            }
        }
        ev(e, IRR_EV_ZONE_STOP, e->cur.zone, e->cur.program, (irr_source_t)e->cur.source,
           IRR_SKIP_NONE, ran, 0);
    }
    e->phase = IRR_PHASE_IDLE;
    memset(&e->cur, 0, sizeof(e->cur));
}

static void start_run(irr_engine_t *e, const irr_zone_t *z, uint32_t mono)
{
    out_set(e, z->output, true);
    e->phase = IRR_PHASE_RUN;
    e->run_started = mono;
    e->phase_start = mono;
    uint32_t secs = e->cur.seconds;
    if (secs > e->cfg->max_zone_runtime_s) {
        secs = e->cfg->max_zone_runtime_s;
    }
    e->phase_end = mono + secs;
    ev(e, IRR_EV_ZONE_START, z->id, e->cur.program, (irr_source_t)e->cur.source,
       IRR_SKIP_NONE, secs, 0);
}

static void start_next(irr_engine_t *e, uint32_t mono)
{
    while (e->q_len > 0) {
        e->cur = e->queue[e->q_head];
        e->q_head = (uint16_t)((e->q_head + 1) % IRR_MAX_SLOTS);
        e->q_len--;

        if (e->cur.zone == 0) {
            e->phase = IRR_PHASE_PAUSE;
            e->phase_start = mono;
            e->phase_end = mono + e->cur.seconds;
            return;
        }
        const irr_zone_t *z = cur_zone(e);
        if (!z || !z->enabled) {
            continue;
        }
        bool need_master = e->cfg->master.enabled && z->use_master;
        if (need_master && !e->master_on) {
            out_set(e, e->cfg->master.output, true);
            e->master_on = true;
            e->master_off_at = 0;
            if (e->cfg->master.lead_s) {
                e->phase = IRR_PHASE_LEAD;
                e->phase_start = mono;
                e->phase_end = mono + e->cfg->master.lead_s;
                return;
            }
        } else if (need_master) {
            e->master_off_at = 0;   /* keep master on */
        }
        start_run(e, z, mono);
        return;
    }
    e->phase = IRR_PHASE_IDLE;
    memset(&e->cur, 0, sizeof(e->cur));
}

static int enqueue(irr_engine_t *e, const irr_slot_t *s, uint16_t n)
{
    if (e->q_len + n > IRR_MAX_SLOTS) {
        return -1;
    }
    for (uint16_t i = 0; i < n; i++) {
        e->queue[(e->q_head + e->q_len) % IRR_MAX_SLOTS] = s[i];
        e->q_len++;
    }
    return 0;
}

static void day_rollover(irr_engine_t *e)
{
    /* Apply yesterday's ET and rain to the water balance once per weather day. */
    if (!e->weather.valid || e->weather_day < 0 || e->bucket_day == e->weather_day) {
        return;
    }
    if (e->bucket_day >= 0) {
        for (uint8_t i = 0; i < e->cfg->n_zones; i++) {
            const irr_zone_t *z = &e->cfg->zones[i];
            e->deficit[z->id - 1] = irr_bucket_daily(z, e->deficit[z->id - 1],
                                                     e->weather.et0_yesterday,
                                                     e->weather.rain_yesterday);
        }
    }
    e->bucket_day = e->weather_day;
}

static void skip_event(irr_engine_t *e, uint8_t prog, irr_skip_t why)
{
    e->last_skip = why;
    e->last_skip_program = prog;
    ev(e, IRR_EV_SKIP, 0, prog, IRR_SRC_SCHEDULE, why, 0, 0);
}

static int do_run_program(irr_engine_t *e, const irr_program_t *p, irr_source_t src,
                          bool adjust, const irr_now_t *now)
{
    irr_slot_t slots[IRR_MAX_SLOTS];
    uint16_t factor = 100;
    uint8_t month = now && now->valid ? now->month : 0;
    uint8_t soil[IRR_MAX_ZONES];
    uint8_t wet = 0;
    irr_soil_levels(e, soil);
    uint16_t n = irr_plan_program_soil(e->cfg, p, &e->weather, e->deficit, soil, month, adjust, slots,
                                       IRR_MAX_SLOTS, &factor, &wet);
    if (n == 0) {
        skip_event(e, p->id, wet ? IRR_SKIP_SOIL_WET : IRR_SKIP_NO_WATER_NEEDED);
        return 1;
    }
    uint32_t total = 0;
    for (uint16_t i = 0; i < n; i++) {
        slots[i].source = (uint8_t)src;
        total += slots[i].seconds;
    }
    if (enqueue(e, slots, n) != 0) {
        return -1;
    }
    if (!program_running(e, p->id) && e->n_running_programs < IRR_MAX_PROGRAMS) {
        e->running_programs[e->n_running_programs++] = p->id;
    }
    ev(e, IRR_EV_PROGRAM_START, 0, p->id, src, IRR_SKIP_NONE, total, factor);
    if (e->phase == IRR_PHASE_IDLE) {
        start_next(e, now ? now->mono_s : 0);
    }
    return 0;
}

bool irr_date_in_window(uint16_t from, uint16_t to, uint8_t month, uint8_t mday)
{
    if (from == 0 || to == 0) {
        return false;
    }
    uint16_t md = (uint16_t)(month * 100 + mday);
    if (from <= to) {
        return md >= from && md <= to;
    }
    return md >= from || md <= to;
}

static void dormancy_update(irr_engine_t *e, const irr_now_t *now)
{
    const irr_dormancy_t *d = &e->cfg->dormancy;
    switch (d->mode) {
    case IRR_DORMANT_OFF:
        e->dormant = false;
        e->resume_count = 0;
        return;
    case IRR_DORMANT_DATES: {
        if (!now->valid) {
            return;
        }
        uint8_t m = now->month;
        if (e->southern) {
            m = (uint8_t)((m + 5) % 12 + 1);    /* July in the south = January in the north */
        }
        e->dormant = irr_date_in_window(d->from, d->to, m, now->mday);
        e->resume_count = 0;
        return;
    }
    case IRR_DORMANT_CLIMATE:
        break;
    }
    /* Climate: evaluate once per weather day. */
    const irr_weather_t *w = &e->weather;
    if (!w->valid || !w->has_week || e->weather_day < 0 || e->weather_day == e->dormancy_day) {
        return;
    }
    e->dormancy_day = e->weather_day;
    bool cold = w->tmax_mean7 < d->tmax_c || (d->et0_mm > 0 && w->et0_mean7 < d->et0_mm);
    if (!e->dormant) {
        if (cold) {
            e->dormant = true;
            e->resume_count = 0;
        }
        return;
    }
    bool warm = w->tmax_mean7 >= d->tmax_c + d->margin_c && (d->et0_mm <= 0 || w->et0_mean7 >= d->et0_mm);
    e->resume_count = warm ? (uint8_t)(e->resume_count + 1) : 0;
    if (e->resume_count >= d->resume_days) {
        e->dormant = false;
        e->resume_count = 0;
    }
}

static void scheduler(irr_engine_t *e, const irr_now_t *now)
{
    if (!now->valid) {
        return;
    }
    int16_t minute = (int16_t)(now->sec_of_day / 60);
    int32_t key = now->day * 1440 + minute;
    for (uint8_t i = 0; i < e->cfg->n_programs; i++) {
        const irr_program_t *p = &e->cfg->programs[i];
        if (!p->enabled || p->id == 0 || p->id > IRR_MAX_PROGRAMS) {
            continue;
        }
        for (uint8_t s = 0; s < p->n_starts; s++) {
            if (irr_start_minute(&p->starts[s], &e->weather) != minute) {
                continue;
            }
            int32_t *last = &e->last_trigger[p->id - 1][s];
            if (*last == key) {
                continue;
            }
            *last = key;
            if (!irr_program_runs_on(p, now->day, now->month, now->mday, now->wday)) {
                continue;
            }
            if (!irr_program_in_season(p, now->month, now->mday)) {
                continue;
            }
            if (e->mode == IRR_MODE_OFF) {
                skip_event(e, p->id, IRR_SKIP_MODE_OFF);
                continue;
            }
            if (e->dormant) {
                skip_event(e, p->id, IRR_SKIP_DORMANT);
                continue;
            }
            if (e->flow.lockout) {
                skip_event(e, p->id, IRR_SKIP_FLOW_ALERT);
                continue;
            }
            if (now->day < e->rain_delay_until) {
                skip_event(e, p->id, IRR_SKIP_RAIN_DELAY);
                continue;
            }
            irr_skip_t why = irr_check_skip(&e->cfg->skip, &e->weather, &e->sensors);
            if (why != IRR_SKIP_NONE) {
                skip_event(e, p->id, why);
                continue;
            }
            if (p->overlap == IRR_OVERLAP_SKIP && (e->phase != IRR_PHASE_IDLE || e->q_len)) {
                skip_event(e, p->id, IRR_SKIP_OVERLAP);
                continue;
            }
            do_run_program(e, p, IRR_SRC_SCHEDULE, true, now);
        }
    }
}

void irr_engine_tick(irr_engine_t *e, const irr_now_t *now)
{
    uint32_t mono = now->mono_s;

    day_rollover(e);
    irr_soil_tick(e, mono);
    dormancy_update(e, now);
    scheduler(e, now);

    /* Advance phases. Loop handles zero-length phases. */
    for (int guard = 0; guard < 4; guard++) {
        if (e->phase == IRR_PHASE_IDLE) {
            if (e->q_len) {
                start_next(e, mono);
                continue;
            }
            break;
        }
        if ((int32_t)(mono - e->phase_end) < 0) {
            break;
        }
        if (e->phase == IRR_PHASE_LEAD) {
            const irr_zone_t *z = cur_zone(e);
            if (z) {
                start_run(e, z, mono);
            } else {
                e->phase = IRR_PHASE_IDLE;
            }
            continue;
        }
        if (e->phase == IRR_PHASE_RUN && mono - e->run_started > e->cfg->max_zone_runtime_s) {
            ev(e, IRR_EV_SAFETY_STOP, e->cur.zone, e->cur.program,
               (irr_source_t)e->cur.source, IRR_SKIP_NONE, mono - e->run_started, 0);
        }
        finish_current(e, mono);
        start_next(e, mono);
        check_program_end(e);
    }

    /* Master valve lag. */
    if (e->master_on && e->master_off_at && (int32_t)(mono - e->master_off_at) >= 0) {
        const irr_zone_t *z = cur_zone(e);
        bool zone_needs = e->phase == IRR_PHASE_RUN && z && z->use_master;
        if (!zone_needs) {
            out_set(e, e->cfg->master.output, false);
            e->master_on = false;
        }
        e->master_off_at = 0;
    }
}

int irr_engine_run_zone(irr_engine_t *e, uint8_t zone, uint32_t seconds, irr_source_t src,
                        const irr_now_t *now)
{
    const irr_zone_t *z = irr_find_zone(e->cfg, zone);
    if (!z || seconds == 0) {
        return -1;
    }
    if (seconds > e->cfg->max_zone_runtime_s) {
        seconds = e->cfg->max_zone_runtime_s;
    }
    /* A manual zone run replaces whatever is running now (queue is kept). */
    if (e->phase != IRR_PHASE_IDLE) {
        finish_current(e, now->mono_s);
    }
    irr_slot_t s = { .zone = zone, .program = 0, .source = (uint8_t)src, .seconds = seconds };
    /* push to the front */
    if (e->q_len >= IRR_MAX_SLOTS) {
        return -1;
    }
    e->q_head = (uint16_t)((e->q_head + IRR_MAX_SLOTS - 1) % IRR_MAX_SLOTS);
    e->queue[e->q_head] = s;
    e->q_len++;
    start_next(e, now->mono_s);
    check_program_end(e);
    return 0;
}

int irr_engine_run_program(irr_engine_t *e, uint8_t program, irr_source_t src, bool adjust,
                           const irr_now_t *now)
{
    const irr_program_t *p = irr_find_program(e->cfg, program);
    if (!p || p->n_steps == 0) {
        return -1;
    }
    return do_run_program(e, p, src, adjust, now);
}

void irr_engine_stop_zone(irr_engine_t *e, uint8_t zone, const irr_now_t *now)
{
    /* drop queued slots for the zone, then stop it if running */
    uint16_t n = 0;
    irr_slot_t tmp[IRR_MAX_SLOTS];
    for (uint16_t i = 0; i < e->q_len; i++) {
        irr_slot_t s = e->queue[(e->q_head + i) % IRR_MAX_SLOTS];
        if (s.zone != zone) {
            tmp[n++] = s;
        }
    }
    e->q_head = 0;
    e->q_len = 0;
    enqueue(e, tmp, n);
    if (e->phase != IRR_PHASE_IDLE && e->cur.zone == zone) {
        finish_current(e, now->mono_s);
        start_next(e, now->mono_s);
    }
    check_program_end(e);
}

void irr_engine_skip_current(irr_engine_t *e, const irr_now_t *now)
{
    if (e->phase == IRR_PHASE_IDLE) {
        return;
    }
    finish_current(e, now->mono_s);
    start_next(e, now->mono_s);
    check_program_end(e);
}

void irr_engine_stop_all(irr_engine_t *e, const irr_now_t *now)
{
    e->q_len = 0;
    e->q_head = 0;
    if (e->phase != IRR_PHASE_IDLE) {
        finish_current(e, now->mono_s);
    }
    check_program_end(e);
    all_outputs_off(e);
}

void irr_engine_config_changed(irr_engine_t *e)
{
    e->q_len = 0;
    e->q_head = 0;
    e->phase = IRR_PHASE_IDLE;
    memset(&e->cur, 0, sizeof(e->cur));
    e->n_running_programs = 0;
    all_outputs_off(e);
}

void irr_engine_set_mode(irr_engine_t *e, irr_mode_t mode, const irr_now_t *now)
{
    e->mode = mode;
    if (mode == IRR_MODE_OFF) {
        irr_engine_stop_all(e, now);
    }
}

void irr_engine_set_rain_delay(irr_engine_t *e, uint8_t days, const irr_now_t *now)
{
    e->rain_delay_until = days && now->valid ? now->day + days : 0;
}

void irr_engine_set_weather(irr_engine_t *e, const irr_weather_t *w, int32_t for_day)
{
    e->weather = *w;
    e->weather_day = for_day;
}

void irr_engine_set_sensors(irr_engine_t *e, const irr_sensors_t *s)
{
    e->sensors = *s;
}

void irr_engine_set_latitude(irr_engine_t *e, double lat)
{
    e->southern = lat < 0;
}

void irr_engine_set_dormancy_state(irr_engine_t *e, bool dormant, uint8_t resume_count, int32_t day)
{
    e->dormant = dormant;
    e->resume_count = resume_count;
    e->dormancy_day = day;
}

void irr_engine_status(const irr_engine_t *e, const irr_now_t *now, irr_status_t *st)
{
    memset(st, 0, sizeof(*st));
    st->mode = e->mode;
    st->rain_delay_until = now->valid && now->day < e->rain_delay_until ? e->rain_delay_until : 0;
    st->phase = e->phase;
    st->master_on = e->master_on;
    st->dormant = e->dormant;
    uint32_t mono = now->mono_s;
    if (e->phase != IRR_PHASE_IDLE) {
        st->program = e->cur.program;
        uint32_t left = (int32_t)(e->phase_end - mono) > 0 ? e->phase_end - mono : 0;
        if (e->phase == IRR_PHASE_RUN) {
            st->zone = e->cur.zone;
            st->zone_remaining = left;
            st->queue_remaining = left;
        } else if (e->phase == IRR_PHASE_LEAD) {
            st->zone = e->cur.zone;
            st->zone_remaining = e->cur.seconds;
            st->queue_remaining = left + e->cur.seconds;
        } else {
            st->queue_remaining = left;
        }
    }
    for (uint16_t i = 0; i < e->q_len; i++) {
        st->queue_remaining += e->queue[(e->q_head + i) % IRR_MAX_SLOTS].seconds;
    }
}

bool irr_engine_next_run(const irr_engine_t *e, const irr_now_t *now, int32_t *day,
                         uint16_t *minute, uint8_t *program)
{
    if (!now->valid || e->mode == IRR_MODE_OFF || e->dormant) {
        return false;
    }
    int16_t cur_min = (int16_t)(now->sec_of_day / 60);
    for (int32_t d = 0; d < 14; d++) {
        int32_t dd = now->day + d;
        if (dd < e->rain_delay_until) {
            continue;
        }
        uint16_t y;
        uint8_t m, md, wd;
        irr_civil_from_days(dd, &y, &m, &md, &wd);
        int best = 1440;
        uint8_t best_p = 0;
        for (uint8_t i = 0; i < e->cfg->n_programs; i++) {
            const irr_program_t *p = &e->cfg->programs[i];
            if (!irr_program_runs_on(p, dd, m, md, wd) || !irr_program_in_season(p, m, md)) {
                continue;
            }
            for (uint8_t s = 0; s < p->n_starts; s++) {
                int16_t sm = irr_start_minute(&p->starts[s], &e->weather);
                if (d == 0 && sm <= cur_min) {
                    continue;
                }
                if (sm < best) {
                    best = sm;
                    best_p = p->id;
                }
            }
        }
        if (best_p) {
            *day = dd;
            *minute = (uint16_t)best;
            *program = best_p;
            return true;
        }
    }
    return false;
}
